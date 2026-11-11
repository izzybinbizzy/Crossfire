// Arcane Overdrive - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// A light of our own - the one maker and register, and Community Shaders' two words on it (the one detector and writer) -
// shared by the hand glow (Hands.cpp) and the clash and afterglow lights (ClashLights.cpp). The same rules as Illuminated's Lighting.cpp and LightKit.h (ours):
// Light Limit Fix reads the first two words of every light's runtime data as its flags and cutoff whatever shader files lie
// in the folder, so the words are written whenever CommunityShaders.dll is loaded (Bottled Shaders keeps the name) and never
// otherwise - its shader files alone are a leftover, and those words on a Vanilla / ENB light land in its ambient color.
// Inverse square is drawn only where a shader carries it: without one every light is linear, and the words say Initialised alone.

#pragma once

namespace LightWords
{
	// our lights' names: the hand scaling leaves both alone
	inline constexpr const char* kHandGlow = "SpellMasteryHeatLight";  // Hands.cpp's own hand glow
	inline constexpr const char* kClash = "ArcaneClashLight";          // ClashLights.cpp's: the clash designs' and the afterglows'

	inline constexpr std::uint32_t kInverseSquare = 1u << 10, kInitialised = 1u << 8;
	inline constexpr float         kK = 3918.88f;   // cutoff = K * fade / (reach^2 + size^2)
	inline constexpr float         kSize = 1.414f;  // the light's size, carried in its radius' z

	[[nodiscard]] inline bool LightLimitFix()
	{
		static const bool cs = REX::W32::GetModuleHandleA("CommunityShaders.dll") != nullptr;
		return cs;
	}

	// its add-on's shader, or an Attenuation.hlsli in Light Limit Fix naming InverseSquare; what cannot be read counts as neither
	[[nodiscard]] inline bool InverseSquareDrawn() noexcept
	{
		static const bool drawn = []() noexcept {
			try {
				std::error_code ec;
				if (std::filesystem::exists("Data/Shaders/InverseSquareLighting/InverseSquareLighting.hlsli", ec)) {
					return true;
				}
				std::ifstream     in("Data/Shaders/LightLimitFix/Attenuation.hlsli", std::ios::binary);
				const std::string text{ std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>() };
				return text.find("InverseSquare") != std::string::npos;
			} catch (...) {
				return false;
			}
		}();
		return drawn;
	}

	// after SetLightAttenuation, which writes the same words: the flags written whole (a light of our own - Initialised, as
	// Light Limit Fix marks the lights it makes, and InverseSquare where it is drawn), the cutoff for this fade and reach, and the
	// third word (Community Shaders' light-record id) cleared
	inline void Write(RE::NiPointLight* a_light, float a_fade, float a_reach) noexcept
	{
		const float                        cutoff = std::clamp(kK * a_fade / (a_reach * a_reach + kSize * kSize), 0.01f, 0.99f);
		const bool                         drawn = InverseSquareDrawn();
		const std::array<std::uint32_t, 2> words{ drawn ? kInverseSquare | kInitialised : kInitialised, drawn ? std::bit_cast<std::uint32_t>(cutoff) : 0u };
		std::memcpy(reinterpret_cast<std::byte*>(&a_light->GetLightRuntimeData()), words.data(), sizeof(words));
		a_light->GetLightRuntimeData().ambient.blue = 0.0f;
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
