// Spell Mastery Heat - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// What the files share. The file map is at the top of main.cpp.

#pragma once

#include "FrameCost.h"
#include "Heat.h"
#include "Scaled.h"
#include "SettingsText.h"

namespace Plugin
{
	// ------------------------------------------------------------------ Settings.cpp: the settings (SettingsText.h)
	// The one shared copy lives in Settings.cpp behind a lock: the menu (render thread), DevBench (its own thread) and the
	// key capture (the input thread) change it while the main thread reads it every frame, so everyone works on a copy.
	[[nodiscard]] Settings Config();
	void                   SetConfig(const Settings& a_settings);
	bool                   ApplySetting(std::string_view a_key, int a_value);
	void                   ApplyPreset(std::size_t a_preset);      // SettingsText::kPresets
	void                   ApplyVisualPreset(bool a_performance);  // Full or Performance (kVisuals), the clashes' three too; not saved
	void                   LoadSettings();
	bool                   ReloadAdvanced();  // the advanced file read again (a hand edit while the game runs)
	void                   SaveSettings();

	// ------------------------------------------------------------------ Spells.cpp: what a spell is to the meter
	struct SpellInfo
	{
		Heat::School     school{ Heat::School::kNone };
		Heat::SpellFacts facts{};
		bool             held{ false };  // a concentration spell
		int              element{ 0 };   // 0 none, 1 fire, 2 frost, 3 shock: the hand glow's color
	};
	[[nodiscard]] SpellInfo Read(const RE::MagicItem* a_item);
	// the item's costliest effect (the game's own "which school is this"), else its first; null for none (the clashes read it too)
	[[nodiscard]] const RE::EffectSetting* MainEffect(const RE::MagicItem* a_item);
	void                                   NewReadFrame();  // main thread, each frame: Read's kept answers are from this frame on read afresh
	[[nodiscard]] std::uint32_t            ReadFrameNow();  // the frames counted so far (what is kept is kept by it)
	// whether this effect's magnitude is boosted, by the Boost setting (damage only, or every hostile effect)
	[[nodiscard]] bool Boosted(const RE::EffectSetting* a_effect, Heat::Boost a_boost);

	// ------------------------------------------------------------------ Meters.cpp: the meters (the player's, and enemies')
	void OnCast(RE::Actor* a_caster, const RE::MagicItem* a_item);  // any thread: the game's spell cast event
	void Frame(float a_delta);                                      // main thread, from the player's update, only while MetersAwake
	// the pass sleeps on a cold mod: a cast, the key, a setting or a load wakes it, and it goes back to sleep by itself
	void                        WakeMeters() noexcept;              // any thread
	[[nodiscard]] bool          MetersAwake() noexcept;             // any thread
	void                        PlayerBeganCast() noexcept;         // any thread: her hand began or fired a spell
	[[nodiscard]] std::uint32_t PlayerCastsNow() noexcept;          // any thread: how many so far (a retry waits for the next one, never for a clock)
	[[nodiscard]] std::uint32_t MeterFrames() noexcept;             // any thread: the frames the pass has run (DevBench: none on a cold mod)
	void                        NoteActorLeft(RE::FormID a_actor);  // any thread: an actor left combat or died (an enemy's meter is asked about it)
	struct FrameCost
	{
		float usAvg{ 0.0f }, usMax{ 0.0f };  // the whole mod's time a frame on the main thread, microseconds (about the last 20 frames; the worst since the game was loaded)
	};
	void                    NoteFrameCost(float a_us);  // main thread: the meters' and the clashes' time this frame
	[[nodiscard]] FrameCost FrameCostNow();
	[[nodiscard]] float     Multiplier(RE::Actor* a_caster, const RE::MagicItem* a_item, const RE::EffectSetting* a_effect);  // any thread
	// a_text written to a_path.tmp, then swapped in whole (a crash mid-write cannot leave half a file); false and logged on failure
	bool WriteWhole(const std::filesystem::path& a_path, std::string_view a_text, std::ios::openmode a_mode);
	void ReleaseAll();                   // the meters reset and every light, art and mark of ours let go
	void ResetAll();                     // a game is loading
	void PressOverdriveKey();            // any thread: the key went down (acted on next frame, if the game is not in a menu)
	void HoldOverdriveKey(bool a_down);  // any thread: the key held or let go (the focus gate)
	// the bench (DevBench, the Debug page): the player's bars, on the next frame
	void BenchSetCharge(float a_charge);
	void BenchSetHeat(float a_heat);
	void BenchForceStage(Heat::Stage a_stage);

	struct MeterView
	{
		float              charge{ 0.0f };  // the Overdrive bar, 0 to 100
		float              heat{ 0.0f };    // the Heat bar, 0 to 100
		Heat::Stage        stage{ Heat::Stage::kCold };
		Heat::Meter::State state{ Heat::Meter::State::kBuilding };
		float              timer{ 0.0f }, timerOf{ 1.0f };  // Overdrive's or the cooldown's seconds left, and of how many
		bool               ready{ false };                  // the Overdrive bar full, waiting for the gate or the key
		Heat::GateNow      gate{ Heat::GateNow::kOpen };
		float              bandLow{ 50.0f }, redLine{ 85.0f };  // the sweet spot on the Heat bar, for drawing it
		bool               redZone{ false };
		float              focus{ 0.0f };    // the focus gate's hold so far, 0 to 1
		float              misfire{ 0.0f };  // a misfire's flash, 1 as it happens down to 0
		int                misfires{ 0 };    // since the game was loaded
		Heat::School       last{ Heat::School::kNone };
		float              bonus{ 1.0f };  // a spell's multiplier now
		float              regen{ 1.0f };  // magicka regeneration now, against normal
		std::size_t        enemies{ 0 };   // enemies with a meter of their own
		std::uint64_t      boosted{ 0 };   // effects boosted since the game started
	};
	[[nodiscard]] MeterView PlayerView();                  // a copy, from any thread
	[[nodiscard]] float     ChargeOf(RE::Actor* a_actor);  // any thread: an actor's Overdrive bar, 0 when it has none

	// ------------------------------------------------------------------ TrueHud.cpp: the Overdrive bar as TrueHUD's special bar
	enum class TrueHudState : std::uint8_t
	{
		kMissing,  // TrueHUD is not installed
		kOff,      // the switch is off
		kTaken,    // another mod holds the special bar
		kOurs
	};
	void                       FindTrueHud();                                             // SKSE's post-load
	void                       UpdateTrueHud(const MeterView& a_v, const Settings& a_s);  // main thread, from the meters' pass
	void                       ForgetTrueHud();                                           // a game is loading
	[[nodiscard]] TrueHudState TrueHudNow();
	// the Overdrive bar's color for the Heat now, 0xRRGGBB - TrueHUD's bar and the struggle bar's Overdrive ring wear it
	[[nodiscard]] std::uint32_t HeatColor(const MeterView& a_v);

	// ------------------------------------------------------------------ Overload.cpp: the overcharge on the spells themselves
	void                UpdateOverload(const MeterView& a_v, const Settings& a_s, float a_dt);  // main thread, from the meters' pass, before the hands
	[[nodiscard]] bool  OverloadAtRest();                                                       // main thread: nothing grown, lingering or waiting to go back
	void                ReleaseOverload();                                                      // every art and projectile back as it was found
	[[nodiscard]] float HandLightFactor(std::size_t a_hand);                                    // 1, or a dim ember while that hand's spell sputters out
	void                NoteSpawned(RE::TESObjectREFR* a_ref);                                  // any thread: an explosion or hazard was just made (the hooks)
	void                NoteHit(RE::Actor* a_target, RE::FormID a_source);                      // any thread: the player's spell a_source hit a_target (the hit event)
	void                NoteHitArt(RE::ModelReferenceEffect* a_effect);                         // any thread: an art effect just started (the hook in main.cpp)
	// main thread: the player's spell projectiles in the world, gathered once a frame on the first ask
	[[nodiscard]] const std::vector<RE::NiPointer<RE::Projectile>>& PlayerSpellsNow(RE::PlayerCharacter* a_player);
	void                                                            ReleaseSpellsNow();  // the end of the frame: they are let go
	struct OverloadView
	{
		float         power{ 1.0f };                          // the spells' size now (Overload::Growth, eased; the focus pull not in it)
		std::size_t   arts{ 0 }, projectiles{ 0 }, out{ 0 };  // casting arts and projectiles ours this frame, hands sputtered out
		float         wild{ 0.0f };                           // the red zone's wildness now (Overload::RedDepth, eased)
		float         pull{ 1.0f };                           // Overdrive's focus pull now
		std::size_t   impacts{ 0 }, hits{ 0 };                // our explosions / hazards grown, and the player's hit art sped, this frame
		std::uint32_t explosions{ 0 }, hazards{ 0 };          // ours grown since the game was loaded
		std::uint32_t flares{ 0 }, sparks{ 0 };               // focus flares and red-zone sparks played since the game was loaded
		std::uint32_t effectModels{ 0 };                      // of our 8 effect models, how many were found
		std::uint32_t embers{ 0 }, afterglows{ 0 };           // the lingering effects played since the game was loaded: hand embers,
		std::uint32_t hitGlows{ 0 }, smoulders{ 0 };          // hand afterglows, hit afterglows, smoulders
	};
	[[nodiscard]] OverloadView OverloadNow();

	// ------------------------------------------------------------------ Marks.cpp: the scorch and frost marks (Marks.h)
	void               UpdateMarks(const MeterView& a_v, const Settings& a_s, float a_dt);                    // main thread, from the meters' pass
	void               ReleaseMarks();                                                                        // every mark and its look ended (switched off, a game loading)
	[[nodiscard]] bool MarksAtRest();                                                                         // main thread: no mark alive
	void               NoteImpact(RE::Projectile* a_projectile, const RE::Projectile::ImpactData* a_impact);  // any thread: the game's AddImpact (main.cpp)
	struct MarksView
	{
		std::uint32_t alive{ 0 }, made{ 0 }, hurt{ 0 };  // marks alive now, made and hurts dealt since the game started
	};
	[[nodiscard]] MarksView MarksNow();

	// ------------------------------------------------------------------ Hands.cpp: the lights on the casting hands
	void               UpdateHands(Heat::Stage a_left, Heat::Stage a_right, const Settings& a_settings);  // main thread
	void               ReleaseHands();                                                                    // every light back as we found it, our own taken down
	[[nodiscard]] bool HandsAtRest();                                                                     // main thread: no light of a hand scaled, none of our own
	void               RenewHandGlow();                                                                   // main thread: a loading screen ended; our own lights are hung anew next frame
	// main thread: where a light of ours on a hand hangs in both views - the third-person body's magic node (a light under the
	// first-person skeleton lights nothing in the world on ENB / Vanilla)
	[[nodiscard]] RE::NiNode* HandLightNode(RE::PlayerCharacter* a_player, std::size_t a_hand);
	void                      PlayerNodesChanged() noexcept;  // any thread: SKSE says the player's 3D was rebuilt (the magic nodes are found again)
	struct HandsView
	{
		std::size_t scaled{ 0 }, frozen{ 0 }, own{ 0 };
		float       factor[2]{ 1.0f, 1.0f };
	};
	[[nodiscard]] HandsView HandsNow();

	// ------------------------------------------------------------------ main.cpp: the Overdrive key, captured from the menu
	void               CaptureKey(bool a_on);
	[[nodiscard]] bool CapturingKey();

	// ------------------------------------------------------------------ Arcs.cpp: the heat meter as a Reticle Arcs bar
	void               RegisterArcBar();                                            // SKSE's post-load: Reticle Arcs takes add-on bars only until data load
	[[nodiscard]] bool ArcBarTaken() noexcept;                                      // Reticle Arcs took it (the switch decides whether it shows)
	[[nodiscard]] bool ArcsInstalled() noexcept;                                    // Reticle Arcs is loaded, whether or not it took the bars
	[[nodiscard]] bool ArcColorsOffered() noexcept;                                 // Reticle Arcs 2.0+: its own spell arcs may take our colors
	void               UpdateArcColors(const MeterView& a_v, const Settings& a_s);  // main thread, from the meters' pass: the Heat's color, and the switch

	// ------------------------------------------------------------------ Menu.cpp
	void RegisterMenu();

	// ------------------------------------------------------------------ DevBench.cpp
	void OfferToDevBench();
}
