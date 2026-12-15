// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The hand-light factor handed to Illuminated and RELight (their SetHandLightFactor export): each mod multiplies it into its
// own hand lights each frame, so it is handed on only when it changes, never every frame. And the cutoff a hand light scaled
// here takes on Community Shaders' inverse-square lighting. Nothing of the game in it; tested in tests/test_heat.cpp.

#pragma once

#include <algorithm>
#include <cmath>

namespace HandFactor
{
	// Community Shaders' inverse-square lighting: a light's reach comes from its fade and its cutoff, never its radius. Light Limit
	// Fix draws it at kIntensity times its fade and works out reach^2 = K x 4 fade / cutoff - kReachOffset x size^2 (Open Shaders'
	// LightLimitFix.cpp, Community Shaders 1.4.6's add-on), so the cutoff for a reach is 4 K fade / (reach^2 + K/2 size^2)
	inline constexpr float kIslK = 3918.88f;
	inline constexpr float kReachOffset = kIslK / 2.0f;
	inline constexpr float kIntensity = 4.0f;

	// the cutoff a light of a_fade and a_size takes to reach a_reach, held to the 0.01 to 0.99 our own lights keep
	[[nodiscard]] inline float CutoffFor(float a_fade, float a_reach, float a_size) noexcept
	{
		const float c = kIntensity * kIslK * a_fade / (a_reach * a_reach + kReachOffset * a_size * a_size);
		return std::isfinite(c) ? std::clamp(c, 0.01f, 0.99f) : 0.99f;
	}

	// how much such a light's cutoff is multiplied so it reaches a_reach times as far at a_brightness times its fade, from its own
	// base fade, cutoff and size: Illuminated's LightMath::ReachCutoffFactor with the renderer's four times the fade, so the reach
	// grows by the factor on Community Shaders as the radius does on ENB and Vanilla
	[[nodiscard]] inline float ReachCutoffFactor(float a_brightness, float a_reach, float a_fade, float a_cutoff, float a_size) noexcept
	{
		const float q2 = a_reach * a_reach;
		const float whole = a_cutoff > 0.0f ? kIntensity * kIslK * a_fade / a_cutoff : 0.0f;
		const float offset = kReachOffset * a_size * a_size;
		const float share = std::isfinite(whole + offset) && whole > 0.0f ? std::clamp(offset / whole, 0.0f, 1.0f) : 0.0f;
		return a_brightness / (std::max)(q2 + (1.0f - q2) * share, 1.0e-4f);
	}

	// what one mod holds for one hand: 1 until told otherwise (each mod starts there and goes back there at a load)
	struct Handed
	{
		float sent{ 1.0f };

		// true when a_now must be handed on; a factor that is no number is handed on as 1, as the receiving mod reads it
		[[nodiscard]] bool Changed(float a_now) noexcept
		{
			const float now = std::isfinite(a_now) ? a_now : 1.0f;
			if (now == sent) {
				return false;
			}
			sent = now;
			return true;
		}
	};
}
