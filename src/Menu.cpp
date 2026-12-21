// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Two pages in SKSE Menu Framework's Mod Control Panel, under their own section - Settings (every switch and the preset,
// saved at once and live on the next frame; every number is in the Advanced Settings file) and Debug (both bars, the gate, the last
// school, and buttons to set the bars or force a stage). The bars on screen are TrueHUD's and Reticle Arcs' (TrueHud.cpp,
// Arcs.cpp). The look is the shared MenuStyle.h, in the meter's forge orange.

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include "ClashShared.h"
#include "Guarded.h"
#include "Plugin.h"
#include "Translation.h"

// SKSE Menu Framework's own header (theirs, MIT): its warnings are not ours, and ours are errors (xmake.lua) - under
// MSVC and under clang-cl, which checks every file too
#pragma warning(push, 0)
#if defined(__clang__)
#	pragma clang diagnostic push
#	pragma clang diagnostic ignored "-Weverything"
#endif
#include "SKSEMenuFramework.h"
#if defined(__clang__)
#	pragma clang diagnostic pop
#endif
#pragma warning(pop)
#include "MenuStyle.h"

#include <string>
#include <utility>

namespace Plugin
{
	namespace
	{
		constexpr ImGuiMCP::ImVec4 kGold{ 1.0f, 0.86f, 0.55f, 1.0f };
		constexpr ImGuiMCP::ImVec4 kEmber{ 0.98f, 0.62f, 0.32f, 0.9f };
		using Translation::T;

		// a widget's label in the reader's language with a fixed ImGui ID: the label may change the frame its translation arrives,
		// the widget under its KeyId scope keeps its identity (a slider being dragged, an open list)
		// a label is text, never a format: "% del original" in a translation is shown as it is (the slider passes its own "%d%%")
		[[nodiscard]] std::string Fixed(const char* a_english) { return std::string(T(a_english, Translation::Shown::kText)) + "###k"; }
		// a control's ImGui id from its English key: two lines a language translates alike stay two controls
		struct KeyId
		{
			explicit KeyId(const char* a_key) { ImGuiMCP::PushID(a_key); }
			explicit KeyId(int a_index) { ImGuiMCP::PushID(a_index); }
			~KeyId() { ImGuiMCP::PopID(); }
			KeyId(const KeyId&) = delete;
			KeyId& operator=(const KeyId&) = delete;
		};

		// T() for a name that is not a string literal (a stage's, a school's, a preset's): the English is kept here, so the pointer
		// T() hands back (the English itself when there is no translation) outlives the call (render thread only)
		const char* TS(std::string_view a_english)
		{
			static std::unordered_set<std::string> kept;
			return T(kept.emplace(a_english).first->c_str(), Translation::Shown::kText);
		}

// a line the translation file carries, though T() is called on it later (a list's names, a tip picked at run time)
#ifndef TR_MARK
#	define TR_MARK(x) x
#endif
		// the stage, school and preset names Heat.h and SettingsText.h hand over, listed for the translation file only
		[[maybe_unused]] constexpr const char* kShownNames[]{ TR_MARK("Cold"), TR_MARK("Warm"), TR_MARK("Hot"), TR_MARK("Overheating"),
			TR_MARK("Surge"), TR_MARK("Alteration"), TR_MARK("Conjuration"), TR_MARK("Destruction"), TR_MARK("Illusion"),
			TR_MARK("Restoration"), TR_MARK("No school"), TR_MARK("Milk Drinker"), TR_MARK("Dragonborn"), TR_MARK("Aedra") };

		class HeatStyle
		{
		public:
			HeatStyle()
			{
				using namespace ImGuiMCP;
				PushStyleColor(ImGuiCol_FrameBg, ImVec4{ 0.13f, 0.09f, 0.07f, 0.75f });
				PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4{ 0.32f, 0.17f, 0.08f, 0.75f });
				PushStyleColor(ImGuiCol_Separator, ImVec4{ 1.0f, 0.62f, 0.32f, 0.22f });
				PushTextWrapPos(0.0f);  // long lines wrap at the panel's edge instead of running past it
			}
			~HeatStyle()
			{
				ImGuiMCP::PopTextWrapPos();
				ImGuiMCP::PopStyleColor(3);
			}
			HeatStyle(const HeatStyle&) = delete;
			HeatStyle& operator=(const HeatStyle&) = delete;

		private:
			MenuStyle::Page page;  // the shared accent, rounding and hovers
		};
		namespace Icon = MenuStyle::Icon;

		void Heading(unsigned a_icon, const char* a_text)
		{
			using namespace ImGuiMCP;
			Spacing();
			auto*        dl = GetWindowDrawList();
			const ImVec2 at = GetCursorScreenPos();
			const float  w = GetContentRegionAvail().x;
			const float  h = GetTextLineHeight() + 6.0f;
			ImDrawListManager::AddRectFilledMultiColor(dl, at, ImVec2{ at.x + w, at.y + h }, IM_COL32(255, 140, 60, 46),
				IM_COL32(255, 140, 60, 0), IM_COL32(255, 140, 60, 0), IM_COL32(255, 140, 60, 46));
			ImDrawListManager::AddLine(dl, ImVec2{ at.x, at.y + h }, ImVec2{ at.x + w * 0.55f, at.y + h }, IM_COL32(255, 170, 90, 110), 1.0f);
			Dummy(ImVec2{ 0.0f, 3.0f });
			Text(" ");
			SameLine(0.0f, 0.0f);
			const std::string icon = FontAwesome::UnicodeToUtf8(a_icon);  // before the font is pushed: nothing that throws in between
			FontAwesome::PushSolid();
			TextColored(kGold, "%s", icon.c_str());
			FontAwesome::Pop();
			SameLine();
			TextColored(kGold, "%s", T(a_text, Translation::Shown::kText));
			Dummy(ImVec2{ 0.0f, 4.0f });
		}

		void Tip(const char* a_text) { MenuStyle::ItemTip(T(a_text, Translation::Shown::kText)); }

		void Toggle(const char* a_label, bool& a_value, const char* a_tip, bool& a_save)
		{
			const KeyId id(a_label);
			a_save |= ImGuiMCP::Checkbox(Fixed(a_label).c_str(), &a_value);
			Tip(a_tip);
		}

		// a share shown as a percent, 0 - a_most: in force while it is dragged, saved once when it is let go
		void Share(const char* a_label, float& a_share, int a_most, const char* a_tip, bool& a_save)
		{
			int         pct = std::clamp(SettingsText::ToPct(a_share), 0, a_most);
			const KeyId id(a_label);
			if (ImGuiMCP::SliderInt(Fixed(a_label).c_str(), &pct, 0, a_most, "%d%%")) {
				a_share = SettingsText::Pct(pct, 0, a_most);
			}
			a_save |= ImGuiMCP::IsItemDeactivatedAfterEdit();
			Tip(a_tip);
		}

		// a list with its label and names in the reader's language; no list on these pages holds more than 16 names
		bool Pick(const char* a_label, int* a_value, const char* const* a_items, int a_count)
		{
			std::array<const char*, 16> shown{};
			const int                   n = std::min(a_count, static_cast<int>(shown.size()));
			for (int i = 0; i < n; ++i) {
				shown[i] = T(a_items[i], Translation::Shown::kText);
			}
			const KeyId id(a_label);
			return ImGuiMCP::Combo(Fixed(a_label).c_str(), a_value, shown.data(), n);
		}

		template <class E>
		void Choice(const char* a_label, E& a_value, const char* const* a_items, int a_count, const char* a_tip, bool& a_save)
		{
			int v = static_cast<int>(a_value);
			if (Pick(a_label, &v, a_items, a_count)) {
				a_value = static_cast<E>(std::clamp(v, 0, a_count - 1));
				a_save = true;
			}
			Tip(a_tip);
		}

		// the menu's open scopes, counted: a throw caught by a page's guard leaves none open for the next frame (Unwind)
		int  gDisabledOpen{ 0 }, gWidthOpen{ 0 };
		void Off(bool a_off)
		{
			ImGuiMCP::BeginDisabled(a_off);
			++gDisabledOpen;
		}
		void On()
		{
			ImGuiMCP::EndDisabled();
			--gDisabledOpen;
		}
		void Width(float a_width)
		{
			ImGuiMCP::PushItemWidth(a_width);
			++gWidthOpen;
		}
		void WidthDone()
		{
			ImGuiMCP::PopItemWidth();
			--gWidthOpen;
		}
		void Unwind()
		{
			for (; gDisabledOpen > 0; --gDisabledOpen) {
				ImGuiMCP::EndDisabled();
			}
			for (; gWidthOpen > 0; --gWidthOpen) {
				ImGuiMCP::PopItemWidth();
			}
		}

		void DrawSettings()
		{
			const HeatStyle style;
			const Settings  before = Config();
			Settings        s = before;
			auto&           t = s.tuning;
			bool            save = false;
			bool            presetTaken = false;
			const float     column = ImGuiMCP::GetContentRegionAvail().x * 0.5f;
			Width(column * 0.9f);

			Toggle("Enabled", s.enabled, "Off: no bar builds, no spell is boosted, and other mods' hand lights go back to their own values.", save);
			Off(!s.enabled);

			// the presets: picking one sets its switches and numbers and is kept in the menu's file; its numbers go under the player's
			// own lines in the advanced files (Plugin::ApplyPreset); any value changed after it reads Custom
			Heading(Icon::kStar, "Difficulty");
			{
				const auto               now = SettingsText::PresetOf(s);
				static const char* const kNames[] = { TR_MARK("Milk Drinker (easy)"), TR_MARK("Dragonborn (the default)"), TR_MARK("Aedra (hard)"), TR_MARK("Custom") };
				int                      pick = now ? static_cast<int>(*now) : 3;
				if (Pick("Preset", &pick, kNames, 4) && pick < 3) {
					// committed on the live settings at once, over the advanced files as they stand now (a reload since this frame
					// began included); the per-key write-back below then leaves it alone
					ApplyPreset(static_cast<std::size_t>(pick));
					s = Config();
					presetTaken = true;
					save = true;
				}
				Tip("From forgiving to punishing; a value changed by hand shows Custom.");
			}

			// Full or Performance: the costly effects on or off together; which ones Performance covers is the Advanced Settings
			// file's [Performance Preset] section
			Heading(Icon::kStar, "Visuals");
			{
				const auto               clash = Crossfire::VisualsNow();
				const auto               now = SettingsText::VisualsOf(s, clash);
				static const char* const kNames[] = { TR_MARK("Full (the default)"), TR_MARK("Performance"), TR_MARK("Custom") };
				int                      pick = now ? *now : 2;
				if (Pick("Visual preset", &pick, kNames, 3) && pick < 2) {
					// one operation with DevBench's (ApplyVisualPreset, which saves both files): the key loop below is skipped this frame,
					// as for a preset
					ApplyVisualPreset(pick == 1, true);
					s = Config();
					presetTaken = true;
				}
				Tip("Performance turns the costliest effects off together; the advanced settings file picks which.");
			}

			Heading(Icon::kBolt, "Surge");
			{
				static const char* const kModes[] = { TR_MARK("Automatic"), TR_MARK("Key press"), TR_MARK("Off") };
				Choice("Surge", t.mode, kModes, 3,
					"Automatic goes by itself when the bar is full and the Heat allows; Key press waits for the key.",
					save);
			}
			Off(t.mode != Heat::SurgeMode::kKey);
			{
				// the key's name in the reader's language where the translation file carries it, as the list of choices shows it
				const std::string name = CapturingKey() ? T("press a key... (Esc cancels)") : TS(SettingsText::KeyName(s.surgeKey));
				ImGuiMCP::Text(T("Surge key: %s"), name.c_str());
				ImGuiMCP::SameLine();
				if (const KeyId id("Set the key"); ImGuiMCP::Button(Fixed("Set the key").c_str())) {
					CaptureKey(true);
				}
				Tip("Click, then tap any key, mouse button or gamepad button.");
				// the fallback, should the menu keep the tapped key from reaching the game: a short list, on the key's own line at
				// the column (further right only while the key's text is longer, as when a key is being captured)
				ImGuiMCP::SameLine();
				ImGuiMCP::SetCursorPosX(std::max(ImGuiMCP::GetCursorPosX(), column));
				static const int         kCodes[] = { 34, 47, 19, 33, 35, 44, 45, 46, 48, 58, 256 + 2, 256 + 3 };
				static const char* const kNames[] = { "G", "V", "R", "F", "H", "Z", "X", "C", "B", TR_MARK("Caps Lock"), TR_MARK("Mouse button 3"), TR_MARK("Mouse button 4") };
				static_assert(std::size(kCodes) == std::size(kNames));
				constexpr int kCount = static_cast<int>(std::size(kCodes));
				int           pick = -1;
				for (int i = 0; i < kCount; ++i) {
					pick = kCodes[i] == s.surgeKey ? i : pick;
				}
				ImGuiMCP::SetNextItemWidth(column * 0.5f);
				if (Pick("or pick one", &pick, kNames, kCount) && pick >= 0) {
					s.surgeKey = kCodes[pick];
					save = true;
				}
				Tip("If tapping a key does not set it, pick one from this list instead.");
			}
			On();
			Off(t.mode == Heat::SurgeMode::kOff);
			Toggle("Heat decides when it goes", t.heatGate,
				"On: a full bar waits until the Heat allows; off: it goes as soon as the bar is full.",
				save);
			// only the key can release Surge too hot: automatic waits for the gate
			Off(!t.heatGate || t.mode != Heat::SurgeMode::kKey);
			Toggle("Misfires", t.misfire,
				"Pressing the key past the red line sputters the spells and drops the Heat.", save);
			ImGuiMCP::SameLine(column);
			Off(!t.misfire);
			Toggle("Backlash", t.backlash, "A misfire also staggers the caster and takes a bite out of the magicka.", save);
			On();
			On();
			Toggle("Burnout: slow magicka", t.slowMagicka, "Magicka comes back slower during the burnout.", save);
			ImGuiMCP::SameLine(column);
			Toggle("Burnout: weaker spells", t.weaker, "Spells are weaker during the burnout.", save);
			On();
			{
				static const char* const kBars[] = { TR_MARK("One shared Surge bar"), TR_MARK("One per school") };
				int                      v = t.perSchool ? 1 : 0;
				if (Pick("Surge bar", &v, kBars, 2)) {
					t.perSchool = v == 1;
					save = true;
				}
				Tip("One bar for every school, or one per school; the Heat is always shared.");
			}

			Heading(Icon::kTemp, "Bonus");
			Toggle("Damage bonus", t.bonusOn, "Spells hit harder as the Heat climbs, hardest in Surge.", save);
			// its own choice on its line, to the right
			ImGuiMCP::SameLine(column);
			Off(!t.bonusOn);
			{
				static const char* const kBoost[] = { TR_MARK("Damage only"), TR_MARK("All harmful spell effects") };
				ImGuiMCP::SetNextItemWidth(column * 0.55f);
				Choice("What is boosted", s.boost, kBoost, 2,
					"Damage only, or the strength of every harmful effect too.",
					save);
			}
			On();
			Toggle("Healing and ward spells count", s.counts.healingAndWards, "Off by default: healing spells and wards fill no bar.", save);
			ImGuiMCP::SameLine(column);
			Toggle("Staves and scrolls count", s.counts.stavesAndScrolls, "Staves and scrolls fill the bars and get the bonus.", save);
			Toggle("Enemies build heat", s.enemies,
				"Enemy mages fill bars of their own and get the same bonus (off by default).",
				save);
			ImGuiMCP::SameLine(column);
			Off(!s.enemies || !s.spellGrowth);
			Toggle("Enemy spells grow", s.enemySpellsGrow,
				"With Enemies build heat on, an enemy mage's spells grow with its own Surge bar (off by default).", save);
			On();
			Toggle("Wards feed Surge", t.wardsFeed,
				"A spell stopped by a ward held in the hand fills the Surge bar, with or without Dynamic Wards.", save);

			Heading(Icon::kDisplay, "Display");
			Toggle("Light growth", s.lightGrowth,
				"The hand lights of spell lighting mods grow with the Heat and dip in the burnout.",
				save);
			ImGuiMCP::SameLine(column);
			Toggle("Hand glow", s.handGlow,
				"A soft glow on a casting hand no other mod lights, from Warm on.", save);
			Toggle("Spells grow", s.spellGrowth,
				"Spells in hand and in flight grow with the Surge bar, as much as the Difficulty preset allows.",
				save);
			ImGuiMCP::SameLine(column);
			Toggle("Spells flicker out in burnout", s.burnoutFlicker,
				"Spells and the hand lights sputter out and back during the burnout.",
				save);
			Toggle("Burnout steam", s.burnoutSteam, "Steam rises off the casting hands as the burnout starts.", save);
			Off(!s.spellGrowth);
			Toggle("Impacts grow", s.impactsGrow,
				"Explosions, runes and walls of grown spells grow too; big explosions cost frames.",
				save);
			ImGuiMCP::SameLine(column);
			Toggle("Surge focus", s.surgeFocus, "As Surge fires the spells draw in, then burn steady.", save);
			Share("First-person spell size", s.firstPersonGrowth, 200,
				"How much bigger the spell in hand may grow in first person, so it never fills the screen (200 caps nothing).",
				save);
			On();
			Toggle("Wild in the red", s.redZoneWild,
				"Past the red line outside Surge the spells pulse, stutter and blink out.",
				save);
			ImGuiMCP::SameLine(column);
			Toggle("Sparks in the red", s.redSparks,
				"Past the red line the casting hands spit sparks of the spell's element now and then.",
				save);
			Toggle("Surge flare", s.focusFlare,
				"As Surge fires, sparks rush into each casting hand and flare in the spell's color.", save);
			Toggle("Hand embers", s.handEmbers,
				"After heavy casting the hands shed embers, frost or sparks for a few seconds.",
				save);
			ImGuiMCP::SameLine(column);
			Toggle("Hand afterglow", s.handAfterglow,
				"After heavy casting the hand's light fades out slowly instead of going off.", save);
			Toggle("Hit afterglow", s.hitAfterglow,
				"From Warm on, whoever a spell hits glows a moment in its color.", save);
			ImGuiMCP::SameLine(column);
			Toggle("Smoulder", s.smoulder, "From Warm on, whoever a spell hits smoulders a few seconds.", save);
			Toggle("Scorch, frost and shock marks", s.marks,
				"From Overheating on, fire, frost and shock spells leave a burning, frozen or crackling patch for a few seconds.", save);
			ImGuiMCP::SameLine(column);
			Off(!s.marks);
			Toggle("Marks hurt", s.markHurt,
				"A patch hurts enemies who stand in it, never the player, followers or bystanders.",
				save);
			On();
			const bool trueHud = TrueHudNow() != TrueHudState::kMissing;
			Off(!trueHud);
			Toggle("Bar in TrueHUD", s.bar,
				trueHud ? TR_MARK("The Surge bar as TrueHUD's extra bar, colored by the Heat and flashing when ready.") :
						  TR_MARK("TrueHUD draws this bar, and it is not installed."),
				save);
			On();
			ImGuiMCP::SameLine(column);
			Off(!ArcBarTaken());
			Toggle("Bars in Reticle Arcs", s.arcHeat,
				ArcBarTaken()   ? TR_MARK("Both bars as arcs round the crosshair, in Reticle Arcs' own look.") :
				ArcsInstalled() ? TR_MARK("Reticle Arcs is too old to take these bars; its log says why.") :
								  TR_MARK("Reticle Arcs draws these bars, and it is not installed."),
				save);
			On();
			Off(!ArcColorsOffered());
			Toggle("Heat colors on Reticle Arcs' spell arcs", s.arcColors,
				ArcColorsOffered() ? TR_MARK("Reticle Arcs' spell arcs take the Heat's color while casting (an Add-on color in its menu).") :
				ArcsInstalled()    ? TR_MARK("Needs Reticle Arcs 2.0 or newer.") :
									 TR_MARK("Reticle Arcs draws these arcs, and it is not installed."),
				save);
			On();
			ImGuiMCP::SameLine(column);
			Off(!ArcBarTaken() || !s.arcHeat);
			Toggle("Only with a spell drawn", s.arcOnlyDrawn, "The Reticle Arcs bars hide while no spell is drawn; Surge and the burnout always show.", save);
			On();

			// the game's own sounds at each beat of the cycle (Cues.cpp), each its own switch
			Heading(Icon::kBolt, "Sounds");
			Toggle("Ready sound", s.soundReady, "A soft chime when the Surge bar is full and ready.", save);
			ImGuiMCP::SameLine(column);
			Toggle("Surge sound", s.soundFire, "A whoosh as Surge fires.", save);
			Toggle("Misfire sound", s.soundMisfire, "The game's spell fizzle on a misfire.", save);
			ImGuiMCP::SameLine(column);
			Toggle("Burnout sound", s.soundBurnout, "A fading whoosh as the burnout starts.", save);
			Toggle("Shove sound", s.soundShove, "A ping when Surge Breakpoint shoves a spell struggle.", save);

			On();

			Heading(Icon::kWand, "Every number");
			ImGuiMCP::TextWrapped("%s", T(
											"How fast the bars fill and cool, the sweet spot's edges, the timings, the bonuses, the marks and the rest "
											"are in Data\\SKSE\\Plugins\\Crossfire - Advanced Settings.ini, each line explained. Changed lines "
											"kept in Crossfire - Advanced Settings - Custom.ini beside it outlast every update.",
											Translation::Shown::kText));
			if (const KeyId id("Read the advanced files again"); ImGuiMCP::Button(Fixed("Read the advanced files again").c_str())) {
				static_cast<void>(ReloadAdvanced());
			}
			Tip("After editing either file while the game runs.");
			if (AdvancedFilesKeptOld()) {
				ImGuiMCP::TextWrapped("%s", T("An advanced settings file could not be read again, so the numbers in use before stay; Crossfire.log names it. Fix or delete that file, then read the files again.", Translation::Shown::kText));
			} else if (AdvancedFilesUnread()) {
				ImGuiMCP::TextWrapped("%s", T("An advanced settings file could not be read, so its numbers are not in use; Crossfire.log names it. Fix or delete that file, then read the files again.", Translation::Shown::kText));
			}
			if (Crossfire::ClashSaveFailed()) {
				ImGuiMCP::TextWrapped("%s", T("The last change could not be saved to Crossfire Clashes.ini; Crossfire.log says why. It is in use until the game closes, and the next change tries again.", Translation::Shown::kText));
			}
			if (SaveFailed() && !MenuFileUnread()) {
				ImGuiMCP::TextWrapped("%s", T("The last change could not be saved to Crossfire.ini; Crossfire.log says why. It is in use until the game closes.", Translation::Shown::kText));
			}
			if (MenuFileUnread()) {
				ImGuiMCP::TextWrapped("%s", T("Crossfire.ini could not be read cleanly at the start (Crossfire.log says why): changes here are not saved this session. Fix or delete Crossfire.ini, then restart the game.", Translation::Shown::kText));
			}

			WidthDone();

			// only what changed on this page goes back, key by key: a change DevBench or the key capture made meanwhile is kept
			for (const auto& k : SettingsText::kKeys) {
				if (!presetTaken && k.get(s) != k.get(before)) {
					ApplySetting(k.name, k.get(s));
				}
			}
			if (save) {
				SaveSettings();
			}
		}

		void DrawDebug()
		{
			const HeatStyle style;
			{
				Settings s = Config();
				bool     save = false;
				Toggle("Debug log", s.debugLog, "Writes each cast and the Heat after it to Crossfire.log.", save);
				if (save) {
					ApplySetting("DebugLog", s.debugLog ? 1 : 0);
					SaveSettings();
				}
			}
			const auto v = PlayerView();
			Heading(Icon::kGauge, "Now");
			ImGuiMCP::TextColored(kEmber, T("Surge bar %.0f"), v.charge);
			ImGuiMCP::ProgressBar(std::clamp(v.charge / Heat::kFull, 0.0f, 1.0f), ImGuiMCP::ImVec2{ -1.0f, 0.0f }, "");
			ImGuiMCP::TextColored(kEmber, T("Heat %.0f - %s%s (sweet spot %.0f to %.0f)"), v.heat, TS(Heat::StageName(v.stage)),
				v.redZone ? T(", RED ZONE") : "", v.bandLow, v.redLine);
			ImGuiMCP::ProgressBar(std::clamp(v.heat / Heat::kFull, 0.0f, 1.0f), ImGuiMCP::ImVec2{ -1.0f, 0.0f }, "");
			static constexpr const char* kGate[]{ TR_MARK("open"), TR_MARK("too cold"), TR_MARK("too hot"), TR_MARK("hold to focus") };
			if (v.state == Heat::Meter::State::kSurge) {
				ImGuiMCP::Text(T("Surge: %.1f s left"), v.timer);
			} else if (v.state == Heat::Meter::State::kCooldown) {
				ImGuiMCP::Text(T("burnout: %.1f s left"), v.timer);
			} else if (v.ready) {
				ImGuiMCP::TextColored(kGold, T("full - the gate: %s"), T(kGate[static_cast<int>(v.gate)]));
			}
			ImGuiMCP::Text(T("misfires: %d   focus held: %.0f%%   preset: %s"), v.misfires, v.focus * 100.0f,
				[] {
					const auto p = SettingsText::PresetOf(Config());
					return p ? TS(SettingsText::kPresets[*p].name) : T("Custom");
				}());
			ImGuiMCP::Text(T("last school: %s"), TS(Heat::SchoolName(v.last)));
			ImGuiMCP::Text(T("spell power x%.2f   magicka regeneration x%.2f"), v.bonus, v.regen);
			ImGuiMCP::TextDisabled(T("effects boosted so far: %llu   enemies with heat: %zu"), static_cast<unsigned long long>(v.boosted), v.enemies);
			const auto h = HandsNow();
			ImGuiMCP::Text(T("hand lights: %zu being scaled (x%.2f left, x%.2f right), %zu of this mod's own"), h.scaled, h.factor[0], h.factor[1], h.own);
			if (h.frozen) {
				ImGuiMCP::TextColored(kGold, T("%zu hand light(s) held steady: another mod scales those lights the same way"), h.frozen);
			}

			Heading(Icon::kDisplay, "Spells and bars");
			{
				const auto                   ov = SurgeNow();
				static constexpr const char* kTrueHud[]{ TR_MARK("not installed"), TR_MARK("switched off"), TR_MARK("held by another mod"), TR_MARK("the Surge bar") };
				const char*                  arcs = !ArcBarTaken()   ? (ArcsInstalled() ? T("installed, refused the bars") : T("not installed")) :
				                                    Config().arcHeat ? T("took the bars, shown") :
				                                                       T("took the bars, hidden (Bars in Reticle Arcs is off)");
				ImGuiMCP::Text(T("TrueHUD's special bar: %s   Reticle Arcs: %s"), T(kTrueHud[static_cast<int>(TrueHudNow())]), arcs);
				ImGuiMCP::Text(T("Reticle Arcs' spell arcs: %s"), !ArcColorsOffered() ? T("cannot take colors (not installed, or older than 2.0)") :
																  Config().arcColors  ? T("in the Heat's color (where an Add-on color is picked)") :
																						T("the player's own colors"));
				// in milliseconds, the unit a frame is measured in (a 60 fps frame is 16.7 ms)
				const auto fc = FrameCostNow();
				ImGuiMCP::TextDisabled(T("this mod a frame: %.3f ms (most %.3f)"), fc.usAvg / 1000.0f, fc.usMax / 1000.0f);
				ImGuiMCP::Text(T("spells now x%.2f size; grown: %zu casting art(s), %zu projectile(s); sputtered out: %zu hand(s)"), ov.power, ov.arts, ov.projectiles, ov.out);
				ImGuiMCP::Text(T("red zone x%.2f wild, focus pull x%.2f; now: %zu explosion(s) / hazard(s) grown, %zu hit effect(s) sped; since loading: %u explosions, %u hazards"),
					ov.wild, ov.pull, ov.impacts, ov.hits, ov.explosions, ov.hazards);
			}

			Heading(Icon::kWand, "Try it");
			static int charge = 100, heat = 60;
			ImGuiMCP::SetNextItemWidth(200.0f);
			ImGuiMCP::SliderInt("##charge", &charge, 0, 100, T("Surge bar %d"));
			ImGuiMCP::SameLine();
			if (const KeyId id("Set the Surge bar"); ImGuiMCP::Button(Fixed("Set the Surge bar").c_str())) {
				BenchSetCharge(static_cast<float>(charge));
			}
			ImGuiMCP::SetNextItemWidth(200.0f);
			ImGuiMCP::SliderInt("##heat", &heat, 0, 100, T("Heat %d"));
			ImGuiMCP::SameLine();
			if (const KeyId id("Set the Heat"); ImGuiMCP::Button(Fixed("Set the Heat").c_str())) {
				BenchSetHeat(static_cast<float>(heat));
			}
			Tip("Sets the player's bars now, to try the gate, the bonus and the hand lights; the Heat cools again at once.");
			for (int st = 0; st <= 4; ++st) {
				if (st > 0) {
					ImGuiMCP::SameLine();
				}
				// the label may change the frame its translation arrives: "###k" keeps the button's id, KeyId(st) the stages apart
				if (const KeyId id(st); ImGuiMCP::Button((std::string(TS(Heat::StageName(static_cast<Heat::Stage>(st)))) + "###k").c_str())) {
					BenchForceStage(static_cast<Heat::Stage>(st));
				}
			}
			Tip("Puts the player's Heat at the start of this stage now (Surge starts it, gate or not).");
		}

		void __stdcall RenderSettings()
		{
			Safe::Guarded("the Settings page", DrawSettings);
			Unwind();
		}
		void __stdcall RenderDebug()
		{
			Safe::Guarded("the Debug page", DrawDebug);
			Unwind();
		}
	}

	void RegisterMenu()
	{
		if (!SKSEMenuFramework::IsInstalled()) {
			SKSE::log::warn("SKSE Menu Framework is not installed, so there are no settings pages; the settings files still apply");
			return;
		}
		MenuStyle::gTheme = MenuStyle::MakeTheme(0xFF8C3A);  // forge orange
		SKSEMenuFramework::SetSection(Translation::MenuName("Crossfire"));
		// two pages a translation names alike would be one row: the Debug page then keeps its English name
		const auto settingsName = Translation::MenuName("Settings");
		auto       debugName = Translation::MenuName("Debug");
		if (debugName == settingsName) {
			debugName = "Debug";
		}
		// "Settings" itself translated to "Debug": both keep their English names, so they stay two rows
		const auto pages = debugName == settingsName ? std::pair<std::string, std::string>{ "Settings", "Debug" } :
		                                               std::pair<std::string, std::string>{ std::string(settingsName), std::string(debugName) };
		SKSEMenuFramework::AddSectionItem(pages.first, RenderSettings);
		SKSEMenuFramework::AddSectionItem(pages.second, RenderDebug);
		SKSE::log::info("settings pages added to SKSE Menu Framework {}", SKSEMenuFramework::GetMenuFrameworkVersion());
	}
}
