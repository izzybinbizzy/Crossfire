// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// What the settings pages (Menu.cpp) and the clash pages (ClashMenu.cpp) both draw with. Included after SKSEMenuFramework.h. Render
// thread only.

#pragma once

#include "MenuStyle.h"
#include "Translation.h"

#include <string>
#include <string_view>
#include <unordered_set>

// a line the translation file carries, though T() is called on it later (a list's names, a tip picked at run time, a name another
// file hands over)
#ifndef TR_MARK
#	define TR_MARK(x) x
#endif

namespace MenuParts
{
	using Translation::T;

	// a widget's label in the reader's language with a fixed ImGui ID: the label may change the frame its translation arrives, the
	// widget under its KeyId scope keeps its identity (a slider being dragged, an open list). A label is text, never a format: a
	// translation's "% del original" is shown as it is (a slider passes its own "%d%%")
	[[nodiscard]] inline std::string Fixed(const char* a_english) { return std::string(T(a_english, Translation::Shown::kText)) + "###k"; }

	// a control's ImGui id from its English key: two lines a language translates alike stay two controls
	struct KeyId
	{
		explicit KeyId(const char* a_key) { ImGuiMCP::PushID(a_key); }
		explicit KeyId(int a_index) { ImGuiMCP::PushID(a_index); }
		~KeyId() { ImGuiMCP::PopID(); }
		KeyId(const KeyId&) = delete;
		KeyId& operator=(const KeyId&) = delete;
	};

	// T() for a name that is not a string literal (a stage's, a school's, a key's): the English is kept here, so the pointer T() hands
	// back (the English itself when there is no translation) outlives the call
	[[nodiscard]] inline const char* TS(std::string_view a_english)
	{
		static std::unordered_set<std::string> kept;
		return T(kept.emplace(a_english).first->c_str(), Translation::Shown::kText);
	}

	// a section's heading and a control's hover text, both in the reader's language; the text wraps and shows on a greyed control too,
	// whose reason it often gives
	inline void Heading(unsigned a_icon, const char* a_text) { MenuStyle::Header(a_icon, T(a_text, Translation::Shown::kText)); }
	inline void Tip(const char* a_text) { MenuStyle::Tip(T(a_text, Translation::Shown::kText)); }

	// the menu's open scopes, counted: a throw caught by a page's guard leaves none open for the next frame (Unwind)
	inline int gDisabledOpen{ 0 }, gWidthOpen{ 0 };

	inline void Off(bool a_off)
	{
		ImGuiMCP::BeginDisabled(a_off);
		++gDisabledOpen;
	}
	inline void On()
	{
		ImGuiMCP::EndDisabled();
		--gDisabledOpen;
	}
	inline void Width(float a_width)
	{
		ImGuiMCP::PushItemWidth(a_width);
		++gWidthOpen;
	}
	inline void WidthDone()
	{
		ImGuiMCP::PopItemWidth();
		--gWidthOpen;
	}
	inline void Unwind()
	{
		for (; gDisabledOpen > 0; --gDisabledOpen) {
			ImGuiMCP::EndDisabled();
		}
		for (; gWidthOpen > 0; --gWidthOpen) {
			ImGuiMCP::PopItemWidth();
		}
	}
}
