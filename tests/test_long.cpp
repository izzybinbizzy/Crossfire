// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of src/main.cpp.
//
// The long tests, off the game: every reader of a settings file against files nobody would write; the bars, the marks and the
// struggles under settings from anywhere in their ranges, held to what must always be true of them; and ten hours of play, frame by
// frame, that must leave nothing behind and nothing grown. test_long [hours] runs another length.

#include "../src/ClashCore.cpp"
#include "Heat.h"
#include "Marks.h"
#include "SettingsText.h"
#include "Surge.h"
#include "TranslationText.h"
#include "Wait.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>

using namespace Crossfire;

namespace
{
	long gPassed = 0, gFailed = 0;

	void Check(bool a_ok, const char* a_what, int a_line)
	{
		(a_ok ? gPassed : gFailed) += 1;
		if (!a_ok && gFailed < 40) {
			std::printf("FAIL line %d: %s\n", a_line, a_what);
		}
	}
#define CHECK(x) Check(static_cast<bool>(x), #x, __LINE__)

	using Rng = std::mt19937_64;

	float U(Rng& a_g, float a_lo = 0.0f, float a_hi = 1.0f) { return std::uniform_real_distribution<float>(a_lo, a_hi)(a_g); }
	int   I(Rng& a_g, int a_lo, int a_hi) { return std::uniform_int_distribution<int>(a_lo, a_hi)(a_g); }

	// ------------------------------------------------------------------ the files
	// a text made of whole and broken pieces of settings files
	std::string Mess(Rng& a_g)
	{
		static const std::vector<std::string> words = [] {
			std::vector<std::string> w{ "[Settings]", "[Clashes]", "[Struggles]", "[Exclude]", "[Elements]", "[Reactions]", "[", "]", "=", "\n", "\r\n", "\r", ";", "#", " ", "\t", ",", "~", "|",
				"0x", "0x801~A, b;c#.esp", "1", "0", "-1", "yes", "OFF", "true", "nan", "inf", "-inf", "1e999", "-1e-999", "0.1", "2147483648", "99999999999999999999", "\xEF\xBB\xBF", "\xFF\xFE", "\xC3",
				"\xF0\x9F", "Fire.Frost", "*.*", "Wins", "%s", "%n", "{}", "Forms" };
			for (const auto& k : Plugin::SettingsText::kKeys) {
				w.emplace_back(std::string(k.name) + "=");
			}
			for (const auto& k : Plugin::SettingsText::Lines()) {
				w.emplace_back("[" + std::string(k.section) + "]\n" + std::string(k.key) + "=");
			}
			for (const auto& [key, value] : Core::SettingValues({})) {
				w.emplace_back(std::string(key) + "=");
			}
			return w;
		}();
		std::string out;
		const int   n = I(a_g, 0, 60);
		for (int i = 0; i < n; ++i) {
			switch (I(a_g, 0, 9)) {
			case 0:
				out += static_cast<char>(I(a_g, 0, 255));
				break;
			case 1:
				out += std::to_string(U(a_g, -1e6f, 1e6f));
				break;
			case 2:
				out += '\n';
				break;
			default:
				out += words[static_cast<std::size_t>(I(a_g, 0, static_cast<int>(words.size()) - 1))];
			}
		}
		return out;
	}

	bool InRange(const Core::Config& a_c)
	{
		for (const auto& [key, value] : Core::SettingValues(a_c)) {
			const auto r = Core::RangeOf(key);
			if (!std::isfinite(value) || value < r.lo || value > r.hi) {
				std::printf("  %s = %g\n", std::string(key).c_str(), static_cast<double>(value));
				return false;
			}
		}
		return true;
	}

	bool InRange(const Plugin::Settings& a_s)
	{
		const auto values = Plugin::SettingsText::KnobValues(a_s);
		for (std::size_t i = 0; i < values.size(); ++i) {
			const auto& k = Plugin::SettingsText::kAdvancedKnobs[i];
			if (!(values[i] >= k.lo && values[i] <= k.hi)) {
				return false;
			}
		}
		return a_s.preset >= 0 && a_s.preset < Plugin::SettingsText::kPresetCount && a_s.surgeKey >= 0 && a_s.surgeKey <= Plugin::SettingsText::kLastKey;
	}

	void Files(Rng& a_g, int a_runs)
	{
		for (int i = 0; i < a_runs; ++i) {
			const auto               text = Mess(a_g);
			Core::Config             c;
			std::vector<std::string> said;
			(void)Core::ReadMenu(text, c, said);
			Core::ParseRules(text, c, said);
			CHECK(InRange(c) && said.size() <= 300);
			// what the clash pages write is read back as it was
			Core::Config             back;
			std::vector<std::string> none;
			CHECK(Core::ReadMenu(Core::WriteMenu(c), back, none) && none.empty());
			Core::SetNumbers(back, Core::NumbersOf(c));
			CHECK(Core::SettingValues(back) == Core::SettingValues(c));
			Plugin::Settings   s;
			std::istringstream in(text);
			const auto         read = Plugin::SettingsText::Read(in, s);
			CHECK(InRange(s) && read.problems.size() <= IniText::kMostProblems + 1);
			auto       values = AdvancedSettings::Defaults(Plugin::SettingsText::Lines());
			const auto custom = Plugin::SettingsText::CustomOver(text, values);
			CHECK(values.size() == Plugin::SettingsText::kLineCount && custom.size() == values.size());
			for (int preset = -1; preset < 4; ++preset) {
				const auto numbers = Plugin::SettingsText::WithPreset(values, custom, static_cast<std::size_t>(preset));
				Plugin::SettingsText::SetKnobs(s, numbers);
				CHECK(InRange(s));
			}
			// a number that stands in both files' ways: the player's own line wins over every preset
			for (const auto item : Core::FormItems(text)) {
				Core::FormRef r;
				CHECK(!item.empty());
				(void)Core::ParseFormRef(item, r);
			}
			Core::LookFacts facts;
			facts.words = text;
			CHECK(Core::LookOf(facts) < Core::Look::kTotal);
			// a translation that brings a conversion of its own never stands for a printf line
			if (TranslationText::Usable("%d of %s", text, TranslationText::Shown::kPrintf)) {
				CHECK(TranslationText::Placeholders(text, true) == TranslationText::Placeholders("%d of %s", true));
			}
		}
	}

	// ------------------------------------------------------------------ the bars, under any settings a file can give
	Heat::Tuning AnyTuning(Rng& a_g)
	{
		Plugin::Settings   s;
		std::vector<float> values;
		for (const auto& k : Plugin::SettingsText::kAdvancedKnobs) {
			values.push_back(I(a_g, 0, 3) == 0 ? (I(a_g, 0, 1) ? k.lo : k.hi) : U(a_g, k.lo, k.hi));
		}
		Plugin::SettingsText::SetKnobs(s, values);
		for (const auto& k : Plugin::SettingsText::kMenuKeys) {
			k.set(s, I(a_g, 0, 2));
		}
		return s.tuning;
	}

	bool Sound(const Heat::Meter& a_m, const Heat::Tuning& a_t)
	{
		using State = Heat::Meter::State;
		bool ok = a_m.HeatNow() >= 0.0f && a_m.HeatNow() <= Heat::kFull && a_m.Timer() >= 0.0f && a_m.FocusHeld() >= 0.0f;
		for (int i = 0; i < 6; ++i) {
			const float c = a_m.ChargeOf(a_t, static_cast<Heat::School>(i));
			ok = ok && c >= 0.0f && c <= Heat::kFull;
		}
		const float bonus = a_m.Bonus(a_t), regen = a_m.MagickaRegen(a_t);
		const float most = 1.0f + std::max(a_t.surgeBonus, 3.0f * a_t.bonusPerStage);
		ok = ok && bonus >= 0.1f - 1e-5f && bonus <= most + 1e-5f && regen >= 0.0f && regen <= 1.0f;
		ok = ok && (a_m.Now() != State::kSurge || (a_m.StageNow(a_t) == Heat::Stage::kSurge && a_m.Timer() <= a_t.burst + 1e-3f));
		ok = ok && (a_m.Now() != State::kCooldown || (a_m.HeatNow() == 0.0f && a_m.Timer() <= a_t.cooldown + 1e-3f));
		ok = ok && (a_t.mode != Heat::SurgeMode::kOff || !a_m.Ready(a_t));
		const auto at = Heat::ThresholdsOf(a_t);
		return ok && at[0] <= at[1] && at[1] <= at[2] && std::isfinite(Heat::StageShare(a_m.HeatNow(), a_t));
	}

	void Play(Heat::Meter& a_m, const Heat::Tuning& a_t, Rng& a_g, float a_dt, float a_busy)
	{
		// a mage keeps to a school for a while, so the bar can fill
		static auto school = Heat::School::kDestruction;
		if (U(a_g) < 0.004f) {
			school = static_cast<Heat::School>(I(a_g, 0, 5));
		}
		if (U(a_g) < 0.03f * a_busy) {
			a_m.Cast(a_t, school, U(a_g, 0.0f, 400.0f), I(a_g, 0, 3), I(a_g, 0, 4) == 0);
		}
		if (U(a_g) < 0.3f * a_busy) {
			a_m.Hold(a_t, school, U(a_g, 0.0f, 60.0f), a_dt, I(a_g, 0, 3));
		}
		if (U(a_g) < 0.01f * a_busy) {
			a_m.Absorb(a_t, U(a_g, 0.0f, 80.0f));
		}
		if (U(a_g) < 0.01f * a_busy) {
			(void)a_m.PressKey(a_t);
		}
		a_m.Focus(a_t, U(a_g) < 0.5f, a_dt);
	}

	void Bars(Rng& a_g, int a_tunings)
	{
		bool sound = true, same = true;
		for (int n = 0; n < a_tunings; ++n) {
			const auto  t = AnyTuning(a_g);
			Heat::Meter m;
			for (int i = 0; i < 2000; ++i) {
				const float dt = I(a_g, 0, 50) == 0 ? U(a_g, 0.0f, 3.0f) : U(a_g, 0.004f, 0.05f);
				Play(m, t, a_g, dt, 1.0f);
				if (I(a_g, 0, 1) == 0) {
					m.Tick(t, dt);
				} else {
					m.Advance(t, dt);
				}
				if (!Sound(m, t)) {
					sound = false;
				}
			}
			// left alone it comes to rest, asleep between its changes as it does awake
			Heat::Meter awake = m;
			float       slept = 0.0f;
			int         wakes = 0;
			while (!m.Idle() && slept < 2000.0f && ++wakes < 20000) {
				const float wait = std::clamp(m.SecondsToNextChange(t), 1.0f / 60.0f, 30.0f);  // a frame at least, as in the game
				m.Advance(t, wait);
				slept += wait;
			}
			for (float at = 0.0f; at < slept; at += 0.25f) {
				awake.Advance(t, std::min(0.25f, slept - at));
			}
			const bool rests = m.Idle() && (awake.Idle() || awake.HeatNow() < 0.5f) && Sound(m, t);
			if (!rests && same) {
				std::printf("  no rest: idle %d / %d, state %d / %d, heat %g / %g, charge %g / %g, timer %g / %g, slept %g in %d wakes, grace %g drain %g cool %g heatDown %g mode %d gate %d\n", m.Idle(), awake.Idle(), static_cast<int>(m.Now()),
					static_cast<int>(awake.Now()), static_cast<double>(m.HeatNow()), static_cast<double>(awake.HeatNow()), static_cast<double>(m.Charge(t)), static_cast<double>(awake.Charge(t)), static_cast<double>(m.Timer()),
					static_cast<double>(awake.Timer()), static_cast<double>(slept), wakes, static_cast<double>(t.grace), static_cast<double>(t.drain), static_cast<double>(t.cool), static_cast<double>(t.heatDown), static_cast<int>(t.mode), static_cast<int>(t.gate));
			}
			same = same && rests;
		}
		CHECK(sound);
		CHECK(same);
	}

	// ------------------------------------------------------------------ the struggles, under any settings
	Core::Config AnyConfig(Rng& a_g)
	{
		Core::Config       c;
		std::vector<float> values;
		for (const auto& n : Core::Numbers()) {
			values.push_back(I(a_g, 0, 3) == 0 ? (I(a_g, 0, 1) ? n.lo : n.hi) : U(a_g, n.lo, n.hi));
		}
		Core::SetNumbers(c, values);
		return c;
	}

	Core::Caster AnyCaster(Rng& a_g)
	{
		Core::Caster c;
		c.skill = U(a_g, 0.0f, 200.0f);
		c.level = U(a_g, 1.0f, 120.0f);
		c.cost = U(a_g, 0.0f, 400.0f);
		c.magicka = U(a_g);
		c.dual = I(a_g, 0, 3) == 0;
		c.mult = U(a_g, 0.2f, 4.0f);
		return c;
	}

	void Struggles(Rng& a_g, int a_runs)
	{
		bool sound = true, ends = true, mirrored = true;
		for (int n = 0; n < a_runs; ++n) {
			auto k = AnyConfig(a_g).struggle;
			k.chance = k.dragonChance = 100.0f;
			k.maxTime = std::max(k.maxTime, 1.0f);
			const Core::Vec3 a{ 0, 0, 100 }, b{ U(a_g, 150.0f, 3000.0f), U(a_g, -500.0f, 500.0f), U(a_g, 0.0f, 300.0f) };
			auto             s = Core::Begin(1, 2, { Core::Action::kClash, Core::Lerp(a, b, U(a_g)), a, b, 4000, 4000, false, false, false }, a_g(), k);
			const auto       ca = AnyCaster(a_g), cb = AnyCaster(a_g);
			const float      ab = Core::Advantage(ca, cb, k), ba = Core::Advantage(cb, ca, k);
			mirrored = mirrored && std::abs(ab + ba) < 1e-4f && ab >= -1.0f && ab <= 1.0f;
			float at = 0.0f;
			while (s.phase == Core::Phase::kLocked && at < 200.0f) {
				const float dt = U(a_g, 0.004f, 0.06f);
				at += dt;
				const auto step = Core::Advance(s, ca, cb, { true, true, true }, dt, k);
				const auto front = Core::FrontOf(s);
				sound = sound && std::abs(s.balance) <= 1.0f && std::isfinite(step.drainA) && step.drainA >= 0.0f && step.drainB >= 0.0f &&
				        (!front.valid || (front.at >= 0.0f && front.at <= front.length + 1e-2f));
			}
			ends = ends && s.phase != Core::Phase::kLocked && at <= k.maxTime + 1.0f;
		}
		CHECK(sound);
		CHECK(ends);
		CHECK(mirrored);
	}

	// ------------------------------------------------------------------ ten hours of play
	void Hours(Rng& a_g, float a_hours)
	{
		constexpr float            kFrame = 1.0f / 60.0f;
		const Heat::Tuning         t;
		const Core::Config         cfg;
		Heat::Meter                me;
		Marks::Pool                marks;
		const Marks::Rules         rules;
		Marks::Once                once;
		Core::Limiter              bursts;
		Core::StruggleBook         book;
		double                     clock = 0.0;
		std::size_t                mostBursts = 0, mostBook = 0, mostMarks = 0;
		long                       surges = 0, frames = 0, hurts = 0, locks = 0;
		bool                       sound = true;
		auto                       was = me.Now();
		std::vector<std::uint32_t> gone;
		std::vector<Marks::Due>    due;
		const auto                 all = static_cast<long>(a_hours * 3600.0f / kFrame);
		// every struggle one frame on, and out of the book as the pass takes it out: when Advance says it is gone
		const auto step = [&](bool a_seen) {
			std::vector<std::uint64_t> over;
			for (auto& [key, s] : book) {
				if (Core::Advance(s, AnyCaster(a_g), AnyCaster(a_g), { true, a_seen, a_seen }, kFrame, cfg.struggle).event == Core::StruggleEvent::kGone) {
					over.push_back(key);
				}
			}
			for (const auto key : over) {
				book.Erase(key);
			}
		};
		for (long i = 0; i < all; ++i, ++frames) {
			clock += static_cast<double>(kFrame);
			// a fight of half a minute every two, quiet between
			const bool fight = std::fmod(clock, 120.0) < 30.0;
			if (fight) {
				Play(me, t, a_g, kFrame, 1.0f);
			}
			me.Advance(t, kFrame);
			surges += me.Now() == Heat::Meter::State::kSurge && was != Heat::Meter::State::kSurge ? 1 : 0;
			was = me.Now();
			sound = sound && Sound(me, t);
			if (fight && I(a_g, 0, 40) == 0) {
				marks.Add({ U(a_g, 0.0f, 400.0f), U(a_g, 0.0f, 400.0f), 0.0f }, I(a_g, 1, 3), rules, 1, U(a_g, 1.0f, 2.0f));
			}
			gone.clear();
			due.clear();
			marks.Advance(kFrame, rules, gone, due);
			for (const auto& d : due) {
				hurts += once.Take(static_cast<std::uint32_t>(I(a_g, 1, 5)), d.at, rules.tick) ? 1 : 0;
			}
			bursts.BeginFrame(clock, cfg.maxExplosionsPerFrame, cfg.explosionCooldown);
			if (fight && I(a_g, 0, 5) == 0) {
				(void)bursts.Allow(a_g());  // every projectile's own pair
			}
			if (fight && I(a_g, 0, 600) == 0) {
				const auto a = static_cast<std::uint32_t>(I(a_g, 1, 9)), b = a + static_cast<std::uint32_t>(I(a_g, 1, 9));
				if (!book.Engaged(a) && !book.Engaged(b)) {
					book.Put(Core::Begin(a, b, { Core::Action::kClash, { 300, 0, 0 }, {}, { 600, 0, 0 }, 1000, 1000, false, false, false }, a_g(), cfg.struggle));
					++locks;
				}
			}
			step(fight);
			mostBursts = std::max(mostBursts, bursts.Remembered());
			mostBook = std::max(mostBook, book.Size());
			mostMarks = std::max(mostMarks, marks.All().size());
		}
		// quiet at the end: all of it comes to rest
		for (int i = 0; i < 60 * 60 * 3; ++i) {
			me.Advance(t, kFrame);
			gone.clear();
			due.clear();
			marks.Advance(kFrame, rules, gone, due);
			step(false);
		}
		std::printf("  %.1f hours, %ld frames: %ld Surges, %ld hurts, %ld locks; at most %zu marks, %zu bursts remembered, %zu struggles\n", static_cast<double>(a_hours), frames, surges, hurts, locks,
			mostMarks, mostBursts, mostBook);
		CHECK(sound);
		CHECK(me.Idle() && marks.All().empty() && book.Size() == 0);
		CHECK(surges > static_cast<long>(a_hours * 10.0f) && mostMarks <= rules.max && mostBursts < 4096 && mostBook <= 9);
	}
}

int main(int argc, char** argv)
{
	const float hours = argc > 1 ? std::strtof(argv[1], nullptr) : 0.5f;
	const auto  runs = argc > 2 ? std::atoi(argv[2]) : 1500;
	const auto  seed = argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 20261223ull;
	Rng         g(seed);
	Files(g, runs);
	Bars(g, runs / 5);
	Struggles(g, runs);
	Hours(g, hours);
	std::printf("%ld passed, %ld failed\n", gPassed, gFailed);
	return gFailed == 0 ? 0 : 1;
}
