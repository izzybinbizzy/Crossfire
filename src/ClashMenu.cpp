// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Two pages in Crossfire's section of SKSE Menu Framework: Clashes and Spell struggles - switches, and a slider where
// a player tunes by feel, saved in Crossfire.ini; every other number is in the Advanced Settings file. The menu
// draws off the game's main thread, so it works on a copy of the settings (MenuCopy) and hands each change over to the next pass on
// the main thread (Submit). The reaction table is shown, not edited: it lives in Crossfire Clash Rules.ini, which a
// patch can add to.

#include "ClashShared.h"
#include "FitText.h"
#include "Guarded.h"
#include "Plugin.h"

// SKSE Menu Framework's own header (theirs, MIT): its warnings are not ours, and ours are errors - under MSVC and clang-cl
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
#include "HudPlace.h"
#include "MenuParts.h"

#include <atomic>
#include <chrono>
#include <cstdint>

namespace Crossfire
{
	namespace
	{
		constexpr ImGuiMCP::ImVec4 kDim{ 0.75f, 0.72f, 0.66f, 1.0f };
		using namespace MenuParts;

		// the element, reaction and school names (ClashCore.cpp, ClashStruggle.cpp), listed for the translation file only
		[[maybe_unused]] constexpr const char* kShownNames[]{ TR_MARK("Fire"), TR_MARK("Frost"), TR_MARK("Shock"), TR_MARK("Poison"),
			TR_MARK("Arcane"), TR_MARK("Physical"), TR_MARK("Force"), TR_MARK("Pass"), TR_MARK("Clash"), TR_MARK("Annihilate"),
			TR_MARK("Wins"), TR_MARK("Loses"), TR_MARK("Alteration"), TR_MARK("Conjuration"), TR_MARK("Destruction"),
			TR_MARK("Illusion"), TR_MARK("Restoration"), TR_MARK("Level"), TR_MARK("Thu'um") };

		namespace Icon = MenuStyle::Icon;

		// switches take half the page, so a paired switch can sit beside its partner at the same column
		class Layout
		{
		public:
			Layout() :
				column(ImGuiMCP::GetContentRegionAvail().x * 0.5f)
			{
				ImGuiMCP::PushItemWidth(column * 0.9f);
				ImGuiMCP::PushTextWrapPos(0.0f);  // long lines wrap at the panel's edge instead of running past it
			}
			~Layout()
			{
				ImGuiMCP::PopTextWrapPos();
				ImGuiMCP::PopItemWidth();
			}
			Layout(const Layout&) = delete;
			Layout& operator=(const Layout&) = delete;

			void Beside() const { ImGuiMCP::SameLine(column); }

			const float column;
		};

		// A change goes to the game at once and is written to the file; a slider's only when it is let go
		struct Edit
		{
			Core::Config       cfg{ MenuCopy() };
			const Core::Config before{ cfg };  // as drawn: only what the page changed from it is taken
			bool               changed{ false };
			bool               save{ false };

			void After(bool a_changed)
			{
				changed |= a_changed;
				save |= a_changed;
			}
			// after a slider: live while it is dragged, written once when it is let go
			void Dragged(bool a_changed)
			{
				const bool done = ImGuiMCP::IsItemDeactivatedAfterEdit();
				changed |= a_changed || done;
				save |= done;
			}
			Edit() = default;
			Edit(const Edit&) = delete;
			Edit& operator=(const Edit&) = delete;
			// a destructor that throws ends the game, past the page's own Guarded
			~Edit()
			{
				if (changed && !save) {
					Plugin::SaveSoon();  // a slider still held: written as it is let go, or a moment after the page is gone
				}
				if (changed) {
					Safe::Guarded("the clash settings handed over", [this] { Submit(cfg, before, save); });
				}
			}
		};

		void Check(Edit& a_e, const char* a_label, bool& a_value, const char* a_tip)
		{
			const KeyId id(a_label);
			a_e.After(ImGuiMCP::Checkbox(Fixed(a_label).c_str(), &a_value));
			Tip(a_tip);
		}

		// a percent setting 0 - 300, saved when the slider is let go
		void Percent(Edit& a_e, const char* a_label, float& a_value, const char* a_tip)
		{
			int         pct = static_cast<int>(std::lround(std::clamp(a_value, 0.0f, 300.0f)));
			const KeyId id(a_label);
			const bool  moved = ImGuiMCP::SliderInt(Fixed(a_label).c_str(), &pct, 0, 300, "%d%%");
			// a slider not moved keeps the value it had (a value from the file between two whole percents stays as it is)
			if (moved) {
				a_value = static_cast<float>(pct);
			}
			a_e.Dragged(moved);
			Tip(a_tip);
		}

		// an element's color in the table
		[[nodiscard]] ImGuiMCP::ImVec4 ElementColor(std::size_t a_element)
		{
			switch (static_cast<Core::Element>(a_element)) {
			case Core::Element::kFire:
				return { 1.0f, 0.45f, 0.15f, 1.0f };
			case Core::Element::kFrost:
				return { 0.45f, 0.78f, 1.0f, 1.0f };
			case Core::Element::kShock:
				return { 0.62f, 0.62f, 1.0f, 1.0f };
			case Core::Element::kPoison:
				return { 0.45f, 0.85f, 0.35f, 1.0f };
			case Core::Element::kPhysical:
				return { 0.8f, 0.8f, 0.8f, 1.0f };
			case Core::Element::kForce:
				return { 0.95f, 0.9f, 0.75f, 1.0f };
			default:
				return { 0.8f, 0.5f, 1.0f, 1.0f };
			}
		}

		// a reaction in its color: a win green, a loss red, both going amber, passing by grey
		ImGuiMCP::ImVec4 ActionColor(Core::Action a_action)
		{
			switch (a_action) {
			case Core::Action::kWins:
				return { 0.5f, 0.88f, 0.5f, 1.0f };
			case Core::Action::kLoses:
				return { 1.0f, 0.5f, 0.45f, 1.0f };
			case Core::Action::kAnnihilate:
				return { 1.0f, 0.7f, 0.35f, 1.0f };
			case Core::Action::kPass:
				return MenuStyle::kMuted;
			default:
				return kDim;
			}
		}

		void DrawTable(const Core::Config& a_cfg)
		{
			using namespace ImGuiMCP;
			constexpr int kColumns = static_cast<int>(Core::kElements) + 1;
			if (!BeginTable("reactions", kColumns, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg)) {
				return;
			}
			PushTextWrapPos(-1.0f);  // one word a cell: never broken inside it (the page's own wrap would split "Annihilate")
			TableSetupColumn(T("vs"));
			for (std::size_t j = 0; j < Core::kElements; ++j) {
				TableSetupColumn(TS(Core::ElementName(static_cast<Core::Element>(j))));
			}
			TableNextRow(ImGuiTableRowFlags_Headers);
			TableNextColumn();
			TextColored(kDim, "%s", T("vs", Translation::Shown::kText));
			for (std::size_t j = 0; j < Core::kElements; ++j) {
				TableNextColumn();
				TextColored(ElementColor(j), "%s", TS(Core::ElementName(static_cast<Core::Element>(j))));
			}
			for (std::size_t i = 0; i < Core::kElements; ++i) {
				TableNextRow();
				TableNextColumn();
				TextColored(ElementColor(i), "%s", TS(Core::ElementName(static_cast<Core::Element>(i))));
				for (std::size_t j = 0; j < Core::kElements; ++j) {
					TableNextColumn();
					const auto action = a_cfg.reactions[i][j];
					TextColored(ActionColor(action), "%s", TS(Core::ActionName(action)));
				}
			}
			PopTextWrapPos();
			EndTable();
		}

		// why a page of the clashes is grey: the whole mod is off
		void ModOffNote()
		{
			if (!ModOn()) {
				ImGuiMCP::TextColored(MenuStyle::kBad, "%s", T("Crossfire is switched off on the Settings page, so nothing here runs.", Translation::Shown::kText));
			}
		}

		void WhoClashes(Edit& e, const Layout& layout)
		{
			auto& c = e.cfg;
			Heading(Icon::kShield, "Who clashes");
			{
				const char* who[]{ T("Everyone's projectiles"), T("Only with the player's") };
				{
					const KeyId id("Projectiles");
					e.After(ImGuiMCP::Combo(Fixed("Projectiles").c_str(), &c.who, who, 2));
				}
				Tip("Everyone's, or only clashes that involve the player's projectiles.");
			}
			Check(e, "Allies pass through", c.ignoreAllies, "Projectiles of casters on the same side never clash.");

			Heading(Icon::kBolt, "Clash");
			Check(e, "The survivor is weakened", c.weakenSurvivor, "The one that flies on loses the strength of what it beat.");
			layout.Beside();
			Check(e, "Bolts meet", c.boltsMeet, "Two lightning bolts (any one-shot bolt) that cross burst between the casters and both go.");
		}

		void AutoLock(Edit& e, const Layout& layout)
		{
			auto& c = e.cfg;
			Heading(Icon::kTarget, "Auto lock");
			Check(e, "Auto lock the player's spells", c.lockYours,
				"The player's bolts fly at the enemy aimed near, or at True Directional Movement's locked target.");
			layout.Beside();
			Check(e, "Auto lock enemy spells", c.lockOthers, "Every other caster's bolts fly at whoever it fights.");
			Check(e, "Steer into oncoming spells", c.steer, "A bolt bends toward an enemy spell coming at it that would nearly miss, so the two meet.");
			layout.Beside();
			Check(e, "Arrows too", c.lockArrows, "Arrows lock and steer like bolts.");
			Percent(e, "Head-on catch", c.headOnCatch,
				"How wide a near miss between two bolts flying head on still clashes; 0% turns it off.");
		}

		// the clash light's share. Dragged to 0, the percent it had when the slider was taken is the one the Visual preset gives back
		void ClashLight(Edit& e)
		{
			auto&        c = e.cfg;
			static float grabbed = 0.0f;
			const float  before = c.clashLight;
			Percent(e, "Clash light", c.clashLight,
				"The light a clash casts in the spell's color; 0% turns it off.");
			if (ImGuiMCP::IsItemActivated()) {
				grabbed = before;
			}
			if (ImGuiMCP::IsItemDeactivatedAfterEdit()) {
				if (c.clashLight > 0.0f) {
					c.clashLightPreferred = c.clashLight;
				} else if (grabbed > 0.0f) {
					c.clashLightPreferred = grabbed;
				}
			}
		}

		// the bursts, their light and what the ground answers
		void Bursts(Edit& e, const Layout& layout)
		{
			auto& c = e.cfg;
			Heading(Icon::kFire, "Effects");
			Check(e, "Bursts", c.explosions, "A destroyed projectile bursts where it was hit, with its own explosion.");
			layout.Beside();
			Off(!c.explosions);
			Check(e, "Only harmless bursts", c.safeExplosionsOnly, "Skip a burst that would do more than show. Off: such a burst also hurts or pushes everyone near it, the player and followers included.");
			Check(e, "Stand-in bursts", c.standInBursts, "A spell with no explosion of its own (Firebolt, Ice Spike, Lightning Bolt) bursts the way its element's spells do.");
			Check(e, "Clash designs", c.designs, "A clash's own effect, drawn for its kind of spell in the spell's color, on top of its burst.");
			layout.Beside();
			Off(!c.designs);
			Check(e, "Pair designs lead", c.pairsLead,
				"Where two kinds of spell have a design of their own together, both spells' own bursts play smaller and dimmer, so the meeting itself is what you see.");
			On();
			On();
			// the light and the particle lights serve the ground bursts too: usable while any burst that wears them is on
			Off(!(c.explosions || c.groundBursts || c.groundSurfaces || c.groundSurge));
			ClashLight(e);
			Check(e, "Particle lights", c.particleLights,
				"The burst's scattering pieces light the ground (with ENB's complex particle lights or Open Shaders).");
			On();
			Check(e, "Ground bursts", c.groundBursts, "A spell that strikes the ground or a wall bursts there in its own colors.");
			layout.Beside();
			Check(e, "The ground answers", c.groundSurfaces, "Stone throws grit, snow ice, water steams and wood splinters where a spell hits.");
			Check(e, "Bigger in Surge", c.groundSurge, "In Surge a spell's burst on the ground is bigger.");
		}

		// the reaction table, shown, and the button that reads the files again
		void Reactions(const Core::Config& c)
		{
			Heading(Icon::kList, "What meets what");
			ImGuiMCP::TextDisabled("%s", T("Row against column. Clash: the stronger wins if it is enough stronger, else both go. Edit Crossfire Clash Rules.ini to change.", Translation::Shown::kText));
			DrawTable(c);
			if (const KeyId id("Reload the files"); ImGuiMCP::Button(Fixed("Reload the files").c_str())) {
				(void)ReloadFiles();
			}
			Tip("After editing the rules, a file in the Crossfire Clash folder or the advanced files while the game runs.");
		}

		// what happened since the game started, what the last load said, and what an install lacks
		void Session(Edit& e)
		{
			auto& c = e.cfg;
			Heading(Icon::kGauge, "This session");
			if (Plugin::LogOpen()) {
				Check(e, "Log every clash", c.debugLog, "Write each clash to Crossfire.log (in the SKSE folder under Documents\\My Games).");
			}
			auto& s = Counters();
			ImGuiMCP::TextDisabled(T("%u projectile(s) in range now; %llu clash(es), %llu destroyed, %llu weakened, %llu burst(s), %llu by the player"), s.tracked.load(),
				static_cast<unsigned long long>(s.clashes.load()), static_cast<unsigned long long>(s.destroyed.load()),
				static_cast<unsigned long long>(s.weakened.load()), static_cast<unsigned long long>(s.explosions.load()),
				static_cast<unsigned long long>(s.yours.load()));
			for (const auto& note : LoadNotes()) {
				ImGuiMCP::TextDisabled(T(note.text), note.first.c_str(), note.second.c_str());
			}
			// what an install lacks, said where a player looks for the reason nothing shows
			const auto missing = Missing();
			if (missing.designs > 0) {
				ImGuiMCP::TextColored(MenuStyle::kBad, T("%u of %u clash effects are not installed: install Crossfire again with its meshes."), missing.designs, missing.ofDesigns);
			}
			if (missing.fear && c.struggle.intimidate) {
				ImGuiMCP::TextDisabled("%s", T("No fear spell was found in this game, so a kill in a struggle frightens nobody.", Translation::Shown::kText));
			}
			if (missing.names) {
				ImGuiMCP::TextColored(MenuStyle::kBad, "%s", T("powerofthree's Tweaks (required) is missing or does not keep editor IDs, so some spells take their element's plain effect.", Translation::Shown::kText));
			}
			ImGuiMCP::TextDisabled("%s", T("Every number (sizes, strengths, burst limits, experience) is in Crossfire - Advanced Settings.ini.", Translation::Shown::kText));
		}

		void DrawClashes()
		{
			const MenuStyle::Page page;
			const Layout          layout;
			Edit                  e;
			auto&                 c = e.cfg;

			ModOffNote();
			Off(!ModOn());
			Check(e, "Clashes", c.enabled, "Spells and arrows that meet in the air clash. Off: nothing here happens at all.");
			On();
			Off(!c.enabled || !ModOn());

			WhoClashes(e, layout);
			AutoLock(e, layout);
			Bursts(e, layout);
			On();
			Reactions(c);
			Session(e);
		}

		void DrawStruggles()
		{
			const MenuStyle::Page page;
			const Layout          layout;
			Edit                  e;
			auto&                 s = e.cfg.struggle;

			ModOffNote();
			Off(!ModOn());
			Check(e, "Spell struggles", s.enabled,
				"Sprays, held beams and breath that meet head on lock together and push; the stronger caster gains ground.");
			On();
			Off(!s.enabled || !ModOn());

			Heading(Icon::kHand, "What locks");
			Check(e, "Sprays", s.sprays, "Flames, Frostbite and other sprays.");
			ImGuiMCP::SameLine(layout.column * 0.5f);
			Check(e, "Beams", s.beams, "Sparks, Lightning Storm and other held beams. A one-shot bolt never locks.");
			layout.Beside();
			Check(e, "Breath", s.breath, "Fire and Frost Breath, the player's or a dragon's.");
			Check(e, "Fire and frost lock too", s.opposites, "Fire and frost lock and push like any other pair.");
			layout.Beside();
			Check(e, "Between others", s.betweenOthers, "Two other casters can lock too.");

			Heading(Icon::kStar, "Who wins");
			Check(e, "Higher magic skill always wins", s.skillAlwaysWins,
				"When both cast from a school of magic, the higher skill always pushes through; the rest only changes how fast.");
			layout.Beside();
			Check(e, "Rallies", s.rally, "A side pushed far back rallies once, for a moment.");
			Check(e, "Surge Breakpoint", s.breakpoint,
				"Surge released while locked shoves the meeting point toward the foe, harder on the pulse.");

			Heading(Icon::kEye, "The struggle bar");
			Check(e, "Struggle bar", s.bar, "During a lock, a bar shows who is pushing, with the Surge bar as a ring at the player's end.");
			layout.Beside();
			if (const KeyId id("Preview the bar"); ImGuiMCP::Button(Fixed("Preview the bar").c_str())) {
				(void)RequestBarPreview();  // the menu's own button: the menu draws, so the HUD element is there
			}
			Tip("Plays a few seconds of the bar: a lock, the Surge filling, then released on the pulse.");
			{
				int         pct = static_cast<int>(std::lround(std::clamp(s.barScale, 0.5f, 2.0f) * 100.0f));
				const KeyId id("Bar size");
				const bool  moved = ImGuiMCP::SliderInt(Fixed("Bar size").c_str(), &pct, 50, 200, "%d%%");
				if (moved) {
					s.barScale = static_cast<float>(pct) / 100.0f;
				}
				e.Dragged(moved);
				Tip("The bar grows with the screen by itself; this makes it bigger or smaller.");
			}
			Check(e, "Names over the bar", s.barNames, "Both casters' names over the bar.");
			layout.Beside();
			Check(e, "Skills under the bar", s.barSkills, "Both magic skills under the bar.");

			Heading(Icon::kTarget, "Breakthrough");
			Check(e, "Break the loser's cast", s.breakCast, "The overwhelmed caster's spell breaks for a moment.");
			layout.Beside();
			Check(e, "Stagger the loser", s.stagger, "The overwhelmed caster staggers, with the game's own stagger. Not dragons.");
			Check(e, "Finishers", s.finishers, "A breakthrough that kills throws the body away from the winner. Experimental.");
			layout.Beside();
			Check(e, "Messages", s.messages, "A message when a lock of the player's ends.");

			On();

			Heading(Icon::kEye, "Now");
			const auto v = StruggleNow();
			MenuStyle::Status(v.active, v.active ? T("Locked") : T("Free"));
			if (v.active) {
				ImGuiMCP::Text(T("Locked with %s: %s %d against %d, %.1f s, the lock %s"), v.foe, T(v.school), v.mySkill, v.theirSkill, v.seconds,
					v.balance > 0.02f ? T("moving toward the foe") : (v.balance < -0.02f ? T("moving toward the player") : T("even")));
			} else {
				ImGuiMCP::TextDisabled("%s", T("Not locked with anyone.", Translation::Shown::kText));
			}
			auto& n = Counters();
			ImGuiMCP::TextDisabled(T("This session: %llu struggle(s), %llu broken through, %llu won and %llu lost by the player, %llu gave way, %llu draw(s)"),
				static_cast<unsigned long long>(n.struggles.load()), static_cast<unsigned long long>(n.overwhelms.load()),
				static_cast<unsigned long long>(n.won.load()), static_cast<unsigned long long>(n.lost.load()),
				static_cast<unsigned long long>(n.gaveWay.load()), static_cast<unsigned long long>(n.draws.load()));
			ImGuiMCP::TextDisabled("%s", T("Every number (weights, magicka, rallies, reeling, camera shake) is in Crossfire - Advanced Settings.ini.", Translation::Shown::kText));
		}

		// ---------------------------------------------------------------- the struggle bar (Surge Breakpoint), on the HUD
		// Crossfire's bar in the game's own meter style: each stream in its spell's color from its end, brightest where they meet
		// at the compass's diamond, which pulses on the lock's beat (Core::kKnotBeat); your end carries your Surge bar as a
		// ring in the Heat's color. Your release during the lock flashes there and swells your side. Render thread: it reads
		// only copies (StruggleNow, PlayerView).
		using ImGuiMCP::ImVec2;
		constexpr double  kPreview = 6.0;  // seconds the menu's preview shows
		constexpr float   kPi = std::numbers::pi_v<float>;
		std::atomic<bool> gPreviewAsked{ false };

		struct Shade
		{
			float r{ 1.0f }, g{ 1.0f }, b{ 1.0f };
		};

		// a color at full strength: its brightest part 1, so a dim light color still reads on the bar
		[[nodiscard]] Shade Bright(float a_r, float a_g, float a_b)
		{
			const float top = (std::max)({ a_r, a_g, a_b });
			return top > 0.0f ? Shade{ a_r / top, a_g / top, a_b / top } : Shade{};
		}
		[[nodiscard]] Shade ShadeOf(Core::Rgb a_c) { return Bright(a_c.r, a_c.g, a_c.b); }
		[[nodiscard]] Shade ShadeOf(std::uint32_t a_rgb)
		{
			return { static_cast<float>((a_rgb >> 16) & 0xFF) / 255.0f, static_cast<float>((a_rgb >> 8) & 0xFF) / 255.0f, static_cast<float>(a_rgb & 0xFF) / 255.0f };
		}

		[[nodiscard]] ImGuiMCP::ImU32 Col(Shade a_s, float a_alpha, float a_bright = 1.0f)
		{
			const auto c = [](float v) { return static_cast<ImGuiMCP::ImU32>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); };
			return c(a_s.r * a_bright) | (c(a_s.g * a_bright) << 8) | (c(a_s.b * a_bright) << 16) | (c(a_alpha) << 24);
		}

		[[nodiscard]] float Ease(float a_u) { return 1.0f - std::pow(1.0f - std::clamp(a_u, 0.0f, 1.0f), 3.0f); }

		// a soft glow: rings from wide and faint to small and bright
		void Glow(ImGuiMCP::ImDrawList* a_dl, ImVec2 a_c, float a_r, Shade a_s, float a_alpha)
		{
			for (int i = 0; i < 8; ++i) {
				ImGuiMCP::ImDrawListManager::AddCircleFilled(a_dl, a_c, a_r * (1.0f - static_cast<float>(i) * 0.11f), Col(a_s, a_alpha * (0.05f + static_cast<float>(i) * 0.012f)), 24);
			}
		}

		// a spell's sigil: a ring in its color with its element's mark inside (Crossfire's)
		void Sigil(ImGuiMCP::ImDrawList* a_dl, ImVec2 a_c, float a_r, std::uint8_t a_element, Shade a_s, float a_alpha)
		{
			namespace M = ImGuiMCP::ImDrawListManager;
			const auto  c = Col(a_s, a_alpha);
			const float t = (std::max)(1.0f, a_r * 0.16f);
			const auto  at = [&](float x, float y) { return ImVec2{ a_c.x + x * a_r, a_c.y + y * a_r }; };
			M::AddCircleFilled(a_dl, a_c, a_r, Col({ 0.0f, 0.0f, 0.0f }, 0.62f * a_alpha), 32);
			switch (static_cast<Core::Element>(a_element)) {
			case Core::Element::kFire:  // a flame: a tongue leaning right, a smaller one off its left
				M::AddCircleFilled(a_dl, at(0.0f, 0.24f), a_r * 0.32f, c, 16);
				M::AddTriangleFilled(a_dl, at(-0.32f, 0.2f), at(0.1f, -0.66f), at(0.32f, 0.2f), c);
				M::AddTriangleFilled(a_dl, at(-0.34f, 0.22f), at(-0.36f, -0.28f), at(-0.08f, 0.05f), c);
				break;
			case Core::Element::kFrost:  // a snowflake: three crossed strokes
				for (int i = 0; i < 3; ++i) {
					const float ang = 1.5708f + static_cast<float>(i) * 1.0472f;
					M::AddLine(a_dl, at(std::cos(ang) * 0.6f, -std::sin(ang) * 0.6f), at(-std::cos(ang) * 0.6f, std::sin(ang) * 0.6f), c, t);
				}
				break;
			case Core::Element::kShock:
				{  // a bolt
					const ImVec2 bolt[]{ at(0.15f, -0.62f), at(-0.25f, 0.05f), at(0.08f, 0.05f), at(-0.15f, 0.62f) };
					M::AddPolyline(a_dl, bolt, 4, c, 0, t * 1.2f);
					break;
				}
			case Core::Element::kPoison:  // a drop
				M::AddCircleFilled(a_dl, at(0.0f, 0.2f), a_r * 0.32f, c, 16);
				M::AddTriangleFilled(a_dl, at(-0.3f, 0.12f), at(0.0f, -0.58f), at(0.3f, 0.12f), c);
				break;
			case Core::Element::kForce:  // a ring inside the ring
				M::AddCircle(a_dl, a_c, a_r * 0.45f, c, 24, t);
				M::AddCircleFilled(a_dl, a_c, a_r * 0.15f, c, 12);
				break;
			case Core::Element::kPhysical:  // a blade's point
				M::AddQuadFilled(a_dl, at(0.0f, -0.6f), at(0.22f, 0.0f), at(0.0f, 0.6f), at(-0.22f, 0.0f), c);
				break;
			default:  // anything else: a four-point star
				M::AddQuadFilled(a_dl, at(0.0f, -0.6f), at(0.14f, 0.0f), at(0.0f, 0.6f), at(-0.14f, 0.0f), c);
				M::AddQuadFilled(a_dl, at(-0.6f, 0.0f), at(0.0f, 0.14f), at(0.6f, 0.0f), at(0.0f, -0.14f), c);
				break;
			}
		}

		// a stream from a_from to the knot at a_to: dim at its end, brightest at the knot, streaks riding toward it
		struct Stream
		{
			float from{ 0.0f }, to{ 0.0f }, y{ 0.0f }, half{ 0.0f };  // its end, the knot, its middle line and half its height
			Shade shade;
			float speed{ 0.0f };  // pixels a second its streaks ride at
		};
		void DrawStream(ImGuiMCP::ImDrawList* a_dl, const Stream& a_st, float a_alpha, double a_time)
		{
			const auto [a_from, a_to, a_y, a_half, a_s, a_speed] = a_st;
			namespace M = ImGuiMCP::ImDrawListManager;
			const bool  left = a_from < a_to;
			const float x0 = (std::min)(a_from, a_to), x1 = (std::max)(a_from, a_to);
			const auto  dim = Col(a_s, a_alpha, 0.45f), full = Col(a_s, a_alpha);
			M::AddRectFilledMultiColor(a_dl, ImVec2{ x0, a_y - a_half }, ImVec2{ x1, a_y + a_half }, left ? dim : full, left ? full : dim, left ? full : dim, left ? dim : full);
			const float len = x1 - x0;
			if (len < 2.0f) {
				return;
			}
			const Shade hot{ (std::min)(a_s.r * 1.4f + 0.2f, 1.0f), (std::min)(a_s.g * 1.4f + 0.2f, 1.0f), (std::min)(a_s.b * 1.4f + 0.2f, 1.0f) };
			for (int i = 0; i < 7; ++i) {
				const float u = static_cast<float>(std::fmod(a_time * a_speed / static_cast<double>(len) + i / 7.0, 1.0));
				const float x = left ? x0 + len * u : x1 - len * u;
				const float w = 16.0f, h = a_half - 1.0f;
				const auto  peak = Col(hot, a_alpha * 0.35f * (0.4f + 0.6f * u)), none = Col(hot, 0.0f);
				M::AddRectFilledMultiColor(a_dl, ImVec2{ (std::max)(x - w, x0), a_y - h }, ImVec2{ x, a_y + h }, none, peak, peak, none);
				M::AddRectFilledMultiColor(a_dl, ImVec2{ x, a_y - h }, ImVec2{ (std::min)(x + w, x1), a_y + h }, peak, none, none, peak);
			}
			// a white-hot core toward the knot
			const auto  core = Col({ 1.0f, 0.97f, 0.9f }, a_alpha * 0.6f), clear = Col({ 1.0f, 0.97f, 0.9f }, 0.0f);
			const float mid = left ? x1 - len * 0.35f : x0 + len * 0.35f;
			M::AddRectFilledMultiColor(a_dl, ImVec2{ (std::min)(mid, a_to), a_y - 1.0f }, ImVec2{ (std::max)(mid, a_to), a_y + 1.0f }, left ? clear : core,
				left ? core : clear, left ? core : clear, left ? clear : core);
		}

		// when the clash pass last ran (steady clock, ms): it runs from the player's update, which stops while anything pauses
		// the game - so the struggle bar, drawn on the render thread, learns of a pause without reading the game's UI
		std::atomic<std::int64_t> gLastPass{ 0 };

		[[nodiscard]] std::int64_t NowMs() noexcept
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		[[nodiscard]] bool GamePaused() noexcept
		{
			return NowMs() - gLastPass.load(std::memory_order_relaxed) > 250;
		}

		// the HUD switched off by the player (the console's tm, a mod's hotkey): the bar is part of it
		[[nodiscard]] bool HudHidden()
		{
			const auto* ui = RE::UI::GetSingleton();
			return ui && !ui->IsShowingMenus();
		}

		// the menu's sample, a_t seconds in: a Flames against Frostbite lock, the Surge filling, released on the pulse at 2.4 s
		void Sample(StruggleView& v, Plugin::MeterView& me, float t)
		{
			const float release = 2.0f * Core::kKnotBeat;
			v.active = true;
			v.bar = true;
			v.seconds = t;
			v.mine = static_cast<std::uint8_t>(Core::Element::kFire);
			v.theirs = static_cast<std::uint8_t>(Core::Element::kFrost);
			v.myColor = { 255, 133, 36 };
			v.theirColor = { 115, 194, 255 };
			v.balance = 0.04f * std::sin(t * 1.7f) + (t >= release ? 0.4f * Ease((t - release) / 0.35f) : 0.0f);
			v.shoveAge = t >= release ? release : -1.0f;
			v.shoveOnBeat = true;
			v.mySkill = 82;
			v.theirSkill = 64;
			std::snprintf(v.school, sizeof(v.school), "%s", "Destruction");
			std::snprintf(v.theirSchool, sizeof(v.theirSchool), "%s", "Destruction");
			std::snprintf(v.foe, sizeof(v.foe), "%s", T("Bandit Mage", Translation::Shown::kText));
			std::snprintf(v.me, sizeof(v.me), "%s", T("Dragonborn", Translation::Shown::kText));
			me.charge = t < release ? 25.0f + 75.0f * t / release : (std::max)(100.0f - (t - release) * 100.0f / 6.0f, 0.0f);
			me.state = t < release ? Heat::Meter::State::kBuilding : Heat::Meter::State::kSurge;
			me.ready = t >= release - 0.4f && t < release;
			me.stage = Heat::Stage::kHot;
		}

		// where HUD NG has the bar: it is told where the bar stands by our own settings (a_own: how much bigger than on a 1080 line screen)
		[[nodiscard]] HudPlace::Moved PlacedByHud(HudPlace::Piece& placed, const ImGuiMCP::ImGuiIO* io, ImVec2 middle, float own, bool a_drawn)
		{
			const auto       px = [](float a_scale) { return static_cast<double>(std::isfinite(a_scale) && a_scale > 0.0f ? a_scale : 1.0f); };  // pixels a unit
			const double     sx = px(io->DisplayFramebufferScale.x), sy = px(io->DisplayFramebufferScale.y);
			const double     wide = (440.0 + 2.0 * 50.0) * static_cast<double>(own), tall = 80.0 * static_cast<double>(own);  // the sigils at its ends and the names with it
			HudNGNativeFrame frame{};
			frame.structSize = sizeof(frame);
			frame.intrinsicVisible = a_drawn ? 1u : 0u;
			frame.leftPx = (static_cast<double>(middle.x) - wide * 0.5) * sx;
			frame.topPx = (static_cast<double>(middle.y) - tall * 0.5) * sy;
			frame.widthPx = wide * sx;
			frame.heightPx = tall * sy;
			frame.anchorXpx = static_cast<double>(middle.x) * sx;
			frame.anchorYpx = static_cast<double>(middle.y) * sy;
			frame.viewportWidthPx = static_cast<double>(io->DisplaySize.x) * sx;
			frame.viewportHeightPx = static_cast<double>(io->DisplaySize.y) * sy;
			auto moved = placed.Ask(frame);
			moved.x /= static_cast<float>(sx);
			moved.y /= static_cast<float>(sy);
			return moved;
		}

		// one frame of the bar: where it stands, how strong it is drawn, and the lock it shows. Each part is drawn over the ones before it
		class BarPaint
		{
		public:
			BarPaint(ImGuiMCP::ImDrawList* a_dl, const StruggleView& a_v, const Plugin::MeterView& a_me, const HudPlace::Moved& moved, ImVec2 middle, float own, float a_alpha) :
				dl(a_dl), v(a_v), me(a_me), k(own * (std::min)(moved.width, moved.height)), a(a_alpha), half(4.0f * k), yc(middle.y + moved.y)
			{
				const float w = 440.0f * own * moved.width, cx = middle.x + moved.x;
				x0 = cx - w * 0.5f;
				x1 = cx + w * 0.5f;
				split = x0 + w * std::clamp((1.0f + v.balance) * 0.5f, 0.0f, 1.0f);
				since = v.shoveAge >= 0.0f ? v.seconds - v.shoveAge : 1e6f;
				const float beat = std::fmod((std::max)(v.seconds, 0.0f), Core::kKnotBeat) / Core::kKnotBeat;
				pulse = std::exp(-std::pow((std::min)(beat, 1.0f - beat) / 0.08f, 2.0f));
				phase = beat;
			}

			void Draw(const BarLook& look, float a_text) const
			{
				Slot();
				Streams();
				Ends();
				Knot();
				Release();
				YourEnd();
				TheirEnd();
				Words(look, a_text);
			}

		private:
			ImGuiMCP::ImDrawList*    dl;
			const StruggleView&      v;
			const Plugin::MeterView& me;
			const float              k, a, half, yc;  // drawn out in HUD NG the bar grows longer; its height and its round pieces keep their shape (k)
			float                    x0{ 0.0f }, x1{ 0.0f }, split{ 0.0f };
			float                    since{ 0.0f };                 // seconds since the player's release in this lock, a million with none
			float                    phase{ 0.0f }, pulse{ 0.0f };  // where in the lock's beat it is, 0 to 1, and how near the pulse
			const double             now{ ImGuiMCP::GetTime() };
			static constexpr Shade   bone{ 0.86f, 0.82f, 0.73f }, cream{ 0.96f, 0.93f, 0.82f }, black{ 0.0f, 0.0f, 0.0f };

			// the frame: a dark slot between two thin bone lines that fade out toward the ends, as the compass's frame does
			void Slot() const
			{
				namespace M = ImGuiMCP::ImDrawListManager;
				M::AddRectFilled(dl, ImVec2{ x0 - 2.0f, yc - half - 2.0f }, ImVec2{ x1 + 2.0f, yc + half + 2.0f }, Col(black, 0.62f * a), 2.0f, 0);
				for (const float y : { yc - half - 3.0f * k, yc + half + 3.0f * k }) {
					const auto solid = Col(bone, 0.55f * a), none = Col(bone, 0.0f);
					M::AddRectFilledMultiColor(dl, ImVec2{ x0 - 30.0f * k, y - 0.5f }, ImVec2{ x0 + 40.0f * k, y + 0.5f }, none, solid, solid, none);
					M::AddRectFilled(dl, ImVec2{ x0 + 40.0f * k, y - 0.5f }, ImVec2{ x1 - 40.0f * k, y + 0.5f }, solid, 0.0f, 0);
					M::AddRectFilledMultiColor(dl, ImVec2{ x1 - 40.0f * k, y - 0.5f }, ImVec2{ x1 + 30.0f * k, y + 0.5f }, solid, none, none, solid);
				}
			}

			// the two streams; yours swells in your Surge and its magicka runs faster
			void Streams() const
			{
				// the stream swells while the Surge of a release lasts
				const float swell = me.state == Heat::Meter::State::kSurge && since < 1e5f ? Ease(since / 0.25f) : 0.0f;
				DrawStream(dl, { x0, split, yc, half + half * 0.9f * swell, ShadeOf(v.myColor), 70.0f * k * (1.0f + 0.6f * swell) }, a, now);
				DrawStream(dl, { x1, split, yc, half, ShadeOf(v.theirColor), 70.0f * k }, a, now);
			}

			// the ends: a tick and a small outward chevron, as on the health and magicka meters
			void Ends() const
			{
				namespace M = ImGuiMCP::ImDrawListManager;
				for (const auto [x, s] : { std::pair{ x0, 1.0f }, std::pair{ x1, -1.0f } }) {
					M::AddLine(dl, ImVec2{ x, yc - half - 6.0f * k }, ImVec2{ x, yc + half + 6.0f * k }, Col(bone, 0.9f * a), (std::max)(1.0f, k));
					M::AddTriangleFilled(dl, ImVec2{ x - s * 11.0f * k, yc }, ImVec2{ x - s * 3.0f * k, yc - 5.0f * k }, ImVec2{ x - s * 3.0f * k, yc + 5.0f * k }, Col(bone, 0.9f * a));
				}
			}

			// the knot: a glow that breathes on the beat, a ring thrown out at each pulse, the compass's diamond
			void Knot() const
			{
				namespace M = ImGuiMCP::ImDrawListManager;
				Glow(dl, ImVec2{ split, yc }, (24.0f + 8.0f * pulse) * k, cream, a * (0.6f + 0.8f * pulse));
				M::AddCircle(dl, ImVec2{ split, yc }, (8.0f + 26.0f * phase) * k, Col(cream, 0.7f * a * std::pow(1.0f - phase, 1.5f)), 32, 2.0f * k);
				const float r = (7.0f + 1.5f * pulse) * k;
				M::AddQuadFilled(dl, ImVec2{ split, yc - r }, ImVec2{ split + r, yc }, ImVec2{ split, yc + r }, ImVec2{ split - r, yc }, Col(cream, a));
				M::AddQuad(dl, ImVec2{ split, yc - r }, ImVec2{ split + r, yc }, ImVec2{ split, yc + r }, ImVec2{ split - r, yc }, Col({ 0.16f, 0.13f, 0.10f }, a), 1.0f);
			}

			// the release: a flash at the knot (bigger on the beat) and a wave along your stream
			void Release() const
			{
				namespace M = ImGuiMCP::ImDrawListManager;
				if (since < 0.45f) {
					const float f = 1.0f - since / 0.45f;
					Glow(dl, ImVec2{ split, yc }, (30.0f + 40.0f * (1.0f - f)) * k * (v.shoveOnBeat ? 1.3f : 1.0f), { 1.0f, 0.95f, 0.85f }, a * f * (v.shoveOnBeat ? 3.0f : 2.0f));
				}
				if (since < 0.3f) {
					const float wx = x0 + (split - x0) * since / 0.3f;
					const auto  peak = Col({ 1.0f, 0.85f, 0.6f }, 0.9f * a * (1.0f - since / 0.3f)), none = Col({ 1.0f, 0.85f, 0.6f }, 0.0f);
					M::AddRectFilledMultiColor(dl, ImVec2{ wx - 10.0f * k, yc - 10.0f * k }, ImVec2{ wx, yc + 10.0f * k }, none, peak, peak, none);
					M::AddRectFilledMultiColor(dl, ImVec2{ wx, yc - 10.0f * k }, ImVec2{ wx + 10.0f * k, yc + 10.0f * k }, peak, none, none, peak);
				}
			}

			// your end: your spell's sigil inside your Surge bar - a ring filling clockwise from the top in the Heat's color
			void YourEnd() const
			{
				namespace M = ImGuiMCP::ImDrawListManager;
				const ImVec2 ring{ x0 - 34.0f * k, yc };
				Sigil(dl, ring, 12.0f * k, v.mine, ShadeOf(v.myColor), a);
				const Shade heat = ShadeOf(Plugin::HeatColor(me));
				const float charge = std::clamp(me.charge / Heat::kFull, 0.0f, 1.0f);
				M::AddCircle(dl, ring, 16.0f * k, Col({ 0.10f, 0.08f, 0.06f }, 0.8f * a), 40, 4.0f * k);
				if (charge > 0.0f) {
					M::PathClear(dl);
					M::PathArcTo(dl, ring, 16.0f * k, -0.5f * kPi, -0.5f * kPi + 2.0f * kPi * charge, 40);
					M::PathStroke(dl, Col(heat, a), 0, 3.0f * k);
				}
				if (charge >= 0.999f || me.ready) {
					// full: the ring glows and embers circle it
					M::AddCircle(dl, ring, 16.0f * k, Col(heat, a * (0.35f + 0.25f * pulse)), 40, 7.0f * k);
					for (int i = 0; i < 3; ++i) {
						const float  ang = static_cast<float>(now) * 2.4f + static_cast<float>(i) * 2.094f;
						const ImVec2 at{ ring.x + std::sin(ang) * 21.0f * k, ring.y - std::cos(ang) * 21.0f * k };
						Glow(dl, at, 3.0f * k, heat, a * 2.0f);
					}
				}
			}

			// their end: their sigil in a plain bone ring
			void TheirEnd() const
			{
				namespace M = ImGuiMCP::ImDrawListManager;
				const ImVec2 foe{ x1 + 34.0f * k, yc };
				Sigil(dl, foe, 12.0f * k, v.theirs, ShadeOf(v.theirColor), a);
				M::AddCircle(dl, foe, 16.0f * k, Col(bone, 0.7f * a), 40, 1.5f * k);
			}

			// names over the bar and skills under it, each only when asked for: capitals, with a drop shadow
			// a_text: how much bigger than the framework's own text, which has a size of its own for each screen
			void Words(const BarLook& look, float text) const
			{
				using namespace ImGuiMCP;
				namespace M = ImGuiMCP::ImDrawListManager;
				auto*       font = GetFont();
				const float fs = GetFontSize();
				const auto  label = [&](std::string a_text, float a_size, float a_y, bool a_right, Shade a_s) {
					// each name keeps to its own half of the bar, so two long ones never run into each other
					const auto width = [&](const std::string& a_t) { return CalcTextSize(a_t.c_str()).x * a_size / fs; };
					a_text = FitText::Fitted(std::move(a_text), (x1 - x0) * 0.5f - 6.0f * k, width);
					const float tw = width(a_text);
					const float x = a_right ? x1 - tw : x0;
					M::AddText(dl, font, a_size, ImVec2{ x + 1.0f, a_y + 1.0f }, Col(black, 0.8f * a), a_text.c_str());
					M::AddText(dl, font, a_size, ImVec2{ x, a_y }, Col(a_s, a), a_text.c_str());
				};
				if (look.names) {
					const float size = fs * 1.15f * text;
					label(v.me, size, yc - half - 9.0f * k - size, false, { 0.91f, 0.88f, 0.80f });
					label(v.foe, size, yc - half - 9.0f * k - size, true, { 0.91f, 0.88f, 0.80f });
				}
				if (look.skills) {
					const float size = fs * 0.85f * text;
					label(std::format("{} {}", T(v.school), v.mySkill), size, yc + half + 8.0f * k, false, { 0.75f, 0.71f, 0.63f });
					label(std::format("{} {}", T(v.theirSchool), v.theirSkill), size, yc + half + 8.0f * k, true, { 0.75f, 0.71f, 0.63f });
				}
			}
		};

		void DrawBar()
		{
			using namespace ImGuiMCP;
			static float  alpha = 0.0f;
			static double previewFrom = -100.0;
			if (gPreviewAsked.exchange(false)) {
				previewFrom = GetTime();
			}
			// HUD NG is told every frame where the bar stands, drawn or not, and says where the player moved it
			static HudPlace::Piece placed{ "Crossfire", "struggle-bar", "Spell struggle bar" };
			const bool             movable = placed.Found();
			// nothing to draw and nothing to read: no lock of the player's, no preview, the bar faded out
			if (!movable && alpha <= 0.0f && !StruggleLive() && GetTime() - previewFrom >= kPreview) {
				return;
			}
			auto* io = GetIO();
			if (!io || !(io->DisplaySize.x > 0.0f) || !(io->DisplaySize.y > 0.0f)) {
				return;
			}
			// where the bar stands by our own settings. The sizes are a 1080 line screen's; a taller one gets them as much bigger, so the bar
			// is the same share of every screen
			const auto      look = BarNow();
			const float     own = Core::BarSize(look.scale, io->DisplaySize.y);
			const ImVec2    middle{ io->DisplaySize.x * 0.5f, io->DisplaySize.y * std::clamp(look.height, 0.0f, 100.0f) / 100.0f };
			HudPlace::Moved moved;
			if (movable) {
				moved = PlacedByHud(placed, io, middle, own, alpha > 0.0f);
				if (alpha <= 0.0f && !moved.editing && !StruggleLive() && GetTime() - previewFrom >= kPreview) {
					return;
				}
			}
			auto v = StruggleNow();
			auto me = Plugin::PlayerView();
			// HUD NG's editor open: the sample plays again and again, so the bar can be placed
			const double sinceAsked = moved.editing ? std::fmod(GetTime(), kPreview) : GetTime() - previewFrom;
			// asked for, it shows its six seconds even over a live lock (one a pausing menu would hide anyway), then the live view returns
			const bool preview = sinceAsked >= 0.0 && sinceAsked < kPreview;
			if (preview) {
				Sample(v, me, static_cast<float>(sinceAsked));
			}
			// the last lock drawn is kept, with the Surge ring it was drawn with: the bar fades out as it was, not with an empty view
			const bool          live = v.active;
			static StruggleView held;
			static decltype(me) heldMe;
			if (live) {
				held = v;
				heldMe = me;
			} else {
				v = held;
				me = heldMe;
			}
			// out of the way in a pausing menu, unless the menu asked for the preview
			const bool  show = live && v.bar && (preview || (!GamePaused() && !HudHidden()));
			const float dt = std::isfinite(io->DeltaTime) ? std::clamp(io->DeltaTime, 0.0f, 0.25f) : 0.0f;
			alpha = std::clamp(alpha + (show ? dt : -dt) * 4.0f, 0.0f, 1.0f);
			auto* dl = alpha > 0.0f ? GetForegroundDrawList() : nullptr;
			if (!dl) {
				return;
			}
			// the player's own size only goes on the words: the framework's text already has a size for each screen
			const float text = Core::BarSize(look.scale, 1080.0f) * (std::min)(moved.width, moved.height);
			BarPaint(dl, v, me, moved, middle, own, std::clamp(look.opacity, 0.1f, 1.0f) * alpha * moved.opacity).Draw(look, text);
		}

		void __stdcall Render()
		{
			Safe::Guarded("the Clashes page", DrawClashes);
			Unwind();
		}
		void __stdcall RenderStruggles()
		{
			Safe::Guarded("the Spell struggles page", DrawStruggles);
			Unwind();
		}
		void __stdcall RenderBar() { Safe::Guarded("the struggle bar", DrawBar); }
	}

	namespace
	{
		// the bar is drawn only through SKSE Menu Framework's HUD element: without it no preview can show
		std::atomic<bool> gBarDrawn{ false };
	}

	bool RequestBarPreview()
	{
		if (!gBarDrawn.load(std::memory_order_relaxed)) {
			return false;
		}
		gPreviewAsked = true;
		return true;
	}

	void NotePassRan() noexcept { gLastPass.store(NowMs(), std::memory_order_relaxed); }

	void RegisterMenu()
	{
		if (!MenuStyle::FrameworkReady()) {
			return;
		}
		SKSEMenuFramework::AddSectionItem(Translation::MenuName("Clashes"), Render);
		SKSEMenuFramework::AddSectionItem(Translation::MenuName("Spell struggles"), RenderStruggles);
		SKSEMenuFramework::AddHudElement(RenderBar);
		gBarDrawn = true;
	}
}
