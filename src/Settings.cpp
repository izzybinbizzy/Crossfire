// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The settings files (their lines: SettingsText.h), all in Data\SKSE\Plugins\, read once at data load:
//   Crossfire.ini                              the menu's, written whenever the menu changes a setting - never when it
//                                                     was there and could not be read whole (SettingsFile.h)
//   Crossfire - Advanced Settings.ini          every number, read and laid out by the shared AdvancedSettings.h:
//                                                     written only when it is missing, never by the menu
//   Crossfire - Advanced Settings - Custom.ini the player's own lines, never written
// The preset picked in the menu goes over the shipped defaults and under the player's lines (SettingsText::WithPreset).
// "Read the advanced files again" (the menu, DevBench) picks up a hand edit made while the game runs.
//
// Threads: the menu changes the settings on the render thread and DevBench on its own, while the main thread reads them
// every frame. The one copy here is behind a lock, and everyone else works on a copy (Config / SetConfig).

#include "ClashShared.h"
#include "Plugin.h"
#include "SettingsFile.h"

#include <cerrno>
#include <filesystem>
#include <sstream>
#include <system_error>
#include <vector>

namespace Plugin
{
	bool WriteWhole(const std::filesystem::path& a_path, std::string_view a_text, std::ios::openmode a_mode)
	{
		// the shared writer: staged in a file of this process's and call's own, made exclusively, and moved over the old one only once
		// closed whole - two saves, in one game or two, never write over each other's staging
		const int cause = SettingsFile::WriteText(a_path, a_text, (a_mode & std::ios::binary) == 0);
		if (cause != 0) {
			SKSE::log::warn("settings: {} could not be written ({})", Crossfire::Core::PathText(a_path.filename()), SettingsFile::Cause(cause));
		}
		return cause == 0;
	}

	namespace
	{
		// the advanced files as last read: one value per knob (the shipped file's, the Custom file's over them) and which knobs
		// the Custom file sets - a preset picked later goes over them the way it does at the start
		struct AdvancedFiles
		{
			std::vector<float> values{ AdvancedSettings::Defaults(SettingsText::kAdvancedKnobs) };
			std::vector<bool>  custom = std::vector<bool>(SettingsText::kKnobCount, false);
			bool               failed{ false };
			bool               keptOld{ false };  // a reload could not read a file: the numbers in use before stay
		};

		std::mutex    gLock;
		Settings      gSettings;
		AdvancedFiles gFiles;     // under gLock
		std::mutex    gSaveLock;  // one save at a time: the menu and the key capture may both save
		// counts the changes to gSettings (each under gLock), so a thread's own copy (ConfigNow) is made again only after one
		std::atomic<std::uint64_t> gGen{ 1 };
		// the menu's file was there and could not be read whole: the defaults run this session and no save writes over it
		std::atomic<bool> gMenuUnread{ false };
		// under gSaveLock: no menu file at the start and none written since - a save then makes the file only if it is still not there,
		// so a file the player puts in while the game runs is never written over (it is read at the next start)
		bool gMenuNew{ false };
		// under gSaveLock: the player put a menu file in while the game ran - it is left as it is, and nothing more is saved this session
		bool gMenuForeign{ false };
		// the last save of the menu's file failed (the log says why): the menu says so until one succeeds
		std::atomic<bool> gSaveFailed{ false };
		// under gLock: one count of the preset picks and the direct knob edits together, so their order is known
		std::uint64_t gOps{ 0 };
		// under gLock: the count at the last preset pick, so a reload tells a pick made while it read (the same preset again included)
		// from none
		std::uint64_t gPicks{ 0 };
		// under gLock: the count at each knob's last direct edit (ApplySetting), so a reload tells an edit made while it read from none,
		// and a preset picked after it from one picked before
		std::vector<std::uint64_t> gKnobEdits = std::vector<std::uint64_t>(SettingsText::kKnobCount, 0);

		// written beside the file, then moved over it: a crash or a full disk mid-write leaves the old settings, never half a file
		bool WriteFile(const char* a_path, const std::string& a_text) { return WriteWhole(a_path, a_text, std::ios::out); }

		// the menu's file into a_s, its problems logged: how many keys it gave (no file, or one that could not be read: -1)
		int ReadMenuFile(Settings& a_s)
		{
			const auto file = SettingsFile::Whole(SettingsText::kMenuFile);
			gMenuUnread.store(file.Unreadable(), std::memory_order_relaxed);
			if (file.state == SettingsFile::State::kUnreadable) {
				SKSE::log::warn("settings: {} is there but {}: the defaults are used this session and the file is left as it is", SettingsText::kMenuFile, file.why);
				return -1;
			}
			// damaged (a few bytes that are not UTF-8): its values are read and hold, and no save writes over it this session
			if (file.Damaged()) {
				SKSE::log::warn("settings: {} is read but {}: its values are used and the file is left as it is this session", SettingsText::kMenuFile, file.why);
			}
			{
				std::scoped_lock save(gSaveLock);
				gMenuNew = file.state == SettingsFile::State::kAbsent;
			}
			if (file.state == SettingsFile::State::kAbsent) {
				return -1;
			}
			std::istringstream lines(file.text);
			const auto         read = SettingsText::Read(lines, a_s);
			for (const auto& p : read.problems) {
				SKSE::log::warn("settings: {}: {}", SettingsText::kMenuFile, p);
			}
			return read.taken;
		}

		// the Advanced Settings file (made when it is missing; a value it lacks keeps its default and is named) and the player's
		// Custom file over it, each problem logged; and which knobs the Custom file sets
		// a_reload: the game is running (the menu's Read the files again): the shipped file is not rewritten then
		AdvancedFiles ReadAdvancedFiles(bool a_reload = false)
		{
			bool       wrote = false;
			const auto r = AdvancedSettings::Load(SettingsText::kAdvancedFolder, SettingsText::kAdvancedTitle, SettingsText::kAdvancedKnobs, wrote,
				SettingsText::kResetNote, a_reload, true);
			for (const auto& w : r.warnings) {
				SKSE::log::warn("advanced settings: {}", w);
			}
			AdvancedFiles files;
			files.values = r.values;
			files.failed = r.failed;
			// the Custom file's text exactly as the shared reader took it (one read: its values and what it sets agree); one it could
			// not read is already in its warnings
			if (r.customRead) {
				files.custom = SettingsText::CustomOver(r.customText, files.values);
			}
			// the shared reader counts both files' values together: the Custom file's are taken out, so each file's count reads alone -
			// counted before the clamped lines below are marked, which are the shipped file's own lines
			const auto fromCustom = static_cast<std::size_t>(std::ranges::count(files.custom, true));
			// a line clamped back onto the shipped default is still the player's own: no preset goes over it
			for (std::size_t i = 0; i < r.clamped.size() && i < files.custom.size(); ++i) {
				if (r.clamped[i]) {
					files.custom[i] = true;
				}
			}
			SKSE::log::info("advanced settings: {} of {} value(s) read from {}{}; the Custom file sets {}", r.read - std::min(r.read, fromCustom),
				SettingsText::kKnobCount, AdvancedSettings::MainPath(SettingsText::kAdvancedFolder, SettingsText::kAdvancedTitle).filename().string(),
				wrote ? " - it was missing and was written whole" : "", fromCustom);
			return files;
		}
	}

	Settings Config()
	{
		std::lock_guard lock(gLock);
		return gSettings;
	}

	Settings Config(std::uint64_t& a_gen)
	{
		std::lock_guard lock(gLock);
		// every change counts under gLock: this count is the copy's own
		a_gen = gGen.load(std::memory_order_relaxed);
		return gSettings;
	}

	std::uint64_t SettingsGen() noexcept { return gGen.load(std::memory_order_acquire); }

	const Settings& ConfigNow(std::uint64_t& a_gen)
	{
		thread_local Settings      kept;
		thread_local std::uint64_t keptGen = 0;
		if (gGen.load(std::memory_order_acquire) != keptGen) {
			std::lock_guard lock(gLock);
			kept = gSettings;
			keptGen = gGen.load(std::memory_order_relaxed);
		}
		a_gen = keptGen;
		return kept;
	}

	const Settings& ConfigNow()
	{
		std::uint64_t gen = 0;
		return ConfigNow(gen);
	}

	void SetConfig(const Settings& a_settings)
	{
		std::lock_guard lock(gLock);
		gSettings = a_settings;
		gGen.fetch_add(1, std::memory_order_release);
		WakeMeters();
	}

	bool ApplySetting(std::string_view a_key, int a_value)
	{
		std::lock_guard lock(gLock);
		bool            taken = false;
		// a preset written by its key is applied whole, as the menu's preset command does: never the number alone over settings
		// that still hold another preset's values
		if (IniText::SameText(a_key, "Preset")) {
			if (a_value >= 0 && a_value < SettingsText::kPresetCount) {
				SettingsText::ApplyPreset(gSettings, static_cast<std::size_t>(a_value), gFiles.values, gFiles.custom);
				gPicks = ++gOps;
				taken = true;
			}
		} else {
			taken = SettingsText::Apply(gSettings, a_key, a_value);
			// a knob set straight (the menu, DevBench) is counted, so a reload reading meanwhile keeps it even when it lands back on the
			// value the read began with
			if (const auto i = SettingsText::KnobIndex(a_key); taken && i < gKnobEdits.size()) {
				gKnobEdits[i] = ++gOps;
			}
		}
		gGen.fetch_add(1, std::memory_order_release);
		// woken only once the new settings are published: a pass woken earlier could read the old ones and go back to sleep
		WakeMeters();
		return taken;
	}

	void ApplyPreset(std::size_t a_preset)
	{
		std::lock_guard lock(gLock);
		SettingsText::ApplyPreset(gSettings, a_preset, gFiles.values, gFiles.custom);
		gPicks = ++gOps;
		gGen.fetch_add(1, std::memory_order_release);
		WakeMeters();
	}

	void ApplyVisualPreset(bool a_performance, bool a_save)
	{
		static std::mutex   order;  // one preset pick at a time: its plugin switches and its clash switches go together
		std::scoped_lock    one(order);
		std::array<bool, 6> clash{};
		{
			std::lock_guard lock(gLock);
			SettingsText::ApplyVisuals(gSettings, a_performance);
			if (a_save) {
				gSettings.visualsToFinish = a_performance ? 2 : 1;
			}
			gGen.fetch_add(1, std::memory_order_release);
			clash = SettingsText::ClashVisuals(gSettings, a_performance);
		}
		WakeMeters();
		// this file first, saying the other is still to come; not saved, the other keeps what it held too: never half a preset on the disk
		if (a_save) {
			SaveSettings();
		}
		Crossfire::SetVisuals(clash, a_save && !SaveFailed() && !MenuFileUnread());
	}

	void ClashFileSaved()
	{
		// the line could not be taken off the disk (Crossfire.ini held): any save of that file drops it, and each one of the clashes'
		// tries again - left there, it would put the preset back over a later change at the next start
		static std::atomic<bool> left{ false };
		{
			std::lock_guard lock(gLock);
			if (gSettings.visualsToFinish == 0 && !left) {
				return;
			}
			gSettings.visualsToFinish = 0;
			gGen.fetch_add(1, std::memory_order_release);
		}
		SaveSettings();
		left = SaveFailed();
	}

	void FinishVisualPreset()
	{
		const auto s = Config();
		// (a menu file no save may write over keeps its line: finished then, it would be finished again at every start)
		if (s.visualsToFinish == 0 || MenuFileUnread()) {
			return;
		}
		SKSE::log::info("settings: the Visual preset {} was saved in one of its two files only: the clashes' half follows", s.visualsToFinish == 2 ? "Performance" : "Full");
		Crossfire::SetVisuals(SettingsText::ClashVisuals(s, s.visualsToFinish == 2), true);
	}

	void LoadSettings()
	{
		Settings   s;
		const int  fromMenu = ReadMenuFile(s);
		const auto files = ReadAdvancedFiles();
		// the shipped defaults, the preset picked, the player's own lines - in that order (SettingsText::WithPreset)
		SettingsText::SetKnobs(s, SettingsText::WithPreset(files.values, files.custom, static_cast<std::size_t>(s.preset)));
		{
			std::lock_guard lock(gLock);
			gFiles = files;
		}
		SetConfig(s);
		SKSE::log::info("advanced settings: {}", AdvancedSettings::Changed(SettingsText::kAdvancedKnobs, SettingsText::KnobValues(s)));
		const auto& t = s.tuning;
		const auto  preset = SettingsText::PresetOf(s);
		SKSE::log::info(
			"settings: {} line(s) from {}; enabled {}, preset {} (picked {}), surge {} (key {}), heat gate {} ({} {}-{}), misfire {}, backlash {}, "
			"charge {}%, heat up {}% down {}%, burst {} s, cooldown {} s, slow magicka {} ({}%), weaker spells {} ({}%), damage bonus {}, boost {}, "
			"light growth {}, hand glow {}, bar {}, healing and wards {}, staves and scrolls {}, enemies {}",
			std::max(fromMenu, 0), SettingsText::kMenuFile, s.enabled, preset ? SettingsText::kPresets[*preset].name : "Custom",
			SettingsText::kPresets[std::clamp(s.preset, 0, SettingsText::kPresetCount - 1)].name, static_cast<int>(t.mode), s.surgeKey, t.heatGate,
			static_cast<int>(t.gate), t.bandLow,
			t.redLine, t.misfire, t.backlash, SettingsText::ToPct(t.gain), SettingsText::ToPct(t.heatUp), SettingsText::ToPct(t.heatDown), t.burst, t.cooldown,
			t.slowMagicka, SettingsText::ToPct(t.slowMagickaTo), t.weaker, SettingsText::ToPct(t.weakerBy), t.bonusOn, static_cast<int>(s.boost), s.lightGrowth,
			s.handGlow, s.bar, s.counts.healingAndWards, s.counts.stavesAndScrolls, s.enemies);
	}

	bool ReloadAdvanced()
	{
		// the disk read outside the lock (the main thread takes it every frame); set straight into the one copy under it, so
		// a change made meanwhile on another thread is not lost
		// one reload at a time (the menu's and DevBench's): an older read can never be published over a newer one
		static std::mutex reloading;
		std::scoped_lock  one(reloading);
		// the numbers as the read begins: one changed meanwhile (DevBench, a menu edit) is kept over the file's
		std::uint64_t              beforePicks = 0;
		std::vector<std::uint64_t> editsBefore;
		const auto                 before = [&] {
			std::lock_guard lock(gLock);
			beforePicks = gPicks;
			editsBefore = gKnobEdits;
			return SettingsText::KnobValues(gSettings);
		}();
		const auto      files = ReadAdvancedFiles(true);
		std::lock_guard lock(gLock);
		// a file that could not be read whole keeps the values the game runs on now and the snapshot presets build on; the
		// menu's warning still says so
		if (files.failed) {
			gFiles.failed = true;
			gFiles.keptOld = true;
			SKSE::log::warn("advanced settings: read again, a file could not be read whole; the values in use are kept");
			return false;
		}
		auto       values = SettingsText::WithPreset(files.values, files.custom, static_cast<std::size_t>(gSettings.preset));
		const auto now = SettingsText::KnobValues(gSettings);
		// a preset picked during the read changed knobs too: those are the preset's (worked out again above on the new files), and
		// only a knob the pick alone does not explain is a direct edit kept over the file's
		const bool picked = gPicks != beforePicks;
		const auto byPick =
			picked ? SettingsText::WithPreset(gFiles.values, gFiles.custom, static_cast<std::size_t>(gSettings.preset)) : decltype(values){};
		// only a knob a preset sets is the pick's (every preset names the same keys); SoundVolume and the other knobs no preset names
		// stay a direct edit
		const auto presetSets = [](std::size_t a_i) {
			return std::ranges::any_of(SettingsText::kPresets[0].values, [a_i](const auto& a_kv) { return SettingsText::KnobIndex(a_kv.first) == a_i; });
		};
		for (std::size_t i = 0; i < values.size() && i < now.size() && i < before.size(); ++i) {
			const bool fromPick = picked && i < byPick.size() && presetSets(i) && now[i] == byPick[i];
			// edited straight during the read: kept even when the edit came back to the value the read began with
			const bool edited = i < gKnobEdits.size() && i < editsBefore.size() && gKnobEdits[i] != editsBefore[i];
			// ... unless a preset that sets this knob was picked after the edit: the pick replaced it, and its value is worked out
			// again on the new files
			const bool editStands = edited && !(picked && presetSets(i) && gPicks > gKnobEdits[i]);
			if (editStands || (now[i] != before[i] && !fromPick)) {
				values[i] = now[i];
			}
		}
		SettingsText::SetKnobs(gSettings, values);
		gFiles = files;
		gGen.fetch_add(1, std::memory_order_release);
		WakeMeters();
		SKSE::log::info("advanced settings: read again; {}", AdvancedSettings::Changed(SettingsText::kAdvancedKnobs, SettingsText::KnobValues(gSettings)));
		return true;
	}

	bool MenuFileUnread() noexcept { return gMenuUnread.load(std::memory_order_relaxed); }

	bool AdvancedFilesUnread()
	{
		std::lock_guard lock(gLock);
		return gFiles.failed;
	}

	bool AdvancedFilesKeptOld()
	{
		std::lock_guard lock(gLock);
		return gFiles.failed && gFiles.keptOld;
	}

	// the menu's file only: the numbers are the Advanced Settings file's and the player's Custom file's, never written here.
	// A menu file that was there and could not be read is never written over: the player's lines in it stay for the next start
	void SaveSettings()
	{
		if (gMenuUnread.load(std::memory_order_relaxed)) {
			static std::atomic<bool> told{ false };
			if (!told.exchange(true)) {
				SKSE::log::warn("settings: not saved - {} could not be read whole at the start, so it is left as it is", SettingsText::kMenuFile);
			}
			return;
		}
		std::scoped_lock save(gSaveLock);
		// a file the player put in while the game ran is theirs: no save this session, and the menu says the change was not saved
		if (gMenuForeign) {
			gSaveFailed.store(true, std::memory_order_relaxed);
			return;
		}
		const auto         s = Config();
		std::ostringstream menu;
		SettingsText::WriteMenu(menu, s);
		if (!gMenuNew) {
			gSaveFailed.store(!WriteFile(SettingsText::kMenuFile, menu.str()), std::memory_order_relaxed);
			return;
		}
		// the first save of a session that started with no menu file: made only if it is still not there
		const int cause = SettingsFile::WriteText(SettingsText::kMenuFile, menu.str(), true, false);
		if (cause == 0) {
			gMenuNew = false;
		} else if (std::error_code there; std::filesystem::exists(SettingsText::kMenuFile, there)) {
			// (the C runtime says EACCES, not EEXIST, for a name already there: the file itself is asked)
			// the player put one in while the game ran: it is theirs, read at the next start, and this session saves no more
			gMenuForeign = true;
			SKSE::log::warn("settings: not saved - {} was put in while the game ran, so it is left as it is for the next start", SettingsText::kMenuFile);
		} else {
			SKSE::log::warn("settings: {} could not be written ({})", SettingsText::kMenuFile, SettingsFile::Cause(cause));
		}
		gSaveFailed.store(cause != 0, std::memory_order_relaxed);
	}

	bool SaveFailed() noexcept { return gSaveFailed.load(std::memory_order_relaxed); }
}
