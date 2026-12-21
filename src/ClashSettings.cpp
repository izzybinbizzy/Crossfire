// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The files, Data\SKSE\Plugins\:
//   Crossfire Clash Rules.ini   shipped with the mod: which keywords make which element, what each pair of
//                                      elements does to each other, and what never clashes. Hand-edited; never written.
//   Crossfire Clash\*.ini       patches (another mod's spells, say), read in alphabetical order, same sections
//   Crossfire Clashes.ini       the settings, written by the menu (Core::WriteSettings); may also hold rules
// Parsing is Core::ParseIni (ClashCore.cpp, tested in tests/); this reads the files, resolves the excluded forms and hands
// the result to the main thread.

#include "ClashShared.h"
#include "Guarded.h"
#include "IniText.h"
#include "Plugin.h"
#include "SettingsFile.h"

#include <cstdint>
#include <mutex>
#include <optional>
#include <sstream>

namespace Crossfire
{
	namespace
	{
		constexpr const char* kDir = "Data/SKSE/Plugins/";
		constexpr const char* kRules = "Data/SKSE/Plugins/Crossfire Clash Rules.ini";
		constexpr const char* kPatches = "Data/SKSE/Plugins/Crossfire Clash";
		constexpr const char* kSettings = "Data/SKSE/Plugins/Crossfire Clashes.ini";

		Core::Config gLive;  // main thread only
		// gLive.enabled for the other threads
		std::atomic<bool>              gOn{ true };
		std::atomic<bool>              gGroundOn{ true };   // the clashes on and any of the three ground switches
		std::atomic<bool>              gBoltsLock{ true };  // the clashes on and either auto-lock switch (main.cpp's bolt hook)
		std::unordered_set<RE::FormID> gExcluded;           // main thread only
		// Crossfire Clashes.ini was there at the last load and could not be read whole: no save writes over it
		std::atomic<bool> gSettingsUnread{ false };

		std::mutex               gMenuLock;  // guards the three below
		Core::Config             gMenu;
		std::vector<std::string> gNotes;
		std::uint64_t            gMenuGen{ 0 };    // counts the changes to gMenu, so a copy can tell it went stale
		std::uint64_t            gMenuEdits{ 0 };  // counts only the menu's own edits (gMenuLock): a reload is dropped for these alone
		std::uint64_t            gReadSeq{ 0 };    // numbers each read of the files (gMenuLock), so an older read never replaces a newer one
		std::uint64_t            gTakenSeq{ 0 };   // the newest read taken (gMenuLock)
		// main thread: the menu change gLive last took - a change handed over later but made earlier never goes over a newer one
		std::uint64_t gLiveGen{ 0 };

		// main thread: gLive's switches published for the other threads' hooks, from wherever gLive is taken
		void Publish()
		{
			gOn.store(gLive.enabled, std::memory_order_relaxed);
			gGroundOn.store(gLive.enabled && (gLive.groundBursts || gLive.groundSurfaces || gLive.groundSurge), std::memory_order_relaxed);
			gBoltsLock.store(gLive.enabled && (gLive.lockYours || gLive.lockOthers), std::memory_order_relaxed);
		}

		// false: the file is there and could not be read whole (a lock, a cut-short file), or only with a few letters lost - said
		// in the log and the notes, never taken for no file and never written over (the plugin framework, section 3)
		[[nodiscard]] bool ParseFile(const std::filesystem::path& a_path, Core::Config& a_config, std::vector<std::string>& a_notes)
		{
			const auto file = SettingsFile::Whole(a_path);
			const auto name = Core::PathText(a_path.filename());
			if (file.state == SettingsFile::State::kUnreadable) {
				SKSE::log::warn("{} is there but {}: it is not read this session", name, file.why);
				a_notes.push_back(std::format("{} is there but {}: not read - fix or delete it, then Reload the files", name, file.why));
				return false;
			}
			if (file.state == SettingsFile::State::kAbsent) {
				return true;
			}
			// a damaged file's values are still the player's: read them, as Crossfire.ini's are
			if (file.Damaged()) {
				SKSE::log::warn("{} is there but {}: its values are read, and it is not written over this session", name, file.why);
				a_notes.push_back(std::format("{} is there but {}: read, not written over - fix it, then Reload the files", name, file.why));
			}
			std::vector<std::string> warnings;
			Core::ParseIni(file.text, a_config, warnings);
			std::string note = "read " + name;
			if (!warnings.empty()) {
				note += std::format(" ({} warning(s))", warnings.size());
			}
			a_notes.push_back(std::move(note));
			for (const auto& w : warnings) {
				SKSE::log::warn("{}: {}", name, w);
				a_notes.push_back(std::format("  {}, {}", name, w));
			}
			return !file.Damaged();
		}

		// the patches folder, in a stable, case-blind order. Each entry is looked at with an error code of its own: one the walk
		// shares would end it at the first file that cannot be looked at, and every patch after it would go unread
		[[nodiscard]] std::vector<std::filesystem::path> Patches(std::vector<std::string>& a_notes)
		{
			std::vector<std::filesystem::path> out;
			std::error_code                    ec;
			if (!std::filesystem::is_directory(kPatches, ec)) {
				// no folder is no patches; one that is there but cannot be looked at is said, never taken for none
				if (ec && ec != std::errc::no_such_file_or_directory) {
					SKSE::log::warn("the Crossfire Clash folder could not be looked at ({}): its patches are not read this session", ec.message());
					a_notes.push_back("the Crossfire Clash folder could not be looked at: its patches are not read - check it, then Reload the files");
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
					a_notes.push_back(std::format("{} could not be looked at: not read - check the file, then Reload the files", name));
				}
			}
			if (ec) {
				SKSE::log::warn("the Crossfire Clash folder could not be read to its end ({}): the patches after that point are not read", ec.message());
				a_notes.push_back("the Crossfire Clash folder could not be read to its end: some patches are not read - check it, then Reload the files");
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
		std::unordered_set<RE::FormID> ResolveExclusions(const Core::Config& a_config, std::vector<std::string>& a_notes)
		{
			std::unordered_set<RE::FormID> excluded;
			auto*                          data = RE::TESDataHandler::GetSingleton();
			for (const auto& ref : a_config.exclude) {
				RE::TESForm* form = nullptr;
				if (!ref.file.empty()) {
					// a light plugin's records are numbered within 0xFFF: the game adds the file's own index above that
					const auto* file = data ? data->LookupModByName(ref.file) : nullptr;
					const bool  light = file && file->IsLight() && file->compileIndex == 0xFE;
					form = data ? data->LookupForm(ref.id & (light ? 0xFFFu : 0xFFFFFFu), ref.file) : nullptr;
				} else {
					form = RE::TESForm::LookupByEditorID(ref.editorID);
				}
				if (form) {
					excluded.insert(form->GetFormID());
				} else {
					// the mod it names is not installed, or the editor ID is not kept in memory (most are not without
					// powerofthree's Tweaks): not an error
					const auto what = ref.file.empty() ? ref.editorID : std::format("{}|0x{:06X}", ref.file, ref.id);
					SKSE::log::info("exclude: {} not found", what);
					a_notes.push_back("  exclude: " + what + " not found");
				}
			}
			return excluded;
		}

		// copy what the menu can change, keep the rules
		void TakeSettings(Core::Config& a_to, const Core::Config& a_from)
		{
			auto keywords = std::move(a_to.keywords);
			auto reactions = a_to.reactions;
			auto exclude = std::move(a_to.exclude);
			a_to = a_from;
			a_to.keywords = std::move(keywords);
			a_to.reactions = reactions;
			a_to.exclude = std::move(exclude);
		}

		// the rule sections a player may keep in the settings file too ([Elements], [Reactions], [Exclude], read by
		// LoadSettings): the menu's writer writes only its own sections, so a save carries these over as they were
		[[nodiscard]] std::string RuleSections(const std::string& a_text)
		{
			using IniText::SameText;
			// a line may end in CR alone (an old Mac editor): it ends a line here as it does for the loader
			std::string text;
			text.reserve(a_text.size());
			for (std::size_t i = 0; i < a_text.size(); ++i) {
				if (a_text[i] != '\r') {
					text += a_text[i];
				} else if (i + 1 >= a_text.size() || a_text[i + 1] != '\n') {
					text += '\n';
				}
			}
			std::istringstream in(text);
			std::string        out;
			std::string        line;
			bool               keep = false;
			bool               first = true;
			while (std::getline(in, line)) {
				// a hand-saved file may start with a UTF-8 byte order mark: the header behind it is still a header
				if (std::exchange(first, false) && line.starts_with("\xEF\xBB\xBF")) {
					line.erase(0, 3);
				}
				const auto start = line.find_first_not_of(" \t");
				if (start != std::string::npos && line[start] == '[') {
					const auto        end = line.find(']', start);
					const std::string name = line.substr(start + 1, end == std::string::npos ? std::string::npos : end - start - 1);
					// trimmed as the loader trims it: "[ Reactions ]" is the Reactions section there, and so it stays here
					const auto trimmed = IniText::Trim(name);
					keep = SameText(trimmed, "Elements") || SameText(trimmed, "Reactions") || SameText(trimmed, "Exclude");
				}
				if (keep) {
					out += line;
					out += '\n';
				}
			}
			return out;
		}

		std::atomic<bool> gSaveFailed{ false };  // the last save failed and none has worked since (ClashSaveFailed)
		// gMenuLock: counts the saves begun (each saving change bumps it as it is taken, under gSaving), so a reload read before one -
		// written since or still writing - is not taken
		std::uint64_t gSavedRev{ 0 };

		// true when the file was written
		bool Save(const Core::Config& a_config)
		{
			// the menu's thread and DevBench's may both save: one at a time, never on the main thread
			static std::mutex saving;
			std::scoped_lock  lock(saving);
			if (gSettingsUnread.load(std::memory_order_relaxed)) {
				// a refused save is a failed one for the menus' warning too
				gSaveFailed.store(true, std::memory_order_relaxed);
				static std::atomic<bool> told{ false };
				if (!told.exchange(true)) {
					SKSE::log::warn("clash settings not saved: {} could not be read whole at the last load, so it is left as it is", kSettings);
				}
				return false;
			}
			const std::filesystem::path path(kSettings);
			// read again now: the player may have edited its rule sections since the load
			const auto file = SettingsFile::Whole(path);
			// the clash pages show the notes: a failed save is said there once, beside its log line
			const auto noteFailed = [] {
				constexpr std::string_view kNote = "Crossfire Clashes.ini could not be saved; Crossfire.log says why";
				std::scoped_lock           notes(gMenuLock);
				if (std::ranges::find(gNotes, kNote) == gNotes.end()) {
					gNotes.emplace_back(kNote);
				}
			};
			if (file.Unreadable()) {
				SKSE::log::warn("clash settings not saved: {} is there but {}", kSettings, file.why);
				noteFailed();
				gSaveFailed = true;
				return false;
			}
			const std::string rules = RuleSections(file.text);
			if (!Plugin::WriteWhole(path, Core::WriteSettings(a_config) + (rules.empty() ? std::string() : '\n' + rules), std::ios::binary)) {
				noteFailed();
				gSaveFailed = true;
				return false;
			}
			gSaveFailed = false;
			// a save that worked takes the note of an earlier failed one off the clash pages (the last load's notes stay)
			{
				constexpr std::string_view kNote = "Crossfire Clashes.ini could not be saved; Crossfire.log says why";
				std::scoped_lock           notes(gMenuLock);
				std::erase(gNotes, kNote);
			}
			return true;
		}

		// what the files hold, read on the calling thread (no game call): the main thread takes it with Take
		struct Loaded
		{
			Core::Config             config;
			std::vector<std::string> notes;
			bool                     settingsUnread{ false };
		};

		[[nodiscard]] Loaded ReadAll()
		{
			Loaded out;
			(void)ParseFile(kRules, out.config, out.notes);
			for (const auto& patch : Patches(out.notes)) {
				(void)ParseFile(patch, out.config, out.notes);
			}
			out.settingsUnread = !ParseFile(kSettings, out.config, out.notes);
			if (out.settingsUnread) {
				out.notes.push_back("  the menu's changes are not saved over it this session");
			}
			if (out.notes.empty()) {
				out.notes.push_back(std::string("no settings files found in ") + kDir + "; the defaults apply");
			}
			return out;
		}

		// main thread: the exclusions resolved, the menu's copy and the live copy taken. a_expect: the menu edits counted when the files
		// were read - a menu edit made since wins, and nothing is taken (false); an earlier reload's take does not count
		bool Take(Loaded a_loaded, std::optional<std::uint64_t> a_expect, std::uint64_t a_seq, std::optional<std::uint64_t> a_savedAt = std::nullopt)
		{
			auto& config = a_loaded.config;
			auto& notes = a_loaded.notes;
			auto  excluded = ResolveExclusions(config, notes);
			{
				std::scoped_lock lock(gMenuLock);
				if (a_expect && gMenuEdits != *a_expect) {
					return false;
				}
				// a save begun after the files were read (written since, or still writing) holds what the menu holds now: the older read
				// would put it back
				if (a_savedAt && gSavedRev != *a_savedAt) {
					return false;
				}
				// two reloads may be handed over out of the order their files were read in: the older read is dropped
				if (a_seq < gTakenSeq) {
					return false;
				}
				gTakenSeq = a_seq;
				gMenu = config;
				gNotes = std::move(notes);
				gLiveGen = ++gMenuGen;
			}
			gExcluded = std::move(excluded);
			gSettingsUnread.store(a_loaded.settingsUnread, std::memory_order_relaxed);
			gLive = config;
			Publish();
			ClearInfo();
			std::size_t keywords = 0;
			for (const auto& list : config.keywords) {
				keywords += list.size();
			}
			SKSE::log::info(
				"settings: {}, who {}, overpower x{}, radius x{} +{}, explosions {}, {} keyword(s), {} exclusion(s) ({} found), "
				"struggles {}, skill x{}, push {} s",
				config.enabled ? "on" : "off", config.who, config.overpowerRatio, config.radiusScale, config.radiusBonus,
				config.explosions ? (config.safeExplosionsOnly ? "safe only" : "all") : "off", keywords, config.exclude.size(), gExcluded.size(),
				config.struggle.enabled ? "on" : "off", config.struggle.skillWeight, config.struggle.pushTime);
			return true;
		}
	}

	void LoadSettings()
	{
		std::uint64_t seq = 0;
		{
			std::scoped_lock lock(gMenuLock);
			seq = ++gReadSeq;
		}
		(void)Take(ReadAll(), std::nullopt, seq);
	}

	const Core::Config& Live() { return gLive; }

	bool ClashesOn() noexcept { return gOn.load(std::memory_order_relaxed); }
	bool GroundOn() noexcept { return gGroundOn.load(std::memory_order_relaxed); }
	bool BoltsLock() noexcept { return gBoltsLock.load(std::memory_order_relaxed); }

	Core::Config MenuCopy()
	{
		std::scoped_lock lock(gMenuLock);
		return gMenu;
	}

	Core::Config MenuCopy(std::uint64_t& a_gen)
	{
		std::scoped_lock lock(gMenuLock);
		a_gen = gMenuGen;
		return gMenu;
	}

	namespace
	{
		// a saving change is accepted and written under this, and a reload reads under it: a reload never pairs a new generation with
		// a file that change has not reached yet
		std::mutex gSaving;

		// the menu's newest change waiting for the next pass: one place, so a slider dragged while the game is paused (no pass runs then)
		// leaves one change waiting, never one a frame
		struct Handed
		{
			Core::Config  config;
			std::uint64_t gen{ 0 };
		};
		std::mutex            gHandLock;
		std::optional<Handed> gHanded;  // gHandLock

		// the menu's copy, as it stands after change a_gen, goes to the main thread. Two threads may hand over in either order, so
		// both the file and the live copy take a change only when it is newer than the one they hold
		void Hand(Core::Config a_config, bool a_save, std::uint64_t a_gen)
		{
			// the file is written here, on the thread that changed it: the menu's copy holds every value the main thread takes
			// (TakeSettings keeps only the rules, which the file's own rule sections carry over), so no disk work is done in the
			// main thread's pass
			// the caller holds gSaving when a_save
			if (a_save) {
				static std::uint64_t saved = 0;
				// marked saved only once written: a save refused while the file was held is tried again by the next hand-over
				if (a_gen > saved && Safe::Guarded("the clash settings saved", false, [&a_config] { return Save(a_config); })) {
					saved = a_gen;
					Plugin::ClashFileSaved();
				}
			}
			std::scoped_lock lock(gHandLock);
			if (!gHanded) {
				// asked for first: with no memory for it nothing is left waiting that no pass would take
				NextPass([] {
					Safe::Guarded("the clash settings taken", [] {
						std::optional<Handed> handed;
						{
							std::scoped_lock taking(gHandLock);
							handed = std::exchange(gHanded, std::nullopt);
						}
						if (!handed || handed->gen < gLiveGen) {
							return;
						}
						gLiveGen = handed->gen;
						const bool wasOn = gLive.enabled;
						TakeSettings(gLive, handed->config);
						Publish();
						ClearInfo();  // a breath shout's spray is priced from ShoutStrength when first seen
						if (wasOn != gLive.enabled) {
							SKSE::log::info("turned {}", gLive.enabled ? "on" : "off");
						}
					});
				});
			} else if (a_gen <= gHanded->gen) {
				return;
			}
			gHanded = Handed{ std::move(a_config), a_gen };
		}
	}

	std::array<bool, 6> VisualsNow()
	{
		// the six switches only: the whole Config holds the keyword lists, copied on the heap
		std::scoped_lock lock(gMenuLock);
		return { gMenu.designs, gMenu.clashLight > 0.0f, gMenu.particleLights, gMenu.groundBursts, gMenu.groundSurfaces,
			gMenu.groundSurge };
	}

	void SetVisuals(const std::array<bool, 6>& a_on, bool a_save)
	{
		std::unique_lock save(gSaving, std::defer_lock);
		if (a_save) {
			save.lock();
		}
		std::uint64_t gen = 0;
		auto          now = [&] {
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
			gen = ++gMenuGen;
			++gMenuEdits;
			// a save begins: a reload read before it is refused (Take), whether or not the save is done by then
			gSavedRev += a_save ? 1 : 0;
			return gMenu;
		}();
		Hand(std::move(now), a_save, gen);
	}

	bool ClashSaveFailed() noexcept { return gSaveFailed.load(std::memory_order_relaxed); }

	std::vector<std::string> LoadNotes()
	{
		std::scoped_lock lock(gMenuLock);
		return gNotes;
	}

	void Submit(const Core::Config& a_config, bool a_save)
	{
		std::unique_lock save(gSaving, std::defer_lock);
		if (a_save) {
			save.lock();
		}
		std::uint64_t gen = 0;
		auto          now = [&] {
			std::scoped_lock lock(gMenuLock);
			TakeSettings(gMenu, a_config);
			gen = ++gMenuGen;
			++gMenuEdits;
			gSavedRev += a_save ? 1 : 0;  // a save begins (SetVisuals)
			return gMenu;
		}();
		Hand(std::move(now), a_save, gen);
	}

	bool SubmitIf(const Core::Config& a_config, bool a_save, std::uint64_t a_gen)
	{
		std::unique_lock save(gSaving, std::defer_lock);
		if (a_save) {
			save.lock();
		}
		bool          taken = false;
		std::uint64_t gen = 0;
		auto          now = [&] {
			std::scoped_lock lock(gMenuLock);
			taken = gMenuGen == a_gen;
			if (taken) {
				TakeSettings(gMenu, a_config);
				++gMenuGen;
				++gMenuEdits;
			}
			gen = gMenuGen;
			// a refused change still saves what the menu holds: a save begins (SetVisuals)
			gSavedRev += a_save ? 1 : 0;
			return gMenu;
		}();
		if (taken || a_save) {
			Hand(std::move(now), a_save, gen);
		}
		return taken;
	}

	void ReloadSoon()
	{
		// the disk work here, on the menu's or DevBench's thread; the main thread only takes what was read - unless a menu change was
		// made after the read, which the reload would otherwise throw away
		std::uint64_t         at = 0;
		std::uint64_t         seq = 0;
		std::uint64_t         savedAt = 0;
		std::optional<Loaded> loaded;
		{
			std::scoped_lock save(gSaving);
			{
				std::scoped_lock lock(gMenuLock);
				at = gMenuEdits;
				seq = ++gReadSeq;
				savedAt = gSavedRev;
			}
			loaded = Safe::Guarded("the clash settings read again", std::optional<Loaded>{}, [] { return std::optional<Loaded>(ReadAll()); });
		}
		if (!loaded) {
			return;
		}
		NextPass([loaded = std::move(*loaded), at, seq, savedAt]() mutable {
			Safe::Guarded("the clash settings reloaded", [&] {
				if (!Take(std::move(loaded), at, seq, savedAt)) {
					SKSE::log::info("settings reload skipped: a menu change, a save or a newer read came after it was read");
					return;
				}
				SKSE::log::info("settings reloaded from the menu");
			});
		});
	}

	bool Excluded(const RE::TESForm* a_form) { return a_form && !gExcluded.empty() && gExcluded.contains(a_form->GetFormID()); }
}
