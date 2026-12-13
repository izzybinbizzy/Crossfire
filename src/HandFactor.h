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
	// Community Shaders' inverse-square lighting: cutoff = K x fade / (reach^2 + size^2) - a light's reach comes from its fade and
	// its cutoff, never its radius. The shader takes kReachOffset x size^2 off K x fade / cutoff (Illuminated's LightMath.h)
	inline constexpr float kIslK = 3918.88f;
	inline constexpr float kReachOffset = kIslK / 2.0f;

	// how much such a light's cutoff is multiplied so it reaches a_reach times as far at a_brightness times its fade, from its own
	// base fade, cutoff and size: Illuminated's LightMath::ReachCutoffFactor, the same numbers, so a hand light grows alike under
	// Crossfire and Illuminated (on ENB and Vanilla the radius does it)
	[[nodiscard]] inline float ReachCutoffFactor(float a_brightness, float a_reach, float a_fade, float a_cutoff, float a_size) noexcept
	{
		const float q2 = a_reach * a_reach;
		const float whole = a_cutoff > 0.0f ? kIslK * a_fade / a_cutoff : 0.0f;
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
