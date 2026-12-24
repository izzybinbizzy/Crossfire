// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The pass, on the game's main thread (from the player's update, main.cpp), each frame while something flies: two flying
// spells touching is announced by nothing in the game (held streams pass through each other, and the layer table is one global
// table), so it is looked for here, but only from a projectile's 3D loading until a moment after the last has come to rest:
//   1. copy the projectile manager's handles (under its lock), and for each live, hostile projectile near the player
//      make a Core::Body: where it was last frame and where it is now, how big, what element, how strong
//   2. Core::FindContacts: which of them touched during the frame, earliest first
//   3. settle each touch with Core::Resolve: the loser is killed (after its own explosion is placed where they met),
//      a winner that pays for it is weakened, the player may earn skill experience, and listeners are told
// Everything the game gives us is checked before it is used; anything odd is simply left out of the frame.

#include "ClashShared.h"
#include "Kept.h"
#include "Plugin.h"
#include "GroundRay.h"
#include "Guarded.h"
#include "Wait.h"

#include "CrossfireAPI.h"

namespace Crossfire
{
	namespace
	{
		using Core::PairKey;
		using Core::Vec3;

		constexpr float kRadians = std::numbers::pi_v<float> / 180.0f;

		// a unit vector along a_v; zero for none (not finite, or too short to have a direction)
		[[nodiscard]] Vec3 Unit(Vec3 a_v) noexcept
		{
			const float l = Core::Length(a_v);
			return std::isfinite(l) && l > 1e-4f ? a_v * (1.0f / l) : Vec3{};
		}

		// what we remember of a projectile between frames, by its handle
		struct Track
		{
			Vec3          last;
			float         strength{ 0.0f };
			std::uint32_t frame{ 0 };
			bool          friendly{ false };  // no enemy of the player's as it was first seen: known after its caster has unloaded too
		};

		// one projectile in this frame's pass
		struct Entry
		{
			RE::NiPointer<RE::Projectile>    ref;
			RE::NiPointer<RE::TESObjectREFR> shooterRef;
			const RE::BGSProjectile*         base{ nullptr };
			Info                             info;              // a copy: the cache it came from may change
			Track*                           track{ nullptr };  // a node of gTracks: stable until the prune at the end
			Vec3                             now;
			std::uint32_t                    handle{ 0 };
			std::uint32_t                    shooter{ 0 };  // the shooter's handle, 0 for none
			RE::Actor*                       actor{ nullptr };
			bool                             player{ false };
			bool                             killed{ false };
			bool                             lockable{ false };  // a stream that may lock in a spell struggle
			std::size_t                      stream{ 0 };        // its place in gStreams, when lockable
			Vec3                             dir;                // which way it goes this frame
			float                            radius{ 0.0f };
			float                            length{ 0.0f };  // a beam's, as drawn
			bool                             ghost{ false };  // a bolt's line kept after its projectile went (gLinger):
															  // no ref, never destroyed or changed, only clashes
		};

		// A one-shot bolt (Lightning Bolt) is a beam that exists for a moment, so two of them, or a bolt and a missile,
		// almost never share a frame. Its line is kept for BoltLinger seconds after its projectile is gone and still
		// clashes - as an immune body, the way a live beam does.
		struct Linger
		{
			Core::Body body;
			Entry      entry;  // with no ref
			Track      track;
			double     until{ 0.0 };
			bool       seen{ false };  // its projectile was alive this frame
		};
		auto& gLinger = Kept::Make<std::unordered_map<std::uint32_t, Linger>>();

		[[nodiscard]] bool OneShotBolt(const Info& a_info) { return a_info.kind == Core::Kind::kBeam && a_info.stream == Core::Stream::kNone; }

		Stats gStats;

		std::unordered_map<std::uint32_t, Track>  gTracks;
		std::unordered_map<std::uint32_t, double> gKilled;   // handles we killed, and when: never touched again
		std::unordered_map<std::uint32_t, double> gSteered;  // handles counted in Stats::steered, and when (a Track can be remade)
		std::unordered_map<std::uint64_t, bool>   gHostile;  // this frame's answers, by pair of shooters
		std::unordered_set<std::uint64_t>         gSettled;  // pairs of projectiles already settled: a bolt or a wall that
															 // lasts several frames meets a projectile once, not every frame
		std::vector<RE::ProjectileHandle> gHandles;
		auto&                             gEntries = Kept::Make<std::vector<Entry>>();
		std::vector<Core::Body>           gBodies;
		std::vector<Core::Contact>        gContacts;
		std::vector<StreamRef>            gStreams;  // this frame's lockable streams, for ClashStruggle.cpp
		Core::Limiter                     gBursts, gXP, gEvents;
		int                               gGroundSpent{ 0 };  // bursts the ground art placed this frame, off the clashes' budget
		std::uint32_t                     gFrame = 0;
		bool                              gSkipped{ false };  // game frames went by with no judging (a rest, lights only): no track is continuous after them
		double                            gClock = 0.0;       // the seconds the pass has run; never goes back, stands still while it sleeps

		// a missile's first frame has not moved yet, so the pass looks on for a moment after the last thing it saw in flight; long
		// enough too for the limits timed on gClock (a skill reward's, and a burst's when its setting is longer) to run out first
		constexpr float            kQuietSeconds = 1.0f;
		constexpr float            kLongestFrame = 0.25f;  // a frame longer than this (a load, a hitch) is judged as this long
		std::atomic<std::uint32_t> gPassFrames{ 0 };
		bool                       gFlying{ false };   // this pass saw a projectile in flight in range
		float                      gQuietFor{ 0.0f };  // seconds with nothing to do
		// the quiet time ran out with only our lights still fading: the pass looks at their ends alone until a wake
		bool gLightsOnly{ false };

		// the ground clash: the player's spells' hits on land, a static or a wall, noted by the impact hooks on any
		// thread (NoteGroundHit) and played here on the main thread
		struct GroundHit
		{
			RE::FormID          spell{ 0 };  // looked up on the main thread: a spell made in play may be gone by then
			RE::NiPoint3        at{};
			RE::NiPoint3        back{};  // the impact's negative velocity: the burst faces where the spell came from
			RE::ObjectRefHandle collidee{};
			std::uint32_t       material{ 0 };
			std::uintptr_t      projectile{ 0 };
			bool                surge{ false };  // in Surge when it landed: a hit drained after Surge ended still bursts as it would have
		};
		std::mutex                                 gGroundLock;
		std::vector<GroundHit>                     gGroundNoted, gGroundNow;
		std::unordered_map<std::uintptr_t, double> gGroundSeen;  // a projectile's last ground burst (gClock): a spray's at most every 0.3 s
		std::atomic<std::uint32_t>                 gPlayerNative{ 0 };

		void Gather()
		{
			gHandles.clear();
			auto* manager = RE::Projectile::Manager::GetSingleton();
			if (!manager) {
				return;
			}
			RE::BSSpinLockGuard guard(manager->projectileLock);
			gHandles.reserve(manager->limited.size() + manager->unlimited.size());
			for (const auto& h : manager->limited) {
				gHandles.push_back(h);
			}
			for (const auto& h : manager->unlimited) {
				gHandles.push_back(h);
			}
		}

		[[nodiscard]] float StrengthOf(const Info& a_info, const RE::Projectile::PROJECTILE_RUNTIME_DATA& a_rd, const Core::Tuning& a_tuning)
		{
			float damage = 0.0f;
			if (a_info.kind == Core::Kind::kArrow) {
				damage = a_rd.weaponDamage;
				if (!(std::isfinite(damage) && damage > 0.0f)) {
					damage = 0.0f;
					if (a_rd.ammoSource) {
						damage += a_rd.ammoSource->GetRuntimeData().data.damage;
					}
					if (a_rd.weaponSource) {
						damage += static_cast<float>(a_rd.weaponSource->GetAttackDamage());
					}
				}
			}
			return Core::BaseStrength(a_info.kind, a_info.cost, a_rd.power, damage, a_tuning);
		}

		// not const: CommonLib's BSSimpleList cannot be walked through a const reference
		[[nodiscard]] float BeamLength(RE::Projectile::PROJECTILE_RUNTIME_DATA& a_rd, const RE::BGSProjectile* a_base, Vec3 a_from)
		{
			float length = a_rd.range > 0.0f ? a_rd.range : a_base->data.range;
			if (!(std::isfinite(length) && length > 0.0f)) {
				length = 3000.0f;
			}
			// the bolt ends where it hit
			for (const auto* impact : a_rd.impacts) {
				if (impact) {
					const float d = Core::Length(V(impact->desiredTargetLoc) - a_from);
					if (std::isfinite(d) && d > 1.0f) {
						length = std::min(length, d);
					}
					break;
				}
			}
			return std::clamp(length, 1.0f, 20000.0f);
		}

		[[nodiscard]] bool Hostile(const Entry& a, const Entry& b)
		{
			const auto key = PairKey(a.shooter, b.shooter);
			if (const auto it = gHostile.find(key); it != gHostile.end()) {
				return it->second;
			}
			const bool hostile = a.actor->IsHostileToActor(b.actor) || b.actor->IsHostileToActor(a.actor);
			gHostile.emplace(key, hostile);
			return hostile;
		}

		// who two projectiles belong to, as Core::MayInteract asks
		[[nodiscard]] Core::Shooters ShootersOf(const Entry& a, const Entry& b) noexcept
		{
			const auto left = [](const Entry& e) { return !e.actor && e.shooter != 0 && e.track && e.track->friendly; };
			return { a.shooter, b.shooter, a.player, b.player, a.actor != nullptr, b.actor != nullptr, left(a), left(b) };
		}

		// auto lock in flight: each bolt turns a little toward the nearest enemy spell coming at it nearly head on, so the two
		// meet instead of brushing past (Core::SteerInto). It takes effect from the next frame, as the game moves it on
		void Steer(float a_delta, const Core::Config& a_cfg)
		{
			const float cone = a_cfg.steerCone * kRadians;
			const float turn = a_cfg.steerTurn * kRadians * a_delta;
			for (std::size_t i = 0; i < gEntries.size(); ++i) {
				auto& a = gEntries[i];
				auto* pa = a.ghost || a.killed ? nullptr : a.ref.get();
				if (!pa || a.info.immune || !(pa->Is(RE::FormType::ProjectileMissile) || (a_cfg.lockArrows && pa->Is(RE::FormType::ProjectileArrow)))) {
					continue;
				}
				std::optional<Vec3> best;
				float               bestDistance = a_cfg.steerRange;
				for (std::size_t j = 0; j < gEntries.size(); ++j) {
					const auto& b = gEntries[j];
					// other bolts only: a ghost line has no spell left, and spray particles / held beams are not steered into
					if (j == i || b.killed || b.ghost || b.info.stream != Core::Stream::kNone || b.shooter == a.shooter) {
						continue;
					}
					if (!Core::MayInteract(ShootersOf(a, b), a_cfg.who, a_cfg.ignoreAllies, [&]() { return Hostile(a, b); })) {
						continue;
					}
					const float d = Core::Length(b.now - a.now);
					if (!(d < bestDistance)) {
						continue;
					}
					if (const auto way = Core::SteerInto(a.now, a.dir, b.now, b.dir, a_cfg.steerRange, cone, turn)) {
						best = way;
						bestDistance = d;
					}
				}
				if (!best) {
					continue;
				}
				TurnProjectile(pa, *best);
				a.dir = *best;
				if (gSteered.try_emplace(a.handle, gClock).second) {
					gStats.steered.fetch_add(1, std::memory_order_relaxed);
				}
			}
		}

		// auto lock (ClashAim.cpp): the bolts this pass sees for the first time, handed over together so a spread is turned as one; never one
		// that has already struck something, first seen as the pass woke for another projectile
		void LockNew(Vec3 a_me, const Core::Config& a_cfg)
		{
			static std::vector<Launch> launches;                                                            // main thread, kept so a launch allocates nothing
			static auto&               held = Kept::Make<std::vector<RE::NiPointer<RE::TESObjectREFR>>>();  // the projectiles and their shooters, while they are looked at
			struct LetGo
			{
				~LetGo()
				{
					launches.clear();
					held.clear();
				}
			} letGo;
			for (const auto& h : gHandles) {
				const std::uint32_t native = h.native_handle();
				if (!native || gTracks.contains(native) || gKilled.contains(native)) {
					continue;
				}
				auto  ref = h.get();
				auto* p = ref.get();
				// one out of reach is never tracked, so it would be asked about again every frame
				if (!p || p->IsDeleted() || p->IsDisabled() || !(Core::Length(V(p->GetPosition()) - a_me) <= a_cfg.maxDistance)) {
					continue;
				}
				auto& rd = p->GetProjectileRuntimeData();
				if (rd.flags.any(RE::Projectile::Flags::kDestroyed, RE::Projectile::Flags::kIsTracer) || !rd.impacts.empty()) {
					continue;
				}
				const auto* base = p->GetProjectileBase();
				auto        shooter = rd.shooter.get();
				auto*       actor = shooter ? shooter->As<RE::Actor>() : nullptr;
				if (!base || !actor) {
					continue;
				}
				const Info& info = InfoOf(p, base);
				if (info.eligible) {
					launches.push_back({ p, actor, info });
					held.push_back(std::move(ref));
					held.push_back(std::move(shooter));
				}
			}
			if (!launches.empty()) {
				LockLaunches(launches, a_cfg);
			}
		}

		// the burst a destroyed projectile shows: its own explosion when it has one that may be shown, else (StandInBursts)
		// the one its element's spells use - a Firebolt has none and used to vanish without a trace
		RE::BGSExplosion* BurstOf(RE::Projectile* a_projectile, const RE::BGSProjectile* a_base, Core::Element a_element, const Core::Config& a_cfg)
		{
			auto* own = a_projectile ? ExplosionOf(a_projectile, a_base) : nullptr;  // two bolts' lines: no projectile left
			if (own && (!a_cfg.safeExplosionsOnly || SafeExplosion(own))) {
				return own;
			}
			// a stand-in is judged as the projectile's own is: a mod's override that makes it harmful leaves only the stand-in model
			auto* standIn = a_cfg.standInBursts ? StandInBurst(a_element) : nullptr;
			return standIn && (!a_cfg.safeExplosionsOnly || SafeExplosion(standIn)) ? standIn : nullptr;
		}

		// the burst, placed where the two met - before the projectile is killed, while its cell is sure - at BurstScale.
		// With no projectile (two bolts' lines), in the player's cell
		// true when the explosion was placed
		// a_winner: who destroyed the projectile. With "Only harmless bursts" off a burst may hurt whoever stands near: it is theirs, so the
		// game credits and blames someone, as it does for the same explosion of a spell that lands
		bool BurstHere(RE::BGSExplosion* a_explosion, Vec3 a_at, float a_scale, RE::Projectile* a_projectile, RE::TESObjectREFR* a_winner)
		{
			auto*              data = RE::TESDataHandler::GetSingleton();
			RE::TESObjectREFR* place = a_projectile;
			if (!place) {
				place = RE::PlayerCharacter::GetSingleton();
			}
			auto* cell = place ? place->GetParentCell() : nullptr;
			if (!data || !cell || !Core::Finite(a_at)) {
				return false;
			}
			const auto handle = data->CreateReferenceAtLocation(a_explosion, N(a_at), a_projectile ? a_projectile->GetAngle() : RE::NiPoint3{},
				cell, place->GetWorldspace(), nullptr, nullptr, RE::ObjectRefHandle(), false, true);
			if (auto ref = handle.get()) {
				const float k = std::isfinite(a_scale) ? std::clamp(a_scale, 0.5f, 3.0f) : 1.0f;
				ref->GetReferenceRuntimeData().refScale = static_cast<std::uint16_t>(std::lround(k * 100.0f));
				if (auto* x = skyrim_cast<RE::Explosion*>(ref.get())) {  // As<> knows only the base record's form type
					auto& xd = x->GetExplosionRuntimeData();
					if (auto* winner = a_winner ? a_winner->As<RE::Actor>() : nullptr) {
						xd.actorOwner = winner->GetHandle();
						x->SetActorCause(winner->GetActorCause());
					}
					if (std::isfinite(xd.radius)) {
						xd.radius *= k;
					}
				}
				gStats.explosions.fetch_add(1, std::memory_order_relaxed);
				return true;
			}
			return false;
		}

		[[nodiscard]] float Scale(float a_scale) noexcept { return std::isfinite(a_scale) ? std::clamp(a_scale, 0.2f, 3.0f) : 1.0f; }

		// a model played where the two met, for two seconds (the clash art, or a stand-in burst's model), turned to the
		// heading given (a design's pieces that fly back to the casters follow its local Y)
		RE::BSTempEffectParticle* ModelHere(const char* a_model, Vec3 a_at, float a_scale, RE::Projectile* a_projectile, float a_heading = 0.0f)
		{
			const char*        model = a_model;
			auto*              player = RE::PlayerCharacter::GetSingleton();
			RE::TESObjectREFR* place = a_projectile ? static_cast<RE::TESObjectREFR*>(a_projectile) : player;
			auto*              cell = place ? place->GetParentCell() : nullptr;
			if (!cell && player) {
				cell = player->GetParentCell();  // a projectile just killed may have left its cell already
			}
			if (!model || !cell || !Core::Finite(a_at)) {
				return nullptr;
			}
			const RE::NiPoint3 turn{ 0.0f, 0.0f, std::isfinite(a_heading) ? a_heading : 0.0f };
			auto*              shown = RE::BSTempEffectParticle::Spawn(cell, 2.0f, model, turn, N(a_at), Scale(a_scale), 7, nullptr);
			if (shown) {
				gStats.models.fetch_add(1, std::memory_order_relaxed);
			}
			return shown;
		}

		[[nodiscard]] float HeadingOf(RE::Projectile* a_p) { return a_p ? a_p->GetAngleZ() : 0.0f; }

		// the height of the ground under a meeting, as the design's `ClashGround` node holds it (its bouncing pieces land there): what
		// really lies under it - a bridge, an upper floor, a table, the land - else (nothing within reach) the land's own height, else
		// the shooter's feet, else the 100 the designs assume
		[[nodiscard]] float GroundBelow(RE::Projectile* a_p, Vec3 a_at, float a_scale)
		{
			float feet = a_at.z - 100.0f;
			float land = 0.0f;
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (const auto floor = GroundRay::Below(player ? player->GetParentCell() : nullptr, N(a_at), player, 400.0f)) {
				feet = floor->z;
			} else if (auto* tes = RE::TES::GetSingleton(); tes && tes->GetLandHeight(N(a_at), land)) {
				feet = land;
			} else if (auto shooter = a_p ? a_p->GetProjectileRuntimeData().shooter.get() : RE::NiPointer<RE::TESObjectREFR>()) {
				feet = shooter->GetPositionZ();
			}
			return std::clamp(feet - a_at.z, -400.0f, -10.0f) / Scale(a_scale);
		}

		// A spawned design's mesh is cloned by a task of the game's, so it is finished once it is there: its blocks tinted
		// (the material copied first, as every copy of a mesh shares the loaded one) and its ground put under it.
		struct PendingArt
		{
			RE::NiPointer<RE::BSTempEffect> effect;
			std::optional<Core::Rgb>        light;
			float                           ground{ -100.0f };
			float                           scale{ 1.0f };
			bool                            casts{ false };  // it casts the clash's real light (a family's design, not a pair's extra)
			Wait                            wait{};
			bool                            surface{ false };  // a ground clash's surface answer (Core::SurfaceMatter)
			float                           dim{ 1.0f };       // the share of the clash light it casts (stepped back under a pair design)
		};
		auto& gArrivals = Kept::Make<std::vector<PendingArt>>();

		[[nodiscard]] bool Tint(RE::NiAVObject* a_root, Core::Rgb a_light, bool a_surface)
		{
			bool any = false;
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
				const auto* data = a_geometry ? &a_geometry->GetGeometryRuntimeData() : nullptr;
				auto*       raw = data ? data->shaderProperty.get() : nullptr;
				auto*       prop = raw ? netimmerse_cast<RE::BSEffectShaderProperty*>(raw) : nullptr;
				auto*       mat = prop ? static_cast<RE::BSEffectShaderMaterial*>(prop->GetMaterial()) : nullptr;
				if (!mat) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				const char*            name = a_geometry->name.c_str();
				const std::string_view block{ name ? name : "" };
				const auto             mode = Core::TintModeOf(block, mat->baseColor.red, mat->baseColor.green, mat->baseColor.blue);
				const auto*            alpha = data->alphaProperty.get();
				const bool             blended = alpha && alpha->GetAlphaBlending() && alpha->GetDestBlendMode() != RE::NiAlphaProperty::AlphaFunction::kOne;
				const bool             matter = a_surface && Core::SurfaceMatter(block, mode, blended);
				if (mode == Core::TintMode::kKeep && !matter) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				auto* fresh = static_cast<RE::BSEffectShaderMaterial*>(mat->Create());
				if (!fresh) {
					return RE::BSVisit::BSVisitControl::kContinue;
				}
				fresh->CopyMembers(mat);
				const auto c = matter ? Core::Matter(a_light, mat->baseColor.red, mat->baseColor.green, mat->baseColor.blue) : Core::Tinted(a_light, mode);
				fresh->baseColor.red = c[0];
				fresh->baseColor.green = c[1];
				fresh->baseColor.blue = c[2];
				prop->SetMaterial(fresh, true);
				if (prop->GetMaterial() != fresh) {
					fresh->~BSEffectShaderMaterial();
					RE::free(fresh);
				}
				any = true;
				return RE::BSVisit::BSVisitControl::kContinue;
			});
			return any;
		}

		void Arrive(RE::BSTempEffectParticle* a_shown, std::optional<Core::Rgb> a_light, float a_ground, float a_scale, bool a_casts,
			float a_dim = 1.0f)
		{
			if (!a_shown) {
				return;
			}
			// past the limit it is not shown at all: left as spawned it would play white, off the ground and with its light carriers on
			if (gArrivals.size() >= 64) {
				a_shown->lifetime = a_shown->age;  // ends on the game's next update of it
				return;
			}
			gArrivals.push_back({ RE::NiPointer<RE::BSTempEffect>(a_shown), a_light, a_ground, Scale(a_scale), a_casts, {}, false, a_dim });
			Wake();
		}

		// a ground clash's surface answer: as Arrive, its blocks of matter taking the surface's own color (Core::Matter)
		void ArriveSurface(RE::BSTempEffectParticle* a_shown, Core::Rgb a_color, float a_ground, float a_scale, bool a_casts)
		{
			const auto before = gArrivals.size();
			Arrive(a_shown, a_color, a_ground, a_scale, a_casts);
			if (gArrivals.size() > before) {
				gArrivals.back().surface = true;
			}
		}

		// its light's color, else its design's own: a spell with no light (an arrow) is tinted and lit all the same
		[[nodiscard]] std::optional<Core::Rgb> LightOf(const Info* a_from)
		{
			return a_from ? std::optional(a_from->light.value_or(Core::LookTint(a_from->look))) : std::nullopt;
		}

		// the light-carrier layers (named Light...) hidden: ENB and Open Shaders then make no particle lights of them
		void HideCarriers(RE::NiAVObject* a_root)
		{
			RE::BSVisit::TraverseScenegraphGeometries(a_root, [](RE::BSGeometry* a_geometry) {
				if (const char* name = a_geometry->name.c_str(); name && std::string_view(name).starts_with("Light")) {
					a_geometry->SetAppCulled(true);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// once a frame: the designs whose meshes have arrived take their spell's color, their ground and their light; one still
		// empty after two seconds is let go
		void ArtArrived(const Core::Config& a_cfg, float a_delta)
		{
			static const RE::BSFixedString ground{ "ClashGround" };
			std::erase_if(gArrivals, [&a_cfg, a_delta](PendingArt& a) {
				auto* shown = static_cast<RE::BSTempEffectParticle*>(a.effect.get());
				if (shown && shown->particleObject) {
					auto* root = shown->particleObject.get();
					if (a.light && Tint(root, *a.light, a.surface)) {
						gStats.tinted.fetch_add(1, std::memory_order_relaxed);
					}
					if (auto* node = root->GetObjectByName(ground)) {
						node->local.translate.z = a.ground;
					}
					if (!a_cfg.particleLights) {
						HideCarriers(root);
					}
					if (a.casts && a.light) {
						LightDesign(root, *a.light, a.scale, a_cfg.clashLight * a.dim);
					}
					return true;
				}
				return !shown || a.wait.Over(a_delta, Wait::kModel);
			});
		}

		// what the burst limiter counts a clash under: two single projectiles by themselves, so the second hand's meeting is drawn too; with a
		// spray in it the two casters, as a spray's many particles clash many times a second
		[[nodiscard]] std::uint64_t BurstKey(const Entry& a, const Entry& b) noexcept
		{
			const auto spray = [](const Entry& e) { return e.info.kind == Core::Kind::kStream || e.info.stream != Core::Stream::kNone; };
			return spray(a) || spray(b) ? PairKey(a.shooter, b.shooter) : PairKey(a.handle, b.handle);
		}

		// what a clash shows where a projectile went: its own (or its element's) explosion when it only shows, else its element's stand-in
		// model, and its look's design in its own color (and Burst::also's, when it looks different). Nothing when there is nothing to
		// show, the limiter held it back, or nothing could be placed (a second projectile then still tries its own)
		// allowed: the limiter let this clash burst (the pair's design may try); placed: something of it went into the world
		struct BurstResult
		{
			bool allowed{ false };
			bool placed{ false };
		};
		struct Burst
		{
			Vec3               at{};
			std::uint64_t      key{ 0 };           // what the limiter counts it under (BurstKey)
			float              size{ 1.0f };       // the designs' size by the spells' strength (Core::DesignSize); the explosion keeps its own
			float              back{ 1.0f };       // the share of size and light it keeps (StepBack: below 1 under a pair design)
			const Info*        also{ nullptr };    // the other projectile, when this burst shows its look too
			RE::TESObjectREFR* winner{ nullptr };  // who destroyed the projectile
			bool               design{ true };     // false: the explosion alone
			bool               pairArt{ false };   // the pair's own design will play (ShowPair), so there is something to show with no other art at all
			bool               allowed{ false };   // let through already (the first projectile's, which placed nothing)
		};

		BurstResult ShowBurst(RE::Projectile* a_p, const RE::BGSProjectile* a_base, const Info& a_info, const Burst& a_b, const Core::Config& a_cfg)
		{
			auto*       explosion = BurstOf(a_p, a_base, a_info.element, a_cfg);
			const char* model = !explosion && a_cfg.standInBursts ? StandInModel(a_info.element) : nullptr;
			const bool  designs = a_b.design && a_cfg.designs;
			const char* art = designs ? ClashArt(a_info.look) : nullptr;
			const char* also = designs && a_b.also && a_b.also->look != a_info.look ? ClashArt(a_b.also->look) : nullptr;
			if ((!explosion && !model && !art && !also && !a_b.pairArt) || (!a_b.allowed && !gBursts.Allow(a_b.key))) {
				return {};
			}
			bool shown = false;
			if (explosion) {
				shown = BurstHere(explosion, a_b.at, a_cfg.burstScale * a_b.back, a_p, a_b.winner) || shown;
			} else if (model) {
				shown = ModelHere(model, a_b.at, a_cfg.burstScale * a_b.back, a_p) != nullptr || shown;
			}
			const float heading = HeadingOf(a_p);
			const float scale = a_cfg.burstScale * a_b.size * a_b.back;
			const float ground = GroundBelow(a_p, a_b.at, scale);
			auto*       first = ModelHere(art, a_b.at, scale, a_p, heading);
			Arrive(first, LightOf(&a_info), ground, scale, true, a_b.back);
			// one light a clash: the second family's design is tinted but casts none
			auto* second = ModelHere(also, a_b.at, scale, a_p, heading);
			Arrive(second, LightOf(a_b.also), ground, scale, !first, a_b.back);
			return { true, shown || first || second };
		}

		// a pair's design: the same spell meeting itself may have one for its look (lightning's has no rings)
		[[nodiscard]] const char* PairArtFor(Core::Look a_look, std::string_view a_pair, bool a_same)
		{
			const char* art = a_same && !a_pair.empty() ? PairArt(std::format("{}{}", a_pair, Core::LookName(a_look))) : nullptr;
			return art ? art : PairArt(a_pair);
		}

		// the pair design two spells meet in, or null (none for their looks, or Designs off)
		[[nodiscard]] const char* PairArtOf(const Info& a, const Info& b, const Core::Config& a_cfg)
		{
			const bool same = a.spell && a.spell == b.spell;
			return a_cfg.designs ? PairArtFor(a.look, Core::PairOf(a.look, b.look, same), same) : nullptr;
		}

		// Pair Designs Lead: under a pair design the two spells' own bursts keep this share of their size and light
		constexpr float     kStepBack = 0.6f;
		[[nodiscard]] float StepBack(const Info& a, const Info& b, const Core::Config& a_cfg)
		{
			return a_cfg.pairsLead && PairArtOf(a, b, a_cfg) ? kStepBack : 1.0f;
		}

		// each noted hit plays the spell's own design small (any Heat), bigger in Surge, and the surface's answer beside it
		void PlayGround(const Core::Config& a_cfg)
		{
			{
				std::scoped_lock lock(gGroundLock);
				gGroundNow.swap(gGroundNoted);
			}
			gGroundSpent = 0;
			if (gGroundNow.empty()) {
				return;
			}
			std::erase_if(gGroundSeen, [](const auto& a_kv) { return gClock - a_kv.second > 2.0; });
			// each hit by the Surge state it landed in (GroundHit::surge): one made in Surge and drained after it ended bursts as it would have
			const auto burstOf = [&a_cfg](bool a_surge) { return a_surge ? (a_cfg.groundSurge || a_cfg.groundBursts) : a_cfg.groundBursts; };
			// nothing of the ground can play (only the Surge burst switched on, no hit made in Surge): the drained hits are let go unread
			if (!a_cfg.groundSurfaces && std::ranges::none_of(gGroundNow, [&](const GroundHit& a_h) { return burstOf(a_h.surge); })) {
				gGroundNow.clear();
				return;
			}
			// the frame's burst budget holds for ground art too (MaxExplosionsPerFrame)
			int left = a_cfg.maxExplosionsPerFrame;
			for (const auto& h : gGroundNow) {
				if (left <= 0) {
					break;
				}
				const bool  spellBurst = burstOf(h.surge);
				const float scale = a_cfg.burstScale * Core::GroundSize(h.surge && a_cfg.groundSurge);
				// a hit on someone is the spell's own hit, not the ground's
				if (const auto target = h.collidee.get(); target && target->As<RE::Actor>()) {
					continue;
				}
				if (const auto it = gGroundSeen.find(h.projectile); it != gGroundSeen.end() && gClock - it->second < 0.3) {
					continue;
				}
				// only a spell that could clash: a light thrown at a wall, a heal or an excluded spell leaves the wall alone
				const auto* spell = RE::TESForm::LookupByID<RE::MagicItem>(h.spell);
				if (!MayClash(spell) || !Plugin::Counted(spell)) {
					continue;
				}
				const Vec3  at{ h.at.x, h.at.y, h.at.z };
				const float heading = std::atan2(h.back.x, h.back.y);
				// the pieces land on what lies under the struck point: a floor indoors, a bridge, never the land far under it. With
				// nothing there they come to rest at the struck point itself
				auto*       player = RE::PlayerCharacter::GetSingleton();
				const auto  floor = GroundRay::Below(player ? player->GetParentCell() : nullptr, GroundRay::StartAt(h.at, h.back), player, 400.0f);
				const float ground = std::clamp(floor ? floor->z - at.z : 0.0f, -400.0f, -10.0f) / Scale(scale);
				const auto  look = LookOfSpell(spell);
				bool        placed = false;
				if (spellBurst) {
					auto* shown = ModelHere(ClashArt(look.look), at, scale, nullptr, heading);
					Arrive(shown, look.color, ground, scale, true);
					placed = shown != nullptr;
				}
				if (a_cfg.groundSurfaces) {
					const auto  surface = Core::SurfaceDesignOf(Core::SurfaceOf(h.material), look.look);
					const char* art = !surface.any ? nullptr : (surface.steam ? PairArtFor(look.look, "Steam", false) : ClashArt(surface.look));
					// one light a hit: the surface's answer casts one only when the spell's own burst placed nothing
					auto* shown = ModelHere(art, at, scale, nullptr, heading);
					ArriveSurface(shown, surface.color, ground, scale, !placed);
					placed = placed || shown != nullptr;
				}
				// only a hit that placed something spends the budget and starts its projectile's throttle
				if (placed) {
					gGroundSeen[h.projectile] = gClock;
					--left;
				}
			}
			gGroundSpent = a_cfg.maxExplosionsPerFrame - left;
			gGroundNow.clear();
		}

		// the pair's own design on top of both bursts (fire and frost: steam; the same spell: resonance) - only where a burst
		// was allowed, so it obeys the same limits
		// a_pFromA: a_p is a's projectile. A design is made with its first look's caster behind it, so it turns half round
		// when the projectile it rides is the second look's (a pull reaches the absorbing caster, a push leaves the pusher)
		// a_dirA: a's flight direction this frame - the heading when no projectile is left (two kept lines meeting)
		void ShowPair(const Info& a, const Info& b, const Burst& a_b, RE::Projectile* a_p, bool a_pFromA, Vec3 a_dirA, const Core::Config& a_cfg)
		{
			const bool  same = a.spell && a.spell == b.spell;
			const float scale = a_cfg.burstScale * a_b.size;
			const bool  fromA = a_p ? a_pFromA : true;
			const float base = a_p ? HeadingOf(a_p) : std::atan2(a_dirA.x, a_dirA.y);
			const bool  first = Core::PairFromFirst(a.look, b.look) == fromA;
			const float heading = (std::isfinite(base) ? base : 0.0f) + (first ? 0.0f : std::numbers::pi_v<float>);
			if (const char* art = PairArtOf(a, b, a_cfg)) {
				if (auto* shown = ModelHere(art, a_b.at, scale, a_p, heading)) {
					gStats.pairs.fetch_add(1, std::memory_order_relaxed);
					Arrive(shown, same ? LightOf(&a) : std::nullopt, GroundBelow(a_p, a_b.at, scale), scale, false);
				}
			}
		}

		// one of this frame's projectiles killed: remembered (never touched again) and counted
		template <class Count>
		void KillEntry(Entry& a_e, Count& a_count)
		{
			a_e.ref->Kill();
			a_e.killed = true;
			gKilled.insert_or_assign(a_e.handle, gClock);
			a_count.fetch_add(1, std::memory_order_relaxed);
		}

		// one projectile of a clash as the rules left it: destroyed (and burst, unless the other's burst carried both looks) or flying on with
		// what strength is left it
		struct Fate
		{
			bool  kill{ false };
			bool  quiet{ false };  // the other's burst showed both looks and took this clash's turn with the limiter: nothing of its own
			float before{ 0.0f }, after{ 0.0f };
		};

		BurstResult Settle(Entry& a_e, const Fate& a_fate, const Burst& a_burst, const Core::Config& a_cfg)
		{
			auto* p = a_e.ref.get();
			if (a_e.ghost || !p) {
				return {};  // a bolt's line kept after its projectile went: immune, nothing to change
			}
			if (a_fate.kill) {
				const auto burst = !a_fate.quiet && a_cfg.explosions ? ShowBurst(p, a_e.base, a_e.info, a_burst, a_cfg) : BurstResult{};
				KillEntry(a_e, gStats.destroyed);
				return burst;
			}
			if (a_fate.after < a_fate.before) {
				a_e.track->strength = a_fate.after;
				gStats.weakened.fetch_add(1, std::memory_order_relaxed);
				if (a_cfg.weakenDamage && a_fate.before > 0.0f) {
					// what it does when it lands: a spell's scales with its power, an arrow's with its damage. Never an
					// arrow's power: with no spell, power is its speed (Projectile::GetPowerSpeedMult).
					const float k = Core::DamageScale(a_fate.before, a_fate.after);
					auto&       rd = p->GetProjectileRuntimeData();
					if (a_e.info.kind == Core::Kind::kArrow) {
						if (std::isfinite(rd.weaponDamage)) {
							rd.weaponDamage *= k;
						}
					} else if (rd.spell && std::isfinite(rd.power)) {
						rd.power *= k;
					}
				}
			}
			return {};
		}

		void Reward(const Entry& a_mine, const Entry& a_theirs, bool a_theirsKilled, const Core::Config& a_cfg)
		{
			if (!a_mine.player || a_theirs.player || !a_theirsKilled) {
				return;
			}
			gStats.yours.fetch_add(1, std::memory_order_relaxed);
			// a staff and a scroll teach nothing in the game, so nothing here
			const bool teaches = !a_mine.info.staff && !a_mine.info.scroll && a_mine.info.skill != RE::ActorValue::kNone;
			if (a_cfg.skillXP > 0.0f && teaches && gXP.Allow(0)) {
				if (auto* player = RE::PlayerCharacter::GetSingleton()) {
					player->AddSkillExperience(a_mine.info.skill, a_cfg.skillXP);
				}
			}
		}

		void Tell(const Entry& a, const Entry& b, const Core::Outcome& a_o, Vec3 a_at, std::uint64_t a_pair, const Core::Config& a_cfg)
		{
			CrossfireAPI::Clash msg;
			msg.x = a_at.x;
			msg.y = a_at.y;
			msg.z = a_at.z;
			msg.elementA = static_cast<std::uint8_t>(a.info.element);
			msg.elementB = static_cast<std::uint8_t>(b.info.element);
			msg.flags = static_cast<std::uint8_t>((a_o.killA ? CrossfireAPI::kDestroyedA : 0) | (a_o.killB ? CrossfireAPI::kDestroyedB : 0) |
												  (!a_o.killA && a_o.strengthA < a.track->strength ? CrossfireAPI::kWeakenedA : 0) |
												  (!a_o.killB && a_o.strengthB < b.track->strength ? CrossfireAPI::kWeakenedB : 0));
			msg.shooterA = a.shooterRef ? a.shooterRef->GetFormID() : 0;
			msg.shooterB = b.shooterRef ? b.shooterRef->GetFormID() : 0;
			msg.projectileA = a.base->GetFormID();
			msg.projectileB = b.base->GetFormID();
			if (auto* messaging = SKSE::GetMessagingInterface()) {
				messaging->Dispatch(CrossfireAPI::kClash, &msg, sizeof(msg), nullptr);
			}
			if (a_cfg.modEvents && gEvents.Allow(a_pair)) {
				if (auto* source = SKSE::GetModCallbackEventSource()) {
					// strArg "Fire,Frost"; numArg: 1 the first was destroyed, 2 the second, 3 both; sender: the first's shooter
					SKSE::ModCallbackEvent event{ "Crossfire_Clash",
						std::format("{},{}", Core::ElementName(a.info.element), Core::ElementName(b.info.element)),
						static_cast<float>((a_o.killA ? 1 : 0) + (a_o.killB ? 2 : 0)), a.shooterRef.get() };
					source->SendEvent(&event);
				}
			}
		}
	}

	namespace
	{
		std::atomic<std::uint32_t> gGames{ 0 };  // counts the games left (Reset): work asked for in one is not done in the next
	}

	Stats& Counters() { return gStats; }

	void Reset()
	{
		gGames.fetch_add(1, std::memory_order_relaxed);
		gTracks.clear();
		gKilled.clear();
		gSteered.clear();
		gHostile.clear();
		gSettled.clear();
		gLinger.clear();
		gHandles.clear();
		gEntries.clear();
		gBodies.clear();
		gContacts.clear();
		gStreams.clear();
		// one still waiting for its mesh would stand uncolored for its whole life: it ends with the pass that would have finished it
		for (const auto& a : gArrivals) {
			if (a.effect) {
				a.effect->lifetime = a.effect->age;
			}
		}
		gArrivals.clear();
		ClearLights();
		ClearInfo();              // keyed by form addresses: a spell or enchantment made in play is freed with its game
		Struggles::Reset(false);  // the handles it holds belong to the world that went away
		gBursts = {};
		gXP = {};
		gEvents = {};
		gStats.tracked.store(0, std::memory_order_relaxed);
		// a ground hit noted in the world going away is not played in the next one
		{
			std::scoped_lock lock(gGroundLock);
			gGroundNoted.clear();
		}
		gGroundSeen.clear();
	}

	void Wake() noexcept { Plugin::gArmed.fetch_or(Plugin::kClashesWoken, std::memory_order_relaxed); }

	namespace
	{
		std::mutex                         gNextLock;
		std::vector<std::function<void()>> gNext;  // gNextLock
	}

	void NextPass(std::function<void()> a_work)
	{
		{
			std::scoped_lock lock(gNextLock);
			gNext.push_back(std::move(a_work));
		}
		Wake();
	}

	void NoteGroundHit(RE::Projectile* a_projectile, const RE::Projectile::ImpactData* a_impact)
	{
		// null: the game added no impact; the player's spells only (the handle as the pass last read it: a load
		// is always followed by a cast, which wakes the pass, before a projectile of the player's lands)
		if (!a_projectile || !a_impact) {
			return;
		}
		const auto& rd = a_projectile->GetProjectileRuntimeData();
		const auto  me = gPlayerNative.load(std::memory_order_relaxed);
		if (!rd.spell || !me || rd.shooter.native_handle() != me) {
			return;
		}
		GroundHit hit{ rd.spell->GetFormID(), a_impact->desiredTargetLoc, a_impact->negativeVelocity, a_impact->collidee,
			a_impact->material ? static_cast<std::uint32_t>(a_impact->material->materialID) : 0u, reinterpret_cast<std::uintptr_t>(a_projectile),
			Plugin::PlayerView().state == Heat::Meter::State::kSurge };
		{
			std::scoped_lock lock(gGroundLock);
			if (gGroundNoted.size() >= 32) {
				return;
			}
			gGroundNoted.push_back(hit);
		}
		Wake();
	}
	bool          Awake() noexcept { return (Plugin::gArmed.load(std::memory_order_relaxed) & (Plugin::kClashesWoken | Plugin::kClashesRunning)) != 0; }
	std::uint32_t PassFrames() noexcept { return gPassFrames.load(std::memory_order_relaxed); }

	namespace
	{
		// what a frame's judging stands on: where the player is and how long the frame was
		struct Scene
		{
			const Core::Config&      cfg;
			float                    delta{ 0.0f };
			RE::PlayerCharacter*     player{ nullptr };
			const RE::TESObjectCELL* cell{ nullptr };
			const RE::TESWorldSpace* world{ nullptr };
			Vec3                     me;
			std::uint32_t            handle{ 0 };
			[[nodiscard]] bool       Holds(const RE::Projectile* a_p) const
			{
				const auto* at = a_p->GetParentCell();
				return at && (cell->IsInteriorCell() ? at == cell : a_p->GetWorldspace() == world);
			}
		};

		// one projectile between two frames
		struct Flight
		{
			RE::Projectile*          projectile{ nullptr };
			const RE::BGSProjectile* base{ nullptr };
			const Info&              info;
			Vec3                     from, now;
		};

		// the body of a projectile this frame: where it was, where it is, how wide, and dir, the way it goes. False when it has none: it has
		// hit something, lies still, or its record makes no sense
		[[nodiscard]] bool ShapeOf(const Flight& a_f, const Scene& a_s, Core::Body& b, Vec3& dir)
		{
			const auto& [p, base, info, from, now] = a_f;
			const auto& cfg = a_s.cfg;
			auto&       rd = p->GetProjectileRuntimeData();
			switch (info.shape) {
			case Core::Shape::kSphere:
				{
					if (info.kind == Core::Kind::kStream) {
						// a held spray (Flames, Frostbite, a breath) is ONE long-lived projectile that sits at the caster's hand
						// and turns with the aim (one Flames projectile lives as long as it is held and moves only as its caster
						// did). As a ball at the hand it met nothing: two casters' streams never touched, so no
						// struggle ever began, and "has hit something" or "is not moving" (the tests below, right for a missile)
						// dropped it exactly while it was burning its target. Its body is the stream itself: from the hand
						// along its aim for its reach, ending where it hits, like a held beam.
						const auto angle = p->GetAngle();
						b.shape = Core::Shape::kBeam;
						b.immune = true;  // an arrow crossing it does not put the spell out
						b.from = now;
						b.to = now + Core::DirectionFromAngles(angle.x, angle.z) * BeamLength(rd, base, now);
						b.radius = Core::Radius(base->data.collisionRadius, cfg);
						dir = Unit(b.to - b.from);
						break;
					}
					// one that has already hit something, or lies still (an arrow stuck in a wall, a lobbed spell resting
					// on the ground), is done flying. Not moving is the test that cannot be wrong; the impact list is only
					// a quicker answer for one that hit this frame. (A missile's very first frame, before it has moved,
					// is skipped too: it is looked at from the next.)
					if (!info.cone && (!rd.impacts.empty() || Core::LiesStill(Core::Length(now - from), a_s.delta))) {
						return false;
					}
					b.from = from;
					b.to = now;
					dir = Core::Length(now - from) > 1e-3f ? Unit(now - from) : Unit(V(rd.linearVelocity));
					if (!Core::Finite(dir) || Core::Length(dir) < 0.5f) {
						dir = Unit(V(rd.velocity));
					}
					if (info.cone) {
						const auto& cone = static_cast<RE::ConeProjectile*>(p)->GetConeRuntimeData();
						b.radius = Core::Radius(Core::ConeRadius(cone.initialCollisionSphereRadius, Core::Length(now - V(cone.origin)), cone.coneAngleTangent), cfg, true);
					} else {
						b.radius = Core::Radius(base->data.collisionRadius, cfg);
						if (info.kind != Core::Kind::kArrow || cfg.lockArrows) {
							b.reach = Core::kHeadOnReach * std::clamp(cfg.headOnCatch, 0.0f, 300.0f) / 100.0f;
						}
					}
					break;
				}
			case Core::Shape::kBeam:
				{
					const auto angle = p->GetAngle();
					b.from = now;
					b.to = now + Core::DirectionFromAngles(angle.x, angle.z) * BeamLength(rd, base, now);
					b.radius = Core::Radius(base->data.collisionRadius, cfg);
					dir = Unit(b.to - b.from);
					break;
				}
			case Core::Shape::kBarrier:
				{
					const float width = static_cast<RE::BarrierProjectile*>(p)->GetBarrierRuntimeData().width;
					const float heading = p->GetAngleZ();
					if (!(std::isfinite(width) && width > 1.0f) || !std::isfinite(heading)) {
						return false;
					}
					b.from = b.to = now;
					b.across = Core::BarrierAcross(heading);
					b.halfWidth = 0.5f * width;
					b.height = cfg.barrierHeight;
					b.radius = std::min(Core::Radius(base->data.collisionRadius, cfg), 64.0f);
					break;
				}
			}
			return Core::Valid(b);
		}

		void LogLaunch(const RE::BGSProjectile* a_base, const Info& a_info, const RE::Projectile::PROJECTILE_RUNTIME_DATA& a_rd, RE::TESObjectREFR* a_shooter)
		{
			const char* who = a_shooter ? a_shooter->GetDisplayFullName() : nullptr;
			const char* spell = a_rd.spell ? a_rd.spell->GetName() : nullptr;
			SKSE::log::info("launched: {:08X} {} by {:08X} {} with {:08X} {}; design {}", a_base->GetFormID(), Core::ElementName(a_info.element),
				a_shooter ? a_shooter->GetFormID() : 0, who ? who : "", a_rd.spell ? a_rd.spell->GetFormID() : 0, spell ? spell : "",
				Core::LookName(a_info.look));
		}

		// every projectile in reach as an entry and a body, this frame's own. True when one still flies out of reach: it keeps the pass awake, as
		// it gets no second Load3D to wake it when it flies into range
		[[nodiscard]] bool Collect(const Scene& a_s)
		{
			const auto& cfg = a_s.cfg;
			bool        farAway = false;
			for (const auto& h : gHandles) {
				const std::uint32_t native = h.native_handle();
				if (!native || gKilled.contains(native)) {
					continue;
				}
				auto  ref = h.get();
				auto* p = ref.get();
				if (!p || p->IsDeleted() || p->IsDisabled()) {
					continue;
				}
				auto& rd = p->GetProjectileRuntimeData();
				if (rd.flags.any(RE::Projectile::Flags::kDestroyed, RE::Projectile::Flags::kIsTracer)) {
					continue;
				}
				if (!a_s.Holds(p)) {
					continue;
				}
				const Vec3 now = V(p->GetPosition());
				const Vec3 off = now - a_s.me;
				if (!Core::Finite(now) || Core::Dot(off, off) > cfg.maxDistance * cfg.maxDistance) {
					// only one still flying, or a held stream or beam its caster can carry into reach without a new projectile: an arrow
					// lodged in a wall far off must never keep the pass running
					const auto& v = rd.linearVelocity;
					const auto  type = p->GetFormType();
					const bool  held = type == RE::FormType::ProjectileFlame || type == RE::FormType::ProjectileBeam;
					farAway = farAway || (Core::Finite(now) && (held || v.x * v.x + v.y * v.y + v.z * v.z > 1.0f));
					continue;
				}
				const auto* base = p->GetProjectileBase();
				if (!base) {
					continue;
				}
				const Info& info = InfoOf(p, base);
				if (!info.eligible) {
					continue;
				}

				auto       shooterRef = rd.shooter.get();
				auto*      actor = shooterRef ? shooterRef->As<RE::Actor>() : nullptr;
				const bool lockable = cfg.struggle.enabled && actor && Core::StreamOn(info.stream, cfg.struggle);
				if (lockable && Struggles::Reeling(rd.shooter.native_handle())) {
					// it was overwhelmed a moment ago: whatever it streams now fizzles, and the winner's pours over it
					p->Kill();
					gKilled.insert_or_assign(native, gClock);
					gStats.cut.fetch_add(1, std::memory_order_relaxed);
					continue;
				}

				auto [it, fresh] = gTracks.try_emplace(native);
				Track&     track = it->second;
				const bool continuous = !fresh && track.frame + 1 == gFrame;
				if (fresh) {
					track.strength = StrengthOf(info, rd, cfg.tuning);
					track.friendly = actor && !actor->IsHostileToActor(a_s.player);
					if (cfg.debugLog) {
						LogLaunch(base, info, rd, shooterRef.get());
					}
				}
				const Vec3 from = continuous ? track.last : Core::Backtrack(now, V(rd.linearVelocity), V(rd.velocity), a_s.delta, rd.distanceMoved);
				track.last = now;
				track.frame = gFrame;

				Core::Body b;
				b.id = native;
				b.shape = info.shape;
				b.element = info.element;
				b.immune = info.immune;
				b.strength = track.strength;
				b.lockable = lockable;
				b.bolt = cfg.boltsMeet && OneShotBolt(info);  // without it FindContacts never offers two bolts (both immune)
				Vec3 dir;
				if (!ShapeOf({ p, base, info, from, now }, a_s, b, dir)) {
					continue;
				}

				Entry e;
				e.shooterRef = std::move(shooterRef);
				e.shooter = rd.shooter.native_handle();
				e.actor = actor;
				e.lockable = lockable;
				e.dir = Core::Finite(dir) ? dir : Vec3{};
				e.radius = b.radius;
				e.length = Core::Length(b.to - b.from);
				e.player = e.shooter != 0 && e.shooter == a_s.handle;
				e.ref = std::move(ref);
				e.base = base;
				e.info = info;
				e.info.immune = b.immune;  // a held stream is immune here, whatever its record's kind says
				e.track = &track;
				e.now = now;
				e.handle = native;
				b.shooter = e.shooter;
				gEntries.push_back(std::move(e));
				gBodies.push_back(b);
				gFlying = true;
			}
			return farAway;
		}

		// the bolts: remember each live one's line; a line whose projectile has gone clashes on until BoltLinger runs out
		void KeepLines(const Core::Config& a_cfg)
		{
			for (auto& [h, l] : gLinger) {
				l.seen = false;
			}
			if (a_cfg.boltLinger > 0.0f) {
				for (std::size_t i = 0; i < gEntries.size(); ++i) {
					const auto& e = gEntries[i];
					if (!OneShotBolt(e.info)) {
						continue;
					}
					auto& l = gLinger[e.handle];
					l.body = gBodies[i];
					l.entry = e;
					l.entry.ref.reset();
					l.entry.ghost = true;
					l.track = *e.track;
					l.until = gClock + static_cast<double>(a_cfg.boltLinger);
					l.seen = true;
				}
			}
			std::erase_if(gLinger, [](const auto& a_kv) { return !a_kv.second.seen && a_kv.second.until < gClock; });
			for (auto& [h, l] : gLinger) {
				if (l.seen || gKilled.contains(h)) {
					continue;
				}
				Entry e = l.entry;
				e.track = &l.track;
				gEntries.push_back(std::move(e));
				gBodies.push_back(l.body);
			}
		}

		// every lockable stream of this frame, for the struggles
		void ListStreams()
		{
			gStreams.clear();
			for (std::size_t i = 0; i < gEntries.size(); ++i) {
				auto& e = gEntries[i];
				if (!e.lockable) {
					continue;
				}
				auto*     p = e.ref.get();
				auto&     rd = p->GetProjectileRuntimeData();
				StreamRef s;
				s.entry = i;
				s.projectile = p;
				s.handle = RE::ProjectileHandle(p);
				s.native = e.handle;
				s.shooter = e.shooter;
				s.shooterHandle = rd.shooter;
				s.actor = e.actor;
				s.player = e.player;
				s.info = &e.info;
				s.base = e.base;
				s.now = e.now;
				s.dir = e.dir;
				s.radius = e.radius;
				s.length = e.length;
				s.power = std::isfinite(rd.power) && rd.power > 0.0f ? rd.power : 1.0f;
				s.source = rd.castingSource;
				e.stream = gStreams.size();
				gStreams.push_back(s);
			}
		}

		void LogPass()
		{
			SKSE::log::info("pass: {} projectile(s) in range ({} lockable stream(s)), {} handle(s) in the manager", gEntries.size(),
				gStreams.size(), gHandles.size());
			for (const auto& st : gStreams) {
				SKSE::log::info("  stream: {}{:08X} from ({:.0f}, {:.0f}, {:.0f}) aim ({:.2f}, {:.2f}, {:.2f}) length {:.0f} radius {:.0f}",
					st.player ? "the player's " : "", st.base ? st.base->GetFormID() : 0, st.now.x, st.now.y, st.now.z, st.dir.x, st.dir.y, st.dir.z, st.length,
					st.radius);
			}
		}

		// two bolts crossing: both are immune beams, which never clash by the table - they burst between them and both go (a line kept after its
		// projectile went only bursts)
		void MeetBolts(Entry& a, Entry& b, const Core::Touch& a_touch, const Core::Config& a_cfg)
		{
			gStats.clashes.fetch_add(1, std::memory_order_relaxed);
			gSettled.insert(PairKey(a.handle, b.handle));
			const auto    pair = PairKey(a.shooter, b.shooter);
			Core::Outcome o{ true, !a.ghost, !b.ghost, a.track->strength, b.track->strength };
			const float   size = a_cfg.designsBySize ? Core::DesignSize((std::max)(a.track->strength, b.track->strength)) : 1.0f;
			if (a_cfg.debugLog) {
				SKSE::log::info("bolts meet: {:08X}{}{} vs {:08X}{}{} at ({:.0f}, {:.0f}, {:.0f}), design x{:.2f}", a.base->GetFormID(),
					a.player ? " (the player's)" : "", a.ghost ? " (line)" : "", b.base->GetFormID(), b.player ? " (the player's)" : "",
					b.ghost ? " (line)" : "", a_touch.point.x, a_touch.point.y, a_touch.point.z, size);
			}
			Tell(a, b, o, a_touch.point, pair, a_cfg);
			ClashEvent(Core::ElementName(a.info.element), Core::ElementName(b.info.element), !a.ghost, !b.ghost, a.player || b.player);
			if (a_cfg.explosions) {
				// the burst is the live projectile's own; the other's look rides with it
				const Entry* live = !a.ghost && a.ref ? &a : (!b.ghost && b.ref ? &b : nullptr);
				const Entry& shown = live ? *live : a;
				const Entry& other = &shown == &a ? b : a;
				const Burst  burst{ .at = a_touch.point, .key = BurstKey(a, b), .size = size, .back = StepBack(a.info, b.info, a_cfg), .also = &other.info, .winner = other.shooterRef.get(), .pairArt = PairArtOf(a.info, b.info, a_cfg) != nullptr };
				if (ShowBurst(live ? live->ref.get() : nullptr, shown.base, shown.info, burst, a_cfg).allowed) {
					ShowPair(a.info, b.info, burst, live ? live->ref.get() : nullptr, live == &a, a.dir, a_cfg);
				}
			}
			for (Entry* x : { &a, &b }) {
				if (!x->ghost && x->ref) {
					KillEntry(*x, gStats.destroyed);
				}
			}
			// each bolt destroyed the other, as in any clash (a line kept after its bolt went has nothing left to destroy)
			Reward(a, b, o.killB, a_cfg);
			Reward(b, a, o.killA, a_cfg);
		}

		// one touch settled by the table: who goes, who flies on weaker, and what is seen of it
		void Clash(Entry& a, Entry& b, const Core::Touch& a_touch, const Core::Config& a_cfg)
		{
			const float sa = a.track->strength, sb = b.track->strength;
			const auto  o = Core::Resolve(a_cfg.reactions, a_cfg.overpowerRatio, a_cfg.weakenSurvivor, { a.info.element, sa, a.info.immune }, { b.info.element, sb, b.info.immune });
			if (!o.happened) {
				return;
			}
			gStats.clashes.fetch_add(1, std::memory_order_relaxed);
			gSettled.insert(PairKey(a.handle, b.handle));
			ClashEvent(Core::ElementName(a.info.element), Core::ElementName(b.info.element), o.killA, o.killB, a.player || b.player);
			const auto  pair = PairKey(a.shooter, b.shooter);
			const float size = a_cfg.designsBySize ? Core::DesignSize((std::max)(sa, sb)) : 1.0f;
			if (a_cfg.debugLog) {
				SKSE::log::info("clash: {:08X} {} {:.0f} by {:08X}{} vs {:08X} {} {:.0f} by {:08X}{} at ({:.0f}, {:.0f}, {:.0f}), t {:.2f}: {} / {}, design x{:.2f}",
					a.base->GetFormID(), Core::ElementName(a.info.element), sa, a.shooterRef ? a.shooterRef->GetFormID() : 0,
					a.player ? " (the player's)" : "", b.base->GetFormID(), Core::ElementName(b.info.element), sb,
					b.shooterRef ? b.shooterRef->GetFormID() : 0, b.player ? " (the player's)" : "", a_touch.point.x, a_touch.point.y, a_touch.point.z,
					a_touch.t, o.killA ? "destroyed" : (o.strengthA < sa ? std::format("left {:.0f}", o.strengthA) : "untouched"),
					o.killB ? "destroyed" : (o.strengthB < sb ? std::format("left {:.0f}", o.strengthB) : "untouched"), size);
			}
			Tell(a, b, o, a_touch.point, pair, a_cfg);  // before Settle: it reads the strengths as they were
			RE::Projectile* at = !a.ghost && a.ref ? a.ref.get() : (!b.ghost && b.ref ? b.ref.get() : nullptr);
			// both destroyed: the first burst carries both designs - the burst limiter would hold the second back
			const Burst both{ .at = a_touch.point, .key = BurstKey(a, b), .size = size, .back = StepBack(a.info, b.info, a_cfg), .pairArt = PairArtOf(a.info, b.info, a_cfg) != nullptr };
			Burst       ofA = both, ofB = both;
			ofA.also = o.killB ? &b.info : nullptr;
			ofA.winner = b.shooterRef.get();
			const auto burstA = Settle(a, { .kill = o.killA, .before = sa, .after = o.strengthA }, ofA, a_cfg);
			const bool bothDie = o.killA && o.killB;
			ofB.also = o.killA ? &a.info : nullptr;
			ofB.winner = a.shooterRef.get();
			ofB.allowed = bothDie && burstA.allowed && !burstA.placed;
			const auto burstB = Settle(b, { .kill = o.killB, .quiet = bothDie && burstA.placed, .before = sb, .after = o.strengthB }, ofB, a_cfg);
			if (burstA.allowed || burstB.allowed) {
				ShowPair(a.info, b.info, both, at, !a.ghost && a.ref, a.dir, a_cfg);
			}
			Reward(a, b, o.killB, a_cfg);
			Reward(b, a, o.killA, a_cfg);
		}

		// two of this frame's entries may act on each other: neither gone, not a locked pair (it meets at its front), and enemies as the settings say
		[[nodiscard]] bool MayMeet(std::size_t i, std::size_t j, const Core::Config& a_cfg)
		{
			const Entry& a = gEntries[i];
			const Entry& b = gEntries[j];
			if (a.killed || b.killed || (a.lockable && b.lockable && Struggles::Holds(a.shooter, b.shooter))) {
				return false;
			}
			return Core::MayInteract(ShootersOf(a, b), a_cfg.who, a_cfg.ignoreAllies, [&]() { return Hostile(a, b); });
		}

		void JudgeContacts(const Core::Config& a_cfg)
		{
			gContacts.clear();
			if (gEntries.size() < 2) {
				return;
			}
			const auto  may = [&](std::size_t i, std::size_t j) { return MayMeet(i, j, a_cfg); };
			const float headOnCos = std::cos(std::clamp(a_cfg.headOnCone, 0.0f, 60.0f) * kRadians);
			Core::FindContacts(gBodies, may, static_cast<std::size_t>(a_cfg.maxContactsPerFrame), gContacts, headOnCos);
			if (a_cfg.debugLog && !gContacts.empty() && gFrame % 30 == 0) {
				SKSE::log::info("pass: {} touch(es) this frame among {} projectile(s)", gContacts.size(), gEntries.size());
			}
			for (const auto& c : gContacts) {
				Entry& a = gEntries[c.a];
				Entry& b = gEntries[c.b];
				if (a.killed || b.killed || gSettled.contains(PairKey(a.handle, b.handle))) {
					continue;  // it went earlier in this frame, or these two have met before
				}
				if (a.lockable && b.lockable && a.shooter != b.shooter && Struggles::TryBegin(gStreams[a.stream], gStreams[b.stream], c.touch.point, a_cfg)) {
					continue;  // they locked (or already are): the struggle settles it, not a clash
				}
				if (a_cfg.boltsMeet && OneShotBolt(a.info) && OneShotBolt(b.info)) {
					MeetBolts(a, b, c.touch, a_cfg);
				} else {
					Clash(a, b, c.touch, a_cfg);
				}
			}
		}

		// what was not seen this frame is forgotten, and every projectile let go of
		void Forget()
		{
			std::erase_if(gTracks, [](const auto& a_kv) { return a_kv.second.frame != gFrame; });
			for (const auto& e : gEntries) {
				if (e.killed) {
					gTracks.erase(e.handle);
				}
			}
			std::erase_if(gSettled, [](std::uint64_t a_pair) {
				const auto known = [](std::uint32_t h) { return gTracks.contains(h) || gLinger.contains(h); };
				return !known(static_cast<std::uint32_t>(a_pair >> 32)) || !known(static_cast<std::uint32_t>(a_pair));
			});
			gEntries.clear();
			gStreams.clear();
			gHandles.clear();
		}

		// what was handed to the pass from elsewhere (NextPass) runs once, in its order
		void RunHanded()
		{
			std::vector<std::function<void()>> handed;
			{
				std::scoped_lock lock(gNextLock);
				handed.swap(gNext);
			}
			for (const auto& work : handed) {
				work();
			}
		}

		// whichever way a pass ends: back to sleep once nothing has flown for a moment, and no lock, art or light is left
		struct ToRest
		{
			float dt{ 0.0f };
			~ToRest()
			{
				if (gFlying || !gLinger.empty() || Struggles::Active() || !gArrivals.empty()) {
					gQuietFor = 0.0f;
					gLightsOnly = false;
					return;
				}
				gQuietFor += dt;
				if (gQuietFor >= std::max(kQuietSeconds, Live().explosionCooldown)) {
					// a light still fading needs only its own look each frame, never the clash judging
					if (LightsLit() != 0) {
						gLightsOnly = true;
						return;
					}
					gQuietFor = 0.0f;
					gLightsOnly = false;
					gSkipped = true;
					Plugin::gArmed.fetch_and(~std::uint32_t{ Plugin::kClashesRunning }, std::memory_order_relaxed);
				}
			}
		};

		// one frame of flight and meeting, from the handles to the last clash
		void Judge(const Scene& a_s)
		{
			const auto& cfg = a_s.cfg;
			Gather();
			gEntries.clear();
			gBodies.clear();
			gHostile.clear();
			std::erase_if(gKilled, [](const auto& a_kv) { return gClock - a_kv.second > 2.0; });
			std::erase_if(gSteered, [](const auto& a_kv) { return gClock - a_kv.second > 30.0; });  // longer than a bolt flies
			// no projectile anywhere, no bolt's line kept and no lock held: nothing to judge
			if (gHandles.empty() && gLinger.empty() && !Struggles::Active()) {
				gTracks.clear();
				gSettled.clear();
				gStats.tracked.store(0, std::memory_order_relaxed);
				return;
			}
			if (cfg.lockYours || cfg.lockOthers) {
				LockNew(a_s.me, cfg);  // before the way each bolt came is worked out
			}
			const bool farAway = Collect(a_s);
			// nothing here that could meet: the pass rests after its quiet second, and the next projectile's arrival (Load3D) or a fight
			// breaking out (main.cpp) wakes it again. A bolt's line kept, a lock and art on its way keep it awake by themselves (ToRest)
			if (!Core::AnyMayMeet(gBodies, [&cfg](std::size_t i, std::size_t j) {
					return Core::MayInteract(ShootersOf(gEntries[i], gEntries[j]), cfg.who, cfg.ignoreAllies, [&]() { return Hostile(gEntries[i], gEntries[j]); });
				})) {
				gFlying = farAway;
			}
			KeepLines(cfg);
			gStats.tracked.store(static_cast<std::uint32_t>(gEntries.size()), std::memory_order_relaxed);
			if (cfg.steer) {
				Steer(a_s.delta, cfg);
			}

			gBursts.BeginFrame(gClock, cfg.maxExplosionsPerFrame, cfg.explosionCooldown);
			gBursts.Spend(std::exchange(gGroundSpent, 0));  // one budget a frame: the ground art placed earlier this frame
			gXP.BeginFrame(gClock, 1, 0.5f);
			gEvents.BeginFrame(gClock, 8, 0.25f);

			ListStreams();
			Struggles::Frame(gStreams, cfg, a_s.delta, gFrame);  // one step of each lock; it may snuff particles past a front
			if (cfg.debugLog && gFrame % 300 == 0 && !gEntries.empty()) {
				LogPass();
			}
			JudgeContacts(cfg);
			Forget();
		}
	}

	void Update(float a_delta)
	{
		// before anything is read: a wake from here on runs the pass again next frame
		Plugin::gArmed.fetch_or(Plugin::kClashesRunning, std::memory_order_relaxed);
		// a wake starts the quiet time again: what woke the pass may not be in the manager's lists yet
		if ((Plugin::gArmed.fetch_and(~std::uint32_t{ Plugin::kClashesWoken }, std::memory_order_relaxed) & Plugin::kClashesWoken) != 0) {
			gQuietFor = 0.0f;
			gLightsOnly = false;
			RunHanded();
		}
		gPassFrames.fetch_add(1, std::memory_order_relaxed);
		gFlying = false;
		const ToRest toRest{ std::isfinite(a_delta) ? std::clamp(a_delta, 0.0f, kLongestFrame) : 0.0f };
		NotePassRan();
		const auto& cfg = Live();
		UpdateLights(std::isfinite(a_delta) ? a_delta : 0.0f);
		// before the switch: the hand effects are tinted with the clashes off too, and an arrival never keeps the pass awake for good
		DropGone();
		ArtArrived(cfg, a_delta);
		if (gLightsOnly) {
			gSkipped = true;
			return;
		}
		if (!cfg.enabled || !ModOn()) {
			if (!gTracks.empty() || Struggles::Active()) {
				Struggles::Reset(true);  // held beams get their range back first, while their handles still mean something
				Reset();                 // off: whatever we remembered is stale when it is switched on again
			}
			// a ground hit noted just before the switch went off is never played when it comes back on, nor a bolt line kept
			gLinger.clear();
			std::scoped_lock lock(gGroundLock);
			gGroundNoted.clear();
			return;
		}
		PlayGround(cfg);
		if (!std::isfinite(a_delta) || a_delta <= 0.0f) {
			gFlying = true;  // not a sign of rest: whatever flew still flies when time runs again
			return;          // time stood still this frame: nothing moved, so nothing is judged
		}
		a_delta = std::min(a_delta, kLongestFrame);
		if (std::exchange(gSkipped, false)) {
			++gFrame;  // the frames skipped: the first judging after them backtracks every projectile
		}
		++gFrame;
		gClock += static_cast<double>(a_delta);

		auto* player = RE::PlayerCharacter::GetSingleton();
		auto* myCell = player ? player->GetParentCell() : nullptr;
		if (!myCell) {
			return;
		}
		const auto handle = player->GetHandle().native_handle();
		// the impact hooks' filter for the ground clash reads it from any thread (NoteGroundHit)
		gPlayerNative.store(handle, std::memory_order_relaxed);
		Judge({ cfg, a_delta, player, myCell, player->GetWorldspace(), V(player->GetPosition()), handle });
	}

	void Snuff(std::size_t a_entry)
	{
		if (a_entry >= gEntries.size()) {
			return;
		}
		auto& e = gEntries[a_entry];
		if (e.killed || e.ghost || !e.ref) {
			return;
		}
		KillEntry(e, gStats.cut);
	}

	void BurstLock(std::size_t a_first, std::size_t a_second, Core::Vec3 a_at, std::uint64_t a_pair, const Core::Config& a_cfg, bool a_design)
	{
		const auto live = [](std::size_t a_i) { return a_i < gEntries.size() && gEntries[a_i].ref ? &gEntries[a_i] : nullptr; };
		auto*      a = live(a_first);
		auto*      b = live(a_second);
		if (!a_cfg.explosions || (!a && !b)) {
			return;
		}
		const auto strength = [&a_cfg](const Entry* a_e) {
			return a_e ? Core::StreamStrength(a_e->info.cost, a_e->ref->GetProjectileRuntimeData().power, a_cfg.tuning) : 0.0f;
		};
		const float size = a_cfg.designsBySize ? Core::DesignSize((std::max)(strength(a), strength(b))) : 1.0f;
		const bool  pairArt = a_design && a && b && PairArtOf(a->info, b->info, a_cfg);
		const float back = pairArt ? StepBack(a->info, b->info, a_cfg) : 1.0f;
		// both spells burst, each side by its own rate limit; their looks show once for the pair, with the second side when the first
		// side's burst was held back
		Burst       burst{ .at = a_at, .key = a_pair, .size = size, .back = back, .design = a_design };
		BurstResult first, second;
		if (a) {
			burst.also = b ? &b->info : nullptr;
			burst.winner = a->shooterRef.get();
			burst.pairArt = pairArt;
			first = ShowBurst(a->ref.get(), a->base, a->info, burst, a_cfg);
		}
		if (b) {
			burst.key = a_pair ^ 0x9E3779B97F4A7C15ull;  // the second side's own turn with the limiter
			burst.also = a && !first.placed ? &a->info : nullptr;
			burst.winner = b->shooterRef.get();
			burst.design = a_design && !first.placed;
			burst.pairArt = pairArt && !first.allowed;
			second = ShowBurst(b->ref.get(), b->base, b->info, burst, a_cfg);
		}
		if (pairArt && (first.allowed || second.allowed)) {
			ShowPair(a->info, b->info, burst, a->ref.get(), true, a->dir, a_cfg);
		}
	}

	void TintArt(RE::BSTempEffectParticle* a_shown, Core::Rgb a_color)
	{
		// no ground node and no light of its own: only its blocks take the color
		Arrive(a_shown, a_color, -100.0f, 1.0f, false);
	}

	std::string ShowDesign(std::string_view a_look, std::string_view a_pair, std::optional<Core::Rgb> a_color, float a_ahead, float a_up, float a_size)
	{
		std::optional<Core::Look> look;
		for (std::size_t l = 0; l < Core::kLooks; ++l) {
			if (Core::LookName(static_cast<Core::Look>(l)) == a_look) {
				look = static_cast<Core::Look>(l);
			}
		}
		// the art is looked up at data load: until then (and for a look or pair with no mesh) there is nothing to show
		const float size = std::isfinite(a_size) && a_size > 0.0f ? std::clamp(a_size, 0.25f, 4.0f) : 1.0f;
		if (!look) {
			return "no such look '" + std::string(a_look) + "'";
		}
		if (!ClashArtReady()) {
			return "the designs are not looked up yet (they are at data load)";
		}
		if (!std::isfinite(a_ahead) || !std::isfinite(a_up)) {
			return "ahead / up is not a number";
		}
		if (!(a_pair.empty() ? ClashArt(*look) : PairArtFor(*look, a_pair, a_pair == "Resonance"))) {
			return a_pair.empty() ? "no design mesh for the look '" + std::string(a_look) + "'" :
			                        "no design mesh for the pair '" + std::string(a_pair) + "' of '" + std::string(a_look) + "'";
		}
		NextPass([look = *look, pair = std::string(a_pair), a_color, a_ahead, a_up, size, game = gGames.load(std::memory_order_relaxed)]() {
			Safe::Guarded("a design shown for DevBench", [&] {
				auto* player = RE::PlayerCharacter::GetSingleton();
				if (!player || game != gGames.load(std::memory_order_relaxed)) {
					return;
				}
				const float      heading = player->GetAngleZ();
				const auto       p = player->GetPosition();
				const Core::Vec3 at{ p.x + a_ahead * std::sin(heading), p.y + a_ahead * std::cos(heading), p.z + a_up };
				const char*      art = pair.empty() ? ClashArt(look) : PairArtFor(look, pair, pair == "Resonance");
				// tinted as a real clash tints it (ShowPair): a look's design and Resonance in the look's color, any other pair's design
				// in its own colors unless one is asked for
				const bool tinted = pair.empty() || pair == "Resonance";
				const auto color = a_color ? a_color : (tinted ? std::optional(Core::LookTint(look)) : std::nullopt);
				// the ground node is in the model's own units: the world offset divided by the scale it is shown at (ModelHere's, clamped)
				Arrive(ModelHere(art, at, size, nullptr, heading), color, (std::max)(-a_up, -400.0f) / Scale(size), size, pair.empty());
			});
		});
		return {};
	}
}
