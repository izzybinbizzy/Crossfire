// Crossfire - the shell's game-free parts, tested off the game: data load's steps, the wait for the Surge key, waits in seconds.
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of src/main.cpp.

#include "KeyCapture.h"
#include "Faults.h"
#include "FitText.h"
#include "LoadSteps.h"
#include "Wait.h"

#include <array>
#include <cstdio>
#include <stdexcept>
#include <string>
#include <vector>

namespace
{
	int gPassed = 0, gFailed = 0;

	void Check(bool a_ok, const char* a_what, int a_line)
	{
		if (a_ok) {
			++gPassed;
		} else {
			++gFailed;
			std::printf("FAILED line %d: %s\n", a_line, a_what);
		}
	}
#define CHECK(...) Check(static_cast<bool>(__VA_ARGS__), #__VA_ARGS__, __LINE__)

	// ------------------------------------------------------------------ data load: one step that throws ends itself alone
	int                      gThrowAt = -1;
	std::vector<int>         gRan;
	std::vector<std::string> gTold;

	template <int N>
	void StepRun()
	{
		if (N == gThrowAt) {
			throw std::runtime_error("planted");
		}
		gRan.push_back(N);
	}

	void DataLoad()
	{
		constexpr std::array<LoadSteps::Step, 5> kSteps{ { { "first", StepRun<0> }, { "second", StepRun<1> }, { "third", StepRun<2> }, { "fourth", StepRun<3> },
			{ "fifth", StepRun<4> } } };
		const auto                               guard = [](const char* a_name, void (*a_run)()) {
			try {
				a_run();
			} catch (const std::exception&) {
				gTold.emplace_back(a_name);
			}
		};
		for (gThrowAt = -1; gThrowAt < 5; ++gThrowAt) {
			gRan.clear();
			gTold.clear();
			LoadSteps::Run(kSteps, guard);
			std::vector<int> want;
			for (int i = 0; i < 5; ++i) {
				if (i != gThrowAt) {
					want.push_back(i);
				}
			}
			CHECK(gRan == want);
			CHECK(gTold.size() == (gThrowAt < 0 ? 0u : 1u));
			CHECK(gThrowAt < 0 || gTold[0] == kSteps[static_cast<std::size_t>(gThrowAt)].name);
		}
		// an array longer than its list ends in empty steps: it is not whole, and what runs it steps over them (a null call stops the game)
		constexpr std::array<LoadSteps::Step, 3> kShort{ { { "only", StepRun<7> } } };
		CHECK(LoadSteps::Whole(kSteps) && !LoadSteps::Whole(kShort));
		gRan.clear();
		LoadSteps::Run(kShort, guard);
		CHECK(gRan == std::vector<int>{ 7 });
		std::vector<std::string>                   missing;
		constexpr std::array<LoadSteps::Source, 3> kSources{ { { "a", true }, { "b", false }, { "c", true } } };
		CHECK(LoadSteps::Heard(kSources, [&](const char* a_name) { missing.emplace_back(a_name); }) == 2);
		CHECK(missing == std::vector<std::string>{ "b" });
	}

	// ------------------------------------------------------------------ a name on the struggle bar
	void Names()
	{
		// a letter is as wide as its place in UTF-8: one a byte that starts one, none for the bytes that go on with it
		const auto width = [](const std::string& a_t) {
			return static_cast<float>(std::ranges::count_if(a_t, [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
		};
		CHECK(FitText::Fitted("Bandit Mage", 11.0f, width) == "BANDIT MAGE");
		CHECK(FitText::Fitted("Bandit Mage", 10.0f, width) == "BANDIT ...");
		CHECK(FitText::Fitted("", 0.0f, width).empty());
		CHECK(FitText::Fitted("abc", 0.0f, width) == "...");
		// Cyrillic and Chinese names: their letters stay as they are, and none is cut in half
		const std::string mage = "\xD0\x9C\xD0\xB0\xD0\xB3 \xE9\xBE\x8D\xE8\xA3\x94";
		CHECK(FitText::Fitted(mage, 6.0f, width) == mage);
		CHECK(FitText::Fitted(mage, 5.0f, width) == "\xD0\x9C\xD0\xB0...");
		// ... also where a part of a letter would have fitted: here each byte is as wide as a letter
		CHECK(FitText::Fitted(mage, 8.0f, [](const std::string& a_t) { return static_cast<float>(a_t.size()); }) == "\xD0\x9C\xD0\xB0...");
		// bytes that are no UTF-8 at all still come to an end
		CHECK(FitText::Fitted("\x80\x80\x80\x80\xC3\xC3\xC3\xC3", 2.0f, width) == "...");
	}

	// ------------------------------------------------------------------ "Set the key"
	void SetTheKey()
	{
		using R = KeyCapture::Result;
		KeyCapture c;
		CHECK(c.Press(34, 0) == R::kNotWaiting);
		// asked, drawn on, a key taps: taken once
		c.Begin(1000);
		CHECK(c.Drawn(1016) && c.Drawn(1200));
		CHECK(c.Press(KeyCapture::kLeftClick, 1210) == R::kPassed && c.Waiting(1210));
		CHECK(c.Press(47, 1220) == R::kTaken);
		CHECK(c.Press(47, 1221) == R::kNotWaiting && !c.Drawn(1230));
		// Esc cancels
		c.Begin(2000);
		CHECK(c.Press(KeyCapture::kEsc, 2010) == R::kCancelled && !c.Waiting(2010));
		// the menu closed: a movement key pressed in play later is no Surge key, and the page opened again waits for nothing
		c.Begin(3000);
		CHECK(c.Drawn(3010));
		CHECK(c.Press(17, 3010 + KeyCapture::kGoneAfter + 1) == R::kNotWaiting);
		c.Begin(5000);
		CHECK(!c.Drawn(5000 + KeyCapture::kGoneAfter + 1) && !c.Waiting(5000 + KeyCapture::kGoneAfter + 1));
		CHECK(c.Press(17, 5002) == R::kNotWaiting);
		// picked from the list instead
		c.Begin(6000);
		c.End();
		CHECK(c.Press(34, 6001) == R::kNotWaiting);
		// 23 pictures a second keep it alive
		c.Begin(0);
		bool alive = true;
		for (std::int64_t t = 0; t < 5000; t += 44) {
			alive = alive && c.Drawn(t);
		}
		CHECK(alive);
	}

	// ------------------------------------------------------------------ a wait in seconds: as long at every frame rate
	void Waits()
	{
		for (const float fps : { 23.0f, 60.0f, 144.0f }) {
			Wait  w;
			float t = 0.0f;
			while (!w.Over(1.0f / fps, Wait::kModel)) {
				t += 1.0f / fps;
			}
			CHECK(t > Wait::kModel - 2.0f / fps && t < Wait::kModel + 2.0f / fps);
		}
		Wait stood;
		CHECK(!stood.Over(0.0f, Wait::kModel) && !stood.Over(0.0f, Wait::kModel) && stood.waited == 0.0f);  // time stands still
		Wait hitch;
		CHECK(!hitch.Over(9.0f, Wait::kModel) && hitch.waited == 0.25f);
		Wait odd;
		CHECK(!odd.Over(std::nanf(""), Wait::kModel) && odd.waited == 0.0f);
	}
}

int main()
{
	{
		// three stops in a row end the pass, once; a whole run between them starts the count again, and a load tries it again
		Faults f;
		CHECK(!f.Ran(false) && !f.Ran(false) && !f.Ran(true) && !f.Ran(false) && !f.Ran(false) && !f.down);
		CHECK(f.Ran(false) && f.down && !f.Ran(false) && f.down);
		f.Reset();
		CHECK(!f.down && !f.Ran(false));
	}
	Waits();
	DataLoad();
	Names();
	SetTheKey();
	std::printf("%d passed, %d failed\n", gPassed, gFailed);
	return gFailed ? 1 : 0;
}
