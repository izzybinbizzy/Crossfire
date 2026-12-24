// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The two bars as add-on bars for Reticle Arcs, as its author allows: an add-on through its API, none of its code changed
// or copied in; per-bar color waits for the author's release of it. Only Reticle Arcs' published interface is used -
// ReticleArcsAPI.h, Reticle Arcs by Chiktabba (https://codeberg.org/chiktabba/ReticleArcs), MIT, copied unchanged; Reticle
// Arcs draws the bars in the player's own look.
//   the Surge bar   the charge; a rim when it is full and the gate is open, the warning color while the gate holds a
//                       full bar back; then Surge counting down with an alarm, and the burnout draining
//   the Heat bar        the heat in four pieces (Warm, Hot, Overheating at the default stages), a soft flow at Warm and Hot, a
//                       pulse at Overheating, the warning color and an alarm in the red zone; it drains with Surge
// No color is sent for these two: Reticle Arcs takes none for an add-on's own bar. A menu choice beside TrueHUD's special bar
// (TrueHud.cpp); off by default.
//   Reticle Arcs' OWN spell arcs (its interface 2, Reticle Arcs 2.0+): with "Heat colors" on, they take the Heat's color - the
//   TrueHUD bar's colors - wherever the player picked an Add-on color for them in Reticle Arcs' menu. Off by default.

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include "Guarded.h"
#include "Plugin.h"

// Reticle Arcs' own header (theirs, MIT) needs GetModuleHandleW / GetProcAddress; its warnings are not ours
#include <Windows.h>
#pragma warning(push, 0)
#if defined(__clang__)
#	pragma clang diagnostic push
#	pragma clang diagnostic ignored "-Weverything"
#endif
#include "ReticleArcsAPI.h"
#if defined(__clang__)
#	pragma clang diagnostic pop
#endif
#pragma warning(pop)

namespace Plugin
{
	namespace
	{
		using ReticleArcsAPI::BarState;
		using ReticleArcsAPI::Motion;
		using State = Heat::Meter::State;

		std::atomic<bool> gTaken{ false }, gInstalled{ false };

		ReticleArcsAPI::IReticleArcs* gColorArcs{ nullptr };  // interface 2 (set at post-load, main thread); null before Reticle Arcs 2.0
		std::atomic<bool>             gOffered{ false };      // gColorArcs is set, for the menu's thread
		std::atomic<std::uint32_t>    gHeatColor{ 0 };        // the Heat's color now, 0xRRGGBB
		bool                          gColoring{ false };     // main thread: Heat colors on (our provider set, answering)
		std::atomic<bool>             gColorWanted{ false };  // the provider's own switch: off, it answers false

		// Reticle Arcs asks this on the main thread for each of its own arcs drawn in an Add-on color: the two spell arcs take
		// the Heat's; the shout and bow arcs keep the player's own
		bool SpellArcColor(const ReticleArcsAPI::ColorQuery& a_query, std::uint32_t& a_rgb)
		{
			return Safe::Guarded("the Reticle Arcs spell color", false, [&a_query, &a_rgb] {
				if (!gColorWanted.load(std::memory_order_relaxed) ||
					(a_query.bar != ReticleArcsAPI::Bar::kLeftSpell && a_query.bar != ReticleArcsAPI::Bar::kRightSpell)) {
					return false;
				}
				a_rgb = gHeatColor.load(std::memory_order_relaxed);
				return true;
			});
		}

		[[nodiscard]] float Part(float a_left, float a_of) { return std::clamp(a_left / std::max(a_of, 0.1f), 0.0f, 1.0f); }

		// the hands are out with a spell in either: the bars' moment with Only with a spell drawn on
		[[nodiscard]] bool SpellDrawn()
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !player->AsActorState()->IsWeaponDrawn()) {
				return false;
			}
			const auto spell = [player](bool a_left) {
				const auto* held = player->GetEquippedObject(a_left);
				if (!held) {
					return false;
				}
				// a staff and a scroll are a spell in hand while they count
				const auto* weapon = held->As<RE::TESObjectWEAP>();
				const bool  item = (weapon && weapon->IsStaff()) || held->Is(RE::FormType::Scroll);
				return held->Is(RE::FormType::Spell) || (item && ConfigNow().counts.stavesAndScrolls);
			};
			return spell(true) || spell(false);
		}

		void ChargeNow(BarState& a_state)
		{
			// asleep: every bar is empty, and an empty bar is not shown
			if (!MetersAwake()) {
				return;
			}
			const auto& s = ConfigNow();
			if (!s.enabled || !s.arcHeat) {
				return;
			}
			const auto v = PlayerView();
			switch (v.state) {
			case State::kSurge:  // the burst counting down
				a_state.active = true;
				a_state.drain = true;
				a_state.percent = Part(v.timer, v.timerOf);
				a_state.alarm = true;
				a_state.motion = Motion::kPulse;
				return;
			case State::kCooldown:  // the burnout draining
				a_state.active = true;
				a_state.drain = true;
				a_state.percent = Part(v.timer, v.timerOf);
				a_state.low = true;
				return;
			default:
				if (v.charge <= 0.5f || (s.arcOnlyDrawn && !SpellDrawn())) {
					return;
				}
				a_state.active = true;
				a_state.percent = std::clamp(v.charge / Heat::kFull, 0.0f, 1.0f);
				a_state.rim = v.ready && v.gate == Heat::GateNow::kOpen;  // full, and the key would let it go
				a_state.low = v.ready && v.gate != Heat::GateNow::kOpen;  // full, held back by the heat
			}
		}

		void HeatNow(BarState& a_state)
		{
			if (!MetersAwake()) {
				return;
			}
			const auto& s = ConfigNow();
			if (!s.enabled || !s.arcHeat) {
				return;
			}
			const auto v = PlayerView();
			if (v.state == State::kCooldown || v.heat <= 0.5f || (s.arcOnlyDrawn && v.state != State::kSurge && !SpellDrawn())) {
				return;
			}
			a_state.active = true;
			a_state.segments = 4;
			a_state.percent = Heat::StageShare(v.heat, s.tuning);  // each piece a stage
			a_state.drain = v.state == State::kSurge;              // spent as power
			a_state.low = v.redZone;
			a_state.alarm = v.redZone;
			a_state.motion = v.stage == Heat::Stage::kOverheating                          ? Motion::kPulse :
			                 v.stage == Heat::Stage::kWarm || v.stage == Heat::Stage::kHot ? Motion::kFlow :
			                                                                                 Motion::kNone;
		}

		// Reticle Arcs calls these each frame as it draws: an error in them must not reach it
		void ChargeBar(float, BarState& a_state)
		{
			Safe::Guarded("the Reticle Arcs Surge bar", [&a_state] { ChargeNow(a_state); });
		}
		void HeatBar(float, BarState& a_state)
		{
			Safe::Guarded("the Reticle Arcs Heat bar", [&a_state] { HeatNow(a_state); });
		}

		// Reticle Arcs' settings page: the charge filling, Surge counting down, the burnout draining
		void ChargePreview(float a_time, BarState& a_state)
		{
			const float t = std::fmod(std::max(a_time, 0.0f) / 6.0f, 1.0f);
			a_state.active = true;
			if (t < 0.5f) {
				a_state.percent = t / 0.5f;
				a_state.rim = a_state.percent >= 0.99f;
			} else if (t < 0.75f) {
				a_state.drain = true;
				a_state.percent = 1.0f - (t - 0.5f) / 0.25f;
				a_state.alarm = true;
				a_state.motion = Motion::kPulse;
			} else {
				a_state.drain = true;
				a_state.percent = 1.0f - (t - 0.75f) / 0.25f;
				a_state.low = true;
			}
		}

		// ... and the heat climbing through the stages into the red, then cooling
		void HeatPreview(float a_time, BarState& a_state)
		{
			const float t = std::fmod(std::max(a_time, 0.0f) / 6.0f, 1.0f);
			a_state.active = true;
			a_state.segments = 4;
			a_state.percent = t < 0.6f ? t / 0.6f : 1.0f - (t - 0.6f) / 0.4f;
			a_state.low = a_state.alarm = a_state.percent >= 0.85f;
			a_state.motion = a_state.percent >= 0.75f ? Motion::kPulse : a_state.percent >= 0.25f ? Motion::kFlow :
			                                                                                        Motion::kNone;
		}
	}

	void RegisterArcBar()
	{
		if (!::GetModuleHandleW(L"ReticleArcs.dll")) {
			return;  // no Reticle Arcs: TrueHUD's bar only
		}
		gInstalled = true;
		// its spell arcs' colors need interface 2 (Reticle Arcs 2.0); the bars need only 1, so an older Reticle Arcs still takes them
		gColorArcs = ReticleArcsAPI::Request(2);
		gOffered = gColorArcs != nullptr;
		SKSE::log::info("Reticle Arcs: its spell arcs {}", gColorArcs ? "can take the Heat's color (Heat colors on Reticle Arcs' spell arcs)" :
																		"cannot take colors (older than 2.0)");
		auto* arcs = ReticleArcsAPI::Request(1);
		if (!arcs) {
			SKSE::log::info("Reticle Arcs is too old for add-on bars; TrueHUD's bar only");
			return;
		}
		ReticleArcsAPI::BarDefinition charge;
		charge.id = "CrossfireCharge";
		charge.name = "Crossfire";
		charge.tooltip = "Crossfire's Surge bar: it fills with casting, then Surge counting down and the burnout draining.";
		charge.placement = "top";
		charge.update = ChargeBar;
		charge.preview = ChargePreview;
		ReticleArcsAPI::BarDefinition heat;
		heat.id = "CrossfireHeat";
		heat.name = "Crossfire heat";
		heat.tooltip = "Crossfire's Heat: how hard the casting runs - Warm, Hot, Overheating, and the red zone.";
		heat.placement = "top";
		heat.update = HeatBar;
		heat.preview = HeatPreview;
		const bool tookCharge = arcs->RegisterBar(charge);
		const bool tookHeat = arcs->RegisterBar(heat);
		gTaken = tookCharge || tookHeat;  // the switch shows whichever it took
		SKSE::log::info("Reticle Arcs (interface {}): the Surge bar {}, the Heat bar {}", arcs->GetVersion(), tookCharge ? "taken" : "refused",
			tookHeat ? "taken" : "refused (ReticleArcs.log says why)");
	}

	bool ArcBarTaken() noexcept { return gTaken.load(std::memory_order_relaxed); }
	bool ArcsInstalled() noexcept { return gInstalled.load(std::memory_order_relaxed); }
	bool ArcColorsOffered() noexcept { return gOffered.load(std::memory_order_relaxed); }

	void UpdateArcColors(const MeterView& a_v, const Settings& a_s)
	{
		gHeatColor.store(HeatColor(a_v), std::memory_order_relaxed);
		const bool want = gColorArcs && a_s.enabled && a_s.arcColors;
		gColorWanted.store(want, std::memory_order_relaxed);
		if (want == gColoring) {
			return;
		}
		// one provider at a time in Reticle Arcs, the last set wins, and it cannot say whose is current: ours is set when wanted and
		// never cleared - switched off it answers false (the player's own colors), so another add-on's provider set since is kept
		if (want) {
			gColorArcs->SetColorProvider(&SpellArcColor);
		}
		gColoring = want;
		SKSE::log::info("Reticle Arcs' spell arcs: {}", want ? "in the Heat's color" : "back in the player's own colors");
	}
}
