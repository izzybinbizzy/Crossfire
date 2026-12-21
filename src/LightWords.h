// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// A light of our own - the one maker and register, and Community Shaders' two words on it (the one detector and writer) -
// shared by the hand glow (Hands.cpp) and the clash and afterglow lights (ClashLights.cpp). The same rules as Illuminated's Lighting.cpp and LightKit.h (ours):
// Light Limit Fix reads the first two words of every light's runtime data as its flags and cutoff whatever shader files lie
// in the folder, so the words are written whenever CommunityShaders.dll is loaded (Bottled Shaders keeps the name) and never
// otherwise - its shader files alone are a leftover, and those words on a Vanilla / ENB light land in its ambient color.
// Inverse square is drawn only where a shader carries it: without one the words leave it out.

#pragma once

#include "HandFactor.h"

#include <cstring>

namespace LightWords
{
	// our lights' names: the hand scaling leaves both alone
	inline constexpr const char* kHandGlow = "CrossfireLight";    // Hands.cpp's own hand glow
	inline constexpr const char* kClash = "CrossfireClashLight";  // ClashLights.cpp's: the clash designs' and the afterglows'

	inline constexpr std::uint32_t kInverseSquare = 1u << 10, kInitialised = 1u << 8;
	// the light's color is what it is drawn at, as Light Placer marks its own (LIGHT_FLAGS::Linear, powerof3): without it Open Shaders'
	// Linear Lighting takes the color for a gamma one and deepens it
	inline constexpr std::uint32_t kLinear = 1u << 11;
	inline constexpr float         kK = HandFactor::kIslK;  // cutoff = 4 K fade / (reach^2 + K/2 size^2): HandFactor::CutoffFor
	inline constexpr float         kSize = 1.414f;          // the light's size, carried in its radius' z

	// read once at data load by Lighting.cpp (the shared GameLighting.h), before any light of ours is made
	inline std::atomic<bool> gCommunityShaders{ false };
	inline std::atomic<bool> gInverseSquare{ false };

	[[nodiscard]] inline bool LightLimitFix() noexcept { return gCommunityShaders.load(std::memory_order_relaxed); }

	// one of Light Limit Fix's shaders draws inverse square (its CODE names it, comments left out - GameLighting.h), with the DLL loaded
	[[nodiscard]] inline bool InverseSquareDrawn() noexcept { return gInverseSquare.load(std::memory_order_relaxed); }

	// after SetLightAttenuation, which writes the same words: the flags written whole (a light of our own - Initialised, as
	// Light Limit Fix marks the lights it makes, and InverseSquare where it is drawn), the cutoff for this fade and reach, and the
	// third word (Community Shaders' light-record id) cleared
	inline void Write(RE::NiPointLight* a_light, float a_fade, float a_reach) noexcept
	{
		const float                        cutoff = HandFactor::CutoffFor(a_fade, a_reach, kSize);
		const bool                         drawn = InverseSquareDrawn();
		const std::array<std::uint32_t, 2> words{ kInitialised | kLinear | (drawn ? kInverseSquare : 0u), drawn ? std::bit_cast<std::uint32_t>(cutoff) : 0u };
		std::memcpy(reinterpret_cast<std::byte*>(&a_light->GetLightRuntimeData()), words.data(), sizeof(words));
		a_light->GetLightRuntimeData().ambient.blue = 0.0f;
	}

	// another mod's light (the hand scaling, AU20): whether it is drawn inverse square - a shader draws it so and its own flag
	// word says so; without that the words are its ambient color and are never read - and its cutoff, read and written as bytes
	[[nodiscard]] inline std::array<std::uint32_t, 2> Words(RE::NiLight* a_light) noexcept
	{
		std::array<std::uint32_t, 2> w{};
		std::memcpy(w.data(), reinterpret_cast<const std::byte*>(&a_light->GetLightRuntimeData()), sizeof(w));
		return w;
	}
	[[nodiscard]] inline bool  InverseSquare(RE::NiLight* a_light) noexcept { return InverseSquareDrawn() && (Words(a_light)[0] & kInverseSquare) != 0; }
	[[nodiscard]] inline float Cutoff(RE::NiLight* a_light) noexcept { return std::bit_cast<float>(Words(a_light)[1]); }
	inline void                SetCutoff(RE::NiLight* a_light, float a_cutoff) noexcept
	{
		const auto word = std::bit_cast<std::uint32_t>(std::clamp(a_cutoff, 0.01f, 0.99f));
		std::memcpy(reinterpret_cast<std::byte*>(&a_light->GetLightRuntimeData()) + sizeof(std::uint32_t), &word, sizeof(word));
	}

	// a cutoff given back as the light had it before ours (another mod's 0.005 stays 0.005): the word exactly, never clamped
	inline void RestoreCutoff(RE::NiLight* a_light, float a_cutoff) noexcept
	{
		const auto word = std::bit_cast<std::uint32_t>(a_cutoff);
		std::memcpy(reinterpret_cast<std::byte*>(&a_light->GetLightRuntimeData()) + sizeof(std::uint32_t), &word, sizeof(word));
	}

	// a cutoff of exactly 1 is none of the light's own (Light Limit Fix draws it at 0.05): given back as it was, never clamped
	inline constexpr float kNoCutoff = 1.0f, kNoCutoffDrawn = 0.05f;
	inline void            ClearCutoff(RE::NiLight* a_light) noexcept
	{
		const auto word = std::bit_cast<std::uint32_t>(kNoCutoff);
		std::memcpy(reinterpret_cast<std::byte*>(&a_light->GetLightRuntimeData()) + sizeof(std::uint32_t), &word, sizeof(word));
	}

	[[nodiscard]] inline RE::ShadowSceneNode* Scene() { return RE::BSShaderManager::State::GetSingleton().shadowSceneNode[0]; }

	// ReLight's master-and-clone (ReLight by Truman, github.com/TrumanGIT/ReLight, GPL-3.0-or-later, with his permission): a light
	// made fresh and attached at once crashes, a clone of one made earlier does not. Main thread only
	[[nodiscard]] inline RE::NiPointLight* Clone()
	{
		static RE::NiPointer<RE::NiPointLight> master;
		if (!master) {
			const RE::NiPointer<RE::NiPointLight> fresh(RE::NiPointLight::Create());
			const RE::NiPointer<RE::NiObject>     made(fresh ? fresh->Clone() : nullptr);  // owned: freed if it is not a light
			auto*                                 clone = netimmerse_cast<RE::NiPointLight*>(made.get());
			if (!clone) {
				return nullptr;
			}
			master.reset(clone);
		}
		return netimmerse_cast<RE::NiPointLight*>(master->Clone());
	}

	// the light (already attached and updated) registered as a dynamic, shadowless one; null when there is no scene or it refuses.
	// a_portalStrict false for a light on a body: indoors a strict one lights only the room's own meshes, never the actors beside it
	[[nodiscard]] inline RE::BSLight* Register(RE::NiPointLight* a_light, bool a_portalStrict)
	{
		RE::ShadowSceneNode::LIGHT_CREATE_PARAMS params{};
		params.dynamic = true;
		params.shadowLight = false;
		params.portalStrict = a_portalStrict;
		params.affectLand = true;
		params.affectWater = true;
		params.neverFades = true;
		params.fov = 90.0f;
		params.falloff = 1.0f;
		params.nearDistance = 5.0f;
		params.depthBias = 1.0f;
		auto* scene = Scene();
		return scene && a_light ? scene->AddLight(a_light, params) : nullptr;
	}
}
