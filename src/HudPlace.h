// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// A HUD piece of ours that HUD NG can move, size and fade in its own editor (HudNGNativeAPI.h, HUD NG's own interface, copied
// unchanged; the way it is asked is learned from its example adapter, GPL-3.0-or-later with the Modding Exception). HUD NG is
// optional: not installed, of another version or refusing, the piece stays where Crossfire draws it. It is never unregistered: HUD NG
// keeps no pointer of ours, and this DLL leaves only with the game. Render thread only.

#pragma once

#include "HudNGNativeAPI.h"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace HudPlace
{
	// what a player made of a piece's place: moved by so many pixels, sized and faded
	struct Moved
	{
		float x{ 0.0f }, y{ 0.0f };
		float width{ 1.0f }, height{ 1.0f };
		float opacity{ 1.0f };
		bool  editing{ false };  // HUD NG's editor is open: a piece that is hidden now shows a sample, so it can be placed
	};

	// HUD NG's answer, held to numbers a piece can be drawn with
	[[nodiscard]] inline Moved Held(const HudNGNativeResult& a_r) noexcept
	{
		const auto within = [](double a_v, double a_lo, double a_hi, double a_none) { return static_cast<float>(std::isfinite(a_v) ? std::clamp(a_v, a_lo, a_hi) : a_none); };
		return { within(a_r.offsetXpx, -20000.0, 20000.0, 0.0), within(a_r.offsetYpx, -20000.0, 20000.0, 0.0), within(a_r.scaleX, 0.05, 20.0, 1.0),
			within(a_r.scaleY, 0.05, 20.0, 1.0), within(a_r.opacityMultiplier, 0.0, 1.0, 1.0), a_r.editingPreview != 0 };
	}

	class Piece
	{
	public:
		// the names HUD NG keeps a player's layout under: never changed once shipped
		Piece(const char* a_provider, const char* a_widget, const char* a_label) noexcept
		{
			_descriptor.structSize = sizeof(_descriptor);
			_descriptor.supportsEditingPreview = 1;
			Put(_descriptor.providerID, a_provider);
			Put(_descriptor.widgetID, a_widget);
			Put(_descriptor.displayLabel, a_label);
		}

		// whether HUD NG is there to ask. Its DLL is looked for once; an interface that has not answered yet is asked again
		[[nodiscard]] bool Found()
		{
			if (!_looked) {
				_looked = true;
				const auto module = ::GetModuleHandleW(L"HudNG.dll");
				_get = module ? reinterpret_cast<Get>(::GetProcAddress(module, "HudNG_GetNativeAPI")) : nullptr;
			}
			if (_api || !_get) {
				return _api != nullptr;
			}
			const auto* found = _get(HUDNG_NATIVE_API_VERSION);
			if (found && found->structSize >= sizeof(HudNGNativeAPI) && found->version == HUDNG_NATIVE_API_VERSION && found->Register && found->Query) {
				_api = found;
				SKSE::log::info("HUD NG: {} can be placed in its editor", _descriptor.displayLabel);
			} else if (found) {
				_get = nullptr;  // another version: it will not change while the game runs
				SKSE::log::info("HUD NG: its interface is of another version; {} stays where Crossfire draws it", _descriptor.displayLabel);
			}
			return _api != nullptr;
		}

		// a_frame: the piece as Crossfire would draw it, in physical pixels; asked every frame while it is there, drawn or not
		[[nodiscard]] Moved Ask(const HudNGNativeFrame& a_frame)
		{
			if (!Found() || _refused) {
				return {};
			}
			if (!_handle) {
				if (_wait > 0) {
					--_wait;
					return {};
				}
				const auto status = _api->Register(&_descriptor, &_handle);
				if (status != HUDNG_NATIVE_OK) {
					_handle = 0;
					_wait = 300;                                 // full: a place may come free, so it is offered again in a few seconds ...
					_refused = status != HUDNG_NATIVE_CAPACITY;  // ... anything else stays as it is
					if (_refused) {
						SKSE::log::warn("HUD NG: {} was not taken (status {}) and stays where Crossfire draws it", _descriptor.displayLabel, static_cast<int>(status));
					}
					return {};
				}
			}
			HudNGNativeResult result{};
			result.structSize = sizeof(result);
			const auto status = _api->Query(_handle, &a_frame, &result);
			if (status == HUDNG_NATIVE_STALE_HANDLE) {
				_handle = 0;  // forgotten there: registered again at the next frame
			}
			return status == HUDNG_NATIVE_OK ? Held(result) : Moved{};
		}

	private:
		using Get = const HudNGNativeAPI*(HUDNG_NATIVE_CALL*)(std::uint32_t);

		template <std::size_t N>
		static void Put(char (&a_out)[N], const char* a_text) noexcept
		{
			std::size_t i = 0;
			for (; i + 1 < N && a_text[i]; ++i) {
				a_out[i] = a_text[i];
			}
			a_out[i] = '\0';
		}

		HudNGNativeDescriptor _descriptor{};
		Get                   _get{ nullptr };
		const HudNGNativeAPI* _api{ nullptr };
		HudNGNativeHandle     _handle{ 0 };
		int                   _wait{ 0 };
		bool                  _looked{ false }, _refused{ false };
	};
}
