// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The Surge bar as TrueHUD's special bar (TrueHUD by Ersh, GPL-3.0; TrueHUDAPI.h copied unchanged): the extra bar under
// the player's health, magicka and stamina, and on the floating bars of enemies whose spells build heat. Filled with the
// charge, colored by the Heat's stage, flashed when Surge is ready and at a misfire. TrueHUD lets one mod own its
// special bar at a time: when another holds it, Crossfire says so in its log and on the Debug page, and leaves it be.

#include "Guarded.h"
#include "Plugin.h"

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
// TrueHUD's published interface, copied unchanged; it calls GetModuleHandle with a narrow name, and its warnings are not ours
#pragma warning(push, 0)
#if defined(__clang__)
#	pragma clang diagnostic push
#	pragma clang diagnostic ignored "-Weverything"
#endif
#pragma push_macro("GetModuleHandle")
#undef GetModuleHandle
#define GetModuleHandle GetModuleHandleA
#include "TrueHUDAPI.h"
#pragma pop_macro("GetModuleHandle")
#if defined(__clang__)
#	pragma clang diagnostic pop
#endif
#pragma warning(pop)

namespace Plugin
{
	namespace
	{
		using TRUEHUD_API::APIResult;

		// another mod may give the special bar up later and TrueHUD sends no word of it: asked again at the player's next cast, never on a clock
		constexpr std::uint32_t kAskAtOnce = 0xFFFFFFFF;

		TRUEHUD_API::IVTrueHUD2* gApi = nullptr;
		bool                     gOld = false;  // main thread: it is there without interface 2
		bool                     gOwned = false, gWasReady = false;
		std::uint32_t            gAskedAtCast = kAskAtOnce;
		bool                     gTakenLogged = false;  // said once, not at every cast
		std::uint32_t            gColor = 0;
		int                      gMisfires = 0;
		std::atomic<int>         gState{ static_cast<int>(TrueHudState::kMissing) };

		// the bar's color for the Heat's stage, 0xRRGGBB: tan cold, amber, orange, flame, red in the red zone, white-hot in
		// Surge, ash in the burnout
		std::uint32_t ColorOf(const MeterView& a_v)
		{
			using S = Heat::Meter::State;
			if (a_v.state == S::kSurge) {
				return 0xFFF0C8;
			}
			if (a_v.state == S::kCooldown) {
				return 0x7A8A9E;
			}
			if (a_v.redZone) {
				return 0xD81E10;
			}
			switch (a_v.stage) {
			case Heat::Stage::kWarm:
				return 0xE0A040;
			case Heat::Stage::kHot:
				return 0xF07820;
			case Heat::Stage::kOverheating:
				return 0xFF4A1A;
			default:
				return 0xB09A7C;
			}
		}

		// TrueHUD asks these on its own thread for each actor whose bar it draws
		float Current(RE::Actor* a_actor)
		{
			return Safe::Guarded("TrueHUD's bar", 0.0f, [a_actor] { return ChargeOf(a_actor); });
		}
		float Most(RE::Actor*) { return Heat::kFull; }

		void Take()
		{
			const auto handle = SKSE::GetPluginHandle();
			const auto r = gApi->RequestSpecialResourceBarsControl(handle);
			auto       registered = APIResult::NotOwner;
			if (r == APIResult::OK || r == APIResult::AlreadyGiven) {
				// special mode off: in it TrueHUD reads the most as the bar's resting value, and ours rests at 0 (empty)
				registered = gApi->RegisterSpecialResourceFunctions(handle, TRUEHUD_API::SpecialResourceCallback(Current),
					TRUEHUD_API::SpecialResourceCallback(Most), false);
				gOwned = registered == APIResult::OK;
				if (!gOwned) {
					gApi->ReleaseSpecialResourceBarControl(handle);  // given control but not the bar: hand it back
				}
			}
			if (gOwned || r != APIResult::AlreadyTaken || !gTakenLogged) {
				SKSE::log::info("TrueHUD's special bar: {} (asked: {}, registered: {})",
					gOwned ? "the Surge bar" : "not ours - asked again at the next cast", static_cast<int>(r), static_cast<int>(registered));
				gTakenLogged = !gOwned;
			}
		}

		void Let()
		{
			const auto handle = SKSE::GetPluginHandle();
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				gApi->RevertSpecialBarColor(player->GetHandle(), TRUEHUD_API::BarColorType::BarColor);
			}
			gApi->ReleaseSpecialResourceBarControl(handle);
			gOwned = false;
			gColor = 0;
			gAskedAtCast = kAskAtOnce;  // switched on again: asked at once
			SKSE::log::info("TrueHUD's special bar: given back (switched off)");
		}
	}

	void FindTrueHud()
	{
		gApi = static_cast<TRUEHUD_API::IVTrueHUD2*>(TRUEHUD_API::RequestPluginAPI(TRUEHUD_API::InterfaceVersion::V2));
		gOld = !gApi && ::GetModuleHandleW(L"TrueHUD.dll");
		SKSE::log::info("TrueHUD: {}", gApi ? "found" : gOld ? "installed, but too old for add-on bars - update it for the Surge bar" :
															   "not installed - the bars show only as Reticle Arcs arcs, when that is on");
	}

	void UpdateTrueHud(const MeterView& a_v, const Settings& a_s)
	{
		if (!gApi) {
			gState = static_cast<int>(gOld ? TrueHudState::kOld : TrueHudState::kMissing);
			return;
		}
		const bool want = a_s.enabled && a_s.bar;
		if (want && !gOwned && gAskedAtCast != PlayerCastsNow()) {
			gAskedAtCast = PlayerCastsNow();
			Take();
		} else if (!want && gOwned) {
			Let();
		} else if (!want) {
			gAskedAtCast = kAskAtOnce;  // refused before and switched off: switched on again, it asks at once
		}
		if (!gOwned) {
			gState = static_cast<int>(want ? TrueHudState::kTaken : TrueHudState::kOff);
			// followed while the bar is not ours too, so taking it back flashes nothing that happened meanwhile
			gWasReady = a_v.ready;
			gMisfires = a_v.misfires;
			return;
		}
		gState = static_cast<int>(TrueHudState::kOurs);
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		const auto me = player->GetHandle();
		if (const auto color = ColorOf(a_v); color != gColor) {
			gApi->OverrideSpecialBarColor(me, TRUEHUD_API::BarColorType::BarColor, color);
			gColor = color;
		}
		const auto handle = SKSE::GetPluginHandle();
		if (a_v.ready && !gWasReady) {
			gApi->FlashActorSpecialBar(handle, me, false);
		}
		if (a_v.misfires > gMisfires) {
			gApi->FlashActorSpecialBar(handle, me, true);
		}
		gWasReady = a_v.ready;
		gMisfires = a_v.misfires;
	}

	void ForgetTrueHud()
	{
		gColor = 0;  // the player's bar is made again with a new game: its color is sent again
		gAskedAtCast = kAskAtOnce;
		gWasReady = false;
		gMisfires = 0;
	}

	TrueHudState TrueHudNow() { return static_cast<TrueHudState>(gState.load()); }

	std::uint32_t HeatColor(const MeterView& a_v) { return ColorOf(a_v); }
}
