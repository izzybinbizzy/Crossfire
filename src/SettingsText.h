// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The settings, the settings files' keys and the three presets, with nothing of the game in it (tests/test_heat.cpp reads
// and writes them off the game; IniText.h does the menu file's reading and writing). Settings.cpp only opens the files and
// keeps the one shared copy. What is on or off and what is picked is in the menu and its file, every
// number in the Advanced Settings file:
//
//   Crossfire.ini                                 what the menu sets: [Settings] - every part on or off, the preset
//                                                        picked, the bars - and the clash pages' [Clashes] and [Struggles]
//   Crossfire - Advanced Settings.ini             every number, in sections, each explained (kAdvancedKnobs), laid
//                                                        out by the shared AdvancedLayout.h and read by AdvancedSettings.h
//   Crossfire - Advanced Settings - Custom.ini    the player's own lines; no download carries it, its lines win
//
// The presets (easy to hard): Milk Drinker, Dragonborn (the defaults), Aedra. A preset is a set of key values;
// the menu shows the one every value matches, else Custom. The order a number is settled in (the master's ruling, framework
// section 8): the shipped default, then the preset picked in the menu, then the player's own line - one in the
// Custom file, or one changed from its default in the Advanced Settings file - so a player's line always wins.

#pragma once

#include "AdvancedSettings.h"
#include "ClashCore.h"
#include "Heat.h"
#include "IniText.h"

#include <array>
#include <cstdint>
#include <istream>
#include <limits>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// a line the translation file carries (MenuParts.h)
#ifndef TR_MARK
#	define TR_MARK(x) x
#endif

namespace Plugin
{
	// The effects the Visuals presets cover: Full turns every one on; Performance turns off those whose bit is set in
	// Settings::performanceOff, which the advanced file's [Performance Preset] section sets, one line each. The last six are the
	// clashes'; the rest are these settings'.
	struct Visual
	{
		const char* key;
		bool        clash;
	};
	inline constexpr Visual kVisuals[]{ { "SpellGrowth", false }, { "ImpactsGrow", false }, { "RedZoneWild", false }, { "SurgeFocus", false },
		{ "FocusFlare", false }, { "RedSparks", false }, { "BurnoutFlicker", false }, { "Marks", false }, { "HandGlow", false },
		{ "LightGrowth", false }, { "HandEmbers", false }, { "HandAfterglow", false }, { "HitAfterglow", false }, { "Smoulder", false },
		{ "BurnoutSteam", false }, { "ClashDesigns", true }, { "ClashLight", true }, { "ParticleLights", true },
		{ "GroundBursts", true }, { "GroundSurfaces", true }, { "GroundSurge", true } };
	// the burnout's steam (14) stays on in Performance: a few puffs at one moment
	inline constexpr std::uint32_t kPerformanceDefault = (1u << 1) | (1u << 4) | (1u << 5) | (1u << 10) | (1u << 11) | (1u << 12) | (1u << 13) |
	                                                     (1u << 15) | (1u << 16) | (1u << 17) | (1u << 18) | (1u << 19) | (1u << 20);

	struct Settings
	{
		bool         enabled{ true };
		Heat::Tuning tuning{};
		Heat::Boost  boost{ Heat::Boost::kDamage };
		int          surgeKey{ 34 };
		bool         lightGrowth{ true };
		float        lightPerStage{ 0.15f };
		bool         handGlow{ true };
		bool         bar{ true };                // the Surge bar as TrueHUD's special bar (TrueHud.cpp)
		bool         spellGrowth{ true };        // the spells grow with the Surge bar (the art in hand, the projectiles)
		float        growthMax{ 0.75f };         // how much bigger with a full bar and through Surge: 1 = double (the presets' tiers)
		float        firstPersonGrowth{ 0.5f };  // in first person the spell in hand grows at most this much (the menu's slider)
		bool         impactsGrow{ true };        // the player's explosions, hazards and hit effects grow with them
		float        impactGrowth{ 0.75f };      // ... by this share of the spells' growth when they are made
		bool         redZoneWild{ true };        // Heat in the red outside Surge makes the spells act wild
		float        wildness{ 1.0f };           // how wild, 1 = as designed
		bool         surgeFocus{ true };         // Surge draws the spells in, then holds them steady
		bool         focusFlare{ true };         // ... and motes rush into each casting hand and flare there (Surge.cpp)
		bool         redSparks{ true };          // in the red zone the hands spit sparks now and then
		bool         burnoutFlicker{ true };     // the cooldown makes the spells sputter out
		bool         burnoutSteam{ true };       // steam rises off the hands as the burnout starts (Surge.cpp)
		bool         handEmbers{ true };         // after heavy casting embers / frost / sparks keep falling off the hands a while (Surge.cpp)
		bool         handAfterglow{ true };      // ... and the hand's light fades out slowly instead of going off
		bool         hitAfterglow{ true };       // where a spell hits, its light fades out slowly
		float        hitGlowStrength{ 1.0f };    // ... this bright, 1 = as designed
		bool         smoulder{ true };           // whoever a spell hits smoulders a moment (smoke, frost, sparks)
		bool         arcHeat{ false };           // both bars as Reticle Arcs arcs too (Arcs.cpp)
		bool         arcColors{ false };         // Reticle Arcs' own spell arcs in the Heat's color (Reticle Arcs 2.0+, Arcs.cpp)
		// the Reticle Arcs bars only while a spell is drawn (Surge and the burnout always)
		bool          arcOnlyDrawn{ false };
		bool          marks{ true };              // Overheating fire / frost / shock spells leave scorch / frost / shock marks (Marks.cpp)
		bool          markHurt{ true };           // ... and they hurt who stands in them
		int           markMax{ 6 };               // marks alive at once
		float         markSeconds{ 8.0f };        // how long a mark lasts
		float         markHurtPerSecond{ 5.0f };  // health a second at Overheating, x1.5 in Surge
		bool          markKillCredit{ false };    // a mark's kill is the player's, not nobody's
		Heat::Counts  counts{};
		bool          enemies{ false };
		bool          enemySpellsGrow{ false };  // with Enemies on, their spells grow with their own Surge bar
		bool          debugLog{ false };
		std::uint32_t performanceOff{ kPerformanceDefault };  // a bit per kVisuals entry: the Performance preset turns it off
		// the Surge cycle's sounds (Cues.cpp), each its own switch, and how loud they are
		bool  soundReady{ true };
		bool  soundFire{ true };
		bool  soundMisfire{ true };
		bool  soundBurnout{ true };
		bool  soundShove{ true };
		float soundVolume{ 0.7f };
		// the Difficulty preset picked in the menu (0 Milk Drinker, 1 Dragonborn, 2 Aedra): its numbers go over the shipped
		// defaults at every start, under the player's own lines
		int preset{ 1 };

		bool operator==(const Settings&) const = default;
	};

	namespace SettingsText
	{
		using IniText::Pct;
		using IniText::ReadInt;
		using IniText::ToPct;
		using Key = IniText::Key<Settings>;

		[[nodiscard]] inline int   Whole(float a_v) { return std::isfinite(a_v) ? static_cast<int>(std::lround(a_v)) : 0; }
		[[nodiscard]] inline float Within(int a_v, int a_lo, int a_hi) { return static_cast<float>(std::clamp(a_v, a_lo, a_hi)); }
		[[nodiscard]] inline int   On(bool a_v) { return a_v ? 1 : 0; }
		inline constexpr int       kNoKey = 0;
		inline constexpr int       kLastKey = 511;

		inline constexpr const char* kMenuFile = "Data/SKSE/Plugins/Crossfire.ini";
		// the Advanced Settings file and the player's Custom file beside it (AdvancedSettings::MainPath / CustomPath)
		inline constexpr const char*      kAdvancedFolder = "Data/SKSE/Plugins";
		inline constexpr std::string_view kAdvancedTitle = "Crossfire";
		// under TO RESET A VALUE in the Advanced Settings file: the presets set some of its values (WithPreset)
		inline constexpr std::string_view kResetNote =
			"A difficulty preset picked in the menu (Milk Drinker, Dragonborn, Aedra)\n"
			"sets some of these values: deleting such a line gives back that preset's\n"
			"value, not the default shown here. To keep the default, put its line in\n"
			"the Custom file. The menu's Read the advanced files again button takes\n"
			"an edit while the game runs, with no restart.";
		inline constexpr int kPresetCount = 3;

		// the menu's own file: what is switched on, and the choices
		inline constexpr Key kMenuKeys[]{
			{ "Enabled", [](const Settings& s) { return On(s.enabled); }, [](Settings& s, int v) { s.enabled = v != 0; } },
			{ "Preset", [](const Settings& s) { return s.preset; }, [](Settings& s, int v) { s.preset = std::clamp(v, 0, kPresetCount - 1); } },
			{ "Surge", [](const Settings& s) { return static_cast<int>(s.tuning.mode); },
				[](Settings& s, int v) { s.tuning.mode = static_cast<Heat::SurgeMode>(std::clamp(v, 0, 2)); } },
			// the mouse wheel (256 + 8 up, 256 + 9 down) turns in steps and is never a key (main.cpp CodeOf): a file naming it holds no key
			{ "SurgeKey", [](const Settings& s) { return s.surgeKey; },
				[](Settings& s, int v) { s.surgeKey = v == 264 || v == 265 ? kNoKey : std::clamp(v, kNoKey, kLastKey); } },
			{ "HeatGate", [](const Settings& s) { return On(s.tuning.heatGate); }, [](Settings& s, int v) { s.tuning.heatGate = v != 0; } },
			{ "Misfire", [](const Settings& s) { return On(s.tuning.misfire); }, [](Settings& s, int v) { s.tuning.misfire = v != 0; } },
			{ "Backlash", [](const Settings& s) { return On(s.tuning.backlash); }, [](Settings& s, int v) { s.tuning.backlash = v != 0; } },
			{ "DamageBonus", [](const Settings& s) { return On(s.tuning.bonusOn); }, [](Settings& s, int v) { s.tuning.bonusOn = v != 0; } },
			{ "Boost", [](const Settings& s) { return static_cast<int>(s.boost); }, [](Settings& s, int v) { s.boost = static_cast<Heat::Boost>(std::clamp(v, 0, 1)); } },
			{ "PerSchool", [](const Settings& s) { return On(s.tuning.perSchool); }, [](Settings& s, int v) { s.tuning.perSchool = v != 0; } },
			{ "WardsFeedSurge", [](const Settings& s) { return On(s.tuning.wardsFeed); }, [](Settings& s, int v) { s.tuning.wardsFeed = v != 0; } },
			{ "SlowMagicka", [](const Settings& s) { return On(s.tuning.slowMagicka); }, [](Settings& s, int v) { s.tuning.slowMagicka = v != 0; } },
			{ "WeakerSpells", [](const Settings& s) { return On(s.tuning.weaker); }, [](Settings& s, int v) { s.tuning.weaker = v != 0; } },
			{ "LightGrowth", [](const Settings& s) { return On(s.lightGrowth); }, [](Settings& s, int v) { s.lightGrowth = v != 0; } },
			{ "HandGlow", [](const Settings& s) { return On(s.handGlow); }, [](Settings& s, int v) { s.handGlow = v != 0; } },
			{ "SpellGrowth", [](const Settings& s) { return On(s.spellGrowth); }, [](Settings& s, int v) { s.spellGrowth = v != 0; } },
			// the first-person cap, a slider in the menu (the one number this file holds): how much bigger the spell in
			// hand grows at most in first person, in percent - 200 caps nothing (GrowthMax goes no higher)
			{ "FirstPersonGrowth", [](const Settings& s) { return ToPct(s.firstPersonGrowth); }, [](Settings& s, int v) { s.firstPersonGrowth = Pct(v, 0, 200); } },
			{ "ImpactsGrow", [](const Settings& s) { return On(s.impactsGrow); }, [](Settings& s, int v) { s.impactsGrow = v != 0; } },
			{ "RedZoneWild", [](const Settings& s) { return On(s.redZoneWild); }, [](Settings& s, int v) { s.redZoneWild = v != 0; } },
			{ "SurgeFocus", [](const Settings& s) { return On(s.surgeFocus); }, [](Settings& s, int v) { s.surgeFocus = v != 0; } },
			{ "FocusFlare", [](const Settings& s) { return On(s.focusFlare); }, [](Settings& s, int v) { s.focusFlare = v != 0; } },
			{ "RedSparks", [](const Settings& s) { return On(s.redSparks); }, [](Settings& s, int v) { s.redSparks = v != 0; } },
			{ "BurnoutFlicker", [](const Settings& s) { return On(s.burnoutFlicker); }, [](Settings& s, int v) { s.burnoutFlicker = v != 0; } },
			{ "BurnoutSteam", [](const Settings& s) { return On(s.burnoutSteam); }, [](Settings& s, int v) { s.burnoutSteam = v != 0; } },
			{ "HandEmbers", [](const Settings& s) { return On(s.handEmbers); }, [](Settings& s, int v) { s.handEmbers = v != 0; } },
			{ "HandAfterglow", [](const Settings& s) { return On(s.handAfterglow); }, [](Settings& s, int v) { s.handAfterglow = v != 0; } },
			{ "HitAfterglow", [](const Settings& s) { return On(s.hitAfterglow); }, [](Settings& s, int v) { s.hitAfterglow = v != 0; } },
			{ "Smoulder", [](const Settings& s) { return On(s.smoulder); }, [](Settings& s, int v) { s.smoulder = v != 0; } },
			{ "Marks", [](const Settings& s) { return On(s.marks); }, [](Settings& s, int v) { s.marks = v != 0; } },
			{ "MarkHurt", [](const Settings& s) { return On(s.markHurt); }, [](Settings& s, int v) { s.markHurt = v != 0; } },
			{ "Bar", [](const Settings& s) { return On(s.bar); }, [](Settings& s, int v) { s.bar = v != 0; } },
			{ "ArcHeat", [](const Settings& s) { return On(s.arcHeat); }, [](Settings& s, int v) { s.arcHeat = v != 0; } },
			{ "ArcColors", [](const Settings& s) { return On(s.arcColors); }, [](Settings& s, int v) { s.arcColors = v != 0; } },
			{ "ArcOnlyDrawn", [](const Settings& s) { return On(s.arcOnlyDrawn); }, [](Settings& s, int v) { s.arcOnlyDrawn = v != 0; } },
			{ "HealingAndWards", [](const Settings& s) { return On(s.counts.healingAndWards); }, [](Settings& s, int v) { s.counts.healingAndWards = v != 0; } },
			{ "StavesAndScrolls", [](const Settings& s) { return On(s.counts.stavesAndScrolls); }, [](Settings& s, int v) { s.counts.stavesAndScrolls = v != 0; } },
			{ "Enemies", [](const Settings& s) { return On(s.enemies); }, [](Settings& s, int v) { s.enemies = v != 0; } },
			{ "EnemySpellsGrow", [](const Settings& s) { return On(s.enemySpellsGrow); }, [](Settings& s, int v) { s.enemySpellsGrow = v != 0; } },
			{ "SoundReady", [](const Settings& s) { return On(s.soundReady); }, [](Settings& s, int v) { s.soundReady = v != 0; } },
			{ "SoundFire", [](const Settings& s) { return On(s.soundFire); }, [](Settings& s, int v) { s.soundFire = v != 0; } },
			{ "SoundMisfire", [](const Settings& s) { return On(s.soundMisfire); }, [](Settings& s, int v) { s.soundMisfire = v != 0; } },
			{ "SoundBurnout", [](const Settings& s) { return On(s.soundBurnout); }, [](Settings& s, int v) { s.soundBurnout = v != 0; } },
			{ "SoundShove", [](const Settings& s) { return On(s.soundShove); }, [](Settings& s, int v) { s.soundShove = v != 0; } },
			// the Debug page's switch
			{ "DebugLog", [](const Settings& s) { return On(s.debugLog); }, [](Settings& s, int v) { s.debugLog = v != 0; } },
		};

		template <std::uint32_t B>
		[[nodiscard]] int PerfGet(const Settings& a_s)
		{
			return On(((a_s.performanceOff >> B) & 1u) != 0);
		}
		template <std::uint32_t B>
		void PerfSet(Settings& a_s, int a_v)
		{
			a_s.performanceOff = a_v != 0 ? (a_s.performanceOff | (1u << B)) : (a_s.performanceOff & ~(1u << B));
		}

		// every number: its key, how it reads back and how a whole number sets it (clamped). Its note, default, range and
		// section are kAdvancedKnobs' (the Advanced Settings file), below
		inline constexpr Key kAdvancedKeys[]{
			{ "ChargeSpeed", [](const Settings& s) { return ToPct(s.tuning.gain); }, [](Settings& s, int v) { s.tuning.gain = Pct(v, 25, 300); } },
			{ "HeldGain", [](const Settings& s) { return ToPct(s.tuning.heldGain); }, [](Settings& s, int v) { s.tuning.heldGain = Pct(v, 10, 200); } },
			{ "DrainSpeed", [](const Settings& s) { return Whole(s.tuning.drain); }, [](Settings& s, int v) { s.tuning.drain = Within(v, 1, 50); } },
			{ "GraceSeconds", [](const Settings& s) { return Whole(s.tuning.grace); }, [](Settings& s, int v) { s.tuning.grace = Within(v, 0, 10); } },
			{ "SameSchoolBonus", [](const Settings& s) { return ToPct(s.tuning.sameSchool); }, [](Settings& s, int v) { s.tuning.sameSchool = Pct(v, 0, 200); } },
			{ "SwitchLoss", [](const Settings& s) { return Whole(s.tuning.switchLoss); }, [](Settings& s, int v) { s.tuning.switchLoss = Within(v, 0, 100); } },
			{ "WardFeed", [](const Settings& s) { return ToPct(s.tuning.wardFeed); }, [](Settings& s, int v) { s.tuning.wardFeed = Pct(v, 0, 200); } },
			{ "BurstSeconds", [](const Settings& s) { return Whole(s.tuning.burst); }, [](Settings& s, int v) { s.tuning.burst = Within(v, 1, 30); } },
			{ "CooldownSeconds", [](const Settings& s) { return Whole(s.tuning.cooldown); }, [](Settings& s, int v) { s.tuning.cooldown = Within(v, 0, 60); } },
			{ "SlowMagickaTo", [](const Settings& s) { return ToPct(s.tuning.slowMagickaTo); }, [](Settings& s, int v) { s.tuning.slowMagickaTo = Pct(v, 0, 100); } },
			{ "WeakerBy", [](const Settings& s) { return ToPct(s.tuning.weakerBy); }, [](Settings& s, int v) { s.tuning.weakerBy = Pct(v, 0, 90); } },

			{ "Gate", [](const Settings& s) { return static_cast<int>(s.tuning.gate); }, [](Settings& s, int v) { s.tuning.gate = static_cast<Heat::Gate>(std::clamp(v, 0, 2)); } },
			{ "BandLow", [](const Settings& s) { return Whole(s.tuning.bandLow); }, [](Settings& s, int v) { s.tuning.bandLow = Within(v, 0, 95); } },
			{ "RedLine", [](const Settings& s) { return Whole(s.tuning.redLine); }, [](Settings& s, int v) { s.tuning.redLine = Within(v, 10, 100); } },
			{ "HeatUp", [](const Settings& s) { return ToPct(s.tuning.heatUp); }, [](Settings& s, int v) { s.tuning.heatUp = Pct(v, 25, 300); } },
			{ "HeatDown", [](const Settings& s) { return ToPct(s.tuning.heatDown); }, [](Settings& s, int v) { s.tuning.heatDown = Pct(v, 25, 300); } },
			{ "HeatPerCast", [](const Settings& s) { return ToPct(s.tuning.heatPerCast); }, [](Settings& s, int v) { s.tuning.heatPerCast = Pct(v, 0, 1000); } },
			{ "HeatHeld", [](const Settings& s) { return ToPct(s.tuning.heatHeld); }, [](Settings& s, int v) { s.tuning.heatHeld = Pct(v, 0, 2000); } },
			{ "HeatSameElement", [](const Settings& s) { return ToPct(s.tuning.heatSameElement); }, [](Settings& s, int v) { s.tuning.heatSameElement = Pct(v, 0, 300); } },
			{ "HeatDual", [](const Settings& s) { return ToPct(s.tuning.heatDual); }, [](Settings& s, int v) { s.tuning.heatDual = Pct(v, 0, 300); } },
			{ "Cooling", [](const Settings& s) { return ToPct(s.tuning.cool); }, [](Settings& s, int v) { s.tuning.cool = Pct(v, 5, 100); } },
			{ "WarmAt", [](const Settings& s) { return Whole(s.tuning.at[0]); }, [](Settings& s, int v) { s.tuning.at[0] = Within(v, 5, 90); } },
			{ "HotAt", [](const Settings& s) { return Whole(s.tuning.at[1]); }, [](Settings& s, int v) { s.tuning.at[1] = Within(v, 10, 95); } },
			{ "OverheatingAt", [](const Settings& s) { return Whole(s.tuning.at[2]); }, [](Settings& s, int v) { s.tuning.at[2] = Within(v, 15, 99); } },
			{ "MisfireDrop", [](const Settings& s) { return Whole(s.tuning.misfireDrop); }, [](Settings& s, int v) { s.tuning.misfireDrop = Within(v, 0, 100); } },
			{ "BacklashMagicka", [](const Settings& s) { return ToPct(s.tuning.backlashMagicka); }, [](Settings& s, int v) { s.tuning.backlashMagicka = Pct(v, 0, 50); } },
			{ "FocusMs", [](const Settings& s) { return static_cast<int>(std::lround(s.tuning.focusSeconds * 1000.0f)); }, [](Settings& s, int v) { s.tuning.focusSeconds = static_cast<float>(std::clamp(v, 0, 5000)) / 1000.0f; } },

			{ "BonusPerStage", [](const Settings& s) { return ToPct(s.tuning.bonusPerStage); }, [](Settings& s, int v) { s.tuning.bonusPerStage = Pct(v, 0, 25); } },
			{ "SurgeBonus", [](const Settings& s) { return ToPct(s.tuning.surgeBonus); }, [](Settings& s, int v) { s.tuning.surgeBonus = Pct(v, 0, 100); } },

			{ "LightPerStage", [](const Settings& s) { return ToPct(s.lightPerStage); }, [](Settings& s, int v) { s.lightPerStage = Pct(v, 0, 100); } },
			{ "HitAfterglowStrength", [](const Settings& s) { return ToPct(s.hitGlowStrength); }, [](Settings& s, int v) { s.hitGlowStrength = Pct(v, 25, 400); } },

			{ "GrowthMax", [](const Settings& s) { return ToPct(s.growthMax); }, [](Settings& s, int v) { s.growthMax = Pct(v, 0, 200); } },
			{ "ImpactGrowth", [](const Settings& s) { return ToPct(s.impactGrowth); }, [](Settings& s, int v) { s.impactGrowth = Pct(v, 0, 100); } },
			{ "Wildness", [](const Settings& s) { return ToPct(s.wildness); }, [](Settings& s, int v) { s.wildness = Pct(v, 0, 200); } },

			{ "MarkMax", [](const Settings& s) { return s.markMax; }, [](Settings& s, int v) { s.markMax = std::clamp(v, 1, 20); } },
			{ "MarkSeconds", [](const Settings& s) { return Whole(s.markSeconds); }, [](Settings& s, int v) { s.markSeconds = Within(v, 2, 30); } },
			{ "MarkHurtPerSecond", [](const Settings& s) { return Whole(s.markHurtPerSecond); }, [](Settings& s, int v) { s.markHurtPerSecond = Within(v, 0, 50); } },
			{ "MarkKillCredit", [](const Settings& s) { return On(s.markKillCredit); }, [](Settings& s, int v) { s.markKillCredit = v != 0; } },

			{ "PerformanceSpellGrowth", PerfGet<0>, PerfSet<0> },
			{ "PerformanceImpactsGrow", PerfGet<1>, PerfSet<1> },
			{ "PerformanceRedZoneWild", PerfGet<2>, PerfSet<2> },
			{ "PerformanceSurgeFocus", PerfGet<3>, PerfSet<3> },
			{ "PerformanceFocusFlare", PerfGet<4>, PerfSet<4> },
			{ "PerformanceRedSparks", PerfGet<5>, PerfSet<5> },
			{ "PerformanceBurnoutFlicker", PerfGet<6>, PerfSet<6> },
			{ "PerformanceMarks", PerfGet<7>, PerfSet<7> },
			{ "PerformanceHandGlow", PerfGet<8>, PerfSet<8> },
			{ "PerformanceLightGrowth", PerfGet<9>, PerfSet<9> },
			{ "PerformanceHandEmbers", PerfGet<10>, PerfSet<10> },
			{ "PerformanceHandAfterglow", PerfGet<11>, PerfSet<11> },
			{ "PerformanceHitAfterglow", PerfGet<12>, PerfSet<12> },
			{ "PerformanceSmoulder", PerfGet<13>, PerfSet<13> },
			{ "PerformanceBurnoutSteam", PerfGet<14>, PerfSet<14> },
			{ "PerformanceClashDesigns", PerfGet<15>, PerfSet<15> },
			{ "PerformanceClashLight", PerfGet<16>, PerfSet<16> },
			{ "PerformanceParticleLights", PerfGet<17>, PerfSet<17> },
			{ "PerformanceGroundBursts", PerfGet<18>, PerfSet<18> },
			{ "PerformanceGroundSurfaces", PerfGet<19>, PerfSet<19> },
			{ "PerformanceGroundSurge", PerfGet<20>, PerfSet<20> },

			{ "SoundVolume", [](const Settings& s) { return ToPct(s.soundVolume); }, [](Settings& s, int v) { s.soundVolume = Pct(v, 0, 100); } },
		};

		template <std::size_t... N>
		[[nodiscard]] constexpr auto Joined(const Key (&... a_tables)[N])
		{
			std::array<Key, (N + ...)> all{};
			auto                       at = all.begin();
			((at = std::ranges::copy(a_tables, at).out), ...);
			return all;
		}
		inline constexpr auto kKeys = Joined(kMenuKeys, kAdvancedKeys);

		[[nodiscard]] inline std::span<const Key> Keys() noexcept { return kKeys; }

		// any setting by its key (DevBench, the menu): the menu's switches and every number
		inline bool Apply(Settings& a_s, std::string_view a_key, int a_value) { return IniText::Apply(std::span<const Key>(kKeys), a_s, a_key, a_value); }

		// the menu's file: its [Settings] lines, the menu's keys only. A number put there is reported with the file it belongs in
		inline IniText::ReadResult Read(std::istream& a_in, Settings& a_s)
		{
			auto r = IniText::Read(a_in, a_s, std::span<const Key>(kMenuKeys));
			for (auto& p : r.problems) {
				const auto key = std::string_view(p).substr(0, p.find(':'));
				if (p.ends_with(": not a setting") && IniText::Find(std::span<const Key>(kAdvancedKeys), key)) {
					p = std::string(key) + ": a number of Crossfire - Advanced Settings.ini (or its Custom file), not of this file; skipped";
				}
			}
			return r;
		}

		// the menu's own half of its file; the clash pages' two sections follow it (Crossfire::Core::WriteMenu)
		inline void WriteMenu(std::ostream& a_out, const Settings& a_s)
		{
			IniText::Write(a_out, a_s, std::span<const Key>(kMenuKeys),
				"; Crossfire - the menu's own settings. Crossfire writes this file when it is missing and at every change in the\n"
				"; menu; no download holds it. Without the menu (Skyrim VR) it is edited here and read when the game starts.\n"
				"; 1 is on and 0 off; yes / no, true / false and on / off are read too. Every number is in\n"
				"; Crossfire - Advanced Settings.ini.\n"
				"; Preset: 0 Milk Drinker, 1 Dragonborn, 2 Aedra. Surge: 0 by itself when the bar is full, 1 the Surge key, 2 never.\n"
				"; SurgeKey: a key's DirectX scan code (34 is G). Boost: 0 damage, 1 everything. FirstPersonGrowth: percent, 0 to 200.\n");
		}

		// ------------------------------------------------------------------ the Advanced Settings file (AdvancedSettings.h)
		// One knob per kAdvancedKeys entry, by its key: every value a whole number as the file shows it (percent, seconds, ...),
		// its default and range those of the key's own setter (tests/test_heat.cpp holds the two tables to each other)
		using Knob = AdvancedSettings::Knob;
		inline constexpr std::array<Knob, 60> kAdvancedKnobs{ {
			{ "Surge", "ChargeSpeed", "How fast casting fills the Surge bar, in percent. The Difficulty preset sets it unless a file changes it.", 100, 25, 300,
				true, true },
			{ "Surge", "HeldGain", "How much a held spell such as Flames fills the bar against a cast one, in percent.", 60, 10, 200, true, false },
			{ "Surge", "DrainSpeed", "How much of the bar drains each second after the grace period, out of 100.", 5, 1, 50, true, false },
			{ "Surge", "GraceSeconds", "Seconds after the last cast before the bar starts to drain.", 3, 0, 10, true, false },
			{ "Surge", "SameSchoolBonus", "How much faster the bar fills for a cast of the same school as the last spell, in percent.", 50, 0, 200, true, false },
			{ "Surge", "SwitchLoss", "How much of the bar a cast of a different school takes away, out of 100.", 25, 0, 100, true, false },
			{ "Surge", "WardFeed", "With Wards feed Surge on: bar gained for each point of a spell a held ward stops, in percent.", 50, 0, 200, true, false },
			{ "Surge", "BurstSeconds", "How many seconds Surge lasts. The Difficulty preset sets it unless a file changes it.", 6, 1, 30, true, true },
			{ "Surge", "CooldownSeconds", "Seconds of burnout after Surge, both bars held at zero. The Difficulty preset sets it unless a file changes it.", 10, 0,
				60, true, false },
			{ "Surge", "SlowMagickaTo", "With slow magicka on: how fast magicka comes back in the burnout, in percent. The Difficulty preset sets it unless a file changes it.",
				40, 0, 100, true, false },
			{ "Surge", "WeakerBy", "With weaker spells on: how much weaker spells are in the burnout, in percent. The Difficulty preset sets it unless a file changes it.",
				15, 0, 90, true, false },
			{ "Surge", "SoundVolume", "How loud the Surge sounds are, in percent.", 70, 0, 100, true, false },

			{ "Heat", "Gate", "How Heat lets Surge go: 0 sweet spot, 1 vent below RedLine, 2 focus. The Difficulty preset sets it unless a file changes it.", 0, 0,
				2, true, false },
			{ "Heat", "BandLow", "The bottom of the sweet spot. The Difficulty preset sets it unless a file changes it.", 50, 0, 95, true, false },
			{ "Heat", "RedLine", "Where the red zone and wild spells start: the sweet spot's top. The Difficulty preset sets it unless a file changes it.", 85, 10,
				100, true, false },
			{ "Heat", "HeatUp", "How fast Heat climbs, in percent. The Difficulty preset sets it unless a file changes it.", 100, 25, 300, true, false },
			{ "Heat", "HeatDown", "How fast Heat cools, in percent. The Difficulty preset sets it unless a file changes it.", 100, 25, 300, true, true },
			{ "Heat", "HeatPerCast", "Heat a cast adds, in percent of what it adds to the Surge bar.", 150, 0, 1000, true, false },
			{ "Heat", "HeatHeld", "Heat a held spell adds each second, in percent of a cast of the same cost.", 300, 0, 2000, true, false },
			{ "Heat", "HeatSameElement", "Extra Heat for a spell of the same element as the last one, in percent.", 25, 0, 300, true, false },
			{ "Heat", "HeatDual", "Extra Heat for a dual cast, in percent.", 50, 0, 300, true, false },
			{ "Heat", "Cooling", "The part of its Heat the bar loses each second, in percent.", 25, 5, 100, true, false },
			{ "Heat", "WarmAt", "The Heat at which the caster turns Warm.", 25, 5, 90, true, false },
			{ "Heat", "HotAt", "The Heat at which the caster turns Hot.", 50, 10, 95, true, false },
			{ "Heat", "OverheatingAt", "The Heat at which the caster is Overheating.", 75, 15, 99, true, false },
			{ "Heat", "MisfireDrop", "The Heat a misfire sheds.", 25, 0, 100, true, false },
			{ "Heat", "BacklashMagicka", "With backlash on: the magicka a misfire takes, in percent of the whole pool.", 15, 0, 50, true, false },
			{ "Heat", "FocusMs", "How long the focus gate wants the Surge key held, in milliseconds.", 1000, 0, 5000, true, false },

			{ "Damage Bonus", "BonusPerStage", "With the damage bonus on: Warm adds this to spells, Hot twice, Overheating three times, in percent.", 4, 0, 25, true,
				false },
			{ "Damage Bonus", "SurgeBonus", "The damage bonus while Surge lasts, in percent.", 25, 0, 100, true, false },

			{ "Hand and Hit Lights", "LightPerStage", "With light growth on: how much brighter and wider the hand lights grow each stage, in percent.", 15, 0, 100, true,
				true },
			{ "Hand and Hit Lights", "HitAfterglowStrength", "With the hit afterglow on: how bright the light a spell leaves where it hits, in percent.", 100, 25,
				400, true, false },

			{ "Spell Growth", "GrowthMax",
				"How much bigger spells grow at a full Surge bar, in percent: 100 is double. The Difficulty preset sets it unless a file changes it.",
				75, 0, 200, true, true },
			{ "Spell Growth", "ImpactGrowth", "The share of that growth explosions, hazards and hit effects take when made, in percent.", 75, 0, 100, true, false },
			{ "Spell Growth", "Wildness", "How wild spells act while Heat is in the red outside Surge, in percent: 100 is as designed.", 100, 0, 200, true, false },

			{ "Scorch, Frost and Shock Marks", "MarkMax", "How many scorch, frost and shock marks can lie on the ground at once.", 6, 1, 20, true, true },
			{ "Scorch, Frost and Shock Marks", "MarkSeconds", "How many seconds a mark lasts.", 8, 2, 30, true, false },
			{ "Scorch, Frost and Shock Marks", "MarkHurtPerSecond", "With marks hurting on: health lost each second standing in one, half again in Surge.", 5, 0, 50, true,
				false },
			{ "Scorch, Frost and Shock Marks", "MarkKillCredit", "Whose kill it is when a mark kills: 0 is nobody's, 1 is the player's, with the experience and the blame.", 0, 0,
				1, true, false },

			{ "Performance Preset", "PerformanceSpellGrowth", "1: the Performance preset turns off the spells' growth with the Surge bar.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceImpactsGrow", "1: it turns off the growth of explosions, hazards and hit effects.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceRedZoneWild", "1: it turns off spells acting wild in the red zone.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceSurgeFocus", "1: it turns off Surge drawing the spells in.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceFocusFlare", "1: it turns off the flare in the hands when Surge fires.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceRedSparks", "1: it turns off the sparks the hands spit in the red zone.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceBurnoutFlicker", "1: it turns off spells sputtering in the burnout.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceMarks", "1: it turns off the scorch, frost and shock marks.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceHandGlow", "1: it turns off the glow in the hands.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceLightGrowth", "1: it turns off the hand lights growing with the Heat.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceHandEmbers", "1: it turns off the embers falling off the hands after heavy casting.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceHandAfterglow", "1: it turns off the hand lights fading out slowly.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceHitAfterglow", "1: it turns off the light fading out where spells hit.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceSmoulder", "1: it turns off whoever a spell hits smouldering a moment.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceBurnoutSteam", "1: it turns off the steam rising off the hands as the burnout starts.", 0, 0, 1, true, false },
			{ "Performance Preset", "PerformanceClashDesigns", "1: it turns off the clashes' own effects (the bursts stay).", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceClashLight", "1: it turns off the light a clash casts.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceParticleLights", "1: it turns off the particle lights of a clash's flying pieces.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceGroundBursts", "1: it turns off a spell's burst where it strikes the ground or a wall.", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceGroundSurfaces", "1: it turns off the ground answering a spell's hit (grit, ice, steam, splinters).", 1, 0, 1, true, false },
			{ "Performance Preset", "PerformanceGroundSurge", "1: it turns off the bigger ground burst in Surge.", 1, 0, 1, true, false },
		} };
		inline constexpr std::size_t          kKnobCount = kAdvancedKnobs.size();
		inline constexpr std::size_t          kLineCount = kKnobCount + Crossfire::Core::kNumbers;

		// every line of the Advanced Settings file: the numbers above, then the clashes' (ClashCore.cpp). A value list read from the files
		// has them in this order, so the first kKnobCount of it are these settings' and the rest the clashes'
		[[nodiscard]] inline const std::array<Knob, kLineCount>& Lines()
		{
			static const auto all = [] {
				std::array<Knob, kLineCount> out{};
				auto                         at = std::ranges::copy(kAdvancedKnobs, out.begin()).out;
				for (const auto& n : Crossfire::Core::Numbers()) {
					*at++ = { n.section, n.key, n.note, n.def, n.lo, n.hi, n.whole, n.common };
				}
				return out;
			}();
			return all;
		}

		// a knob's place in the table by its key (any case); kKnobCount when the key is no number of the advanced file
		[[nodiscard]] inline std::size_t KnobIndex(std::string_view a_key) noexcept
		{
			for (std::size_t i = 0; i < kKnobCount; ++i) {
				if (IniText::SameText(kAdvancedKnobs[i].key, a_key)) {
					return i;
				}
			}
			return kKnobCount;
		}

		// the settings' numbers as the file shows them, one per knob
		[[nodiscard]] inline std::vector<float> KnobValues(const Settings& a_s)
		{
			std::vector<float> out;
			out.reserve(kKnobCount);
			for (const auto& k : kAdvancedKnobs) {
				const auto* key = IniText::Find(std::span<const Key>(kAdvancedKeys), k.key);
				out.push_back(key ? static_cast<float>(key->get(a_s)) : k.def);
			}
			return out;
		}

		// one value per knob into the settings, each through its key's own setter
		inline void SetKnobs(Settings& a_s, std::span<const float> a_values)
		{
			for (std::size_t i = 0; i < kKnobCount && i < a_values.size(); ++i) {
				if (const auto* key = IniText::Find(std::span<const Key>(kAdvancedKeys), kAdvancedKnobs[i].key); key && std::isfinite(a_values[i])) {
					key->set(a_s, static_cast<int>(std::lround(a_values[i])));
				}
			}
		}

		// the Custom file's values laid over a_values, and which knobs it sets, from ONE read: a file changed between two reads
		// can never give values of one version and the set of another
		[[nodiscard]] inline std::vector<bool> CustomOver(std::string_view a_text, std::vector<float>& a_values)
		{
			const std::vector<float> none(kLineCount, std::numeric_limits<float>::quiet_NaN());
			const auto               r = AdvancedSettings::ReadBytes(std::string(a_text), Lines(), none);
			std::vector<bool>        out(kLineCount, false);
			for (std::size_t i = 0; !r.failed && i < kLineCount && i < r.values.size() && i < a_values.size(); ++i) {
				if (std::isfinite(r.values[i])) {
					a_values[i] = r.values[i];
					out[i] = true;
				}
			}
			return out;
		}

		// ------------------------------------------------------------------ the presets
		struct Preset
		{
			const char*                                 name{};
			std::array<std::pair<const char*, int>, 17> values{};
		};

		// the same keys in all three, so picking one always lands on it; the damage bonuses are equal in all of them (the
		// presets change how hard the bars are to ride, not the reward). Each carries a size tier too: the spells
		// grow at most a quarter (Subtle), three quarters (Balanced) or one and a half times (Intense) bigger
		inline constexpr Preset kPresets[]{
			{ "Milk Drinker",
				{ { { "HeatGate", 1 }, { "Gate", 1 }, { "BandLow", 50 }, { "RedLine", 85 }, { "Misfire", 0 }, { "Backlash", 0 }, { "HeatUp", 70 },
					{ "HeatDown", 130 }, { "ChargeSpeed", 130 }, { "BurstSeconds", 8 }, { "CooldownSeconds", 6 }, { "SlowMagicka", 0 }, { "SlowMagickaTo", 40 },
					{ "WeakerSpells", 0 }, { "WeakerBy", 15 }, { "Enemies", 0 }, { "GrowthMax", 25 } } } },
			{ "Dragonborn",
				{ { { "HeatGate", 1 }, { "Gate", 0 }, { "BandLow", 50 }, { "RedLine", 85 }, { "Misfire", 1 }, { "Backlash", 0 }, { "HeatUp", 100 },
					{ "HeatDown", 100 }, { "ChargeSpeed", 100 }, { "BurstSeconds", 6 }, { "CooldownSeconds", 10 }, { "SlowMagicka", 1 }, { "SlowMagickaTo", 40 },
					{ "WeakerSpells", 0 }, { "WeakerBy", 15 }, { "Enemies", 0 }, { "GrowthMax", 75 } } } },
			{ "Aedra",
				{ { { "HeatGate", 1 }, { "Gate", 0 }, { "BandLow", 60 }, { "RedLine", 80 }, { "Misfire", 1 }, { "Backlash", 1 }, { "HeatUp", 130 },
					{ "HeatDown", 80 }, { "ChargeSpeed", 80 }, { "BurstSeconds", 5 }, { "CooldownSeconds", 14 }, { "SlowMagicka", 1 }, { "SlowMagickaTo", 25 },
					{ "WeakerSpells", 1 }, { "WeakerBy", 15 }, { "Enemies", 1 }, { "GrowthMax", 150 } } } },
		};
		static_assert(std::size(kPresets) == kPresetCount);

		// the advanced files' values (one per knob: the shipped file's, the Custom file's over them) with a preset's numbers over
		// every knob the player left alone - none in the Custom file, and the shipped file's still at its default - so the
		// order is the shipped default, the preset, the player's own line
		[[nodiscard]] inline std::vector<float> WithPreset(std::span<const float> a_files, const std::vector<bool>& a_custom, std::size_t a_preset)
		{
			std::vector<float> out(a_files.begin(), a_files.end());
			out.resize(kKnobCount, std::numeric_limits<float>::quiet_NaN());
			for (std::size_t i = 0; i < kKnobCount; ++i) {
				if (!std::isfinite(out[i])) {
					out[i] = kAdvancedKnobs[i].def;
				}
			}
			if (a_preset >= std::size(kPresets)) {
				return out;
			}
			for (const auto& [key, value] : kPresets[a_preset].values) {
				const auto i = KnobIndex(key);
				const bool own = i < kKnobCount && i < a_custom.size() && a_custom[i];
				if (i < kKnobCount && !own && out[i] == kAdvancedKnobs[i].def) {
					out[i] = std::clamp(static_cast<float>(value), kAdvancedKnobs[i].lo, kAdvancedKnobs[i].hi);
				}
			}
			return out;
		}

		// what the settings were as a reload of the advanced files began, and what they are as it ends: picks and direct edits counted
		// together, so their order is known
		struct Reload
		{
			std::vector<float>         now, before;                 // each knob's value
			std::vector<std::uint64_t> edits, editsBefore;          // the count at each knob's last direct edit
			std::uint64_t              pick{ 0 }, pickBefore{ 0 };  // the count at the last preset pick
		};

		// each knob after the reload: the new files' value (a_new, the preset over them), but one edited straight while they were read stays
		// as it was set, even set back to the value the read began with - unless a preset that sets it was picked after that edit.
		// a_old: what the preset gave over the old files
		[[nodiscard]] inline std::vector<float> AfterReload(const Reload& a_r, std::vector<float> a_new, std::span<const float> a_old)
		{
			const bool picked = a_r.pick != a_r.pickBefore;
			// every preset names the same knobs; one no preset names is never a pick's doing
			const auto presetSets = [](std::size_t a_i) {
				return std::ranges::any_of(kPresets[0].values, [a_i](const auto& a_kv) { return KnobIndex(a_kv.first) == a_i; });
			};
			const auto count = std::min({ a_new.size(), a_r.now.size(), a_r.before.size(), a_r.edits.size(), a_r.editsBefore.size() });
			for (std::size_t i = 0; i < count; ++i) {
				const bool byPick = picked && presetSets(i);
				const bool edited = a_r.edits[i] != a_r.editsBefore[i];
				const bool editStands = edited && !(byPick && a_r.pick > a_r.edits[i]);
				// changed, and not to what the pick alone gives: set by something that counts no edit (SetConfig)
				const bool changed = a_r.now[i] != a_r.before[i] && !(byPick && i < a_old.size() && a_r.now[i] == a_old[i]);
				if (editStands || changed) {
					a_new[i] = a_r.now[i];
				}
			}
			return a_new;
		}

		// a preset picked: its menu switches set, its numbers as WithPreset settles them over the advanced files' values
		// (a_files, a_custom: as last read); the choice kept for the next start
		inline void ApplyPreset(Settings& a_s, std::size_t a_preset, std::span<const float> a_files, const std::vector<bool>& a_custom)
		{
			if (a_preset >= std::size(kPresets)) {
				return;
			}
			a_s.preset = static_cast<int>(a_preset);
			const auto numbers = WithPreset(a_files, a_custom, a_preset);
			for (const auto& [key, value] : kPresets[a_preset].values) {
				if (const auto i = KnobIndex(key); i < kKnobCount) {
					Apply(a_s, key, static_cast<int>(std::lround(numbers[i])));
				} else {
					Apply(a_s, key, value);
				}
			}
		}

		// ... over advanced files at their defaults (the tests; DevBench before any file was read)
		inline void ApplyPreset(Settings& a_s, std::size_t a_preset)
		{
			const auto defaults = AdvancedSettings::Defaults(kAdvancedKnobs);
			ApplyPreset(a_s, a_preset, defaults, std::vector<bool>(kKnobCount, false));
		}

		// the Visuals presets (kVisuals): Full, or Performance. These settings' switches only - the clashes' six are set by the
		// caller (ClashVisuals)
		[[nodiscard]] inline bool OffInPerformance(const Settings& a_s, std::size_t a_visual)
		{
			return ((a_s.performanceOff >> a_visual) & 1u) != 0;
		}
		inline void ApplyVisuals(Settings& a_s, bool a_performance)
		{
			for (std::size_t i = 0; i < std::size(kVisuals); ++i) {
				if (!kVisuals[i].clash) {
					Apply(a_s, kVisuals[i].key, a_performance && OffInPerformance(a_s, i) ? 0 : 1);
				}
			}
		}
		// what that preset sets the clashes' six to (ClashDesigns, ClashLight, ParticleLights, GroundBursts, GroundSurfaces,
		// GroundSurge), for the caller to hand on
		[[nodiscard]] inline std::array<bool, 6> ClashVisuals(const Settings& a_s, bool a_performance)
		{
			std::array<bool, 6> on{};
			for (std::size_t i = 0; i < on.size(); ++i) {
				on[i] = !(a_performance && OffInPerformance(a_s, std::size(kVisuals) - on.size() + i));
			}
			return on;
		}
		// 0 Full, 1 Performance; none: Custom
		[[nodiscard]] inline std::optional<int> VisualsOf(const Settings& a_s, const std::array<bool, 6>& a_clashOn)
		{
			const auto on = [&](std::size_t i) {
				if (kVisuals[i].clash) {
					return a_clashOn[i - (std::size(kVisuals) - a_clashOn.size())];
				}
				const auto* k = IniText::Find(std::span<const Key>(kMenuKeys), kVisuals[i].key);
				return k && k->get(a_s) != 0;
			};
			bool full = true, performance = true;
			for (std::size_t i = 0; i < std::size(kVisuals); ++i) {
				full = full && on(i);
				performance = performance && on(i) != OffInPerformance(a_s, i);
			}
			return full ? std::optional(0) : performance ? std::optional(1) :
			                                               std::nullopt;
		}

		// the preset every value matches; none: Custom
		[[nodiscard]] inline std::optional<std::size_t> PresetOf(const Settings& a_s)
		{
			for (std::size_t i = 0; i < std::size(kPresets); ++i) {
				const bool all = std::ranges::all_of(kPresets[i].values, [&a_s](const auto& kv) {
					const auto* k = IniText::Find(std::span<const Key>(kKeys), kv.first);
					return k && k->get(a_s) == kv.second;
				});
				if (all) {
					return i;
				}
			}
			return std::nullopt;
		}

		// the first setting that is not as the preset picked sets it, by its name in the files; null when every one is
		[[nodiscard]] inline const char* FirstOff(const Settings& a_s)
		{
			for (const auto& [name, value] : kPresets[std::clamp(a_s.preset, 0, kPresetCount - 1)].values) {
				if (const auto* k = IniText::Find(std::span<const Key>(kKeys), name); k && k->get(a_s) != value) {
					return k->name;
				}
			}
			return nullptr;
		}

		// a gamepad button's code in the numbering SKSE plugins share (SKSE's InputMap::GamepadMaskToKeycode): the game hands
		// a button its XInput mask - the d-pad, Start, Back, the sticks and the shoulders 266-275, A B X Y 276-279 - and a
		// trigger an id of its own, 9 and 10 (280 / 281). -1: not a button SKSE numbers
		inline constexpr std::array<std::uint32_t, 14> kPadMasks{ 0x0001, 0x0002, 0x0004, 0x0008, 0x0010, 0x0020, 0x0040, 0x0080, 0x0100, 0x0200,
			0x1000, 0x2000, 0x4000, 0x8000 };
		[[nodiscard]] constexpr int                    GamepadCode(std::uint32_t a_id) noexcept
		{
			for (std::size_t i = 0; i < kPadMasks.size(); ++i) {
				if (kPadMasks[i] == a_id) {
					return 266 + static_cast<int>(i);
				}
			}
			return a_id == 0x0009 ? 280 : a_id == 0x000A ? 281 :
			                                               -1;
		}
		// ... and back: the game's own mask or trigger id of a code, 0 for one that is no pad's
		[[nodiscard]] constexpr std::uint32_t GamepadId(int a_code) noexcept
		{
			if (a_code >= 266 && a_code < 266 + static_cast<int>(kPadMasks.size())) {
				return kPadMasks[static_cast<std::size_t>(a_code - 266)];
			}
			return a_code == 280 ? 0x0009u : a_code == 281 ? 0x000Au :
			                                                 0u;
		}

		// a key's name for the menu: keyboard scan codes, then mouse buttons, then gamepad buttons in SKSE's numbering
		struct NamedKey
		{
			int         code;
			const char* name;
		};
		inline constexpr NamedKey kKeyNames[]{
			{ 1, TR_MARK("Esc") }, { 12, "-" }, { 13, "=" }, { 14, TR_MARK("Backspace") }, { 15, TR_MARK("Tab") }, { 16, "Q" }, { 17, "W" }, { 18, "E" },
			{ 19, "R" }, { 20, "T" }, { 21, "Y" }, { 22, "U" }, { 23, "I" }, { 24, "O" }, { 25, "P" }, { 26, "[" }, { 27, "]" }, { 28, TR_MARK("Enter") },
			{ 29, TR_MARK("Left Ctrl") }, { 30, "A" }, { 31, "S" }, { 32, "D" }, { 33, "F" }, { 34, "G" }, { 35, "H" }, { 36, "J" }, { 37, "K" }, { 38, "L" },
			{ 39, ";" }, { 40, "'" }, { 41, "~" }, { 42, TR_MARK("Left Shift") }, { 43, "\\" }, { 44, "Z" }, { 45, "X" }, { 46, "C" }, { 47, "V" },
			{ 48, "B" }, { 49, "N" }, { 50, "M" }, { 51, "," }, { 52, "." }, { 53, "/" }, { 54, TR_MARK("Right Shift") }, { 55, TR_MARK("Num *") },
			{ 56, TR_MARK("Left Alt") }, { 57, TR_MARK("Space") }, { 58, TR_MARK("Caps Lock") }, { 59, "F1" }, { 60, "F2" }, { 61, "F3" }, { 62, "F4" },
			{ 63, "F5" }, { 64, "F6" }, { 65, "F7" }, { 66, "F8" }, { 67, "F9" }, { 68, "F10" }, { 69, TR_MARK("Num Lock") }, { 70, TR_MARK("Scroll Lock") },
			{ 71, TR_MARK("Num 7") }, { 72, TR_MARK("Num 8") }, { 73, TR_MARK("Num 9") }, { 74, TR_MARK("Num -") }, { 75, TR_MARK("Num 4") },
			{ 76, TR_MARK("Num 5") }, { 77, TR_MARK("Num 6") }, { 78, TR_MARK("Num +") }, { 79, TR_MARK("Num 1") }, { 80, TR_MARK("Num 2") },
			{ 81, TR_MARK("Num 3") }, { 82, TR_MARK("Num 0") }, { 83, TR_MARK("Num .") }, { 87, "F11" }, { 88, "F12" }, { 156, TR_MARK("Num Enter") },
			{ 157, TR_MARK("Right Ctrl") }, { 181, TR_MARK("Num /") }, { 183, TR_MARK("Print Screen") }, { 184, TR_MARK("Right Alt") },
			{ 197, TR_MARK("Pause") }, { 199, TR_MARK("Home") }, { 200, TR_MARK("Up") }, { 201, TR_MARK("Page Up") }, { 203, TR_MARK("Left") },
			{ 205, TR_MARK("Right") }, { 207, TR_MARK("End") }, { 208, TR_MARK("Down") }, { 209, TR_MARK("Page Down") }, { 210, TR_MARK("Insert") },
			{ 211, TR_MARK("Delete") }, { 219, TR_MARK("Left Win") }, { 220, TR_MARK("Right Win") }, { 256, TR_MARK("Left Mouse Button") },
			{ 257, TR_MARK("Right Mouse Button") }, { 258, TR_MARK("Middle Mouse Button") }, { 266, TR_MARK("D-Pad Up") }, { 267, TR_MARK("D-Pad Down") },
			{ 268, TR_MARK("D-Pad Left") }, { 269, TR_MARK("D-Pad Right") }, { 270, TR_MARK("Start") }, { 271, TR_MARK("Back") },
			{ 272, TR_MARK("Left Stick") }, { 273, TR_MARK("Right Stick") }, { 274, TR_MARK("Left Shoulder") }, { 275, TR_MARK("Right Shoulder") },
			{ 276, TR_MARK("A Button") }, { 277, TR_MARK("B Button") }, { 278, TR_MARK("X Button") }, { 279, TR_MARK("Y Button") },
			{ 280, TR_MARK("Left Trigger") }, { 281, TR_MARK("Right Trigger") }
		};
		[[nodiscard]] inline std::string KeyName(int a_code)
		{
			if (a_code <= kNoKey) {
				return "none";
			}
			for (const auto& n : kKeyNames) {
				if (n.code == a_code) {
					return n.name;
				}
			}
			if (a_code >= 2 && a_code <= 11) {
				return std::to_string(a_code == 11 ? 0 : a_code - 1);
			}
			if (a_code >= 266) {
				return "Gamepad button " + std::to_string(a_code - 266 + 1);
			}
			if (a_code >= 256) {
				return "Mouse button " + std::to_string(a_code - 256 + 1);
			}
			return "Key " + std::to_string(a_code);
		}
	}
}
