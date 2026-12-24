// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// A static that holds the game's counted objects (nodes, effects, lights, actors) and is never destroyed. A plain static's destructor
// runs as the DLL goes, after the game has taken its world and its heap down, and would give back references to objects that are gone.
// What it holds is let go while the game still stands: by a load, by the main menu (main.cpp), or by the switch.

#pragma once

namespace Kept
{
	template <class T>
	[[nodiscard]] T& Make()
	{
		return *new T{};
	}
}
