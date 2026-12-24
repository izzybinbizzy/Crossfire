// Crossfire - SKSE plugin: auto lock - bolts aimed at the foe, and steered into oncoming spells
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Two casters' bolts that fly at each other travel nearly the same line instead of passing beside each other (they still meet
// only when both are in the air at once). A bolt is turned once, as the pass first sees it (LockLaunches); a lightning bolt as it picks
// its target (LockBeam, from main.cpp's hook); a bolt in flight a little each frame toward an oncoming enemy spell that would
// nearly miss it (ClashPass.cpp, Core::SteerInto). The way a projectile is turned - its velocity, its angles and its model's
// rotation together - is learned from True Directional Movement by Ershin (GPL-3.0; github.com/ersh1/TrueDirectionalMovement,
// ProjectileHook::ProjectileAimSupport). With TDM installed and a target locked, that target is the one
// the player's bolts lock onto. A bolt locks only onto someone its caster can see.

#include "ClashShared.h"
#include "Kept.h"

#include <chrono>
#include <thread>

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
// TDM's published interface, copied unchanged as its header asks; it calls GetModuleHandle with a narrow name
#pragma warning(push, 0)
#if defined(__clang__)
#	pragma clang diagnostic push
#	pragma clang diagnostic ignored "-Weverything"
#endif
#pragma push_macro("GetModuleHandle")
#undef GetModuleHandle
#define GetModuleHandle GetModuleHandleA
#include "TrueDirectionalMovementAPI.h"
#pragma pop_macro("GetModuleHandle")
#if defined(__clang__)
#	pragma clang diagnostic pop
#endif
#pragma warning(pop)

namespace Crossfire
{
	namespace
	{
		using Core::Vec3;

		constexpr float kRadians = 0.017453292f;
		constexpr float kLaunchReach = 300.0f;     // units a bolt may have flown and still count as just launched
		constexpr float kAimedAlready = 0.99996f;  // cos 0.5 degrees: a beam already pointing this close is not turned again

		TDM_API::IVTDM1* gTdm{ nullptr };
		std::thread::id  gMainThread;  // the settings and the projectile cache are the main thread's
		std::atomic_bool gToldOffThread{ false };

		// the target's chest, else a point at chest height - not its casting hand: a bolt aimed at a hand held out in front slips
		// past the body, and two bolts fired chest to chest pass close enough to meet
		[[nodiscard]] std::optional<Vec3> AimPointOf(RE::Actor* a_target)
		{
			auto* root = a_target ? a_target->Get3D() : nullptr;
			if (!root) {
				return std::nullopt;
			}
			static const RE::BSFixedString kChest{ "NPC Spine2 [Spn2]" };
			if (auto* chest = root->GetObjectByName(kChest)) {
				return V(chest->world.translate);
			}
			return V(a_target->GetPosition()) + Vec3{ 0.0f, 0.0f, 0.7f * a_target->GetHeight() };
		}

		// whom True Directional Movement holds as its target now, if anyone (its lock state is only the setting)
		[[nodiscard]] RE::NiPointer<RE::Actor> TdmTarget()
		{
			return gTdm ? gTdm->GetCurrentTarget().get() : RE::NiPointer<RE::Actor>();
		}

		// the game's own line of sight, asked once for a bolt as it is launched: no bolt bends toward someone its caster cannot see
		[[nodiscard]] bool Sees(RE::Actor* a_from, RE::Actor* a_to)
		{
			bool unused = false;
			return a_from && a_to && a_from->HasLineOfSight(a_to, unused);
		}

		// the player's target: the hostile actor nearest the bolt's way that the player can see, inside the lock cone and range
		[[nodiscard]] RE::NiPointer<RE::Actor> PlayerTarget(RE::PlayerCharacter* a_player, Vec3 a_from, Vec3 a_dir, const Core::Config& a_cfg)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return nullptr;
			}
			// nearest the bolt's way first; hostility and sight, the costly questions, are asked down that order until one passes
			static auto& inCone = Kept::Make<std::vector<std::pair<float, RE::NiPointer<RE::Actor>>>>();  // main thread, kept so a launch allocates nothing
			struct LetGo
			{
				~LetGo() { inCone.clear(); }
			} letGo;
			const float leastDot = std::cos(a_cfg.lockCone * kRadians);
			const Vec3  dir = Core::UnitOf(a_dir);
			for (const auto& h : lists->highActorHandles) {
				auto  ref = h.get();
				auto* a = ref.get();
				// never a follower or one the player commands (a summon, a thrall), even one a frenzy turned: no bolt of the player's is ever
				// aimed at the player's own side - the marks' rule (Marks.cpp Hurtable); a bystander fails the hostility test below
				if (!a || a == a_player || a->IsDead() || a->IsDisabled() || a->IsPlayerTeammate() ||
					(a->IsCommandedActor() && a->GetCommandingActor().get() == a_player)) {
					continue;
				}
				// chest height off the position: the skeleton is searched only for the one picked (AimPointOf)
				const Vec3  to = V(a->GetPosition()) + Vec3{ 0.0f, 0.0f, 0.7f * a->GetHeight() } - a_from;
				const float d = Core::Length(to);
				if (!(d > 1.0f) || d > a_cfg.lockRange) {
					continue;
				}
				if (const float dot = Core::Dot(dir, to * (1.0f / d)); dot > leastDot) {
					inCone.emplace_back(dot, std::move(ref));
				}
			}
			std::ranges::sort(inCone, std::ranges::greater{}, [](const auto& a_c) { return a_c.first; });
			for (const auto& [dot, a] : inCone) {
				if (a->IsHostileToActor(a_player) && Sees(a_player, a.get())) {
					return a;
				}
			}
			return nullptr;
		}

		// whom this shooter's bolts lock onto: nullptr = nobody (the switch is off, or no target)
		[[nodiscard]] RE::NiPointer<RE::Actor> TargetFor(RE::Actor* a_shooter, Vec3 a_from, Vec3 a_dir, const Core::Config& a_cfg)
		{
			if (!a_shooter) {
				return nullptr;
			}
			// As<RE::PlayerCharacter>() never matches: the form type table knows only Character for actors
			if (a_shooter->IsPlayerRef()) {
				auto* player = static_cast<RE::PlayerCharacter*>(a_shooter);
				if (!a_cfg.lockYours) {
					return nullptr;
				}
				// the target the player has locked in True Directional Movement is the one meant, whoever stands nearer the bolt's way
				if (auto held = TdmTarget(); held && !held->IsDead()) {
					return Sees(player, held.get()) ? held : RE::NiPointer<RE::Actor>();
				}
				return PlayerTarget(player, a_from, a_dir, a_cfg);
			}
			if (!a_cfg.lockOthers) {
				return nullptr;
			}
			auto target = a_shooter->GetActorRuntimeData().currentCombatTarget.get();
			return target && !target->IsDead() && Sees(a_shooter, target.get()) ? target : RE::NiPointer<RE::Actor>();
		}

		[[nodiscard]] bool Lockable(const Info& a_info, const RE::Projectile* a_p, const Core::Config& a_cfg)
		{
			if (!a_info.eligible || a_info.stream != Core::Stream::kNone || a_info.cone) {
				return false;  // sprays and held beams point at each other already; a cone is a shout
			}
			return a_p->Is(RE::FormType::ProjectileMissile) || (a_cfg.lockArrows && a_p->Is(RE::FormType::ProjectileArrow));
		}
	}

	void FindTdm()
	{
		gMainThread = std::this_thread::get_id();  // called at kPostLoad, on the main thread
		gTdm = static_cast<TDM_API::IVTDM1*>(TDM_API::RequestPluginAPI(TDM_API::InterfaceVersion::V1));
		SKSE::log::info("auto lock: True Directional Movement {}", gTdm ? "found - its locked target is the one the player's bolts lock onto" : "not loaded");
	}

	void TurnProjectile(RE::Projectile* a_p, Vec3 a_dir)
	{
		const Vec3 d = Core::UnitOf(a_dir);
		if (!a_p || !Core::Finite(d) || Core::Length(d) < 0.5f) {
			return;
		}
		auto&       rd = a_p->GetProjectileRuntimeData();
		const float speed = rd.linearVelocity.Length();
		if (std::isfinite(speed) && speed > 0.0f) {
			rd.linearVelocity = RE::NiPoint3{ d.x, d.y, d.z } * speed;
		}
		const auto angles = Core::AnglesFromDirection(d);
		a_p->data.angle.x = angles.pitch;
		a_p->data.angle.z = angles.heading;
		if (auto* node = a_p->Get3D2()) {
			const auto b = Core::LookBasis(d);
			auto&      m = node->local.rotate;
			const Vec3 cols[3]{ b.right, b.forward, b.up };
			for (int c = 0; c < 3; ++c) {
				m.entry[0][c] = cols[c].x;
				m.entry[1][c] = cols[c].y;
				m.entry[2][c] = cols[c].z;
			}
		}
	}

	void LockLaunches(std::span<const Launch> a_launches, const Core::Config& a_cfg)
	{
		static std::vector<const Launch*> cast;  // one cast's bolts (main thread, kept so a launch allocates nothing)
		static std::vector<Vec3>          ways;
		for (std::size_t i = 0; i < a_launches.size(); ++i) {
			const auto& lead = a_launches[i];
			const auto  same = [&lead](const Launch& a_l) { return a_l.shooter == lead.shooter && a_l.info.spell == lead.info.spell; };
			if (std::ranges::any_of(a_launches.first(i), same)) {
				continue;  // turned with the first of its cast
			}
			cast.clear();
			ways.clear();
			Vec3 from{};
			for (const auto& l : a_launches.subspan(i)) {
				// at launch only: a bolt first seen further out (it flew into range, or was in flight at a load) keeps its way
				if (!same(l) || !Lockable(l.info, l.projectile, a_cfg) || !(l.projectile->GetProjectileRuntimeData().distanceMoved < kLaunchReach)) {
					continue;
				}
				cast.push_back(&l);
				ways.push_back(Core::UnitOf(V(l.projectile->GetProjectileRuntimeData().linearVelocity)));
				from = from + V(l.projectile->GetPosition());
			}
			if (cast.empty()) {
				continue;
			}
			from = from * (1.0f / static_cast<float>(cast.size()));
			const Vec3 middle = Core::MiddleOf(ways);
			const auto target = TargetFor(lead.shooter, from, middle, a_cfg);
			const auto aim = AimPointOf(target.get());
			const auto way = aim ? Core::LockDirection(from, middle, *aim, a_cfg.lockCone * kRadians, a_cfg.lockRange) : std::nullopt;
			if (!way) {
				continue;
			}
			for (std::size_t k = 0; k < cast.size(); ++k) {
				TurnProjectile(cast[k]->projectile, Core::TurnWith(ways[k], middle, *way));
			}
			Counters().locked.fetch_add(cast.size(), std::memory_order_relaxed);
		}
	}

	bool OnMainThread() { return std::this_thread::get_id() == gMainThread; }

	void LockBeam(RE::Projectile* a_p)
	{
		if (!OnMainThread()) {
			if (!gToldOffThread.exchange(true)) {
				SKSE::log::info("auto lock: a lightning bolt picked its target off the main thread - such bolts are not aimed");
			}
			return;
		}
		const auto& cfg = Live();
		if (!a_p || !cfg.enabled) {
			return;
		}
		const auto* base = a_p->GetProjectileBase();
		if (!base) {
			return;
		}
		const Info& info = InfoOf(a_p, base);
		if (!info.eligible || info.kind != Core::Kind::kBeam || info.stream != Core::Stream::kNone) {
			return;  // a one-shot bolt (Lightning Bolt) only: a held beam points at its foe already
		}
		auto       shooterRef = a_p->GetProjectileRuntimeData().shooter.get();
		auto*      shooter = shooterRef ? shooterRef->As<RE::Actor>() : nullptr;
		const Vec3 from = V(a_p->GetPosition());
		const Vec3 dir = Core::DirectionFromAngles(a_p->data.angle.x, a_p->data.angle.z);
		// a cast of several bolts picks its targets one after another within the same instant: the first is aimed, and each one after it
		// turns as the first did, so the bolts keep their places beside each other
		struct Turned
		{
			const RE::Actor*                      shooter{ nullptr };  // compared only
			const RE::MagicItem*                  spell{ nullptr };    // compared only
			const RE::Projectile*                 first{ nullptr };    // compared only
			Vec3                                  from, to;
			std::chrono::steady_clock::time_point at{};
		};
		static Turned       last;  // main thread
		const auto          now = std::chrono::steady_clock::now();
		const bool          sameCast = shooter && last.shooter == shooter && last.spell == info.spell && now - last.at < std::chrono::milliseconds(30);
		std::optional<Vec3> way;
		if (sameCast && last.first != a_p) {
			way = Core::TurnWith(dir, last.from, last.to);
		} else if (!sameCast) {
			const auto target = TargetFor(shooter, from, dir, cfg);
			const auto aim = AimPointOf(target.get());
			way = aim ? Core::LockDirection(from, dir, *aim, cfg.lockCone * kRadians, cfg.lockRange) : std::nullopt;
			if (way) {
				last = { shooter, info.spell, a_p, dir, *way, now };
			}
		}
		if (!way || Core::Dot(Core::UnitOf(dir), *way) > kAimedAlready) {
			return;  // nothing to lock onto, or already aimed by an earlier pick of the same bolt
		}
		const auto angles = Core::AnglesFromDirection(*way);
		a_p->data.angle.x = angles.pitch;
		a_p->data.angle.z = angles.heading;
		Counters().locked.fetch_add(1, std::memory_order_relaxed);
	}
}
