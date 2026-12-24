// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The part of Crossfire that knows nothing about the game: the shapes a projectile is tested as, finding which ones
// touched during a frame, what a touch does (the reaction table and the strength contest), spell struggles (who may
// lock, how hard each side pushes, the contest over time and where the meeting point is), and the settings files.
// It includes no game header, so tests/ builds and runs it on its own (see tests/run.sh) - everything here is tested
// there, the game-facing files only feed it.

#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace Crossfire::Core
{
	// ------------------------------------------------------------------ vectors (game units; z is up)
	struct Vec3
	{
		float x{ 0.0f }, y{ 0.0f }, z{ 0.0f };

		friend constexpr Vec3 operator+(Vec3 a, Vec3 b) noexcept { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
		friend constexpr Vec3 operator-(Vec3 a, Vec3 b) noexcept { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
		friend constexpr Vec3 operator*(Vec3 a, float s) noexcept { return { a.x * s, a.y * s, a.z * s }; }
		friend constexpr Vec3 operator*(float s, Vec3 a) noexcept { return a * s; }
		friend constexpr bool operator==(const Vec3&, const Vec3&) = default;
	};

	[[nodiscard]] constexpr float Dot(Vec3 a, Vec3 b) noexcept { return a.x * b.x + a.y * b.y + a.z * b.z; }
	[[nodiscard]] float           Length(Vec3 a) noexcept;
	[[nodiscard]] bool            Finite(Vec3 a) noexcept;
	[[nodiscard]] Vec3            Lerp(Vec3 a, Vec3 b, float t) noexcept;

	// the direction a reference faces from its rotation (radians): x is pitch, positive looking down; z is heading,
	// clockwise from north (+y). Heading 0 pitch 0 is (0, 1, 0).
	[[nodiscard]] Vec3 DirectionFromAngles(float a_pitch, float a_heading) noexcept;

	// A path as UTF-8 text. path::string() converts to the ANSI code page on Windows and throws for a name that code page
	// cannot show (a Japanese file name on a Western system); this cannot.
	[[nodiscard]] std::string PathText(const std::filesystem::path& a_path);

	// distance from a point to the segment a-b (a == b is a point)
	[[nodiscard]] float DistancePointSegment(Vec3 p, Vec3 a, Vec3 b) noexcept;

	// ------------------------------------------------------------------ auto lock (ClashAim.cpp): a bolt turned at launch toward
	// its target and in flight toward an oncoming enemy spell - the way of turning a projectile is True Directional Movement's
	// (Ershin, GPL-3.0)
	[[nodiscard]] Vec3 UnitOf(Vec3 a) noexcept;  // a zero vector stays zero

	struct Angles
	{
		float pitch{ 0.0f }, heading{ 0.0f };
	};
	[[nodiscard]] Angles AnglesFromDirection(Vec3 a_dir) noexcept;  // DirectionFromAngles' inverse

	// `a_dir` turned toward `a_want` by at most `a_maxTurn` radians; both unit, so is the result
	[[nodiscard]] Vec3 TurnToward(Vec3 a_dir, Vec3 a_want, float a_maxTurn) noexcept;

	// the launch lock: the way from `a_from` to `a_aim` when that lies within `a_cone` radians of `a_dir` and `a_range` units
	[[nodiscard]] std::optional<Vec3> LockDirection(Vec3 a_from, Vec3 a_dir, Vec3 a_aim, float a_cone, float a_range) noexcept;

	// a spread of bolts turned as one fan: the middle of their ways (unit), and one way turned by the turn that takes `a_from` to `a_to`,
	// so each bolt keeps its own place beside the others
	[[nodiscard]] Vec3 MiddleOf(std::span<const Vec3> a_dirs) noexcept;  // a zero vector for none, or for ways that cancel out
	[[nodiscard]] Vec3 TurnWith(Vec3 a_dir, Vec3 a_from, Vec3 a_to) noexcept;

	// A flying at B and B at A, nearly head on (each within `a_cone` radians of the line between them) and closer than
	// `a_range`: A's new way, turned toward B by at most `a_maxTurn` radians
	[[nodiscard]] std::optional<Vec3> SteerInto(Vec3 a_posA, Vec3 a_dirA, Vec3 a_posB, Vec3 a_dirB, float a_range, float a_cone,
		float a_maxTurn) noexcept;

	// the rotation that points a model's forward axis (+y) along `a_dir` with no roll, as its three columns
	struct Basis
	{
		Vec3 right, forward, up;
	};
	[[nodiscard]] Basis LookBasis(Vec3 a_dir) noexcept;

	// ------------------------------------------------------------------ what a projectile is, for Crossfire
	enum class Element : std::uint8_t
	{
		kFire,
		kFrost,
		kShock,
		kPoison,
		kArcane,    // any other hostile magic
		kPhysical,  // arrows, bolts, thrown ammo without an elemental enchantment
		kForce,     // a shout's cone with no element of its own (Unrelenting Force and its like)
		kTotal
	};
	inline constexpr std::size_t kElements = static_cast<std::size_t>(Element::kTotal);

	[[nodiscard]] std::string_view ElementName(Element a_element) noexcept;
	[[nodiscard]] bool             ParseElement(std::string_view a_text, Element& a_out) noexcept;  // case-insensitive

	// the shape a projectile is tested as. A sphere moves during the frame (from its position last frame to this one);
	// the others are where they are this frame. A cone is a sphere whose radius grows with the distance it has gone.
	enum class Shape : std::uint8_t
	{
		kSphere,   // missiles, arrows, lobbed grenades, each particle of a spray, a cone
		kBeam,     // a lightning bolt: a capsule from its origin to where it ends
		kBarrier,  // a wall spell: an upright rectangle, its base on the ground
	};

	struct Body
	{
		std::uint32_t id{ 0 };       // the projectile's handle; unique among the bodies of a frame
		std::uint32_t shooter{ 0 };  // who fired it (0: nobody - a trap)
		Shape         shape{ Shape::kSphere };
		Element       element{ Element::kArcane };
		bool          immune{ false };    // beams, walls and cones are never destroyed by a clash
		bool          lockable{ false };  // a stream that may lock in a spell struggle
		bool          bolt{ false };      // a one-shot bolt with BoltsMeet on: two of them are paired though both are immune
		float         radius{ 0.0f };
		float         reach{ 0.0f };  // a flying bolt: radius it adds when it meets another flying head on (HeadOnCatch)
		float         strength{ 0.0f };
		Vec3          from, to;           // sphere: last frame -> this frame; beam: start -> end; barrier: `from` is the base centre
		Vec3          across;             // barrier only: unit, horizontal, along the wall
		float         halfWidth{ 0.0f };  // barrier only
		float         height{ 0.0f };     // barrier only
	};

	[[nodiscard]] bool Valid(const Body& a_body) noexcept;  // finite, sane sizes; anything else is left out of the frame

	struct Box
	{
		Vec3 lo, hi;
	};
	[[nodiscard]] Box Bounds(const Body& a_body) noexcept;

	// a projectile that went this far in this many seconds lies still (an arrow in a wall, a lobbed spell on the ground): under 30 units a
	// second, whatever the frame rate
	[[nodiscard]] bool LiesStill(float a_moved, float a_seconds) noexcept;

	// two flying spheres, both with reach, moving within acos(a_cos) of straight at each other, `b` ahead of `a`
	[[nodiscard]] bool     HeadOn(const Body& a, const Body& b, float a_cos) noexcept;
	inline constexpr float kHeadOnReach = 40.0f;  // units each flying bolt adds at HeadOnCatch 100 %

	// When during the frame (0..1) two bodies first touch, and where. False: they did not. Two bolts flying head on (HeadOn,
	// a_headOnCos = the cosine of HeadOnCone; above 1 never) touch with their reach added to their radii.
	struct Touch
	{
		float t{ 0.0f };
		Vec3  point;
	};
	[[nodiscard]] bool FirstTouch(const Body& a, const Body& b, Touch& a_out, float a_headOnCos = 2.0f) noexcept;

	// distance from a point to a barrier's rectangle
	[[nodiscard]] float DistancePointBarrier(Vec3 p, const Body& a_barrier) noexcept;

	struct Contact
	{
		std::size_t a{ 0 }, b{ 0 };  // indices into the bodies passed in; a < b
		Touch       touch;
	};

	// Every pair that touched this frame and may interact, earliest first (ties by index, so a frame is reproducible).
	// `a_mayInteract(i, j)` is asked only for pairs whose boxes overlap; two immune bodies are never paired, unless both
	// are lockable (two held beams meeting can start a struggle, though neither can be destroyed). Bodies that are not
	// Valid() are skipped. `a_out` is cleared first and at most `a_max` contacts are kept (the earliest).
	template <class F>
	void FindContacts(std::span<const Body> a_bodies, F&& a_mayInteract, std::size_t a_max, std::vector<Contact>& a_out, float a_headOnCos = 2.0f);

	// two bodies something could come of: not two that nothing destroys, unless both may lock or both are one-shot bolts
	[[nodiscard]] constexpr bool MayMeet(const Body& a, const Body& b) noexcept
	{
		return !a.immune || !b.immune || (a.lockable && b.lockable) || (a.bolt && b.bolt);
	}
	// whether any two of them could ever meet, by the same questions FindContacts asks and wherever they are: with none, the pass may
	// rest though things fly (one caster's two hands, a wall and its caster's own spray, friends side by side)
	template <class F>
	[[nodiscard]] bool AnyMayMeet(std::span<const Body> a_bodies, F&& a_mayInteract)
	{
		for (std::size_t i = 0; i < a_bodies.size(); ++i) {
			for (std::size_t j = i + 1; j < a_bodies.size(); ++j) {
				if (MayMeet(a_bodies[i], a_bodies[j]) && a_mayInteract(i, j)) {
					return true;
				}
			}
		}
		return false;
	}

	// ------------------------------------------------------------------ what a touch does
	enum class Action : std::uint8_t
	{
		kPass,        // nothing
		kClash,       // the strength contest (below)
		kAnnihilate,  // both go, whatever their strength
		kWins,        // the first element destroys the second and goes on untouched
		kLoses,       // the other way round
	};
	[[nodiscard]] std::string_view ActionName(Action a_action) noexcept;
	[[nodiscard]] bool             ParseAction(std::string_view a_text, Action& a_out) noexcept;
	[[nodiscard]] constexpr Action Mirror(Action a) noexcept
	{
		return a == Action::kWins ? Action::kLoses : a == Action::kLoses ? Action::kWins :
		                                                                   a;
	}

	using Table = std::array<std::array<Action, kElements>, kElements>;
	[[nodiscard]] Table DefaultTable() noexcept;
	void                SetReaction(Table& a_table, Element a, Element b, Action a_action) noexcept;  // and the mirror

	struct Outcome
	{
		bool  happened{ false };  // anything changed
		bool  killA{ false }, killB{ false };
		float strengthA{ 0.0f }, strengthB{ 0.0f };  // what each has left (unchanged unless weakened)
	};
	// one side of a clash. Immune: a beam or a wall, which no clash destroys or weakens
	struct Contender
	{
		Element element{};
		float   strength{ 0.0f };
		bool    immune{ false };
	};

	// The clash: when one side is at least `a_ratio` times the other it destroys it and goes on, less the loser's
	// strength when `a_weaken`; otherwise both go. An immune side is never destroyed or weakened; it can still destroy.
	[[nodiscard]] Outcome Resolve(const Table& a_table, float a_ratio, bool a_weaken, Contender a, Contender b) noexcept;

	// ------------------------------------------------------------------ strength
	enum class Kind : std::uint8_t
	{
		kSpell,   // a missile or lobbed spell, staff or scroll
		kStream,  // one particle of a spray (Flames, Frostbite, Sparks is a beam)
		kArrow,
		kVoice,  // a shout's own projectile
		kBeam,
		kBarrier,
		kCone,
	};

	struct Tuning
	{
		float streamShare{ 0.15f };     // a spray particle's share of its spell's cost
		float arrowScale{ 2.0f };       // strength per point of an arrow's damage
		float shoutStrength{ 200.0f };  // every shout projectile, whatever it costs (shouts cost no magicka)
		float minSpellStrength{ 5.0f };
	};

	// a_cost: the spell's base magicka cost; a_power: the projectile's power (dual casting raises it); a_damage: an
	// arrow's damage. Never below 0.01 and always finite.
	[[nodiscard]] float BaseStrength(Kind a_kind, float a_cost, float a_power, float a_damage, const Tuning& a_tuning) noexcept;

	// a held stream's whole strength, all of its spell's cost: what sizes a struggle's design. BaseStrength counts a spray as one
	// particle of it (StreamShare), which is right for a clash and made nearly every lock's design the least size
	[[nodiscard]] float StreamStrength(float a_cost, float a_power, const Tuning& a_tuning) noexcept;

	// how big a cone is once it has gone `a_travelled` units
	[[nodiscard]] float ConeRadius(float a_initial, float a_travelled, float a_tangent) noexcept;

	// ------------------------------------------------------------------ the per-frame decisions ClashPass.cpp makes
	struct Config;

	// a projectile's size for Crossfire: its own collision radius scaled, plus the aim assist, within the limits
	// a_grows: a shout's cone, which keeps growing as it goes: not held at MaxRadius
	[[nodiscard]] float Radius(float a_own, const Config& a_config, bool a_grows = false) noexcept;

	// along a wall spell facing `a_heading` (radians): horizontal, unit, square to the way it faces
	[[nodiscard]] Vec3 BarrierAcross(float a_heading) noexcept;

	// where a projectile seen for the first time was a frame ago: back along its velocity (`a_velocity`, or
	// `a_fallback` when that is nothing), never further back than it has flown (`a_travelled`, ignored if not finite)
	[[nodiscard]] Vec3 Backtrack(Vec3 a_now, Vec3 a_velocity, Vec3 a_fallback, float a_delta, float a_travelled) noexcept;

	// two handles as one key, the same whichever comes first: a pair of projectiles, or of shooters
	[[nodiscard]] constexpr std::uint64_t PairKey(std::uint32_t a, std::uint32_t b) noexcept
	{
		return (std::uint64_t{ std::min(a, b) } << 32) | std::max(a, b);
	}

	// may two projectiles clash at all? `a_hostile` is only asked when both shooters are actors and allies are ignored
	struct Shooters
	{
		std::uint32_t a{ 0 }, b{ 0 };  // handles; 0 is nobody
		bool          playerA{ false }, playerB{ false };
		bool          actorA{ false }, actorB{ false };
		bool          allyA{ false }, allyB{ false };  // no enemy of the player's when it was fired, and its caster gone since
	};
	template <class F>
	[[nodiscard]] bool MayInteract(const Shooters& a_s, int a_who, bool a_ignoreAllies, F&& a_hostile)
	{
		if (a_s.a == a_s.b) {
			return false;  // one shooter's own projectiles, or two with nobody behind them (traps)
		}
		if (a_who == 1 && !a_s.playerA && !a_s.playerB) {
			return false;
		}
		if (a_ignoreAllies && a_s.actorA && a_s.actorB) {
			return a_hostile();
		}
		return !(a_ignoreAllies && ((a_s.allyA && a_s.playerB) || (a_s.allyB && a_s.playerA)));
	}

	// what a weakened projectile's power (and an arrow's damage) is multiplied by
	[[nodiscard]] float DamageScale(float a_before, float a_after) noexcept;

	// ------------------------------------------------------------------ which element a spell is
	struct MagicFacts
	{
		std::span<const std::string_view> keywords;  // the effect's keywords' editor IDs
		std::string_view                  resist;    // the effect's resist value: "ResistFire", "ResistFrost", ...
		bool                              voice{ false };
		bool                              cone{ false };
	};
	// First the keyword lists, element by element in order, then the resist value, then a voice cone is Force;
	// anything else is Arcane.
	[[nodiscard]] Element Classify(const MagicFacts& a_facts, const std::array<std::vector<std::string>, kElements>& a_keywords) noexcept;

	// ------------------------------------------------------------------ how a clash looks (the art only; who wins stays the Element's)
	enum class Look : std::uint8_t
	{
		kFire,
		kFrost,
		kShock,
		kPoison,
		kWater,
		kBlood,
		kSun,
		kAstral,
		kShadow,
		kNecrotic,
		kWind,
		kEarth,
		kArcane,
		kAbsorb,
		kPhysical,
		kForce,
		kTotal
	};
	inline constexpr std::size_t   kLooks = static_cast<std::size_t>(Look::kTotal);
	[[nodiscard]] std::string_view LookName(Look a_look) noexcept;

	struct Rgb
	{
		std::uint8_t r{ 0 }, g{ 0 }, b{ 0 };
	};
	// a design's own color: its tint and its light's for a spell with no light of its own (an arrow, a plain bolt)
	[[nodiscard]] Rgb LookTint(Look a_look) noexcept;
	// a clash's design against the stronger spell's strength: a Firebolt's 41 is 1, a Fireball's 133 a third bigger
	[[nodiscard]] float DesignSize(float a_strength) noexcept;
	// the ground clash: what the surface a spell strikes is made of, by the game's material id (MaterialIDs.h)
	enum class Surface : std::uint8_t
	{
		kPlain,
		kStone,
		kSnow,
		kWater,
		kWood
	};
	[[nodiscard]] Surface SurfaceOf(std::uint32_t a_materialId) noexcept;
	// the surface's answer: the design whose pieces match it, in the surface's own color (never the spell's)
	struct SurfaceDesign
	{
		bool any{ false };
		Look look{ Look::kEarth };
		bool steam{ false };  // the Steam pair's design, not a look's own
		Rgb  color{ 255, 255, 255 };
	};
	[[nodiscard]] SurfaceDesign SurfaceDesignOf(Surface a_surface, Look a_spell) noexcept;
	// a ground burst's size against a mid-air clash's: small, and bigger in Surge
	[[nodiscard]] float GroundSize(bool a_surge) noexcept;

	// which of the four hand-effect shapes a look wears: 0 magic motes, 1 embers and flame, 2 ice glints and mist, 3 arcs and sparks
	[[nodiscard]] constexpr std::size_t HandShape(Look a_look) noexcept
	{
		switch (a_look) {
		case Look::kFire:
		case Look::kSun:
			return 1;
		case Look::kFrost:
		case Look::kWater:
		case Look::kWind:
			return 2;
		case Look::kShock:
			return 3;
		default:
			return 0;
		}
	}

	struct LookFacts
	{
		Element                           element{ Element::kArcane };
		std::span<const std::string_view> keywords;  // the effect's keywords' editor IDs
		std::string_view                  words;     // the effect's, spell's and projectile's names and IDs and its model path
		bool                              arrow{ false };
		bool                              absorb{ false };
		bool                              resistsMagic{ false };
		std::optional<Rgb>                light;  // the effect's light
	};
	// The game's and the overhauls' element tags, then words in the names and model path, then its element, then the
	// hue of its light - the order a census of the overhauls' spells was sorted by.
	[[nodiscard]] Look             LookOf(const LookFacts& a_facts) noexcept;
	[[nodiscard]] std::string_view FileOf(std::string_view a_path) noexcept;  // the part after the last \ or /

	// one pair design: the two looks it was made for (the first one's caster behind it) and its mesh's name
	struct PairDesign
	{
		Look             a{ Look::kFire };
		Look             b{ Look::kFire };
		std::string_view name{};
	};
	[[nodiscard]] std::span<const PairDesign> PairDesigns() noexcept;
	// true when a design for these two was made with a's caster behind it (or it has no direction to keep)
	[[nodiscard]] bool PairFromFirst(Look a, Look b) noexcept;
	// the pair design these two looks meet in, from PairDesigns' table (Steam for fire with frost, Scald for fire with water, ...),
	// in either order; the same spell meeting itself: Resonance. Empty when the table has none
	[[nodiscard]] std::string_view PairOf(Look a, Look b, bool a_sameSpell) noexcept;

	// How a block of a clash mesh (or a hand effect) takes the spell's light color - the contract with the mesh builder: a block
	// named "...Hot" goes toward white, "...Pale" mostly white, "...Own" keeps its own (a full-color texture), a white one
	// takes the color as it is, any other keeps its own.
	enum class TintMode : std::uint8_t
	{
		kKeep,
		kColor,
		kHot,
		kPale
	};
	[[nodiscard]] TintMode             TintModeOf(std::string_view a_block, float a_red, float a_green, float a_blue) noexcept;
	[[nodiscard]] std::array<float, 3> Tinted(Rgb a_light, TintMode a_mode) noexcept;  // brightest channel 1
	// the ground clash's surface answer: a block of matter (blended - stones, splinters, dust) that would keep its own color
	// takes the surface's color as it is, its brightness kept, so stone reads grey and wood brown; a glowing block is tinted
	[[nodiscard]] bool                 SurfaceMatter(std::string_view a_block, TintMode a_mode, bool a_blended) noexcept;
	[[nodiscard]] std::array<float, 3> Matter(Rgb a_surface, float a_red, float a_green, float a_blue) noexcept;

	// ------------------------------------------------------------------ limits on explosions
	// At most `a_perFrame` explosions a frame, and none for the same key (a pair of shooters) within `a_cooldown`
	// seconds of the last, so two sprays meeting do not spawn one explosion per particle.
	class Limiter
	{
	public:
		void               BeginFrame(double a_now, int a_perFrame, float a_cooldown) noexcept;
		[[nodiscard]] bool Allow(std::uint64_t a_key);
		// a_count bursts placed this frame by another path (the ground art) come off the frame's budget
		void                      Spend(int a_count) noexcept { _left = (std::max)(_left - (std::max)(a_count, 0), 0); }
		[[nodiscard]] std::size_t Remembered() const noexcept { return _last.size(); }

	private:
		std::unordered_map<std::uint64_t, double> _last;
		double                                    _now{ 0.0 };
		double                                    _lastPrune{ 0.0 };
		float                                     _cooldown{ 0.0f };
		int                                       _left{ 0 };
	};

	// ------------------------------------------------------------------ spell struggles
	// Two hostile streams (sprays, held beams, breath) that meet lock together, and the stronger caster pushes the
	// meeting point back until it breaks through. A struggle belongs to a pair of shooters, never to projectiles: a spray
	// is hundreds of particles that live a moment each, and a beam may be launched again. What is here decides; ClashStruggle.cpp
	// reads the actors, feeds this, and carries out what a step says.
	struct StruggleConfig;

	// what kind of stream a projectile is, if it is one that can lock
	enum class Stream : std::uint8_t
	{
		kNone,    // missiles, arrows, walls, cones and one-shot bolts: they clash as they always have
		kSpray,   // a particle of a spell's spray (Flames, Frostbite, a staff's)
		kBeam,    // a held beam (Sparks, Lightning Storm)
		kBreath,  // a particle of a shout's spray (Fire Breath, a dragon's)
	};
	// a_concentration: the spell is held, not fired once; a_voice: it is a shout
	[[nodiscard]] Stream StreamOf(Kind a_kind, bool a_concentration, bool a_voice) noexcept;
	[[nodiscard]] bool   StreamOn(Stream a_stream, const StruggleConfig& a_config) noexcept;  // the switch for its kind

	// one side of a meeting, as far as who may lock goes
	struct LockSide
	{
		Stream stream{ Stream::kNone };
		bool   actor{ false };  // a trap is not
		bool   alive{ false };
		bool   player{ false };
		bool   npc{ false };  // a person (ActorTypeNPC); an actor that is neither this, a dragon nor the player is a creature
		bool   dragon{ false };
	};
	// May these two lock? The same answer either way round. `a_action` is the reaction table's for the pair: a contest
	// locks, and opposites that would cancel lock when `opposites` is on; Pass, Wins and Loses never do.
	[[nodiscard]] bool MayLock(const LockSide& a, const LockSide& b, Action a_action, const StruggleConfig& a_config) noexcept;

	// Is each caster aiming at the other (within about 50 degrees of the line between their muzzles), and are they at
	// least `a_minGap` apart (MinDistance)? Two streams that cross by chance do not lock.
	[[nodiscard]] bool Facing(Vec3 a_muzzleA, Vec3 a_aimA, Vec3 a_muzzleB, Vec3 a_aimB, float a_minGap) noexcept;
	// a lock whose casters come closer than this is called off: a little inside MinDistance, so a lock that starts at it
	// is not called off by a step
	[[nodiscard]] float KeepGap(const StruggleConfig& a_config) noexcept;

	inline constexpr float kLockIn = 0.4f;     // seconds the lock holds where the streams met before either side pushes
	inline constexpr float kGrace = 0.35f;     // a side not seen this long has stopped (a spray has gaps between particles)
	inline constexpr float kOutlast = 0.2f;    // one that stops while pushed back at least this far ran dry or quit losing
	inline constexpr float kDrawBand = 0.02f;  // at the time limit, closer to even than this is a draw
	inline constexpr float kRallyAt = 0.6f;    // how far back a side is pushed before it rallies
	inline constexpr float kRallyTime = 3.0f;
	inline constexpr float kBreathPace = 2.0f;    // a breath lasts two or three seconds, so a lock with one moves twice as fast
	inline constexpr float kCooldownTime = 2.0f;  // after a struggle the pair pass through each other this long, then may lock again
	// a burst at the lock while both push: half a knot beat, so every second one is the pulse
	inline constexpr float kSparkEvery = 0.6f;
	inline constexpr float kWobble = 0.03f;      // the meeting point trembles this share of the way, for looks only
	inline constexpr float kHandGap = 60.0f;     // the meeting point never comes closer to either caster's hands
	inline constexpr float kKeepShare = 0.8f;    // of MinDistance: casters closer than this call a lock off
	inline constexpr float kFacingCos = 0.643f;  // cos 50 degrees
	inline constexpr float kMinLead = 0.15f;     // the least lead of the more skilled caster when skill always wins
	inline constexpr float kShoveHolds = 0.95f;  // the furthest the less skilled caster's Breakpoint shove brings the lock then
	inline constexpr float kSkillPoint = 0.02f;  // a point of skill over the other is 2% more push (at weight 1)
	inline constexpr float kLevelPoint = 0.02f;  // and a level, 2%
	// seconds between the lock's pulses: its flash, its thump and the bar's diamond
	inline constexpr float kKnotBeat = 1.2f;
	inline constexpr float kOnBeat = 0.15f;  // a Surge released this close to a pulse is on the beat
	static_assert(kSparkEvery * 2.0f == kKnotBeat);

	// One side's pusher, read from the live actor every frame. A field that is not finite counts as its default here.
	struct Caster
	{
		float skill{ 0.0f };        // magic skill, 0..300 (MagicSkill)
		float level{ 1.0f };        // 1..300
		float magicka{ 1.0f };      // what is left of it, 0..1
		float cost{ 1.0f };         // the spell's base cost, never the projectile's power, so dual casting counts once; a breath: BreathStrength
		bool  dual{ false };        // dual cast, a staff, or both hands streaming into the lock
		bool  school{ true };       // the stream is a spell of a school of magic (a breath is not)
		bool  paysMagicka{ true };  // false for breath and staffs: they neither push less when low nor pay for being pushed back
		float mult{ 1.0f };         // PowerMult
	};

	// a_schools: Alteration, Conjuration, Destruction, Illusion, Restoration. a_own: the stream's own school (0..4; -1
	// none). a_source: 0 the own school (the best when there is none), 1 the best, 2 the mean. 0..300; NaN counts as 0.
	[[nodiscard]] float PickSkill(std::span<const float, 5> a_schools, int a_own, int a_source) noexcept;
	// a breath has no school, so it counts the shouter's level (at most 100); a creature counts at least that, since many
	// have nothing in any school
	[[nodiscard]] float MagicSkill(float a_picked, float a_level, bool a_creature, bool a_breath) noexcept;
	// EnemyPower for the side against the player, DragonPower for a dragon, and a breath's words (a_words 1..3; 0 is
	// not a shout)
	[[nodiscard]] float PowerMult(bool a_opposesPlayer, bool a_dragon, int a_words, const StruggleConfig& a_config) noexcept;
	// How hard a side pushes, as a logarithm, so two compare by their difference: skill, level, the spell's cost, the
	// magicka left, dual casting and the multiplier, each by its weight. Always finite; |result| < 100.
	[[nodiscard]] float LogPower(const Caster& a_caster, const StruggleConfig& a_config) noexcept;
	// who wins by skill alone, whatever else there is: 1 for A, -1 for B; 0 where SkillAlwaysWins is off, one of them casts from
	// no school or they are less than a point apart
	[[nodiscard]] float SkillSide(const Caster& a, const Caster& b, const StruggleConfig& a_config) noexcept;
	// How much A outpushes B, -1..1: (Pa - Pb) / (Pa + Pb), so a caster twice as strong leads by 1/3. Exactly the negative
	// of B's over A. With SkillAlwaysWins, when both cast from a school and one has at least a point more skill, that
	// one leads by at least kMinLead whatever else there is: the rest only changes how fast. a_rally*: rallying now.
	// a_over*: in a Surge released during this lock (Surge Breakpoint), pushing BreakpointPower times harder.
	[[nodiscard]] float Advantage(const Caster& a, const Caster& b, const StruggleConfig& a_config, bool a_rallyA = false,
		bool a_rallyB = false, bool a_overA = false, bool a_overB = false) noexcept;
	// the share of the way from the meeting point to a caster's hands the lock moves in a second at a lead of 1
	[[nodiscard]] float PushRate(const StruggleConfig& a_config) noexcept;

	enum class Phase : std::uint8_t
	{
		kLocked,    // pushing
		kBroken,    // one broke through; the loser reels for BreakTime and any stream it casts fizzles
		kDeclined,  // the lock chance missed: they pass through each other until one stops
		kCooldown,  // over; they pass through each other, and may lock again after kCooldownTime
	};

	enum class StruggleEvent : std::uint8_t
	{
		kNone,
		kOverwhelmed,  // one broke through (aWon says who)
		kGaveWay,      // one stopped while not losing (aWon: B stopped)
		kDraw,         // the time limit, dead even
		kReleased,     // both stopped
		kCalledOff,    // the game says it cannot go on: an actor gone, dead or too far, the casters too close or out of reach
		kGone,         // over: forget it
	};

	struct Struggle
	{
		std::uint32_t a{ 0 }, b{ 0 };  // the shooters' handles, a < b
		Phase         phase{ Phase::kLocked };
		Action        reaction{ Action::kClash };            // A's element against B's
		bool          breath{ false };                       // either side is a breath: the lock moves at kBreathPace
		bool          dragon{ false };                       // either side is a dragon
		bool          aWon{ false };                         // after an ending: A broke through, or B gave way
		float         balance{ 0.0f };                       // -1 A's hands, 0 where the streams met, +1 B's hands
		float         startShare{ 0.5f };                    // where the streams met, as a share of the way from A's muzzle to B's
		float         age{ 0.0f };                           // seconds locked
		float         quietA{ 0.0f }, quietB{ 0.0f };        // seconds each side has not been seen
		float         timer{ 0.0f };                         // seconds in kBroken or kCooldown
		float         lead{ 0.0f };                          // the last step's Advantage
		float         rallyA{ 0.0f }, rallyB{ 0.0f };        // seconds of rally left
		float         overA{ 0.0f }, overB{ 0.0f };          // seconds left of a Surge released during the lock (Breakpoint)
		float         shoveAge{ -1.0f };                     // the lock's age at the last Breakpoint shove, -1 none (the bar's flash)
		bool          shoveOnBeat{ false };                  // that shove came on the beat
		bool          ralliedA{ false }, ralliedB{ false };  // each side rallies once
		std::uint64_t seed{ 0 };
		Vec3          muzzleA, muzzleB;                // where each stream comes from (Place)
		float         reachA{ 0.0f }, reachB{ 0.0f };  // how far each stream can reach
		bool          placed{ false };
	};

	// what the game saw of the two sides this frame
	struct Sight
	{
		bool valid{ true };                   // false: the struggle is called off
		bool seenA{ false }, seenB{ false };  // each side's stream still comes at the other (kDeclined: streams at all)
	};

	// what the game must do after a step
	struct StruggleStep
	{
		StruggleEvent event{ StruggleEvent::kNone };
		bool          aWon{ false };
		float         lead{ 0.0f };
		float         drainA{ 0.0f }, drainB{ 0.0f };    // magicka each side pays this step for being pushed back
		bool          spark{ false };                    // a burst at the lock
		bool          beat{ false };                     // this spark is the knot's pulse
		bool          rallyA{ false }, rallyB{ false };  // a rally began
	};

	// how two streams met, seen from the first shooter to the second
	struct Meeting
	{
		Action reaction{};
		Vec3   point, muzzleA, muzzleB;
		float  reachA{ 0.0f }, reachB{ 0.0f };
		bool   bothBeams{ false };  // two beams touch wherever they cross, which says nothing about who reached further
		bool   breath{ false };     // either is a breath
		bool   dragon{ false };     // either caster is a dragon
	};
	// A new struggle for two shooters whose streams met. The sides are stored in handle order (a < b), with
	// their muzzles, reaches and the reaction turned round to match. The lock chance (the dragon one when either side is
	// a dragon) is rolled once from `a_seed`: a miss gives kDeclined.
	[[nodiscard]] Struggle Begin(std::uint32_t a_shooterA, std::uint32_t a_shooterB, Meeting a_meeting, std::uint64_t a_seed, const StruggleConfig& a_config) noexcept;
	// where the streams come from now and how far each reaches; nothing usable (not finite, the muzzles less than a unit
	// apart) keeps the last
	void Place(Struggle& a_struggle, Vec3 a_muzzleA, Vec3 a_muzzleB, float a_reachA, float a_reachB) noexcept;
	// One frame of a struggle, with the two sides as they are now. An overwhelm leaves the loser reeling (kBroken, or
	// kCooldown with no BreakTime); any other ending goes to kCooldown. `a_dt` is capped at a quarter of a second.
	[[nodiscard]] StruggleStep Advance(Struggle& a_struggle, const Caster& a, const Caster& b, const Sight& a_sight, float a_dt,
		const StruggleConfig& a_config) noexcept;
	// the seconds one Advance takes of a_dt (none for a bad or negative one, at most a quarter of a second)
	[[nodiscard]] float StepOf(float a_dt) noexcept;
	// the magicka a side pays over `a_dt` for being pushed back `a_towardMe` (0..1) of the way, on top of its spell's
	[[nodiscard]] float MagickaDrain(float a_towardMe, float a_cost, float a_dt, const StruggleConfig& a_config) noexcept;

	// Surge Breakpoint: a caster who releases Surge during a lock shoves the
	// meeting point toward the other's hands, harder when released on the bar's pulse, and pushes harder for the burst.
	// on the beat: within kOnBeat of a pulse of the meeting point, which pulses every kKnotBeat seconds of the lock
	[[nodiscard]] bool OnTheBeat(float a_age) noexcept;
	// the shove for a release at this age of the lock, a share of the way (BreakpointShove, times BreakpointBeat on the beat)
	[[nodiscard]] float BreakpointShove(float a_age, const StruggleConfig& a_config) noexcept;
	// a_sideA (else B) released Surge for a_seconds: the meeting point shoved, the push raised for that long -> the shove
	// given (0 when Breakpoint is off or the struggle is not locked)
	float Breakpoint(Struggle& a_struggle, bool a_sideA, float a_seconds, const StruggleConfig& a_config) noexcept;

	// a point measured along the line from one point to another, and how far off that line it is
	struct AxisPoint
	{
		float along{ 0.0f }, off{ 0.0f };
	};
	[[nodiscard]] AxisPoint Project(Vec3 p, Vec3 a_from, Vec3 a_to) noexcept;  // from == to: along 0, off the distance
	// Is a projectile of a stream going from one caster to another still on its way there? A spray fans out, so the
	// tube widens with the distance; `a_length` is the distance between the casters.
	[[nodiscard]] bool InCorridor(AxisPoint a_point, float a_length, float a_radius) noexcept;
	// does someone standing at `a_body` (a point at the chest) stand in a stream from `a_from` along `a_dir` before it has gone `a_reach`?
	// Narrower than the tube a stream is judged by: only who the flames wash over, and wider the further out they have fanned
	[[nodiscard]] bool StandsInStream(Vec3 a_body, Vec3 a_from, Vec3 a_dir, float a_reach) noexcept;
	// does a beam from `a_from` along `a_dir` come at `a_target`, within the same widening tube?
	[[nodiscard]] bool BeamAims(Vec3 a_from, Vec3 a_dir, Vec3 a_target, float a_radius) noexcept;
	// where on the way from A's muzzle to B's the streams met, 0.15..0.85 (0.5 when the muzzles are one point)
	[[nodiscard]] float StartShare(Vec3 a_point, Vec3 a_muzzleA, Vec3 a_muzzleB) noexcept;
	// how far a stream can reach: its range or how far it flies in its lifetime, whichever is less; 150..6000
	[[nodiscard]] float StreamReach(float a_range, float a_speed, float a_lifetime) noexcept;
	// can the two streams still meet? A lock whose casters step out of reach of each other is called off
	[[nodiscard]] bool  InReach(float a_distance, float a_reachA, float a_reachB) noexcept;
	[[nodiscard]] float Wobble(float a_age) noexcept;  // -1..1, uneven so it never looks like a pendulum

	// The meeting point, as a distance `at` from A's muzzle along the axis to B's. Balance 0 is where the streams met, +1
	// is B's hands and -1 A's, never closer than kHandGap to either and never beyond what either stream can reach.
	struct Front
	{
		Vec3  from, axis, point;  // A's muzzle, the unit axis towards B's, the meeting point itself
		float length{ 0.0f }, at{ 0.0f };
		bool  valid{ false };
	};
	[[nodiscard]] Front FrontOf(const Struggle& a_struggle) noexcept;
	// how long a locked beam from `a_origin` along `a_dir` may be to end at the front: to the plane through the meeting
	// point square to the axis, and a little into it, 32..a_full. A beam more than about 78 degrees off the axis is left whole.
	[[nodiscard]] float BeamCut(const Front& a_front, Vec3 a_origin, Vec3 a_dir, float a_full) noexcept;

	[[nodiscard]] std::uint64_t Mix(std::uint64_t a_x) noexcept;                       // SplitMix64
	[[nodiscard]] bool          Roll(std::uint64_t a_seed, float a_percent) noexcept;  // the same seed, the same answer
	// the breakthrough's extra hit: `a_magnitude` is the winning spell's magnitude times its projectile's power; about two
	// seconds of the stream, more for a clearer win, less the loser's resistance (at most 85%)
	[[nodiscard]] float OverwhelmHit(float a_magnitude, float a_lead, float a_resist, const StruggleConfig& a_config) noexcept;
	// the camera shake for something `a_distance` from the player, 0..1; it fades out by 3000 units
	[[nodiscard]] float ShakeStrength(float a_base, float a_distance, const StruggleConfig& a_config) noexcept;
	// where a blow comes from, as the game's stagger takes it: 0 straight ahead, a quarter for the right, a half for behind, turning on to
	// just under 1. a_heading: which way the one staggered faces (radians, clockwise from north)
	[[nodiscard]] float StaggerDirection(Vec3 a_at, float a_heading, Vec3 a_from) noexcept;
	[[nodiscard]] float StaggerFor(float a_lead, const StruggleConfig& a_config) noexcept;  // the loser's stagger

	// The struggles going on, by pair of shooters. A shooter is in at most one live struggle (kLocked or kBroken); the
	// caller asks Engaged before it begins another.
	class StruggleBook
	{
	public:
		[[nodiscard]] Struggle*   Find(std::uint32_t a, std::uint32_t b) noexcept;  // either order
		[[nodiscard]] bool        Engaged(std::uint32_t a_shooter) const noexcept;
		[[nodiscard]] bool        Loser(std::uint32_t a_shooter) const noexcept;           // reeling: it lost, and the struggle is kBroken
		[[nodiscard]] bool        Holds(std::uint32_t a, std::uint32_t b) const noexcept;  // these two are locked, or one reels from the other
		Struggle&                 Put(const Struggle& a_struggle);                         // by its pair; replaces one already there
		void                      Erase(std::uint64_t a_key);
		void                      Clear() noexcept { _book.clear(); }
		[[nodiscard]] std::size_t Size() const noexcept { return _book.size(); }
		[[nodiscard]] auto        begin() noexcept { return _book.begin(); }
		[[nodiscard]] auto        end() noexcept { return _book.end(); }
		[[nodiscard]] auto        begin() const noexcept { return _book.begin(); }
		[[nodiscard]] auto        end() const noexcept { return _book.end(); }

	private:
		std::unordered_map<std::uint64_t, Struggle> _book;
	};

	// ------------------------------------------------------------------ the settings files
	// A form named in a file: "Skyrim.esm|0x012EB7" (file and the id within it) or an editor ID.
	struct FormRef
	{
		std::string   file;  // empty: `editorID` names it
		std::uint32_t id{ 0 };
		std::string   editorID;
		friend bool   operator==(const FormRef&, const FormRef&) = default;
	};
	// "0x012345~Plugin.esp" or an editor ID, the spelling of every file of ours (Po3TweaksText::ParseKey)
	[[nodiscard]] bool ParseFormRef(std::string_view a_text, FormRef& a_out);
	// the forms of one line: split at commas and ended by a ; or # note, neither inside a plugin's name (0x801~Fire, Ice; and #1.esp)
	[[nodiscard]] std::vector<std::string_view> FormItems(std::string_view a_list);

	// Spell struggles. Its own struct in Config, so what was there keeps its place.
	struct StruggleConfig
	{
		// [Struggle]
		bool  enabled{ true };
		bool  sprays{ true };
		bool  beams{ true };
		bool  breath{ true };
		bool  opposites{ true };      // a pair the reaction table has cancel each other (Fire and Frost) locks too
		bool  beamsStop{ true };      // a locked beam is cut short at the meeting point
		bool  betweenOthers{ true };  // two casters neither of whom is the player
		bool  creatures{ true };
		float minGap{ 50.0f };   // MinDistance: casters' hands closer than this do not start a lock (vanilla combat closes in)
		float chance{ 100.0f };  // percent, rolled once each time two streams meet
		float dragonChance{ 100.0f };
		float pushTime{ 4.0f };  // seconds for a caster twice as strong to push from where they met to the other's hands
		float maxTime{ 10.0f };  // then whoever is ahead breaks through (0: no limit)
		// [Power]
		bool  skillAlwaysWins{ true };
		int   skillSource{ 0 };  // 0 the stream's own school, 1 the best school, 2 the mean of the five
		float skillWeight{ 1.0f };
		float levelWeight{ 0.5f };
		float spellWeight{ 0.5f };
		float magickaWeight{ 0.5f };
		float dualBonus{ 1.5f };
		float breathStrength{ 25.0f };  // what a breath counts as: a spell of this cost
		float wordBonus{ 0.25f };       // each word of a breath past the first
		float enemyPower{ 1.0f };       // whoever struggles against the player
		float dragonPower{ 1.0f };
		float magickaPressure{ 0.5f };  // times the spell's cost, per second, for the side pushed right back
		bool  rally{ false };
		float rallyPower{ 1.5f };
		bool  breakpoint{ true };        // Surge released during a lock shoves the meeting point (Surge Breakpoint)
		float breakpointShove{ 0.25f };  // the share of the way it moves
		float breakpointBeat{ 1.6f };    // times that, released on the meeting point's pulse
		float breakpointPower{ 2.0f };   // how much harder its caster pushes for the rest of the burst
		// [Aftermath]
		bool  breakCast{ true };
		float breakTime{ 1.5f };  // seconds the overwhelmed caster reels
		bool  stagger{ true };
		bool  staggerPlayer{ true };
		float staggerStrength{ 0.6f };
		float overwhelmDamage{ 1.0f };
		bool  finishers{ false };
		float finisherForce{ 4.0f };
		bool  intimidate{ false };
		float xp{ 20.0f };
		bool  messages{ true };
		// [Show]
		bool  lockBursts{ true };
		float cameraShake{ 0.4f };
		bool  bar{ true };         // the struggle bar
		float barHeight{ 82.0f };  // percent of the way down the screen
		float barScale{ 1.0f };
		float barOpacity{ 0.9f };
		bool  barNames{ false };   // the two names over the bar
		bool  barSkills{ false };  // both magic skills under it
	};

	struct Config
	{
		// [General]
		bool  enabled{ true };
		int   who{ 0 };  // 0 everyone's projectiles; 1 only a clash with one of the player's
		bool  ignoreAllies{ true };
		float maxDistance{ 6000.0f };  // from the player; projectiles further away are left alone
		// [Hits]
		float radiusScale{ 1.0f };
		float radiusBonus{ 12.0f };  // added to every projectile's own collision radius: aiming at a fireball is hard
		float minRadius{ 4.0f };
		float maxRadius{ 256.0f };
		float barrierHeight{ 160.0f };
		float headOnCatch{ 100.0f };  // percent of kHeadOnReach: how much further two bolts flying head on catch each other
		float headOnCone{ 25.0f };    // degrees off straight at each other that still count as head on
		// [Clash]
		float  overpowerRatio{ 2.0f };
		bool   weakenSurvivor{ true };
		bool   weakenDamage{ true };  // a weakened projectile also does less when it lands
		bool   boltsMeet{ true };     // two one-shot bolts (Lightning Bolt) that cross burst and both go
		float  boltLinger{ 0.3f };    // seconds a fired bolt's line still clashes after its projectile is gone
		Tuning tuning;
		// [Effects]
		bool  explosions{ true };
		bool  safeExplosionsOnly{ true };     // skip an explosion that would do anything but show (damage, enchantment, push, spawns)
		bool  standInBursts{ true };          // a spell with no burst of its own (Firebolt) bursts as its element's spells do
		float burstScale{ 1.5f };             // how big a clash's burst is
		bool  designs{ true };                // a clash's own designed effect, on top of its burst
		bool  designsBySize{ true };          // ... sized by the stronger spell's strength (DesignSize)
		bool  pairsLead{ false };             // under a pair design the two spells' own bursts step back, smaller and dimmer
		bool  groundBursts{ true };           // the player's spell striking the ground or a wall bursts there, at any Heat
		bool  groundSurfaces{ true };         // ... and the surface answers (stone, snow, water, wood)
		bool  groundSurge{ true };            // ... bigger in Surge
		float clashLight{ 100.0f };           // percent: the real light a clash's design casts (0 = none)
		float clashLightPreferred{ 100.0f };  // percent the Visual preset gives the light back when it turns it on again
		bool  particleLights{ true };         // the designs' light carriers, which ENB and Community Shaders turn into particle lights
		int   maxExplosionsPerFrame{ 4 };
		float explosionCooldown{ 0.12f };
		int   maxContactsPerFrame{ 32 };
		// [Player]
		float skillXP{ 6.0f };  // skill experience for each enemy projectile one of the player's destroys
		// [AutoLock]
		bool  lockYours{ true };    // the player's bolts lock onto the foe at launch
		bool  lockOthers{ true };   // every other caster's bolts onto its combat target's
		bool  steer{ true };        // a bolt turns into an oncoming enemy spell that nearly misses it
		bool  lockArrows{ false };  // arrows lock and steer too
		float lockCone{ 25.0f };    // degrees: a bolt aimed further off its target keeps its own aim
		float lockRange{ 4000.0f };
		float steerRange{ 600.0f };
		float steerCone{ 20.0f };   // degrees off the line between the two
		float steerTurn{ 120.0f };  // degrees a second
		// [Events]
		bool modEvents{ true };  // "Crossfire_Clash" for Papyrus
		// [Debug]
		bool debugLog{ false };
		// [Struggle] [Power] [Aftermath] [Show]
		StruggleConfig struggle;

		// rules (Crossfire Clash Rules.ini and Crossfire Clash\*.ini)
		std::array<std::vector<std::string>, kElements> keywords;
		Table                                           reactions{ DefaultTable() };
		std::vector<FormRef>                            exclude;

		Config();
	};

	// The rules file's text, or a patch's, into `a_config`: its [Elements], [Reactions] and [Exclude]. A line it cannot use is skipped and
	// said in `a_warnings` (with its line number); any other section is said and passed over. Never throws on bad text.
	void ParseRules(std::string_view a_text, Config& a_config, std::vector<std::string>& a_warnings);

	// every setting with its value now (an on / off one as 0 / 1)
	[[nodiscard]] std::vector<std::pair<std::string_view, float>> SettingValues(const Config& a_config);

	// the numbers no menu shows: each a line of Crossfire - Advanced Settings.ini, in this order
	struct Number
	{
		std::string_view section, key, note;
		float            def{ 0.0f }, lo{ 0.0f }, hi{ 0.0f };
		bool             whole{ false }, common{ false };
	};
	inline constexpr std::size_t                      kNumbers = 59;
	[[nodiscard]] const std::array<Number, kNumbers>& Numbers();
	[[nodiscard]] std::vector<float>                  NumbersOf(const Config& a_config);
	void                                              SetNumbers(Config& a_config, std::span<const float> a_values);

	// the switches and sliders of the two clash pages: [Clashes] and [Struggles] in the menu's file, after its [Settings]
	[[nodiscard]] std::string WriteMenu(const Config& a_config);
	// ... read back over a_config; false when the text holds neither section
	bool ReadMenu(std::string_view a_text, Config& a_config, std::vector<std::string>& a_warnings);
	// each of them that a_edited changed from a_before goes into a_to: a change made elsewhere meanwhile stays
	void TakeMenu(Config& a_to, const Config& a_edited, const Config& a_before);

	// how big the struggle bar is drawn on a screen a_lines high: a_scale at 1080 lines, the same share of the screen on any other
	[[nodiscard]] float BarSize(float a_scale, float a_lines) noexcept;

	// settings that can be changed from the menu are clamped to these
	struct Range
	{
		float lo, hi;
	};
	[[nodiscard]] Range RangeOf(std::string_view a_key) noexcept;  // "RadiusBonus", ...; {0,0} for an unknown key
}

// ------------------------------------------------------------------ template definitions

namespace Crossfire::Core
{
	template <class F>
	void FindContacts(std::span<const Body> a_bodies, F&& a_mayInteract, std::size_t a_max, std::vector<Contact>& a_out, float a_headOnCos)
	{
		a_out.clear();
		if (a_max == 0 || a_bodies.size() < 2) {
			return;
		}
		// sort and sweep along x: only bodies whose boxes overlap in x are looked at any closer
		thread_local std::vector<std::size_t> order;
		thread_local std::vector<Box>         boxes;
		order.clear();
		boxes.resize(a_bodies.size());
		for (std::size_t i = 0; i < a_bodies.size(); ++i) {
			if (Valid(a_bodies[i])) {
				boxes[i] = Bounds(a_bodies[i]);
				order.push_back(i);
			}
		}
		std::ranges::sort(order, [](std::size_t l, std::size_t r) { return boxes[l].lo.x < boxes[r].lo.x || (boxes[l].lo.x == boxes[r].lo.x && l < r); });
		for (std::size_t oi = 0; oi < order.size(); ++oi) {
			const std::size_t i = order[oi];
			const Box&        bi = boxes[i];
			for (std::size_t oj = oi + 1; oj < order.size(); ++oj) {
				const std::size_t j = order[oj];
				const Box&        bj = boxes[j];
				if (bj.lo.x > bi.hi.x) {
					break;
				}
				if (bj.lo.y > bi.hi.y || bi.lo.y > bj.hi.y || bj.lo.z > bi.hi.z || bi.lo.z > bj.hi.z) {
					continue;
				}
				const Body& x = a_bodies[i];
				const Body& y = a_bodies[j];
				if (!MayMeet(x, y)) {
					continue;
				}
				const std::size_t lo = std::min(i, j), hi = std::max(i, j);
				if (!a_mayInteract(lo, hi)) {
					continue;
				}
				Touch touch;
				if (FirstTouch(a_bodies[lo], a_bodies[hi], touch, a_headOnCos)) {
					a_out.push_back({ lo, hi, touch });
				}
			}
		}
		std::ranges::sort(a_out, [](const Contact& l, const Contact& r) {
			if (l.touch.t != r.touch.t) {
				return l.touch.t < r.touch.t;
			}
			return l.a != r.a ? l.a < r.a : l.b < r.b;
		});
		if (a_out.size() > a_max) {
			a_out.resize(a_max);
		}
	}
}
