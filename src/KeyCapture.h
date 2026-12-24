// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// "Set the key" on the Settings page: the next key pressed becomes the Surge key, but only while the page that asked is still on
// the screen. The page says so every time it is drawn; once it has not for a quarter of a second the wait is over, however the menu
// went away. Nothing of the game in it (tests/test_shell.cpp). The page is drawn on the render thread, keys come on the input thread.

#pragma once

#include <atomic>
#include <cstdint>

class KeyCapture
{
public:
	enum class Result : std::uint8_t
	{
		kNotWaiting,  // nobody asked, or the page is gone: the key does what it always does
		kPassed,      // a click on the menu itself: still waiting
		kCancelled,   // Esc
		kTaken        // this is the key
	};
	static constexpr std::int64_t kGoneAfter = 250;  // milliseconds without the page drawn
	static constexpr int          kEsc = 1, kLeftClick = 256;

	void Begin(std::int64_t a_now) noexcept { _seen.store(a_now, std::memory_order_relaxed); }
	void End() noexcept { _seen.store(kNone, std::memory_order_relaxed); }

	// the page is drawn now -> whether it still waits (a wait that ran out is never brought back)
	bool Drawn(std::int64_t a_now) noexcept
	{
		auto seen = _seen.load(std::memory_order_relaxed);
		if (seen == kNone) {
			return false;
		}
		// over by time, or taken meanwhile on the input thread: the exchange fails and the wait stays over
		if (a_now - seen > kGoneAfter) {
			_seen.compare_exchange_strong(seen, kNone, std::memory_order_relaxed);
			return false;
		}
		return _seen.compare_exchange_strong(seen, a_now, std::memory_order_relaxed);
	}

	[[nodiscard]] bool Waiting(std::int64_t a_now) const noexcept
	{
		const auto seen = _seen.load(std::memory_order_relaxed);
		return seen != kNone && a_now - seen <= kGoneAfter;
	}

	// a key went down
	[[nodiscard]] Result Press(int a_code, std::int64_t a_now) noexcept
	{
		auto seen = _seen.load(std::memory_order_relaxed);
		// only the wait looked at is ended: one the page begins meanwhile stands, and one it only draws meanwhile is looked at again
		while (seen != kNone) {
			const bool gone = a_now - seen > kGoneAfter;
			if (!gone && a_code == kLeftClick) {
				return Result::kPassed;
			}
			if (_seen.compare_exchange_weak(seen, kNone, std::memory_order_relaxed)) {
				return gone ? Result::kNotWaiting : a_code == kEsc ? Result::kCancelled :
				                                                     Result::kTaken;
			}
		}
		return Result::kNotWaiting;
	}

private:
	static constexpr std::int64_t kNone = INT64_MIN;
	std::atomic<std::int64_t>     _seen{ kNone };
};
