// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// DevBench, when it is in the load order: `inspect kind=crossfire` returns the Debug page as JSON; the tool crossfire.control carries
// one order out (a bar, a stage, the Surge key, a preset, a setting) and answers with the state after it; the beats of the Surge cycle
// go out as the events crossfire.ready, .surge, .burnout and .misfire. `menu action=invoke name=crossfire` takes the same orders in
// `set` and answers only that they were taken. DevBench never saves; a later change made in the menu saves the settings as they are
// then. Nothing here runs unless DevBench is there.

#include "ClashShared.h"
#include "Plugin.h"

#include "DevBenchAPI.h"
#include "DevBenchGlue.h"

#include <nlohmann/json.hpp>

#include <chrono>
#include <thread>

namespace Plugin
{
	namespace
	{
		constexpr const char* kKey = "crossfire";
		constexpr unsigned    kNeedsBuild = 10500;  // DevBench 1.5.0: RegisterToolExtension

		constexpr const char* kInspect =
			R"({"description":"Crossfire - the player's Surge bar (charge 0-100) and Heat bar (heat 0-100), stage, the gate (open, cold, hot, focus) with the sweet spot's edges, red zone, focus held, misfires, state (building, Surge, cooldown) and seconds left, ready, last school, spell power and magicka regeneration multipliers now, effects boosted, enemies with heat, hand lights being scaled (and held steady), the Surge key, the visual preset (Full, Performance or Custom), the cost (the main thread's work a frame, and each pass's, microseconds), the spells' overcharge (size, red-zone wildness, focus pull, explosions / hazards / hit effects grown, the lingering embers, afterglows and smoulders played), TrueHUD's special bar (missing, off, taken by another mod, ours), and the settings. Read only.","inputSchema":{"type":"object","properties":{}},"readOnly":true})";

		constexpr const char* kMenu =
			R"({"description":"Crossfire - set=charge value=0..100 sets the player's Surge bar; set=heat value=0..100 sets the Heat bar; set=stage value=0..4 forces Cold, Warm, Hot, Overheating (the heat) or Surge; set=surge starts Surge, gate or not; set=key presses the Surge key; set=hold value=0|1 holds it down or lets it go (the focus gate); set=preset value=0..2 picks Milk Drinker, Dragonborn or Aedra; set=visuals value=0|1 picks the Full or Performance visual preset (the Advanced Settings file's [Performance Preset] lines say what Performance turns off, the clashes' designs, light and particle lights included); set=reload reads the advanced files again; set=setting key=<key of either settings file> value=<whole number> sets any setting. Not saved from here.","inputSchema":{"type":"object","properties":{"set":{"type":"string"},"key":{"type":"string"},"value":{"type":"number"}}}})";

		constexpr const char* kControl =
			R"json({"description":"Crossfire's bars and settings; every reply is the state after the order, as inspect kind=crossfire gives it, with ok and, after an order, passRan (false: the game is paused, and the order is taken at its next frame). action=state reads it; charge or heat value=0..100 sets a bar; stage value=0..4 forces Cold, Warm, Hot, Overheating or Surge; surge starts Surge; key presses the Surge key; hold value=0|1 holds it or lets it go; preset value=0..2 picks Milk Drinker, Dragonborn or Aedra; visuals value=0|1 picks Full or Performance; reload reads the rules and the advanced files again; setting key=<key> value=<whole number> sets any setting. Nothing is saved from here. Events: crossfire.surge, crossfire.burnout, crossfire.misfire, crossfire.ready.","inputSchema":{"type":"object","properties":{"action":{"type":"string","enum":["state","charge","heat","stage","surge","key","hold","preset","visuals","reload","setting"]},"key":{"type":"string"},"value":{"type":"number"}},"required":["action"]}})json";

		using json = nlohmann::json;

		// the Debug page as JSON
		json StateNow()
		{
			const auto v = PlayerView();
			const auto h = HandsNow();
			json       out;
			out["charge"] = v.charge;
			out["heat"] = v.heat;
			out["stage"] = std::string(Heat::StageName(v.stage));
			out["state"] = v.state == Heat::Meter::State::kSurge ? "surge" : v.state == Heat::Meter::State::kCooldown ? "cooldown" :
			                                                                                                            "building";
			out["secondsLeft"] = v.timer;
			out["ready"] = v.ready;
			static constexpr const char* kGate[]{ "open", "cold", "hot", "focus" };
			out["gate"] = kGate[static_cast<int>(v.gate)];
			out["bandLow"] = v.bandLow;
			out["redLine"] = v.redLine;
			out["redZone"] = v.redZone;
			out["focus"] = v.focus;
			out["misfire"] = v.misfire;
			out["misfires"] = v.misfires;
			// one copy of the settings for the whole reply, so its labels describe the values it holds
			const auto s = Config();
			const auto preset = SettingsText::PresetOf(s);
			out["preset"] = preset ? SettingsText::kPresets[*preset].name : "Custom";
			static constexpr const char* kVisualNames[]{ "Full", "Performance" };
			const auto                   visuals = SettingsText::VisualsOf(s, Crossfire::VisualsNow());
			out["visuals"] = visuals ? kVisualNames[*visuals] : "Custom";
			out["lastSchool"] = std::string(Heat::SchoolName(v.last));
			out["spellPower"] = v.bonus;
			out["magickaRegen"] = v.regen;
			out["boosted"] = v.boosted;
			out["enemies"] = v.enemies;
			out["handLights"] = { { "scaled", h.scaled }, { "heldSteady", h.frozen }, { "own", h.own }, { "owned", h.owned }, { "left", h.factor[0] }, { "right", h.factor[1] } };
			out["surgeKey"] = SettingsText::KeyName(s.surgeKey);
			const auto ov = SurgeNow();
			const auto mk = MarksNow();
			out["marks"] = { { "alive", mk.alive }, { "made", mk.made }, { "hurt", mk.hurt }, { "size", mk.size } };
			const auto cues = CuesNow();
			out["cues"] = { { "played", cues.played }, { "missing", cues.missing } };
			// both passes asleep and these two standing still: nothing of the mod runs on a cold game
			// each flag read once: the reply's awake and the timing gate below say the same thing, even if a cast wakes a pass meanwhile
			const bool metersAwake = MetersAwake(), clashesAwake = Crossfire::Awake();
			out["awake"] = { { "meters", metersAwake }, { "clashes", clashesAwake }, { "meterFrames", MeterFrames() }, { "clashFrames", Crossfire::PassFrames() } };
			const auto fc = FrameCostNow();
			// each pass's time too (FrameCost.h): those that ran since the load, about the last 20 runs as the average
			json       passes = json::array();
			const bool running = metersAwake || clashesAwake;
			for (const auto& p : ::FrameCost::Slots()) {
				if (const char* name = p.name.load(std::memory_order_relaxed)) {
					passes.push_back({ { "pass", name }, { "usAvg", running ? p.usAvg.load(std::memory_order_relaxed) : 0.0f }, { "usMax", p.usMax.load(std::memory_order_relaxed) } });
				}
			}
			out["cost"] = { { "mainUsAvg", fc.usAvg }, { "mainUsMax", fc.usMax }, { "passes", std::move(passes) } };
			static constexpr const char* kTrueHud[]{ "missing", "too old", "off", "taken", "ours" };
			out["trueHud"] = kTrueHud[static_cast<int>(TrueHudNow())];
			out["overcharge"] = { { "power", ov.power }, { "arts", ov.arts }, { "projectiles", ov.projectiles }, { "handsOut", ov.out }, { "wild", ov.wild },
				{ "pull", ov.pull }, { "impacts", ov.impacts }, { "hits", ov.hits }, { "explosions", ov.explosions }, { "hazards", ov.hazards },
				{ "flares", ov.flares }, { "flashes", ov.flashes }, { "vents", ov.vents }, { "sparks", ov.sparks }, { "effectModels", ov.effectModels }, { "embers", ov.embers },
				{ "afterglows", ov.afterglows }, { "hitGlows", ov.hitGlows }, { "smoulders", ov.smoulders }, { "copiesSized", ov.copiesSized } };
			json settings;
			for (const auto& k : SettingsText::kKeys) {
				settings[k.name] = k.get(s);
			}
			out["settings"] = std::move(settings);
			return out;
		}

		// one field of DevBench's arguments, as text ("" when it is missing or not a string or number)
		std::string Field(const json& a_args, const char* a_key)
		{
			if (!a_args.is_object() || !a_args.contains(a_key)) {
				return {};
			}
			const auto& v = a_args[a_key];
			if (v.is_number_float()) {
				const double d = v.get<double>();
				if (std::isfinite(d) && d == std::trunc(d) && std::abs(d) < 1e9) {
					return std::to_string(static_cast<long long>(d));
				}
			}
			return v.is_string() ? v.get<std::string>() : v.is_number() ? v.dump() :
			                                                              std::string();
		}

		// the visual preset's pick off the JSON value itself: a whole number or the text "0" / "1"; anything else (a decimal, which the
		// parser may have rounded) is -1
		int VisualPick(const json& a_args)
		{
			if (!a_args.is_object() || !a_args.contains("value")) {
				return -1;
			}
			const auto& v = a_args["value"];
			if (v.is_number_integer()) {
				const auto i = v.get<long long>();
				return i == 0 || i == 1 ? static_cast<int>(i) : -1;
			}
			if (v.is_string()) {
				const auto& s = v.get_ref<const std::string&>();
				return s == "0" ? 0 : s == "1" ? 1 :
				                                 -1;
			}
			return -1;
		}

		// one order carried out: null when it was taken, else why not
		json Act(const json& args, const std::string& set)
		{
			bool       ok = true;
			bool       bench = false;  // a bench value: refused only while Crossfire is off
			float      number = 0.0f;
			const auto text = Field(args, "value");
			// the whole value a number: "1junk" is no 1
			const auto read = text.empty() ? std::from_chars_result{} : std::from_chars(text.data(), text.data() + text.size(), number);
			const bool haveNumber = !text.empty() && read.ec == std::errc{} && read.ptr == text.data() + text.size() && std::isfinite(number);
			// the bench values are refused while Crossfire is off: the reply says so
			if (set == "charge" && haveNumber) {
				bench = true;
				ok = BenchSetCharge(number);
			} else if (set == "heat" && haveNumber) {
				bench = true;
				ok = BenchSetHeat(number);
			} else if (set == "stage" && haveNumber && number >= 0.0f && number <= 4.0f) {
				bench = true;
				ok = BenchForceStage(static_cast<Heat::Stage>(static_cast<int>(number)));
			} else if (set == "surge") {
				bench = true;
				ok = BenchForceStage(Heat::Stage::kSurge);
			} else if (set == "key") {
				bench = true;
				ok = ConfigNow().enabled;
				if (ok) {
					PressSurgeKey();
				}
			} else if (set == "hold" && haveNumber) {
				bench = true;
				ok = BenchHoldSurgeKey(number != 0.0f);
			} else if (set == "preset" && haveNumber && number >= 0.0f && number < static_cast<float>(std::size(SettingsText::kPresets))) {
				ApplyPreset(static_cast<std::size_t>(number));
			} else if (set == "visuals" && (VisualPick(args) == 0 || VisualPick(args) == 1)) {
				// exactly 0 or 1 as JSON gave it: a whole number or the text "0" / "1" - never a decimal the parser rounded (0.99999999999999999)
				ApplyVisualPreset(VisualPick(args) == 1);
			} else if (set == "reload") {
				ok = Crossfire::ReloadFiles();
			} else if (set == "setting") {
				int value = 0;
				ok = SettingsText::ReadInt(text, value) && ApplySetting(Field(args, "key"), value);
			} else {
				ok = false;
			}
			if (ok) {
				return nullptr;
			}
			return bench ? "Crossfire is switched off: the bars take no value until it is on" :
			               "the order is charge or heat (value), stage (value 0-4), surge, key, hold (value 0 or 1), preset (value 0-2), visuals (value 0 or 1), reload or setting (key, value)";
		}

		void InspectNow(void*, const char*, void* a_sink, DevBenchAPI::WriteFn a_write) { DevBenchGlue::Reply(a_sink, a_write, StateNow()); }

		// menu invoke: the order in `set`, answered with whether it was taken
		void MenuNow(void*, const char* a_args, void* a_sink, DevBenchAPI::WriteFn a_write)
		{
			const auto args = json::parse(a_args ? a_args : "", nullptr, false);
			const auto why = Act(args, Field(args, "set"));
			DevBenchGlue::Reply(a_sink, a_write, why.is_null() ? json{ { "queued", true } } : json{ { "queued", false }, { "error", why } });
		}

		// the tool crossfire.control: the order in `action`, answered with the state after it (action=state reads it alone). The bars take a
		// value at their next pass, so the state is read once that pass has run
		void ControlNow(void*, const char* a_args, void* a_sink, DevBenchAPI::WriteFn a_write)
		{
			const auto args = json::parse(a_args ? a_args : "", nullptr, false);
			const auto action = Field(args, "action");
			const bool order = action != "state";
			if (order) {
				if (const auto why = Act(args, action); !why.is_null()) {
					DevBenchGlue::Reply(a_sink, a_write, DevBenchGlue::Refusal(why.get<std::string>()));
					return;
				}
			}
			// a pass from here on has the order in it, and one is asked for: the order's own may have run already and gone back to sleep
			const auto frames = MeterFrames();
			if (order) {
				WakeMeters();
			}
			for (int i = 0; order && i < 40 && MeterFrames() == frames; ++i) {
				std::this_thread::sleep_for(std::chrono::milliseconds(25));  // DevBench's own listener thread; a paused game runs no pass
			}
			auto out = StateNow();
			out["ok"] = true;
			if (order) {
				out["passRan"] = MeterFrames() != frames;
			}
			DevBenchGlue::Reply(a_sink, a_write, out);
		}

		// DevBench calls these across the DLL boundary: nothing may be thrown back through it
		void Inspect(void* a_ctx, const char* a_args, void* a_sink, DevBenchAPI::WriteFn a_write) noexcept
		{
			try {
				InspectNow(a_ctx, a_args, a_sink, a_write);
			} catch (...) {
				if (a_write) {
					a_write(a_sink, R"({"error":"Crossfire could not build its report"})");
				}
			}
		}

		void Menu(void* a_ctx, const char* a_args, void* a_sink, DevBenchAPI::WriteFn a_write) noexcept
		{
			try {
				MenuNow(a_ctx, a_args, a_sink, a_write);
			} catch (...) {
				if (a_write) {
					a_write(a_sink, R"({"queued":false,"error":"Crossfire could not handle that"})");
				}
			}
		}

		void Control(void* a_ctx, const char* a_args, void* a_sink, DevBenchAPI::WriteFn a_write) noexcept
		{
			try {
				ControlNow(a_ctx, a_args, a_sink, a_write);
			} catch (...) {
				if (a_write) {
					a_write(a_sink, R"({"ok":false,"error":"Crossfire could not handle that"})");
				}
			}
		}
	}

	void MeterEvent(const char* a_topic, const MeterView& a_v) noexcept
	{
		DevBenchGlue::Emit(a_topic, [&a_v] {
			return json{ { "charge", a_v.charge }, { "heat", a_v.heat }, { "stage", std::string(Heat::StageName(a_v.stage)) }, { "misfires", a_v.misfires } };
		});
	}

	void OfferToDevBench()
	{
		auto* devbench = DevBenchGlue::Interface();
		if (!devbench || devbench->GetBuildNumber() < kNeedsBuild) {
			return;  // DevBench is not in this load order, or too old; nothing depends on it
		}
		devbench->RegisterToolExtension("inspect", kKey, kInspect, Inspect, nullptr);
		devbench->RegisterTool("crossfire.control", kControl, Control, nullptr);
		devbench->RegisterMenuHandler(kKey, kMenu, Menu, nullptr);
		SKSE::log::info("DevBench: inspect kind={}, the tool crossfire.control and menu invoke name={} registered", kKey, kKey);
	}
}
