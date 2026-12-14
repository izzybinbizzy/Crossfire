// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Which lighting the game draws with: the shared GameLighting.h finds it once, at data load (Community Shaders, ENB or Vanilla,
// never picked by the player), and LightWords.h keeps the two answers our lights need - whether Light Limit Fix reads a light's
// first words (CommunityShaders.dll loaded) and whether one of its shaders draws inverse square.

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include "LightWords.h"
#include "Plugin.h"

#include "GameLighting.h"

namespace Plugin
{
	void ReadLighting()
	{
		// Community Shaders writes its log to the same folder as every SKSE plugin: its own word on loading the 1.4.6 add-on
		const auto logs = SKSE::log::log_directory();
		const auto found = GameLighting::Read(logs ? *logs / "CommunityShaders.log" : std::filesystem::path{});
		LightWords::gCommunityShaders.store(found.communityShaders, std::memory_order_relaxed);
		LightWords::gInverseSquare.store(found.inverseSquare, std::memory_order_relaxed);
		const auto lines = GameLighting::Describe(found);
		SKSE::log::info("{}", lines.info);
		for (const auto& warning : lines.warnings) {
			SKSE::log::warn("{}", warning);
		}
	}
}
