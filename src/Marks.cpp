// Arcane Overdrive - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The scorch and frost marks (Marks.h has the numbers). On the main thread, in the meters' pass (Meters.cpp's Frame):
//   - WHERE: while the player's meter is Overheating or in Overdrive, every impact of the player's own fire or frost spell
//     projectile leaves a mark at its point: the game reports each as it adds it (Projectile::AddImpact, main.cpp), noted here
//     and acted on next frame. A mark near a live one of the same element refreshes it; the pool is capped, the oldest ends first.
//   - THE LOOK: the game's own temporary effect at the point, kept to the mark's own lifetime, with a vanilla hazard's model -
//     the small burning ground of the fire hazards (Effects\FXFire02New.nif), the ice of the frost hazard (Magic\IceHazard01.nif).
//     Nothing new is made - no form, no plugin file.
//   - THE HURT ("Marks hurt", on by default): every tick each mark hurts every actor in its reach who is hostile to the player,
//     not her teammate or summon and not dead - as her damage (the kill and the hit are hers), its fire or frost resistance
//     taken off.

#include "Marks.h"
#include "Plugin.h"

namespace Plugin
{
	namespace
	{
		constexpr const char* kModels[3]{ "", "Effects\\FXFire02New.nif", "Magic\\IceHazard01.nif" };

		Marks::Pool                                                        gPool;
		std::unordered_map<std::uint32_t, RE::NiPointer<RE::BSTempEffect>> gLooks;  // a mark's id -> its temporary effect
		// an impact as the game reported it, on whatever thread: all a mark needs, read while the projectile surely lives
		struct NotedImpact
		{
			RE::NiPoint3         at;
			const RE::MagicItem* spell{ nullptr };
			std::uint64_t        place{ 0 };
			RE::TESObjectCELL*   cell{ nullptr };
		};
		std::mutex                 gNotedLock;
		std::vector<NotedImpact>   gNoted;                 // gNotedLock
		const void*                gLastNoted{ nullptr };  // gNotedLock: compared only, never followed
		std::atomic<bool>          gOpen{ false };         // Overheating or in Overdrive, marks on: the hook hears only then
		std::atomic<std::uint32_t> gPlayerNative{ 0 };     // her handle, for the hook's thread
		std::atomic<std::uint32_t> gMade{ 0 }, gHurt{ 0 }, gAlive{ 0 };

		Marks::Rules RulesOf(const Settings& a_s)
		{
			Marks::Rules r;
			r.max = static_cast<std::size_t>(std::clamp(a_s.markMax, 1, 20));
			r.life = std::clamp(a_s.markSeconds, 2.0f, 30.0f);
			return r;
		}

		Marks::Point PointOf(const RE::NiPoint3& a_p) { return { a_p.x, a_p.y, a_p.z }; }

		// where a reference is, as one number: its interior cell, or the worldspace of its exterior (walking from one exterior
		// cell into the next keeps a mark; a load door or fast travel does not). 0: not placed anywhere yet
		std::uint64_t PlaceOf(const RE::TESObjectREFR* a_ref)
		{
			const auto* cell = a_ref ? a_ref->GetParentCell() : nullptr;
			if (!cell) {
				return 0;
			}
			if (cell->IsInteriorCell()) {
				return (1ull << 32) | cell->GetFormID();
			}
			const auto* world = a_ref->GetWorldspace();
			return world ? (2ull << 32) | world->GetFormID() : (1ull << 32) | cell->GetFormID();
		}

		void EndLook(std::uint32_t a_id)
		{
			if (const auto it = gLooks.find(a_id); it != gLooks.end()) {
				if (it->second) {
					it->second->lifetime = it->second->age;  // ends on the game's next update of it
				}
				gLooks.erase(it);
			}
		}

		void Show(const Marks::Added& a_added, const RE::NiPoint3& a_at, int a_element, float a_life, RE::TESObjectCELL* a_cell)
		{
			if (a_added.ended) {
				EndLook(a_added.ended);
			}
			if (!a_added.fresh) {  // a live mark refreshed: its look follows it (UpdateMarks keeps the two lifetimes together)
				return;
			}
			++gMade;
			if (!a_cell) {
				return;
			}
			const RE::NiPoint3 upright{ 0.0f, 0.0f, 0.0f };
			if (auto* look = RE::BSTempEffectParticle::Spawn(a_cell, a_life, kModels[a_element], upright, a_at, 1.0f, 0, nullptr)) {
				gLooks[a_added.id] = RE::NiPointer<RE::BSTempEffect>(look);
			}
		}

		// the impacts the game reported since the last frame: the fire and frost ones leave their marks
		void Capture(RE::PlayerCharacter* a_player, const Marks::Rules& a_r)
		{
			static std::vector<NotedImpact> now;  // reused, so a frame allocates nothing
			now.clear();
			{
				std::scoped_lock lock(gNotedLock);
				now.swap(gNoted);
			}
			for (const auto& n : now) {
				const int element = Read(n.spell).element;
				// a load door since the impact: its cell is gone, and the mark would end at once anyway (DropElsewhere)
				if ((element != 1 && element != 2) || (n.cell && !n.cell->IsAttached())) {
					continue;
				}
				const auto added = gPool.Add(PointOf(n.at), element, a_r, n.place);
				if (added.id) {
					Show(added, n.at, element, a_r.life, n.cell ? n.cell : a_player->GetParentCell());
				}
			}
		}

		void ForgetImpacts()
		{
			gOpen = false;
			std::scoped_lock lock(gNotedLock);
			gNoted.clear();
			gLastNoted = nullptr;
		}

		// an actor a mark may hurt: an enemy of the player's (the page's word), alive - never a guard, a bystander or her horse
		bool Hurtable(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			if (!a_actor || a_actor == a_player || a_actor->IsDead() || a_actor->IsPlayerTeammate() || !a_actor->IsHostileToActor(a_player)) {
				return false;
			}
			if (a_actor->IsCommandedActor()) {
				const auto boss = a_actor->GetCommandingActor();
				if (boss.get() == a_player) {
					return false;
				}
			}
			return true;
		}

		void HurtAround(const std::vector<std::uint32_t>& a_ticked, const Marks::Rules& a_r, const Settings& a_s, bool a_overdrive,
			RE::PlayerCharacter* a_player)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists || a_ticked.empty()) {
				return;
			}
			// the cheap test (inside a mark) first; whether one may be hurt is asked once, of those inside one
			static std::vector<RE::NiPointer<RE::Actor>> actors;
			static std::vector<std::int8_t>              hurtable;  // -1 not asked yet
			actors.clear();
			for (auto& h : lists->highActorHandles) {
				if (auto a = h.get(); a && a.get() != a_player) {
					actors.push_back(std::move(a));
				}
			}
			hurtable.assign(actors.size(), -1);
			for (const auto id : a_ticked) {
				const auto* mark = gPool.Find(id);
				if (!mark) {
					continue;
				}
				const auto resistAv = mark->element == 1 ? RE::ActorValue::kResistFire : RE::ActorValue::kResistFrost;
				for (std::size_t i = 0; i < actors.size(); ++i) {
					auto& a = actors[i];
					if (!Marks::Inside(mark->at, PointOf(a->GetPosition()), a_r.radius)) {
						continue;
					}
					if (hurtable[i] < 0) {
						hurtable[i] = Hurtable(a.get(), a_player) ? 1 : 0;
					}
					if (hurtable[i] == 0) {
						continue;
					}
					auto*       av = a->AsActorValueOwner();
					const float hurt = Marks::Hurt(a_s.markHurtPerSecond, a_r.tick, a_overdrive, av->GetActorValue(resistAv));
					if (hurt > 0.0f) {
						// the player as the attacker: the kill and the hit are hers; the tuned numbers kept (no difficulty scaling)
						a->DoDamage(hurt, a_player, true);
						++gHurt;
					}
				}
			}
			actors.clear();  // keeps its room, lets the actors go
		}
	}

	void NoteImpact(RE::Projectile* a_projectile, const RE::Projectile::ImpactData* a_impact)
	{
		// null: the game added no impact (the shooter's own body, a target it already holds)
		if (!a_projectile || !a_impact || !gOpen.load(std::memory_order_relaxed)) {
			return;
		}
		const auto& rd = a_projectile->GetProjectileRuntimeData();
		if (!rd.spell || rd.shooter.native_handle() != gPlayerNative.load(std::memory_order_relaxed)) {
			return;
		}
		NotedImpact n{ a_impact->desiredTargetLoc, rd.spell, PlaceOf(a_projectile), a_projectile->GetParentCell() };
		// a spell that struck someone hit them at chest height: the mark goes on the ground at their feet, where it burns and where
		// its reach finds them
		if (const auto hit = a_impact->collidee.get(); hit && hit->As<RE::Actor>()) {
			n.at.z = hit->GetPositionZ();
		}
		std::scoped_lock lock(gNotedLock);
		// a spray still on the same ground is handed back the impact it already holds: that is no new impact
		if (a_impact != gLastNoted && gNoted.size() < 64) {
			gNoted.push_back(n);
		}
		gLastNoted = a_impact;
	}

	bool MarksAtRest() { return gPool.All().empty() && gLooks.empty() && !gOpen.load(std::memory_order_relaxed); }

	void UpdateMarks(const MeterView& a_v, const Settings& a_s, float a_dt)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_s.enabled || !a_s.marks) {
			ReleaseMarks();
			return;
		}
		const auto r = RulesOf(a_s);
		const bool overdrive = a_v.state == Heat::Meter::State::kOverdrive;
		if (overdrive || (a_v.state == Heat::Meter::State::kBuilding && a_v.stage >= Heat::Stage::kOverheating)) {
			gPlayerNative = player->GetHandle().native_handle();
			// opening: a hook that raced the last closing may have left an impact behind
			if (!gOpen.load(std::memory_order_relaxed)) {
				ForgetImpacts();
			}
			gOpen = true;
			Capture(player, r);
		} else {
			// below Overheating nothing is captured, and the hook hears nothing
			if (gOpen.load(std::memory_order_relaxed)) {
				ForgetImpacts();
			}
			if (gPool.All().empty()) {
				return;  // nothing to place, age or hurt
			}
		}
		std::vector<std::uint32_t> ended, ticked;
		// a load door or fast travel is no game load: the marks left in another place end here, before any of them can hurt
		// an actor of this place standing at the same coordinates
		if (const auto here = PlaceOf(player)) {
			std::vector<std::uint32_t> elsewhere;
			gPool.DropElsewhere(here, elsewhere);
			for (const auto id : elsewhere) {
				EndLook(id);
			}
		}
		gPool.Advance(a_dt, r, ended, ticked);
		for (const auto id : ended) {
			EndLook(id);
		}
		// each look ends when its mark does, also when MarkSeconds changes while marks live
		for (const auto& m : gPool.All()) {
			if (const auto it = gLooks.find(m.id); it != gLooks.end() && it->second) {
				it->second->lifetime = it->second->age + std::max(r.life - m.age, 0.0f);
			}
		}
		if (a_s.markHurt) {
			HurtAround(ticked, r, a_s, overdrive, player);
		}
		gAlive = static_cast<std::uint32_t>(gPool.All().size());
	}

	void ReleaseMarks()
	{
		for (const auto& m : gPool.All()) {
			EndLook(m.id);
		}
		gLooks.clear();
		gPool.Clear();
		ForgetImpacts();
		gAlive = 0;
	}

	MarksView MarksNow() { return { gAlive.load(), gMade.load(), gHurt.load() }; }
}
