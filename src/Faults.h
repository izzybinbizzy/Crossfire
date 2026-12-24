// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// A pass that stops at an error each time it runs would run, and stop, every frame of the session. After three in a row it stands down
// until the next game load. Nothing of the game in it (tests/test_shell.cpp).

#pragma once

struct Faults
{
	static constexpr int kInARow = 3;

	int  row{ 0 };
	bool down{ false };

	// one run of the pass is over: true when it is the one that ends it (its caller lets go of what the pass held)
	[[nodiscard]] bool Ran(bool a_whole) noexcept
	{
		row = a_whole ? 0 : row + 1;
		if (down || row < kInARow) {
			return false;
		}
		down = true;
		return true;
	}

	void Reset() noexcept { *this = {}; }  // a game load: tried again
};
