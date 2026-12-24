// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// A name fitted into the room it has on the struggle bar. Nothing of the game in it (tests/test_shell.cpp).

#pragma once

#include <string>
#include <utility>

namespace FitText
{
	// a_text in capitals (A to Z: a letter of another alphabet stays as it is), cut to a_room: a longer one loses whole letters from its end,
	// never half a UTF-8 letter, and ends in "..."
	template <class Width>
	[[nodiscard]] inline std::string Fitted(std::string a_text, float a_room, Width&& a_width)
	{
		for (auto& ch : a_text) {
			ch = ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch;
		}
		if (a_width(a_text) <= a_room) {
			return a_text;
		}
		while (!a_text.empty() && a_width(a_text + "...") > a_room) {
			// one letter off the end: its continuation bytes, then the byte it starts with
			while (!a_text.empty() && (static_cast<unsigned char>(a_text.back()) & 0xC0) == 0x80) {
				a_text.pop_back();
			}
			if (!a_text.empty()) {
				a_text.pop_back();
			}
		}
		return a_text + "...";
	}
}
