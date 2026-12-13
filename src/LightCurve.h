// Crossfire - SKSE plugin: the clash light's and the afterglow's brightness over their lives, and the dimmer keys that carry
// them (ClashLights.cpp hands the keys to the game's own NiLightDimmerController, so no code of ours writes a fade each frame)
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp. Game-free: tests/test_heat.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace LightCurve
{
	inline constexpr float       kLife = 1.25f;  // a clash light's life, seconds: gone well before the design's 2 s
	inline constexpr std::size_t kKeys = 12;     // straight lines along the curve

	// a clash light, 0..1: up in 0.04 s, held to 0.12 s, then easing out to nothing at kLife
	[[nodiscard]] inline float Flash(float a_age) noexcept
	{
		if (!std::isfinite(a_age) || a_age <= 0.0f) {
			return 0.0f;
		}
		if (a_age < 0.04f) {
			return a_age / 0.04f;
		}
		if (a_age < 0.12f) {
			return 1.0f;
		}
		const float u = std::clamp((a_age - 0.12f) / (kLife - 0.12f), 0.0f, 1.0f);
		return std::pow(1.0f - u, 1.6f);
	}

	// an afterglow, 0..1: at its peak at once, easing out to nothing at a_life
	[[nodiscard]] inline float Glow(float a_age, float a_life) noexcept
	{
		if (!std::isfinite(a_age) || !std::isfinite(a_life) || a_life <= 0.0f) {
			return 0.0f;
		}
		return std::pow(1.0f - std::clamp(a_age / a_life, 0.0f, 1.0f), 1.6f);
	}

	struct Key
	{
		float time{ 0.0f };
		float value{ 0.0f };
	};
	using Keys = std::array<Key, kKeys>;

	// the flash: its rise and hold keyed exactly, the fall spread over the rest
	[[nodiscard]] inline Keys FlashKeys(float a_peak) noexcept
	{
		const float peak = std::isfinite(a_peak) ? std::max(a_peak, 0.0f) : 0.0f;
		Keys        k{};
		k[0] = { 0.0f, 0.0f };
		k[1] = { 0.04f, peak };
		constexpr std::size_t kFall = kKeys - 2;
		for (std::size_t i = 0; i < kFall; ++i) {
			const float t = 0.12f + (kLife - 0.12f) * static_cast<float>(i) / static_cast<float>(kFall - 1);
			k[i + 2] = { t, peak * Flash(t) };
		}
		return k;
	}

	// the afterglow: from its peak at 0 to nothing at a_life
	[[nodiscard]] inline Keys GlowKeys(float a_peak, float a_life) noexcept
	{
		const float peak = std::isfinite(a_peak) ? std::max(a_peak, 0.0f) : 0.0f;
		const float life = std::isfinite(a_life) && a_life > 0.0f ? a_life : 1.0f;
		Keys        k{};
		for (std::size_t i = 0; i < kKeys; ++i) {
			const float t = life * static_cast<float>(i) / static_cast<float>(kKeys - 1);
			k[i] = { t, peak * Glow(t, life) };
		}
		// float rounding of life * 11 / 11 can land short of life: the last key is the cleanup's own end, dark
		k[kKeys - 1] = { life, 0.0f };
		return k;
	}

	// what the dimmer shows at a_time: straight lines between the keys, the last held
	[[nodiscard]] inline float At(const Keys& a_keys, float a_time) noexcept
	{
		if (!std::isfinite(a_time) || a_time <= a_keys.front().time) {
			return a_keys.front().value;
		}
		for (std::size_t i = 1; i < a_keys.size(); ++i) {
			if (a_time <= a_keys[i].time) {
				const float span = a_keys[i].time - a_keys[i - 1].time;
				const float u = span > 0.0f ? (a_time - a_keys[i - 1].time) / span : 1.0f;
				return a_keys[i - 1].value + (a_keys[i].value - a_keys[i - 1].value) * u;
			}
		}
		return a_keys.back().value;
	}
}
