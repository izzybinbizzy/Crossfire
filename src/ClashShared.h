// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// What the files share. The file map is at the top of main.cpp.

#pragma once

#include <functional>

#include "ClashCore.h"

namespace Crossfire
{
	// a game point as the core's Vec3, and back
	[[nodiscard]] inline Core::Vec3   V(const RE::NiPoint3& a_p) noexcept { return { a_p.x, a_p.y, a_p.z }; }
	[[nodiscard]] inline RE::NiPoint3 N(Core::Vec3 a_v) noexcept { return { a_v.x, a_v.y, a_v.z }; }

	// ------------------------------------------------------------------ ClashSettings.cpp: the files
	//
	// The rules (Crossfire Clash Rules.ini, then every Crossfire Clash\*.ini), the numbers (the Advanced Settings file) and the clash
	// pages' switches (Crossfire.ini). Live() is the main thread's own copy; everyone else changes one copy (MenuCopy, Submit,
	// SetVisuals, ReloadFiles), which the next pass takes.
	void                              LoadSettings();             // main thread, at data load, after Plugin::LoadSettings
	[[nodiscard]] bool                SettingsLoaded() noexcept;  // any thread: LoadSettings is through, so what MenuCopy gives may be saved
	[[nodiscard]] const Core::Config& Live();                     // main thread only
	[[nodiscard]] Core::Config        MenuCopy();                 // any thread
	// any thread: how the player wants the struggle bar, for the draw (no copy of the whole settings each frame)
	struct BarLook
	{
		float height{ 0.0f }, scale{ 1.0f }, opacity{ 1.0f };
		bool  names{ false }, skills{ false };
	};
	[[nodiscard]] BarLook BarNow();
	// any thread: what a page changed from the copy it drew (a_before) is taken, and nothing else; a_save: Crossfire.ini is written
	void Submit(const Core::Config& a_edited, const Core::Config& a_before, bool a_save);
	// any thread: the rules, the Advanced Settings file and the Custom file read again. False: a file of numbers could not be read whole,
	// and the numbers in use stay
	bool ReloadFiles();
	// any thread: the six clash effects the Visuals presets cover (SettingsText kVisuals): designs, the clash light, particle lights, and
	// the ground bursts, the surfaces' answers and the bigger Surge ground burst. SetVisuals saves nothing
	[[nodiscard]] std::array<bool, 6> VisualsNow();
	void                              SetVisuals(const std::array<bool, 6>& a_on);
	// any thread: the whole mod's switch (the Settings page's Enabled), told here by whoever changes the settings. With it off nothing of
	// the clashes, the struggles, auto lock and the ground bursts runs, whatever their own switches say
	void               ModSwitched(bool a_on) noexcept;
	[[nodiscard]] bool ModOn() noexcept;
	// any thread: the clashes are switched on (set where the main thread takes the settings) - the Load3D hook wakes the pass only then
	[[nodiscard]] bool ClashesOn() noexcept;
	[[nodiscard]] bool GroundOn() noexcept;                                                                      // any thread: a ground burst may play (the impact hooks' armed read)
	[[nodiscard]] bool BoltsLock() noexcept;                                                                     // any thread: auto lock may aim a bolt (the bolt hook's armed read)
	void               NoteGroundHit(RE::Projectile* a_projectile, const RE::Projectile::ImpactData* a_impact);  // any thread: notes only
	// what the last load has to say on the Clashes page: a line the menu shows in the reader's language, with the names it carries (%s)
	struct LoadNote
	{
		const char* text{ "" };  // a string literal
		std::string first, second;
	};
	[[nodiscard]] std::vector<LoadNote> LoadNotes();                          // any thread: what the last load said (warnings, files read)
	[[nodiscard]] bool                  Excluded(const RE::TESForm* a_form);  // main thread

	// ------------------------------------------------------------------ ClashClassify.cpp: what a projectile is to Crossfire
	struct Info
	{
		bool                     eligible{ false };  // false: Crossfire never touches it
		Core::Element            element{ Core::Element::kArcane };
		Core::Kind               kind{ Core::Kind::kSpell };
		Core::Shape              shape{ Core::Shape::kSphere };
		bool                     immune{ false };
		bool                     cone{ false };
		Core::Stream             stream{ Core::Stream::kNone };    // what kind of stream it is, if one that can lock in a struggle
		float                    cost{ 0.0f };                     // the spell's base cost (a spray: per second; a shout's spray: ShoutStrength)
		RE::ActorValue           skill{ RE::ActorValue::kNone };   // what the player's skill experience goes to
		bool                     staff{ false };                   // cast from a staff: pays no magicka, counts as two hands in a struggle
		bool                     scroll{ false };                  // read from a scroll: pays no magicka
		bool                     absorb{ false };                  // an Absorb effect: a breakthrough also heals the winner
		float                    magnitude{ 0.0f };                // the costliest effect's magnitude
		RE::ActorValue           resist{ RE::ActorValue::kNone };  // what resists it
		const RE::MagicItem*     spell{ nullptr };
		Core::Look               look{ Core::Look::kArcane };  // which clash design shows it
		std::optional<Core::Rgb> light;                        // its light's color: the design is tinted with it
	};
	[[nodiscard]] const Info&       InfoOf(RE::Projectile* a_projectile, const RE::BGSProjectile* a_base);  // main thread
	void                            ClearInfo();                                                            // main thread
	void                            FormGone(RE::FormID a_form) noexcept;                                   // any thread: a record made in play is deleted
	void                            DropGone();                                                             // main thread, as a pass starts (InfoOf's answers are held through it): what was kept of such records goes
	[[nodiscard]] RE::BGSExplosion* ExplosionOf(RE::Projectile* a_projectile, const RE::BGSProjectile* a_base);
	[[nodiscard]] bool              SafeExplosion(const RE::BGSExplosion* a_explosion);
	void                            Survey();                               // once, at data load: logs how many projectiles there are of each kind
	void                            FindFearSpell();                        // once, at data load: the game's own Fear, for Intimidate
	void                            FindStandInBursts();                    // once, at data load: a burst per element for spells with none
	[[nodiscard]] RE::BGSExplosion* StandInBurst(Core::Element a_element);  // nullptr: none that only shows
	[[nodiscard]] const char*       StandInModel(Core::Element a_element);  // the model of one that carries harm, or nullptr
	void                            FindClashArt();                         // once, at data load: meshes\Crossfire\Clash<Look>.nif and ClashPair<Pair>.nif that exist
	[[nodiscard]] const char*       ClashArt(Core::Look a_look);            // that mesh (under meshes\), or nullptr
	[[nodiscard]] const char*       PairArt(std::string_view a_pair);       // a pair's mesh, or nullptr
	[[nodiscard]] bool              ClashArtReady();                        // the art has been looked up (data load)
	// any thread: what this install lacks, for the Clashes page - our designs' meshes not found, no fear spell in the game (Intimidate),
	// no editor IDs (powerofthree's Tweaks). Nothing is missing before data load has looked
	struct MissingParts
	{
		unsigned designs{ 0 }, ofDesigns{ 0 };
		bool     fear{ false }, names{ false };
	};
	[[nodiscard]] MissingParts Missing();
	// what a spell looks like to every effect of ours: its clash design's family and the color it is tinted with
	struct SpellLook
	{
		Core::Look look{ Core::Look::kArcane };
		Core::Rgb  color{ 255, 255, 255 };
	};
	// a spell that may clash at all: it harms someone and no [Exclude] line names it - InfoOf's own rule, for a spell with no projectile
	// at hand (the ground burst)
	[[nodiscard]] bool           MayClash(const RE::MagicItem* a_spell);     // main thread
	[[nodiscard]] SpellLook      LookOfSpell(const RE::MagicItem* a_spell);  // main thread; kept per spell until ClearInfo
	[[nodiscard]] RE::SpellItem* FearSpell();                                // null when none was found

	// ------------------------------------------------------------------ ClashPass.cpp: the pass, once a frame
	void                        Update(float a_delta);  // main thread, from the player's update, only while Awake
	void                        Wake() noexcept;        // any thread: a projectile's 3D loaded, a light or design was added, a setting changed, a game loaded
	[[nodiscard]] bool          Awake() noexcept;       // any thread: the pass has work, or has not come to rest yet
	[[nodiscard]] std::uint32_t PassFrames() noexcept;  // any thread: the frames the pass has run (DevBench: none on a cold mod)
	void                        Reset();                // a save is loading, or a new game: every handle we hold is meaningless now

	struct Stats
	{
		std::atomic<std::uint32_t> tracked{ 0 };                                                                           // projectiles looked at in the last frame
		std::atomic<std::uint64_t> clashes{ 0 }, destroyed{ 0 }, weakened{ 0 }, explosions{ 0 }, models{ 0 }, yours{ 0 };  // models: a burst shown by its model only
		// spell struggles: begun, broken through, won and lost by you, given way, drawn, and particles snuffed at a lock
		std::atomic<std::uint64_t> struggles{ 0 }, overwhelms{ 0 }, won{ 0 }, lost{ 0 }, gaveWay{ 0 }, draws{ 0 }, cut{ 0 };
		std::atomic<std::uint64_t> locked{ 0 }, steered{ 0 };  // auto lock: bolts turned at launch; bolts that steered
		std::atomic<std::uint64_t> pairs{ 0 }, tinted{ 0 };    // a special pair's design shown; a design tinted with its spell's light
		// spray hits the game reported off the main thread: the impact lists the pass walks on the main thread could change
		// under it then (0 = never seen)
		std::atomic<std::uint64_t> impactsOffThread{ 0 };
	};
	[[nodiscard]] Stats& Counters();

	// ------------------------------------------------------------------ ClashAim.cpp: auto lock (main thread)
	void FindTdm();                                              // at post load: True Directional Movement's interface
	void TurnProjectile(RE::Projectile* a_p, Core::Vec3 a_dir);  // its velocity, angles and model together
	// a bolt the pass sees for the first time; the bolts of one cast (one shooter, one spell, one frame) are turned together
	struct Launch
	{
		RE::Projectile* projectile{ nullptr };
		RE::Actor*      shooter{ nullptr };
		Info            info;
	};
	void LockLaunches(std::span<const Launch> a_launches, const Core::Config& a_cfg);
	void LockBeam(RE::Projectile* a_p);  // a one-shot bolt, as it picks its target
	// any thread: work for the main thread, run at the start of the next pass (an SKSE task may run on a job's thread beside it)
	void               NextPass(std::function<void()> a_work);
	[[nodiscard]] bool OnMainThread();  // the game's main thread (the one SKSE's post-load ran on)

	// one stream projectile of this frame's pass, for ClashStruggle.cpp; `entry` stays valid until the end of the pass
	struct StreamRef
	{
		std::size_t                    entry{ 0 };
		RE::Projectile*                projectile{ nullptr };
		RE::ProjectileHandle           handle;
		std::uint32_t                  native{ 0 }, shooter{ 0 };
		RE::ObjectRefHandle            shooterHandle;
		RE::Actor*                     actor{ nullptr };
		bool                           player{ false };
		const Info*                    info{ nullptr };
		const RE::BGSProjectile*       base{ nullptr };
		Core::Vec3                     now, dir;                                       // where it is, and which way it goes (a beam: along itself)
		float                          radius{ 0.0f }, power{ 1.0f }, length{ 0.0f };  // length: a beam's, as drawn
		RE::MagicSystem::CastingSource source{ RE::MagicSystem::CastingSource::kOther };
	};
	void                         Snuff(std::size_t a_entry);  // kill it quietly: no burst, no event, no experience
	inline constexpr std::size_t kNoEntry = static_cast<std::size_t>(-1);
	// a lock's burst where two streams meet: each side's own, and (a_design) their looks once and the pair's own design over them, sized
	// by the stronger stream. Either side may be missing (kNoEntry)
	void BurstLock(std::size_t a_first, std::size_t a_second, Core::Vec3 a_at, std::uint64_t a_pair, const Core::Config& a_config, bool a_design);
	// a temporary effect of ours (a hand's flare, sparks, embers) takes a spell's color once its mesh has arrived (main thread)
	void TintArt(RE::BSTempEffectParticle* a_shown, Core::Rgb a_color);
	// ------------------------------------------------------------------ ClashLights.cpp: the light a design casts (main thread)
	void LightDesign(RE::NiAVObject* a_root, Core::Rgb a_color, float a_scale, float a_percent);  // hung on the design's mesh
	// a light that starts at a_fade and fades out over a_seconds on a node that stays (a hand, a hit target) - Surge.cpp's lingering;
	// true when a light was hung or an afterglow on that node renewed (the light budget may refuse one)
	// a_at: where on the node it hangs, in the node's own units
	bool LightAfterglow(RE::NiNode* a_node, Core::Rgb a_color, float a_reach, float a_fade, float a_seconds, const RE::NiPoint3& a_at = {});
	// the top of the tree a node hangs in: it changes when its actor or cell leaves the world (a parent alone stays)
	[[nodiscard]] inline const RE::NiAVObject* TopOf(const RE::NiAVObject* a_node) noexcept
	{
		while (a_node && a_node->parent) {
			a_node = a_node->parent;
		}
		return a_node;
	}
	void                      UpdateLights(float a_delta);  // each light flared and faded along its design, let go when done or gone
	void                      ClearLights();                // a load, or the clashes reset: every light let go
	[[nodiscard]] std::size_t LightsLit();
	// DevBench's look at a design: a look's (or a pair's) design played a_ahead in front of the player and a_up above their
	// feet, turned to their heading and tinted as a clash would; queued for the main thread. The answer: empty when queued, else why not
	[[nodiscard]] std::string ShowDesign(std::string_view a_look, std::string_view a_pair, std::optional<Core::Rgb> a_color, float a_ahead, float a_up,
		float a_size = 1.0f);  // a_size: the design's size, as Core::DesignSize gives a clash one

	// ------------------------------------------------------------------ ClashStruggle.cpp: streams that lock (main thread)
	namespace Struggles
	{
		[[nodiscard]] bool Reeling(std::uint32_t a_shooter);  // it lost a struggle a moment ago: its streams fizzle
		void               Frame(std::span<const StreamRef> a_streams, const Core::Config& a_config, float a_delta, std::uint32_t a_frame);
		[[nodiscard]] bool Holds(std::uint32_t a, std::uint32_t b);  // locked together, or one reels from the other
		// two streams of different shooters touched: true when that starts a lock (or one is already on), so the touch
		// is not settled as a clash
		[[nodiscard]] bool TryBegin(const StreamRef& a, const StreamRef& b, Core::Vec3 a_point, const Core::Config& a_config);
		[[nodiscard]] bool Active();
		[[nodiscard]] bool Cutting() noexcept;  // any thread: a locked spray is cut now - the spray hooks look only then
		// a locked spray's hit lands past where the two streams meet: the hook drops it
		[[nodiscard]] bool FlameHitPastFront(RE::Projectile* a_flame, const RE::NiPoint3& a_at);
		// the spray is locked in a struggle and nobody stands in it short of the meeting point: it picks no target, as the only one left to
		// pick is the other caster behind that point. A third one in it is burned as by any spray
		[[nodiscard]] bool FlamePicksNone(RE::Projectile* a_flame);
		void               Reset(bool a_restoreBeams);  // false on a load: the handles belong to the world that went away
	}

	// what the struggle bar shows; a copy, from any thread
	struct StruggleView
	{
		bool         active{ false };
		float        balance{ 0.0f };  // + : you are pushing it toward them
		float        seconds{ 0.0f };
		std::uint8_t mine{ 0 }, theirs{ 0 };  // elements
		Core::Rgb    myColor, theirColor;     // each stream's own light color (its design's when it has none)
		float        shoveAge{ -1.0f };       // the lock's age at your last Surge Breakpoint shove, -1 none
		bool         shoveOnBeat{ false };
		int          mySkill{ 0 }, theirSkill{ 0 };
		char         school[16]{}, theirSchool[16]{};
		char         foe[64]{};
		char         me[64]{};  // the player character's name, copied on the main thread
		bool         bar{ true };
	};
	[[nodiscard]] StruggleView StruggleNow();
	[[nodiscard]] bool         StruggleLive() noexcept;  // any thread: a lock of the player's is on the bar now (one relaxed read)

	// ------------------------------------------------------------------ ClashMenu.cpp: the two pages and the struggle bar
	void RegisterMenu();
	// any thread: the struggle bar's sample shows for a few seconds (the menu's button, DevBench); false when no HUD draws the bar
	bool RequestBarPreview();
	void NotePassRan() noexcept;  // main thread, each pass: the struggle bar hides when the pass stops (the game paused)

	// ------------------------------------------------------------------ ClashDevBench.cpp
	void OfferToDevBench();
	// ClashDevBench.cpp: the crossfireclash.clash / crossfireclash.struggle events (nothing happens without DevBench)
	void ClashEvent(std::string_view a_elementA, std::string_view a_elementB, bool a_destroyedA, bool a_destroyedB, bool a_yours);
	void StruggleEvent(std::string_view a_state, std::string_view a_nameA, std::string_view a_nameB, float a_balance, float a_seconds);
}
