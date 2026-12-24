// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The files, Data\SKSE\Plugins\:
//   Crossfire Clash Rules.ini   shipped with the mod: which keywords make which element, what each pair of elements does to each
//                               other, and what never clashes. Never written.
//   Crossfire Clash\*.ini       patches (another mod's spells, say) and a player's own rules, read in alphabetical order
//   Crossfire.ini               [Clashes] and [Struggles]: the clash pages' switches, read and written with the menu's own settings
//                               (Settings.cpp)
//   Crossfire - Advanced Settings.ini and its Custom file: the clashes' numbers, read there too (Plugin::ClashNumbers)
// The parsing is ClashCore.cpp's (tested in tests/); this reads the files, resolves the excluded forms and hands the result to the
// main thread.

#include "ClashShared.h"
#include "Guarded.h"
#include "IniText.h"
#include "Plugin.h"
#include "Po3Tweaks.h"
#include "SettingsFile.h"

#include <cstdint>
#include <mutex>

// a line the menu shows in the reader's language: the translation file is made from these
#define TR_MARK(x) x

namespace Crossfire
{
	namespace
	{
		constexpr const char* kRules = "Data/SKSE/Plugins/Crossfire Clash Rules.ini";
		constexpr const char* kPatches = "Data/SKSE/Plugins/Crossfire Clash";

		Core::Config gLive;  // main thread only
		// gLive.enabled for the other threads
		std::atomic<bool>              gOn{ true };
		std::atomic<bool>              gModOn{ true };      // the whole mod's switch, over all of the clashes' own
		std::atomic<bool>              gGroundOn{ true };   // the clashes on and any of the three ground switches
		std::atomic<bool>              gBoltsLock{ true };  // the clashes on and either auto-lock switch (main.cpp's bolt hook)
		std::unordered_set<RE::FormID> gExcluded;           // main thread only

		std::mutex            gMenuLock;  // guards the four below
		Core::Config          gMenu;      // every setting and rule as last changed or read: the menu's copy, and what the next pass takes
		std::vector<LoadNote> gNotes;
		std::uint64_t         gMenuGen{ 1 };   // counts the changes to gMenu
		std::uint64_t         gRulesGen{ 1 };  // ... at the last read of the rules
		std::atomic<bool>     gLoaded{ false };
		// main thread: which of them gLive holds
		std::uint64_t gLiveGen{ 0 };
		std::uint64_t gLiveRules{ 0 };

		// main thread: gLive's switches published for the other threads' hooks, from wherever gLive is taken
		void Publish()
		{
			gOn.store(gLive.enabled, std::memory_order_relaxed);
			gGroundOn.store(gLive.enabled && (gLive.groundBursts || gLive.groundSurfaces || gLive.groundSurge), std::memory_order_relaxed);
			gBoltsLock.store(gLive.enabled && (gLive.lockYours || gLive.lockOthers), std::memory_order_relaxed);
		}

		// a file of rules over a_config. One that is there and could not be read whole (a lock, a cut-short file) is said in the log and
		// the notes, never taken for no file
		void ParseRules(const std::filesystem::path& a_path, Core::Config& a_config, std::vector<LoadNote>& a_notes)
		{
			const auto file = SettingsFile::Whole(a_path);
			const auto name = Core::PathText(a_path.filename());
			if (file.state == SettingsFile::State::kUnreadable) {
				SKSE::log::warn("{} is there but {}: it is not read this session", name, file.why);
				a_notes.push_back({ TR_MARK("%s is there but could not be read. Fix or delete it, then reload the files."), name, {} });
				return;
			}
			if (file.state == SettingsFile::State::kAbsent) {
				return;
			}
			// a damaged file's rules are read, as Crossfire.ini's values are
			if (file.Damaged()) {
				SKSE::log::warn("{} is there but {}: its rules are read", name, file.why);
				a_notes.push_back({ TR_MARK("%s has letters that are no UTF-8. Its rules are in use; save it again as UTF-8."), name, {} });
			}
			std::vector<std::string> warnings;
			Core::ParseRules(file.text, a_config, warnings);
			a_notes.push_back({ warnings.empty() ? TR_MARK("Read %s.") : TR_MARK("Read %s, but not these lines:"), name, {} });
			for (const auto& w : warnings) {
				SKSE::log::warn("{}: {}", name, w);
				a_notes.push_back({ "    %s", w, {} });
			}
		}

		// the patches folder, in a stable, case-blind order. Each entry is looked at with an error code of its own: one the walk
		// shares would end it at the first file that cannot be looked at, and every patch after it would go unread
		[[nodiscard]] std::vector<std::filesystem::path> Patches(std::vector<LoadNote>& a_notes)
		{
			std::vector<std::filesystem::path> out;
			std::error_code                    ec;
			if (!std::filesystem::is_directory(kPatches, ec)) {
				// no folder is no patches; one that is there but cannot be looked at is said, never taken for none
				if (ec && ec != std::errc::no_such_file_or_directory) {
					SKSE::log::warn("the Crossfire Clash folder could not be looked at ({}): its patches are not read this session", ec.message());
					a_notes.push_back({ TR_MARK("The Crossfire Clash folder could not be opened, so its files are not in use."), {}, {} });
				}
				return out;
			}
			for (std::filesystem::directory_iterator it(kPatches, ec), end; !ec && it != end; it.increment(ec)) {
				if (!IniText::SameText(Core::PathText(it->path().extension()), ".ini")) {
					continue;
				}
				std::error_code entry;
				if (it->is_regular_file(entry)) {
					out.push_back(it->path());
				} else if (entry) {
					const auto name = Core::PathText(it->path().filename());
					SKSE::log::warn("{} could not be looked at ({}): it is not read this session", name, entry.message());
					a_notes.push_back({ TR_MARK("%s is there but could not be read. Fix or delete it, then reload the files."), name, {} });
				}
			}
			if (ec) {
				SKSE::log::warn("the Crossfire Clash folder could not be read to its end ({}): the patches after that point are not read", ec.message());
				a_notes.push_back({ TR_MARK("The Crossfire Clash folder could not be read to its end, so some of its files are not in use."), {}, {} });
			}
			const auto lower = [](const std::filesystem::path& a_p) {
				auto s = Core::PathText(a_p.filename());
				std::ranges::transform(s, s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				return s;
			};
			std::ranges::sort(out, {}, lower);
			return out;
		}

		// the forms a_config excludes, as a set the caller publishes (Take: only once the reload is taken)
		std::unordered_set<RE::FormID> ResolveExclusions(const Core::Config& a_config, std::vector<LoadNote>& a_notes)
		{
			std::unordered_set<RE::FormID> excluded;
			for (const auto& ref : a_config.exclude) {
				const auto* form = ref.file.empty() ? RE::TESForm::LookupByEditorID(ref.editorID) : RE::TESForm::LookupByID(Po3Tweaks::FormIn(ref.file, ref.id));
				if (form) {
					excluded.insert(form->GetFormID());
				} else {
					// the mod it names is not installed, or powerofthree's Tweaks (required) is not there to keep the editor ID: not an error
					const auto what = ref.file.empty() ? ref.editorID : std::format("0x{:06X}~{}", ref.id, ref.file);
					SKSE::log::info("exclude: {} not found", what);
					a_notes.push_back({ TR_MARK("Excluded but not in this game: %s."), what, {} });
				}
			}
			return excluded;
		}

		// the rules file and every patch, on the calling thread (no game call)
		struct Rules
		{
			Core::Config          config;
			std::vector<LoadNote> notes;
		};
		[[nodiscard]] Rules ReadRules()
		{
			Rules out;
			ParseRules(kRules, out.config, out.notes);
			for (const auto& patch : Patches(out.notes)) {
				ParseRules(patch, out.config, out.notes);
			}
			if (out.notes.empty()) {
				out.notes.push_back({ TR_MARK("No rules file was found, so the built-in rules are in use."), {}, {} });
			}
			return out;
		}

		void TakeRules(Core::Config& a_to, const Core::Config& a_from)
		{
			a_to.keywords = a_from.keywords;
			a_to.reactions = a_from.reactions;
			a_to.exclude = a_from.exclude;
		}

		// main thread: gMenu as it stands goes live. There is one place the changes stand (gMenu), so a change and a reload never compete:
		// whichever comes first, both are in it
		void Take()
		{
			Core::Config  now;
			std::uint64_t gen = 0, rulesGen = 0;
			{
				std::scoped_lock lock(gMenuLock);
				if (gLiveGen == gMenuGen) {
					return;
				}
				now = gMenu;
				gen = gMenuGen;
				rulesGen = gRulesGen;
			}
			const bool rules = gLiveRules != rulesGen;
			if (rules) {
				std::vector<LoadNote> notes;
				gExcluded = ResolveExclusions(now, notes);
				std::scoped_lock lock(gMenuLock);
				gNotes.insert(gNotes.end(), notes.begin(), notes.end());
			}
			const bool wasOn = std::exchange(gLive, std::move(now)).enabled;
			// only now: a take that broke off above is tried again at the next change
			gLiveGen = gen;
			gLiveRules = rulesGen;
			Publish();
			ClearInfo();  // a breath shout's spray is priced from ShoutStrength when first seen, and a rule may name any spell
			if (wasOn != gLive.enabled) {
				SKSE::log::info("the clashes turned {}", gLive.enabled ? "on" : "off");
			}
			if (rules) {
				std::size_t keywords = 0;
				for (const auto& list : gLive.keywords) {
					keywords += list.size();
				}
				SKSE::log::info(
					"clashes: {}, who {}, overpower x{}, radius x{} +{}, explosions {}, {} keyword(s), {} exclusion(s) ({} found), "
					"struggles {}, skill x{}, push {} s",
					gLive.enabled ? "on" : "off", gLive.who, gLive.overpowerRatio, gLive.radiusScale, gLive.radiusBonus,
					gLive.explosions ? (gLive.safeExplosionsOnly ? "safe only" : "all") : "off", keywords, gLive.exclude.size(), gExcluded.size(),
					gLive.struggle.enabled ? "on" : "off", gLive.struggle.skillWeight, gLive.struggle.pushTime);
			}
		}

		// any thread: the next pass takes gMenu. One waiting at a time: a slider dragged while the game is paused (no pass runs then) leaves
		// one behind, never one a frame
		void AskTake()
		{
			static std::atomic<bool> asked{ false };
			if (asked.exchange(true)) {
				return;
			}
			struct Undo
			{
				bool armed{ true };
				~Undo()
				{
					if (armed) {
						asked = false;  // not handed over (no memory): the next change asks again
					}
				}
			} undo;
			NextPass([] {
				asked = false;  // before the read: a change made from here on asks for a pass of its own
				Safe::Guarded("the clash settings taken", [] { Take(); });
			});
			undo.armed = false;
		}
	}

	void LoadSettings()
	{
		auto       rules = ReadRules();
		const auto text = Plugin::MenuFileText();
		{
			std::scoped_lock lock(gMenuLock);
			gMenu = {};
			TakeRules(gMenu, rules.config);
			Core::SetNumbers(gMenu, Plugin::ClashNumbers());
			std::vector<std::string> problems;
			(void)Core::ReadMenu(text, gMenu, problems);
			for (const auto& p : problems) {
				SKSE::log::warn("settings: Crossfire.ini: {}", p);
			}
			gNotes = std::move(rules.notes);
			gRulesGen = ++gMenuGen;
		}
		gLoaded = true;
		Take();
		if (Plugin::MenuFileMissing()) {
			Plugin::SaveSettings();  // made at the first start, so it is there to edit without the menu too
		}
	}

	const Core::Config& Live() { return gLive; }

	void ModSwitched(bool a_on) noexcept
	{
		if (gModOn.exchange(a_on, std::memory_order_relaxed) != a_on) {
			Wake();  // off: the pass lets everything go, once; on: it looks at what flies
		}
	}

	bool ModOn() noexcept { return gModOn.load(std::memory_order_relaxed); }
	bool ClashesOn() noexcept { return gOn.load(std::memory_order_relaxed) && ModOn(); }
	bool GroundOn() noexcept { return gGroundOn.load(std::memory_order_relaxed) && ModOn(); }
	bool BoltsLock() noexcept { return gBoltsLock.load(std::memory_order_relaxed) && ModOn(); }

	Core::Config MenuCopy()
	{
		std::scoped_lock lock(gMenuLock);
		return gMenu;
	}

	BarLook BarNow()
	{
		std::scoped_lock lock(gMenuLock);
		const auto&      s = gMenu.struggle;
		return { s.barHeight, s.barScale, s.barOpacity, s.barNames, s.barSkills };
	}

	bool SettingsLoaded() noexcept { return gLoaded.load(); }

	std::array<bool, 6> VisualsNow()
	{
		// the six switches only: the whole Config holds the keyword lists, copied on the heap
		std::scoped_lock lock(gMenuLock);
		return { gMenu.designs, gMenu.clashLight > 0.0f, gMenu.particleLights, gMenu.groundBursts, gMenu.groundSurfaces,
			gMenu.groundSurge };
	}

	void SetVisuals(const std::array<bool, 6>& a_on)
	{
		{
			std::scoped_lock lock(gMenuLock);
			// the player's own percent comes back when the preset turns the light on again, after a restart too (saved)
			if (gMenu.clashLight > 0.0f) {
				gMenu.clashLightPreferred = gMenu.clashLight;
			}
			gMenu.designs = a_on[0];
			gMenu.clashLight = a_on[1] ? (gMenu.clashLightPreferred > 0.0f ? gMenu.clashLightPreferred : 100.0f) : 0.0f;
			gMenu.particleLights = a_on[2];
			gMenu.groundBursts = a_on[3];
			gMenu.groundSurfaces = a_on[4];
			gMenu.groundSurge = a_on[5];
			++gMenuGen;
		}
		AskTake();
	}

	std::vector<LoadNote> LoadNotes()
	{
		std::scoped_lock lock(gMenuLock);
		return gNotes;
	}

	void Submit(const Core::Config& a_edited, const Core::Config& a_before, bool a_save)
	{
		{
			std::scoped_lock lock(gMenuLock);
			Core::TakeMenu(gMenu, a_edited, a_before);
			++gMenuGen;
		}
		AskTake();
		if (a_save) {
			Plugin::SaveSettings();
		}
	}

	bool ReloadFiles()
	{
		static std::mutex one;  // the menu's button and DevBench's: an older read never goes over a newer one
		std::scoped_lock  reading(one);
		const bool        numbers = Plugin::ReloadAdvanced();  // false: a file could not be read whole, and the numbers in use stay
		auto              rules = ReadRules();
		{
			std::scoped_lock lock(gMenuLock);
			TakeRules(gMenu, rules.config);
			if (numbers) {
				Core::SetNumbers(gMenu, Plugin::ClashNumbers());
			}
			gNotes = std::move(rules.notes);
			gRulesGen = ++gMenuGen;
		}
		AskTake();
		SKSE::log::info("the rules{} read again", numbers ? " and the numbers" : "");
		return numbers;
	}

	bool Excluded(const RE::TESForm* a_form) { return a_form && !gExcluded.empty() && gExcluded.contains(a_form->GetFormID()); }
}
