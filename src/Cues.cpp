// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The Surge cycle's sounds: five of the game's own sound records (Skyrim.esm), played once at each beat of the cycle -
// the bar full and ready, Surge firing, a misfire, the burnout starting, a Breakpoint shove in a spell struggle. No file
// of ours: the records follow any sound mod that replaces them. Each has its own menu switch, all on by default. Called from
// the meters' pass and the struggle pass on the main thread, only on a change of state - nothing here runs on a frame where
// nothing happened.

#include "Guarded.h"
#include "Plugin.h"

namespace Plugin
{
	namespace
	{
		// read off Skyrim.esm (the Fable update plan's sound list): UISkillsGlowSD, MAGCloakInSD, MAGFailSD, MAGCloakOutSD,
		// MAGWardTestDeflectSD
		constexpr std::array<RE::FormID, static_cast<std::size_t>(Cue::kTotal)>  kSounds{ 0x0006CC5C, 0x0003EDD4, 0x0003D0D3, 0x0003F25A, 0x0003D11B };
		constexpr std::array<const char*, static_cast<std::size_t>(Cue::kTotal)> kNames{ "ready", "fire", "misfire", "burnout", "shove" };

		std::atomic<std::uint32_t> gPlayed{ 0 }, gMissing{ 0 };
		// one log line per cue per session when its record or its sound could not be had (main thread)
		std::array<bool, static_cast<std::size_t>(Cue::kTotal)> gSaid{};

		[[nodiscard]] bool On(const Settings& a_s, Cue a_cue)
		{
			switch (a_cue) {
			case Cue::kReady:
				return a_s.soundReady;
			case Cue::kFire:
				return a_s.soundFire;
			case Cue::kMisfire:
				return a_s.soundMisfire;
			case Cue::kBurnout:
				return a_s.soundBurnout;
			case Cue::kShove:
				return a_s.soundShove;
			default:
				return false;
			}
		}

		void Missing(std::size_t a_cue, const char* a_why)
		{
			++gMissing;
			if (!std::exchange(gSaid[a_cue], true)) {
				SKSE::log::warn("sounds: the {} sound ({:08X}) is not played: {}", kNames[a_cue], kSounds[a_cue], a_why);
			}
		}
	}

	void PlayCue(Cue a_cue)
	{
		const auto i = static_cast<std::size_t>(a_cue);
		if (i >= kSounds.size()) {
			return;
		}
		const auto& s = ConfigNow();
		if (!s.enabled || !On(s, a_cue)) {
			return;
		}
		Safe::Guarded("a sound cue", [&] {
			auto* descriptor = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(kSounds[i]);
			auto* audio = RE::BSAudioManager::GetSingleton();
			if (!descriptor || !audio) {
				Missing(i, descriptor ? "no audio manager" : "no such sound record");
				return;
			}
			RE::BSSoundHandle handle;
			if (!audio->GetSoundHandle(handle, descriptor) || !handle.IsValid()) {
				Missing(i, "the game gave it no sound");
				return;
			}
			handle.SetVolume(std::clamp(s.soundVolume, 0.0f, 1.0f));
			// played where the player stands: a cue lasts a moment, and no node of hers is handed to the audio thread to outlive a rebuild
			if (auto* player = RE::PlayerCharacter::GetSingleton()) {
				handle.SetPosition(player->GetPosition());
			}
			if (handle.Play()) {
				++gPlayed;
			} else {
				Missing(i, "it would not play");
			}
		});
	}

	CuesView CuesNow() { return { gPlayed.load(), gMissing.load() }; }
}
