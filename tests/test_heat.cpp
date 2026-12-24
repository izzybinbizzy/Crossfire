// Crossfire - tests for src/Heat.h, src/GlowScaled.h, src/SettingsText.h and src/IniText.h (no game needed).
// Copyright (C) 2026 izzydoingit. GPL-3.0-or-later.
//
// tests/run.sh builds and runs them under g++ and clang++ with the sanitizers; build.bat runs them through xmake.

#include "Heat.h"
#include "GlowScaled.h"
#include "HandFactor.h"
#include "SettingsText.h"
#include "AdvancedSettingsChecks.h"
#include "../src/ClashCore.cpp"  // the clashes' lines of the settings files
#include "Po3TweaksChecks.h"
#include "SettingsFileChecks.h"
#include "ShaderTextChecks.h"
#include "Surge.h"
#include "Marks.h"
#include "LightCurve.h"
#include "TranslationText.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <random>
#include <set>
#include <span>
#include <sstream>
#include <string>
#include <tuple>

namespace
{
	int gFailed = 0, gPassed = 0;

	void Check(bool a_ok, const char* a_what, int a_line)
	{
		if (a_ok) {
			++gPassed;
		} else {
			++gFailed;
			if (gFailed <= 20) {
				std::printf("FAIL line %d: %s\n", a_line, a_what);
			}
		}
	}
#define CHECK(x) Check((x), #x, __LINE__)

	bool Near(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

	using namespace Heat;
	constexpr float kFrame = 1.0f / 60.0f;

	void Run(Meter& a_m, const Tuning& a_t, float a_seconds)
	{
		for (float s = 0.0f; s < a_seconds; s += kFrame) {
			a_m.Tick(a_t, kFrame);
		}
	}

	void Gains()
	{
		CHECK(Near(CastGain(50.0f), 8.0f));
		CHECK(Near(CastGain(0.0f), 4.0f));   // even a free spell adds a little
		CHECK(Near(CastGain(1e6f), 24.0f));  // capped
		CHECK(Near(CastGain(std::nanf("")), 4.0f));
		CHECK(CastGain(100.0f) > CastGain(50.0f));  // costlier adds more

		Tuning t;
		Meter  m;
		m.Cast(t, School::kDestruction, 50.0f);
		CHECK(Near(m.ChargeOf(t, School::kDestruction), 8.0f));
		m.Cast(t, School::kDestruction, 50.0f);  // the same school: +50%
		CHECK(Near(m.ChargeOf(t, School::kDestruction), 20.0f));
		CHECK(m.Last() == School::kDestruction);

		// charge speed scales it
		Tuning fast = t;
		fast.gain = 2.0f;
		Meter f;
		f.Cast(fast, School::kDestruction, 50.0f);
		CHECK(Near(f.ChargeOf(fast, School::kDestruction), 16.0f));

		// a held spell builds per second, at its own (lower) rate, and never jumps
		Meter h;
		for (int i = 0; i < 60; ++i) {
			h.Hold(t, School::kDestruction, 50.0f, kFrame);
		}
		const float second = h.ChargeOf(t, School::kDestruction);
		CHECK(second > 4.0f && second < 8.0f * 0.6f * 1.5f + 0.01f);
		Meter bad;
		bad.Hold(t, School::kDestruction, 50.0f, std::nanf(""));
		bad.Hold(t, School::kDestruction, 50.0f, -1.0f);
		bad.Cast(t, School::kDestruction, -5.0f);  // a nonsense cost still counts as the smallest cast
		CHECK(Near(bad.ChargeOf(t, School::kDestruction), 4.0f));
	}

	// the Heat bar: what a cast and a held spell add, the same element and a dual cast, the cooling - and that it shows how FAST
	// you cast
	void HeatBar()
	{
		Tuning t;
		Meter  m;
		m.Cast(t, School::kDestruction, 50.0f, 1);  // 8 x 1.5
		CHECK(Near(m.HeatNow(), 12.0f));
		m.Cast(t, School::kDestruction, 50.0f, 1);  // the same element: x 1.25
		CHECK(Near(m.HeatNow(), 27.0f));
		m.Cast(t, School::kDestruction, 50.0f, 2);  // another element
		CHECK(Near(m.HeatNow(), 39.0f));
		m.Cast(t, School::kDestruction, 50.0f, 0);  // no element: never "the same"
		m.Cast(t, School::kDestruction, 50.0f, 0);
		CHECK(Near(m.HeatNow(), 63.0f));
		Meter d;
		d.Cast(t, School::kDestruction, 50.0f, 1, true);  // a dual cast: x 1.5
		CHECK(Near(d.HeatNow(), 18.0f));
		Tuning up = t;
		up.heatUp = 2.0f;
		Meter u;
		u.Cast(up, School::kDestruction, 50.0f, 1);
		CHECK(Near(u.HeatNow(), 24.0f));
		Meter capped;
		for (int i = 0; i < 20; ++i) {
			capped.Cast(t, School::kDestruction, 500.0f, 1);
		}
		CHECK(Near(capped.HeatNow(), 100.0f));

		// the cooling: a quarter of what it holds a second (x Heat cools); never below 0, and snapped to 0 near it
		Meter c;
		c.SetHeat(80.0f);
		Run(c, t, 1.0f);
		CHECK(Near(c.HeatNow(), 80.0f * std::exp(-0.25f), 0.6f));
		Tuning down = t;
		down.heatDown = 2.0f;
		Meter c2;
		c2.SetHeat(80.0f);
		Run(c2, down, 1.0f);
		CHECK(Near(c2.HeatNow(), 80.0f * std::exp(-0.5f), 0.6f));
		Run(c, t, 60.0f);
		CHECK(c.HeatNow() == 0.0f);

		// the rate: a 50-magicka fire spell every second settles in the sweet spot; every half second boils into the red; every
		// two seconds stays cool
		const auto settle = [&t](float a_every, float& a_peak, float& a_low) {
			Meter  r;
			Tuning nogo = t;
			nogo.mode = SurgeMode::kOff;  // the charge must not start Surge here
			a_peak = 0.0f;
			a_low = 100.0f;
			for (float s = 0.0f, next = 0.0f; s < 40.0f; s += kFrame) {
				if (s >= next) {
					r.Cast(nogo, School::kDestruction, 50.0f, 1);
					next += a_every;
				}
				r.Tick(nogo, kFrame);
				if (s > 30.0f) {
					a_peak = std::max(a_peak, r.HeatNow());
					a_low = std::min(a_low, r.HeatNow());
				}
			}
		};
		float peak = 0.0f, low = 0.0f;
		settle(1.0f, peak, low);
		CHECK(peak > 60.0f && peak < 75.0f && low > 45.0f && low < 60.0f);
		settle(0.5f, peak, low);
		CHECK(peak >= 99.0f && low > 85.0f);
		settle(2.0f, peak, low);
		CHECK(peak < 45.0f);

		// a held stream (Flames, about 14 magicka a second) sits in the sweet spot; one in each hand boils over
		const auto held = [&t](int a_hands) {
			Meter  r;
			Tuning nogo = t;
			nogo.mode = SurgeMode::kOff;
			for (float s = 0.0f; s < 30.0f; s += kFrame) {
				for (int i = 0; i < a_hands; ++i) {
					r.Hold(nogo, School::kDestruction, 14.0f, kFrame, 1);
				}
				r.Tick(nogo, kFrame);
			}
			return r.HeatNow();
		};
		CHECK(held(1) > 52.0f && held(1) < 72.0f);
		CHECK(held(2) > 95.0f);

		// the stages and the bonus are the heat's, whatever the school
		Meter s;
		s.SetHeat(60.0f);
		CHECK(s.StageNow(t) == Stage::kHot);
		CHECK(Near(s.Bonus(t), 1.08f));
		Tuning per = t;
		per.perSchool = true;
		s.Cast(per, School::kIllusion, 50.0f);
		CHECK(Near(s.Bonus(per), 1.08f));
		Tuning off = t;
		off.bonusOn = false;  // the damage bonus switched off
		CHECK(Near(s.Bonus(off), 1.0f));
		CHECK(!s.RedZone(t));
		s.SetHeat(90.0f);
		CHECK(s.RedZone(t) && s.StageNow(t) == Stage::kOverheating);
	}

	// how Heat lets a full Surge bar go
	void Gates()
	{
		const auto full = [](const Tuning& a_t, float a_heat) {
			Meter m;
			m.SetCharge(a_t, kFull);
			m.SetHeat(a_heat);
			return m;
		};

		// the sweet spot on automatic: cold waits, the band goes, too hot waits until it has cooled into the band - never a misfire
		Tuning t;
		auto   cold = full(t, 30.0f);
		CHECK(cold.Gated(t) == GateNow::kCold && cold.Ready(t));
		Run(cold, t, 0.5f);
		CHECK(cold.Now() == Meter::State::kBuilding);
		auto band = full(t, 60.0f);
		band.Tick(t, kFrame);
		CHECK(band.Now() == Meter::State::kSurge);
		// already in the sweet spot as a long step starts (fast cooling): a quarter second at once and a 1 ms step first both go,
		// the step's cooling never carries the Heat below the band before the gate is asked
		{
			Tuning fast;
			fast.cool = 1.0f;
			fast.heatDown = 3.0f;
			auto whole = full(fast, 55.0f);
			whole.Advance(fast, 0.25f);
			auto split = full(fast, 55.0f);
			split.Advance(fast, 0.001f);
			split.Advance(fast, 0.249f);
			CHECK(whole.Now() == Meter::State::kSurge && split.Now() == Meter::State::kSurge);
		}
		Run(band, t, 3.0f);  // the heat is spent with the burst: half of it left at its middle
		CHECK(Near(band.HeatNow(), 30.0f, 1.5f));
		Run(band, t, 3.1f);
		CHECK(band.Now() == Meter::State::kCooldown && band.HeatNow() == 0.0f);
		band.Cast(t, School::kDestruction, 300.0f, 1);  // nothing builds in the burnout
		CHECK(band.HeatNow() == 0.0f && band.Charge(t) == 0.0f);
		auto hot = full(t, 95.0f);
		CHECK(hot.Gated(t) == GateNow::kHot && hot.RedZone(t));
		Run(hot, t, 0.2f);
		CHECK(hot.Now() == Meter::State::kBuilding && hot.Misfires() == 0);
		Run(hot, t, 1.0f);  // 95 cools below 85 in under half a second
		CHECK(hot.Now() == Meter::State::kSurge);

		// the sweet spot on the key: cold does nothing, too hot misfires (heat down a stage, still building), the band goes
		Tuning key = t;
		key.mode = SurgeMode::kKey;
		auto k = full(key, 30.0f);
		CHECK(k.PressKey(key) == Release::kCold && k.Now() == Meter::State::kBuilding);
		k.SetHeat(95.0f);
		CHECK(k.PressKey(key) == Release::kMisfire);
		CHECK(Near(k.HeatNow(), 70.0f) && k.Misfires() == 1 && k.Now() == Meter::State::kBuilding && k.Ready(key));
		CHECK(k.PressKey(key) == Release::kStarted && k.Now() == Meter::State::kSurge);
		Tuning calm = key;
		calm.misfire = false;  // misfires off: too hot simply does nothing
		auto nomiss = full(calm, 95.0f);
		CHECK(nomiss.PressKey(calm) == Release::kHot && Near(nomiss.HeatNow(), 95.0f) && nomiss.Misfires() == 0);
		Tuning narrow = key;  // Aedra's band
		narrow.bandLow = 60.0f;
		narrow.redLine = 80.0f;
		auto a = full(narrow, 55.0f);
		CHECK(a.PressKey(narrow) == Release::kCold);
		a.SetHeat(82.0f);
		CHECK(a.PressKey(narrow) == Release::kMisfire);

		// two held spells of different schools at once: no switch loss frame after frame -
		// the shared bar fills as each hand's hold adds; a new hold of another school, or a cast of one, costs the switch once
		{
			Tuning h;
			Meter  m;
			m.Hold(h, School::kDestruction, 20.0f, 1.0f / 60.0f);
			m.Advance(h, 1.0f / 60.0f);
			m.Hold(h, School::kDestruction, 20.0f, 1.0f / 60.0f);
			m.Hold(h, School::kRestoration, 20.0f, 1.0f / 60.0f);  // the other hand starts: a switch, once
			m.Advance(h, 1.0f / 60.0f);
			const float started = m.Charge(h);
			for (int frame = 0; frame < 120; ++frame) {
				m.Hold(h, School::kDestruction, 20.0f, 1.0f / 60.0f);
				m.Hold(h, School::kRestoration, 20.0f, 1.0f / 60.0f);
				m.Advance(h, 1.0f / 60.0f);
			}
			CHECK(m.Charge(h) > started + 5.0f);
			// the frame the second school joins costs exactly the switch loss: the same frames against a meter with none
			{
				Tuning noLoss = h;
				noLoss.switchLoss = 0.0f;
				Meter withLoss, without;
				for (const auto& [each, tt] : { std::pair{ &withLoss, h }, std::pair{ &without, noLoss } }) {
					each->Hold(tt, School::kDestruction, 20.0f, 1.0f / 60.0f);
					each->Advance(tt, 1.0f / 60.0f);
					each->SetCharge(tt, 50.0f);
					each->Hold(tt, School::kDestruction, 20.0f, 1.0f / 60.0f);
					each->Hold(tt, School::kRestoration, 20.0f, 1.0f / 60.0f);
					each->Advance(tt, 1.0f / 60.0f);
				}
				CHECK(Near(without.Charge(noLoss) - withLoss.Charge(h), h.switchLoss, 0.01f));
			}
			const float before = m.Charge(h);
			m.Cast(h, School::kIllusion, 40.0f);  // a cast of a third school: the switch, once
			CHECK(m.Charge(h) < before);
			Meter one;
			one.Cast(h, School::kDestruction, 200.0f);
			one.Advance(h, 1.0f / 60.0f);
			const float cast = one.Charge(h);
			one.Hold(h, School::kRestoration, 20.0f, 1.0f / 60.0f);  // a new hold of another school costs the switch
			CHECK(one.Charge(h) < cast);
		}

		// a spell the ward stops: its points feed the bar at WardFeed and add no Heat; nothing
		// when switched off, at 0, for no number or a negative one; never past full
		{
			Tuning w;
			Meter  m;
			m.Absorb(w, 20.0f);
			CHECK(Near(m.Charge(w), 10.0f) && Near(m.HeatNow(), 0.0f));
			w.wardFeed = 0.0f;
			m.Absorb(w, 20.0f);
			w.wardFeed = 0.5f;
			w.wardsFeed = false;
			m.Absorb(w, 20.0f);
			w.wardsFeed = true;
			m.Absorb(w, std::nanf(""));
			m.Absorb(w, -5.0f);
			CHECK(Near(m.Charge(w), 10.0f));
			m.Absorb(w, 1000.0f);
			CHECK(Near(m.Charge(w), Heat::kFull));
		}

		// vent: below the red line it goes, cold or not; in the red a press waits for the heat to fall, then goes by itself
		Tuning vent = key;
		vent.gate = Gate::kVent;
		auto v = full(vent, 10.0f);
		CHECK(v.Gated(vent) == GateNow::kOpen && v.PressKey(vent) == Release::kStarted);
		auto vh = full(vent, 95.0f);
		CHECK(vh.PressKey(vent) == Release::kWaiting && vh.Waiting());
		Run(vh, vent, 0.2f);
		CHECK(vh.Now() == Meter::State::kBuilding);
		Run(vh, vent, 1.0f);
		CHECK(vh.Now() == Meter::State::kSurge && vh.Misfires() == 0);
		Tuning ventAuto = vent;
		ventAuto.mode = SurgeMode::kAutomatic;
		auto va = full(ventAuto, 95.0f);
		Run(va, ventAuto, 0.2f);
		CHECK(va.Now() == Meter::State::kBuilding);
		Run(va, ventAuto, 1.0f);
		CHECK(va.Now() == Meter::State::kSurge);
		auto wait = full(vent, 95.0f);  // a wait ends if the bar stops being full
		CHECK(wait.PressKey(vent) == Release::kWaiting);
		wait.SetCharge(vent, 50.0f);
		Run(wait, vent, 2.0f);
		CHECK(!wait.Waiting() && wait.Now() == Meter::State::kBuilding);

		// focus: the band's bottom or hotter, then the focus held for its time; letting go starts it over; too cold never fills
		Tuning focus = key;
		focus.gate = Gate::kFocus;
		auto fo = full(focus, 60.0f);
		CHECK(fo.PressKey(focus) == Release::kFocus && fo.Gated(focus) == GateNow::kFocus);
		for (int i = 0; i < 30; ++i) {
			fo.Focus(focus, true, kFrame);
		}
		CHECK(fo.Now() == Meter::State::kBuilding && fo.FocusHeld() > 0.45f);
		fo.Focus(focus, false, kFrame);
		CHECK(fo.FocusHeld() == 0.0f);
		for (int i = 0; i < 70 && fo.Now() == Meter::State::kBuilding; ++i) {
			fo.Focus(focus, true, kFrame);
		}
		CHECK(fo.Now() == Meter::State::kSurge);
		auto fc = full(focus, 30.0f);
		for (int i = 0; i < 120; ++i) {
			fc.Focus(focus, true, kFrame);
		}
		CHECK(fc.Now() == Meter::State::kBuilding && fc.FocusHeld() == 0.0f);
		Tuning focusAuto = focus;  // automatic waits for the focus too (two charged hands)
		focusAuto.mode = SurgeMode::kAutomatic;
		auto fa = full(focusAuto, 60.0f);
		Run(fa, focusAuto, 2.0f);
		CHECK(fa.Now() == Meter::State::kBuilding);

		// the gate off: heat does not matter
		Tuning open = key;
		open.heatGate = false;
		auto o = full(open, 0.0f);
		CHECK(o.Gated(open) == GateNow::kOpen && o.PressKey(open) == Release::kStarted);
		auto o2 = full(open, 99.0f);
		CHECK(o2.PressKey(open) == Release::kStarted && o2.Misfires() == 0);

		// not full, Surge off, or in Surge: the key does nothing
		Meter empty;
		CHECK(empty.PressKey(key) == Release::kNotReady && !empty.Ready(key));
		Tuning none = key;
		none.mode = SurgeMode::kOff;
		auto n = full(none, 60.0f);
		CHECK(n.PressKey(none) == Release::kNotReady && !n.Ready(none));
		Run(n, none, 1.0f);
		CHECK(n.Now() == Meter::State::kBuilding);
	}

	void Stages()
	{
		Tuning t;
		CHECK(StageAt(t, 0.0f) == Stage::kCold);
		CHECK(StageAt(t, 24.9f) == Stage::kCold);
		CHECK(StageAt(t, 25.0f) == Stage::kWarm);
		CHECK(StageAt(t, 50.0f) == Stage::kHot);
		CHECK(StageAt(t, 75.0f) == Stage::kOverheating);
		CHECK(StageAt(t, 100.0f) == Stage::kOverheating);  // Surge is a state, not a heat level
		CHECK(Near(StageBonus(t, Stage::kCold), 1.0f));
		CHECK(Near(StageBonus(t, Stage::kWarm), 1.04f));
		CHECK(Near(StageBonus(t, Stage::kHot), 1.08f));
		CHECK(Near(StageBonus(t, Stage::kOverheating), 1.12f));
		CHECK(Near(StageBonus(t, Stage::kSurge), 1.25f));
		// thresholds out of order (a hand-edited file) still give stages in order
		Tuning odd = t;
		odd.at = { 80.0f, 20.0f, 10.0f };
		Stage last = Stage::kCold;
		bool  ordered = true;
		for (float h = 0.0f; h <= 100.0f; h += 0.5f) {
			const auto s = StageAt(odd, h);
			ordered &= s >= last;
			last = s;
		}
		CHECK(ordered);
		CHECK(StageAt(odd, 100.0f) == Stage::kOverheating);
		// light growth
		CHECK(Near(LightFactor(0.15f, Stage::kCold), 1.0f));
		CHECK(Near(LightFactor(0.15f, Stage::kOverheating), 1.45f));
		CHECK(Near(LightFactor(0.15f, Stage::kSurge), 1.6f));
		CHECK(Near(LightFactor(std::nanf(""), Stage::kHot), 1.0f));
	}

	void Drain()
	{
		Tuning t;
		CHECK(Near(t.drain, 5.0f) && Near(t.grace, 3.0f));  // the Surge bar drains slowly by default
		t.drain = 10.0f;                                    // the numbers below: 10 a second after 2 s
		t.grace = 2.0f;
		Meter m;
		m.Cast(t, School::kDestruction, 50.0f);
		m.Cast(t, School::kDestruction, 50.0f);  // 20
		Run(m, t, 1.9f);
		CHECK(Near(m.Charge(t), 20.0f));  // within the grace period: nothing drains
		Run(m, t, 1.1f);                  // 1 s of drain at 10 a second
		CHECK(Near(m.Charge(t), 10.0f, 0.4f));
		Run(m, t, 5.0f);
		CHECK(Near(m.Charge(t), 0.0f));  // never below zero
		Run(m, t, 40.0f);                // the heat of those two casts has cooled away too
		CHECK(m.Idle());
		CHECK(Near(m.Bonus(t), 1.0f));  // the meters' pass sleeps at idle and Multiplier answers 1 unasked: an idle meter must give no bonus
		// a cast resets the grace period (the last cast's school is still remembered: both get the same-school bonus)
		m.Cast(t, School::kDestruction, 50.0f);
		Run(m, t, 1.5f);
		m.Cast(t, School::kDestruction, 50.0f);
		Run(m, t, 1.5f);
		CHECK(Near(m.Charge(t), 24.0f));
		// a paused game (no time) drains nothing and cools nothing
		const float heat = m.HeatNow();
		for (int i = 0; i < 1000; ++i) {
			m.Tick(t, 0.0f);
		}
		CHECK(Near(m.Charge(t), 24.0f) && Near(m.HeatNow(), heat));
	}

	void SchoolSwitch()
	{
		Tuning t;
		Meter  m;
		for (int i = 0; i < 5; ++i) {
			m.Cast(t, School::kDestruction, 50.0f);  // 8 + 12 x 4 = 56
		}
		CHECK(Near(m.Charge(t), 56.0f));
		m.Cast(t, School::kConjuration, 50.0f);  // loses 25, then +8 (no same-school bonus)
		CHECK(Near(m.Charge(t), 39.0f));
		// switch cooling 0: nothing lost
		Tuning keep = t;
		keep.switchLoss = 0.0f;
		Meter k;
		k.Cast(keep, School::kDestruction, 50.0f);
		k.Cast(keep, School::kIllusion, 50.0f);
		CHECK(Near(k.Charge(keep), 16.0f));

		// one Surge bar per school: each builds on its own; switching cools the one being left; the heat stays shared
		Tuning per = t;
		per.perSchool = true;
		Meter p;
		for (int i = 0; i < 5; ++i) {
			p.Cast(per, School::kDestruction, 50.0f);
		}
		p.Cast(per, School::kRestoration, 50.0f);
		CHECK(Near(p.ChargeOf(per, School::kDestruction), 31.0f));
		CHECK(Near(p.ChargeOf(per, School::kRestoration), 8.0f));
		CHECK(Near(p.Charge(per), 8.0f));  // the bar shows the last school's
		CHECK(Near(p.HeatNow(), 72.0f));   // six casts' heat, one bar
		CHECK(Near(p.Bonus(per), 1.08f));  // Hot, whatever the school

		// a full school's bar is ready only while it is the one shown: never READY over another school's partly filled bar
		Tuning perKey = per;
		perKey.mode = SurgeMode::kKey;
		perKey.heatGate = false;
		Meter q;
		q.SetCharge(perKey, 0.0f);
		q.Cast(perKey, School::kDestruction, 50.0f);
		q.SetCharge(perKey, 100.0f);
		CHECK(q.Ready(perKey));
		q.Cast(perKey, School::kAlteration, 50.0f);
		CHECK(!q.Ready(perKey) && q.PressKey(perKey) == Release::kNotReady);
		CHECK(q.Now() == Meter::State::kBuilding);
	}

	void SurgeBar()
	{
		// with the Heat gate off, the Surge bar alone: automatic, at 100 it starts, lasts the burst, then the cooldown locks it at 0
		Tuning t;
		t.heatGate = false;
		Meter m;
		int   casts = 0;
		while (m.Now() == Meter::State::kBuilding && casts < 100) {
			m.Cast(t, School::kDestruction, 50.0f);
			++casts;
		}
		CHECK(m.Now() == Meter::State::kSurge);
		CHECK(casts == 9);  // 8 + 12 x 8 = 104
		CHECK(m.StageNow(t) == Stage::kSurge);
		CHECK(Near(m.Bonus(t), 1.25f));  // every spell, whatever its school
		Run(m, t, 3.0f);
		CHECK(m.Now() == Meter::State::kSurge);
		CHECK(Near(m.Charge(t), 100.0f));  // no drain while it lasts
		Run(m, t, 3.1f);
		CHECK(m.Now() == Meter::State::kCooldown);
		CHECK(Near(m.Charge(t), 0.0f));
		CHECK(Near(m.MagickaRegen(t), 0.4f));     // slow magicka: on by default
		CHECK(Near(m.Bonus(t), 1.0f));            // weaker spells: off by default
		m.Cast(t, School::kDestruction, 500.0f);  // nothing can build
		CHECK(Near(m.Charge(t), 0.0f));
		Run(m, t, 9.5f);
		CHECK(m.Now() == Meter::State::kCooldown);
		Run(m, t, 0.6f);
		CHECK(m.Now() == Meter::State::kBuilding);
		CHECK(Near(m.MagickaRegen(t), 1.0f));
		m.Cast(t, School::kDestruction, 50.0f);
		CHECK(Near(m.Charge(t), 12.0f));  // builds again (the same school as before: +50%)

		// the penalties, each optional
		Tuning harsh = t;
		harsh.weaker = true;
		harsh.slowMagicka = false;
		Meter h;
		h.ForceStage(harsh, Stage::kSurge);
		Run(h, harsh, 6.1f);
		CHECK(h.Now() == Meter::State::kCooldown);
		CHECK(Near(h.Bonus(harsh), 0.85f));
		CHECK(Near(h.MagickaRegen(harsh), 1.0f));

		// no cooldown at all: straight back to building
		Tuning none = t;
		none.cooldown = 0.0f;
		Meter n;
		n.ForceStage(none, Stage::kSurge);
		Run(n, none, 6.1f);
		CHECK(n.Now() == Meter::State::kBuilding);

		// key press: it waits, full, until the key; the key does nothing before
		Tuning key = t;
		key.mode = SurgeMode::kKey;
		key.drain = 10.0f;
		key.grace = 2.0f;
		Meter k;
		CHECK(k.PressKey(key) == Release::kNotReady);
		for (int i = 0; i < 20; ++i) {
			k.Cast(key, School::kDestruction, 50.0f);
		}
		CHECK(k.Now() == Meter::State::kBuilding);
		CHECK(k.Ready(key));
		CHECK(k.StageNow(key) == Stage::kOverheating);  // twenty casts' heat, none of it cooled
		CHECK(Near(k.Bonus(key), 1.12f));
		CHECK(k.PressKey(key) == Release::kStarted);
		CHECK(k.Now() == Meter::State::kSurge);
		CHECK(k.PressKey(key) == Release::kNotReady);  // not twice
		// left to drain below full, it is no longer ready
		Meter c;
		for (int i = 0; i < 20; ++i) {
			c.Cast(key, School::kDestruction, 50.0f);
		}
		Run(c, key, 2.5f);
		CHECK(!c.Ready(key));
		CHECK(c.PressKey(key) == Release::kNotReady);
		// the key in automatic or off mode does nothing
		Meter a;
		CHECK(a.PressKey(t) == Release::kNotReady);

		// off: the bar tops out full for ever
		Tuning off = t;
		off.mode = SurgeMode::kOff;
		Meter o;
		for (int i = 0; i < 50; ++i) {
			o.Cast(off, School::kDestruction, 50.0f);
		}
		CHECK(o.Now() == Meter::State::kBuilding && Near(o.Charge(off), 100.0f));
		CHECK(!o.Ready(off) && o.PressKey(off) == Release::kNotReady);

		// held spells take far longer than casts to fill the bar (Flames, about 14 magicka a second)
		Meter held;
		float seconds = 0.0f;
		while (held.Now() == Meter::State::kBuilding && seconds < 120.0f) {
			held.Hold(t, School::kDestruction, 14.0f, kFrame);
			held.Tick(t, kFrame);
			seconds += kFrame;
		}
		CHECK(seconds > 15.0f && seconds < 60.0f);
	}

	void Bench()
	{
		Tuning t;
		Meter  m;
		m.SetHeat(60.0f);
		CHECK(m.StageNow(t) == Stage::kHot);
		m.SetHeat(500.0f);
		CHECK(Near(m.HeatNow(), 100.0f));
		m.SetHeat(std::nanf(""));
		CHECK(Near(m.HeatNow(), 0.0f));
		m.SetCharge(t, 70.0f);
		CHECK(Near(m.Charge(t), 70.0f));
		m.SetCharge(t, -4.0f);
		CHECK(Near(m.Charge(t), 0.0f));
		for (auto s : { Stage::kCold, Stage::kWarm, Stage::kHot, Stage::kOverheating, Stage::kSurge }) {
			m.ForceStage(t, s);  // Surge starts whatever the gate says
			CHECK(m.StageNow(t) == s);
		}
		m.SetHeat(30.0f);  // ends a forced Surge
		CHECK(m.Now() == Meter::State::kBuilding);
		m.Reset();
		CHECK(m.Idle());
	}

	// a long random session: the meter never leaves its range, never goes NaN, and the bonus stays within its settings
	void Random()
	{
		std::mt19937                          rng(11);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		bool                                  ok = true;
		int                                   started = 0, misfired = 0;
		for (int run = 0; run < 48; ++run) {
			Tuning t;
			t.mode = static_cast<SurgeMode>(run % 3);
			t.perSchool = run % 2 == 0;
			t.weaker = run % 4 < 2;
			t.heatGate = run % 8 != 7;
			t.gate = static_cast<Gate>((run / 3) % 3);
			t.misfire = run % 5 != 0;
			Meter  m;
			School school = School::kDestruction;
			int    element = 1;
			for (int i = 0; i < 20000; ++i) {
				if (u(rng) < 0.01f) {  // a mage keeps to a school and an element for a while, so the bar can fill
					school = static_cast<School>(static_cast<int>(u(rng) * 6.0f) % 6);
					element = static_cast<int>(u(rng) * 4.0f) % 4;
				}
				const float r = u(rng);
				if (r < 0.03f) {
					m.Cast(t, school, u(rng) * 300.0f, element, u(rng) < 0.2f);
				} else if (r < 0.08f) {
					m.Hold(t, school, u(rng) * 40.0f, kFrame, element);
				} else if (r < 0.085f) {
					const auto said = m.PressKey(t);
					started += said == Release::kStarted ? 1 : 0;
					misfired += said == Release::kMisfire ? 1 : 0;
				}
				m.Focus(t, u(rng) < 0.5f, kFrame);
				m.Tick(t, u(rng) < 0.01f ? 0.3f : kFrame);
				for (int s = 0; s < 6; ++s) {
					const float c = m.ChargeOf(t, static_cast<School>(s));
					ok &= std::isfinite(c) && c >= 0.0f && c <= 100.0f;
				}
				const float h = m.HeatNow(), b = m.Bonus(t);
				ok &= std::isfinite(h) && h >= 0.0f && h <= 100.0f;
				ok &= b >= 0.85f - 1e-6f && b <= 1.25f + 1e-6f;
				ok &= m.MagickaRegen(t) >= 0.4f - 1e-6f && m.MagickaRegen(t) <= 1.0f;
				ok &= std::isfinite(m.FocusHeld()) && m.FocusHeld() >= 0.0f;
			}
		}
		CHECK(ok);
		CHECK(started > 0 && misfired > 0);  // the random sessions reached both
	}

	// a misfire that sheds more Heat than there is leaves none, never less than none
	void MisfireFloor()
	{
		Tuning t;
		t.mode = SurgeMode::kKey;
		t.misfireDrop = 100.0f;
		Meter m;
		m.SetCharge(t, 100.0f);
		m.SetHeat(95.0f);
		CHECK(m.PressKey(t) == Release::kMisfire && m.HeatNow() == 0.0f && m.Misfires() == 1 && m.StageNow(t) == Stage::kCold);
	}

	void Counting()
	{
		using K = SpellFacts::Kind;
		const Counts defaults{};
		CHECK(BuildsHeat({ K::kSpell, false }, defaults));
		CHECK(!BuildsHeat({ K::kSpell, true }, defaults));  // healing and wards: off by default
		CHECK(BuildsHeat({ K::kSpell, true }, { true, false }));
		CHECK(!BuildsHeat({ K::kStaff, false }, defaults));
		CHECK(!BuildsHeat({ K::kScroll, false }, defaults));
		CHECK(BuildsHeat({ K::kStaff, false }, { false, true }));
		CHECK(BuildsHeat({ K::kScroll, false }, { false, true }));
		CHECK(!BuildsHeat({ K::kStaff, true }, { false, true }));  // a healing staff still needs the healing switch
		for (const Counts c : { Counts{ false, false }, Counts{ true, true } }) {
			CHECK(!BuildsHeat({ K::kPower, false }, c));  // shouts and powers never
			CHECK(!BuildsHeat({ K::kOther, false }, c));
		}
	}

	void SlowMagicka()
	{
		// what the game gives: 100 magicka at 3 percent a second, half as fast again by an enchantment, a third of it in a fight
		CHECK(Near(NaturalRegen(100.0f, 3.0f, 100.0f, 1.0f, 1.0f), 3.0f) && Near(NaturalRegen(200.0f, 3.0f, 150.0f, 1.0f, 0.5f), 4.5f) && Near(NaturalRegen(100.0f, 3.0f, 100.0f, 0.33f, 1.0f), 0.99f));
		CHECK(Near(NaturalRegen(100.0f, -3.0f, 100.0f, 1.0f, 1.0f), 0.0f) && Near(NaturalRegen(std::nanf(""), 3.0f, 100.0f, 1.0f, 1.0f), 0.0f));
		// a potion that restores over time, beside regeneration: all of its share stays, frame by frame
		{
			float       magicka = 10.0f;
			const float natural = NaturalRegen(100.0f, 3.0f, 100.0f, 1.0f, kFrame);
			for (int i = 0; i < 600; ++i) {
				const float before = magicka;
				magicka += natural + 5.0f * kFrame;
				magicka -= TakeBack(before, magicka, natural, 0.4f);
			}
			CHECK(Near(magicka, 10.0f + 50.0f + 12.0f, 0.05f));  // the potion's 50 whole, 40 percent of regeneration's 30
		}
		// natural regeneration is slowed; what comes over it is not
		CHECK(Near(TakeBack(50.0f, 51.0f, 2.0f, 0.4f), 0.6f));
		CHECK(Near(TakeBack(50.0f, 90.0f, 2.0f, 0.4f), 1.2f));  // a potion of 38 with two of regeneration: the two are slowed
		CHECK(Near(TakeBack(50.0f, 49.0f, 2.0f, 0.4f), 0.0f));  // spent magicka is never touched
		CHECK(Near(TakeBack(50.0f, 51.0f, 2.0f, 1.0f), 0.0f));  // no penalty: nothing taken
		CHECK(Near(TakeBack(50.0f, 51.0f, 2.0f, 0.0f), 1.0f));  // 0%: all of it
		CHECK(Near(TakeBack(std::nanf(""), 51.0f, 2.0f, 0.4f), 0.0f));
		// over a second of regeneration at 3 a second, 40% is what is left
		float magicka = 0.0f, gained = 0.0f;
		for (int i = 0; i < 60; ++i) {
			const float before = magicka;
			magicka += 3.0f * kFrame;  // the game's regeneration
			const float back = TakeBack(before, magicka, 3.0f * kFrame * 2.0f, 0.4f);
			magicka -= back;
			gained = magicka;
		}
		CHECK(Near(gained, 1.2f, 1e-3f));
	}

	// the hand lights: the fading module's scaler, with Heat growing a light the fading module (Illuminated or RELight) also scales
	void HandLights()
	{
		Glow::Scaled s;
		float        v = 1.0f;
		for (int i = 0; i < 100; ++i) {
			v = s.Apply(v, 1.45f);  // a steady light, scaled twice a frame
			v = s.Apply(v, 1.45f);
		}
		CHECK(Near(v, 1.45f));
		CHECK(Near(s.Restore(v), 1.0f));
		CHECK(Near(s.Restore(0.3f), 0.3f));  // someone else wrote since: theirs stays

		// a flickering light (Light Placer rewrites it each frame): ours follows its new value
		Glow::Scaled f;
		bool         follows = true;
		for (int i = 0; i < 200; ++i) {
			const float lp = 1.0f + 0.3f * std::sin(static_cast<float>(i) * 0.7f);
			follows &= Near(f.Apply(lp, 1.3f), lp * 1.3f, 1e-4f);
		}
		CHECK(follows);

		// another plugin scaling the same light the same way: without the guard it would grow to white for ever
		Glow::Scaled ours, theirs;
		float        w = 1.0f;
		for (int i = 0; i < 600; ++i) {
			w = ours.Apply(w, 1.45f);
			w = theirs.Apply(w, 0.9f);
		}
		CHECK(ours.frozen || theirs.frozen);
		CHECK(w < 5.0f && w > 0.2f);  // held, not driven away

		// the factor handed to Illuminated / RELight: only a change goes out, a factor that is no number goes out as 1
		HandFactor::Handed h;
		CHECK(!h.Changed(1.0f));  // each mod starts at 1: nothing to hand on
		CHECK(h.Changed(1.15f) && h.sent == 1.15f);
		int handedOn = 0;
		for (int frame = 0; frame < 600; ++frame) {
			handedOn += h.Changed(1.15f) ? 1 : 0;  // a steady Warm hand for ten seconds of frames
		}
		CHECK(handedOn == 0);
		CHECK(h.Changed(1.3f) && h.Changed(1.0f) && h.sent == 1.0f);
		CHECK(h.Changed(0.35f) && h.Changed(std::numeric_limits<float>::quiet_NaN()) && h.sent == 1.0f);
		CHECK(!h.Changed(std::numeric_limits<float>::infinity()));

		// on inverse-square lighting the cutoff a hand light takes: at the factor 1 it stays; at any factor the light's reach,
		// as the shader works it out (reach^2 = K x 4 fade / cutoff - offset x size^2), is exactly that factor times its own - for a
		// small light and a large one, a dim and a bright one, the hand cooling below 1 too
		CHECK(Near(HandFactor::ReachCutoffFactor(1.0f, 1.0f, 1.2f, 0.2f, 1.414f), 1.0f));
		bool reachFollows = true;
		for (const float factor : { 0.35f, 1.15f, 1.3f, 1.6f, 2.0f }) {
			for (const auto [fade, cutoff, size] : { std::array{ 1.0f, 0.1f, 1.414f }, std::array{ 3.0f, 0.4f, 1.414f }, std::array{ 0.6f, 0.05f, 3.0f } }) {
				const auto reach2 = [size](float a_fade, float a_cutoff) {
					return HandFactor::kIntensity * HandFactor::kIslK * a_fade / a_cutoff - HandFactor::kReachOffset * size * size;
				};
				const float c = cutoff * HandFactor::ReachCutoffFactor(factor, factor, fade, cutoff, size);
				const float want = factor * factor * reach2(fade, cutoff), got = reach2(fade * factor, c);
				reachFollows = reachFollows && reach2(fade, cutoff) > 0.0f && std::abs(got - want) <= 1.0e-3f * want;
			}
		}
		CHECK(reachFollows);
		CHECK(Near(HandFactor::ReachCutoffFactor(2.0f, 2.0f, 1.0f, 0.0f, 1.414f), 0.5f));  // no cutoff: brightness over reach^2
		// our own light's cutoff (CutoffFor): the radius the shader works out from it - sqrt(K (2 x 4 fade - cutoff size^2) /
		// (2 cutoff)), Open Shaders' and Community Shaders 1.4.6's - is the reach asked for, wherever the cutoff is not held
		bool reachAsked = true;
		for (const auto [fade, reach] : { std::array{ 0.9f, 160.0f }, std::array{ 2.4f, 340.0f }, std::array{ 0.5f, 200.0f }, std::array{ 1.2f, 600.0f } }) {
			const float c = HandFactor::CutoffFor(fade, reach, 1.414f);
			const float drawn = std::sqrt(HandFactor::kIslK * (2.0f * HandFactor::kIntensity * fade - c * 1.414f * 1.414f) / (2.0f * c));
			reachAsked = reachAsked && c > 0.01f && c < 0.99f && std::abs(drawn - reach) <= 1.0e-3f * reach;
		}
		CHECK(reachAsked);
		CHECK(HandFactor::CutoffFor(1.0f, 1.0f, 1.414f) == 0.99f && HandFactor::CutoffFor(0.001f, 5000.0f, 1.414f) == 0.01f);
		CHECK(HandFactor::CutoffFor(std::numeric_limits<float>::quiet_NaN(), 100.0f, 1.414f) == 0.99f);
	}

	void SettingsFiles()
	{
		using namespace Plugin;
		Settings s;
		s.enabled = false;
		s.tuning.gain = 2.0f;
		s.tuning.heldGain = 1.5f;
		s.tuning.drain = 20.0f;
		s.tuning.grace = 5.0f;
		s.tuning.perSchool = true;
		s.tuning.sameSchool = 1.0f;
		s.tuning.switchLoss = 50.0f;
		s.tuning.at = { 20.0f, 40.0f, 60.0f };
		s.tuning.bonusPerStage = 0.1f;
		s.tuning.surgeBonus = 0.5f;
		s.boost = Boost::kAll;
		s.tuning.mode = SurgeMode::kKey;
		s.surgeKey = 257;
		s.tuning.burst = 10.0f;
		s.tuning.cooldown = 20.0f;
		s.tuning.slowMagicka = false;
		s.tuning.slowMagickaTo = 0.6f;
		s.tuning.weaker = true;
		s.tuning.weakerBy = 0.3f;
		s.lightGrowth = false;
		s.lightPerStage = 0.3f;
		s.handGlow = false;
		s.bar = false;
		s.arcHeat = true;
		s.arcColors = true;
		s.counts = { true, true };
		s.enemies = true;
		s.debugLog = true;
		s.tuning.heatGate = false;
		s.tuning.gate = Gate::kFocus;
		s.tuning.bandLow = 40.0f;
		s.tuning.redLine = 90.0f;
		s.tuning.heatUp = 1.3f;
		s.tuning.heatDown = 0.8f;
		s.tuning.heatPerCast = 2.0f;
		s.tuning.heatHeld = 4.0f;
		s.tuning.heatSameElement = 0.5f;
		s.tuning.heatDual = 1.0f;
		s.tuning.cool = 0.3f;
		s.tuning.misfire = false;
		s.tuning.misfireDrop = 40.0f;
		s.tuning.backlash = true;
		s.tuning.backlashMagicka = 0.2f;
		s.tuning.focusSeconds = 1.5f;
		s.tuning.bonusOn = false;
		s.impactsGrow = false;
		s.impactGrowth = 0.4f;
		s.redZoneWild = false;
		s.wildness = 1.5f;
		s.surgeFocus = false;
		s.focusFlare = false;
		s.redSparks = false;
		s.handEmbers = false;
		s.smoulder = false;
		s.preset = 2;
		// the menu's file holds the menu's keys and the preset picked; the Advanced Settings file (the shared layout) every
		// number; read back, each gives its own and together they give every setting
		std::stringstream menu;
		SettingsText::WriteMenu(menu, s);
		const auto         advanced = AdvancedSettings::Text(SettingsText::kAdvancedTitle, SettingsText::kAdvancedKnobs, SettingsText::KnobValues(s));
		std::stringstream  menuIn(menu.str());
		Settings           back;
		const auto         r = SettingsText::Read(menuIn, back);
		std::istringstream advancedIn(advanced);
		const auto         ra = AdvancedSettings::Read(advancedIn, SettingsText::kAdvancedKnobs);
		SettingsText::SetKnobs(back, ra.values);
		CHECK(back == s);
		CHECK(r.problems.empty() && ra.warnings.empty() && ra.complete);
		CHECK(r.taken == static_cast<int>(std::size(SettingsText::kMenuKeys)));
		CHECK(menu.str().find("ChargeSpeed") == std::string::npos && menu.str().find("[Settings]\nEnabled=0\nPreset=2\n") != std::string::npos);
		CHECK(advanced.find("Enabled") == std::string::npos && advanced.find("\n[Heat]\n") != std::string::npos);
		// the menu's file as it is written whole, the clash pages' sections behind the settings': each reader takes its own half and says
		// nothing of the other's
		{
			Crossfire::Core::Config clash;
			clash.enabled = false;
			clash.struggle.rally = false;
			const auto               whole = menu.str() + Crossfire::Core::WriteMenu(clash);
			std::istringstream       in(whole);
			Settings                 again;
			const auto               read = SettingsText::Read(in, again);
			Crossfire::Core::Config  clashBack;
			std::vector<std::string> said;
			CHECK(Crossfire::Core::ReadMenu(whole, clashBack, said) && said.empty() && !clashBack.enabled && !clashBack.struggle.rally);
			CHECK(read.problems.empty() && read.taken == r.taken && again.enabled == s.enabled && again.preset == 2);
		}
		// the words people write, the last of two lines, a value held at its range's end said, a number put here told where it belongs
		{
			std::istringstream in("[Settings]\nEnabled=off\nMisfire=TRUE\nMisfire=no\nBoost=yes\nPreset=yes\nPreset=9\nHeatUp=120\nVisualPick=3\n");
			Settings           again;
			const auto         read = SettingsText::Read(in, again);
			CHECK(!again.enabled && !again.tuning.misfire && again.boost == Heat::Boost::kAll && again.preset == 2);
			CHECK(read.problems.size() == 4 && read.problems[0] == "Preset=yes: not a whole number; the default stays" && read.problems[1] == "Preset=9: not a value it takes; 2 is used");
			CHECK(read.problems[2].find("Advanced Settings.ini") != std::string::npos);
			std::string flood = "[Settings]\n";
			for (int i = 0; i < 500; ++i) {
				flood += std::string(300, 'x') + "=1\n";
			}
			std::istringstream many(flood);
			const auto         capped = SettingsText::Read(many, again);
			CHECK(capped.problems.size() == IniText::kMostProblems + 1 && capped.problems[0].size() < 100);
		}
		CHECK(advanced.find("; How fast Heat climbs, in percent. The Difficulty preset sets it unless a file changes it.\nHeatUp ") != std::string::npos);
		CHECK(advanced.find("HeatUp          = 130   ; default 100 - range 25 to 300\n") != std::string::npos);  // each line explained
		Settings           fromAdvanced;                                                                         // the advanced file's text through the menu's reader: nothing taken, nothing reported
		std::istringstream advancedOnly(advanced);
		const auto         rAdvancedOnly = SettingsText::Read(advancedOnly, fromAdvanced);
		CHECK(fromAdvanced == Settings{} && rAdvancedOnly.taken == 0 && rAdvancedOnly.problems.empty());

		// the two tables agree: one knob per number, its default and range those of the key's own setter, its section one of
		// the shared layout's (AdvancedLayout::kOrder), in the order a player thinks
		CHECK(std::size(SettingsText::kAdvancedKeys) == SettingsText::kKnobCount);
		{
			bool same = true;
			for (const auto& k : SettingsText::kAdvancedKnobs) {
				const auto* key = IniText::Find(std::span<const SettingsText::Key>(SettingsText::kAdvancedKeys), k.key);
				Settings    lo, hi;
				if (key) {
					key->set(lo, static_cast<int>(k.lo) - 1000);
					key->set(hi, static_cast<int>(k.hi) + 1000);
				}
				// a switch's setter takes any number but 0 as on: its low end is read at 0
				if (key && k.lo == 0.0f && k.hi == 1.0f) {
					key->set(lo, 0);
				}
				same = same && key && static_cast<float>(key->get(Settings{})) == k.def && static_cast<float>(key->get(lo)) == k.lo &&
				       static_cast<float>(key->get(hi)) == k.hi && AdvancedLayout::Rank(k.section) < AdvancedLayout::kOrder.size();
			}
			CHECK(same);
		}
		CHECK(SettingsText::KnobIndex("heatup") == SettingsText::KnobIndex("HeatUp") && SettingsText::KnobIndex("Enabled") == SettingsText::kKnobCount);
		{
			Settings round;
			SettingsText::SetKnobs(round, SettingsText::KnobValues(Settings{}));
			CHECK(round == Settings{});
		}
		AdvancedSettingsChecks::Run(Check);
		// every line of the file, the clashes' numbers with it: notes, ranges and defaults hold, and no key stands in two sections (a key
		// under a wrong section is still found)
		AdvancedSettingsChecks::Table(Check, SettingsText::Lines());
		{
			std::set<std::string> once;
			bool                  known = true;
			for (const auto& k : SettingsText::Lines()) {
				once.insert(AdvancedSettings::Detail::Lower(k.key));
				known = known && AdvancedLayout::Rank(k.section) < AdvancedLayout::kOrder.size();
			}
			CHECK(known && once.size() == SettingsText::kLineCount);
			// a preset's number under the player's own line, a clash number beside them: each file's lines land where they belong
			auto       values = AdvancedSettings::Defaults(SettingsText::Lines());
			const auto custom = SettingsText::CustomOver("[Heat]\nHeatUp=150\n[Struggle]\nPushTime=9.5\n[Clashes]\nWeakenDamage=off\n", values);
			CHECK(values.size() == SettingsText::kLineCount && custom[SettingsText::KnobIndex("HeatUp")] && std::ranges::count(custom, true) == 3);
			Crossfire::Core::Config clash;
			Crossfire::Core::SetNumbers(clash, std::span<const float>(values).subspan(SettingsText::kKnobCount));
			CHECK(clash.struggle.pushTime == 9.5f && !clash.weakenDamage && clash.maxDistance == Crossfire::Core::Config{}.maxDistance);
			Settings aedra;
			SettingsText::SetKnobs(aedra, SettingsText::WithPreset(values, custom, 2));
			CHECK(aedra.tuning.heatUp == 1.5f && aedra.tuning.heatDown == 0.8f);
		}

		// the advanced files read again while the game runs: what is changed during the read stays, a preset picked after it goes over it
		{
			const auto band = SettingsText::KnobIndex("BandLow"), volume = SettingsText::KnobIndex("SoundVolume");
			const bool known = band < SettingsText::kKnobCount && volume < SettingsText::kKnobCount;
			CHECK(known);
			if (known) {
				const std::vector<float>         was(SettingsText::kKnobCount, 1.0f), fresh(SettingsText::kKnobCount, 2.0f), picked(SettingsText::kKnobCount, 3.0f);
				const std::vector<std::uint64_t> none(SettingsText::kKnobCount, 0);
				const auto                       after = [&](const SettingsText::Reload& a_r) { return SettingsText::AfterReload(a_r, fresh, picked); };
				SettingsText::Reload             reload{ .now = was, .before = was, .edits = none, .editsBefore = none, .pick = 5, .pickBefore = 5 };
				CHECK(after(reload) == fresh);  // nothing touched: the files' values
				reload.now[band] = 7.0f;
				reload.edits[band] = 6;
				CHECK(after(reload)[band] == 7.0f && after(reload)[volume] == 2.0f);  // edited: it stays, the rest is the files'
				reload.now[band] = 1.0f;
				CHECK(after(reload)[band] == 1.0f);  // edited back to where it began: still the player's
				reload.pick = 7;
				reload.now[band] = 3.0f;
				CHECK(after(reload)[band] == 2.0f);  // a preset picked after the edit: worked out again on the new files
				reload.pick = 6;
				reload.edits[band] = 7;
				reload.now[band] = 8.0f;
				CHECK(after(reload)[band] == 8.0f);  // edited after the pick: it stays
				reload.now[band] = 3.0f;
				CHECK(after(reload)[band] == 3.0f);  // ... also when it is the very value the pick gave
				reload.edits[volume] = 6;
				reload.pick = 9;
				reload.now[volume] = 3.0f;
				CHECK(after(reload)[volume] == 3.0f);  // no preset names it: a pick never takes the edit away
				reload = { .now = was, .before = was, .edits = none, .editsBefore = none, .pick = 5, .pickBefore = 5 };
				reload.now[volume] = 9.0f;
				CHECK(after(reload)[volume] == 9.0f);  // changed with no edit counted: it stays
				reload.now.resize(1);
				CHECK(after(reload) == fresh);  // lists of different lengths: never read past an end
			}
		}

		// the order a number is settled in (the master's ruling, framework section 8): the shipped default, the preset picked,
		// the player's own line - one in the Custom file (even at the default's value) or one changed in the shipped file
		{
			auto              files = AdvancedSettings::Defaults(SettingsText::kAdvancedKnobs);
			std::vector<bool> custom(SettingsText::kKnobCount, false);
			const auto        band = SettingsText::KnobIndex("BandLow"), charge = SettingsText::KnobIndex("ChargeSpeed");
			const auto        red = SettingsText::KnobIndex("RedLine"), marks = SettingsText::KnobIndex("MarkMax");
			// a knob gone from the table is named here, never read past the end below
			const bool known = band < SettingsText::kKnobCount && charge < SettingsText::kKnobCount && red < SettingsText::kKnobCount &&
			                   marks < SettingsText::kKnobCount;
			CHECK(known);
			if (known) {
				files[band] = 40.0f;
				custom[charge] = true;
				const auto aedra = SettingsText::WithPreset(files, custom, 2);
				CHECK(aedra[band] == 40.0f && aedra[charge] == 100.0f && aedra[red] == 80.0f && aedra[marks] == 6.0f);
				CHECK(SettingsText::WithPreset(files, custom, 99) == files);  // no such preset: the files as they are
				// the values and the set from one read: the same knobs set, their numbers laid over the files, the rest untouched
				const std::string_view sameFile = "[Heat]\nRedLine = 70\n[Surge]\nChargeSpeed = 9999\nNope = 1\nBandLow = many\n";
				auto                   over = files;
				const auto             setOver = SettingsText::CustomOver(sameFile, over);
				CHECK(setOver[red] && setOver[charge] && !setOver[band] && std::ranges::count(setOver, true) == 2);
				CHECK(over[red] == 70.0f && over[band] == files[band] && over[marks] == files[marks] && over[charge] != files[charge]);
				// a preset picked in the game goes over the files as last read the same way
				Settings picked;
				SettingsText::ApplyPreset(picked, 2, files, custom);
				CHECK(picked.preset == 2 && Near(picked.tuning.bandLow, 40.0f) && Near(picked.tuning.gain, 1.0f) && Near(picked.tuning.redLine, 80.0f) &&
					  picked.tuning.backlash && picked.enemies);
			}
		}

		// a hand-edited menu file: a value clamped, a key that is not whole kept at its default, a number of the Advanced
		// Settings file put here and an unknown key both skipped and reported (the number with the file it belongs in)
		std::istringstream edited("[Settings]\nChargeSpeed=130\nSurge=5\nSurgeKey=-4\nPreset=1.5\nNope=3\nHandGlow=7\n");
		Settings           e;
		const auto         re = SettingsText::Read(edited, e);
		CHECK(Near(e.tuning.gain, 1.0f));
		CHECK(e.tuning.mode == SurgeMode::kOff);
		CHECK(e.surgeKey == 0);
		CHECK(e.preset == Settings{}.preset);
		CHECK(e.handGlow);
		CHECK(re.problems.size() == 6 && re.taken == 3);  // three skipped, three held at the end of their range
		CHECK(std::ranges::count_if(re.problems, [](const std::string& p) { return p.starts_with("ChargeSpeed: a number of Crossfire - Advanced Settings.ini"); }) == 1);

		// the menu's keys count in [Settings] (any case) alone; every other section - another mod's, a number's - is left alone
		std::istringstream sections("[settings]\nHandGlow=0\nNope=1\n[Heat]\nRedLine=70\nHandGlow=1\n[Someone Else]\nNope=2\n");
		Settings           sec;
		const auto         rsec = SettingsText::Read(sections, sec);
		CHECK(!sec.handGlow && sec.tuning.redLine == Settings{}.tuning.redLine);
		CHECK(rsec.problems.size() == 1 && rsec.taken == 1);

		// the old names (Blazing is Overheating, the one meter's gain speed is the Surge bar's) are gone from every table
		Settings o;
		CHECK(!SettingsText::Apply(o, "BlazingAt", 70) && !SettingsText::Apply(o, "GainSpeed", 300) && o == Settings{});
		const std::string all = menu.str() + advanced;
		CHECK(all.find("OverheatingAt ") != std::string::npos && all.find("Blazing") == std::string::npos && all.find("GainSpeed") == std::string::npos);
		CHECK(StageName(Stage::kOverheating) == "Overheating");
		CHECK(SettingsText::Apply(o, "FocusMs", 99999) && Near(o.tuning.focusSeconds, 5.0f));
		CHECK(SettingsText::Apply(o, "Gate", 7) && o.tuning.gate == Gate::kFocus);
		CHECK(SettingsText::Apply(o, "BandLow", -10) && Near(o.tuning.bandLow, 0.0f));

		// the presets, easy to hard: the defaults ARE Dragonborn; each lands on itself; one changed value reads Custom
		CHECK(std::size(SettingsText::kPresets) == 3);
		CHECK(std::string(SettingsText::kPresets[0].name) == "Milk Drinker" && std::string(SettingsText::kPresets[1].name) == "Dragonborn" &&
			  std::string(SettingsText::kPresets[2].name) == "Aedra");
		CHECK(SettingsText::PresetOf(Settings{}) == std::optional<std::size_t>{ 1 });
		for (std::size_t i = 0; i < 3; ++i) {
			Settings p;
			p.tuning.burst = 29.0f;  // any start point
			SettingsText::ApplyPreset(p, i);
			CHECK(SettingsText::PresetOf(p) == std::optional<std::size_t>{ i } && p.preset == static_cast<int>(i));
			for (const auto& [key, value] : SettingsText::kPresets[i].values) {
				Settings probe;
				CHECK(SettingsText::Apply(probe, key, value));  // every key is a real one
			}
			for (std::size_t j = 0; j < SettingsText::kPresets[i].values.size(); ++j) {  // the same keys, in the same order, in all three
				CHECK(std::string(SettingsText::kPresets[i].values[j].first) == SettingsText::kPresets[0].values[j].first);
			}
		}
		Settings milk;
		SettingsText::ApplyPreset(milk, 0);
		CHECK(milk.tuning.gate == Gate::kVent && !milk.tuning.misfire && Near(milk.tuning.heatUp, 0.7f) && Near(milk.tuning.heatDown, 1.3f) &&
			  Near(milk.tuning.gain, 1.3f) && Near(milk.tuning.burst, 8.0f) && Near(milk.tuning.cooldown, 6.0f) && !milk.tuning.slowMagicka && !milk.tuning.weaker);
		Settings aedra;
		SettingsText::ApplyPreset(aedra, 2);
		CHECK(aedra.tuning.gate == Gate::kSweetSpot && Near(aedra.tuning.bandLow, 60.0f) && Near(aedra.tuning.redLine, 80.0f) && aedra.tuning.backlash &&
			  Near(aedra.tuning.slowMagickaTo, 0.25f) && aedra.tuning.weaker && aedra.enemies && Near(aedra.tuning.burst, 5.0f) && Near(aedra.tuning.cooldown, 14.0f));
		CHECK(Near(milk.tuning.bonusPerStage, aedra.tuning.bonusPerStage) && Near(milk.tuning.surgeBonus, aedra.tuning.surgeBonus));  // the same reward
		aedra.tuning.heatUp = 1.2f;
		CHECK(!SettingsText::PresetOf(aedra).has_value());  // Custom
		SettingsText::ApplyPreset(aedra, 99);               // out of range: nothing changes
		CHECK(!SettingsText::PresetOf(aedra).has_value());

		// the Visual preset: Full turns every effect on; Performance turns off what [Performance] names (by default the costly ones)
		CHECK(std::size(kVisuals) == 21 && !kVisuals[14].clash && kVisuals[15].clash && kVisuals[20].clash);
		for (const auto& v : kVisuals) {
			Settings probe;
			CHECK(v.clash || SettingsText::Apply(probe, v.key, 0));  // every switch of this file is a real key
		}
		constexpr std::array<bool, 6> kAllOn{ true, true, true, true, true, true }, kAllOff{ false, false, false, false, false, false };
		CHECK(SettingsText::VisualsOf(Settings{}, kAllOn) == std::optional<int>{ 0 });  // the defaults are Full
		Settings vis;
		SettingsText::ApplyVisuals(vis, true);
		CHECK(!vis.impactsGrow && !vis.focusFlare && !vis.redSparks && vis.spellGrowth && vis.marks && vis.handGlow && vis.lightGrowth);
		CHECK(!vis.handEmbers && !vis.handAfterglow && !vis.hitAfterglow && !vis.smoulder);  // the lingering effects are Performance's too
		CHECK(vis.burnoutSteam && vis.burnoutFlicker);                                       // a few puffs once: kept in Performance
		CHECK(SettingsText::ClashVisuals(vis, true) == kAllOff);
		CHECK(SettingsText::VisualsOf(vis, kAllOff) == std::optional<int>{ 1 });
		CHECK(!SettingsText::VisualsOf(vis, std::array<bool, 6>{ true, false, false, false, false, false }).has_value());  // one turned back on: Custom
		SettingsText::ApplyVisuals(vis, false);
		CHECK(SettingsText::ClashVisuals(vis, false) == kAllOn && SettingsText::VisualsOf(vis, kAllOn) == std::optional<int>{ 0 });
		CHECK(SettingsText::Apply(vis, "PerformanceClashLight", 0) && SettingsText::Apply(vis, "PerformanceMarks", 1));
		SettingsText::ApplyVisuals(vis, true);
		CHECK(!vis.marks && !vis.focusFlare && vis.handGlow);
		const std::array<bool, 6> lightKept{ false, true, false, false, false, false };
		CHECK(SettingsText::ClashVisuals(vis, true) == lightKept && SettingsText::VisualsOf(vis, lightKept) == std::optional<int>{ 1 });

		CHECK(SettingsText::KeyName(34) == "G");
		CHECK(SettingsText::KeyName(2) == "1");
		CHECK(SettingsText::KeyName(11) == "0");
		CHECK(SettingsText::KeyName(256) == "Left Mouse Button" && SettingsText::KeyName(259) == "Mouse button 4" && SettingsText::KeyName(76) == "Num 5" && SettingsText::KeyName(43) == "\\");
		CHECK(SettingsText::KeyName(270) == "Start" && SettingsText::KeyName(276) == "A Button" && SettingsText::KeyName(281) == "Right Trigger");
		{
			// every pad code has its name and its way back to the game's own id; every name is there once
			std::set<std::string> once;
			for (const auto& k : SettingsText::kKeyNames) {
				once.insert(k.name);
			}
			CHECK(once.size() == std::size(SettingsText::kKeyNames));
			for (int code = 266; code <= 281; ++code) {
				CHECK(SettingsText::GamepadCode(SettingsText::GamepadId(code)) == code && !SettingsText::KeyName(code).starts_with("Gamepad"));
			}
			CHECK(SettingsText::GamepadId(265) == 0 && SettingsText::GamepadId(282) == 0 && SettingsText::GamepadId(34) == 0);
			// what makes a preset custom, by its name in the files
			Settings custom;
			CHECK(SettingsText::FirstOff(custom) == nullptr);
			custom.tuning.burst = 9.0f;
			CHECK(std::string_view(SettingsText::FirstOff(custom)) == "BurstSeconds");
			custom.preset = 0;
			CHECK(std::string_view(SettingsText::FirstOff(custom)) == "Gate");
		}
		CHECK(SettingsText::KeyName(0) == "none");

		// gamepad buttons in SKSE's numbering: the XInput masks (0x0400 and 0x0800 are not buttons), then the triggers' ids
		CHECK(SettingsText::GamepadCode(0x0001) == 266);  // d-pad up
		CHECK(SettingsText::GamepadCode(0x0010) == 270);  // Start
		CHECK(SettingsText::GamepadCode(0x0200) == 275);  // right shoulder
		CHECK(SettingsText::GamepadCode(0x1000) == 276);  // A
		CHECK(SettingsText::GamepadCode(0x8000) == 279);  // Y
		CHECK(SettingsText::GamepadCode(0x0009) == 280);  // left trigger
		CHECK(SettingsText::GamepadCode(0x000A) == 281);  // right trigger
		CHECK(SettingsText::GamepadCode(0x0400) == -1);
		CHECK(SettingsText::GamepadCode(0) == -1);
		CHECK(SettingsText::GamepadCode(0x0003) == -1);
		static_assert(SettingsText::GamepadCode(0x2000) == 277);  // B, worked out at compile time

		// the Advanced Settings file that ships is exactly what the plugin writes for the built-in defaults (made with ADVANCED_DEFAULTS_WRITE
		// set), and reads back to them; the menu's file is the player's and ships in no download
		std::string here = __FILE__;
		here = here.substr(0, here.find_last_of("/\\") + 1);
		AdvancedSettingsChecks::Shipped(Check, here + "../package/SKSE/Plugins", SettingsText::kAdvancedTitle, SettingsText::Lines(), SettingsText::kResetNote, true);
		CHECK(!std::filesystem::exists(here + "../package/SKSE/Plugins/Crossfire.ini") && !std::filesystem::exists(here + "../package/SKSE/Plugins/Crossfire Clashes.ini"));
		std::ifstream shippedAdvanced(AdvancedSettings::MainPath(here + "../package/SKSE/Plugins", SettingsText::kAdvancedTitle), std::ios::binary);
		const auto    rShipped = AdvancedSettings::Read(shippedAdvanced, SettingsText::Lines());
		CHECK(rShipped.complete && rShipped.warnings.empty() && rShipped.values == AdvancedSettings::Defaults(SettingsText::Lines()));
		Settings fromFile;
		SettingsText::SetKnobs(fromFile, SettingsText::WithPreset(rShipped.values, std::vector<bool>(SettingsText::kLineCount, false), static_cast<std::size_t>(fromFile.preset)));
		CHECK(fromFile == Settings{});
	}

	// ------------------------------------------------------------------ the overcharge on the spells (Surge.h)
	void Overcharge()
	{
		using Surge::Phase;
		// the burnout dip: down at the start, whole again at the end, rising the whole way
		// the 1 % steps a grown model is kept at: the same step writes nothing again
		CHECK(Surge::SizeStep(1.0f) == 100 && Surge::SizeStep(1.004f) == 100 && Surge::SizeStep(1.006f) == 101);
		CHECK(Surge::SizeStep(2.0f) == 200 && Surge::SizeStep(0.0f) == 0 && Surge::SizeStep(-1.0f) == 0);
		CHECK(Surge::SizeStep(std::nanf("")) == -1 && Surge::SizeStep(1e30f) == 10000);
		// what lingers: from its stage up by the Heat, and through all of Surge at its strongest, its Heat spent or not
		CHECK(Near(Surge::Lingers(Phase::kBuilding, 0.25f, 0.25f), 0.0f) && Near(Surge::Lingers(Phase::kBuilding, 0.625f, 0.25f), 0.5f) && Near(Surge::Lingers(Phase::kBuilding, 1.0f, 0.25f), 1.0f));
		CHECK(Near(Surge::Lingers(Phase::kSurge, 0.0f, 0.5f), 1.0f) && Near(Surge::Lingers(Phase::kBurnout, 0.0f, 0.5f), 0.0f));
		CHECK(Near(Surge::Lingers(Phase::kBuilding, 1.0f, 1.0f), 0.0f) && Near(Surge::Lingers(Phase::kBuilding, std::nanf(""), 0.5f), 0.0f));
		// the Heat bar's four pieces are its stages, at the lines as shipped and as a player moved them
		{
			Heat::Tuning lines;
			CHECK(Near(Heat::StageShare(25.0f, lines), 0.25f) && Near(Heat::StageShare(50.0f, lines), 0.5f) && Near(Heat::StageShare(75.0f, lines), 0.75f) && Near(Heat::StageShare(60.0f, lines), 0.6f));
			lines.at[0] = 10.0f;
			lines.at[1] = 60.0f;
			lines.at[2] = 90.0f;
			CHECK(Near(Heat::StageShare(5.0f, lines), 0.125f) && Near(Heat::StageShare(10.0f, lines), 0.25f) && Near(Heat::StageShare(35.0f, lines), 0.375f) && Near(Heat::StageShare(95.0f, lines), 0.875f));
			CHECK(Near(Heat::StageShare(0.0f, lines), 0.0f) && Near(Heat::StageShare(100.0f, lines), 1.0f) && Near(Heat::StageShare(1e9f, lines), 1.0f) && Near(Heat::StageShare(std::nanf(""), lines), 0.0f));
			lines.at[0] = lines.at[1] = lines.at[2] = 50.0f;  // lines on each other: still a share, never a number that is none
			float last = 0.0f;
			for (float h = 0.0f; h <= 100.0f; h += 0.5f) {
				const float share = Heat::StageShare(h, lines);
				CHECK(std::isfinite(share) && share >= last && share <= 1.0f);
				last = share;
			}
			// a bonus that is no number is none
			Heat::Tuning broken;
			broken.surgeBonus = broken.bonusPerStage = std::nanf("");
			CHECK(Heat::StageBonus(broken, Heat::Stage::kSurge) == 1.0f && Heat::StageBonus(broken, Heat::Stage::kHot) == 1.0f);
		}
		CHECK(Near(Surge::BurnoutDip(1.0f), Surge::kDipFloor));
		CHECK(Near(Surge::BurnoutDip(0.0f), 1.0f));
		CHECK(Near(Surge::BurnoutDip(0.5f), (1.0f + Surge::kDipFloor) / 2.0f));
		for (float l = 1.0f; l > 0.0f; l -= 0.05f) {
			CHECK(Surge::BurnoutDip(l - 0.05f) >= Surge::BurnoutDip(l));
		}
		CHECK(Near(Surge::BurnoutDip(std::numeric_limits<float>::quiet_NaN()), 1.0f));
		CHECK(Near(Surge::BurnoutDip(-3.0f), 1.0f) && Near(Surge::BurnoutDip(9.0f), Surge::kDipFloor));
		// ferocity follows the size; easing never jumps or overshoots
		CHECK(Near(Surge::Ferocity(1.0f), 1.0f) && Near(Surge::Ferocity(2.0f), 1.6f) && Near(Surge::Ferocity(std::nanf("")), 1.0f));
		float v = 1.0f;
		for (int i = 0; i < 30; ++i) {
			const float next = Surge::Ease(v, 2.0f, 6.0f, 1.0f / 60.0f);
			CHECK(next >= v && next <= 2.0f);
			v = next;
		}
		CHECK(v > 1.9f && v < 2.0f);
		CHECK(Near(Surge::Ease(1.3f, 2.0f, 6.0f, 0.0f), 1.3f) && Near(Surge::Ease(std::nanf(""), 2.0f, 6.0f, 0.1f), 2.0f));
		// the sputter: out about four times in five at the burnout's start, about half at its middle, never at its end
		const auto share = [](float a_left, std::uint32_t a_seed) {
			int shows = 0;
			for (int i = 0; i < 2000; ++i) {
				shows += Surge::Shows(static_cast<float>(i) / 16.0f, a_left, a_seed) ? 1 : 0;
			}
			return static_cast<float>(shows) / 2000.0f;
		};
		CHECK(share(1.0f, 7u) > 0.12f && share(1.0f, 7u) < 0.28f);
		CHECK(share(0.5f, 7u) > 0.5f && share(0.5f, 7u) < 0.7f);
		CHECK(Near(share(0.0f, 7u), 1.0f) && Near(share(0.04f, 7u), 1.0f));
		int differ = 0;  // two hands do not sputter in step
		for (int i = 0; i < 200; ++i) {
			differ += Surge::Shows(static_cast<float>(i) / 16.0f, 1.0f, 1u) != Surge::Shows(static_cast<float>(i) / 16.0f, 1.0f, 2u) ? 1 : 0;
		}
		CHECK(differ > 20);
		CHECK(Surge::Shows(std::nanf(""), std::nanf(""), 3u));
		CHECK(Near(Surge::LightWhen(true), 1.0f) && Surge::LightWhen(false) < 0.2f);

		// the spells' own size follows the bar: normal empty, slow at first, double full and through Surge, 1 in burnout
		CHECK(Near(Surge::Growth(Phase::kBuilding, 0.0f, 1.0f), 1.0f));
		CHECK(Near(Surge::Growth(Phase::kBuilding, 0.5f, 1.0f), 1.5f));
		CHECK(Near(Surge::Growth(Phase::kBuilding, 1.0f, 1.0f), 2.0f));
		CHECK(Surge::Growth(Phase::kBuilding, 0.2f, 1.0f) < 1.2f);
		for (float f = 0.0f; f < 1.0f; f += 0.05f) {
			CHECK(Surge::Growth(Phase::kBuilding, f + 0.05f, 1.0f) >= Surge::Growth(Phase::kBuilding, f, 1.0f));
		}
		CHECK(Near(Surge::Growth(Phase::kSurge, 0.0f, 1.0f), 2.0f) && Near(Surge::Growth(Phase::kBurnout, 1.0f, 1.0f), 1.0f));
		CHECK(Near(Surge::Growth(Phase::kSurge, 1.0f, 50.0f), 3.0f) && Near(Surge::Growth(Phase::kBuilding, 1.0f, 0.0f), 1.0f));
		CHECK(Near(Surge::Growth(Phase::kBuilding, std::nanf(""), std::nanf("")), 1.0f));
		// an explosion or hazard keeps its share of the growth it was made at, never smaller than the game made it
		CHECK(Near(Surge::ImpactSize(2.0f, 0.75f), 1.75f) && Near(Surge::ImpactSize(2.0f, 9.0f), 2.0f));
		CHECK(Near(Surge::ImpactSize(0.5f, 1.0f), 1.0f) && Near(Surge::ImpactSize(std::nanf(""), std::nanf("")), 1.0f));
		// the first-person cap: only in first person, only a growth past it; a shrink and third person untouched
		CHECK(Near(Surge::HandSize(1.75f, true, 0.5f), 1.5f) && Near(Surge::HandSize(1.75f, false, 0.5f), 1.75f));
		CHECK(Near(Surge::HandSize(1.2f, true, 0.5f), 1.2f) && Near(Surge::HandSize(0.6f, true, 0.0f), 0.6f) && Near(Surge::HandSize(2.5f, true, 0.0f), 1.0f));
		CHECK(Near(Surge::HandSize(3.0f, true, 2.0f), 3.0f) && Near(Surge::HandSize(2.5f, true, std::nanf("")), 1.0f) && Near(Surge::HandSize(2.0f, true, 9.0f), 2.0f));
		CHECK(Near(Surge::HandSize(3.9f, true, 2.0f), 3.9f) && Near(Surge::HandSize(3.9f, true, 1.99f), 2.99f));
		// a ward before any cast feeds Restoration's own bar (per-school bars), which then shows it
		{
			Tuning per;
			per.perSchool = true;
			Meter m;
			m.Absorb(per, 20.0f);
			CHECK(Near(m.ChargeOf(per, School::kRestoration), 10.0f) && Near(m.Charge(per), 10.0f));
			// blocking is no cast: the first cast after it gets no same-school bonus and loses nothing to a switch
			for (const auto school : { School::kRestoration, School::kDestruction }) {
				Tuning one;
				Meter  fed, cast;
				fed.Absorb(one, 20.0f);
				fed.Cast(one, school, 50.0f);
				cast.Cast(one, school, 50.0f);
				CHECK(Near(fed.Charge(one), 10.0f + cast.Charge(one)) && Near(fed.HeatNow(), cast.HeatNow()));
			}
		}
		// the presets' size tiers: Subtle, Balanced (the default, Dragonborn's), Intense - each preset's spells at a full bar
		{
			const auto growthAt = [](std::size_t a_preset) {
				Plugin::Settings p;
				Plugin::SettingsText::ApplyPreset(p, a_preset);
				return Surge::Growth(Phase::kSurge, 1.0f, p.growthMax);
			};
			CHECK(Near(growthAt(0), 1.25f) && Near(growthAt(1), 1.75f) && Near(growthAt(2), 2.5f) && Near(Plugin::Settings{}.growthMax, 0.75f));
			CHECK(Near(Plugin::Settings{}.firstPersonGrowth, 0.5f));
		}
		// the red zone: nothing out of it, 0.35 at the red line, 1 at a full bar, scaled by the Wildness setting
		CHECK(Near(Surge::RedDepth(false, 1.0f, 0.85f, 1.0f), 0.0f));
		CHECK(Near(Surge::RedDepth(true, 0.85f, 0.85f, 1.0f), 0.35f) && Near(Surge::RedDepth(true, 1.0f, 0.85f, 1.0f), 1.0f));
		CHECK(Near(Surge::RedDepth(true, 1.0f, 0.85f, 2.0f), 2.0f) && Near(Surge::RedDepth(true, 1.0f, 0.85f, 0.0f), 0.0f));
		CHECK(Near(Surge::RedDepth(true, std::nanf(""), std::nanf(""), std::nanf("")), 0.0f));
		// wild: calm with none; at its deepest it pulses, races, stalls and blinks out about one step in five, the hands apart
		const auto still = Surge::WildAt(1.0f, 0.0f, 1u);
		CHECK(Near(still.size, 1.0f) && Near(still.speed, 1.0f) && still.shows);
		int out = 0, swells = 0, dips = 0, races = 0, stalls = 0, apart = 0;
		for (int i = 0; i < 2400; ++i) {
			const float t = static_cast<float>(i) / 12.0f;
			const auto  w = Surge::WildAt(t, 2.0f, 7u);
			CHECK(w.size >= 0.75f && w.size <= 1.61f && w.speed >= 0.15f && w.speed <= 3.41f);
			out += w.shows ? 0 : 1;
			swells += w.size > 1.05f ? 1 : 0;
			dips += w.size < 0.98f ? 1 : 0;
			races += w.speed > 1.2f ? 1 : 0;
			stalls += w.speed < 0.8f ? 1 : 0;
			apart += Surge::WildAt(t, 1.0f, 1u).size != Surge::WildAt(t, 1.0f, 2u).size ? 1 : 0;
		}
		CHECK(out > 300 && out < 660);
		CHECK(swells > 400 && dips > 1100 && races > 800 && stalls > 700);
		CHECK(apart > 2000);
		const auto steady = Surge::WildAt(0.34f, 1.0f, 3u);  // one step holds for a twelfth of a second (0.333 to 0.417)
		CHECK(Near(Surge::WildAt(0.41f, 1.0f, 3u).size, steady.size));
		CHECK(Surge::WildAt(std::nanf(""), std::nanf(""), 3u).shows);
		// the hand light in the red zone: a flare with each swell, a dim ember while the spell blinks out
		CHECK(Near(Surge::WildLight({ 1.3f, 1.0f, true }), 1.6f));
		CHECK(Near(Surge::WildLight({ 0.9f, 1.0f, true }), 1.0f));
		CHECK(Near(Surge::WildLight({ 1.3f, 1.0f, false }), 0.35f));
		CHECK(Near(Surge::WildLight({ std::nanf(""), 1.0f, true }), 1.0f));
		// the focus: drawn in to 0.6 at 0.2 s, swelled past it to 1.15 at 0.4 s, steady from 0.6 s
		CHECK(Near(Surge::FocusPull(0.0f), 1.0f) && Near(Surge::FocusPull(0.2f), 0.6f) && Near(Surge::FocusPull(0.4f), 1.15f));
		CHECK(Near(Surge::FocusPull(Surge::kFocusSeconds), 1.0f) && Near(Surge::FocusPull(5.0f), 1.0f) && Near(Surge::FocusPull(-1.0f), 1.0f));
		CHECK(Surge::FocusPull(0.1f) < 1.0f && Surge::FocusPull(0.1f) > 0.6f && Surge::FocusPull(0.5f) > 1.0f);
		CHECK(Near(Surge::FocusPull(std::nanf("")), 1.0f));
		// a new speed keeps a controller's clock where it stood: frequency x time + phase is the same before and after,
		// however long the controller has run (a held stream after minutes of play), through a run of red-zone steps
		for (const float at : { 0.5f, 19.0f, 3600.0f }) {
			float phase = 0.25f, freq = 1.0f;
			for (const float next : { 2.2f, 0.15f, 1.6f, 1.0f }) {
				const float before = freq * at + phase;
				phase = Surge::RetimedPhase(phase, at, freq, next);
				freq = next;
				CHECK(std::abs(freq * at + phase - before) <= 1e-3f * std::max(1.0f, at));
			}
		}
		CHECK(Near(Surge::RetimedPhase(0.5f, std::nanf(""), 1.0f, 2.0f), 0.5f));
	}

	// ------------------------------------------------------------------ the scorch and frost marks (Marks.h)
	void ScorchMarks()
	{
		Marks::Rules               r;  // 6 alive, 8 s, merge 60, radius 80, tick 0.5
		Marks::Pool                pool;
		std::vector<std::uint32_t> ended;
		std::vector<Marks::Due>    ticked;

		// a mark's next change is its next hurt, then its end; with none, the largest float
		{
			Marks::Pool timed;
			CHECK(timed.SecondsToNext(r) == std::numeric_limits<float>::max());
			timed.Add({ 0, 0, 0 }, 1, r);
			CHECK(Near(timed.SecondsToNext(r), 0.5f));
			std::vector<std::uint32_t> e;
			std::vector<Marks::Due>    t;
			timed.Advance(0.2f, r, e, t);
			CHECK(Near(timed.SecondsToNext(r), 0.3f));
			// a life of 7.75 s: its last hurt (7.5 s) does not fall on its end, where float rounding alone would decide it
			Marks::Rules life = r;
			life.life = 7.75f;
			// one pool advanced every frame, one asleep between its changes (woken on the first frame past the wait, as the meters'
			// timer does, the whole span then handed to AdvanceSpan): the same hurts, the same end - at 60 fps and at 7 fps
			const auto run = [&](bool a_sleep, float a_frame, int& a_hurts, float& a_endedAt) {
				Marks::Pool p;
				p.Add({ 0, 0, 0 }, 1, life);
				float clock = 0.0f, slept = 0.0f, wait = 0.0f;
				int   wakes = 0;
				while (!p.All().empty() && clock < 20.0f) {
					clock += a_frame;
					slept += a_frame;
					if (a_sleep && slept < wait) {
						continue;
					}
					std::vector<std::uint32_t> en;
					std::vector<Marks::Due>    ti;
					p.AdvanceSpan(slept, life, en, ti);
					++wakes;
					a_hurts += static_cast<int>(ti.size());
					if (!en.empty()) {
						a_endedAt = clock;
					}
					slept = 0.0f;
					wait = p.SecondsToNext(life);
				}
				return wakes;
			};
			for (const float frame : { 1.0f / 60.0f, 1.0f / 7.0f }) {
				int       hurtsEvery = 0, hurtsAsleep = 0;
				float     endEvery = 0.0f, endAsleep = 0.0f;
				const int every = run(false, frame, hurtsEvery, endEvery);
				const int asleep = run(true, frame, hurtsAsleep, endAsleep);
				CHECK(hurtsEvery == 15 && hurtsAsleep == 15);  // a hurt each 0.5 s, 0.5 to 7.5
				// both runs saw the mark end, at its life (never the 20 s cap with no end at all)
				CHECK(std::abs(endEvery - life.life) <= frame + 1e-4f && std::abs(endAsleep - life.life) <= frame + 1e-4f);
				CHECK(std::abs(endAsleep - endEvery) <= frame + 1e-4f);
				CHECK(frame > 0.1f || asleep * 4 < every);  // at 60 fps 7.75 s of a mark is 465 frames
				std::printf("  a sleeping mark at %.0f fps: %d wakes over its 7.75 s (every frame: %d), hurts %d asleep / %d every frame\n", 1.0f / frame, asleep,
					every, hurtsAsleep, hurtsEvery);
			}
			// a span holding two hurts ticks twice, one step at a time
			Marks::Pool                twice;
			std::vector<std::uint32_t> en;
			std::vector<Marks::Due>    ti;
			twice.Add({ 0, 0, 0 }, 1, r);
			twice.AdvanceSpan(1.1f, r, en, ti);
			CHECK(ti.size() == 2 && en.empty() && !twice.All().empty() && Near(twice.All()[0].age, 1.1f));
			CHECK(ti.size() == 2 && Near(static_cast<float>(ti[0].at), 0.5f) && Near(static_cast<float>(ti[1].at), 1.0f));  // when each came due, not when it was seen
		}

		// a new mark, then an impact close by of the same element refreshes it; another element or far away is a new mark
		const auto a = pool.Add({ 0, 0, 0 }, 1, r);
		CHECK(a.fresh && a.id != 0 && a.ended == 0);
		pool.Advance(0.2f, r, ended, ticked);
		const auto again = pool.Add({ 30, 30, 0 }, 1, r);  // 42 away: refreshed
		CHECK(!again.fresh && again.id == a.id && pool.Find(a.id) && Near(pool.Find(a.id)->age, 0.0f));
		CHECK(pool.Add({ 30, 30, 0 }, 2, r).fresh);  // frost beside fire: its own mark
		CHECK(pool.Add({ 500, 0, 0 }, 1, r).fresh);
		CHECK(pool.All().size() == 3);

		// a mark as big as the spell that left it: its size held to 1 - 2, a refresh keeps the larger, its reach grows with it
		Marks::Pool sized;
		// a mark the pool lost reads NaN: the check fails, and nothing is read through a missing mark
		const auto sizeOf = [&sized](auto a_id) {
			const auto* m = sized.Find(a_id);
			return m ? m->size : std::nanf("");
		};
		const auto reachOf = [&sized, &r](auto a_id) {
			const auto* m = sized.Find(a_id);
			return m ? Marks::Reach(*m, r) : std::nanf("");
		};
		const auto big = sized.Add({ 0, 0, 0 }, 1, r, 0, 1.75f);
		CHECK(Near(sizeOf(big.id), 1.75f));
		CHECK(Marks::Inside({ 0, 0, 0 }, { 130, 0, 0 }, reachOf(big.id)));
		CHECK(sized.Find(big.id) && !Marks::Inside({ 0, 0, 0 }, { 150, 0, 0 }, reachOf(big.id)));  // 80 x 1.75 = 140
		sized.Add({ 10, 0, 0 }, 1, r, 0, 1.2f);                                                    // a smaller spell refreshes it: it keeps its size
		CHECK(Near(sizeOf(big.id), 1.75f));
		CHECK(Near(sizeOf(sized.Add({ 900, 0, 0 }, 1, r, 0, 9.0f).id), 2.0f));
		CHECK(Near(sizeOf(sized.Add({ 1900, 0, 0 }, 1, r, 0, std::nanf("")).id), 1.0f));
		CHECK(Near(sizeOf(sized.Add({ 2900, 0, 0 }, 3, r).id), 1.0f));             // a shock mark, at the default size
		CHECK(Near(reachOf(sized.Add({ 3900, 0, 0 }, 2, r, 0, 0.3f).id), 80.0f));  // never smaller than 1

		// the cap: full, the OLDEST ends first
		Marks::Pool                capped;
		std::vector<std::uint32_t> ids;
		for (int i = 0; i < 6; ++i) {
			ids.push_back(capped.Add({ static_cast<float>(i) * 200.0f, 0, 0 }, 1, r).id);
			capped.Advance(0.25f, r, ended, ticked);
		}
		const auto seventh = capped.Add({ 5000, 0, 0 }, 1, r);
		CHECK(seventh.fresh && seventh.ended == ids[0] && capped.All().size() == 6 && !capped.Find(ids[0]));
		Marks::Rules one = r;
		one.max = 1;
		Marks::Pool single;
		const auto  first = single.Add({ 0, 0, 0 }, 2, one);
		CHECK(single.Add({ 900, 0, 0 }, 2, one).ended == first.id && single.All().size() == 1);
		Marks::Rules none = r;
		none.max = 0;
		CHECK(!single.Add({ 0, 0, 0 }, 1, none).id);
		CHECK(!single.Add({ std::nanf(""), 0, 0 }, 1, r).id);  // a bad point makes nothing

		// the lifetime: 8 s, in uneven frames; the hurt ticks every 0.5 s, never twice in one half second
		Marks::Pool timed;
		const auto  t = timed.Add({ 0, 0, 0 }, 1, r);
		ended.clear();
		ticked.clear();
		float                                 clock = 0.0f, lastTick = -1.0f;
		int                                   ticks = 0;
		bool                                  close = false;
		std::mt19937                          rng(7);
		std::uniform_real_distribution<float> frame(0.004f, 0.06f);
		while (timed.Find(t.id) && clock < 20.0f) {
			const float dt = frame(rng);
			clock += dt;
			ticked.clear();
			timed.Advance(dt, r, ended, ticked);
			if (!ticked.empty()) {
				close = close || (lastTick >= 0.0f && clock - lastTick < 0.43f);  // a frame's overshoot (<= 0.06 s) carries over
				lastTick = clock;
				++ticks;
			}
		}
		CHECK(!timed.Find(t.id) && clock >= 8.0f && clock < 8.1f);
		CHECK(std::ranges::find(ended, t.id) != ended.end());
		CHECK(ticks >= 15 && ticks <= 16);  // 8 s at one tick each 0.5 s
		CHECK(!close);
		std::vector<std::uint32_t> e2;
		std::vector<Marks::Due>    t2;
		Marks::Pool                longFrame;
		longFrame.Add({ 0, 0, 0 }, 1, r);
		longFrame.Advance(5.0f, r, e2, t2);  // a long frame counts as 0.25 s, one tick at most
		CHECK(t2.size() <= 1 && longFrame.All().size() == 1);
		longFrame.Advance(std::nanf(""), r, e2, t2);
		CHECK(longFrame.All().size() == 1);

		// the place (a load door, fast travel): marks left elsewhere end; marks here stay; the same spot in two places is two marks
		Marks::Pool placed;
		const auto  inside = placed.Add({ 0, 0, 0 }, 1, r, 0x1000000AAull);
		const auto  outside = placed.Add({ 0, 0, 0 }, 1, r, 0x20000003Cull);
		CHECK(inside.fresh && outside.fresh && inside.id != outside.id);
		CHECK(!placed.Add({ 10, 0, 0 }, 1, r, 0x1000000AAull).fresh);  // the same place: refreshed
		std::vector<std::uint32_t> gone;
		placed.DropElsewhere(0x20000003Cull, gone);
		CHECK(gone.size() == 1 && gone[0] == inside.id && placed.Find(outside.id) && !placed.Find(inside.id));
		gone.clear();
		placed.DropElsewhere(0x20000003Cull, gone);
		CHECK(gone.empty() && placed.All().size() == 1);
		placed.DropElsewhere(0x1000000BBull, gone);
		CHECK(gone.size() == 1 && placed.All().empty());

		// the reach: across and up / down
		// six big bolts within a big mark's own ground are one mark; the same six of size 1 there are not
		{
			Marks::Pool grown, many;
			for (int i = 0; i < 6; ++i) {
				grown.Add({ 100.0f * static_cast<float>(i % 2), 0, 0 }, 1, r, 0, 2.0f);
				many.Add({ 100.0f * static_cast<float>(i % 2), 0, 0 }, 1, r);
			}
			CHECK(grown.All().size() == 1 && many.All().size() == 2);
		}
		// marks lying over each other hurt one who stands in them once a tick, not once each
		{
			Marks::Pool p;
			Marks::Once once;
			for (int i = 0; i < 6; ++i) {  // one a tenth of a second, too far apart to be one
				p.Add({ 61.0f * static_cast<float>(i % 3), 61.0f * static_cast<float>(i / 3), 0 }, 1, r);
				std::vector<std::uint32_t> over;
				std::vector<Marks::Due>    dues;
				p.Advance(0.1f, r, over, dues);
			}
			CHECK(p.All().size() == 6);
			int due = 0, hurt = 0;
			for (int i = 0; i < 240; ++i) {  // four seconds
				std::vector<std::uint32_t> over;
				std::vector<Marks::Due>    dues;
				p.Advance(1.0f / 60.0f, r, over, dues);
				for (const auto& d : dues) {
					++due;
					hurt += once.Take(7, d.at, r.tick) ? 1 : 0;
				}
			}
			CHECK(due >= 46 && due <= 49);
			CHECK(hurt >= 7 && hurt <= 9);  // four seconds at a hurt each half second
			CHECK(once.Take(8, 0.0, r.tick) && !once.Take(8, 0.4, r.tick) && once.Take(9, 0.4, r.tick) && once.Take(8, 0.5, r.tick));
		}
		// where a mark lies: the ground, the water over it, or nowhere
		{
			using Marks::RestsAt;
			constexpr float reach = 120.0f;
			const auto      absent = std::optional<float>{};
			CHECK(RestsAt(1, 100, 20.0f, absent, reach) == 20.0f && RestsAt(2, 100, 20.0f, absent, reach) == 20.0f);
			CHECK(!RestsAt(1, 256, 0.0f, absent, reach));    // a wall two bodies up
			CHECK(!RestsAt(1, 400, absent, absent, reach));  // a ceiling, nothing within reach
			CHECK(!RestsAt(1, 100, absent, 60.0f, reach));   // a lake: fire goes out, frost and shock lie on it
			CHECK(RestsAt(2, 100, absent, 60.0f, reach) == 60.0f && RestsAt(3, 100, 10.0f, 60.0f, reach) == 60.0f);
			CHECK(!RestsAt(1, 100, 10.0f, 60.0f, reach));
			CHECK(RestsAt(1, 100, 80.0f, 60.0f, reach) == 80.0f);                                         // water under the ground struck: a bridge, a shore
			CHECK(RestsAt(2, 50, 10.0f, 60.0f, reach) == 10.0f && !RestsAt(1, 50, 10.0f, 60.0f, reach));  // under water, on the bed
			CHECK(!RestsAt(2, 50, absent, 60.0f, reach) && !RestsAt(2, 50, 60.0f, absent, reach));
			CHECK(RestsAt(1, 100, 20.0f, std::numeric_limits<float>::max(), reach) == 20.0f);  // the game's "no water" heights
			CHECK(RestsAt(1, 100, 20.0f, -std::numeric_limits<float>::max(), reach) == 20.0f);
			CHECK(!RestsAt(1, std::nanf(""), 20.0f, absent, reach) && !RestsAt(1, 100, std::nanf(""), absent, reach));
		}
		CHECK(Marks::Inside({ 0, 0, 0 }, { 50, 50, 10 }, 80.0f));
		CHECK(!Marks::Inside({ 0, 0, 0 }, { 70, 70, 0 }, 80.0f));  // 99 across
		CHECK(!Marks::Inside({ 0, 0, 0 }, { 0, 0, 120 }, 80.0f));  // on a ledge above
		CHECK(!Marks::Inside({ 0, 0, 0 }, { std::nanf(""), 0, 0 }, 80.0f));
		CHECK(!Marks::Inside({ 0, 0, 0 }, { 0, 0, 0 }, 0.0f));

		// the hurt: per second x tick, x1.5 in Surge, less the resistance (capped at 85 %)
		CHECK(Near(Marks::Hurt(5.0f, 0.5f, false, 0.0f), 2.5f));
		CHECK(Near(Marks::Hurt(5.0f, 0.5f, true, 0.0f), 3.75f));
		CHECK(Near(Marks::Hurt(5.0f, 0.5f, false, 50.0f), 1.25f));
		CHECK(Near(Marks::Hurt(5.0f, 0.5f, false, 100.0f), 2.5f * 0.15f));  // never fully immune
		CHECK(Near(Marks::Hurt(5.0f, 0.5f, false, -40.0f), 2.5f));          // a weakness counts as none
		CHECK(Near(Marks::Hurt(0.0f, 0.5f, true, 0.0f), 0.0f));
		CHECK(Near(Marks::Hurt(std::nanf(""), 0.5f, true, 0.0f), 0.0f) && Near(Marks::Hurt(5.0f, 0.5f, false, std::nanf("")), 2.5f));

		// the settings: on by default, the ini keys clamp
		Plugin::Settings s;
		CHECK(s.marks && s.markHurt && s.markMax == 6 && Near(s.markSeconds, 8.0f) && Near(s.markHurtPerSecond, 5.0f));
		CHECK(Plugin::SettingsText::Apply(s, "MarkMax", 99) && s.markMax == 20);
		CHECK(Plugin::SettingsText::Apply(s, "MarkSeconds", 1) && Near(s.markSeconds, 2.0f));
		CHECK(Plugin::SettingsText::Apply(s, "MarkHurtPerSecond", -3) && Near(s.markHurtPerSecond, 0.0f));
		CHECK(!Plugin::Settings{}.markKillCredit && Plugin::SettingsText::Apply(s, "MarkKillCredit", 1) && s.markKillCredit);
		CHECK(Plugin::SettingsText::Apply(s, "markhurt", 0) && !s.markHurt);
	}

	// Advance over a span lands where fine frame-by-frame ticks do: across Surge's end, the cooldown's, the grace and an automatic
	// start (the bars read on demand)
	void Advancing()
	{
		std::mt19937 rng(20261201);
		const auto   u = [&rng](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
		int          worst = 0;
		for (int trial = 0; trial < 300; ++trial) {
			Tuning t;
			t.mode = trial % 3 == 0 ? SurgeMode::kKey : SurgeMode::kAutomatic;
			t.gate = trial % 2 == 0 ? Gate::kSweetSpot : Gate::kVent;
			t.cool = u(0.05f, 1.0f);
			t.drain = u(1.0f, 10.0f);
			t.grace = u(0.0f, 5.0f);
			t.burst = u(1.0f, 8.0f);
			t.cooldown = u(0.0f, 12.0f);
			Meter     a, b;
			const int casts = trial % 7;
			for (int i = 0; i < casts; ++i) {
				const float cost = u(10.0f, 200.0f);
				a.Cast(t, School::kDestruction, cost, 1);
				b.Cast(t, School::kDestruction, cost, 1);
			}
			if (trial % 5 == 0) {
				a.ForceStage(t, Stage::kSurge);
				b.ForceStage(t, Stage::kSurge);
			}
			const float span = u(0.0f, 30.0f);
			a.Advance(t, span);
			for (float s = 0.0f; s < span; s += 0.001f) {
				b.Tick(t, std::min(0.001f, span - s));
			}
			const bool same = a.Now() == b.Now() && Near(a.HeatNow(), b.HeatNow(), 0.05f) && Near(a.Charge(t), b.Charge(t), 0.05f) &&
			                  Near(a.Timer(), b.Timer(), 0.01f);
			CHECK(same);
			worst += same ? 0 : 1;
		}
		std::printf("  Advance against 1 ms ticks: 300 spans, %d apart\n", worst);
		// a sleeping pass (Meters.cpp): it wakes after SecondsToNextChange and Advances over it - the bars land where 1 ms
		// ticks land, each sleep moves them at most about a point, and building always has a next change while anything is left
		{
			Tuning tt;
			Meter  slept, ticked;
			slept.Cast(tt, School::kDestruction, 120.0f, 1);
			ticked.Cast(tt, School::kDestruction, 120.0f, 1);
			int   wakes = 0, bigSteps = 0;
			float clock = 0.0f;
			while (!slept.Idle() && wakes < 5000) {
				const float wait = slept.SecondsToNextChange(tt);
				CHECK(wait > 0.0f && wait <= 1.0f);
				const float c0 = slept.Charge(tt), h0 = slept.HeatNow();
				slept.Advance(tt, wait);
				bigSteps += (c0 - slept.Charge(tt) > 1.01f || h0 - slept.HeatNow() > 1.01f) ? 1 : 0;
				for (float s = 0.0f; s < wait; s += 0.001f) {
					ticked.Tick(tt, std::min(0.001f, wait - s));
				}
				clock += wait;
				++wakes;
			}
			CHECK(slept.Idle());
			CHECK(bigSteps == 0);
			CHECK(Near(slept.HeatNow(), ticked.HeatNow(), 0.05f) && Near(slept.Charge(tt), ticked.Charge(tt), 0.05f));
			std::printf("  a sleeping pass: one cast to rest in %d wakes over %.1f s (every frame at 60 fps: %d)\n", wakes, clock,
				static_cast<int>(clock * 60.0f));
			Meter od;
			od.ForceStage(tt, Stage::kSurge);
			CHECK(od.SecondsToNextChange(tt) == 0.0f);
		}
		// one call carries Surge's end into the cooldown (Tick alone stops at the boundary)
		Tuning t;
		t.cooldown = 10.0f;
		t.burst = 6.0f;
		Meter m;
		m.ForceStage(t, Stage::kSurge);
		m.Advance(t, 5.0f);
		CHECK(m.Now() == Meter::State::kSurge && Near(m.Timer(), 1.0f, 0.01f));
		m.Advance(t, 5.0f);
		CHECK(m.Now() == Meter::State::kCooldown && Near(m.Timer(), 6.0f, 0.01f));
		m.Advance(t, 60.0f);
		CHECK(m.Now() == Meter::State::kBuilding && m.Idle());
		m.Advance(t, std::nanf(""));
		m.Advance(t, -3.0f);
		CHECK(m.Idle());

		// the grace ends inside a span: Advance lands as 1 ms ticks do - the drain that began at the grace's
		// end comes before a gate the cooling opens later (no Surge), and a gate the cooling opens before it lets Surge go
		for (const auto& [heat, cool, surge] : { std::tuple{ 99.0f, 0.05f, false }, std::tuple{ 90.0f, 0.25f, true } }) {
			Tuning g;
			g.cool = cool;
			g.grace = 3.0f;
			Meter whole, fine;
			for (auto* each : { &whole, &fine }) {
				each->SetCharge(g, kFull);
				each->SetHeat(heat);
			}
			whole.Advance(g, 3.1f);
			for (float s = 0.0f; s < 3.1f; s += 0.001f) {
				fine.Tick(g, std::min(0.001f, 3.1f - s));
			}
			CHECK(whole.Now() == fine.Now() && (whole.Now() == Meter::State::kSurge) == surge && Near(whole.Charge(g), fine.Charge(g), 0.05f));
		}

		// a pass woken after 0.8 s asleep - the bars cool through 0.8 s less this frame, a held spell gets this frame alone
		const auto w = SplitWake(0.8f + kFrame, kFrame);
		CHECK(Near(w.slept, 0.8f, 1e-5f) && Near(w.frame, kFrame, 1e-7f));
		const auto bad = SplitWake(std::nanf(""), std::nanf(""));
		CHECK(bad.slept == 0.0f && bad.frame == 0.0f);
		CHECK(SplitWake(0.1f, 0.5f).slept == 0.0f && SplitWake(0.1f, 0.5f).frame == 0.25f);  // a hitch: the frame clamped, nothing slept
		CHECK(SplitWake(1000.0f, kFrame).slept == 60.0f);

		// the ward feed - the first read only marks, a later spend feeds the difference, a new ward's lower value only re-marks
		CHECK(WardSpent(-1.0f, 30.0f).feed == 0.0f && WardSpent(-1.0f, 30.0f).mark == 30.0f);
		CHECK(WardSpent(30.0f, 45.0f).feed == 15.0f && WardSpent(30.0f, 45.0f).mark == 45.0f);
		CHECK(WardSpent(45.0f, 10.0f).feed == 0.0f && WardSpent(45.0f, 10.0f).mark == 10.0f);
		CHECK(WardSpent(10.0f, -5.0f).feed == 0.0f && WardSpent(10.0f, -5.0f).mark == 0.0f);
		CHECK(WardSpent(10.0f, std::nanf("")).feed == 0.0f && WardSpent(10.0f, std::nanf("")).mark == -1.0f);
		CHECK(WardSpent(10.0f, std::numeric_limits<float>::infinity()).mark == -1.0f);
		Meter held, frames;
		held.Hold(t, School::kDestruction, 14.0f, SplitWake(0.8f + kFrame, kFrame).frame, 1);
		frames.Hold(t, School::kDestruction, 14.0f, kFrame, 1);
		CHECK(Near(held.ChargeOf(t, School::kDestruction), frames.ChargeOf(t, School::kDestruction), 1e-6f));
		CHECK(Near(held.HeatNow(), frames.HeatNow(), 1e-6f));
	}

	// the clash light's and the afterglow's dimmer keys follow their curves within 5 % of the peak (CL1)
	void LightKeys()
	{
		for (const float peak : { 0.5f, 2.2f, 4.0f }) {
			const auto flash = LightCurve::FlashKeys(peak);
			float      worst = 0.0f;
			bool       finite = true;
			for (float t = 0.0f; t <= LightCurve::kLife; t += 0.005f) {
				const float off = std::fabs(LightCurve::At(flash, t) - peak * LightCurve::Flash(t));
				finite = finite && std::isfinite(off);
				worst = std::max(worst, off);
			}
			CHECK(finite);
			CHECK(worst <= 0.05f * peak);
			CHECK(Near(flash.front().value, 0.0f) && Near(flash.back().value, 0.0f) && Near(LightCurve::At(flash, 0.1f), peak));
			for (const float life : { 0.8f, 2.5f, 10.0f }) {
				const auto glow = LightCurve::GlowKeys(peak, life);
				float      w = 0.0f;
				bool       glowFinite = true;
				for (float t = 0.0f; t <= life; t += life / 400.0f) {
					const float off = std::fabs(LightCurve::At(glow, t) - peak * LightCurve::Glow(t, life));
					glowFinite = glowFinite && std::isfinite(off);
					w = std::max(w, off);
				}
				CHECK(glowFinite);
				CHECK(w <= 0.05f * peak);
				CHECK(Near(glow.front().value, peak) && Near(glow.back().value, 0.0f));
			}
		}
		const auto keys = LightCurve::FlashKeys(1.0f);
		for (std::size_t i = 1; i < LightCurve::kKeys; ++i) {
			CHECK(keys[i].time > keys[i - 1].time);
		}
		CHECK(Near(LightCurve::FlashKeys(std::nanf("")).back().value, 0.0f) && Near(LightCurve::GlowKeys(1.0f, -2.0f).back().time, 1.0f));
	}
}

int main()
{
	Gains();
	HeatBar();
	Gates();
	Stages();
	Drain();
	SchoolSwitch();
	SurgeBar();
	Bench();
	Random();
	Advancing();
	LightKeys();
	// a translation guessed to be plain text never brings a printf conversion, the space flag's included; a label shown as text
	// keeps its literal percent
	CHECK(!TranslationText::Usable("% d items", "% d und % d Dinge"));
	CHECK(!TranslationText::Usable("Ready", "Bereit % d"));
	CHECK(TranslationText::Usable("100% sure", "100 % sicher", TranslationText::Shown::kText));
	CHECK(TranslationText::Usable("Ready", "Bereit"));
	// a menu name stays one level whatever slashes and backslashes its translation brings
	CHECK(TranslationText::MenuName("Clashes", "A/B") == "A\\/B" && TranslationText::MenuName("Clashes", "A\\B") == "A\\B" && TranslationText::MenuName("Clashes", "A\\/B") == "A\\\\/B");
	CHECK(TranslationText::MenuName("Items/Spells", "A/B") == "A/B" && TranslationText::MenuName("Items/Spells", "A\\\\/B") == "Items/Spells" && TranslationText::MenuName("Items/Spells", "/B") == "Items/Spells" && TranslationText::MenuName("Items/Spells", "A/") == "Items/Spells");
	Counting();
	MisfireFloor();
	SlowMagicka();
	HandLights();
	SettingsFiles();
	Overcharge();
	ScorchMarks();
	Po3TweaksChecks::Run(Check);
	SettingsFileChecks::Run(Check);  // the reader of Crossfire.ini and the clash files: a file there but unreadable is never "no file"
	ShaderTextChecks::Run(Check);    // the lighting reader's shader, feature file and Community Shaders log readers
	std::printf("%d passed, %d failed\n", gPassed, gFailed);
	return gFailed == 0 ? 0 : 1;
}
