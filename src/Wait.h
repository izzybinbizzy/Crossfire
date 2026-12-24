// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// A wait for something the game makes in its own time (a mesh cloned on a task, an effect's model), in seconds: counted in frames it was
// five times as patient at 23 pictures a second as at 120. Nothing of the game in it (tests/test_shell.cpp).

#pragma once

#include <algorithm>
#include <cmath>

struct Wait
{
	static constexpr float kModel = 2.0f;   // the longest a mesh is waited for
	static constexpr float kInHand = 0.5f;  // the longest a copy of a hand's art takes to show in the hand

	float waited{ 0.0f };

	// a frame of a_delta seconds went by without it -> whether to give up. One long frame counts as a quarter of a second at most: a
	// hitch while the mesh loads is no reason to drop it
	[[nodiscard]] bool Over(float a_delta, float a_most) noexcept
	{
		waited += std::isfinite(a_delta) ? std::clamp(a_delta, 0.0f, 0.25f) : 0.0f;
		return waited > a_most;
	}
};
