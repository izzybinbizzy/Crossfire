// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The parts of data load, each under a guard and a name of its own: what one throws is logged under that name and every part after
// it still runs. Nothing of the game in it (tests/test_shell.cpp plants a throw in each part in turn).

#pragma once

#include <cstddef>
#include <span>

namespace LoadSteps
{
	struct Step
	{
		const char* name;
		void (*run)();
	};

	// every step has a name and its work: an array longer than its list ends in empty ones, and calling one stops the game
	[[nodiscard]] constexpr bool Whole(std::span<const Step> a_steps) noexcept
	{
		for (const auto& step : a_steps) {
			if (!step.name || !step.run) {
				return false;
			}
		}
		return true;
	}

	// a_guard(name, work): runs the work and keeps what it throws (Safe::Guarded in the plugin)
	template <class Guard>
	void Run(std::span<const Step> a_steps, Guard&& a_guard)
	{
		for (const auto& step : a_steps) {
			if (step.name && step.run) {
				a_guard(step.name, step.run);
			}
		}
	}

	// how many of the named event sources were there; each one missing is handed to a_missing by name
	struct Source
	{
		const char* name;
		bool        there;
	};
	template <class Missing>
	std::size_t Heard(std::span<const Source> a_sources, Missing&& a_missing)
	{
		std::size_t there = 0;
		for (const auto& s : a_sources) {
			if (s.there) {
				++there;
			} else {
				a_missing(s.name);
			}
		}
		return there;
	}
}
