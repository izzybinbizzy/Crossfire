// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// DevBench, when it is in the load order: `inspect kind=crossfire` returns the Debug page as JSON - the player's
// two bars, the stage, what the gate says, Surge or cooldown and its seconds left, the misfires, the last school, the
// bonus and magicka regeneration now, the hand lights being scaled, the key, the preset and the settings - and `menu
// action=invoke name=crossfire` sets the Surge bar (set=charge value=0..100) or the Heat bar (set=heat), forces a
// stage (set=stage value=0 Cold .. 3 Overheating, 4 Surge), starts Surge (set=surge), presses or holds the
// Surge key (set=key, set=hold value=0|1), picks a preset (set=preset value=0..2) or a visual preset (set=visuals value=0
// Full, 1 Performance), reads the advanced files again (set=reload), or sets any setting (set=setting key=<ini key> value=<n>).
// DevBench never saves; a later change made in the menu saves the settings as they are then. Nothing here runs unless DevBench
// asks.

#include "ClashShared.h"
#include "Plugin.h"

#include "DevBenchAPI.h"
#include "DevBenchGlue.h"

#include <nlohmann/json.hpp>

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

		using json = nlohmann::json;

		std::string Dump(const json& a_j) { return a_j.dump(-1, ' ', false, json::error_handler_t::replace); }

		void InspectNow(void*, const char*, void* a_sink, DevBenchAPI::WriteFn a_write)
		{
			if (!a_write) {
				return;
			}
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
			static constexpr const char* kTrueHud[]{ "missing", "off", "taken", "ours" };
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
			a_write(a_sink, Dump(out).c_str());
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

		void MenuNow(void*, const char* a_args, void* a_sink, DevBenchAPI::WriteFn a_write)
		{
			const auto args = json::parse(a_args ? a_args : "", nullptr, false);
			const auto set = Field(args, "set");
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
				PressSurgeKey();
			} else if (set == "hold" && haveNumber) {
				bench = true;
				ok = BenchHoldSurgeKey(number != 0.0f);
			} else if (set == "preset" && haveNumber && number >= 0.0f && number < static_cast<float>(std::size(SettingsText::kPresets))) {
				ApplyPreset(static_cast<std::size_t>(number));
			} else if (set == "visuals" && (VisualPick(args) == 0 || VisualPick(args) == 1)) {
				// exactly 0 or 1 as JSON gave it: a whole number or the text "0" / "1" - never a decimal the parser rounded (0.99999999999999999)
				ApplyVisualPreset(VisualPick(args) == 1);
			} else if (set == "reload") {
				ok = ReloadAdvanced();
			} else if (set == "setting") {
				int value = 0;
				ok = SettingsText::ReadInt(text, value) && ApplySetting(Field(args, "key"), value);
			} else {
				ok = false;
			}
			if (a_write && !ok && bench) {
				a_write(a_sink, R"({"queued":false,"error":"Crossfire is switched off: the bars take no value until it is on"})");
			} else if (a_write) {
				a_write(a_sink, ok ? R"({"queued":true})" :
									 R"j({"queued":false,"error":"set is charge or heat (value), stage (value 0-4), surge, key, hold (value 0 or 1), preset (value 0-2), visuals (value 0 or 1), reload or setting (key, value)"})j");
			}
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
	}

	void OfferToDevBench()
	{
		auto* devbench = DevBenchGlue::Interface();
		if (!devbench || devbench->GetBuildNumber() < kNeedsBuild) {
			return;  // DevBench is not in this load order, or too old; nothing depends on it
		}
		devbench->RegisterToolExtension("inspect", kKey, kInspect, Inspect, nullptr);
		devbench->RegisterMenuHandler(kKey, kMenu, Menu, nullptr);
		SKSE::log::info("DevBench: inspect kind={} and menu invoke name={} registered", kKey, kKey);
	}
}
