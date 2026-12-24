// Crossfire - tests for the clashes' and spell struggles' game-free core (src/ClashCore.*, Crossfire's). Built by
// plugin build.py (xmake target test_clash) and by clang check.py under its sanitizers - one file, so the core is compiled in.
// GPL-3.0-or-later; see LICENSE.txt.

#include "ClashCore.cpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <numbers>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace Crossfire::Core;

namespace
{
	int gChecks = 0, gFailed = 0;
	int gShare = 1;  // test_clash <share>: only that part of every long loop, for the memory checker

	int Rounds(int a_n) { return a_n / gShare; }

	void Check(bool a_ok, const char* a_what, const char* a_file, int a_line)
	{
		++gChecks;
		if (!a_ok) {
			++gFailed;
			std::printf("FAIL %s:%d: %s\n", a_file, a_line, a_what);
		}
	}
#define CHECK(x) Check(static_cast<bool>(x), #x, __FILE__, __LINE__)
#define NEAR(a, b, eps) Check(std::abs(static_cast<double>(a) - static_cast<double>(b)) <= (eps), #a " ~= " #b, __FILE__, __LINE__)

	constexpr float kPi = 3.14159265358979f;

	// a config as the two files give it back: the clash pages' sections of the menu's file, and the advanced file's numbers
	Config Stored(const Config& a_config, std::vector<std::string>& a_said)
	{
		Config out;
		CHECK(ReadMenu(WriteMenu(a_config), out, a_said));
		SetNumbers(out, NumbersOf(a_config));
		return out;
	}

	Body Sphere(std::uint32_t id, Vec3 from, Vec3 to, float r, Element e = Element::kFire, float s = 10.0f, std::uint32_t shooter = 0)
	{
		Body b;
		b.id = id;
		b.shooter = shooter ? shooter : id + 1000;
		b.shape = Shape::kSphere;
		b.from = from;
		b.to = to;
		b.radius = r;
		b.element = e;
		b.strength = s;
		return b;
	}

	Body Beam(std::uint32_t id, Vec3 from, Vec3 to, float r)
	{
		Body b = Sphere(id, from, to, r, Element::kShock);
		b.shape = Shape::kBeam;
		b.immune = true;
		return b;
	}

	Body Wall(std::uint32_t id, Vec3 base, Vec3 across, float halfWidth, float height, float r = 0.0f)
	{
		Body b = Sphere(id, base, base, r, Element::kFrost);
		b.shape = Shape::kBarrier;
		b.immune = true;
		b.across = across;
		b.halfWidth = halfWidth;
		b.height = height;
		return b;
	}

	void TestVectors()
	{
		const Vec3 north = DirectionFromAngles(0.0f, 0.0f);
		NEAR(north.x, 0.0f, 1e-6);
		NEAR(north.y, 1.0f, 1e-6);
		NEAR(north.z, 0.0f, 1e-6);
		const Vec3 east = DirectionFromAngles(0.0f, kPi / 2);
		NEAR(east.x, 1.0f, 1e-6);
		NEAR(east.y, 0.0f, 1e-6);
		const Vec3 down = DirectionFromAngles(kPi / 2, 1.234f);
		NEAR(down.z, -1.0f, 1e-6);
		NEAR(Length(down), 1.0f, 1e-6);
		for (int i = 0; i < 100; ++i) {
			NEAR(Length(DirectionFromAngles(static_cast<float>(i) * 0.37f, static_cast<float>(i) * 0.91f)), 1.0f, 1e-5);
		}
		NEAR(DistancePointSegment({ 0, 5, 0 }, { -10, 0, 0 }, { 10, 0, 0 }), 5.0f, 1e-6);
		NEAR(DistancePointSegment({ 20, 0, 0 }, { -10, 0, 0 }, { 10, 0, 0 }), 10.0f, 1e-6);
		NEAR(DistancePointSegment({ 3, 4, 0 }, { 0, 0, 0 }, { 0, 0, 0 }), 5.0f, 1e-6);  // degenerate segment
		CHECK(Finite({ 1, 2, 3 }));
		CHECK(!Finite({ NAN, 0, 0 }));
		CHECK(!Finite({ 0, INFINITY, 0 }));
	}

	void TestSphereSphere()
	{
		Touch t;
		// head on, each covering 200 units in the frame: without a swept test they would pass through each other
		CHECK(FirstTouch(Sphere(1, { 0, -100, 0 }, { 0, 100, 0 }, 5), Sphere(2, { 0, 100, 0 }, { 0, -100, 0 }, 5), t));
		NEAR(t.t, 0.475f, 1e-5);
		NEAR(t.point.y, 0.0f, 1e-3);
		// unequal radii: the point sits where the surfaces meet
		CHECK(FirstTouch(Sphere(1, { 0, 0, 0 }, { 0, 100, 0 }, 10), Sphere(2, { 0, 100, 0 }, { 0, 100, 0 }, 30), t));
		NEAR(t.t, 0.6f, 1e-5);
		NEAR(t.point.y, 70.0f, 1e-3);
		// grazing: centres pass 10.01 apart with radii 5 + 5
		CHECK(!FirstTouch(Sphere(1, { 10.01f, -100, 0 }, { 10.01f, 100, 0 }, 5), Sphere(2, { 0, 100, 0 }, { 0, -100, 0 }, 5), t));
		CHECK(FirstTouch(Sphere(1, { 9.99f, -100, 0 }, { 9.99f, 100, 0 }, 5), Sphere(2, { 0, 100, 0 }, { 0, -100, 0 }, 5), t));
		// flying side by side at the same speed never meet
		CHECK(!FirstTouch(Sphere(1, { 0, 0, 0 }, { 0, 500, 0 }, 5), Sphere(2, { 20, 0, 0 }, { 20, 500, 0 }, 5), t));
		// already touching at the start of the frame
		CHECK(FirstTouch(Sphere(1, { 0, 0, 0 }, { 0, 500, 0 }, 5), Sphere(2, { 8, 0, 0 }, { 8, 500, 0 }, 5), t));
		NEAR(t.t, 0.0f, 0);
		// moving apart
		CHECK(!FirstTouch(Sphere(1, { 0, 0, 0 }, { 0, -100, 0 }, 5), Sphere(2, { 0, 20, 0 }, { 0, 120, 0 }, 5), t));
		// both still, apart / overlapping
		CHECK(!FirstTouch(Sphere(1, { 0, 0, 0 }, { 0, 0, 0 }, 5), Sphere(2, { 0, 20, 0 }, { 0, 20, 0 }, 5), t));
		CHECK(FirstTouch(Sphere(1, { 0, 0, 0 }, { 0, 0, 0 }, 5), Sphere(2, { 0, 9, 0 }, { 0, 9, 0 }, 5), t));
		// would touch only after the frame ends
		CHECK(!FirstTouch(Sphere(1, { 0, 0, 0 }, { 0, 10, 0 }, 1), Sphere(2, { 0, 100, 0 }, { 0, 90, 0 }, 1), t));
		// zero radii crossing exactly
		CHECK(FirstTouch(Sphere(1, { -1, 0, 0 }, { 1, 0, 0 }, 0), Sphere(2, { 1, 0, 0 }, { -1, 0, 0 }, 0), t));
		NEAR(t.t, 0.5f, 1e-6);
		// order does not matter
		Touch      u;
		const Body a = Sphere(1, { 3, -50, 7 }, { -2, 60, 1 }, 6), b = Sphere(2, { 0, 70, 3 }, { 1, -40, 2 }, 4);
		CHECK(FirstTouch(a, b, t) && FirstTouch(b, a, u));
		NEAR(t.t, u.t, 1e-6);
		NEAR(t.point.y, u.point.y, 1e-2);
	}

	Look LookFrom(std::string_view a_words, Element a_element = Element::kArcane, std::vector<std::string_view> a_tags = {},
		std::optional<Rgb> a_light = std::nullopt)
	{
		LookFacts f;
		f.element = a_element;
		f.keywords = a_tags;
		f.words = a_words;
		f.light = a_light;
		return LookOf(f);
	}

	void TestLooks()
	{
		CHECK(LookName(Look::kFire) == "Fire");
		CHECK(LookName(Look::kForce) == "Force");
		CHECK(LookName(Look::kTotal) == "?");
		// every design has a color of its own, bright enough to light (a spell with no light takes it)
		for (std::size_t l = 0; l < kLooks; ++l) {
			const auto t = LookTint(static_cast<Look>(l));
			CHECK((std::max)({ t.r, t.g, t.b }) >= 100);
		}
		CHECK(LookTint(Look::kFire).r == 251 && LookTint(Look::kFire).b == 96);
		CHECK(LookTint(Look::kPhysical).r == 220 && LookTint(Look::kForce).b == 210);
		CHECK(LookTint(Look::kTotal).g == 255);
		// the game's tags come first, before any word
		CHECK(LookFrom("Lightning Bolt", Element::kShock, { "MagicDamageFire" }) == Look::kFire);
		CHECK(LookFrom("Frost Wave", Element::kArcane, { "NaturaDestructionWaterKW" }) == Look::kWater);
		CHECK(LookFrom("x", Element::kArcane, { "MAG_MagicDamageSun" }) == Look::kSun);
		CHECK(LookFrom("x", Element::kArcane, { "magicdamagefrost" }) == Look::kFrost);
		// words, in the families' order: Shock before Fire, Physical first
		CHECK(LookFrom("Firestorm Lightning") == Look::kShock);
		CHECK(LookFrom("Bound Arrow meshes\\magic\\boundarrow.nif") == Look::kPhysical);
		CHECK(LookFrom("Necromantic Bolt") == Look::kNecrotic);
		CHECK(LookFrom("Blood Spray") == Look::kBlood);
		CHECK(LookFrom("Vampiric Drain") == Look::kAbsorb);
		CHECK(LookFrom("Sun Fire") == Look::kSun);
		CHECK(LookFrom("Stars Fall") == Look::kAstral);
		CHECK(LookFrom("Acid Spit") == Look::kPoison);
		CHECK(LookFrom("Tidal Wave") == Look::kWater);
		CHECK(LookFrom("Gale Force") == Look::kWind);
		CHECK(LookFrom("Stone Fist") == Look::kEarth);
		CHECK(LookFrom("Incinerate") == Look::kFire);
		CHECK(LookFrom("Ice Storm meshes\\magic\\icestorm.nif") == Look::kFrost);
		CHECK(LookFrom("Fire Storm") == Look::kFire);
		CHECK(LookFrom("Storm Call") == Look::kShock);
		CHECK(LookFrom("Icicle") == Look::kFrost);
		CHECK(LookFrom("Telekinetic Missile") == Look::kArcane);
		// word starts and whole words
		CHECK(LookFrom("Mystic Sundial") == Look::kSun);
		CHECK(LookFrom("Unsung Hero") == Look::kArcane);  // "sun" inside a word is not the sun
		CHECK(LookFrom("Tsunami") == Look::kWater);
		CHECK(LookFrom("Starlight") != Look::kAstral);
		CHECK(LookFrom("a Light spell") == Look::kSun);
		CHECK(LookFrom("Delight") == Look::kArcane);
		CHECK(LookFrom("Bat Swarm") == Look::kBlood);
		CHECK(LookFrom("Battle Cry") == Look::kArcane);
		CHECK(LookFrom("Steal Life") == Look::kAbsorb);
		CHECK(LookFrom("Stealth Strike") == Look::kArcane);
		CHECK(LookFrom("Torrent") == Look::kWater);
		CHECK(LookFrom("Torrential Rain") == Look::kArcane);
		CHECK(LookFrom("Abyssal Tide") == Look::kWater);
		CHECK(LookFrom("Abyss Gaze") == Look::kShadow);
		// then the element, then resist magic, then the light's hue
		CHECK(LookFrom("Plain Bolt", Element::kFrost) == Look::kFrost);
		CHECK(LookFrom("Plain Bolt", Element::kPhysical) == Look::kPhysical);
		CHECK(LookFrom("Plain Bolt", Element::kArcane, {}, Rgb{ 250, 18, 5 }) == Look::kFire);
		CHECK(LookFrom("Plain Bolt", Element::kArcane, {}, Rgb{ 120, 5, 5 }) == Look::kBlood);
		CHECK(LookFrom("Plain Bolt", Element::kArcane, {}, Rgb{ 60, 200, 60 }) == Look::kPoison);
		CHECK(LookFrom("Plain Bolt", Element::kArcane, {}, Rgb{ 100, 210, 255 }) == Look::kFrost);
		CHECK(LookFrom("Plain Bolt", Element::kArcane, {}, Rgb{ 240, 240, 240 }) == Look::kSun);
		CHECK(LookFrom("Plain Bolt", Element::kArcane, {}, Rgb{ 20, 20, 25 }) == Look::kShadow);
		CHECK(LookFrom("Plain Bolt", Element::kArcane, {}, Rgb{ 0, 0, 0 }) == Look::kArcane);
		CHECK(LookFrom("Plain Bolt") == Look::kArcane);
		// only the model's file name is searched: nearly every spell's model sits in the folder "Magic"
		CHECK(FileOf("Magic\\PlainBolt.nif") == "PlainBolt.nif");
		CHECK(FileOf("magic/sub/x.nif") == "x.nif");
		CHECK(FileOf("x.nif") == "x.nif");
		CHECK(FileOf("Magic\\").empty());
		CHECK(LookFrom(std::string("Plain Bolt ") + std::string(FileOf("Magic\\PlainBolt.nif")), Element::kFrost) == Look::kFrost);
		CHECK(LookFrom("Plain Bolt Magic\\PlainBolt.nif", Element::kFrost) == Look::kArcane);  // why the folder is cut off
		LookFacts magic;
		magic.words = "Plain Bolt";
		magic.resistsMagic = true;
		magic.light = Rgb{ 250, 18, 5 };
		CHECK(LookOf(magic) == Look::kArcane);
		// arrows and shouts before anything else, absorb before words
		LookFacts arrow;
		arrow.arrow = true;
		arrow.words = "Fire Arrow";
		CHECK(LookOf(arrow) == Look::kPhysical);
		CHECK(LookFrom("Fire Breath", Element::kForce) == Look::kForce);
		LookFacts absorb;
		absorb.absorb = true;
		absorb.words = "Lightning Leech";
		CHECK(LookOf(absorb) == Look::kAbsorb);
		// the special pairs, either way round
		CHECK(PairOf(Look::kFire, Look::kFrost, false) == "Steam");
		CHECK(PairOf(Look::kFrost, Look::kFire, false) == "Steam");
		CHECK(PairOf(Look::kShock, Look::kFire, false) == "Plasma");
		CHECK(PairOf(Look::kFrost, Look::kShock, false) == "ShatterStorm");
		CHECK(PairOf(Look::kShadow, Look::kSun, false) == "Eclipse");
		CHECK(PairOf(Look::kFire, Look::kFire, true) == "Resonance");
		// every two looks have a design of their own, two different spells of one look too
		CHECK(PairOf(Look::kFire, Look::kFire, false) == "Conflagration");
		CHECK(PairOf(Look::kWater, Look::kEarth, false) == "Mire");
		for (std::size_t x = 0; x < kLooks; ++x) {
			for (std::size_t y = 0; y < kLooks; ++y) {
				CHECK(!PairOf(static_cast<Look>(x), static_cast<Look>(y), false).empty());
				CHECK(PairOf(static_cast<Look>(x), static_cast<Look>(y), false) == PairOf(static_cast<Look>(y), static_cast<Look>(x), false));
			}
		}
		CHECK(PairDesigns().size() == 136);
		// Pair Designs Lead is off unless the player turns it on, and the settings file carries it
		{
			CHECK(!Config{}.pairsLead);
			Config                   lead;
			std::vector<std::string> warned;
			(void)ReadMenu("[Clashes]\nPairsLead = 1\n", lead, warned);
			CHECK(lead.pairsLead && warned.empty());
			CHECK(WriteMenu(lead).find("\nPairsLead=1\n") != std::string::npos);
			// what is written reads back on
			const Config back = Stored(lead, warned);
			CHECK(back.pairsLead && warned.empty());
		}
		// the absorbing caster is the design's second look: a fire bolt's design keeps its turn, the absorb bolt's turns round
		CHECK(PairFromFirst(Look::kFire, Look::kAbsorb));
		CHECK(!PairFromFirst(Look::kAbsorb, Look::kFire));
		// fire meeting water has its own design now (a steam explosion), frost with water freezes it
		CHECK(PairOf(Look::kFire, Look::kWater, false) == "Scald");
		CHECK(PairOf(Look::kWater, Look::kFire, false) == "Scald");
		CHECK(PairOf(Look::kFrost, Look::kWater, false) == "FlashFreeze");
		// the four hand-effect shapes every look wears (one look for every effect of a spell)
		for (std::size_t l = 0; l < kLooks; ++l) {
			CHECK(HandShape(static_cast<Look>(l)) <= 3);
		}
		CHECK(HandShape(Look::kFire) == 1 && HandShape(Look::kSun) == 1);
		CHECK(HandShape(Look::kFrost) == 2 && HandShape(Look::kWater) == 2 && HandShape(Look::kWind) == 2);
		CHECK(HandShape(Look::kShock) == 3);
		CHECK(HandShape(Look::kPoison) == 0 && HandShape(Look::kShadow) == 0 && HandShape(Look::kArcane) == 0 && HandShape(Look::kPhysical) == 0);
		static_assert(HandShape(Look::kFire) == 1);
		// a clash's design as big as the stronger spell: a Firebolt 1, a Fireball a third bigger, held between 0.7 and 1.4
		NEAR(DesignSize(41.0f), 1.0f, 0.001);
		NEAR(DesignSize(133.0f), 1.34f, 0.01);
		NEAR(DesignSize(5.0f), 0.7f, 0.001);
		NEAR(DesignSize(1e9f), 1.4f, 0.001);
		CHECK(DesignSize(0.0f) == 1.0f && DesignSize(-1.0f) == 1.0f && DesignSize(std::nanf("")) == 1.0f);
		// the tint contract with the mesh builder
		CHECK(TintModeOf("Fireball", 1.0f, 1.0f, 1.0f) == TintMode::kColor);
		CHECK(TintModeOf("EmbersHot", 0.4f, 0.4f, 0.4f) == TintMode::kHot);
		CHECK(TintModeOf("mistpale", 1.0f, 1.0f, 1.0f) == TintMode::kPale);
		CHECK(TintModeOf("Smoke", 0.42f, 0.4f, 0.38f) == TintMode::kKeep);
		CHECK(TintModeOf("FlamePuffOwn", 1.0f, 1.0f, 1.0f) == TintMode::kKeep);
		CHECK(TintModeOf("Crown", 1.0f, 1.0f, 1.0f) == TintMode::kColor);  // a shipped block: "own" in its name is no keep
		CHECK(TintModeOf("Crown", 0.5f, 0.5f, 0.5f) == TintMode::kKeep);

		// the ground clash: the game's material ids sorted into the four surfaces that answer, the rest plain
		CHECK(SurfaceOf(3741512247u) == Surface::kStone && SurfaceOf(428587608u) == Surface::kStone && SurfaceOf(3106094762u) == Surface::kStone);
		CHECK(SurfaceOf(398949039u) == Surface::kSnow && SurfaceOf(873356572u) == Surface::kSnow);
		CHECK(SurfaceOf(1024582599u) == Surface::kWater && SurfaceOf(3764646153u) == Surface::kWater);
		CHECK(SurfaceOf(500811281u) == Surface::kWood && SurfaceOf(3070783559u) == Surface::kWood);
		CHECK(SurfaceOf(0u) == Surface::kPlain && SurfaceOf(1848600814u) == Surface::kPlain);  // none, grass
		const auto stone = SurfaceDesignOf(Surface::kStone, Look::kFire);
		CHECK(stone.any && stone.look == Look::kEarth && !stone.steam);
		CHECK(SurfaceDesignOf(Surface::kWood, Look::kShock).look == Look::kPhysical);
		CHECK(SurfaceDesignOf(Surface::kSnow, Look::kFire).look == Look::kFrost);
		CHECK(SurfaceDesignOf(Surface::kWater, Look::kFire).steam && !SurfaceDesignOf(Surface::kWater, Look::kFrost).steam);
		CHECK(!SurfaceDesignOf(Surface::kPlain, Look::kFire).any);
		CHECK(GroundSize(true) > GroundSize(false) && GroundSize(false) < 0.5f);  // a ground burst is small; bigger in Surge
		CHECK(TintModeOf("FocusStarHot", 1.0f, 1.0f, 1.0f) == TintMode::kHot);
		CHECK(TintModeOf("", 1.0f, 1.0f, 1.0f) == TintMode::kColor);
		const auto color = Tinted(Rgb{ 200, 100, 50 }, TintMode::kColor);
		NEAR(color[0], 1.0f, 1e-5f);
		NEAR(color[1], 0.5f, 1e-5f);
		NEAR(color[2], 0.25f, 1e-5f);
		const auto hot = Tinted(Rgb{ 200, 100, 50 }, TintMode::kHot);
		NEAR(hot[1], 0.5f * 0.45f + 0.55f, 1e-5f);
		const auto pale = Tinted(Rgb{ 200, 100, 50 }, TintMode::kPale);
		NEAR(pale[2], 0.25f * 0.3f + 0.7f, 1e-5f);
		const auto none = Tinted(Rgb{ 0, 0, 0 }, TintMode::kColor);
		CHECK(none[0] == 1.0f && none[1] == 1.0f && none[2] == 1.0f);
		// the surface answer's matter: ClashEarth's blended Stones keep their brightness times the stone's color
		CHECK(SurfaceMatter("Stones", TintMode::kKeep, true));
		CHECK(!SurfaceMatter("Stones", TintMode::kKeep, false));     // a glowing block is no matter
		CHECK(!SurfaceMatter("SparksHot", TintMode::kHot, false));   // tinted as a light, as before
		CHECK(!SurfaceMatter("ShardsPale", TintMode::kPale, true));  // a blended block with a tint mode keeps its tint
		CHECK(!SurfaceMatter("FlamePuffOwn", TintMode::kKeep, true));
		const auto stoneColor = SurfaceDesignOf(Surface::kStone, Look::kFire).color;
		const auto stones = Matter(stoneColor, 0.92f, 0.90f, 0.88f);
		NEAR(stones[0], 0.92f * 150.0f / 255.0f, 1e-5f);
		NEAR(stones[2], 0.88f * 130.0f / 255.0f, 1e-5f);
		CHECK(stones[0] < 0.6f && stones[1] < 0.6f);  // grey, no longer near white
		const auto wood = Matter(SurfaceDesignOf(Surface::kWood, Look::kFire).color, 0.95f, 0.92f, 0.88f);
		CHECK(wood[0] > wood[1] && wood[1] > wood[2]);  // brown
		const auto odd = Matter(Rgb{ 255, 255, 255 }, std::nanf(""), 2.0f, -1.0f);
		CHECK(odd[0] == 1.0f && odd[1] == 1.0f && odd[2] == 0.0f);
	}

	// two bolts flying at each other along lines 60 apart (one aimed hand to chest, the other the other way) miss with radii
	// 22 + 22; with a head-on reach of 40 each they meet; the reach never counts for bolts crossing at a right angle, flying
	// the same way, or one without reach
	void TestHeadOn()
	{
		const float cos25 = std::cos(25.0f * kPi / 180.0f);
		Touch       t;
		Body        a = Sphere(1, { 0, -100, 0 }, { 0, 100, 0 }, 22), b = Sphere(2, { 0, 100, 60 }, { 0, -100, 60 }, 22);
		CHECK(!FirstTouch(a, b, t, cos25));
		a.reach = b.reach = 40.0f;
		CHECK(HeadOn(a, b, cos25) && HeadOn(b, a, cos25));
		CHECK(FirstTouch(a, b, t, cos25));
		CHECK(t.t > 0.0f && t.t < 0.5f);
		CHECK(!FirstTouch(a, b, t, 2.0f));  // the reach switched off
		Body c = b;
		c.reach = 0.0f;
		CHECK(!HeadOn(a, c, cos25) && !FirstTouch(a, c, t, cos25));
		Body side = Sphere(3, { -100, 0, 60 }, { 100, 0, 60 }, 22);
		side.reach = 40.0f;
		CHECK(!HeadOn(a, side, cos25) && !FirstTouch(a, side, t, cos25));
		Body same = Sphere(4, { 0, -100, 60 }, { 0, 100, 60 }, 22);
		same.reach = 40.0f;
		CHECK(!HeadOn(a, same, cos25));
		Body behind = Sphere(5, { 0, -300, 60 }, { 0, -500, 60 }, 22);  // flying away from it, behind it
		behind.reach = 40.0f;
		CHECK(!HeadOn(a, behind, cos25));
		Body tilted = Sphere(6, { 0, 100, 60 }, { 60, -100, 60 }, 22);  // 16.7 degrees off straight back
		tilted.reach = 40.0f;
		CHECK(HeadOn(a, tilted, cos25) && !HeadOn(a, tilted, std::cos(10.0f * kPi / 180.0f)));
		// the boxes FindContacts sweeps grow by the reach, so the pair is offered at all
		std::vector<Contact> out;
		const std::array     two{ a, b };
		FindContacts(std::span<const Body>(two), [](std::size_t, std::size_t) { return true; }, 8, out, cos25);
		CHECK(out.size() == 1);
		FindContacts(std::span<const Body>(two), [](std::size_t, std::size_t) { return true; }, 8, out);
		CHECK(out.empty());
	}

	void TestSphereBeam()
	{
		Touch      t;
		const Body beam = Beam(9, { -1000, 0, 0 }, { 1000, 0, 0 }, 2);
		// a missile crossing the bolt from y=-100 to y=100: first touch where y = -(5 + 2)
		CHECK(FirstTouch(Sphere(1, { 0, -100, 0 }, { 0, 100, 0 }, 5), beam, t));
		NEAR(t.t, (100.0f - 7.0f) / 200.0f, 1e-4);
		NEAR(t.point.y, -2.0f, 1e-2);
		CHECK(FirstTouch(beam, Sphere(1, { 0, -100, 0 }, { 0, 100, 0 }, 5), t));  // either order
		// passing beyond the end of the bolt
		CHECK(!FirstTouch(Sphere(1, { 1010, -100, 0 }, { 1010, 100, 0 }, 5), beam, t));
		// over it
		CHECK(!FirstTouch(Sphere(1, { 0, -100, 8 }, { 0, 100, 8 }, 5), beam, t));
		CHECK(FirstTouch(Sphere(1, { 0, -100, 6.9f }, { 0, 100, 6.9f }, 5), beam, t));
		// flying along it, already inside
		CHECK(FirstTouch(Sphere(1, { -500, 0, 0 }, { 500, 0, 0 }, 5), beam, t));
		NEAR(t.t, 0.0f, 0);
	}

	void TestSphereBarrier()
	{
		Touch      t;
		const Body wall = Wall(9, { 0, 0, 0 }, { 1, 0, 0 }, 100, 150);
		CHECK(FirstTouch(Sphere(1, { 0, -100, 50 }, { 0, 100, 50 }, 5), wall, t));
		NEAR(t.t, 95.0f / 200.0f, 1e-4);
		NEAR(t.point.y, 0.0f, 1e-2);
		NEAR(t.point.z, 50.0f, 1e-2);
		CHECK(FirstTouch(wall, Sphere(1, { 0, -100, 50 }, { 0, 100, 50 }, 5), t));
		CHECK(!FirstTouch(Sphere(1, { 0, -100, 160 }, { 0, 100, 160 }, 5), wall, t));    // over the top
		CHECK(FirstTouch(Sphere(1, { 0, -100, 154 }, { 0, 100, 154 }, 5), wall, t));     // clipping the top
		CHECK(!FirstTouch(Sphere(1, { 120, -100, 50 }, { 120, 100, 50 }, 5), wall, t));  // beside it
		CHECK(!FirstTouch(Sphere(1, { 0, -100, -10 }, { 0, 100, -10 }, 5), wall, t));    // under it (below its base)
		// a wall turned 45 degrees
		const float s = std::sqrt(0.5f);
		const Body  turned = Wall(9, { 0, 0, 0 }, { s, s, 0 }, 100, 150);
		CHECK(FirstTouch(Sphere(1, { 50, -50, 50 }, { -50, 50, 50 }, 1), turned, t));
		NEAR(t.point.x, 0.0f, 1.0);
		NEAR(DistancePointBarrier({ 0, 10, 50 }, wall), 10.0f, 1e-4);
		NEAR(DistancePointBarrier({ 0, 0, 200 }, wall), 50.0f, 1e-4);
		NEAR(DistancePointBarrier({ 103, 4, 50 }, wall), 5.0f, 1e-4);
	}

	void TestBeamBeamAndOthers()
	{
		Touch t;
		CHECK(FirstTouch(Beam(1, { -10, 0, 0 }, { 10, 0, 0 }, 1), Beam(2, { 0, -10, 1.5f }, { 0, 10, 1.5f }, 1), t));
		CHECK(!FirstTouch(Beam(1, { -10, 0, 0 }, { 10, 0, 0 }, 1), Beam(2, { 0, -10, 2.5f }, { 0, 10, 2.5f }, 1), t));
		CHECK(!FirstTouch(Beam(1, { -10, 0, 0 }, { 10, 0, 0 }, 1), Wall(2, { 0, 0, 0 }, { 0, 1, 0 }, 10, 10), t));
		CHECK(!FirstTouch(Wall(1, { 0, 0, 0 }, { 1, 0, 0 }, 10, 10), Wall(2, { 0, 0, 0 }, { 0, 1, 0 }, 10, 10), t));
	}

	void TestValid()
	{
		CHECK(Valid(Sphere(1, { 0, 0, 0 }, { 1, 1, 1 }, 5)));
		CHECK(!Valid(Sphere(1, { NAN, 0, 0 }, { 1, 1, 1 }, 5)));
		CHECK(!Valid(Sphere(1, { 0, 0, 0 }, { 1, INFINITY, 1 }, 5)));
		CHECK(!Valid(Sphere(1, { 0, 0, 0 }, { 1, 1, 1 }, -1)));
		CHECK(!Valid(Sphere(1, { 0, 0, 0 }, { 1, 1, 1 }, NAN)));
		CHECK(!Valid(Sphere(1, { 2e7f, 0, 0 }, { 1, 1, 1 }, 5)));
		Body b = Sphere(1, { 0, 0, 0 }, { 1, 1, 1 }, 5);
		b.strength = NAN;
		CHECK(!Valid(b));
		b.strength = -1;
		CHECK(!Valid(b));
		b = Sphere(1, { 0, 0, 0 }, { 1, 1, 1 }, 5);
		b.element = static_cast<Element>(99);
		CHECK(!Valid(b));
		b = Sphere(1, { 0, 0, 0 }, { 1, 1, 1 }, 5);
		b.shape = static_cast<Shape>(7);
		CHECK(!Valid(b));
		CHECK(Valid(Wall(1, { 0, 0, 0 }, { 1, 0, 0 }, 10, 10)));
		CHECK(!Valid(Wall(1, { 0, 0, 0 }, { 2, 0, 0 }, 10, 10)));  // not a unit axis
		CHECK(!Valid(Wall(1, { 0, 0, 0 }, { 0, 0, 1 }, 10, 10)));  // not horizontal
		CHECK(!Valid(Wall(1, { 0, 0, 0 }, { 1, 0, 0 }, 0, 10)));   // no width
		CHECK(!Valid(Wall(1, { 0, 0, 0 }, { 1, 0, 0 }, 10, -1)));  // no height
		CHECK(!Valid(Wall(1, { 0, 0, 0 }, { NAN, 0, 0 }, 10, 10)));
		const Box box = Bounds(Wall(1, { 0, 0, 0 }, { 1, 0, 0 }, 10, 20, 1));
		NEAR(box.lo.x, -11, 1e-6);
		NEAR(box.hi.x, 11, 1e-6);
		NEAR(box.hi.z, 21, 1e-6);
		NEAR(box.lo.y, -1, 1e-6);
	}

	// random bodies for the property tests
	Body RandomBody(std::mt19937& g, std::uint32_t id, float span)
	{
		std::uniform_real_distribution<float> pos(-span, span), step(-300.0f, 300.0f), rad(0.0f, 40.0f), unit(0.0f, 1.0f);
		const float                           kind = unit(g);
		const Vec3                            p{ pos(g), pos(g), pos(g) * 0.2f };
		if (kind < 0.75f) {
			// every draw in its own statement: a function's arguments are evaluated in no fixed order, and each compiler
			// (g++, clang, MSVC) must test the same worlds
			const Vec3  move{ step(g), step(g), step(g) * 0.3f };
			const float r = rad(g), strength = 1.0f + unit(g) * 100.0f;
			Body        b = Sphere(id, p, p + move, r, static_cast<Element>(id % kElements), strength,
				1 + id % 7);
			b.immune = unit(g) < 0.1f;  // a cone
			return b;
		}
		if (kind < 0.9f) {
			const Vec3  reach{ step(g) * 3, step(g) * 3, step(g) };
			const float r = rad(g) * 0.2f;
			Body        b = Beam(id, p, p + reach, r);
			b.shooter = 1 + id % 7;
			b.lockable = id % 2 == 0;  // from the id, not a draw: every world stays what it was
			b.bolt = id % 3 == 0;      // the same: a one-shot bolt (BoltsMeet)
			return b;
		}
		const float angle = unit(g) * 2 * kPi;
		const float w = 20 + rad(g) * 5, h = 50 + rad(g) * 5, r = rad(g) * 0.1f;
		Body        b = Wall(id, p, { std::cos(angle), std::sin(angle), 0 }, w, h, r);
		b.shooter = 1 + id % 7;
		return b;
	}

	void TestFindContactsAgainstBruteForce()
	{
		std::mt19937 g(12345);
		std::size_t  total = 0;
		for (int round = 0; round < Rounds(300); ++round) {
			const std::size_t n = 2 + static_cast<std::size_t>(round % 60);
			std::vector<Body> bodies;
			for (std::size_t i = 0; i < n; ++i) {
				bodies.push_back(RandomBody(g, static_cast<std::uint32_t>(i), 200.0f + static_cast<float>(round % 5) * 300.0f));
			}
			if (round % 7 == 0) {
				bodies[0].from.x = NAN;  // an invalid body is skipped, not tested
			}
			const auto           may = [&](std::size_t i, std::size_t j) { return bodies[i].shooter != bodies[j].shooter; };
			std::vector<Contact> fast;
			FindContacts(bodies, may, 100000, fast);
			std::set<std::pair<std::size_t, std::size_t>> slow;
			for (std::size_t i = 0; i < n; ++i) {
				for (std::size_t j = i + 1; j < n; ++j) {
					Touch      t;
					const bool bothImmune = bodies[i].immune && bodies[j].immune && !(bodies[i].lockable && bodies[j].lockable) &&
					                        !(bodies[i].bolt && bodies[j].bolt);
					if (Valid(bodies[i]) && Valid(bodies[j]) && !bothImmune && may(i, j) && FirstTouch(bodies[i], bodies[j], t)) {
						slow.insert({ i, j });
					}
				}
			}
			std::set<std::pair<std::size_t, std::size_t>> got;
			for (std::size_t k = 0; k < fast.size(); ++k) {
				got.insert({ fast[k].a, fast[k].b });
				CHECK(fast[k].a < fast[k].b);
				if (k) {
					CHECK(fast[k - 1].touch.t <= fast[k].touch.t);
				}
				CHECK(fast[k].touch.t >= 0.0f && fast[k].touch.t <= 1.0f);
				CHECK(Finite(fast[k].touch.point));
			}
			CHECK(got == slow);
			CHECK(got.size() == fast.size());  // no pair twice
			total += fast.size();
		}
		CHECK(total > static_cast<std::size_t>(Rounds(200)));  // the random worlds really did collide
		std::printf("  brute force agreed on %zu contacts in %d random worlds\n", total, Rounds(300));
	}

	void TestFindContactsRules()
	{
		std::vector<Body> bodies{
			Sphere(1, { 0, -100, 0 }, { 0, 100, 0 }, 5, Element::kFire, 10, 1),
			Sphere(2, { 0, 100, 0 }, { 0, -100, 0 }, 5, Element::kFrost, 10, 2),
			Sphere(3, { 0, -100, 0 }, { 0, 100, 0 }, 5, Element::kFire, 10, 1),  // same shooter as 1, same path
		};
		std::size_t          asked = 0;
		std::vector<Contact> out;
		FindContacts(bodies, [&](std::size_t i, std::size_t j) { ++asked; return bodies[i].shooter != bodies[j].shooter; }, 10, out);
		CHECK(out.size() == 2);
		CHECK(asked == 3);
		FindContacts(bodies, [&](std::size_t, std::size_t) { return true; }, 1, out);
		CHECK(out.size() == 1);
		// 1 and 3 overlap from the start: the earliest is kept
		if (!out.empty()) {
			NEAR(out[0].touch.t, 0.0f, 0);
		}
		FindContacts(bodies, [&](std::size_t, std::size_t) { return true; }, 0, out);
		CHECK(out.empty());
		FindContacts(std::span<const Body>{}, [&](std::size_t, std::size_t) { return true; }, 10, out);
		CHECK(out.empty());
		// two immune bodies are never offered
		std::vector<Body> walls{ Wall(1, { 0, 0, 0 }, { 1, 0, 0 }, 50, 50), Beam(2, { 0, -50, 10 }, { 0, 50, 10 }, 2) };
		asked = 0;
		FindContacts(walls, [&](std::size_t, std::size_t) { ++asked; return true; }, 10, out);
		CHECK(asked == 0 && out.empty());
		// two held beams crossing are paired only when both may lock; a beam and a wall never are
		for (int both = 0; both < 4; ++both) {
			std::vector<Body> beams{ Beam(1, { -50, 0, 0 }, { 50, 0, 0 }, 2), Beam(2, { 0, -50, 1 }, { 0, 50, 1 }, 2) };
			beams[0].lockable = (both & 1) != 0;
			beams[1].lockable = (both & 2) != 0;
			FindContacts(beams, [&](std::size_t, std::size_t) { return true; }, 10, out);
			CHECK(out.size() == (both == 3 ? 1u : 0u));
		}
		// two one-shot bolts crossing are paired only when both are marked bolts (BoltsMeet), though both are immune
		for (int both = 0; both < 4; ++both) {
			std::vector<Body> bolts{ Beam(1, { -50, 0, 0 }, { 50, 0, 0 }, 2), Beam(2, { 0, -50, 1 }, { 0, 50, 1 }, 2) };
			bolts[0].bolt = (both & 1) != 0;
			bolts[1].bolt = (both & 2) != 0;
			FindContacts(bolts, [&](std::size_t, std::size_t) { return true; }, 10, out);
			CHECK(out.size() == (both == 3 ? 1u : 0u));
		}
		std::vector<Body> beamWall{ Beam(1, { -50, 0, 10 }, { 50, 0, 10 }, 2), Wall(2, { 0, 0, 0 }, { 0, 1, 0 }, 50, 50) };
		beamWall[0].lockable = beamWall[1].lockable = true;
		FindContacts(beamWall, [&](std::size_t, std::size_t) { return true; }, 10, out);
		CHECK(out.empty());
		// far apart in x: the sweep stops early and never asks
		std::vector<Body> apart{ Sphere(1, { 0, 0, 0 }, { 1, 0, 0 }, 5), Sphere(2, { 5000, 0, 0 }, { 5001, 0, 0 }, 5) };
		asked = 0;
		FindContacts(apart, [&](std::size_t, std::size_t) { ++asked; return true; }, 10, out);
		CHECK(asked == 0);
		// same x band, apart in y
		std::vector<Body> apartY{ Sphere(1, { 0, 0, 0 }, { 1, 0, 0 }, 5), Sphere(2, { 0, 5000, 0 }, { 1, 5000, 0 }, 5) };
		asked = 0;
		FindContacts(apartY, [&](std::size_t, std::size_t) { ++asked; return true; }, 10, out);
		CHECK(asked == 0);
	}

	void TestTable()
	{
		const Table t = DefaultTable();
		const auto  at = [&](Element a, Element b) { return t[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)]; };
		CHECK(at(Element::kFire, Element::kFrost) == Action::kAnnihilate);
		CHECK(at(Element::kFrost, Element::kFire) == Action::kAnnihilate);
		CHECK(at(Element::kForce, Element::kPhysical) == Action::kWins);
		CHECK(at(Element::kPhysical, Element::kForce) == Action::kLoses);
		CHECK(at(Element::kForce, Element::kForce) == Action::kPass);
		CHECK(at(Element::kFire, Element::kFire) == Action::kClash);
		CHECK(at(Element::kShock, Element::kPhysical) == Action::kClash);
		for (std::size_t i = 0; i < kElements; ++i) {
			for (std::size_t j = 0; j < kElements; ++j) {
				CHECK(t[i][j] == Mirror(t[j][i]));  // the table is always consistent with its mirror
			}
		}
		Table u = DefaultTable();
		SetReaction(u, Element::kFire, Element::kFire, Action::kWins);
		CHECK(u[0][0] == Action::kClash);
		SetReaction(u, static_cast<Element>(50), Element::kFire, Action::kPass);  // ignored, no crash
		CHECK(Mirror(Action::kWins) == Action::kLoses && Mirror(Action::kLoses) == Action::kWins && Mirror(Action::kClash) == Action::kClash);
		Element e{};
		CHECK(ParseElement(" frost ", e) && e == Element::kFrost);
		CHECK(ParseElement("PHYSICAL", e) && e == Element::kPhysical);
		CHECK(!ParseElement("Frosty", e));
		CHECK(!ParseElement("", e));
		Action a{};
		CHECK(ParseAction("beats", a) && a == Action::kWins);
		CHECK(ParseAction("Cancel", a) && a == Action::kAnnihilate);
		CHECK(!ParseAction("Explode", a));
		for (std::size_t i = 0; i < kElements; ++i) {
			Element back{};
			CHECK(ParseElement(ElementName(static_cast<Element>(i)), back) && back == static_cast<Element>(i));
		}
		CHECK(ElementName(static_cast<Element>(99)) == "?");
	}

	void TestResolve()
	{
		const Table t = DefaultTable();
		using enum Element;
		// the contest
		auto o = Resolve(t, 2.0f, true, { kFire, 100, false }, { kShock, 40, false });
		CHECK(o.happened && !o.killA && o.killB);
		NEAR(o.strengthA, 60.0f, 1e-4);
		o = Resolve(t, 2.0f, false, { kFire, 100, false }, { kShock, 40, false });
		CHECK(!o.killA && o.killB);
		NEAR(o.strengthA, 100.0f, 0);
		o = Resolve(t, 2.0f, true, { kFire, 30, false }, { kShock, 40, false });
		CHECK(o.killA && o.killB);
		o = Resolve(t, 2.0f, true, { kShock, 40, false }, { kFire, 100, false });
		CHECK(o.killA && !o.killB);
		NEAR(o.strengthB, 60.0f, 1e-4);
		// opposites cancel whatever their size
		o = Resolve(t, 2.0f, true, { kFire, 1000, false }, { kFrost, 1, false });
		CHECK(o.killA && o.killB);
		// force wins
		o = Resolve(t, 2.0f, true, { kForce, 1, true }, { kFire, 1000, false });
		CHECK(!o.killA && o.killB);
		o = Resolve(t, 2.0f, true, { kFire, 1000, false }, { kForce, 1, true });
		CHECK(o.killA && !o.killB);
		o = Resolve(t, 2.0f, true, { kForce, 1, true }, { kForce, 1, false });
		CHECK(!o.happened);
		// immune sides
		o = Resolve(t, 2.0f, true, { kShock, 10, true }, { kFire, 1000, false });  // a weak bolt against a big fireball
		CHECK(!o.killA && !o.killB && o.happened);
		NEAR(o.strengthB, 990.0f, 1e-3);
		NEAR(o.strengthA, 10.0f, 0);                                             // an immune side is never weakened
		o = Resolve(t, 2.0f, true, { kShock, 10, true }, { kFire, 12, false });  // even: only the mortal one goes
		CHECK(!o.killA && o.killB);
		o = Resolve(t, 2.0f, true, { kShock, 10, true }, { kFire, 12, true });
		CHECK(!o.happened);
		o = Resolve(t, 2.0f, true, { kFrost, 10, true }, { kFire, 1000, false });  // a frost wall stops any fire
		CHECK(!o.killA && o.killB);
		// ratio 1: equals both go; exactly beaten goes to zero and dies
		o = Resolve(t, 1.0f, true, { kFire, 50, false }, { kShock, 50, false });
		CHECK(o.killA && o.killB);
		o = Resolve(t, 1.0f, true, { kFire, 51, false }, { kShock, 50, false });
		CHECK(!o.killA && o.killB);
		NEAR(o.strengthA, 1.0f, 1e-4);
		// bad input is survived
		o = Resolve(t, NAN, true, { kFire, NAN, false }, { kShock, 50, false });
		CHECK(o.killA);                                                            // a NaN strength counts as none
		o = Resolve(t, 0.5f, true, { kFire, 100, false }, { kShock, 60, false });  // a ratio below 1 is taken as 1
		CHECK(!o.killA && o.killB);
		o = Resolve(t, 2.0f, true, { static_cast<Element>(42), 1, false }, { kFire, 1, false });
		CHECK(!o.happened);
		o = Resolve(t, 2.0f, true, { kFire, 0, false }, { kShock, 0, false });
		CHECK(o.killA && o.killB);
		// pass
		Table p = DefaultTable();
		SetReaction(p, kFire, kShock, Action::kPass);
		o = Resolve(p, 2.0f, true, { kFire, 100, false }, { kShock, 1, false });
		CHECK(!o.happened && !o.killA && !o.killB);
		// symmetry: swapping the sides swaps the outcome, for any table and strengths
		std::mt19937                          g(7);
		std::uniform_real_distribution<float> s(0.0f, 200.0f);
		std::uniform_int_distribution<int>    act(0, 4), el(0, static_cast<int>(kElements) - 1), coin(0, 3);
		for (int i = 0; i < Rounds(20000); ++i) {
			Table r = DefaultTable();
			for (int k = 0; k < 6; ++k) {
				const auto e1 = static_cast<Element>(el(g)), e2 = static_cast<Element>(el(g));
				const auto a = static_cast<Action>(act(g));
				SetReaction(r, e1, e2, a);
			}
			const Element ea = static_cast<Element>(el(g)), eb = static_cast<Element>(el(g));
			const float   sa = s(g), sb = s(g), ratio = 1.0f + s(g) / 50.0f;
			const bool    ia = coin(g) == 0, ib = coin(g) == 0, weaken = coin(g) < 2;
			const auto    x = Resolve(r, ratio, weaken, { ea, sa, ia }, { eb, sb, ib });
			const auto    y = Resolve(r, ratio, weaken, { eb, sb, ib }, { ea, sa, ia });
			CHECK(x.killA == y.killB && x.killB == y.killA && x.happened == y.happened);
			NEAR(x.strengthA, y.strengthB, 1e-4);
			if (ia) {
				CHECK(!x.killA && x.strengthA == sa);
			}
			CHECK(x.strengthA >= 0.0f && x.strengthB >= 0.0f && x.strengthA <= sa && x.strengthB <= sb);
			CHECK(!(x.killA && x.strengthA != 0.0f));
		}
	}

	void TestStrength()
	{
		Tuning t;
		NEAR(BaseStrength(Kind::kSpell, 41, 1, 0, t), 41.0f, 1e-4);
		NEAR(BaseStrength(Kind::kSpell, 41, 2.2f, 0, t), 90.2f, 1e-3);  // dual cast
		NEAR(BaseStrength(Kind::kSpell, 1, 1, 0, t), 5.0f, 1e-4);       // the floor
		NEAR(BaseStrength(Kind::kStream, 20, 1, 0, t), 3.0f, 1e-4);
		NEAR(BaseStrength(Kind::kArrow, 0, 1, 18, t), 36.0f, 1e-4);
		// a lock's design is sized by the whole stream: a spray counts its spell's cost, as a bolt of the same cost does, never one particle's
		NEAR(StreamStrength(41, 1, t), 41.0f, 1e-4);
		NEAR(StreamStrength(41, 1, t), BaseStrength(Kind::kStream, 41, 1, 0, t) / t.streamShare, 1e-3);
		CHECK(DesignSize(StreamStrength(118, 1, t)) > 1.25f && DesignSize(BaseStrength(Kind::kStream, 118, 1, 0, t)) < 0.8f);
		NEAR(BaseStrength(Kind::kArrow, 0, 1, 0, t), 2.0f, 1e-4);  // at least one point of damage
		NEAR(BaseStrength(Kind::kVoice, 0, 1, 0, t), 200.0f, 1e-4);
		NEAR(BaseStrength(Kind::kCone, 50, 1, 0, t), 50.0f, 1e-4);
		// nonsense in, something sane out
		for (const float bad : { NAN, INFINITY, -INFINITY, -5.0f, 0.0f, 1e30f }) {
			for (const Kind k : { Kind::kSpell, Kind::kStream, Kind::kArrow, Kind::kVoice, Kind::kBeam, Kind::kBarrier, Kind::kCone }) {
				const float s = BaseStrength(k, bad, bad, bad, t);
				CHECK(std::isfinite(s) && s >= 0.01f && s <= 1e9f);
			}
		}
		Tuning weird{ NAN, -1, INFINITY, -3 };
		CHECK(std::isfinite(BaseStrength(Kind::kStream, 10, 1, 0, weird)));
		CHECK(std::isfinite(BaseStrength(Kind::kVoice, 10, 1, 0, weird)));
		NEAR(ConeRadius(10, 100, 0.5f), 60.0f, 1e-4);
		NEAR(ConeRadius(-10, -100, 0.5f), 0.0f, 0);
		NEAR(ConeRadius(NAN, 100, NAN), 0.0f, 0);
		NEAR(ConeRadius(10, 1e20f, 10), 1.0e4f, 0);
	}

	void TestClassify()
	{
		std::array<std::vector<std::string>, kElements> kw;
		kw[0] = { "MagicDamageFire" };
		kw[1] = { "MagicDamageFrost" };
		kw[2] = { "MagicDamageShock", "MyShock" };
		const std::string_view fireFrost[]{ "MagicDamageFrost", "magicdamagefire" };
		CHECK(Classify({ fireFrost, "", false, false }, kw) == Element::kFire);  // the first element's list wins
		const std::string_view mine[]{ "Unrelated", "MYSHOCK" };
		CHECK(Classify({ mine, "ResistFire", false, false }, kw) == Element::kShock);  // keywords before the resist
		CHECK(Classify({ {}, "ResistFrost", false, false }, kw) == Element::kFrost);
		CHECK(Classify({ {}, "ElectricResist", false, false }, kw) == Element::kShock);
		CHECK(Classify({ {}, "PoisonResist", false, false }, kw) == Element::kPoison);
		CHECK(Classify({ {}, "", true, true }, kw) == Element::kForce);
		CHECK(Classify({ {}, "", true, false }, kw) == Element::kArcane);
		CHECK(Classify({ {}, "", false, true }, kw) == Element::kArcane);
		CHECK(Classify({ {}, "MagicResist", false, false }, kw) == Element::kArcane);
		std::array<std::vector<std::string>, kElements> none;
		CHECK(Classify({ fireFrost, "", false, false }, none) == Element::kArcane);
	}

	void TestLimiter()
	{
		Limiter l;
		l.BeginFrame(10.0, 2, 0.5f);
		CHECK(l.Allow(1));
		CHECK(!l.Allow(1));  // cooldown
		CHECK(l.Allow(2));
		CHECK(!l.Allow(3));  // the frame's cap
		l.BeginFrame(10.2, 2, 0.5f);
		CHECK(!l.Allow(1));
		CHECK(l.Allow(3));
		l.BeginFrame(10.6, 2, 0.5f);
		CHECK(l.Allow(1));
		l.BeginFrame(1.0, 2, 0.5f);  // a save was loaded: the clock went back
		CHECK(l.Allow(1));
		l.BeginFrame(2.0, 0, 0.0f);
		CHECK(!l.Allow(99));
		l.BeginFrame(3.0, -5, NAN);
		CHECK(!l.Allow(99));
		for (std::uint64_t k = 0; k < 1000; ++k) {
			l.BeginFrame(4.0 + static_cast<double>(k) * 0.001, 1, 0.1f);
			CHECK(l.Allow(k));
		}
		l.BeginFrame(100.0, 1, 0.1f);  // long after: the old keys are forgotten
		CHECK(l.Remembered() == 0);
	}

	void TestFormRef()
	{
		FormRef r;
		CHECK(ParseFormRef("0x012EB7~Skyrim.esm", r) && r.file == "Skyrim.esm" && r.id == 0x12EB7 && r.editorID.empty());
		CHECK(ParseFormRef(" 0XABC ~ My Mod.esp ", r) && r.file == "My Mod.esp" && r.id == 0xABC);
		CHECK(ParseFormRef("00F1A2~Dawnguard.esm", r) && r.file == "Dawnguard.esm" && r.id == 0xF1A2);
		CHECK(ParseFormRef("FFFFFFFF~Update.esm", r) && r.id == 0xFFFFFFFF);
		CHECK(ParseFormRef("MyProjectile_01", r) && r.file.empty() && r.editorID == "MyProjectile_01");
		CHECK(ParseFormRef("0x1~My~Mod.esp", r) && r.file == "My~Mod.esp");
		for (const char* bad : { "", "   ", "~", "0x1~", "0x~Skyrim.esm", "0xZZ~Skyrim.esm", "0x123456789~Skyrim.esm", "Skyrim.esm|0x12", "has space",
				 "-1~Skyrim.esm", "+1~Skyrim.esm", "12 34~Skyrim.esm" }) {
			CHECK(!ParseFormRef(bad, r));
		}
		// a line of them: a comma, a semicolon, a hash and a tilde may stand in a plugin's name
		using Items = std::vector<std::string_view>;
		CHECK((FormItems("0x801~Fire, Ice; and #1.esp, 0x802~A.esm;a note, more") == Items{ "0x801~Fire, Ice; and #1.esp", "0x802~A.esm" }));
		CHECK((FormItems(" MyProj ,, Other # 0x1~B.esp") == Items{ "MyProj", "Other" }));
		// one that names no plugin file ends at its comma: the next one is not lost with it
		CHECK((FormItems("0xZZ~Missing, 0x801~Real.esp") == Items{ "0xZZ~Missing", "0x801~Real.esp" }));
		CHECK((FormItems("0x1~no ending,2~B.esm") == Items{ "0x1~no ending", "2~B.esm" }));
		CHECK((FormItems("0x1~a.esp.backup.ESL,X") == Items{ "0x1~a.esp.backup.ESL", "X" }));
		CHECK((FormItems("0x1~no ending, X ; n") == Items{ "0x1~no ending", "X" }) && FormItems(" ; 0x1~A.esp").empty() && FormItems("").empty() && FormItems("\v\r, \f").empty());
	}

	void TestIni()
	{
		{
			// the menu's sections as people edit them: a mark, notes, any line end, any case, words for on and off
			Config                   c;
			std::vector<std::string> w;
			CHECK(ReadMenu(
				"\xEF\xBB\xBF; a comment\r\n[Settings]\r\nEnabled=0\r\n[clashes]\r\nClashes = off\r\nWho=1 ; inline\r\nHeadOnCatch=+70\r"
				"ClashLight=-5\nWeakenSurvivor=no\nClashLightPreferred=nan\nLogClashes=yes\n[ Struggles ]\nBarScale=1.5\nBarNames=1\n",
				c, w));
			CHECK(!c.enabled && c.who == 1 && !c.weakenSurvivor && c.debugLog && c.struggle.barNames);
			NEAR(c.headOnCatch, 70.0f, 0);
			NEAR(c.struggle.barScale, 1.5f, 0);
			NEAR(c.clashLight, 0.0f, 0);             // held at the end of its range
			NEAR(c.clashLightPreferred, 100.0f, 0);  // nan refused, the default kept
			CHECK(w.size() == 2);
		}
		{
			// the rules reader: a line before any section, a foreign section told once, a broken one, no =, no key
			Config                   c;
			std::vector<std::string> w;
			ParseRules("Fire=A\n[Nope]\nx=1\ny=2\n[Elements]\nWho\n=5\nFrost=B\n[Elements\nFrost=C\n", c, w);
			CHECK((c.keywords[1] == std::vector<std::string>{ "B" }) && c.keywords[0] == Config{}.keywords[0]);
			CHECK(w.size() == 5);
			for (const auto& s : w) {
				CHECK(s.starts_with("line "));
			}
		}
		{
			Config                   c;
			std::vector<std::string> w;
			ParseRules("[Elements]\nFire=A, B ,,b\nFrost=+X\nFrost=+x, Y\nShock=\nWater=Z\n", c, w);
			CHECK((c.keywords[0] == std::vector<std::string>{ "A", "B" }));                      // replaced, empties and case-duplicates dropped
			CHECK((c.keywords[1] == std::vector<std::string>{ "MagicDamageFrost", "X", "Y" }));  // appended
			CHECK(c.keywords[2].empty());
			CHECK(w.size() == 1);
		}
		{
			Config                   c;
			std::vector<std::string> w;
			ParseRules(
				"[Reactions]\nFire.Shock=Pass\nArcane vs Physical=Wins\n*.Poison=Annihilate\nPhysical.*=Loses\nFire.Nope=Pass\n"
				"Fire=Pass\nFire.Frost=Boom\nA.B.C=Pass\n",
				c, w);
			const auto at = [&](Element a, Element b) { return c.reactions[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)]; };
			CHECK(at(Element::kFire, Element::kShock) == Action::kPass && at(Element::kShock, Element::kFire) == Action::kPass);
			CHECK(at(Element::kPoison, Element::kFire) == Action::kAnnihilate);
			CHECK(at(Element::kPhysical, Element::kArcane) == Action::kLoses && at(Element::kArcane, Element::kPhysical) == Action::kWins);
			CHECK(at(Element::kPhysical, Element::kPhysical) == Action::kClash);  // a wildcard never sets an element against itself to Wins/Loses
			CHECK(at(Element::kPhysical, Element::kPoison) == Action::kLoses);    // later lines win
			CHECK(at(Element::kFire, Element::kFrost) == Action::kAnnihilate);
			CHECK(w.size() == 4);
			for (std::size_t i = 0; i < kElements; ++i) {
				for (std::size_t j = 0; j < kElements; ++j) {
					CHECK(c.reactions[i][j] == Mirror(c.reactions[j][i]));
				}
			}
		}
		{
			Config                   c;
			std::vector<std::string> w;
			ParseRules("[Exclude]\nForms=0x10F7ED~Skyrim.esm, Bad Thing, MyProj ; a note\nMore=10F7ED~Skyrim.esm,1~Dawn, guard; #2.esm\n", c, w);
			CHECK(c.exclude.size() == 3 && c.exclude.back().file == "Dawn, guard; #2.esm");  // the duplicate is kept once
			CHECK(w.size() == 1);
		}
		{
			// a flood of bad lines is capped in the warnings
			std::string text = "[Elements]\n";
			for (int i = 0; i < 1000; ++i) {
				text += "Bad" + std::to_string(i) + "=1\n";
			}
			Config                   c;
			std::vector<std::string> w;
			ParseRules(text, c, w);
			CHECK(w.size() == 200);
		}
		// what the menu writes reads back exactly
		std::mt19937                          g(99);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		for (int round = 0; round < 500; ++round) {
			Config                   c;
			std::vector<std::string> w;
			c.enabled = u(g) < 0.5f;
			c.who = u(g) < 0.5f ? 1 : 0;
			c.ignoreAllies = u(g) < 0.5f;
			c.maxDistance = 500 + u(g) * 29500;
			c.radiusScale = 0.1f + u(g) * 9.9f;
			c.radiusBonus = u(g) * 200;
			c.minRadius = u(g) * 100;
			c.maxRadius = 1 + u(g) * 1999;
			c.barrierHeight = 10 + u(g) * 990;
			c.headOnCatch = u(g) * 300;
			c.headOnCone = u(g) * 60;
			c.overpowerRatio = 1 + u(g) * 99;
			c.weakenSurvivor = u(g) < 0.5f;
			c.weakenDamage = u(g) < 0.5f;
			c.tuning.streamShare = u(g) * 10;
			c.tuning.arrowScale = u(g) * 100;
			c.tuning.shoutStrength = u(g) * 100000;
			c.tuning.minSpellStrength = u(g) * 1000;
			c.explosions = u(g) < 0.5f;
			c.safeExplosionsOnly = u(g) < 0.5f;
			c.standInBursts = u(g) < 0.5f;
			c.boltsMeet = u(g) < 0.5f;
			c.boltLinger = u(g);
			c.burstScale = 0.5f + u(g) * 2.5f;
			c.maxExplosionsPerFrame = static_cast<int>(u(g) * 32);
			c.explosionCooldown = u(g) * 5;
			c.maxContactsPerFrame = 1 + static_cast<int>(u(g) * 511);
			c.skillXP = u(g) * 1000;
			c.modEvents = u(g) < 0.5f;
			c.debugLog = u(g) < 0.5f;
			auto& k = c.struggle;
			k.enabled = u(g) < 0.5f;
			k.sprays = u(g) < 0.5f;
			k.beams = u(g) < 0.5f;
			k.breath = u(g) < 0.5f;
			k.opposites = u(g) < 0.5f;
			k.beamsStop = u(g) < 0.5f;
			k.betweenOthers = u(g) < 0.5f;
			k.creatures = u(g) < 0.5f;
			k.chance = u(g) * 100;
			k.dragonChance = u(g) * 100;
			k.pushTime = 1 + u(g) * 29;
			k.maxTime = u(g) * 60;
			k.skillAlwaysWins = u(g) < 0.5f;
			k.skillSource = static_cast<int>(u(g) * 3);
			k.skillWeight = u(g) * 3;
			k.levelWeight = u(g) * 3;
			k.spellWeight = u(g) * 2;
			k.magickaWeight = u(g) * 2;
			k.dualBonus = 1 + u(g) * 2;
			k.breathStrength = 1 + u(g) * 499;
			k.wordBonus = u(g);
			k.enemyPower = 0.25f + u(g) * 3.75f;
			k.dragonPower = 0.25f + u(g) * 3.75f;
			k.magickaPressure = u(g) * 3;
			k.rally = u(g) < 0.5f;
			k.rallyPower = 1 + u(g) * 2;
			k.breakpoint = u(g) < 0.5f;
			k.breakpointShove = u(g);
			k.breakpointBeat = 1 + u(g) * 2;
			k.breakpointPower = 1 + u(g) * 3;
			k.breakCast = u(g) < 0.5f;
			k.breakTime = u(g) * 5;
			k.stagger = u(g) < 0.5f;
			k.staggerPlayer = u(g) < 0.5f;
			k.staggerStrength = u(g);
			k.overwhelmDamage = u(g) * 5;
			k.finishers = u(g) < 0.5f;
			k.finisherForce = u(g) * 20;
			k.intimidate = u(g) < 0.5f;
			k.xp = u(g) * 200;
			k.messages = u(g) < 0.5f;
			k.lockBursts = u(g) < 0.5f;
			k.cameraShake = u(g);
			k.bar = u(g) < 0.5f;
			k.barHeight = u(g) * 100;
			k.barScale = 0.5f + u(g) * 1.5f;
			k.barOpacity = 0.1f + u(g) * 0.9f;
			k.barNames = u(g) < 0.5f;
			k.barSkills = u(g) < 0.5f;
			const Config back = Stored(c, w);
			CHECK(w.empty());
			const auto& kb = back.struggle;
			CHECK(kb.enabled == k.enabled && kb.sprays == k.sprays && kb.beams == k.beams && kb.breath == k.breath && kb.opposites == k.opposites &&
				  kb.beamsStop == k.beamsStop && kb.betweenOthers == k.betweenOthers && kb.creatures == k.creatures && kb.chance == k.chance &&
				  kb.dragonChance == k.dragonChance && kb.pushTime == k.pushTime && kb.maxTime == k.maxTime);
			CHECK(kb.skillAlwaysWins == k.skillAlwaysWins && kb.skillSource == k.skillSource && kb.skillWeight == k.skillWeight &&
				  kb.levelWeight == k.levelWeight && kb.spellWeight == k.spellWeight && kb.magickaWeight == k.magickaWeight &&
				  kb.dualBonus == k.dualBonus && kb.breathStrength == k.breathStrength && kb.wordBonus == k.wordBonus &&
				  kb.enemyPower == k.enemyPower && kb.dragonPower == k.dragonPower && kb.magickaPressure == k.magickaPressure &&
				  kb.rally == k.rally && kb.rallyPower == k.rallyPower);
			CHECK(kb.breakpoint == k.breakpoint && kb.breakpointShove == k.breakpointShove && kb.breakpointBeat == k.breakpointBeat &&
				  kb.breakpointPower == k.breakpointPower);
			CHECK(kb.breakCast == k.breakCast && kb.breakTime == k.breakTime && kb.stagger == k.stagger && kb.staggerPlayer == k.staggerPlayer &&
				  kb.staggerStrength == k.staggerStrength && kb.overwhelmDamage == k.overwhelmDamage && kb.finishers == k.finishers &&
				  kb.finisherForce == k.finisherForce && kb.intimidate == k.intimidate && kb.xp == k.xp && kb.messages == k.messages);
			CHECK(kb.lockBursts == k.lockBursts && kb.cameraShake == k.cameraShake && kb.bar == k.bar && kb.barHeight == k.barHeight &&
				  kb.barScale == k.barScale && kb.barOpacity == k.barOpacity && kb.barNames == k.barNames && kb.barSkills == k.barSkills);
			CHECK(k.skillSource >= 0 && k.skillSource <= 2);
			CHECK(back.enabled == c.enabled && back.who == c.who && back.ignoreAllies == c.ignoreAllies && back.maxDistance == c.maxDistance &&
				  back.radiusScale == c.radiusScale && back.radiusBonus == c.radiusBonus && back.minRadius == c.minRadius &&
				  back.maxRadius == c.maxRadius && back.barrierHeight == c.barrierHeight && back.headOnCatch == c.headOnCatch &&
				  back.headOnCone == c.headOnCone && back.overpowerRatio == c.overpowerRatio &&
				  back.weakenSurvivor == c.weakenSurvivor && back.weakenDamage == c.weakenDamage &&
				  back.tuning.streamShare == c.tuning.streamShare && back.tuning.arrowScale == c.tuning.arrowScale &&
				  back.tuning.shoutStrength == c.tuning.shoutStrength && back.tuning.minSpellStrength == c.tuning.minSpellStrength &&
				  back.explosions == c.explosions && back.safeExplosionsOnly == c.safeExplosionsOnly && back.standInBursts == c.standInBursts &&
				  back.burstScale == c.burstScale && back.boltsMeet == c.boltsMeet && back.boltLinger == c.boltLinger &&
				  back.maxExplosionsPerFrame == c.maxExplosionsPerFrame && back.explosionCooldown == c.explosionCooldown &&
				  back.maxContactsPerFrame == c.maxContactsPerFrame && back.skillXP == c.skillXP && back.modEvents == c.modEvents &&
				  back.debugLog == c.debugLog);
		}
		// the defaults written and read are a fresh Config again
		const Config             fresh;
		std::vector<std::string> w;
		CHECK(SettingValues(Stored(fresh, w)) == SettingValues(fresh) && w.empty());
		const Range r = RangeOf("radiusbonus");
		CHECK(r.lo == 0.0f && r.hi == 200.0f);
		CHECK(RangeOf("nothing").lo == 0.0f && RangeOf("nothing").hi == 0.0f);

		// every setting has one home: a line of the menu's file or a number of the advanced file, each key once over both, with a range
		const std::string     text = WriteMenu(fresh);
		std::set<std::string> keys;
		const auto            low = [](std::string_view a_key) {
			std::string out(a_key);
			std::ranges::transform(out, out.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
			return out;
		};
		std::size_t written = 0;
		for (std::size_t start = 0; start < text.size();) {
			const auto        end = text.find('\n', start);
			const std::string line = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
			start = end == std::string::npos ? text.size() : end + 1;
			if (const auto eq = line.find('='); !line.empty() && line[0] != ';' && line[0] != '[' && eq != std::string::npos) {
				keys.insert(low(line.substr(0, eq)));
				++written;
			}
		}
		CHECK(written == 39);
		CHECK(text.starts_with("\n[Clashes]\n; ") && text.find("\nClashes=1\n") < text.find("\n[Struggles]\n") && text.find("\nStruggles=1\n") > text.find("\n[Struggles]\n"));
		CHECK(Numbers().size() == 59 && NumbersOf(fresh).size() == 59);
		for (const auto& n : Numbers()) {
			CHECK(!n.section.empty() && n.hi > n.lo && n.def >= n.lo && n.def <= n.hi && RangeOf(n.key).hi == n.hi);
			keys.insert(low(n.key));
			++written;
		}
		CHECK(keys.size() == 98 && written == 98 && SettingValues(fresh).size() == 98);
		{
			// the menu's sections read as people edit them: any case, spaces, notes, words for on and off, the last of two lines, the two
			// sections swapped, Windows line ends; other sections left alone
			Config                   c;
			std::vector<std::string> said;
			CHECK(ReadMenu("\xEF\xBB\xBF[Settings]\r\nEnabled=0\r\n[ clashes ]\r\n CLASHES = off ; note\r\nWho=1\r\nWho=0\r\nWho=1\r\nRally=no\r\n[STRUGGLES]\r\nClashLight=250\r\n", c, said));
			CHECK(!c.enabled && c.who == 1 && !c.struggle.rally && c.clashLight == 250.0f && said.empty());
			// what it cannot use keeps the default and is said
			Config d;
			CHECK(ReadMenu("[Clashes]\nWho=both\nClashLight=999\nPushTime=5\nNope=1\nBoltsMeet=2\n", d, said));
			CHECK(d.who == 0 && d.clashLight == 300.0f && d.struggle.pushTime == Config{}.struggle.pushTime && d.boltsMeet && said.size() == 5);
			CHECK(said.size() == 5 && said[2].find("Advanced Settings") != std::string::npos);
			// neither section there: nothing is taken, and the caller hears it
			CHECK(!ReadMenu("", d, said) && !ReadMenu("[Settings]\nClashes=0\n", d, said) && d.enabled);
			// a flood is capped
			said.clear();
			std::string flood = "[Clashes]\n";
			for (int i = 0; i < 1000; ++i) {
				flood += std::string(200, 'x') + "=1\n";
			}
			CHECK(ReadMenu(flood, d, said) && said.size() == 64 && said[0].size() < 100);
		}
		{
			// a page's change goes in alone: what another thread changed meanwhile stays
			Config now, drawn, edited;
			now.boltsMeet = false;  // changed since the page drew
			now.struggle.pushTime = 9;
			edited.who = 1;
			edited.struggle.pushTime = 3;  // no menu setting: never taken from a page
			TakeMenu(now, edited, drawn);
			CHECK(now.who == 1 && !now.boltsMeet && now.struggle.pushTime == 9.0f);
		}
		{
			// a rules file sets rules alone
			Config                   c;
			std::vector<std::string> said;
			ParseRules("[Clashes]\nClashes=0\nWho=1\n[Elements]\nFire=A\n[Struggle]\nPushTime=9\n", c, said);
			CHECK(c.enabled && c.who == 0 && c.struggle.pushTime == Config{}.struggle.pushTime && c.keywords[0].size() == 1 && said.size() == 2);
			// numbers out of range or none are held or left
			std::vector<float> wild(Numbers().size(), std::numeric_limits<float>::quiet_NaN());
			wild[0] = 1e9f;
			SetNumbers(c, wild);
			CHECK(NumbersOf(c)[0] == Numbers()[0].hi && NumbersOf(c)[1] == Numbers()[1].def);
			SetNumbers(c, std::vector<float>{ 600.0f });
			CHECK(NumbersOf(c)[0] == 600.0f);
		}
		const Range push = RangeOf("PushTime"), scale = RangeOf("barscale"), source = RangeOf("SkillSource");
		CHECK(push.lo == 1.0f && push.hi == 30.0f);
		CHECK(scale.lo == 0.5f && scale.hi == 2.0f);
		CHECK(source.lo == 0.0f && source.hi == 2.0f);
	}

	void TestFrameDecisions()
	{
		Config c;  // bonus 12, scale 1, min 4, max 256
		NEAR(Radius(10, c), 22.0f, 1e-5);
		NEAR(Radius(0, c), 12.0f, 1e-5);
		NEAR(Radius(-5, c), 12.0f, 1e-5);
		NEAR(Radius(NAN, c), 12.0f, 1e-5);
		NEAR(Radius(1e9f, c), 256.0f, 0);
		NEAR(Radius(900.0f, c, true), 912.0f, 1e-3);  // a shout's cone far out: not cut at 256
		NEAR(Radius(1e9f, c, true), 1.0e4f, 0);
		c.radiusBonus = 0;
		NEAR(Radius(1, c), 4.0f, 0);  // the minimum
		c.maxRadius = 2;              // a maximum below the minimum: the minimum wins
		NEAR(Radius(100, c), 4.0f, 0);
		c.radiusScale = NAN;
		c.maxRadius = 256;
		NEAR(Radius(10, c), 10.0f, 1e-5);
		for (int i = 0; i < 64; ++i) {
			const float h = static_cast<float>(i) * 0.3f - 6.0f;
			const Vec3  across = BarrierAcross(h);
			NEAR(Length(across), 1.0f, 1e-5);
			NEAR(across.z, 0.0f, 0);
			NEAR(Dot(across, DirectionFromAngles(0.0f, h)), 0.0f, 1e-5);  // square to the way it faces
			Body wall = Wall(1, { 0, 0, 0 }, across, 10, 10);
			CHECK(Valid(wall));
		}
		CHECK(Valid(Wall(1, { 0, 0, 0 }, BarrierAcross(NAN), 10, 10)));

		// first sight: back along the velocity, never further than flown
		Vec3 p = Backtrack({ 100, 0, 0 }, { 1000, 0, 0 }, { 0, 0, 0 }, 0.05f, 1000.0f);
		NEAR(p.x, 50.0f, 1e-3);
		p = Backtrack({ 100, 0, 0 }, { 1000, 0, 0 }, { 0, 0, 0 }, 0.05f, 20.0f);
		NEAR(p.x, 80.0f, 1e-3);
		p = Backtrack({ 100, 0, 0 }, { 0, 0, 0 }, { 0, 2000, 0 }, 0.05f, NAN);  // the fallback velocity, no limit
		NEAR(p.y, -100.0f, 1e-3);
		p = Backtrack({ 100, 0, 0 }, { NAN, 0, 0 }, { 0, 0, 0 }, 0.05f, 10.0f);
		CHECK(p == (Vec3{ 100, 0, 0 }));
		p = Backtrack({ 100, 0, 0 }, { 1000, 0, 0 }, { 0, 0, 0 }, NAN, 10.0f);
		CHECK(p == (Vec3{ 100, 0, 0 }));
		p = Backtrack({ 100, 0, 0 }, { 1000, 0, 0 }, { 0, 0, 0 }, 0.05f, -1.0f);  // a negative distance is ignored
		NEAR(p.x, 50.0f, 1e-3);
		p = Backtrack({ 100, 0, 0 }, { 0.5f, 0, 0 }, { 0, 0, 0 }, 0.05f, 10.0f);  // barely moving: where it is
		CHECK(p == (Vec3{ 100, 0, 0 }));

		// who may clash: every combination against the rule written out plainly
		for (int bits = 0; bits < 256; ++bits) {
			Shooters s;
			s.a = (bits & 1) ? 7u : 0u;
			s.b = (bits & 2) ? 7u : ((bits & 4) ? 9u : 0u);
			s.playerA = (bits & 8) != 0;
			s.playerB = (bits & 16) != 0;
			s.actorA = (bits & 32) != 0;
			s.actorB = (bits & 64) != 0;
			const bool hostile = (bits & 128) != 0;
			for (int who = 0; who < 2; ++who) {
				for (int allies = 0; allies < 2; ++allies) {
					bool       asked = false;
					const bool got = MayInteract(s, who, allies != 0, [&]() { asked = true; return hostile; });
					bool       want = s.a != s.b && (who == 0 || s.playerA || s.playerB);
					if (want && allies && s.actorA && s.actorB) {
						want = hostile;
					}
					CHECK(got == want);
					CHECK(!asked || (allies && s.actorA && s.actorB));  // hostility is only asked when it matters
				}
			}
		}

		NEAR(DamageScale(100, 40), 0.4f, 1e-6);
		NEAR(DamageScale(100, 1), 0.05f, 0);   // never below a twentieth
		NEAR(DamageScale(100, 150), 1.0f, 0);  // never stronger
		NEAR(DamageScale(0, 5), 1.0f, 0);
		NEAR(DamageScale(NAN, 5), 1.0f, 0);
		NEAR(DamageScale(10, NAN), 1.0f, 0);
	}

	// the rules file the mod ships reads without a warning and gives exactly the built-in defaults
	void TestShippedRules()
	{
		std::string here = __FILE__;  // the package beside the tests, wherever the tests run from
		here = here.substr(0, here.find_last_of("/\\") + 1);
		const std::string rules = here + "../package/SKSE/Plugins/Crossfire Clash Rules.ini";
		const char*       path = rules.c_str();
		std::FILE*        f = std::fopen(path, "rb");
		CHECK(f != nullptr);
		if (!f) {
			return;
		}
		std::string text;
		char        buf[4096];
		for (std::size_t n; (n = std::fread(buf, 1, sizeof(buf), f)) > 0;) {
			text.append(buf, n);
		}
		// a read that failed is no end of the file: the defaults parsed from nothing would pass the checks below
		const bool readFailed = std::ferror(f) != 0;
		std::fclose(f);
		CHECK(!readFailed && !text.empty());
		if (readFailed) {
			return;
		}
		Config                   c;
		std::vector<std::string> w;
		ParseRules(text, c, w);
		for (const auto& s : w) {
			std::printf("  shipped rules: %s\n", s.c_str());
		}
		CHECK(w.empty());
		CHECK(c.reactions == DefaultTable());
		CHECK(c.keywords == Config{}.keywords);
		CHECK(c.exclude.empty());
	}

	void TestGarbageNeverCrashes()
	{
		std::mt19937                       g(2026);
		std::uniform_int_distribution<int> len(0, 400), byte(0, 255), pick(0, 9);
		const char*                        pieces[]{ "[General]", "[Elements]", "[Reactions]", "[Exclude]", "=", "\n", "\r", ",", "*.", "0x1~" };
		for (int i = 0; i < Rounds(20000); ++i) {
			std::string s;
			const int   n = len(g);
			for (int k = 0; k < n; ++k) {
				if (pick(g) < 3) {
					s += pieces[pick(g)];
				} else {
					s += static_cast<char>(byte(g));
				}
			}
			Config                   c;
			std::vector<std::string> w;
			ParseRules(s, c, w);
			FormRef r;
			(void)ParseFormRef(s, r);
			CHECK(w.size() <= 200);
		}
	}

	// ------------------------------------------------------------------ spell struggles
	// a caster for the struggle tests: Flames (cost 14) at full magicka unless said
	Caster Mage(float a_skill, float a_level = 30.0f, float a_cost = 14.0f)
	{
		Caster c;
		c.skill = a_skill;
		c.level = a_level;
		c.cost = a_cost;
		return c;
	}

	// a breath: its skill is the shouter's level, it costs BreathStrength and pays no magicka
	Caster Breath(float a_level, float a_mult, const StruggleConfig& k)
	{
		Caster c;
		c.skill = MagicSkill(0.0f, a_level, false, true);
		c.level = a_level;
		c.cost = k.breathStrength;
		c.school = false;
		c.paysMagicka = false;
		c.mult = a_mult;
		return c;
	}

	// A's muzzle at the origin and B's 1000 units along x, both reaching 2000, met halfway: locked at the default chance
	Struggle Locked(const StruggleConfig& k, bool a_breath = false)
	{
		return Begin(1, 2, { Action::kClash, { 500, 0, 0 }, { 0, 0, 0 }, { 1000, 0, 0 }, 2000.0f, 2000.0f, false, a_breath, false }, 0, k);
	}

	constexpr Sight kBoth{ true, true, true };

	// both seen, steps of a_dt until something ends it: the seconds it took (a_limit if nothing did)
	double Run(Struggle& s, const Caster& a, const Caster& b, float a_dt, const StruggleConfig& k, StruggleStep& a_last, double a_limit = 120.0)
	{
		double t = 0.0;
		while (t < a_limit) {
			a_last = Advance(s, a, b, kBoth, a_dt, k);
			t += static_cast<double>(a_dt);
			if (a_last.event != StruggleEvent::kNone) {
				break;
			}
		}
		return t;
	}

	LockSide Side(Stream a_stream, bool a_player, bool a_npc, bool a_dragon)
	{
		LockSide s;
		s.stream = a_stream;
		s.actor = s.alive = true;
		s.player = a_player;
		s.npc = a_npc;
		s.dragon = a_dragon;
		return s;
	}

	void TestStreams()
	{
		using enum Stream;
		for (const Kind kind : { Kind::kSpell, Kind::kStream, Kind::kArrow, Kind::kVoice, Kind::kBeam, Kind::kBarrier, Kind::kCone }) {
			for (int bits = 0; bits < 4; ++bits) {
				const bool held = (bits & 1) != 0, voice = (bits & 2) != 0;
				Stream     want = kNone;
				if (kind == Kind::kStream) {
					want = voice ? kBreath : kSpray;
				} else if (kind == Kind::kBeam && held) {
					want = kBeam;
				}
				CHECK(StreamOf(kind, held, voice) == want);
			}
		}
		CHECK(StreamOf(Kind::kBeam, false, false) == kNone);  // a one-shot bolt
		CHECK(StreamOf(Kind::kSpell, true, false) == kNone);  // a missile, even from a held spell
		CHECK(StreamOf(Kind::kCone, true, true) == kNone);
		CHECK(StreamOf(Kind::kBarrier, true, false) == kNone);
		CHECK(StreamOf(Kind::kStream, true, false) == kSpray);
		CHECK(StreamOf(Kind::kStream, false, true) == kBreath);
		for (int bits = 0; bits < 8; ++bits) {
			StruggleConfig k;
			k.sprays = (bits & 1) != 0;
			k.beams = (bits & 2) != 0;
			k.breath = (bits & 4) != 0;
			CHECK(StreamOn(kSpray, k) == k.sprays && StreamOn(kBeam, k) == k.beams && StreamOn(kBreath, k) == k.breath && !StreamOn(kNone, k));
		}
		CHECK(!StreamOn(static_cast<Stream>(9), StruggleConfig{}));
	}

	void TestMayLock()
	{
		// every side (stream kind and six flags), every pair of them, every action and every combination of the switches,
		// against the rule written out plainly
		const auto side = [](int a_bits) {
			LockSide s;
			s.stream = static_cast<Stream>(a_bits & 3);
			s.actor = (a_bits & 4) != 0;
			s.alive = (a_bits & 8) != 0;
			s.player = (a_bits & 16) != 0;
			s.npc = (a_bits & 32) != 0;
			s.dragon = (a_bits & 64) != 0;
			return s;
		};
		std::array<LockSide, 128> sides;
		for (int i = 0; i < 128; ++i) {
			sides[static_cast<std::size_t>(i)] = side(i);
		}
		long      wrong = 0, lopsided = 0, cases = 0, sets = 0;
		const int stride = gShare > 1 ? 37 : 1;
		for (int sw = 0; sw < 128; sw += stride) {
			++sets;
			StruggleConfig k;
			k.enabled = (sw & 1) != 0;
			k.sprays = (sw & 2) != 0;
			k.beams = (sw & 4) != 0;
			k.breath = (sw & 8) != 0;
			k.opposites = (sw & 16) != 0;
			k.betweenOthers = (sw & 32) != 0;
			k.creatures = (sw & 64) != 0;
			const auto on = [&](const LockSide& s) {
				return (s.stream == Stream::kSpray && k.sprays) || (s.stream == Stream::kBeam && k.beams) || (s.stream == Stream::kBreath && k.breath);
			};
			const auto creature = [](const LockSide& s) { return s.actor && !s.npc && !s.dragon && !s.player; };
			for (const LockSide& a : sides) {
				for (const LockSide& b : sides) {
					for (int act = 0; act < 5; ++act) {
						const auto action = static_cast<Action>(act);
						bool       want = k.enabled && a.actor && b.actor && a.alive && b.alive && on(a) && on(b);
						want = want && (action == Action::kClash || (action == Action::kAnnihilate && k.opposites));
						want = want && (a.player || b.player || k.betweenOthers);
						want = want && (k.creatures || (!creature(a) && !creature(b)));
						const bool got = MayLock(a, b, action, k);
						wrong += got != want ? 1 : 0;
						lopsided += got != MayLock(b, a, action, k) ? 1 : 0;
						++cases;
					}
				}
			}
		}
		CHECK(wrong == 0);
		CHECK(lopsided == 0);
		CHECK(cases == sets * 128 * 128 * 5 && (gShare > 1 || sets == 128));

		const StruggleConfig k;
		const LockSide       you = Side(Stream::kSpray, true, true, false), mage = Side(Stream::kSpray, false, true, false);
		const LockSide       atronach = Side(Stream::kBeam, false, false, false), dragon = Side(Stream::kBreath, false, false, true);
		CHECK(MayLock(you, mage, Action::kClash, k));
		for (const Action a : { Action::kPass, Action::kWins, Action::kLoses }) {
			CHECK(!MayLock(you, mage, a, k));
		}
		CHECK(MayLock(you, mage, Action::kAnnihilate, k));
		StruggleConfig noOpposites;
		noOpposites.opposites = false;
		CHECK(!MayLock(you, mage, Action::kAnnihilate, noOpposites));
		CHECK(MayLock(you, mage, Action::kClash, noOpposites));
		LockSide dead = mage, trap = mage;
		dead.alive = false;
		trap.actor = false;
		CHECK(!MayLock(dead, you, Action::kClash, k) && !MayLock(you, trap, Action::kClash, k));
		StruggleConfig onlyYours;
		onlyYours.betweenOthers = false;
		CHECK(!MayLock(mage, atronach, Action::kClash, onlyYours) && !MayLock(mage, dragon, Action::kClash, onlyYours));
		CHECK(MayLock(you, mage, Action::kClash, onlyYours) && MayLock(dragon, you, Action::kClash, onlyYours));
		StruggleConfig noCreatures;
		noCreatures.creatures = false;
		CHECK(!MayLock(you, atronach, Action::kClash, noCreatures) && !MayLock(atronach, mage, Action::kClash, noCreatures));
		CHECK(MayLock(you, mage, Action::kClash, noCreatures) && MayLock(you, dragon, Action::kClash, noCreatures) &&
			  MayLock(mage, dragon, Action::kClash, noCreatures));
		CHECK(MayLock(you, atronach, Action::kClash, k));
		const LockSide missile = Side(Stream::kNone, false, true, false);
		CHECK(!MayLock(you, missile, Action::kClash, k));
		StruggleConfig off;
		off.enabled = false;
		CHECK(!MayLock(you, mage, Action::kClash, off));
	}

	void TestFacing()
	{
		const Vec3      a{ 0, 0, 0 }, b{ 1000, 0, 0 };
		constexpr float kGap = 50.0f;  // MinDistance's default
		const auto      aim = [](float a_degrees, bool a_up) {
			const float r = a_degrees * kPi / 180.0f;
			return a_up ? Vec3{ std::cos(r), 0, std::sin(r) } : Vec3{ std::cos(r), std::sin(r), 0 };
		};
		const auto back = [](Vec3 v) { return Vec3{ -v.x, v.y, v.z }; };  // the same angle, aimed from B toward A
		for (const bool up : { false, true }) {
			CHECK(Facing(a, aim(49, up), b, back(aim(0, up)), kGap));
			CHECK(!Facing(a, aim(51, up), b, back(aim(0, up)), kGap));
			CHECK(Facing(a, aim(0, up), b, back(aim(49, up)), kGap));
			CHECK(!Facing(a, aim(0, up), b, back(aim(51, up)), kGap));
			CHECK(!Facing(a, aim(-51, up), b, back(aim(-51, up)), kGap));
		}
		CHECK(!Facing(a, { 1, 0, 0 }, { 49, 0, 0 }, { -1, 0, 0 }, kGap));  // closer than MinDistance
		CHECK(Facing(a, { 1, 0, 0 }, { 50, 0, 0 }, { -1, 0, 0 }, kGap));
		CHECK(!Facing(a, { 1, 0, 0 }, { 149, 0, 0 }, { -1, 0, 0 }, 150.0f));  // MinDistance is the setting's
		CHECK(Facing(a, { 1, 0, 0 }, { 2, 0, 0 }, { -1, 0, 0 }, 0.0f));       // 0: any distance
		CHECK(!Facing(a, { 1, 0, 0 }, { 0.5f, 0, 0 }, { -1, 0, 0 }, 0.0f));   // but not one point
		CHECK(Facing(a, { 1, 0, 0 }, { 60, 0, 0 }, { -1, 0, 0 }, NAN));       // a broken setting counts as 0
		StruggleConfig k;
		CHECK(k.minGap == kGap && KeepGap(k) < kGap && KeepGap(k) > 0.0f);
		CHECK(Facing(a, { 500, 0, 0 }, b, { -0.01f, 0, 0 }, kGap));  // an aim need not be a unit
		CHECK(!Facing(a, { 0, 0, 0 }, b, { -1, 0, 0 }, kGap));       // no aim at all
		CHECK(!Facing(a, { -1, 0, 0 }, b, { -1, 0, 0 }, kGap));      // A turned away
		CHECK(!Facing(a, { NAN, 0, 0 }, b, { -1, 0, 0 }, kGap));
		CHECK(!Facing({ NAN, 0, 0 }, { 1, 0, 0 }, b, { -1, 0, 0 }, kGap));
		CHECK(!Facing(a, { 1, 0, 0 }, { INFINITY, 0, 0 }, { -1, 0, 0 }, kGap));
		CHECK(!Facing(a, { 1, 0, 0 }, b, { -INFINITY, 0, 0 }, kGap));
		std::mt19937                          g(17);
		std::uniform_real_distribution<float> pos(-2000.0f, 2000.0f), dir(-1.0f, 1.0f);
		int                                   facing = 0;
		for (int i = 0; i < Rounds(20000); ++i) {
			const Vec3 ma{ pos(g), pos(g), pos(g) * 0.1f }, mb{ pos(g), pos(g), pos(g) * 0.1f };
			// half aimed roughly at each other, half anywhere
			Vec3 aa{ dir(g), dir(g), dir(g) }, ab{ dir(g), dir(g), dir(g) };
			if (i % 2 == 0) {
				const float d = std::max(Length(mb - ma), 1.0f);
				aa = aa * 0.6f + (mb - ma) * (1.0f / d);
				ab = ab * 0.6f + (ma - mb) * (1.0f / d);
			}
			const bool x = Facing(ma, aa, mb, ab, 150.0f);
			CHECK(x == Facing(mb, ab, ma, aa, 150.0f));
			facing += x ? 1 : 0;
		}
		CHECK(facing > Rounds(1000));  // the random cases really did face each other now and then
	}

	void TestSkill()
	{
		const std::array<float, 5> s{ 20, 35, 80, 15, 50 };
		NEAR(PickSkill(s, 2, 0), 80.0f, 0);  // Destruction, its own
		NEAR(PickSkill(s, 4, 0), 50.0f, 0);
		NEAR(PickSkill(s, 4, 1), 80.0f, 0);     // the best
		NEAR(PickSkill(s, 4, 2), 40.0f, 1e-5);  // the mean
		NEAR(PickSkill(s, -1, 0), 80.0f, 0);    // no school of its own: the best
		NEAR(PickSkill(s, 5, 0), 80.0f, 0);
		NEAR(PickSkill(s, -7, 0), 80.0f, 0);
		NEAR(PickSkill(s, 0, 7), 20.0f, 0);  // an unknown source is the own school
		const std::array<float, 5> bad{ NAN, INFINITY, -5, 400, 10 };
		NEAR(PickSkill(bad, 0, 0), 0.0f, 0);  // NaN counts as 0
		NEAR(PickSkill(bad, 1, 0), 0.0f, 0);
		NEAR(PickSkill(bad, 2, 0), 0.0f, 0);
		NEAR(PickSkill(bad, 3, 0), 300.0f, 0);
		NEAR(PickSkill(bad, 0, 1), 300.0f, 0);
		NEAR(PickSkill(bad, 0, 2), 62.0f, 1e-4);

		NEAR(MagicSkill(50, 30, false, true), 30.0f, 0);    // a breath: the level
		NEAR(MagicSkill(50, 150, false, true), 100.0f, 0);  // at most 100
		NEAR(MagicSkill(50, 30, true, true), 30.0f, 0);
		NEAR(MagicSkill(10, 40, true, false), 40.0f, 0);  // a creature: at least its level
		NEAR(MagicSkill(60, 40, true, false), 60.0f, 0);
		NEAR(MagicSkill(10, 400, true, false), 100.0f, 0);
		NEAR(MagicSkill(10, 40, false, false), 10.0f, 0);
		NEAR(MagicSkill(500, 1, false, false), 300.0f, 0);
		NEAR(MagicSkill(-5, 10, false, false), 0.0f, 0);
		NEAR(MagicSkill(NAN, NAN, true, false), 1.0f, 0);
		NEAR(MagicSkill(NAN, 20, false, false), 0.0f, 0);
		NEAR(MagicSkill(INFINITY, -INFINITY, false, true), 1.0f, 0);

		StruggleConfig k;
		k.enemyPower = 2;
		k.dragonPower = 3;
		k.wordBonus = 0.5f;
		NEAR(PowerMult(false, false, 0, k), 1.0f, 0);
		NEAR(PowerMult(true, false, 0, k), 2.0f, 0);
		NEAR(PowerMult(false, true, 0, k), 3.0f, 0);
		NEAR(PowerMult(true, true, 0, k), 6.0f, 0);
		NEAR(PowerMult(false, false, 1, k), 1.0f, 0);
		NEAR(PowerMult(false, false, 2, k), 1.5f, 0);
		NEAR(PowerMult(false, false, 3, k), 2.0f, 0);
		NEAR(PowerMult(false, false, 9, k), 2.0f, 0);  // three words at most
		NEAR(PowerMult(false, false, -2, k), 1.0f, 0);
		NEAR(PowerMult(true, true, 3, StruggleConfig{}), 1.5f, 1e-6);
		k.enemyPower = NAN;
		k.dragonPower = 100;
		k.wordBonus = -1;
		NEAR(PowerMult(true, true, 3, k), 4.0f, 0);  // the default, the most, none
	}

	// a garbage number now and then, else one in [lo, hi]
	float Garbage(std::mt19937& g, float a_lo, float a_hi)
	{
		std::uniform_int_distribution<int>    pick(0, 11);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		switch (pick(g)) {
		case 0:
			return NAN;
		case 1:
			return INFINITY;
		case 2:
			return -INFINITY;
		case 3:
			return -1e30f;
		case 4:
			return 1e30f;
		case 5:
			return -u(g) * 1000.0f;
		default:
			return a_lo + u(g) * (a_hi - a_lo);
		}
	}

	Caster RandomCaster(std::mt19937& g, bool a_garbage)
	{
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		const auto                            val = [&](float lo, float hi) { return a_garbage ? Garbage(g, lo, hi) : lo + u(g) * (hi - lo); };
		Caster                                c;
		c.skill = val(0, 300);
		c.level = val(1, 300);
		c.magicka = val(0, 1);
		c.cost = val(1, 500);
		c.mult = val(0.1f, 10);
		c.dual = u(g) < 0.3f;
		c.school = u(g) < 0.8f;
		c.paysMagicka = u(g) < 0.8f;
		return c;
	}

	StruggleConfig RandomWeights(std::mt19937& g, bool a_garbage)
	{
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		const auto                            val = [&](float lo, float hi) { return a_garbage ? Garbage(g, lo, hi) : lo + u(g) * (hi - lo); };
		StruggleConfig                        k;
		k.skillWeight = val(0, 3);
		k.levelWeight = val(0, 3);
		k.spellWeight = val(0, 2);
		k.magickaWeight = val(0, 2);
		k.dualBonus = val(1, 3);
		k.rallyPower = val(1, 3);
		k.skillAlwaysWins = u(g) < 0.5f;
		k.rally = u(g) < 0.5f;
		return k;
	}

	void TestLogPower()
	{
		std::mt19937 g(11);
		for (int i = 0; i < Rounds(20000); ++i) {
			// one draw a statement: the order of a call's arguments is the compiler's choice
			const Caster         c = RandomCaster(g, true);
			const StruggleConfig w = RandomWeights(g, true);
			const float          p = LogPower(c, w);
			CHECK(std::isfinite(p) && std::abs(p) < 100.0f);
		}
		// the most there can be, and the least
		Caster top = Mage(300, 300, 1e30f);
		top.dual = true;
		top.mult = 1e30f;
		StruggleConfig heavy;
		heavy.skillWeight = heavy.levelWeight = 3;
		heavy.spellWeight = heavy.magickaWeight = 2;
		heavy.dualBonus = 3;
		CHECK(LogPower(top, heavy) < 100.0f && LogPower(top, heavy) > 60.0f);
		Caster bottom = Mage(0, 1, 0);
		bottom.magicka = 0;
		bottom.mult = 0;
		CHECK(LogPower(bottom, heavy) > -100.0f);

		// a weight at 0 takes its term away
		StruggleConfig z;
		z.skillWeight = 0;
		CHECK(LogPower(Mage(0), z) == LogPower(Mage(300), z));
		z = {};
		z.levelWeight = 0;
		CHECK(LogPower(Mage(50, 1), z) == LogPower(Mage(50, 300), z));
		z = {};
		z.spellWeight = 0;
		CHECK(LogPower(Mage(50, 30, 1), z) == LogPower(Mage(50, 30, 5000), z));
		z = {};
		z.magickaWeight = 0;
		Caster empty = Mage(50), dual = Mage(50);
		empty.magicka = 0;
		CHECK(LogPower(empty, z) == LogPower(Mage(50), z));
		z = {};
		z.dualBonus = 1;
		dual.dual = true;
		CHECK(LogPower(dual, z) == LogPower(Mage(50), z));
		// breath and staffs keep their push whatever the magicka
		Caster staff = empty;
		staff.paysMagicka = false;
		CHECK(LogPower(staff, StruggleConfig{}) == LogPower(Mage(50), StruggleConfig{}));

		// more of anything never pushes less, and pushes more when it counts
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		const auto                            weight = [&](float hi) { return u(g) < 0.2f ? 0.0f : 0.05f + u(g) * (hi - 0.05f); };
		for (int i = 0; i < Rounds(5000); ++i) {
			StruggleConfig k;
			k.skillWeight = weight(3);
			k.levelWeight = weight(3);
			k.spellWeight = weight(2);
			k.magickaWeight = weight(2);
			k.dualBonus = u(g) < 0.2f ? 1.0f : 1.05f + u(g) * 1.95f;
			const float skill = u(g) * 250;
			const float level = 1 + u(g) * 249;
			const float cost = 1 + u(g) * 999;
			Caster      c = Mage(skill, level, cost);
			c.magicka = u(g) * 0.9f;
			c.mult = 0.1f + u(g) * 9.9f;
			const float before = LogPower(c, k);
			Caster      x = c;
			x.skill += 1 + u(g) * 49;
			CHECK(LogPower(x, k) >= before && (k.skillWeight == 0 || LogPower(x, k) > before));
			x = c;
			x.level += 1 + u(g) * 49;
			CHECK(LogPower(x, k) >= before && (k.levelWeight == 0 || LogPower(x, k) > before));
			x = c;
			x.cost *= 1.1f + u(g) * 1.9f;
			CHECK(LogPower(x, k) >= before && (k.spellWeight == 0 || LogPower(x, k) > before));
			x = c;
			x.magicka += 0.05f + u(g) * 0.05f;
			CHECK(LogPower(x, k) >= before && (k.magickaWeight == 0 || LogPower(x, k) > before));
			x = c;
			x.mult *= 1.1f + u(g) * 1.9f;
			CHECK(LogPower(x, k) > before);
			x = c;
			x.dual = true;
			CHECK(LogPower(x, k) >= before && (k.dualBonus == 1 || LogPower(x, k) > before));
		}
	}

	void TestAdvantage()
	{
		std::mt19937                          g(23);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		for (int i = 0; i < Rounds(200000); ++i) {
			const bool           garbage = i % 4 == 0;
			const Caster         a = RandomCaster(g, garbage), b = RandomCaster(g, garbage);
			const StruggleConfig k = RandomWeights(g, garbage);
			const bool           sa = u(g) < 0.3f, sb = u(g) < 0.3f;
			const float          x = Advantage(a, b, k, sa, sb), y = Advantage(b, a, k, sb, sa);
			CHECK(std::isfinite(x) && x >= -1.0f && x <= 1.0f);
			NEAR(x, -y, 1e-6);
		}
		const StruggleConfig k;
		CHECK(Advantage(Mage(50), Mage(50), k) == 0.0f);  // equal: exactly even
		CHECK(Advantage(Mage(50), Mage(50), k, true, true) == 0.0f);
		StruggleConfig plain;
		plain.skillAlwaysWins = false;
		NEAR(Advantage(Mage(90), Mage(40), plain), 0.4621f, 1e-4);  // 50 points: tanh(0.5)
		NEAR(Advantage(Mage(80), Mage(40), k), 0.3799f, 1e-4);
		// twice as strong leads by a third, whatever the reason
		Caster twice = Mage(50);
		twice.mult = 2;
		NEAR(Advantage(twice, Mage(50), k), 1.0f / 3.0f, 1e-5);
		NEAR(Advantage(Mage(50), twice, k), -1.0f / 3.0f, 1e-5);
		// a rally pushes harder by RallyPower
		StruggleConfig rally;
		rally.rallyPower = 2;
		NEAR(Advantage(Mage(50), Mage(50), rally, true, false), 1.0f / 3.0f, 1e-5);
		// so does a Surge released during the lock, by BreakpointPower (2 by default); both on is even again
		NEAR(Advantage(Mage(50), Mage(50), k, false, false, true, false), 1.0f / 3.0f, 1e-5);
		CHECK(Advantage(Mage(50), Mage(50), k, false, false, true, true) == 0.0f);
	}

	// Surge Breakpoint: the shove on and off the meeting point's pulse, the push for the burst, and its switch
	void TestBreakpoint()
	{
		const StruggleConfig k;
		const float          nan = std::numeric_limits<float>::quiet_NaN();
		CHECK(OnTheBeat(0.0f) && OnTheBeat(kKnotBeat) && OnTheBeat(kKnotBeat * 3.0f - 0.1f) && OnTheBeat(kKnotBeat * 2.0f + kOnBeat * 0.9f));
		CHECK(!OnTheBeat(kKnotBeat * 0.5f) && !OnTheBeat(kKnotBeat + kOnBeat + 0.01f) && !OnTheBeat(-1.0f) && !OnTheBeat(nan));
		NEAR(BreakpointShove(kKnotBeat * 0.5f, k), k.breakpointShove, 1e-6);
		NEAR(BreakpointShove(kKnotBeat * 2.0f, k), k.breakpointShove * k.breakpointBeat, 1e-6);
		// A's release shoves toward B's hands, B's toward A's; the shove is kept for the bar's flash
		Struggle a = Locked(k);
		a.age = kKnotBeat * 0.5f;
		NEAR(Breakpoint(a, true, 6.0f, k), k.breakpointShove, 1e-6);
		NEAR(a.balance, k.breakpointShove, 1e-6);
		CHECK(a.overA == 6.0f && a.overB == 0.0f && !a.shoveOnBeat);
		NEAR(a.shoveAge, kKnotBeat * 0.5f, 1e-6);
		Struggle b = Locked(k);
		b.age = kKnotBeat;
		(void)Breakpoint(b, false, 6.0f, k);
		NEAR(b.balance, -k.breakpointShove * k.breakpointBeat, 1e-6);
		CHECK(b.shoveOnBeat && b.overB == 6.0f && b.overA == 0.0f);
		// equal mages: the side in Surge leads by a third (twice as hard) until its burst is over, then they are even
		Struggle c = Locked(k);
		c.age = 1.0f;
		(void)Breakpoint(c, true, 0.5f, k);
		NEAR(Advance(c, Mage(50), Mage(50), kBoth, 0.1f, k).lead, 1.0f / 3.0f, 1e-5);
		for (int i = 0; i < 6; ++i) {
			(void)Advance(c, Mage(50), Mage(50), kBoth, 0.1f, k);
		}
		CHECK(Advance(c, Mage(50), Mage(50), kBoth, 0.1f, k).lead == 0.0f && c.overA == 0.0f);
		// a shove to the hands breaks through on the next step
		Struggle d = Locked(k);
		d.age = 1.0f;
		d.balance = 0.9f;
		(void)Breakpoint(d, true, 6.0f, k);
		CHECK(d.balance == 1.0f);
		const StruggleStep broke = Advance(d, Mage(50), Mage(50), kBoth, 0.05f, k);
		CHECK(broke.event == StruggleEvent::kOverwhelmed && broke.aWon);
		// ... even against a stronger caster whose push that step would move the front back off the hands
		StruggleConfig weak = k;
		weak.breakpointPower = 1.0f;
		weak.skillAlwaysWins = false;
		Struggle d2 = Locked(weak);
		d2.age = 1.0f;
		d2.balance = 0.95f;
		(void)Breakpoint(d2, true, 6.0f, weak);
		CHECK(d2.balance == 1.0f);
		const StruggleStep held = Advance(d2, Mage(10), Mage(100), kBoth, 0.2f, weak);
		CHECK(held.event == StruggleEvent::kOverwhelmed && held.aWon);
		// ... but never the less skilled caster's where skill always wins, however far the shove is set to go: the lock goes on and the
		// more skilled one wins it, from either side; the more skilled one's own shove breaks through
		StruggleConfig whole = k;
		whole.breakpointShove = 1.0f;
		for (const bool sideA : { true, false }) {
			const auto  less = Mage(20), more = Mage(60);
			const auto &casterA = sideA ? less : more, &casterB = sideA ? more : less;
			Struggle    s = Locked(whole);
			s.age = 1.0f;
			(void)Breakpoint(s, sideA, 6.0f, whole);
			CHECK(std::abs(s.balance) == 1.0f);
			StruggleStep step = Advance(s, casterA, casterB, kBoth, 0.05f, whole);
			CHECK(step.event == StruggleEvent::kNone && s.phase == Phase::kLocked && std::abs(s.balance) < kShoveHolds + 1e-6f);
			for (int i = 0; i < 4000 && step.event == StruggleEvent::kNone; ++i) {
				step = Advance(s, casterA, casterB, kBoth, 0.05f, whole);
			}
			CHECK(step.event == StruggleEvent::kOverwhelmed && step.aWon == !sideA);
			Struggle t = Locked(whole);
			t.age = 1.0f;
			(void)Breakpoint(t, !sideA, 6.0f, whole);
			const StruggleStep won = Advance(t, casterA, casterB, kBoth, 0.05f, whole);
			CHECK(won.event == StruggleEvent::kOverwhelmed && won.aWon == !sideA);
			// ahead by a shove as the time runs out: a draw
			StruggleConfig brief = whole;
			brief.maxTime = 1.0f;
			Struggle u = Locked(brief);
			u.age = 0.99f;
			(void)Breakpoint(u, sideA, 6.0f, brief);
			CHECK(Advance(u, casterA, casterB, kBoth, 0.05f, brief).event == StruggleEvent::kDraw);
		}
		// switched off, or not locked: nothing moves
		StruggleConfig off;
		off.breakpoint = false;
		Struggle e = Locked(off);
		CHECK(Breakpoint(e, true, 6.0f, off) == 0.0f && e.balance == 0.0f && e.overA == 0.0f && e.shoveAge < 0.0f);
		Struggle f = Locked(k);
		f.overA = 3.0f;
		f.age = 1.0f;
		CHECK(Advance(f, Mage(50), Mage(50), kBoth, 0.1f, off).lead == 0.0f);  // a burst left over pushes nothing once it is off
		Struggle g = Locked(k);
		g.phase = Phase::kCooldown;
		CHECK(Breakpoint(g, true, 6.0f, k) == 0.0f && g.balance == 0.0f);
		// garbage stays sane
		Struggle h = Locked(k);
		h.age = nan;
		h.balance = std::numeric_limits<float>::infinity();
		const float shove = Breakpoint(h, false, -5.0f, k);
		CHECK(std::isfinite(shove) && std::isfinite(h.balance) && h.balance >= -1.0f && h.balance <= 1.0f && h.overB == 0.0f);
		CHECK(std::isfinite(Breakpoint(h, true, nan, k)) && h.overA == 0.0f);
	}

	// the owner's rule: the higher magic skill always wins
	void TestSkillAlwaysWins()
	{
		std::mt19937                          g(31);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		StruggleConfig                        plain;
		plain.skillAlwaysWins = false;
		for (int i = 0; i < Rounds(20000); ++i) {
			StruggleConfig k;
			k.enemyPower = 4;
			k.rally = true;
			k.rallyPower = 1 + u(g) * 2;
			k.skillWeight = u(g) * 3;
			k.levelWeight = u(g) * 3;
			k.spellWeight = u(g) * 2;
			k.magickaWeight = u(g) * 2;
			k.dualBonus = 1 + u(g) * 2;
			const float gap = i % 10 == 0 ? 1.0f : 1.0f + u(g) * 99.0f;
			const float high = gap + u(g) * (300.0f - gap);
			Caster      strong = Mage(high, 1 + u(g) * 20, 1), weak = Mage(high - gap, 250 + u(g) * 50, 500);
			strong.magicka = 0;
			weak.dual = true;
			weak.mult = PowerMult(true, u(g) < 0.5f, 0, k);
			const bool rallying = u(g) < 0.5f;
			CHECK(Advantage(strong, weak, k, false, rallying) >= kMinLead);
			CHECK(Advantage(weak, strong, k, rallying, false) <= -kMinLead);
		}
		// less than a point apart, or a breath on either side: a plain contest
		const StruggleConfig k;
		Caster               dual = Mage(50.5f);
		dual.dual = true;
		CHECK(Advantage(Mage(50), dual, k) == Advantage(Mage(50), dual, plain));
		CHECK(Advantage(Mage(50), dual, k) < 0.0f);
		const Caster breath = Breath(10, 1, k);
		CHECK(Advantage(Mage(80), breath, k) == Advantage(Mage(80), breath, plain));
		CHECK(Advantage(breath, Mage(80), k) == Advantage(breath, Mage(80), plain));
		// with the rule off, the less skilled can win
		Caster dual45 = Mage(45);
		dual45.dual = true;
		CHECK(Advantage(dual45, Mage(50), plain) > 0.0f);
		NEAR(Advantage(dual45, Mage(50), k), -kMinLead, 1e-6);
		Caster boosted = Mage(20, 30);
		boosted.mult = 4;
		CHECK(Advantage(boosted, Mage(60), plain) > 0.0f && Advantage(boosted, Mage(60), k) < 0.0f);
	}

	// seconds from the lock to the breakthrough at this lead and pace (kBreathPace with a breath, else 1), by the push's own rate: what
	// the simulated struggles are held against. 1e6 for never
	float SecondsToWin(float a_lead, float a_pace, const StruggleConfig& a_config)
	{
		const float lead = std::isfinite(a_lead) ? std::clamp(std::abs(a_lead), 0.0f, 1.0f) : 0.0f;
		const float rate = PushRate(a_config) * lead * (std::isfinite(a_pace) ? std::max(a_pace, 0.0f) : 1.0f);
		return rate > 0.0f ? std::min(kLockIn + 1.0f / rate, 1.0e6f) : 1.0e6f;
	}

	// the worked examples in the design, at the defaults
	void TestWorkedExamples()
	{
		const StruggleConfig k;
		const auto           lead = [&](const Caster& a, const Caster& b) { return Advantage(a, b, k); };
		NEAR(lead(Mage(80), Mage(40)), 0.38f, 0.005);
		NEAR(SecondsToWin(lead(Mage(80), Mage(40)), 1, k), 3.9f, 0.05);
		NEAR(lead(Mage(60), Mage(40)), 0.197f, 0.005);
		NEAR(SecondsToWin(lead(Mage(60), Mage(40)), 1, k), 7.2f, 0.05);
		NEAR(lead(Mage(50), Mage(45)), 0.15f, 1e-6);  // raised from 0.05
		NEAR(SecondsToWin(lead(Mage(50), Mage(45)), 1, k), 9.3f, 0.05);
		Caster dual45 = Mage(45);
		dual45.dual = true;
		NEAR(lead(Mage(50), dual45), 0.15f, 1e-6);  // skill rules
		StruggleConfig plain;
		plain.skillAlwaysWins = false;
		NEAR(SecondsToWin(Advantage(dual45, Mage(50), plain), 1, plain), 9.2f, 0.05);
		Caster half = Mage(60);
		half.magicka = 0.5f;
		NEAR(lead(half, Mage(40)), 0.15f, 1e-6);
		NEAR(SecondsToWin(lead(half, Mage(40)), 1, k), 9.3f, 0.05);
		CHECK(lead(Mage(40), Mage(40)) == 0.0f);
		// a level 40 player at Destruction 80 with Flames against a dragon's breath
		const Caster player = Mage(80, 40);
		const auto   dragon = [&](float a_level) { return Breath(a_level, PowerMult(true, true, 1, k), k); };
		NEAR(SecondsToWin(lead(player, dragon(10)), kBreathPace, k), 1.5f, 0.05);
		NEAR(SecondsToWin(lead(player, dragon(32)), kBreathPace, k), 2.3f, 0.05);
		NEAR(SecondsToWin(lead(player, dragon(40)), kBreathPace, k), 3.1f, 0.05);
		NEAR(lead(player, dragon(50)), 0.11f, 0.01);
		NEAR(lead(player, dragon(62)), -0.08f, 0.01);
		CHECK(lead(player, dragon(75)) < 0.0f);
		NEAR(SecondsToWin(lead(player, dragon(75)), kBreathPace, k), 2.9f, 0.05);
		// a level 30 player's three-word Fire Breath against a Destruction 40, level 20 mage
		const Caster shout = Breath(30, PowerMult(false, false, 3, k), k);
		const Caster mage = Mage(40, 20);
		NEAR(lead(shout, mage), 0.29f, 0.005);
		NEAR(SecondsToWin(lead(shout, mage), kBreathPace, k), 2.7f, 0.05);
	}

	void TestSecondsToWin()
	{
		const StruggleConfig k;
		NEAR(SecondsToWin(0.0f, 1, k), 1e6f, 0);
		NEAR(SecondsToWin(NAN, 1, k), 1e6f, 0);
		NEAR(SecondsToWin(0.5f, 0, k), 1e6f, 0);
		NEAR(SecondsToWin(0.5f, -1, k), 1e6f, 0);
		NEAR(SecondsToWin(1e-9f, 1, k), 1e6f, 0);            // capped
		NEAR(SecondsToWin(-1.0f / 3.0f, 1, k), 4.4f, 1e-5);  // either way round: twice as strong takes PushTime
		NEAR(SecondsToWin(5.0f, 1, k), SecondsToWin(1.0f, 1, k), 0);
		CHECK(std::isfinite(SecondsToWin(1, INFINITY, k)) && std::isfinite(SecondsToWin(1, NAN, k)));
		NEAR(PushRate(k), 0.75f, 1e-7);
		// the simulated struggle ends when SecondsToWin says, within two frames, at any frame rate
		StruggleConfig open;
		open.maxTime = 0;
		const std::pair<float, float>         pairs[]{ { 80.0f, 40.0f }, { 60.0f, 40.0f }, { 50.0f, 45.0f }, { 100.0f, 20.0f }, { 300.0f, 0.0f }, { 45.0f, 50.0f } };
		std::mt19937                          g(3);
		std::uniform_real_distribution<float> jitter(0.5f, 1.5f);
		for (const float dt : { 1.0f / 30.0f, 1.0f / 60.0f, 1.0f / 144.0f }) {
			for (const auto& [sa, sb] : pairs) {
				for (const bool breath : { false, true }) {
					const Caster a = Mage(sa), b = Mage(sb);
					const float  lead = Advantage(a, b, open);
					const float  want = SecondsToWin(lead, breath ? kBreathPace : 1.0f, open);
					Struggle     s = Locked(open, breath);
					StruggleStep last;
					NEAR(Run(s, a, b, dt, open, last), want, 2.0 * static_cast<double>(dt));
					CHECK(last.event == StruggleEvent::kOverwhelmed && last.aWon == (lead > 0.0f));
					// uneven frames
					s = Locked(open, breath);
					double t = 0.0;
					float  longest = 0.0f;
					while (t < 120.0) {
						const float step = dt * jitter(g);
						longest = std::max(longest, step);
						t += static_cast<double>(step);
						if (Advance(s, a, b, kBoth, step, open).event != StruggleEvent::kNone) {
							break;
						}
					}
					NEAR(t, want, 2.0 * static_cast<double>(longest));
				}
			}
		}
		const auto seconds = [&](float sa, float sb) { return SecondsToWin(Advantage(Mage(sa), Mage(sb), k), 1, k); };
		NEAR(seconds(80, 40), 3.9f, 0.05);
		NEAR(seconds(60, 40), 7.2f, 0.05);
		NEAR(seconds(50, 45), 9.3f, 0.05);
	}

	void TestLockIn()
	{
		const StruggleConfig k;
		for (const bool aStrong : { true, false }) {
			const Caster strong = Mage(300, 300, 1000), weak = Mage(0, 1, 1);
			Struggle     s = Locked(k);
			while (s.age + 1.0f / 60.0f <= kLockIn) {
				(void)Advance(s, aStrong ? strong : weak, aStrong ? weak : strong, kBoth, 1.0f / 60.0f, k);
				CHECK(s.balance == 0.0f);
			}
			NEAR(std::abs(s.lead), 0.9f, 0.1);  // it would push hard
			for (int i = 0; i < 3; ++i) {
				(void)Advance(s, aStrong ? strong : weak, aStrong ? weak : strong, kBoth, 1.0f / 60.0f, k);
			}
			CHECK(aStrong ? s.balance > 0.0f : s.balance < 0.0f);
		}
	}

	void TestGrace()
	{
		const StruggleConfig k;
		const float          dt = 1.0f / 60.0f;
		const Caster         a = Mage(60), b = Mage(40);
		Struggle             s = Locked(k);
		for (int i = 0; i < 60; ++i) {
			CHECK(Advance(s, a, b, kBoth, dt, k).event == StruggleEvent::kNone);
		}
		const float held = s.balance;
		CHECK(held > 0.0f);
		for (int i = 0; i < 18; ++i) {  // B unseen for 0.3 s: the lock holds, nothing ends
			const StruggleStep step = Advance(s, a, b, { true, true, false }, dt, k);
			CHECK(step.event == StruggleEvent::kNone && s.balance == held && step.drainA == 0.0f && step.drainB == 0.0f && !step.spark);
		}
		CHECK(Advance(s, a, b, kBoth, dt, k).event == StruggleEvent::kNone);  // back again: it goes on
		CHECK(s.balance > held && s.quietB == 0.0f);

		// one that stops: how far it was pushed back decides whether it lost or gave way
		struct Quit
		{
			bool          aStops;
			float         balance;
			StruggleEvent event;
			bool          aWon;
		};
		for (const Quit q : { Quit{ true, -0.25f, StruggleEvent::kOverwhelmed, false }, Quit{ true, -0.2f, StruggleEvent::kOverwhelmed, false },
				 Quit{ true, -0.1f, StruggleEvent::kGaveWay, false }, Quit{ true, 0.5f, StruggleEvent::kGaveWay, false },
				 Quit{ false, 0.25f, StruggleEvent::kOverwhelmed, true }, Quit{ false, 0.1f, StruggleEvent::kGaveWay, true },
				 Quit{ false, -0.5f, StruggleEvent::kGaveWay, true } }) {
			s = Locked(k);
			s.age = 1.0f;
			s.balance = q.balance;
			const Sight  sight{ true, !q.aStops, q.aStops };
			StruggleStep step;
			double       t = 0.0;
			while (t < 5.0 && (step = Advance(s, Mage(50), Mage(50), sight, dt, k)).event == StruggleEvent::kNone) {
				t += static_cast<double>(dt);
			}
			CHECK(step.event == q.event && step.aWon == q.aWon);
			NEAR(t + static_cast<double>(dt), static_cast<double>(kGrace), 1.5 * static_cast<double>(dt));
			CHECK(s.phase == (q.event == StruggleEvent::kOverwhelmed ? Phase::kBroken : Phase::kCooldown));
			NEAR(s.balance, q.balance, 0);  // it never moved while one side was unseen
		}
		s = Locked(k);
		StruggleStep step;
		for (int i = 0; i < 30 && step.event == StruggleEvent::kNone; ++i) {
			step = Advance(s, a, b, { true, false, false }, dt, k);
		}
		CHECK(step.event == StruggleEvent::kReleased && s.phase == Phase::kCooldown);
		s = Locked(k);
		step = Advance(s, a, b, { false, true, true }, dt, k);
		CHECK(step.event == StruggleEvent::kCalledOff && s.phase == Phase::kCooldown && s.timer == 0.0f);
	}

	void TestTimeLimit()
	{
		const StruggleConfig k;  // 10 s
		const float          dt = 1.0f / 60.0f;
		struct Case
		{
			float         balance;
			StruggleEvent event;
			bool          aWon;
		};
		for (const Case c : { Case{ 0.03f, StruggleEvent::kOverwhelmed, true }, Case{ -0.03f, StruggleEvent::kOverwhelmed, false },
				 Case{ 0.015f, StruggleEvent::kDraw, false }, Case{ -0.015f, StruggleEvent::kDraw, false }, Case{ 0.0f, StruggleEvent::kDraw, false } }) {
			Struggle s = Locked(k);
			s.balance = c.balance;
			StruggleStep last;
			NEAR(Run(s, Mage(50), Mage(50), dt, k, last), 10.0, 1.5 * dt);
			CHECK(last.event == c.event && last.aWon == c.aWon);
		}
		// five points of skill always win by the time limit, however slow the push, whatever else there is
		std::mt19937                          g(41);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		for (const float pushTime : { 4.0f, 30.0f }) {
			for (int i = 0; i < 200; ++i) {
				StruggleConfig kk;
				kk.pushTime = pushTime;
				kk.enemyPower = 4;
				kk.rally = u(g) < 0.5f;
				const float high = 5 + u(g) * 295;
				const float strongLevel = 1 + u(g) * 50;
				const float weakLevel = 1 + u(g) * 299;
				const float weakCost = 1 + u(g) * 200;
				Caster      strong = Mage(high, strongLevel), weak = Mage(high - 5, weakLevel, weakCost);
				strong.magicka = u(g);
				weak.dual = u(g) < 0.5f;
				weak.mult = PowerMult(true, false, 0, kk);
				const bool   strongIsA = i % 2 == 0;
				Struggle     s = Locked(kk);
				StruggleStep last;
				(void)Run(s, strongIsA ? strong : weak, strongIsA ? weak : strong, dt, kk, last, 20.0);
				CHECK(last.event == StruggleEvent::kOverwhelmed && last.aWon == strongIsA && s.age <= 10.0f + 1e-3f);
			}
		}
		// equal casters, no time limit: nothing ever moves
		StruggleConfig open;
		open.maxTime = 0;
		Struggle s = Locked(open);
		bool     quiet = true;
		for (int i = 0; i < 3600; ++i) {
			quiet = quiet && Advance(s, Mage(50), Mage(50), kBoth, dt, open).event == StruggleEvent::kNone;
		}
		CHECK(quiet && s.balance == 0.0f && s.phase == Phase::kLocked);
	}

	void TestRallyDrainsSparks()
	{
		const float dt = 1.0f / 60.0f;
		// a rally: once per side, when pushed 0.6 of the way back, for three seconds
		for (const bool aLoses : { true, false }) {
			StruggleConfig k;
			k.rally = true;
			k.pushTime = 30;
			k.maxTime = 0;
			const Caster a = Mage(aLoses ? 40.0f : 80.0f), b = Mage(aLoses ? 80.0f : 40.0f);
			Struggle     s = Locked(k);
			int          rallies = 0, others = 0;
			double       t = 0.0, began = -1.0, ended = -1.0;
			float        leadBefore = 0.0f, leadDuring = 0.0f;
			while (t < 200.0) {
				const float        before = s.balance, lastLead = s.lead;
				const StruggleStep step = Advance(s, a, b, kBoth, dt, k);
				t += static_cast<double>(dt);
				if (aLoses ? step.rallyA : step.rallyB) {
					++rallies;
					began = t;
					CHECK(aLoses ? (before <= -kRallyAt && s.balance <= -kRallyAt) : (before >= kRallyAt && s.balance >= kRallyAt));
					leadBefore = lastLead;
					leadDuring = s.lead;
				}
				others += (aLoses ? step.rallyB : step.rallyA) ? 1 : 0;
				if (began >= 0.0 && ended < 0.0 && (aLoses ? s.rallyA : s.rallyB) == 0.0f) {
					ended = t;
				}
				if (step.event != StruggleEvent::kNone) {
					CHECK(step.event == StruggleEvent::kOverwhelmed && step.aWon == !aLoses);  // it slows the loss, never turns it
					break;
				}
			}
			CHECK(rallies == 1 && others == 0);
			CHECK(aLoses ? s.ralliedA && !s.ralliedB : s.ralliedB && !s.ralliedA);
			NEAR(ended - began, static_cast<double>(kRallyTime), 1.5 * static_cast<double>(dt));
			CHECK(std::abs(leadDuring) < std::abs(leadBefore) && std::abs(leadDuring) >= kMinLead);
		}
		{
			StruggleConfig k;  // rally off: never
			k.maxTime = 0;
			Struggle     s = Locked(k);
			StruggleStep last;
			bool         any = false;
			for (int i = 0; i < 2000 && last.event == StruggleEvent::kNone; ++i) {
				last = Advance(s, Mage(40), Mage(80), kBoth, dt, k);
				any = any || last.rallyA || last.rallyB;
			}
			CHECK(!any && !s.ralliedA && last.event == StruggleEvent::kOverwhelmed);
		}

		// drains: what MagickaDrain says for the side pushed back, and nothing for breath, staffs, at even, or unseen
		NEAR(MagickaDrain(0.5f, 14, 0.1f, StruggleConfig{}), 0.35f, 1e-6);
		NEAR(MagickaDrain(-1, 14, 0.1f, StruggleConfig{}), 0.0f, 0);
		NEAR(MagickaDrain(2, 14, 0.1f, StruggleConfig{}), 0.7f, 1e-6);
		NEAR(MagickaDrain(0.5f, 14, 10, StruggleConfig{}), 0.875f, 1e-6);  // a step is at most a quarter of a second
		NEAR(MagickaDrain(NAN, NAN, NAN, StruggleConfig{}), 0.0f, 0);
		std::mt19937                          g(5);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		for (int round = 0; round < 40; ++round) {
			StruggleConfig k;
			k.maxTime = 0;
			k.magickaPressure = u(g) * 3;
			Caster a = Mage(20 + u(g) * 100), b = Mage(20 + u(g) * 100);
			a.paysMagicka = round % 4 != 1;
			b.paysMagicka = round % 4 != 2;
			Struggle s = Locked(k, round % 3 == 0);
			for (int i = 0; i < 1200; ++i) {
				const Sight        sight{ true, u(g) < 0.9f, u(g) < 0.9f };
				const StruggleStep step = Advance(s, a, b, sight, dt, k);
				const bool         both = sight.seenA && sight.seenB;
				CHECK(step.drainA == (both && a.paysMagicka ? MagickaDrain(-s.balance, a.cost, dt, k) : 0.0f));
				CHECK(step.drainB == (both && b.paysMagicka ? MagickaDrain(s.balance, b.cost, dt, k) : 0.0f));
				CHECK(step.drainA >= 0.0f && step.drainB >= 0.0f && (step.drainA == 0.0f || step.drainB == 0.0f));
				if (s.balance == 0.0f) {
					CHECK(step.drainA == 0.0f && step.drainB == 0.0f);
				}
				CHECK(!step.spark || both);
				if (step.event != StruggleEvent::kNone) {
					break;
				}
			}
		}
		// sparks: every kSparkEvery of the lock's own clock while both push, every second one the knot's pulse (the beat
		// Breakpoint is timed to), so the world's flash and thump fall on it
		{
			StruggleConfig k;
			k.maxTime = 0;
			Struggle s = Locked(k);
			int      sparks = 0, beats = 0;
			double   t = 0.0, last = 0.0, lastBeat = -1.0;
			bool     onBeat = true, beatGaps = true;
			for (int i = 0; i < 600; ++i) {
				t += static_cast<double>(dt);
				const auto step = Advance(s, Mage(50), Mage(50), kBoth, dt, k);
				CHECK(!step.beat || step.spark);
				if (step.spark) {
					++sparks;
					if (last > 0.0) {
						NEAR(t - last, static_cast<double>(kSparkEvery), 1.5 * static_cast<double>(dt));
					}
					last = t;
				}
				if (step.beat) {
					++beats;
					onBeat = onBeat && OnTheBeat(s.age);
					if (lastBeat >= 0.0) {
						beatGaps = beatGaps && std::abs((t - lastBeat) - static_cast<double>(kKnotBeat)) <= 1.5 * static_cast<double>(dt);
					}
					lastBeat = t;
				}
			}
			CHECK(sparks >= 15 && sparks <= 17);
			CHECK(beats >= 7 && beats <= 9 && onBeat && beatGaps);
			// a long step over a pulse that ends past the window: a spark, and no pulse a release would miss
			Struggle late = Locked(k);
			late.age = 4.75f;
			const auto over = Advance(late, Mage(50), Mage(50), kBoth, 0.25f, k);
			CHECK(over.spark && !over.beat && !OnTheBeat(late.age));
		}
		// no spark while one side is unseen: two like locks run seen to just before the first spark, then across it - both seen in
		// one (it sparks), one side hidden in the other (none; three frames stay inside kGrace, so the lock goes on)
		{
			StruggleConfig k;
			k.maxTime = 0;
			Struggle seen = Locked(k);
			Struggle hid = Locked(k);
			Sight    one;
			one.seenA = true;
			for (int i = 0; i < 35; ++i) {
				static_cast<void>(Advance(seen, Mage(50), Mage(50), kBoth, dt, k));
				static_cast<void>(Advance(hid, Mage(50), Mage(50), kBoth, dt, k));
			}
			bool sparked = false, none = true;
			for (int i = 0; i < 3; ++i) {
				sparked = Advance(seen, Mage(50), Mage(50), kBoth, dt, k).spark || sparked;
				none = !Advance(hid, Mage(50), Mage(50), one, dt, k).spark && none;
			}
			CHECK(sparked && none);
		}
	}

	void TestPhases()
	{
		const float dt = 1.0f / 60.0f;
		for (const float breakTime : { 1.5f, 0.0f, 5.0f }) {
			StruggleConfig k;
			k.breakTime = breakTime;
			Struggle s = Locked(k);
			s.age = 1.0f;
			s.balance = 0.999f;
			const StruggleStep won = Advance(s, Mage(80), Mage(40), kBoth, dt, k);
			CHECK(won.event == StruggleEvent::kOverwhelmed && won.aWon && s.aWon);
			CHECK(s.phase == (breakTime > 0.0f ? Phase::kBroken : Phase::kCooldown));
			double t = 0.0;
			while (s.phase == Phase::kBroken && t < 10.0) {
				CHECK(Advance(s, Mage(80), Mage(40), kBoth, dt, k).event == StruggleEvent::kNone);
				t += static_cast<double>(dt);
			}
			NEAR(t, static_cast<double>(breakTime), 1.5 * static_cast<double>(dt));
			CHECK(s.phase == Phase::kCooldown);
			t = 0.0;
			StruggleStep step;
			while (t < 10.0 && (step = Advance(s, Mage(80), Mage(40), kBoth, dt, k)).event == StruggleEvent::kNone) {
				t += static_cast<double>(dt);
			}
			CHECK(step.event == StruggleEvent::kGone);
			NEAR(t + static_cast<double>(dt), static_cast<double>(kCooldownTime), 1.5 * static_cast<double>(dt));
		}
		// a missed roll: they pass through each other until one stops streaming at all
		StruggleConfig never;
		never.chance = 0;
		Struggle s = Locked(never);
		CHECK(s.phase == Phase::kDeclined);
		for (int i = 0; i < Rounds(300); ++i) {
			CHECK(Advance(s, Mage(80), Mage(40), kBoth, dt, never).event == StruggleEvent::kNone);
		}
		CHECK(s.phase == Phase::kDeclined && s.balance == 0.0f);
		double       t = 0.0;
		StruggleStep step;
		while (t < 5.0 && (step = Advance(s, Mage(80), Mage(40), { true, true, false }, dt, never)).event == StruggleEvent::kNone) {
			t += static_cast<double>(dt);
		}
		CHECK(step.event == StruggleEvent::kGone);
		NEAR(t + static_cast<double>(dt), static_cast<double>(kGrace), 1.5 * static_cast<double>(dt));
		// not a phase at all
		s = Locked(StruggleConfig{});
		s.phase = static_cast<Phase>(42);
		CHECK(Advance(s, Mage(1), Mage(1), kBoth, dt, StruggleConfig{}).event == StruggleEvent::kGone);
	}

	bool AllFinite(const Struggle& s, const StruggleStep& a_step)
	{
		for (const float f : { s.balance, s.startShare, s.age, s.quietA, s.quietB, s.timer, s.lead, s.rallyA, s.rallyB, s.reachA,
				 s.reachB, a_step.lead, a_step.drainA, a_step.drainB }) {
			if (!std::isfinite(f)) {
				return false;
			}
		}
		return Finite(s.muzzleA) && Finite(s.muzzleB) && s.balance >= -1.0f && s.balance <= 1.0f && a_step.drainA >= 0.0f && a_step.drainB >= 0.0f;
	}

	void TestStruggleGarbage()
	{
		std::mt19937                          g(77);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		const float                           dts[]{ NAN, -1.0f, INFINITY, -INFINITY, 1e9f, 0.0f, 1.0f / 60.0f, 1e-30f };
		for (int round = 0; round < Rounds(400); ++round) {
			const Caster   a = RandomCaster(g, true), b = RandomCaster(g, true);
			StruggleConfig k = RandomWeights(g, round % 2 == 0);
			k.pushTime = Garbage(g, 1, 30);
			k.maxTime = Garbage(g, 0, 60);
			k.breakTime = Garbage(g, 0, 5);
			k.magickaPressure = Garbage(g, 0, 3);
			k.chance = Garbage(g, 0, 100);
			const Vec3   meet{ Garbage(g, 0, 1000), 0, 0 }, far{ Garbage(g, -5000, 5000), 0, 0 };
			const float  reachA = Garbage(g, 0, 3000), reachB = Garbage(g, 0, 3000);
			Struggle     s = Begin(7, 3, { Action::kClash, meet, { 0, 0, 0 }, far, reachA, reachB, round % 5 == 0, round % 3 == 0, round % 7 == 0 }, static_cast<std::uint64_t>(round), k);
			StruggleStep step;
			CHECK(AllFinite(s, step));
			for (int i = 0; i < 200; ++i) {
				const Sight sight{ u(g) < 0.97f, u(g) < 0.8f, u(g) < 0.8f };
				step = Advance(s, a, b, sight, dts[static_cast<std::size_t>(i) % std::size(dts)], k);
				CHECK(AllFinite(s, step));
				const Front f = FrontOf(s);
				CHECK(!f.valid || (std::isfinite(f.at) && Finite(f.point) && f.at >= 0.0f && f.at <= f.length));
				if (step.event == StruggleEvent::kGone) {
					break;
				}
			}
		}
		// garbage in the struggle itself is not kept
		Struggle s = Locked(StruggleConfig{});
		s.balance = NAN;
		s.age = INFINITY;
		s.quietA = -5;
		s.lead = INFINITY;
		const StruggleStep step = Advance(s, Mage(50), Mage(40), kBoth, 1.0f / 60.0f, StruggleConfig{});
		CHECK(AllFinite(s, step));
	}

	void TestStruggleSymmetry()
	{
		// the same fight seen from the other side is the mirror image, step by step
		std::mt19937                          g(8);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		for (int round = 0; round < Rounds(300); ++round) {
			StruggleConfig k = RandomWeights(g, false);
			k.rally = false;
			k.maxTime = u(g) < 0.5f ? 0.0f : 3 + u(g) * 20;
			k.magickaPressure = u(g) * 3;
			const Caster a = RandomCaster(g, false), b = RandomCaster(g, false);
			Struggle     ab = Locked(k, round % 3 == 0), ba = ab;
			const float  dt = 1.0f / (30.0f + u(g) * 114.0f);
			for (int i = 0; i < 3000; ++i) {
				const bool         sa = u(g) < 0.93f, sb = u(g) < 0.93f;
				const StruggleStep x = Advance(ab, a, b, { true, sa, sb }, dt, k);
				const StruggleStep y = Advance(ba, b, a, { true, sb, sa }, dt, k);
				CHECK(ab.balance == -ba.balance && x.lead == -y.lead);
				CHECK(x.drainA == y.drainB && x.drainB == y.drainA && x.spark == y.spark);
				CHECK(x.event == y.event);
				if (x.event == StruggleEvent::kOverwhelmed || x.event == StruggleEvent::kGaveWay) {
					CHECK(x.aWon != y.aWon);
				}
				if (x.event != StruggleEvent::kNone) {
					break;
				}
			}
		}

		// Begin keeps the sides in handle order, and everything that goes with them
		const StruggleConfig k;
		Struggle             s = Begin(9, 4, { Action::kWins, { 300, 0, 0 }, { 0, 0, 0 }, { 1000, 0, 0 }, 700, 1500, false, false, false }, 1, k);
		CHECK(s.a == 4 && s.b == 9 && s.reaction == Action::kLoses && s.placed && s.phase == Phase::kLocked);
		CHECK(s.muzzleA == (Vec3{ 1000, 0, 0 }) && s.muzzleB == (Vec3{ 0, 0, 0 }) && s.reachA == 1500.0f && s.reachB == 700.0f);
		NEAR(s.startShare, 0.7f, 1e-5);
		s = Begin(4, 9, { Action::kWins, { 300, 0, 0 }, { 0, 0, 0 }, { 1000, 0, 0 }, 700, 1500, false, false, false }, 1, k);
		CHECK(s.a == 4 && s.b == 9 && s.reaction == Action::kWins && s.reachA == 700.0f);
		NEAR(s.startShare, 0.3f, 1e-5);
		s = Begin(4, 9, { Action::kClash, { 300, 0, 0 }, { 0, 0, 0 }, { 1000, 0, 0 }, 700, 1500, true, false, false }, 1, k);
		NEAR(s.startShare, 0.5f, 0);  // two beams: halfway
		s = Begin(4, 9, { Action::kClash, { 10, 0, 0 }, { 0, 0, 0 }, { 1000, 0, 0 }, 700, 1500, false, false, false }, 1, k);
		NEAR(s.startShare, 0.15f, 0);
		s = Begin(4, 9, { Action::kClash, { 990, 50, 0 }, { 0, 0, 0 }, { 1000, 0, 0 }, 700, 1500, false, false, false }, 1, k);
		NEAR(s.startShare, 0.85f, 0);
		s = Begin(4, 9, { Action::kClash, { NAN, 0, 0 }, { 0, 0, 0 }, { 1000, 0, 0 }, 700, 1500, false, false, false }, 1, k);
		NEAR(s.startShare, 0.5f, 0);
		CHECK(s.seed == 1);
		StruggleConfig dragonsNever, onlyDragons;
		dragonsNever.dragonChance = 0;
		onlyDragons.chance = 0;
		for (std::uint64_t seed = 0; seed < 200; ++seed) {
			const auto phase = [&](bool a_dragon, const StruggleConfig& a_k) {
				return Begin(1, 2, { Action::kClash, {}, { 0, 0, 0 }, { 1000, 0, 0 }, 1000, 1000, false, a_dragon, a_dragon }, seed, a_k).phase;
			};
			CHECK(phase(true, dragonsNever) == Phase::kDeclined && phase(false, dragonsNever) == Phase::kLocked);
			CHECK(phase(true, onlyDragons) == Phase::kLocked && phase(false, onlyDragons) == Phase::kDeclined);
		}
	}

	void TestRoll()
	{
		for (std::uint64_t seed = 0; seed < 2000; ++seed) {
			CHECK(!Roll(seed, 0.0f) && !Roll(seed, -5.0f) && !Roll(seed, NAN) && !Roll(seed, -INFINITY));
			CHECK(Roll(seed, 100.0f) && Roll(seed, 1000.0f) && Roll(seed, INFINITY));
		}
		for (const float p : { 25.0f, 50.0f, 75.0f }) {
			int hits = 0;
			for (std::uint64_t seed = 0; seed < 200000; ++seed) {
				hits += Roll(seed, p) ? 1 : 0;
			}
			NEAR(hits / 200000.0, static_cast<double>(p) / 100.0, 0.01);
		}
		CHECK(Roll(12345, 50) == Roll(12345, 50) && Roll(98765, 33) == Roll(98765, 33));
		CHECK(Mix(0) == 0xE220A8397B1DCDAFull);  // SplitMix64's first output from 0
		CHECK(Mix(42) == Mix(42) && Mix(1) != Mix(2));
	}

	void TestStruggleGeometry()
	{
		const Vec3 o{ 0, 0, 0 }, x1000{ 1000, 0, 0 };
		AxisPoint  p = Project({ 50, 0, 0 }, o, { 100, 0, 0 });
		NEAR(p.along, 50.0f, 1e-5);
		NEAR(p.off, 0.0f, 1e-5);
		p = Project({ 50, 30, 40 }, o, { 100, 0, 0 });
		NEAR(p.along, 50.0f, 1e-5);
		NEAR(p.off, 50.0f, 1e-4);
		p = Project({ -20, 0, 0 }, o, { 100, 0, 0 });  // behind
		NEAR(p.along, -20.0f, 1e-5);
		p = Project({ 3, 4, 0 }, o, o);  // no axis
		NEAR(p.along, 0.0f, 0);
		NEAR(p.off, 5.0f, 1e-5);
		p = Project({ 0, 10, 0 }, { 0, 0, 0 }, { 0, 0, 7 });
		NEAR(p.along, 0.0f, 1e-6);
		NEAR(p.off, 10.0f, 1e-5);
		CHECK(!InCorridor(Project({ NAN, 0, 0 }, o, x1000), 1000, 0));
		CHECK(!InCorridor(Project({ 10, 0, 0 }, { INFINITY, 0, 0 }, x1000), 1000, 0));

		CHECK(InCorridor({ -100, 0 }, 1000, 0) && !InCorridor({ -101, 0 }, 1000, 0));
		CHECK(InCorridor({ 1100, 0 }, 1000, 0) && !InCorridor({ 1101, 0 }, 1000, 0));
		CHECK(InCorridor({ 0, 150 }, 1000, 0) && !InCorridor({ 0, 151 }, 1000, 0));
		CHECK(InCorridor({ -50, 150 }, 1000, 0) && !InCorridor({ -50, 151 }, 1000, 0));  // no narrower behind the muzzle
		CHECK(InCorridor({ 0, 160 }, 1000, 10));
		CHECK(InCorridor({ 100, 185 }, 1000, 0) && !InCorridor({ 100, 186 }, 1000, 0));  // a spray fans out
		CHECK(!InCorridor({ NAN, 0 }, 1000, 0) && !InCorridor({ 0, NAN }, 1000, 0) && !InCorridor({ 0, 0 }, NAN, 0));
		CHECK(InCorridor({ 0, 150 }, 1000, NAN) && !InCorridor({ 0, 151 }, 1000, -50));

		CHECK(BeamAims(o, { 2, 0, 0 }, x1000, 0));
		CHECK(BeamAims(o, { 1, 0, 0 }, { 1000, 499, 0 }, 0) && !BeamAims(o, { 1, 0, 0 }, { 1000, 501, 0 }, 0));
		CHECK(BeamAims(o, { 1, 0, 0 }, { 1000, 509, 0 }, 10));
		CHECK(!BeamAims(o, { 1, 0, 0 }, { -10, 0, 0 }, 0));  // behind
		CHECK(!BeamAims(o, { 0, 0, 0 }, x1000, 0) && !BeamAims(o, { NAN, 1, 0 }, x1000, 0) && !BeamAims({ NAN, 0, 0 }, { 1, 0, 0 }, x1000, 0));

		NEAR(StartShare({ 500, 0, 0 }, o, x1000), 0.5f, 1e-6);
		NEAR(StartShare({ 300, 200, 0 }, o, x1000), 0.3f, 1e-6);
		NEAR(StartShare({ 50, 0, 0 }, o, x1000), 0.15f, 0);
		NEAR(StartShare({ 2000, 0, 0 }, o, x1000), 0.85f, 0);
		NEAR(StartShare({ -300, 0, 0 }, o, x1000), 0.15f, 0);
		NEAR(StartShare({ 500, 0, 0 }, o, o), 0.5f, 0);
		NEAR(StartShare({ 500, 0, 0 }, o, { 0.5f, 0, 0 }), 0.5f, 0);
		NEAR(StartShare({ NAN, 0, 0 }, o, x1000), 0.5f, 0);

		NEAR(StreamReach(1000, 2000, 1), 1000.0f, 0);
		NEAR(StreamReach(5000, 1000, 2), 2000.0f, 0);
		NEAR(StreamReach(NAN, 1000, 1.5f), 1500.0f, 0);
		NEAR(StreamReach(-1, 1000, 1.5f), 1500.0f, 0);
		NEAR(StreamReach(1200, NAN, 1), 1200.0f, 0);
		NEAR(StreamReach(1200, 1000, -1), 1200.0f, 0);
		NEAR(StreamReach(0, 0, 0), 800.0f, 0);  // nothing known
		NEAR(StreamReach(NAN, INFINITY, 2), 800.0f, 0);
		NEAR(StreamReach(INFINITY, 1e30f, 1e30f), 800.0f, 0);  // flies further than a float holds: not a number to use
		NEAR(StreamReach(5000, 1e30f, 1e30f), 5000.0f, 0);
		NEAR(StreamReach(10, 1000, 1), 150.0f, 0);
		NEAR(StreamReach(1e9f, 1e9f, 10), 6000.0f, 0);

		CHECK(InReach(2400, 1000, 1000) && !InReach(2400.5f, 1000, 1000));
		CHECK(InReach(100, NAN, -5) && !InReach(101, NAN, -5));
		CHECK(!InReach(NAN, 1000, 1000) && !InReach(INFINITY, 1000, 1000) && InReach(-INFINITY, 0, 0));
	}

	void TestFront()
	{
		const StruggleConfig k;
		Struggle             s = Locked(k);  // D 1000, reaches 2000, met halfway: lo 60, hi 940, x0 500
		const auto           at = [&](float a_balance, float a_age) {
			s.balance = a_balance;
			s.age = a_age;
			return FrontOf(s).at;
		};
		const auto  plain = [](float b, float lo, float x0, float hi) { return b >= 0.0f ? x0 + b * (hi - x0) : x0 + b * (x0 - lo); };
		const Front f = FrontOf(s);
		CHECK(f.valid);
		NEAR(f.length, 1000.0f, 1e-3);
		NEAR(f.axis.x, 1.0f, 1e-6);
		NEAR(f.point.x, f.at, 1e-3);
		for (int ages = 0; ages < 50; ++ages) {
			const float age = static_cast<float>(ages) * 0.37f;
			NEAR(at(0, age), 500.0f, kWobble * 440.0f + 1e-3f);  // where they met, give or take the wobble
			NEAR(at(1, age), 940.0f, 1e-3);                      // B's hands, less the gap
			NEAR(at(-1, age), 60.0f, 1e-3);
			float last = -1.0f;
			bool  ordered = true, near = true;
			for (int i = 0; i <= 2000; ++i) {
				const float b = -1.0f + static_cast<float>(i) / 1000.0f;
				const float x = at(b, age);
				ordered = ordered && x >= last && x >= 60.0f && x <= 940.0f;  // in order, and never out of bounds
				near = near && std::abs(x - plain(b, 60, 500, 940)) <= kWobble * 440.0f + 1e-3f;
				last = x;
			}
			CHECK(ordered && near);
		}
		// never beyond what either stream reaches
		s.reachA = 300;
		NEAR(at(1, 0), 285.0f, 1e-3);
		s.reachA = 2000;
		s.reachB = 400;
		NEAR(at(-1, 0), 620.0f, 1e-3);
		// streams too short to meet: one point, wherever they balance
		s.reachA = 300;
		for (const float b : { -1.0f, -0.3f, 0.0f, 0.6f, 1.0f }) {
			NEAR(at(b, 1.3f), 500.0f, 0);
		}
		// casters too close for two hand gaps: halfway
		Struggle close = Begin(1, 2, { Action::kClash, { 10, 0, 0 }, { 0, 0, 0 }, { 100, 0, 0 }, 2000, 2000, false, false, false }, 0, k);
		close.balance = 0.8f;
		NEAR(FrontOf(close).at, 50.0f, 1e-4);
		// not placed, or the muzzles on top of each other: no front
		CHECK(!FrontOf(Struggle{}).valid);
		Struggle one = Locked(k);
		one.muzzleB = one.muzzleA + Vec3{ 0.5f, 0, 0 };
		CHECK(!FrontOf(one).valid);
		one.muzzleB = { NAN, 0, 0 };
		CHECK(!FrontOf(one).valid);
		// Place keeps the last good geometry
		Struggle moved = Locked(k);
		Place(moved, { 0, 0, 0 }, { 0.5f, 0, 0 }, 100, 100);
		CHECK(moved.muzzleB == (Vec3{ 1000, 0, 0 }) && moved.reachA == 2000.0f);
		Place(moved, { 0, 0, 0 }, { 800, 0, 0 }, NAN, 100);
		CHECK(moved.muzzleB == (Vec3{ 1000, 0, 0 }));
		Place(moved, { 0, 0, 0 }, { 800, 0, 0 }, 900, 100);
		CHECK(moved.muzzleB == (Vec3{ 800, 0, 0 }) && moved.reachA == 900.0f && moved.reachB == 100.0f);
		// the wobble, at any age and balance, never more than its share of the way
		std::mt19937                          g(9);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		Struggle                              w = Locked(k);
		w.startShare = 0.3f;  // x0 300: lo 60, hi 940
		for (int i = 0; i < Rounds(20000); ++i) {
			w.balance = u(g) * 2 - 1;
			w.age = u(g) * 1000;
			const float x = FrontOf(w).at;
			CHECK(std::abs(x - plain(w.balance, 60, 300, 940)) <= kWobble * 640.0f + 1e-3f && x >= 60.0f && x <= 940.0f);
			const float wob = Wobble(w.age);
			CHECK(wob >= -1.0f && wob <= 1.0f);
		}
		CHECK(Wobble(NAN) == 0.0f && Wobble(INFINITY) == 0.0f);
	}

	void TestAftermath()
	{
		const StruggleConfig k;
		NEAR(OverwhelmHit(10, 0.5f, 20, k), 16.0f, 1e-4);
		NEAR(OverwhelmHit(10, 0, 0, k), 15.0f, 1e-4);
		NEAR(OverwhelmHit(10, -1, 0, k), 25.0f, 1e-4);
		NEAR(OverwhelmHit(10, 0, 85, k) / OverwhelmHit(10, 0, 0, k), 0.15f, 1e-5);  // resistance leaves at least 15%
		NEAR(OverwhelmHit(10, 0, 500, k), OverwhelmHit(10, 0, 85, k), 0);
		NEAR(OverwhelmHit(10, 0, -30, k), OverwhelmHit(10, 0, 0, k), 0);
		NEAR(OverwhelmHit(-5, 0.5f, 0, k), 0.0f, 0);
		StruggleConfig none;
		none.overwhelmDamage = 0;
		NEAR(OverwhelmHit(10, 1, 0, none), 0.0f, 0);
		NEAR(ShakeStrength(1, 0, k), 0.4f, 1e-6);
		NEAR(ShakeStrength(0.5f, 1500, k), 0.1f, 1e-6);
		NEAR(ShakeStrength(1, 3000, k), 0.0f, 0);
		NEAR(ShakeStrength(1, 5000, k), 0.0f, 0);
		NEAR(ShakeStrength(1, -10, k), 0.4f, 1e-6);
		NEAR(ShakeStrength(NAN, 0, k), 0.0f, 0);
		NEAR(ShakeStrength(1, NAN, k), 0.0f, 0);
		StruggleConfig hard;
		hard.cameraShake = 1;
		NEAR(ShakeStrength(5, 0, hard), 1.0f, 0);
		NEAR(StaggerFor(0.5f, k), 0.45f, 1e-6);
		NEAR(StaggerFor(0, k), 0.3f, 1e-6);
		NEAR(StaggerFor(-1, k), 0.6f, 1e-6);
		NEAR(StaggerFor(NAN, k), 0.3f, 1e-6);
		hard.staggerStrength = 5;
		NEAR(StaggerFor(1, hard), 1.0f, 0);
		std::mt19937 g(12);
		for (int i = 0; i < Rounds(20000); ++i) {
			StruggleConfig w;
			w.overwhelmDamage = Garbage(g, 0, 5);
			w.cameraShake = Garbage(g, 0, 1);
			w.staggerStrength = Garbage(g, 0, 1);
			const float magnitude = Garbage(g, 0, 500), lead = Garbage(g, -1, 1), resist = Garbage(g, 0, 100);
			const float hit = OverwhelmHit(magnitude, lead, resist, w);
			const float base = Garbage(g, 0, 1), distance = Garbage(g, 0, 6000);
			const float shake = ShakeStrength(base, distance, w);
			const float stagger = StaggerFor(Garbage(g, -1, 1), w);
			CHECK(std::isfinite(hit) && hit >= 0.0f);
			CHECK(std::isfinite(shake) && shake >= 0.0f && shake <= 1.0f);
			CHECK(std::isfinite(stagger) && stagger >= 0.0f && stagger <= 1.0f);
		}
	}

	// what the struggle maths clamps each setting to is what the menu and the file allow
	template <class M, class S>
	void SameRange(const char* a_key, const M& a_measure, const S& a_set)
	{
		const Range    r = RangeOf(a_key);
		StruggleConfig lo, below, hi, above;
		a_set(lo, r.lo);
		a_set(below, r.lo - 1.0f);
		a_set(hi, r.hi);
		a_set(above, r.hi + 10.0f);
		CHECK(r.hi > r.lo);
		CHECK(a_measure(lo) == a_measure(below));
		CHECK(a_measure(hi) == a_measure(above));
		CHECK(a_measure(lo) != a_measure(hi));
	}

	void TestStruggleRanges()
	{
		Caster c = Mage(80, 40, 30);
		c.magicka = 0.3f;
		c.dual = true;
		const auto power = [&](const StruggleConfig& k) { return LogPower(c, k); };
		SameRange("SkillWeight", power, [](StruggleConfig& k, float v) { k.skillWeight = v; });
		SameRange("LevelWeight", power, [](StruggleConfig& k, float v) { k.levelWeight = v; });
		SameRange("SpellWeight", power, [](StruggleConfig& k, float v) { k.spellWeight = v; });
		SameRange("MagickaWeight", power, [](StruggleConfig& k, float v) { k.magickaWeight = v; });
		SameRange("DualCastBonus", power, [](StruggleConfig& k, float v) { k.dualBonus = v; });
		SameRange("RallyPower", [](const StruggleConfig& k) { return Advantage(Mage(50), Mage(50), k, true, false); }, [](StruggleConfig& k, float v) { k.rallyPower = v; });
		SameRange("BreakpointPower", [](const StruggleConfig& k) { return Advantage(Mage(50), Mage(50), k, false, false, true, false); }, [](StruggleConfig& k, float v) { k.breakpointPower = v; });
		SameRange("BreakpointShove", [](const StruggleConfig& k) { return BreakpointShove(kKnotBeat * 0.5f, k); }, [](StruggleConfig& k, float v) { k.breakpointShove = v; });
		SameRange("BreakpointBeat", [](const StruggleConfig& k) { return BreakpointShove(0.0f, k); }, [](StruggleConfig& k, float v) { k.breakpointBeat = v; });
		SameRange("EnemyPower", [](const StruggleConfig& k) { return PowerMult(true, false, 0, k); }, [](StruggleConfig& k, float v) { k.enemyPower = v; });
		SameRange("DragonPower", [](const StruggleConfig& k) { return PowerMult(false, true, 0, k); }, [](StruggleConfig& k, float v) { k.dragonPower = v; });
		SameRange("ShoutWordBonus", [](const StruggleConfig& k) { return PowerMult(false, false, 3, k); }, [](StruggleConfig& k, float v) { k.wordBonus = v; });
		SameRange("MagickaPressure", [](const StruggleConfig& k) { return MagickaDrain(1, 20, 0.1f, k); }, [](StruggleConfig& k, float v) { k.magickaPressure = v; });
		SameRange("PushTime", [](const StruggleConfig& k) { return PushRate(k); }, [](StruggleConfig& k, float v) { k.pushTime = v; });
		SameRange("OverwhelmDamage", [](const StruggleConfig& k) { return OverwhelmHit(10, 0.5f, 0, k); }, [](StruggleConfig& k, float v) { k.overwhelmDamage = v; });
		SameRange("CameraShake", [](const StruggleConfig& k) { return ShakeStrength(1, 0, k); }, [](StruggleConfig& k, float v) { k.cameraShake = v; });
		SameRange("StaggerStrength", [](const StruggleConfig& k) { return StaggerFor(0.5f, k); }, [](StruggleConfig& k, float v) { k.staggerStrength = v; });
		// the time limit and the reeling, by how long a struggle takes to end or move on
		SameRange("MaxStruggleTime", [](const StruggleConfig& k) {
				Struggle s = Locked(k);
				s.balance = 0.5f;
				StruggleStep last;
				return Run(s, Mage(50), Mage(50), 0.05f, k, last, 200.0); }, [](StruggleConfig& k, float v) { k.maxTime = v; });
		SameRange("BreakTime", [](const StruggleConfig& k) {
				Struggle s = Locked(k);
				s.age = 1.0f;
				s.balance = 1.0f;
				(void)Advance(s, Mage(50), Mage(50), kBoth, 0.05f, k);
				int steps = 0;
				while (s.phase == Phase::kBroken && steps < 1000) {
					(void)Advance(s, Mage(50), Mage(50), kBoth, 0.05f, k);
					++steps;
				}
				return steps; }, [](StruggleConfig& k, float v) { k.breakTime = v; });
	}

	void TestStruggleBook()
	{
		StruggleBook book;
		Struggle     s;
		s.a = 3;
		s.b = 7;
		book.Put(s);
		CHECK(book.Size() == 1 && book.Find(3, 7) && book.Find(7, 3) == book.Find(3, 7) && !book.Find(3, 8) && !book.Find(7, 7));
		if (!book.Find(3, 7)) {
			return;  // the rest of the fixture works on that struggle
		}
		for (const Phase phase : { Phase::kLocked, Phase::kBroken, Phase::kDeclined, Phase::kCooldown }) {
			book.Find(3, 7)->phase = phase;
			const bool live = phase == Phase::kLocked || phase == Phase::kBroken;
			CHECK(book.Engaged(3) == live && book.Engaged(7) == live && !book.Engaged(8) && !book.Engaged(0));
			CHECK(book.Holds(3, 7) == live && book.Holds(7, 3) == live && !book.Holds(3, 8));
			for (const bool aWon : { false, true }) {
				book.Find(3, 7)->aWon = aWon;
				const bool reeling = phase == Phase::kBroken;
				CHECK(book.Loser(7) == (reeling && aWon) && book.Loser(3) == (reeling && !aWon) && !book.Loser(8));
			}
		}
		Struggle t = s;
		t.balance = 0.5f;
		book.Put(t);  // the same pair: it replaces
		CHECK(book.Size() == 1 && book.Find(7, 3)->balance == 0.5f);
		Struggle u;
		u.a = 1;
		u.b = 2;
		Struggle& stored = book.Put(u);
		stored.balance = 0.25f;
		CHECK(book.Size() == 2 && book.Find(2, 1)->balance == 0.25f);
		std::size_t seen = 0;
		for (const auto& [key, struggle] : book) {
			CHECK(key == PairKey(struggle.a, struggle.b));
			++seen;
		}
		CHECK(seen == 2);
		book.Erase(PairKey(7, 3));
		CHECK(book.Size() == 1 && !book.Find(3, 7) && book.Find(1, 2));
		book.Erase(PairKey(40, 41));  // not there: nothing
		CHECK(book.Size() == 1);
		book.Clear();
		CHECK(book.Size() == 0 && !book.Find(1, 2) && !book.Engaged(1));
		CHECK(PairKey(5, 9) == PairKey(9, 5) && PairKey(5, 9) == ((std::uint64_t{ 5 } << 32) | 9));
		static_assert(PairKey(0xFFFFFFFFu, 1) == 0x1FFFFFFFFull);
	}

	void Bench()
	{
		std::mt19937      g(5);
		std::vector<Body> bodies;
		for (std::uint32_t i = 0; i < 400; ++i) {
			bodies.push_back(RandomBody(g, i, 4000.0f));
		}
		std::vector<Contact> out;
		const auto           may = [&](std::size_t i, std::size_t j) { return bodies[i].shooter != bodies[j].shooter; };
		const auto           start = std::chrono::steady_clock::now();
		constexpr int        kRuns = 2000;
		std::size_t          found = 0;
		for (int i = 0; i < kRuns; ++i) {
			FindContacts(bodies, may, 64, out);
			found += out.size();
		}
		const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - start).count() / kRuns;
		std::printf("  bench: 400 projectiles, %.1f microseconds a frame (%zu contacts)\n", us, found / kRuns);
		CHECK(us < 2000.0);  // generous: sanitizer builds are slow; an optimised build is far below this
	}

	// 64 struggles at once, each stepped and its front found, as a frame does
	void BenchStruggles()
	{
		std::mt19937                          g(6);
		std::uniform_real_distribution<float> u(0.0f, 1.0f);
		constexpr std::size_t                 kStruggles = 64;
		StruggleConfig                        k;
		k.maxTime = 0;
		k.rally = true;
		std::vector<Struggle> start;
		std::vector<Caster>   casters;
		for (std::size_t i = 0; i < kStruggles; ++i) {
			const Vec3  a{ u(g) * 4000, u(g) * 4000, 0 }, b = a + Vec3{ 300 + u(g) * 1500, u(g) * 300, u(g) * 50 };
			const auto  id = static_cast<std::uint32_t>(2 * i + 1);
			const float reach = 800 + u(g) * 2000;
			Struggle    s = Begin(id, id + 1, { Action::kClash, Lerp(a, b, 0.5f), a, b, reach, reach, false, i % 5 == 0, false }, i, k);
			s.age = 1 + u(g) * 5;
			s.balance = u(g) * 1.6f - 0.8f;
			start.push_back(s);
			casters.push_back(RandomCaster(g, false));
			casters.push_back(RandomCaster(g, false));
		}
		std::vector<Struggle> live;
		constexpr int         kRuns = 2000;
		std::size_t           placed = 0;
		float                 moved = 0.0f;
		const auto            begin = std::chrono::steady_clock::now();
		for (int run = 0; run < kRuns; ++run) {
			live = start;  // the same frame each run: none of them ends
			for (std::size_t i = 0; i < kStruggles; ++i) {
				Struggle&          s = live[i];
				const StruggleStep step = Advance(s, casters[2 * i], casters[2 * i + 1], kBoth, 1.0f / 60.0f, k);
				moved += step.drainA + step.drainB;
				const Front f = FrontOf(s);
				placed += f.valid ? 1 : 0;
			}
		}
		const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count() / kRuns;
		std::printf("  bench: 64 struggles, %.1f microseconds a frame (%zu fronts placed, drain %.1f)\n", us, placed / kRuns,
			static_cast<double>(moved) / kRuns);
		CHECK(us < 2000.0);  // generous, as above: shared CI machines and sanitizer builds are slow; an optimised build is far below
	}

	// auto lock: the launch lock, the steering into an oncoming spell, the turn limit and the model's rotation
	void TestAutoLock()
	{
		constexpr float kDeg = 0.017453292f;
		// angles round-trip with DirectionFromAngles, whatever the direction
		for (int i = 0; i < 40; ++i) {
			const float pitch = (static_cast<float>(i % 9) - 4.0f) * 0.3f, heading = static_cast<float>(i) * 0.47f - 3.0f;
			const Vec3  d = DirectionFromAngles(pitch, heading);
			const auto  a = AnglesFromDirection(d);
			const Vec3  back = DirectionFromAngles(a.pitch, a.heading);
			NEAR(Dot(d, back), 1.0f, 1e-5);
		}
		NEAR(AnglesFromDirection({ 0, 0, -1 }).pitch, 1.5707963f, 1e-5);  // straight down is pitch +90 (positive looks down)

		// the lock: inside the cone the bolt flies at the aim point; outside it, or too far, it keeps its own way
		const Vec3 from{ 0, 0, 100 };
		const Vec3 ahead{ 0, 1, 0 };
		const auto locked = LockDirection(from, ahead, { 50, 330, 120 }, 25.0f * kDeg, 4000.0f);
		CHECK(locked.has_value());
		if (locked) {
			NEAR(Length(*locked), 1.0f, 1e-5);
			NEAR(Dot(*locked, UnitOf(Vec3{ 50, 330, 120 } - from)), 1.0f, 1e-5);
		}
		CHECK(!LockDirection(from, ahead, { 330, 50, 100 }, 25.0f * kDeg, 4000.0f));  // 81 degrees off: never pulled round
		CHECK(!LockDirection(from, ahead, { 0, 5000, 100 }, 25.0f * kDeg, 4000.0f));  // out of range
		CHECK(!LockDirection(from, ahead, from, 25.0f * kDeg, 4000.0f));              // on top of it: no way to go
		CHECK(!LockDirection(from, Vec3{}, { 0, 330, 100 }, 25.0f * kDeg, 4000.0f));  // no way of its own: nothing to compare

		// the turn: never more than the limit, and straight to the wanted way within it
		const Vec3 east{ 1, 0, 0 };
		// what could ever meet: the rule the pass rests by
		{
			Body stream;
			stream.immune = stream.lockable = true;
			stream.shape = Shape::kBeam;
			Body wall;
			wall.immune = true;
			wall.shape = Shape::kBarrier;
			Body bolt;
			bolt.immune = bolt.bolt = true;
			const Body missile;
			const auto all = [](std::size_t, std::size_t) { return true; };
			const auto none = [](std::size_t, std::size_t) { return false; };
			CHECK(!AnyMayMeet(std::vector<Body>{}, all) && !AnyMayMeet(std::vector<Body>{ missile }, all));
			CHECK(!AnyMayMeet(std::vector<Body>{ stream, stream }, none));  // one caster's two hands of Flames
			CHECK(AnyMayMeet(std::vector<Body>{ stream, stream }, all));    // two enemies'
			CHECK(!AnyMayMeet(std::vector<Body>{ wall, wall }, all) && !AnyMayMeet(std::vector<Body>{ wall, stream }, all) && !AnyMayMeet(std::vector<Body>{ wall, bolt }, all));
			CHECK(AnyMayMeet(std::vector<Body>{ wall, missile }, all) && AnyMayMeet(std::vector<Body>{ bolt, bolt }, all));
			CHECK(AnyMayMeet(std::vector<Body>{ wall, wall, stream, missile }, [](std::size_t i, std::size_t j) { return i == 0 && j == 3; }));
		}
		// someone in a locked spray, short of where the streams meet
		{
			const Vec3 hand{ 0, 0, 100 }, way{ 0, 1, 0 };
			CHECK(StandsInStream({ 0, 200, 90 }, hand, way, 400));
			CHECK(StandsInStream({ 60, 200, 100 }, hand, way, 400));  // the edge of the flames that far out
			CHECK(!StandsInStream({ 60, 40, 100 }, hand, way, 400));  // beside the hand
			CHECK(!StandsInStream({ 0, 450, 100 }, hand, way, 400));  // past the meeting point: the other caster's side
			CHECK(!StandsInStream({ 0, -50, 100 }, hand, way, 400));  // behind
			CHECK(!StandsInStream({ 0, 200, 100 }, hand, Vec3{}, 400) && !StandsInStream({ 0, 200, 100 }, hand, way, 0));
		}
		// where a blow comes from: ahead, right, behind, left of one facing north, then of one facing east
		{
			const Vec3 at{ 10, 20, 0 };
			NEAR(StaggerDirection(at, 0, { 10, 120, 0 }), 0.0f, 1e-5);
			NEAR(StaggerDirection(at, 0, { 110, 20, 0 }), 0.25f, 1e-5);
			NEAR(StaggerDirection(at, 0, { 10, -80, 0 }), 0.5f, 1e-5);
			NEAR(StaggerDirection(at, 0, { -90, 20, 0 }), 0.75f, 1e-5);
			NEAR(StaggerDirection(at, 90.0f * kDeg, { 110, 20, 0 }), 0.0f, 1e-4);
			CHECK(StaggerDirection(at, 0, at) == 0.0f && StaggerDirection(at, std::nanf(""), {}) == 0.0f);
			for (float h = -20.0f; h < 20.0f; h += 0.37f) {
				const float d = StaggerDirection(at, h, { 400, -31, 5 });
				CHECK(d >= 0.0f && d < 1.0f);
			}
		}
		// a friend's bolt outlives its caster and still passes the player's; an enemy's, a trap's or a stranger's does not
		{
			const auto     asked = [] { return true; };
			const Shooters gone{ 5, 1, false, true, false, true, true, false }, foe{ 5, 1, false, true, false, true, false, false };
			CHECK(!MayInteract(gone, 0, true, asked) && MayInteract(gone, 0, false, asked) && MayInteract(foe, 0, true, asked));
			CHECK(!MayInteract(Shooters{ 1, 5, true, false, true, false, false, true }, 0, true, asked));
			CHECK(MayInteract(Shooters{ 5, 9, false, false, false, true, true, false }, 0, true, asked));  // two others: nothing of the player's
		}
		// the struggle bar is the same share of a screen at 1080, 1440 and 2160 lines
		CHECK(BarSize(1, 1080) == 1.0f && std::abs(BarSize(1, 1440) - 4.0f / 3.0f) < 1e-5f && BarSize(1, 2160) == 2.0f && BarSize(0.5f, 2160) == 1.0f);
		CHECK(BarSize(9, 1080) == 2.0f && BarSize(std::nanf(""), 1080) == 1.0f && BarSize(1, 0) == 1.0f && BarSize(1, std::nanf("")) == 1.0f && BarSize(1, 1e9f) == 4.0f);
		// a look's word inside another word is no word, and what fights the undead is no death magic (the census of 2416 effects)
		{
			const auto of = [](std::string_view a_words) {
				LookFacts f;
				f.words = a_words;
				return LookOf(f);
			};
			CHECK(of("Harrowing Dirge") == Look::kArcane && of("BleakFallsBarrowTrap") == Look::kArcane && of("Iron Arrow") == Look::kPhysical && of("SPArrowSureShot") == Look::kPhysical);
			CHECK(of("MindTwinDouble") == Look::kArcane && of("Whirlwind Damage") == Look::kWind && of("BrainstormCounterbalance") == Look::kArcane && of("StormRift") == Look::kShock);
			CHECK(of("Turn Undead TurnUndeadFFAimed25") == Look::kSun && of("Turn Lesser Undead") == Look::kSun && of("Hazard_VsUndead") == Look::kSun && of("Raise Undead") == Look::kNecrotic);
			CHECK(of("Soul Trap SoulTrapFFActor TurnUndeadProjectile") == Look::kNecrotic);  // the game lends that projectile to many
			CHECK(of("Ruin - Light Armor") == Look::kArcane && of("Exalted Light") == Look::kSun && of("Hive Mind") == Look::kArcane && of("Hive Swarmling") != Look::kArcane);
		}
		// lying still is a speed: the same bolt and the same creeping arrow read alike at 23, 60 and 144 frames a second
		for (const float fps : { 23.0f, 60.0f, 144.0f }) {
			CHECK(!LiesStill(1000.0f / fps, 1.0f / fps) && !LiesStill(40.0f / fps, 1.0f / fps));
			CHECK(LiesStill(20.0f / fps, 1.0f / fps) && LiesStill(0.0f, 1.0f / fps));
		}
		CHECK(LiesStill(0.0f, 0.0f) && LiesStill(std::nanf(""), 0.016f));
		// a spread of three turned as one fan: the middle one goes at the target, the outer two keep their 6 degrees beside it
		{
			const Vec3 fan[3]{ UnitOf({ -0.105f, 1, 0 }), ahead, UnitOf({ 0.105f, 1, 0 }) };
			const Vec3 middle = MiddleOf(fan);
			NEAR(Dot(middle, ahead), 1.0f, 1e-5);
			const Vec3 want = UnitOf({ 0.3f, 1, 0.2f });
			Vec3       got[3];
			for (int k = 0; k < 3; ++k) {
				got[k] = TurnWith(fan[k], middle, want);
				NEAR(Length(got[k]), 1.0f, 1e-5);
				NEAR(Dot(got[k], want), Dot(fan[k], middle), 1e-5);  // as far off the middle as before
			}
			NEAR(Dot(got[1], want), 1.0f, 1e-5);
			NEAR(Dot(got[0], got[2]), Dot(fan[0], fan[2]), 1e-5);
			CHECK(MiddleOf({}) == Vec3{});
			const Vec3 cancel[2]{ ahead, ahead * -1.0f };
			CHECK(Length(MiddleOf(cancel)) < 0.5f);
			CHECK(TurnWith(ahead, ahead, ahead * -1.0f) == ahead);  // straight back: left as it is
			CHECK(TurnWith(east, Vec3{}, want) == east);
		}
		const Vec3 half = TurnToward(ahead, east, 30.0f * kDeg);
		NEAR(std::acos(std::clamp(Dot(half, ahead), -1.0f, 1.0f)), 30.0f * kDeg, 1e-4);
		NEAR(Length(half), 1.0f, 1e-5);
		CHECK(Dot(half, east) > 0.0f);
		CHECK(TurnToward(ahead, UnitOf({ 0.1f, 1, 0 }), 30.0f * kDeg) == UnitOf({ 0.1f, 1, 0 }));
		CHECK(TurnToward(ahead, { 0, -1, 0 }, 30.0f * kDeg) == ahead);  // straight behind: it does not flip

		// steering: two bolts coming at each other a little off the line turn toward each other; one going the same way, one
		// flying across, or one too far does not
		const Vec3 a{ 0, 0, 100 }, b{ 20, 300, 100 };
		const auto turn = 10.0f * kDeg;
		const auto steer = SteerInto(a, ahead, b, { 0, -1, 0 }, 600.0f, 20.0f * kDeg, turn);
		CHECK(steer.has_value());
		if (steer) {
			CHECK(steer->x > 0.0f);                        // toward b, which is to the east of a's way
			NEAR(Dot(*steer, UnitOf(b - a)), 1.0f, 1e-6);  // 3.8 degrees off: reached at once
		}
		CHECK(!SteerInto(a, ahead, b, ahead, 600.0f, 20.0f * kDeg, turn));                       // b flies away from a
		CHECK(!SteerInto(a, ahead, b, east, 600.0f, 20.0f * kDeg, turn));                        // b flies across
		CHECK(!SteerInto(a, ahead, { 0, 900, 100 }, { 0, -1, 0 }, 600.0f, 20.0f * kDeg, turn));  // too far
		CHECK(!SteerInto(a, east, b, { 0, -1, 0 }, 600.0f, 20.0f * kDeg, turn));                 // a flies away from b

		// the model's rotation: forward along the way, right flat, an orthonormal basis with no roll
		for (const Vec3 d : { Vec3{ 0, 1, 0 }, Vec3{ 1, 0, 0 }, UnitOf({ 0.3f, -0.8f, 0.4f }), Vec3{ 0, 0, 1 }, Vec3{ 0, 0, -1 } }) {
			const Basis bs = LookBasis(d);
			NEAR(Dot(bs.forward, d), 1.0f, 1e-5);
			NEAR(Dot(bs.right, bs.forward), 0.0f, 1e-5);
			NEAR(Dot(bs.up, bs.forward), 0.0f, 1e-5);
			NEAR(Dot(bs.right, bs.up), 0.0f, 1e-5);
			NEAR(Length(bs.right), 1.0f, 1e-5);
			NEAR(Length(bs.up), 1.0f, 1e-5);
			NEAR(bs.right.z, 0.0f, 1e-5);
		}
		const Basis north = LookBasis({ 0, 1, 0 });  // the model as it was made: no turn at all
		NEAR(north.right.x, 1.0f, 1e-6);
		NEAR(north.up.z, 1.0f, 1e-6);

		// the settings: in the file the menu writes, read back, clamped
		Config                   c;
		std::vector<std::string> warnings;
		(void)ReadMenu("[Clashes]\nLockYours=0\nSteerIntoSpells=0\nLockArrows=1\n", c, warnings);
		CHECK(!c.lockYours);
		CHECK(c.lockOthers);
		CHECK(!c.steer);
		CHECK(c.lockArrows);
		CHECK(WriteMenu(c).find("\nLockYours=0\n") != std::string::npos);
		const Config back = Stored(c, warnings);
		CHECK(back.lockArrows && !back.lockYours && !back.steer);
	}
}

// a file name is read as UTF-8 text, whatever its letters (path::string() would throw on Windows for one the ANSI
// code page cannot show, and settings are read while the game loads)
static void TestPathText()
{
	const std::filesystem::path p(std::u8string(u8"Data/SKSE/Plugins/Crossfire/\u9b54\u6cd5 patch.ini"));
	CHECK(PathText(p.filename()) == "\xE9\xAD\x94\xE6\xB3\x95 patch.ini");
	CHECK(PathText(p.extension()) == ".ini");
	CHECK(PathText(std::filesystem::path("Crossfire_Rules.ini")) == "Crossfire_Rules.ini");
	CHECK(PathText(std::filesystem::path()).empty());
}

// The clash code's two outside checks from when it was a mod of its own, adapted (fuzz_touch and fuzz_ini, kept in the
// mod's Docs\From Crossfire).
// FirstTouch against an independent reference: its own distance functions in double precision, each frame sampled densely,
// no code shared with the search it checks; two bolts flying head on take their reach as FirstTouch is told to.
namespace Reference
{
	struct D3
	{
		double x{ 0.0 }, y{ 0.0 }, z{ 0.0 };
	};
	D3     Of(Vec3 a) { return { a.x, a.y, a.z }; }
	D3     operator-(D3 a, D3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
	D3     operator+(D3 a, D3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
	D3     operator*(D3 a, double s) { return { a.x * s, a.y * s, a.z * s }; }
	double Dot(D3 a, D3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
	double Len(D3 a) { return std::sqrt(Dot(a, a)); }

	double SegDist(D3 p, D3 a, D3 b)
	{
		const D3     ab = b - a;
		const double l = Dot(ab, ab);
		const double t = l > 0.0 ? std::clamp(Dot(p - a, ab) / l, 0.0, 1.0) : 0.0;
		return Len(p - (a + ab * t));
	}
	// an upright rectangle: base centre `from`, `across` * [-halfWidth, halfWidth], z in [0, height]
	double RectDist(D3 p, const Body& w)
	{
		const D3     o = Of(w.from), u = Of(w.across), d = p - o;
		const double s = std::clamp(Dot(d, u), -static_cast<double>(w.halfWidth), static_cast<double>(w.halfWidth));
		const double h = std::clamp(d.z, 0.0, static_cast<double>(w.height));
		return Len(p - (o + u * s + D3{ 0.0, 0.0, h }));
	}
	// the distance between the two at time t (a moving sphere against anything; two beams stand still)
	double Dist(const Body& a, const Body& b, double t)
	{
		const auto at = [](const Body& s, double when) { return Of(s.from) + (Of(s.to) - Of(s.from)) * when; };
		if (a.shape == Shape::kSphere && b.shape == Shape::kSphere) {
			return Len(at(a, t) - at(b, t));
		}
		const Body& s = a.shape == Shape::kSphere ? a : b;
		const Body& o = a.shape == Shape::kSphere ? b : a;
		return o.shape == Shape::kBeam ? SegDist(at(s, t), Of(o.from), Of(o.to)) : RectDist(at(s, t), o);
	}
	// head on: two flying spheres with a reach, heading at each other within the cone, the other one ahead. Unsure: so close
	// to the cone's edge that float and double may disagree
	enum class Facing
	{
		kNo,
		kYes,
		kUnsure
	};
	Facing HeadOn(const Body& a, const Body& b, double a_cos)
	{
		if (a.shape != Shape::kSphere || b.shape != Shape::kSphere || !(a.reach > 0.0f) || !(b.reach > 0.0f) || a_cos > 1.0) {
			return Facing::kNo;
		}
		const D3     da = Of(a.to) - Of(a.from), db = Of(b.to) - Of(b.from);
		const double la = Len(da), lb = Len(db);
		if (la <= 2e-3 || lb <= 2e-3) {
			return la <= 5e-4 || lb <= 5e-4 ? Facing::kNo : Facing::kUnsure;
		}
		const double c = Dot(da, db) / (la * lb), ahead = Dot(Of(b.from) - Of(a.from), da) / la;
		if (std::abs(c + a_cos) < 1e-3 || std::abs(ahead) < 1e-3 * (1.0 + Len(Of(b.from) - Of(a.from)))) {
			return Facing::kUnsure;
		}
		return c <= -a_cos && ahead > 0.0 ? Facing::kYes : Facing::kNo;
	}
}

void TestFirstTouchReference()
{
	std::mt19937_64                        g(4242);
	std::uniform_real_distribution<double> u(0.0, 1.0);
	long                                   checked = 0, touched = 0, fails = 0;
	const auto                             report = [&](const char* a_what, const Body& a, const Body& b, double x, double y) {
		if (++fails <= 8) {
			std::printf(
				"FirstTouch against the reference: %s: shapes %d/%d r %.4g+%.4g reach %.4g+%.4g a (%.6g %.6g %.6g)->(%.6g %.6g %.6g) "
				"b (%.6g %.6g %.6g)->(%.6g %.6g %.6g) [%g %g]\n",
				a_what, static_cast<int>(a.shape), static_cast<int>(b.shape), a.radius, b.radius, a.reach, b.reach, a.from.x, a.from.y, a.from.z,
				a.to.x, a.to.y, a.to.z, b.from.x, b.from.y, b.from.z, b.to.x, b.to.y, b.to.z, x, y);
		}
	};
	constexpr int kSamples = 1000;  // the checks run under Dr. Memory too: kept small
	for (int i = 0; i < Rounds(12000); ++i) {
		// a scale per case, from tiny to world-sized, with degenerate cases on purpose
		const double scale = std::pow(10.0, -1.0 + 6.0 * u(g));
		const auto   rnd = [&](double s) { return static_cast<float>((u(g) * 2.0 - 1.0) * s); };
		const auto   pt = [&]() {
			const float x = rnd(scale), y = rnd(scale), z = rnd(scale);
			return Vec3{ x, y, z };
		};
		Body a, b;
		a.shape = Shape::kSphere;
		a.from = pt();
		a.to = u(g) < 0.1 ? a.from : a.from + Vec3{ rnd(scale), rnd(scale), rnd(scale) };
		a.radius = u(g) < 0.05 ? 0.0f : static_cast<float>(u(g) * scale * 0.3);
		a.reach = u(g) < 0.5 ? static_cast<float>(u(g) * scale * 0.2) : 0.0f;
		const double kind = u(g);
		b.radius = u(g) < 0.05 ? 0.0f : static_cast<float>(u(g) * scale * 0.3);
		if (kind < 0.4) {
			b.shape = Shape::kSphere;
			b.from = u(g) < 0.05 ? a.from : pt();
			// half of them flying back at the first, so head-on catches come up often
			b.to = u(g) < 0.1 ? b.from : (u(g) < 0.5 ? b.from - (a.to - a.from) * static_cast<float>(0.5 + u(g)) : b.from + Vec3{ rnd(scale), rnd(scale), rnd(scale) });
			b.reach = u(g) < 0.5 ? static_cast<float>(u(g) * scale * 0.2) : 0.0f;
		} else if (kind < 0.7) {
			b.shape = Shape::kBeam;
			b.from = pt();
			b.to = u(g) < 0.05 ? b.from : b.from + Vec3{ rnd(scale * 2.0), rnd(scale * 2.0), rnd(scale) };
		} else {
			b.shape = Shape::kBarrier;
			b.from = pt();
			const double ang = u(g) * 6.283185307;
			b.across = { static_cast<float>(std::cos(ang)), static_cast<float>(std::sin(ang)), 0.0f };
			b.halfWidth = static_cast<float>(scale * (0.01 + u(g)));
			b.height = static_cast<float>(scale * (0.01 + u(g)));
			b.to = b.from;
		}
		const bool  swap = u(g) < 0.5;
		const Body& A = swap ? b : a;
		const Body& B = swap ? a : b;
		const float headOnCos = u(g) < 0.5 ? std::cos(25.0f * std::numbers::pi_v<float> / 180.0f) : 2.0f;
		const auto  facing = Reference::HeadOn(A, B, headOnCos);
		if (!Valid(A) || !Valid(B) || facing == Reference::Facing::kUnsure) {
			continue;
		}
		++checked;
		Touch        t;
		const bool   hit = FirstTouch(A, B, t, headOnCos);
		const double r = static_cast<double>(a.radius) + b.radius + (facing == Reference::Facing::kYes ? static_cast<double>(a.reach) + b.reach : 0.0);
		const double tol = 2e-4 * (scale + r) + 1e-3;  // float storage of world-sized coordinates
		double       refFirst = -1.0, minD = 1e300;
		for (int k = 0; k <= kSamples; ++k) {
			const double d = Reference::Dist(A, B, static_cast<double>(k) / kSamples);
			minD = std::min(minD, d);
			if (refFirst < 0.0 && d <= r - tol) {
				refFirst = static_cast<double>(k) / kSamples;
			}
		}
		if (refFirst >= 0.0 && !hit) {
			report("the reference touches, FirstTouch says no", A, B, refFirst, minD - r);
			continue;
		}
		if (!hit) {
			continue;
		}
		++touched;
		if (!(t.t >= 0.0f && t.t <= 1.0f) || !std::isfinite(t.point.x) || !std::isfinite(t.point.y) || !std::isfinite(t.point.z)) {
			report("the touch time or point is out of range", A, B, t.t, 0.0);
			continue;
		}
		const bool   still = A.shape != Shape::kSphere && B.shape != Shape::kSphere;
		const double dAt = Reference::Dist(A, B, still ? 0.0 : t.t);
		// a touch between two sample times is still a touch: the samples' closest look cannot disprove the one at the returned time
		if (dAt > r + tol) {
			report("FirstTouch's time is not touching", A, B, t.t, dAt - r);
		} else if (refFirst >= 0.0 && t.t > refFirst + 1.0 / kSamples + 1e-4) {
			report("FirstTouch is later than the first touch", A, B, t.t, refFirst);
		}
	}
	std::printf("FirstTouch against the reference: %ld pairs (%ld touching), %ld failure(s)\n", checked, touched, fails);
	CHECK(fails == 0);
	CHECK(checked > Rounds(8000) && touched > Rounds(800));  // the random cases reach both outcomes
	// Resolve: what must hold for any table, strengths and ratio
	std::uniform_int_distribution<int> el(0, static_cast<int>(kElements) - 1), act(0, 4);
	long                               bad = 0;
	for (int i = 0; i < Rounds(12000); ++i) {
		Table tb = DefaultTable();
		for (int k = 0; k < 4; ++k) {
			// one draw a statement: the order of a call's arguments is the compiler's, so one call would differ between compilers
			const auto e1 = static_cast<Element>(el(g)), e2 = static_cast<Element>(el(g));
			const auto a1 = static_cast<Action>(act(g));
			SetReaction(tb, e1, e2, a1);
		}
		const auto  ea = static_cast<Element>(el(g)), eb = static_cast<Element>(el(g));
		const float sa = u(g) < 0.05 ? 0.0f : static_cast<float>(std::pow(10.0, 4.0 * u(g) - 1.0));
		const float sb = u(g) < 0.05 ? 0.0f : static_cast<float>(std::pow(10.0, 4.0 * u(g) - 1.0));
		const float ratio = static_cast<float>(1.0 + 20.0 * u(g));
		const bool  ia = u(g) < 0.2, ib = u(g) < 0.2, weaken = u(g) < 0.5;
		const auto  o = Resolve(tb, ratio, weaken, { ea, sa, ia }, { eb, sb, ib });
		const bool  ok = (!ia || (!o.killA && o.strengthA == sa)) && (!ib || (!o.killB && o.strengthB == sb)) && std::isfinite(o.strengthA) &&
		                 std::isfinite(o.strengthB) && o.strengthA >= 0.0f && o.strengthB >= 0.0f && o.strengthA <= sa && o.strengthB <= sb &&
		                 (o.happened || (!o.killA && !o.killB));
		bad += ok ? 0 : 1;
	}
	CHECK(bad == 0);
}

// the settings reader against anything (Crossfire's fuzz_ini, run here without libFuzzer): every input parses, a form
// reference never throws, and whatever was read writes and reads back without a single warning
void TestIniFuzz()
{
	std::mt19937                       g(77);
	std::uniform_int_distribution<int> byte(0, 255), pick(0, 9);
	const std::string                  written = WriteMenu(Config{});
	const std::string_view             junk[]{ "=", "[", "]", ";", "#", "\r\n", "\n", " ", "-1e39", "nan", "inf", "0x7FFFFFFF", "\xEF\xBB\xBF",
		"[Struggle]", "Breakpoint=", "BreakpointShove=", "true", "999999999999", "\xC3", "0x800~Plugin.esp" };
	long                               warned = 0;
	for (int i = 0; i < Rounds(6000); ++i) {
		std::string text;
		switch (i % 3) {
		case 0:  // random bytes
			text.resize(static_cast<std::size_t>(byte(g)) * 4);
			for (auto& c : text) {
				c = static_cast<char>(byte(g));
			}
			break;
		case 1:  // the written file with random bytes changed
			text = written;
			for (int k = 0; k < 1 + pick(g) * 3; ++k) {
				text[static_cast<std::size_t>(g() % text.size())] = static_cast<char>(byte(g));
			}
			break;
		default:  // pieces of ini, glued at random
			for (int k = 0; k < 40; ++k) {
				text += junk[g() % std::size(junk)];
			}
			break;
		}
		Config                   config;
		std::vector<std::string> warnings;
		ParseRules(text, config, warnings);
		FormRef ref;
		(void)ParseFormRef(text, ref);
		(void)ReadMenu(text, config, warnings);
		std::vector<std::string> again;
		const Config             back = Stored(config, again);
		CHECK(again.empty() && SettingValues(back) == SettingValues(config));
		warned += warnings.size() > 200 ? 1 : 0;
	}
	CHECK(warned == 0);
}

int main(int argc, char** argv)
{
	if (argc > 1) {
		gShare = std::max(1, std::atoi(argv[1]));
	}
	TestPathText();
	TestFirstTouchReference();
	TestIniFuzz();
	TestVectors();
	TestSphereSphere();
	TestHeadOn();
	TestLooks();
	TestSphereBeam();
	TestSphereBarrier();
	TestBeamBeamAndOthers();
	TestValid();
	TestFindContactsAgainstBruteForce();
	TestFindContactsRules();
	TestTable();
	TestResolve();
	TestStrength();
	TestClassify();
	TestLimiter();
	TestFormRef();
	TestIni();
	TestFrameDecisions();
	TestShippedRules();
	TestGarbageNeverCrashes();
	TestStreams();
	TestMayLock();
	TestFacing();
	TestSkill();
	TestLogPower();
	TestAdvantage();
	TestBreakpoint();
	TestSkillAlwaysWins();
	TestWorkedExamples();
	TestSecondsToWin();
	TestLockIn();
	TestGrace();
	TestTimeLimit();
	TestRallyDrainsSparks();
	TestPhases();
	TestStruggleGarbage();
	TestStruggleSymmetry();
	TestRoll();
	TestStruggleGeometry();
	TestFront();
	TestAftermath();
	TestStruggleRanges();
	TestStruggleBook();
	TestAutoLock();
	if (gShare == 1) {
		Bench();
		BenchStruggles();
	}
	std::printf("%d checks, %d failed\n", gChecks, gFailed);
	return gFailed == 0 ? 0 : 1;
}
