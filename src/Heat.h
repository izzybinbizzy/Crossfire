// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The two bars as plain numbers, with nothing of the game in it (tests/test_heat.cpp): the Surge bar (the charge), the
// Heat bar (the strain) and how Heat lets Surge go, the stages, Surge, the cooldown and its penalties, the bonus
// a spell gets, how much the hand lights grow, and which spells count.
//
//   THE SURGE BAR, the charge, 0 to 100
//     a cast        adds 8 x sqrt(cost / 50), between 4 and 24, times Charge speed; a held spell adds the same per second of
//                   its per-second cost, times Held spell gain (60%: they hold for a long time)
//     same school   as the last cast: the gain is multiplied by 1 + Same school bonus (+50%)
//     another school  the charge drops by School switch cooling (25) before the gain is added
//     after a cast  Grace period (3 s), then it drains by Drain speed (5 a second)
//     full          Surge is ready; it goes when the Heat gate lets it (at once with the gate off, or on the key)
//   THE HEAT BAR, the strain, 0 to 100 - it shows how FAST you cast
//     a cast        adds that cast gain x Heat per cast (1.5) x Heat climbs; the same element as the last x 1.25, a dual
//                   cast x 1.5; a held spell adds Heat held (3) x its gain a second
//     always        cools toward 0 by Cooling (a quarter of what it holds a second) x Heat cools
//     stages        Warm from 25, Hot from 50, Overheating from 75: the bonus and the hand lights; the red zone from the
//                   red line (85)
//   THE GATE (Heat gate on)
//     sweet spot    the default: Surge goes only with Heat in the band, from its bottom (50) up to the red line; too
//                   cold, nothing; too hot, a misfire - Heat sheds 25 (and with Backlash the game side staggers you and
//                   bites your magicka). On automatic it simply waits for the band
//     vent          Surge goes whenever Heat is below the red line; in the red a press waits until it has cooled
//     focus         Heat at the band's bottom or hotter, and a focus held for Focus time (1 s)
//   SURGE       Burst length (6 s) at the Surge bonus, the Heat spent with it (down to 0 by its end); then the
//                   Cooldown (10 s): both bars locked at 0, with slow magicka (on, to 40%) and weaker spells (off, 15%)

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <utility>

namespace Heat
{
	enum class School : std::uint8_t
	{
		kAlteration,
		kConjuration,
		kDestruction,
		kIllusion,
		kRestoration,
		kNone  // a spell with no school (none of the five skills): it builds heat, and counts as its own school
	};
	inline constexpr std::size_t kSchools = 6;

	[[nodiscard]] constexpr std::string_view SchoolName(School a_school) noexcept
	{
		constexpr std::string_view kNames[]{ "Alteration", "Conjuration", "Destruction", "Illusion", "Restoration", "No school" };
		return kNames[std::min<std::size_t>(static_cast<std::size_t>(a_school), kSchools - 1)];
	}

	enum class Stage : std::uint8_t
	{
		kCold,
		kWarm,
		kHot,
		kOverheating,
		kSurge
	};

	[[nodiscard]] constexpr std::string_view StageName(Stage a_stage) noexcept
	{
		constexpr std::string_view kNames[]{ "Cold", "Warm", "Hot", "Overheating", "Surge" };
		return kNames[std::min<std::size_t>(static_cast<std::size_t>(a_stage), 4)];
	}

	enum class SurgeMode : std::uint8_t
	{
		kAutomatic = 0,  // it goes by itself when the charge is full and the gate lets it
		kKey = 1,        // it waits, full, for the key
		kOff = 2
	};

	enum class Gate : std::uint8_t
	{
		kSweetSpot = 0,
		kVent = 1,
		kFocus = 2
	};

	// what the gate says now, for the bars
	enum class GateNow : std::uint8_t
	{
		kOpen,
		kCold,  // Heat below the band
		kHot,   // Heat past the red line
		kFocus  // the focus gate: hold the focus
	};

	// what a press of the Surge key did
	enum class Release : std::uint8_t
	{
		kStarted,
		kNotReady,  // not on the key, the charge not full, or Surge / the cooldown running
		kCold,
		kHot,      // too hot, with misfires off: nothing
		kWaiting,  // the vent gate: it goes once Heat is below the red line
		kMisfire,
		kFocus  // the focus gate: holding is what counts
	};

	enum class Boost : std::uint8_t
	{
		kDamage = 0,  // only effects that damage
		kAll = 1      // every hostile effect's magnitude
	};

	struct Tuning
	{
		// the Surge bar
		float gain{ 1.0f };         // Charge speed
		float heldGain{ 0.6f };     // a held spell's gain, against a cast's
		float drain{ 5.0f };        // charge a second, after the grace period
		float grace{ 3.0f };        // seconds
		float sameSchool{ 0.5f };   // extra gain for the same school as the last cast
		float switchLoss{ 25.0f };  // charge lost on casting another school
		bool  perSchool{ false };   // one charge per school, else one shared charge
		bool  wardsFeed{ true };    // a spell the player's ward stops feeds the bar (Absorb)
		float wardFeed{ 0.5f };     // charge for each point of a spell the ward stops
		// the Heat bar
		float                heatPerCast{ 1.5f };        // x the cast gain
		float                heatHeld{ 3.0f };           // x a held spell's gain, a second
		float                heatSameElement{ 0.25f };   // extra heat for the same element as the last spell
		float                heatDual{ 0.5f };           // extra heat for a dual cast
		float                cool{ 0.25f };              // the part of its heat it loses a second
		float                heatUp{ 1.0f };             // Heat climbs
		float                heatDown{ 1.0f };           // Heat cools
		std::array<float, 3> at{ 25.0f, 50.0f, 75.0f };  // where Warm, Hot and Overheating start
		float                redLine{ 85.0f };           // the red zone from here; the sweet spot's top
		// the gate
		bool  heatGate{ true };
		Gate  gate{ Gate::kSweetSpot };
		float bandLow{ 50.0f };  // the sweet spot's bottom, and the focus gate's least heat
		bool  misfire{ true };   // the sweet spot: a release past the red line misfires
		float misfireDrop{ 25.0f };
		bool  backlash{ false };         // ... and staggers you and takes a bite of your magicka (the game side)
		float backlashMagicka{ 0.15f };  // of your magicka pool
		float focusSeconds{ 1.0f };
		// the bonus
		bool      bonusOn{ true };
		float     bonusPerStage{ 0.04f };  // Warm +4%, Hot +8%, Overheating +12%
		float     surgeBonus{ 0.25f };
		SurgeMode mode{ SurgeMode::kAutomatic };
		float     burst{ 6.0f };      // seconds of Surge
		float     cooldown{ 10.0f };  // seconds locked at 0 after it
		bool      slowMagicka{ true };
		float     slowMagickaTo{ 0.4f };  // magicka regenerates at this fraction during the cooldown
		bool      weaker{ false };
		float     weakerBy{ 0.15f };  // spells this much weaker during the cooldown

		bool operator==(const Tuning&) const = default;
	};

	inline constexpr float kFull = 100.0f;

	// what a cast of this cost adds before the multipliers
	[[nodiscard]] inline float CastGain(float a_cost) noexcept
	{
		const float cost = std::isfinite(a_cost) ? std::max(a_cost, 0.0f) : 0.0f;
		return std::clamp(8.0f * std::sqrt(cost / 50.0f), 4.0f, 24.0f);
	}

	// the Heat where Warm, Hot and Overheating start: in order, each below full (the menu cannot set them otherwise; a
	// hand-edited file could)
	[[nodiscard]] inline std::array<float, 3> ThresholdsOf(const Tuning& a_t) noexcept
	{
		const float warm = std::clamp(a_t.at[0], 1.0f, kFull - 3.0f);
		const float hot = std::clamp(a_t.at[1], warm + 1.0f, kFull - 2.0f);
		return { warm, hot, std::clamp(a_t.at[2], hot + 1.0f, kFull - 1.0f) };
	}

	[[nodiscard]] inline Stage StageAt(const Tuning& a_t, float a_heat) noexcept
	{
		const auto [warm, hot, overheating] = ThresholdsOf(a_t);
		return a_heat >= overheating ? Stage::kOverheating : a_heat >= hot ? Stage::kHot :
		                                                 a_heat >= warm    ? Stage::kWarm :
		                                                                     Stage::kCold;
	}

	// the band's bottom and the red line, in order and inside the bar
	struct Band
	{
		float low{ 50.0f }, red{ 85.0f };
	};
	[[nodiscard]] inline Band BandOf(const Tuning& a_t) noexcept
	{
		const float low = std::isfinite(a_t.bandLow) ? std::clamp(a_t.bandLow, 0.0f, kFull - 5.0f) : 50.0f;
		return { low, std::isfinite(a_t.redLine) ? std::clamp(a_t.redLine, low + 5.0f, kFull) : std::max(85.0f, low + 5.0f) };
	}

	// the spell's magnitude multiplier at a stage (Surge: its own bonus)
	[[nodiscard]] inline float StageBonus(const Tuning& a_t, Stage a_stage) noexcept
	{
		if (!a_t.bonusOn) {
			return 1.0f;
		}
		// it goes into a spell's magnitude: a number that is none gives no bonus, never a spell with no strength at all
		const auto real = [](float a_v) { return std::isfinite(a_v) ? std::max(a_v, 0.0f) : 0.0f; };
		if (a_stage == Stage::kSurge) {
			return 1.0f + real(a_t.surgeBonus);
		}
		return 1.0f + real(a_t.bonusPerStage) * static_cast<float>(static_cast<int>(a_stage));
	}

	// the Heat bar cut into four equal pieces (Reticle Arcs draws no other kind), each piece one stage: 0 to 1, a quarter at the line where
	// Warm starts, a half at Hot and three quarters at Overheating, wherever a player set those lines
	[[nodiscard]] inline float StageShare(float a_heat, const Tuning& a_t) noexcept
	{
		const auto at = ThresholdsOf(a_t);
		if (!std::isfinite(a_heat) || a_heat <= 0.0f) {
			return 0.0f;
		}
		float from = 0.0f, piece = 0.0f;
		for (const float line : { at[0], at[1], at[2], kFull }) {
			if (a_heat < line) {
				return (piece + (a_heat - from) / (line - from)) * 0.25f;
			}
			from = std::max(from, line);
			piece += 1.0f;
		}
		return 1.0f;
	}

	// the hand lights' multiplier at a stage: Light growth per stage, Surge counting as a fourth stage
	[[nodiscard]] inline float LightFactor(float a_perStage, Stage a_stage) noexcept
	{
		const float k = std::isfinite(a_perStage) ? std::clamp(a_perStage, 0.0f, 2.0f) : 0.0f;
		return 1.0f + k * static_cast<float>(static_cast<int>(a_stage));
	}

	// ------------------------------------------------------------------ which spells build heat
	struct SpellFacts
	{
		enum class Kind : std::uint8_t
		{
			kSpell,
			kStaff,
			kScroll,
			kPower,  // powers, lesser powers and shouts
			kOther   // potions, poisons, enchantments on weapons, abilities, diseases
		};
		Kind kind{ Kind::kSpell };
		bool healingOrWard{ false };
	};

	struct Counts
	{
		bool healingAndWards{ false };
		bool stavesAndScrolls{ false };
		bool operator==(const Counts&) const = default;
	};

	// a spell counts; a staff or a scroll when they are switched on; a power, shout or anything else never
	[[nodiscard]] inline bool KindCounts(SpellFacts::Kind a_kind, const Counts& a_counts) noexcept
	{
		return a_kind == SpellFacts::Kind::kSpell ||
		       ((a_kind == SpellFacts::Kind::kStaff || a_kind == SpellFacts::Kind::kScroll) && a_counts.stavesAndScrolls);
	}

	[[nodiscard]] inline bool BuildsHeat(const SpellFacts& a_spell, const Counts& a_counts) noexcept
	{
		return KindCounts(a_spell.kind, a_counts) && (!a_spell.healingOrWard || a_counts.healingAndWards);
	}

	// ------------------------------------------------------------------ the two bars
	class Meter
	{
	public:
		enum class State : std::uint8_t
		{
			kBuilding,
			kSurge,
			kCooldown
		};

		// a fire-and-forget cast of a_school costing a_cost; a_element 0 none, 1 fire, 2 frost, 3 shock (Spells.cpp)
		void Cast(const Tuning& a_t, School a_school, float a_cost, int a_element = 0, bool a_dual = false) noexcept
		{
			if (_state != State::kBuilding) {
				return;
			}
			const float gain = CastGain(a_cost);
			AddHeat(a_t, gain * Clamp(a_t.heatPerCast, 0.0f, 10.0f) * (a_dual ? 1.0f + Clamp(a_t.heatDual, 0.0f, 3.0f) : 1.0f), a_element);
			Add(a_t, a_school, gain * Speed(a_t));
			StartIfLet(a_t);
		}

		// a held spell, this frame: a_costPerSecond for a_delta seconds
		void Hold(const Tuning& a_t, School a_school, float a_costPerSecond, float a_delta, int a_element = 0) noexcept
		{
			const float dt = Delta(a_delta);
			if (dt <= 0.0f || _state != State::kBuilding) {
				return;
			}
			const float gain = CastGain(a_costPerSecond) * dt;
			AddHeat(a_t, gain * Clamp(a_t.heatHeld, 0.0f, 20.0f), a_element);
			// a school held the frame before goes on: no switch, though the other hand holds another school (each hand's hold
			// would flip the last school every frame and take the switch loss twice a frame)
			const auto bit = static_cast<std::uint8_t>(1u << (std::min<std::size_t>(static_cast<std::size_t>(a_school), kSchools - 1)));
			Add(a_t, a_school, gain * Speed(a_t) * Clamp(a_t.heldGain, 0.0f, 3.0f), (_heldBefore & bit) == 0);
			_heldNow |= bit;
			StartIfLet(a_t);
		}

		// a spell the caster's ward stopped: a_points of it (the ward's power it took) feed the bar the last school built, no Heat -
		// blocking is not casting. Only while the bar builds; a stopped spell holds the drain off as a cast does
		void Absorb(const Tuning& a_t, float a_points) noexcept
		{
			if (!a_t.wardsFeed || _state != State::kBuilding || !std::isfinite(a_points) || a_points <= 0.0f) {
				return;
			}
			const float gain = a_points * Clamp(a_t.wardFeed, 0.0f, 2.0f);
			if (gain <= 0.0f) {
				return;
			}
			// before any cast the ward feeds its own school's bar (Restoration), so a per-school bar keeps what it fed; blocking is no cast,
			// so the first cast after it is the first: no same-school bonus and no switch loss
			if (!_started) {
				_last = School::kRestoration;
			}
			auto& c = _charge[Index(a_t, _last)];
			c = std::min(c + gain, kFull);
			_sinceCast = 0.0f;
			StartIfLet(a_t);
		}

		// the focus gate, every frame: a_focusing = the key held, or both hands holding a charged spell
		void Focus(const Tuning& a_t, bool a_focusing, float a_delta) noexcept
		{
			const float dt = Delta(a_delta);
			if (!FocusGate(a_t) || a_t.mode == SurgeMode::kOff || _state != State::kBuilding || !Full(a_t) || _heat < BandOf(a_t).low || !a_focusing) {
				_focus = 0.0f;
				return;
			}
			_focus += dt;
			if (_focus >= std::max(a_t.focusSeconds, 0.0f)) {
				Start(a_t);
			}
		}

		// time passing: the cooling and the drain, Surge's and the cooldown's clocks, and Surge starting by itself
		void Tick(const Tuning& a_t, float a_delta) noexcept
		{
			const float dt = Delta(a_delta);
			switch (_state) {
			case State::kSurge:
				_timer -= dt;
				_heat = _heatAtStart * std::clamp(_timer / std::max(_burst, 0.1f), 0.0f, 1.0f);  // spent as power
				if (_timer <= 0.0f) {
					_state = State::kCooldown;
					_timer = std::max(a_t.cooldown, 0.0f);
					_charge.fill(0.0f);
					_heat = 0.0f;
					if (_timer <= 0.0f) {
						_state = State::kBuilding;
					}
				}
				return;
			case State::kCooldown:
				_charge.fill(0.0f);
				_heat = 0.0f;
				_timer -= dt;
				if (_timer <= 0.0f) {
					_state = State::kBuilding;
					_timer = 0.0f;
				}
				return;
			default:
				break;
			}
			_heat *= std::exp(-Clamp(a_t.cool, 0.0f, 5.0f) * Clamp(a_t.heatDown, 0.1f, 5.0f) * dt);
			if (_heat < 0.01f) {
				_heat = 0.0f;
			}
			_sinceCast += dt;
			// the drain, then the gate: Advance ends a step where the grace ends, so a step drains from its start or not at all, and a
			// gate the cooling opens inside a draining step opens after the drain began, as frame-by-frame ticks have it
			if (_sinceCast > std::max(a_t.grace, 0.0f)) {
				const float drop = std::max(a_t.drain, 0.0f) * std::min(dt, _sinceCast - std::max(a_t.grace, 0.0f));
				for (auto& c : _charge) {
					c = std::max(c - drop, 0.0f);
				}
			}
			StartIfLet(a_t);
		}

		// time passing over any span, read at once: Tick in steps no longer than its 0.25 s, each ending at the next boundary
		// (Surge's or the cooldown's end; the Heat falling to the red line with a full bar that goes by itself), so the bars
		// land where frame-by-frame ticks would
		void Advance(const Tuning& a_t, float a_seconds) noexcept
		{
			// once a frame, after the frame's holds: what was held now is what the next frame's holds go on from
			_heldBefore = std::exchange(_heldNow, std::uint8_t{ 0 });
			float left = std::isfinite(a_seconds) ? std::max(a_seconds, 0.0f) : 0.0f;
			for (int guard = 0; left > 0.0f && guard < 100000; ++guard) {
				// a gate already open when the step starts lets Surge go now: the step's cooling must not carry the Heat out of the
				// sweet spot first (a full step and a short one land alike)
				StartIfLet(a_t);
				float step = std::min(left, 0.25f);
				bool  graceEnds = false;
				if (_state != State::kBuilding && _timer > 0.0f) {
					step = std::min(step, _timer);
				} else {
					if (const float t = SecondsToRedLine(a_t); t > 0.0f) {
						step = std::min(step, t);
					}
					// the grace's end is a boundary too: the cooling before it never shares a step with the drain after it, however small the
					// remainder (a gate the cooling opens first lets Surge go before any drain)
					if (const float grace = std::max(a_t.grace, 0.0f) - _sinceCast; _state == State::kBuilding && grace > 0.0f && grace <= step) {
						step = grace;
						graceEnds = true;
					}
				}
				Tick(a_t, step);
				if (graceEnds && _state == State::kBuilding) {
					// at 3 s a float cannot add a remainder of a few microseconds: the grace's end is set exactly, so the walk moves on
					_sinceCast = std::max(_sinceCast, std::max(a_t.grace, 0.0f));
				}
				left -= step;
			}
		}

		// a pass that sleeps between changes (Meters.cpp): how long until the bar shown or the Heat moves a whole point, the grace
		// ends or Surge may start by itself - at most a second; 0 outside the building state (its clocks show every frame)
		[[nodiscard]] float SecondsToNextChange(const Tuning& a_t) const noexcept
		{
			if (_state != State::kBuilding) {
				return 0.0f;
			}
			float       wait = 1.0f;
			const float grace = std::max(a_t.grace, 0.0f);
			const float drain = std::max(a_t.drain, 0.0f);
			const float shown = Charge(a_t);
			if (_sinceCast < grace) {
				wait = std::min(wait, grace - _sinceCast);
			} else if (drain > 0.0f && shown >= kFull) {
				// a full bar shows READY: the first drop below full ends that, the next frame, not a whole point later
				return 0.01f;
			} else if (drain > 0.0f && shown > 0.0f) {
				const float part = shown - std::floor(shown);
				wait = std::min(wait, (part > 0.0f ? part : 1.0f) / drain);
			}
			const float k = Clamp(a_t.cool, 0.0f, 5.0f) * Clamp(a_t.heatDown, 0.1f, 5.0f);
			if (_heat > 0.0f && k > 0.0f) {
				// exactly on a whole point (a stage line among them): the next frame's cooling crosses it - no sleep past it
				if (_heat == std::ceil(_heat)) {
					return 0.01f;  // under the pass's 0.05 s sleep floor (Meters.cpp): it runs the next frame
				}
				const float next = std::max(std::ceil(_heat) - 1.0f, 0.01f);
				if (_heat > next) {
					wait = std::min(wait, std::log(_heat / next) / k);
				}
				// a stage line between whole points (Warm at 25.5): woken when the cooling crosses it
				for (const float line : ThresholdsOf(a_t)) {
					// exactly on such a line: the next frame's cooling crosses it, as at a whole point
					if (line > 0.0f && _heat == line) {
						return 0.01f;
					}
					if (line > 0.0f && _heat > line && line > next) {
						wait = std::min(wait, std::log(_heat / line) / k);
					}
				}
			}
			if (const float red = SecondsToRedLine(a_t); red > 0.0f) {
				wait = std::min(wait, red);
			}
			// the red-zone mark the meter shows (redZone) ends when the cooling crosses the red line, whether or not Surge waits on it
			// exactly on the line the mark is shown (RedZone is >=): the next frame's cooling ends it, so the wait is that short
			if (const float red = BandOf(a_t).red; red > 0.0f && _heat >= red && k > 0.0f) {
				wait = std::min(wait, std::log(_heat / red) / k + 1e-4f);
			}
			return std::max(wait, 0.0f);
		}

		// the Surge key
		Release PressKey(const Tuning& a_t) noexcept
		{
			if (a_t.mode != SurgeMode::kKey || _state != State::kBuilding || !Full(a_t)) {
				return Release::kNotReady;
			}
			switch (Gated(a_t)) {
			case GateNow::kOpen:
				Start(a_t);
				return Release::kStarted;
			case GateNow::kCold:
				return Release::kCold;
			case GateNow::kFocus:
				return Release::kFocus;
			default:
				break;
			}
			if (a_t.gate == Gate::kVent) {
				_waiting = true;
				return Release::kWaiting;
			}
			if (!a_t.misfire) {
				return Release::kHot;
			}
			_heat = std::max(_heat - std::max(a_t.misfireDrop, 0.0f), 0.0f);
			++_misfires;
			return Release::kMisfire;
		}

		// ---- reading it
		[[nodiscard]] State  Now() const noexcept { return _state; }
		[[nodiscard]] float  Timer() const noexcept { return _timer; }
		[[nodiscard]] School Last() const noexcept { return _last; }
		[[nodiscard]] float  HeatNow() const noexcept { return _heat; }
		[[nodiscard]] float  FocusHeld() const noexcept { return _focus; }
		[[nodiscard]] int    Misfires() const noexcept { return _misfires; }
		[[nodiscard]] bool   Waiting() const noexcept { return _waiting; }
		// the charge a spell of a_school builds (the shared bar, or its school's)
		[[nodiscard]] float ChargeOf(const Tuning& a_t, School a_school) const noexcept { return _charge[Index(a_t, a_school)]; }
		// the charge the bar shows: the shared bar, or the last school's
		[[nodiscard]] float Charge(const Tuning& a_t) const noexcept { return _charge[Index(a_t, _last)]; }
		// full and waiting to go (the gate decides when)
		[[nodiscard]] bool    Ready(const Tuning& a_t) const noexcept { return a_t.mode != SurgeMode::kOff && _state == State::kBuilding && Full(a_t); }
		[[nodiscard]] bool    RedZone(const Tuning& a_t) const noexcept { return _state == State::kBuilding && _heat >= BandOf(a_t).red; }
		[[nodiscard]] GateNow Gated(const Tuning& a_t) const noexcept
		{
			if (!a_t.heatGate) {
				return GateNow::kOpen;
			}
			const auto band = BandOf(a_t);
			if (a_t.gate == Gate::kVent) {
				return _heat >= band.red ? GateNow::kHot : GateNow::kOpen;
			}
			if (_heat < band.low) {
				return GateNow::kCold;
			}
			if (a_t.gate == Gate::kFocus) {
				return _focus >= std::max(a_t.focusSeconds, 0.0f) ? GateNow::kOpen : GateNow::kFocus;
			}
			return _heat >= band.red ? GateNow::kHot : GateNow::kOpen;
		}
		// the stage now: the Heat's, Surge while it lasts, Cold in the cooldown
		[[nodiscard]] Stage StageNow(const Tuning& a_t) const noexcept
		{
			return _state == State::kSurge ? Stage::kSurge : _state == State::kCooldown ? Stage::kCold :
			                                                                              StageAt(a_t, _heat);
		}

		// a spell's magnitude multiplier now
		[[nodiscard]] float Bonus(const Tuning& a_t) const noexcept
		{
			if (_state == State::kCooldown) {
				return a_t.weaker ? 1.0f - std::clamp(a_t.weakerBy, 0.0f, 0.9f) : 1.0f;
			}
			return StageBonus(a_t, StageNow(a_t));
		}

		// how fast magicka regenerates now, as a fraction of normal
		[[nodiscard]] float MagickaRegen(const Tuning& a_t) const noexcept
		{
			return _state == State::kCooldown && a_t.slowMagicka ? std::clamp(a_t.slowMagickaTo, 0.0f, 1.0f) : 1.0f;
		}

		// nothing going on: no charge, no heat, no Surge, no cooldown
		[[nodiscard]] bool Idle() const noexcept
		{
			return _state == State::kBuilding && _heat <= 0.0f && std::ranges::all_of(_charge, [](float c) { return c <= 0.0f; });
		}

		// ---- the bench: set the charge or the heat, force a stage or Surge
		void SetCharge(const Tuning& a_t, float a_charge) noexcept
		{
			Build();
			_charge[Index(a_t, _last)] = Fraction(a_charge);
			_sinceCast = 0.0f;
		}
		void SetHeat(float a_heat) noexcept
		{
			Build();
			_heat = Fraction(a_heat);
		}
		void ForceStage(const Tuning& a_t, Stage a_stage) noexcept
		{
			if (a_stage == Stage::kSurge) {
				SetCharge(a_t, kFull);
				Start(a_t);
				return;
			}
			SetHeat(a_stage == Stage::kCold ? 0.0f : StageThreshold(a_t, a_stage));
		}
		void Reset() noexcept { *this = Meter{}; }

	private:
		[[nodiscard]] static float       Clamp(float a_v, float a_lo, float a_hi) noexcept { return std::isfinite(a_v) ? std::clamp(a_v, a_lo, a_hi) : a_lo; }
		[[nodiscard]] static float       Delta(float a_delta) noexcept { return std::isfinite(a_delta) ? std::clamp(a_delta, 0.0f, 0.25f) : 0.0f; }
		[[nodiscard]] static float       Fraction(float a_v) noexcept { return std::isfinite(a_v) ? std::clamp(a_v, 0.0f, kFull) : 0.0f; }
		[[nodiscard]] static float       Speed(const Tuning& a_t) noexcept { return std::isfinite(a_t.gain) ? std::clamp(a_t.gain, 0.0f, 5.0f) : 1.0f; }
		[[nodiscard]] static bool        FocusGate(const Tuning& a_t) noexcept { return a_t.heatGate && a_t.gate == Gate::kFocus; }
		[[nodiscard]] static std::size_t Index(const Tuning& a_t, School a_school) noexcept
		{
			return a_t.perSchool ? std::min<std::size_t>(static_cast<std::size_t>(a_school), kSchools - 1) : 0;
		}
		[[nodiscard]] static float StageThreshold(const Tuning& a_t, Stage a_stage) noexcept
		{
			const auto at = ThresholdsOf(a_t);
			const auto i = static_cast<std::size_t>(a_stage);
			return i == 0 ? 0.0f : i <= at.size() ? at[i - 1] :
			                                        kFull;
		}
		// a full bar that goes by itself waits for the Heat to cool below the red line: how long that takes, 0 when nothing waits
		[[nodiscard]] float SecondsToRedLine(const Tuning& a_t) const noexcept
		{
			const bool  wants = a_t.mode == SurgeMode::kAutomatic || (_waiting && a_t.mode == SurgeMode::kKey);
			const float red = BandOf(a_t).red;
			if (_state != State::kBuilding || !wants || !Full(a_t) || !a_t.heatGate || FocusGate(a_t) || !(red > 0.0f) || _heat < red) {
				return 0.0f;
			}
			const float k = Clamp(a_t.cool, 0.0f, 5.0f) * Clamp(a_t.heatDown, 0.1f, 5.0f);
			return k > 0.0f ? std::log(_heat / red) / k + 1e-4f : 0.0f;
		}

		// full = the bar the HUD shows (the shared bar, or the last school's), so READY never shows over a partly filled bar
		[[nodiscard]] bool Full(const Tuning& a_t) const noexcept { return _charge[Index(a_t, _last)] >= kFull; }

		void Build() noexcept
		{
			if (_state != State::kBuilding) {
				_state = State::kBuilding;
				_timer = 0.0f;
			}
		}

		// Surge by itself: automatic, or a vent-gate press waiting for the heat to fall below the red line
		void StartIfLet(const Tuning& a_t) noexcept
		{
			if (_state != State::kBuilding || !Full(a_t)) {
				_waiting = false;
				return;
			}
			const bool wants = a_t.mode == SurgeMode::kAutomatic || (_waiting && a_t.mode == SurgeMode::kKey);
			if (wants && !FocusGate(a_t) && Gated(a_t) == GateNow::kOpen) {
				Start(a_t);
			}
		}

		void Start(const Tuning& a_t) noexcept
		{
			_state = State::kSurge;
			_burst = std::max(a_t.burst, 0.1f);
			_timer = _burst;
			_heatAtStart = _heat;
			_focus = 0.0f;
			_waiting = false;
			_charge.fill(0.0f);
			_charge[0] = kFull;  // shown full while it lasts (the shared bar, or the last school's)
			_charge[Index(a_t, _last)] = kFull;
		}

		void AddHeat(const Tuning& a_t, float a_heat, int a_element) noexcept
		{
			const bool  same = a_element != 0 && a_element == _element;
			const float add = a_heat * Clamp(a_t.heatUp, 0.0f, 5.0f) * (same ? 1.0f + Clamp(a_t.heatSameElement, 0.0f, 3.0f) : 1.0f);
			if (std::isfinite(add) && add > 0.0f) {
				_heat = std::min(_heat + add, kFull);
			}
			if (a_element != 0) {
				_element = a_element;
			}
		}

		void Add(const Tuning& a_t, School a_school, float a_gain, bool a_switchCosts = true) noexcept
		{
			if (!std::isfinite(a_gain) || a_gain <= 0.0f) {
				return;
			}
			auto& c = _charge[Index(a_t, a_school)];
			if (_started && a_school != _last && a_switchCosts) {
				// another school: the bar it was building loses charge, once, before this cast adds any
				auto& before = _charge[Index(a_t, _last)];
				before = std::max(before - std::max(a_t.switchLoss, 0.0f), 0.0f);
			}
			const bool same = _started && a_school == _last;
			c = std::min(c + a_gain * (same ? 1.0f + std::max(a_t.sameSchool, 0.0f) : 1.0f), kFull);
			_last = a_school;
			_started = true;
			_sinceCast = 0.0f;
		}

		std::array<float, kSchools> _charge{};
		float                       _heat{ 0.0f };
		int                         _element{ 0 };
		School                      _last{ School::kNone };
		bool                        _started{ false };
		float                       _sinceCast{ 0.0f };
		State                       _state{ State::kBuilding };
		float                       _timer{ 0.0f };
		float                       _burst{ 6.0f };
		float                       _heatAtStart{ 0.0f };
		float                       _focus{ 0.0f };
		bool                        _waiting{ false };
		int                         _misfires{ 0 };
		std::uint8_t                _heldNow{ 0 };     // the schools held this frame (a bit each)
		std::uint8_t                _heldBefore{ 0 };  // ... and the frame before
	};

	// ------------------------------------------------------------------ a pass woken after a timed sleep (Meters.cpp)
	// the span since the pass last ran, split: the part slept, which the bars only cool and drain through (Meter::Advance), and
	// this frame's own time, which a held spell, the focus and the frame's effects take - never the whole slept span
	struct Wake
	{
		float slept{ 0.0f };
		float frame{ 0.0f };
	};
	[[nodiscard]] inline Wake SplitWake(float a_span, float a_frame) noexcept
	{
		const float frame = std::isfinite(a_frame) ? std::clamp(a_frame, 0.0f, 0.25f) : 0.0f;
		const float span = std::isfinite(a_span) ? std::max(a_span, 0.0f) : 0.0f;
		return { std::clamp(span - frame, 0.0f, 60.0f), frame };
	}

	// ------------------------------------------------------------------ a held ward's spent power (Meters.cpp, the ward feed)
	// the ward power spent so far against the mark the pass last read: what to feed the Surge bar and the new mark. A mark of -1
	// (nothing read since the ward came up or the load) feeds nothing; an unreadable value feeds nothing and resets the mark
	struct WardRead
	{
		float feed{ 0.0f };
		float mark{ -1.0f };
	};
	[[nodiscard]] inline WardRead WardSpent(float a_mark, float a_taken) noexcept
	{
		if (!std::isfinite(a_taken)) {
			return {};
		}
		const float taken = std::max(a_taken, 0.0f);
		return { a_mark >= 0.0f && taken > a_mark ? taken - a_mark : 0.0f, taken };
	}

	// ------------------------------------------------------------------ slow magicka, without changing anything that lasts
	// During the cooldown, part of each frame's natural regeneration is taken back. What the game itself gives in that time is worked out
	// from its own numbers: the pool, the rate (percent of it a second), the rate's multiplier (percent) and, in a fight, the game's own
	// share of it. Nothing on the actor is changed for longer than a frame, so a crash or a load leaves nothing behind.
	[[nodiscard]] inline float NaturalRegen(float a_pool, float a_rate, float a_rateMult, float a_combat, float a_seconds) noexcept
	{
		const auto real = [](float a_v) { return std::isfinite(a_v) ? std::max(a_v, 0.0f) : 0.0f; };
		return real(a_pool) * real(a_rate) / 100.0f * real(a_rateMult) / 100.0f * real(a_combat) * real(a_seconds);
	}

	// how much of a rise to take back: never more than the rise seen nor than regeneration gives (a_natural), so what a potion or a spell
	// restores beside it stays whole, however it is spread over time
	[[nodiscard]] inline float TakeBack(float a_before, float a_now, float a_natural, float a_regen) noexcept
	{
		if (!std::isfinite(a_before) || !std::isfinite(a_now) || !std::isfinite(a_natural) || !std::isfinite(a_regen) || a_regen >= 1.0f) {
			return 0.0f;
		}
		const float rise = std::clamp(a_now - a_before, 0.0f, std::max(a_natural, 0.0f));
		return rise * (1.0f - std::clamp(a_regen, 0.0f, 1.0f));
	}
}
