// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// What the files share. The file map is at the top of main.cpp.

#pragma once

#include "FrameCost.h"
#include "Heat.h"
#include "GlowScaled.h"
#include "SettingsText.h"

namespace Plugin
{
	// ------------------------------------------------------------------ Lighting.cpp: which lighting the game draws with
	void ReadLighting();  // main thread, at data load (the shared GameLighting.h)

	// ------------------------------------------------------------------ Settings.cpp: the settings (SettingsText.h)
	// The one shared copy lives in Settings.cpp behind a lock: the menu (render thread), DevBench (its own thread) and the
	// key capture (the input thread) change it while the main thread reads it every frame, so everyone works on a copy.
	[[nodiscard]] Settings Config();
	// ... and the change count of that very copy (a_gen): an input judged by it carries the count, so a switch-off tells it apart
	[[nodiscard]] Settings Config(std::uint64_t& a_gen);
	// any thread: this thread's own copy, made again only after a setting changed - for a hook or a draw that reads the settings
	// many times a second; good until this thread's next call
	[[nodiscard]] const Settings& ConfigNow();
	[[nodiscard]] const Settings& ConfigNow(std::uint64_t& a_gen);  // ... and the copy's own change count
	void                          SetConfig(const Settings& a_settings);
	bool                          ApplySetting(std::string_view a_key, int a_value);
	void                          ApplyPreset(std::size_t a_preset);  // SettingsText::kPresets
	// any thread: Full or Performance (kVisuals), these settings' switches and the clashes' six as one operation; a_save: written too
	void ApplyVisualPreset(bool a_performance, bool a_save = false);
	void LoadSettings();
	// any thread: the Advanced Settings file and the Custom file read again; Crossfire::ReloadFiles is what the menu and DevBench call
	bool                             ReloadAdvanced();
	[[nodiscard]] std::vector<float> ClashNumbers();  // any thread: the clashes' numbers as those files give them (Core::Numbers)
	void                             SaveSettings();  // any thread: Crossfire.ini, both the menu's settings and the clash pages' switches
	// any thread: a slider is being dragged. It is saved as it is let go; a page closed with the slider still held never hears that, so
	// the meters' pass saves it a second after the last change
	void               SaveSoon() noexcept;
	[[nodiscard]] bool SaveIfOwed();  // main thread, from that pass: true while one is still owed (the pass stays awake for it)
	// main thread, at data load: Crossfire.ini's text as it was read, for the clashes' half, and whether it was missing
	[[nodiscard]] std::string MenuFileText();
	[[nodiscard]] bool        MenuFileMissing();
	// Crossfire.ini was there at the start and could not be read whole: nothing is saved over it. A damaged file's values that
	// could still be read are used (the rest stay at their defaults) - the menu says saves are held, not that the file was ignored
	[[nodiscard]] bool MenuFileUnread() noexcept;
	// the Advanced Settings file or its Custom file could not be read at the last read (the start, or the menu's button)
	[[nodiscard]] bool AdvancedFilesUnread();
	[[nodiscard]] bool AdvancedFilesDamaged();  // read, with bytes in it that are no UTF-8
	[[nodiscard]] bool AdvancedFilesKeptOld();  // ... and it was a reload while the game ran: the numbers in use before stay
	// the last save of Crossfire.ini failed
	[[nodiscard]] bool SaveFailed() noexcept;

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
	// what counts, one rule for the bars, the bonus and everything drawn from them (Heat::BuildsHeat): a spell does; a staff or a scroll,
	// healing and wards behind their switches; a shout, a power and anything else never
	[[nodiscard]] bool Counted(const RE::MagicItem* a_item);  // any thread
	void               NewReadFrame();                        // main thread, each frame: Read's kept answers are from this frame on read afresh
	// whether this effect's magnitude is boosted, by the Boost setting (damage only, or every hostile effect)
	[[nodiscard]] bool Boosted(const RE::EffectSetting* a_effect, Heat::Boost a_boost);

	// ------------------------------------------------------------------ Meters.cpp: the meters (the player's, and enemies')
	void OnCast(RE::Actor* a_caster, RE::FormID a_spell);  // any thread: the game's spell cast event (looked up only if it counts)
	void Frame(float a_delta);                             // main thread, from the player's update, only while MetersAwake
	// the pass sleeps on a cold mod: a cast, the key, a setting or a load wakes it, and it goes back to sleep by itself
	void               WakeMeters() noexcept;   // any thread
	void               WardHit() noexcept;      // any thread: the game's ward-hit event (Wards feed Surge on: the pass reads the ward)
	[[nodiscard]] bool MetersAwake() noexcept;  // any thread
	// main thread, the player's update: whether the meters' pass runs this frame (woken, running, or its timer is up)
	[[nodiscard]] bool MetersDue(std::uint32_t a_armed, float a_delta) noexcept;
	// main thread: nothing of the overcharge moves frame by frame - the pass may sleep on a timer
	[[nodiscard]] bool SurgeQuiet();
	// main thread: the pass slept on a timer - the growth takes its target at once
	void SurgeWoke();
	// the one word the player's update reads on a cold mod: a bit per pass, woken or still running (framework section 7)
	enum ArmedBits : std::uint32_t
	{
		kMetersWoken = 1,
		kMetersRunning = 2,
		kClashesWoken = 4,
		kClashesRunning = 8,
		// the meters' pass asleep until a set time: nothing moves frame by frame
		kMetersTimed = 16
	};
	inline std::atomic<std::uint32_t> gArmed{ kMetersWoken | kClashesWoken };
	[[nodiscard]] bool                MarksOpen() noexcept;                                // any thread: Overheating or Surge with marks on - the impact hooks note only then
	[[nodiscard]] bool                NotingHitArt() noexcept;                             // any thread: the player's hit art is watched - the art hook notes only then
	[[nodiscard]] bool                NotingSpells() noexcept;                             // any thread: the player's spells grow - the Load3D hook notes their projectiles only then
	void                              NoteProjectileLoaded(RE::Projectile* a_projectile);  // any thread: a projectile's 3D loaded (main.cpp)
	// any thread: the player's hands' casting art is grown - the art copy hook sizes a new copy only then
	[[nodiscard]] bool SizingHandArt() noexcept;
	// any thread: an art object's model was copied (main.cpp's Clone3D hook); a copy of the art in their hands is sized before it shows
	void                        NoteArtCopy(const RE::BGSArtObject* a_art, RE::TESObjectREFR* a_ref, RE::NiAVObject* a_copy);
	void                        PlayerBeganCast() noexcept;         // any thread: the player's hand began or fired a spell
	[[nodiscard]] std::uint32_t PlayerCastsNow() noexcept;          // any thread: how many so far (a retry waits for the next one, never for a clock)
	[[nodiscard]] std::uint32_t MeterFrames() noexcept;             // any thread: the frames the pass has run (DevBench: none on a cold mod)
	void                        NoteActorLeft(RE::FormID a_actor);  // any thread: an actor left combat or died (wakes the pass, which asks every enemy meter)
	struct FrameCost
	{
		float usAvg{ 0.0f }, usMax{ 0.0f };  // the whole mod's time a frame on the main thread, microseconds (about the last 20 frames; the worst since the game was loaded)
	};
	void                    NoteFrameCost(float a_us);  // main thread: the meters' and the clashes' time this frame
	[[nodiscard]] FrameCost FrameCostNow();
	[[nodiscard]] float     Multiplier(RE::Actor* a_caster, const RE::MagicItem* a_item, const RE::EffectSetting* a_effect);  // any thread
	// the meters reset and every light, art and mark of ours let go; a_keepAfter: casts taken under settings newer than that stay
	void ReleaseAll(std::uint64_t a_keepAfter = UINT64_MAX);
	void PressSurgeKey();            // any thread: the key went down (acted on next frame, if the game is not in a menu)
	void HoldSurgeKey(bool a_down);  // any thread: the key held or let go (the focus gate)
	// the bench (DevBench, the Debug page): the player's bars, on the next frame; false while Crossfire is off (nothing is taken then,
	// as with the key, so nothing plays at the switch-on)
	bool BenchHoldSurgeKey(bool a_down);  // DevBench holds the key or lets it go (kept apart from the real key); a let-go is always taken
	bool BenchSetCharge(float a_charge);
	bool BenchSetHeat(float a_heat);
	bool BenchForceStage(Heat::Stage a_stage);

	struct MeterView
	{
		float              charge{ 0.0f };  // the Surge bar, 0 to 100
		float              heat{ 0.0f };    // the Heat bar, 0 to 100
		Heat::Stage        stage{ Heat::Stage::kCold };
		Heat::Meter::State state{ Heat::Meter::State::kBuilding };
		float              timer{ 0.0f }, timerOf{ 1.0f };  // Surge's or the cooldown's seconds left, and of how many
		bool               ready{ false };                  // the Surge bar full, waiting for the gate or the key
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
	[[nodiscard]] float     ChargeOf(RE::Actor* a_actor);  // any thread: an actor's Surge bar, 0 when it has none

	// ------------------------------------------------------------------ TrueHud.cpp: the Surge bar as TrueHUD's special bar
	enum class TrueHudState : std::uint8_t
	{
		kMissing,  // TrueHUD is not installed
		kOld,      // it is, without the interface our bar needs
		kOff,      // the switch is off
		kTaken,    // another mod holds the special bar
		kOurs
	};
	void                       FindTrueHud();                                             // SKSE's post-load
	void                       UpdateTrueHud(const MeterView& a_v, const Settings& a_s);  // main thread, from the meters' pass
	void                       ForgetTrueHud();                                           // a game is loading
	[[nodiscard]] TrueHudState TrueHudNow();
	// the Surge bar's color for the Heat now, 0xRRGGBB - TrueHUD's bar and the struggle bar's Surge ring wear it
	[[nodiscard]] std::uint32_t HeatColor(const MeterView& a_v);

	// ------------------------------------------------------------------ Surge.cpp: the overcharge on the spells themselves
	void                UpdateSurge(const MeterView& a_v, const Settings& a_s, float a_dt);  // main thread, from the meters' pass, before the hands
	[[nodiscard]] bool  SurgeAtRest();                                                       // main thread: nothing grown, lingering or waiting to go back
	void                ReleaseSurge();                                                      // every art and projectile back as it was found
	[[nodiscard]] float HandLightFactor(std::size_t a_hand);                                 // 1, a dim ember while that hand's spell sputters out, a flare with a red-zone swell
	void                NoteSpawned(RE::TESObjectREFR* a_ref);                               // any thread: an explosion or hazard was just made (the hooks)
	void                NoteHit(RE::Actor* a_target, RE::FormID a_source);                   // any thread: the player's spell a_source hit a_target (the hit event)
	void                NoteHitArt(RE::ModelReferenceEffect* a_effect);                      // any thread: an art effect just started (the hook in main.cpp)
	// main thread, the meters' pass: with Enemy spells grow on, each enemy mage whose spells grow and how big (its own Surge bar,
	// as the player's grow), made fresh each pass before UpdateSurge reads it
	struct EnemyGrowth
	{
		RE::NiPointer<RE::Actor> actor;
		std::uint32_t            handle{ 0 };  // its handle's number, for the projectile hook's thread
		float                    size{ 1.0f };
	};
	inline constexpr std::size_t                  kMostEnemiesGrowing = 16;  // a battle's worth of mages; more grow no further
	[[nodiscard]] const std::vector<EnemyGrowth>& EnemiesGrowing();
	// main thread: the player's spell projectiles still flying, of those noted as their 3D loaded (once a frame, on the first ask)
	[[nodiscard]] const std::vector<RE::NiPointer<RE::Projectile>>& PlayerSpellsNow(RE::PlayerCharacter* a_player);
	void                                                            ReleaseSpellsNow();  // the end of the frame: they are let go
	struct SurgeView
	{
		float         power{ 1.0f };                          // the spells' size now (Surge::Growth, eased; the focus pull not in it)
		std::size_t   arts{ 0 }, projectiles{ 0 }, out{ 0 };  // casting arts and projectiles ours this frame, hands sputtered out
		float         wild{ 0.0f };                           // the red zone's wildness now (Surge::RedDepth, eased)
		float         pull{ 1.0f };                           // Surge's focus pull now
		std::size_t   impacts{ 0 }, hits{ 0 };                // our explosions / hazards grown, and the player's hit art sped, this frame
		std::uint32_t explosions{ 0 }, hazards{ 0 };          // ours grown since the game was loaded
		std::uint32_t flares{ 0 }, sparks{ 0 };               // focus flares and red-zone sparks played since the game was loaded
		std::uint32_t effectModels{ 0 };                      // of our 9 effect models, how many were found
		std::uint32_t embers{ 0 }, afterglows{ 0 };           // the lingering effects played since the game was loaded: hand embers,
		std::uint32_t hitGlows{ 0 }, smoulders{ 0 };          // hand afterglows, hit afterglows, smoulders
		// copies of the hands' casting art sized as the game made them
		std::uint32_t copiesSized{ 0 };
		std::uint32_t flashes{ 0 };  // the flashes of light Surge fired with, since the game was loaded
		std::uint32_t vents{ 0 };    // the puffs of steam off the hands as a burnout started, since the game was loaded
	};
	[[nodiscard]] SurgeView SurgeNow();
	// main thread: our sparks of a hand shape (Crossfire::Core::HandShape) played once at a point and left there (a shock mark's crackle)
	bool PlaySparksAt(const RE::NiPoint3& a_at, RE::TESObjectCELL* a_cell, std::size_t a_shape, float a_scale);
	// main thread, once at data load: which of our effect models are installed - an archive read kept out of the game's frames
	void FindEffectModels();

	// ------------------------------------------------------------------ Cues.cpp: the Surge cycle's sounds (the game's own records)
	enum class Cue : std::uint8_t
	{
		kReady,
		kFire,
		kMisfire,
		kBurnout,
		kShove,
		kTotal
	};
	void PlayCue(Cue a_cue);  // main thread
	struct CuesView
	{
		std::uint32_t played{ 0 }, missing{ 0 };  // sounds played, and asked for but not had, since the game started
	};
	[[nodiscard]] CuesView CuesNow();

	// ------------------------------------------------------------------ Marks.cpp: the scorch, frost and shock marks (Marks.h)
	void                UpdateMarks(const MeterView& a_v, const Settings& a_s, float a_dt);                    // main thread, from the meters' pass
	void                ReleaseMarks();                                                                        // every mark and its look ended (switched off, a game loading)
	[[nodiscard]] bool  MarksAtRest();                                                                         // main thread: no mark alive
	[[nodiscard]] bool  MarksQuiet();                                                                          // main thread: no mark being made (live ones need no frame between their changes)
	[[nodiscard]] float MarksNextChange(const Settings& a_settings);                                           // main thread: seconds to a live mark's next hurt, crackle or end
	void                NoteImpact(RE::Projectile* a_projectile, const RE::Projectile::ImpactData* a_impact);  // any thread: the game's AddImpact (main.cpp)
	struct MarksView
	{
		std::uint32_t alive{ 0 }, made{ 0 }, hurt{ 0 };  // marks alive now, made and hurts dealt since the game started
		float         size{ 1.0f };                      // the largest alive mark's size (Marks::Mark::size)
	};
	[[nodiscard]] MarksView MarksNow();

	// ------------------------------------------------------------------ Hands.cpp: the lights on the casting hands
	void               UpdateHands(Heat::Stage a_left, Heat::Stage a_right, const Settings& a_settings);  // main thread
	void               ReleaseHands();                                                                    // every light back as we found it, our own taken down
	[[nodiscard]] bool HandsAtRest();                                                                     // main thread: no light of a hand scaled, none of our own
	[[nodiscard]] bool HandsQuiet();                                                                      // main thread: only Illuminated's / RELight's lights there, none of our own
	void               FindHandLightOwners();                                                             // data load: Illuminated's and RELight's hand-light factor exports
	void               RenewHandGlow();                                                                   // main thread: a loading screen ended; our own lights are hung anew next frame
	// main thread: where a light of ours on a hand hangs, in both views on the third-person body (a light under the first-person skeleton
	// lights nothing in the world on ENB / Vanilla). Beside the magic node, never under it: the game's own casting light takes the first light under that node for its own and writes the
	// spell's values into it. The node to hang on is the magic node's parent, `at` the magic node's own place in it
	struct HandSpot
	{
		RE::NiNode*  node{ nullptr };
		RE::NiPoint3 at{};
	};
	[[nodiscard]] HandSpot HandLightSpot(RE::PlayerCharacter* a_player, std::size_t a_hand);
	void                   PlayerNodesChanged() noexcept;  // any thread: SKSE says the player's 3D was rebuilt (the magic nodes are found again)
	struct HandsView
	{
		std::size_t scaled{ 0 }, frozen{ 0 }, own{ 0 };
		float       factor[2]{ 1.0f, 1.0f };
		std::size_t owned{ 0 };  // lights Illuminated or RELight scale themselves by the factor handed to them
	};
	[[nodiscard]] HandsView HandsNow();

	// ------------------------------------------------------------------ main.cpp: the Surge key, captured from the menu
	void CaptureKey(bool a_on);
	// asked by the page each time it is drawn, which is what keeps the wait alive: it ends a moment after the page is gone (KeyCapture.h)
	[[nodiscard]] bool CapturingKey();

	// ------------------------------------------------------------------ Arcs.cpp: the heat meter as a Reticle Arcs bar
	void               RegisterArcBar();                                            // SKSE's post-load: Reticle Arcs takes add-on bars only until data load
	[[nodiscard]] bool ArcBarTaken() noexcept;                                      // Reticle Arcs took it (the switch decides whether it shows)
	[[nodiscard]] bool ArcsInstalled() noexcept;                                    // Reticle Arcs is loaded, whether or not it took the bars
	[[nodiscard]] bool ArcColorsOffered() noexcept;                                 // Reticle Arcs 2.0+: its own spell arcs may take our colors
	void               UpdateArcColors(const MeterView& a_v, const Settings& a_s);  // main thread, from the meters' pass: the Heat's color, and the switch

	// ------------------------------------------------------------------ Menu.cpp
	// the log is written (PluginLog.h): the switches that add lines to it are shown only then
	[[nodiscard]] inline bool LogOpen() { return spdlog::get_level() != spdlog::level::off; }
	void                      RegisterMenu();       // the Settings page and Crossfire's section
	void                      RegisterDebugPage();  // the last page, after the clashes' two

	// ------------------------------------------------------------------ DevBench.cpp
	void OfferToDevBench();
	void MeterEvent(const char* a_topic, const MeterView& a_v) noexcept;  // main thread: "crossfire.surge", ".burnout", ".misfire", ".ready"; nothing without DevBench
}
