// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The scorch, frost and shock marks (Marks.h has the numbers). On the main thread, in the meters' pass (Meters.cpp's Frame):
//   - WHERE: while the player's meter is Overheating or in Surge, every impact of the player's own fire, frost or shock
//     spell projectile leaves a mark on the ground or the water under it: the game reports each as it adds it (Projectile::AddImpact, main.cpp), noted
//     here and acted on next frame. A mark near a live one of the same element refreshes it; the pool is capped, the oldest ends
//     first. A mark is as big as the spell that left it (its look and its reach): the spells' growth with the Surge bar.
//   - THE LOOK: the game's own temporary effect at the point, kept to the mark's own lifetime, with a vanilla hazard's model -
//     the small burning ground of the fire hazards (Effects\FXFire02New.nif), the ice of the frost hazard (Magic\IceHazard01.nif).
//     Shock has no hazard model in the game: its mark crackles with our own shock sparks, played again every half second
//     where it lies (PlaySparksAt). Nothing new is made - no form, no plugin file.
//   - THE HURT ("Marks hurt", on by default): every tick each mark hurts every actor in its reach who is hostile to the player,
//     not the player's teammate or summon and not dead, a ghost or invulnerable, once a tick however many marks overlap, its fire, frost or shock resistance taken off. The kill is nobody's, or the
//     player's with MarkKillCredit in the Advanced Settings file.

#include "ClashShared.h"
#include "GroundRay.h"
#include "Kept.h"
#include "Marks.h"
#include "Surge.h"
#include "Plugin.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>

namespace Plugin
{
	namespace
	{
		constexpr const char* kFireModel = "Effects\\FXFire02New.nif";
		constexpr const char* kFrostModel = "Magic\\IceHazard01.nif";

		Marks::Pool gPool;
		auto&       gLooks = Kept::Make<std::unordered_map<std::uint32_t, RE::NiPointer<RE::BSTempEffect>>>();  // a mark's id -> its temporary effect
		// an impact as the game reported it, on whatever thread: all a mark needs, read while the projectile surely lives - its spell
		// and cell as form ids, looked up again on the main thread (a spell made in play, or a game load, may have freed them)
		struct NotedImpact
		{
			RE::NiPoint3 at;
			RE::NiPoint3 back;  // back the way it came
			RE::FormID   spell{ 0 };
			RE::FormID   cell{ 0 };
			float        size{ 1.0f };  // as big as the player's impacts were when it landed (gMarkSize)
			// whom it struck, a handle's value only: resolved on the main thread (Capture), never off it
			RE::ObjectRefHandle hit;
			float               feet{ std::numeric_limits<float>::quiet_NaN() };  // the struck actor's feet at the impact, when read then
		};
		std::mutex               gNotedLock;
		std::vector<NotedImpact> gNoted;  // gNotedLock
		// gNotedLock: each projectile's last impact (compared only, never followed) - two sprays handing back the impacts they hold in
		// turn are each still on their own one; the oldest entry goes when a ninth projectile is heard
		struct LastImpact
		{
			RE::FormID  from{ 0 };
			const void* impact{ nullptr };
		};
		std::array<LastImpact, 8>  gLastNoted{};
		std::size_t                gLastNext{ 0 };
		std::atomic<bool>          gOpen{ false };      // Overheating or in Surge, marks on: the hook hears only then
		std::atomic<std::uint32_t> gPlayerNative{ 0 };  // the player's handle, for the hook's thread
		std::atomic<std::uint32_t> gMade{ 0 }, gHurt{ 0 }, gAlive{ 0 };
		std::atomic<float>         gSize{ 1.0f };      // the largest alive mark's size, for DevBench
		std::atomic<float>         gMarkSize{ 1.0f };  // the size a mark left now takes, published by the pass for the hook
		std::atomic<std::uint32_t> gCaptureGen{ 0 };   // the capture window's number: changed (under gNotedLock) at each open and close

		// a shock mark's crackle: where it lies and when it crackles next (it has no hazard model to keep it alive)
		struct MarkSparks
		{
			RE::NiPoint3 at;
			RE::FormID   cell{ 0 };  // looked up at each crackle, never kept as a pointer
			float        next{ 0.0f };
		};
		std::unordered_map<std::uint32_t, MarkSparks> gCrackles;      // a shock mark's id -> its crackle
		float                                         gClock = 0.0f;  // the marks' own seconds, for the crackles
		constexpr int                                 kShock = 3;

		Marks::Rules RulesOf(const Settings& a_s)
		{
			Marks::Rules r;
			r.max = static_cast<std::size_t>(std::clamp(a_s.markMax, 1, 20));
			r.life = std::clamp(a_s.markSeconds, 2.0f, 30.0f);
			return r;
		}

		Marks::Point PointOf(const RE::NiPoint3& a_p) { return { a_p.x, a_p.y, a_p.z }; }

		// where a cell is: an interior cell by itself, an exterior one by its worldspace (main thread)
		std::uint64_t PlaceOfCell(const RE::TESObjectCELL* a_cell)
		{
			if (!a_cell) {
				return 0;
			}
			if (a_cell->IsInteriorCell()) {
				return (1ull << 32) | a_cell->GetFormID();
			}
			const auto* world = a_cell->GetRuntimeData().worldSpace;
			return world ? (2ull << 32) | world->GetFormID() : (1ull << 32) | a_cell->GetFormID();
		}

		// where a reference is, as one number: its interior cell, or the worldspace of its exterior (walking from one exterior
		// cell into the next keeps a mark; a load door or fast travel does not). 0: not placed anywhere yet
		std::uint64_t PlaceOf(const RE::TESObjectREFR* a_ref) { return PlaceOfCell(a_ref ? a_ref->GetParentCell() : nullptr); }

		void EndLook(std::uint32_t a_id)
		{
			gCrackles.erase(a_id);
			if (const auto it = gLooks.find(a_id); it != gLooks.end()) {
				if (it->second) {
					it->second->lifetime = it->second->age;  // ends on the game's next update of it
				}
				gLooks.erase(it);
			}
		}

		void Show(const Marks::Added& a_added, const RE::NiPoint3& a_at, int a_element, float a_life, RE::TESObjectCELL* a_cell, float a_size)
		{
			if (a_added.ended) {
				EndLook(a_added.ended);
			}
			if (!a_added.fresh) {  // a live mark refreshed: its look follows it (UpdateMarks keeps the two lifetimes together)
				// a bigger spell grew its reach (Pool::Add keeps the larger size): its burning ground grows with it, once its model is in
				const auto* mark = gPool.Find(a_added.id);
				const auto  look = gLooks.find(a_added.id);
				if (mark && look != gLooks.end() && look->second) {
					auto* shown = static_cast<RE::BSTempEffectParticle*>(look->second.get());
					if (auto* object = shown->particleObject.get(); object && object->local.scale < mark->size) {
						object->local.scale = mark->size;
					}
				}
				return;
			}
			++gMade;
			if (!a_cell) {
				return;
			}
			if (a_element == kShock) {
				// no hazard model of the game's: it crackles from the next frame on (UpdateMarks)
				gCrackles[a_added.id] = { a_at, a_cell->GetFormID(), gClock };
				return;
			}
			// fire and frost have the game's hazard models; any other element shows none
			const char* model = a_element == 1 ? kFireModel : (a_element == 2 ? kFrostModel : nullptr);
			if (!model) {
				return;
			}
			const RE::NiPoint3 upright{ 0.0f, 0.0f, 0.0f };
			if (auto* look = RE::BSTempEffectParticle::Spawn(a_cell, a_life, model, upright, a_at, a_size, 0, nullptr)) {
				gLooks[a_added.id] = RE::NiPointer<RE::BSTempEffect>(look);
			}
		}

		constexpr float kDown = 120.0f;  // how far under an impact the ground may lie: a wall struck higher than a body stands keeps no mark

		std::optional<float> RestsUnder(RE::TESObjectCELL* a_cell, const RE::NiPoint3& a_from, int a_element, RE::PlayerCharacter* a_player)
		{
			std::optional<float> ground, water;
			if (const auto hit = GroundRay::Below(a_cell, a_from, a_player, kDown)) {
				ground = hit->z;
			}
			if (float height = 0.0f; a_cell && a_cell->GetWaterHeight(a_from, height)) {
				water = height;
			}
			return Marks::RestsAt(a_element, a_from.z, ground, water, kDown);
		}

		// the impacts the game reported since the last frame: the fire, frost and shock ones leave their marks, a_size big
		void Capture(RE::PlayerCharacter* a_player, const Marks::Rules& a_r, float a_size)
		{
			static std::vector<NotedImpact> now;  // reused, so a frame allocates nothing
			now.clear();
			{
				std::scoped_lock lock(gNotedLock);
				now.swap(gNoted);
			}
			for (const auto& n : now) {
				const auto* spell = RE::TESForm::LookupByID<RE::MagicItem>(n.spell);
				auto*       cell = n.cell ? RE::TESForm::LookupByID<RE::TESObjectCELL>(n.cell) : nullptr;
				const int   element = Counted(spell) ? Read(spell).element : 0;
				// a load door since the impact: its cell is gone, and the mark would end at once anyway (DropElsewhere)
				if (element < 1 || element > kShock || (n.cell && (!cell || !cell->IsAttached()))) {
					continue;
				}
				// the size it landed at; a_size only for an impact noted before any size was published
				const float size = std::isfinite(n.size) && n.size > 0.0f ? n.size : a_size;
				// the mark lies on the ground under the impact. A spell that struck someone hit them at chest height: the ground is looked for
				// from just over their feet as they stood at the hit
				RE::NiPoint3 from = GroundRay::StartAt(n.at, n.back);
				if (std::isfinite(n.feet)) {
					from = { n.at.x, n.at.y, n.feet + 20.0f };
				} else if (n.hit) {
					// heard off the main thread, no feet read: on an actor (or on one gone since) the impact is in the air, and where the
					// actor stands now is not where it was hit - no mark rather than one hanging there
					const auto hit = n.hit.get();
					if (!hit || hit->As<RE::Actor>()) {
						continue;
					}
				}
				auto*      under = cell ? cell : a_player->GetParentCell();
				const auto rests = RestsUnder(under, from, element, a_player);
				if (!rests) {
					continue;  // a wall high up, a ceiling, a fire on water
				}
				const RE::NiPoint3 at{ from.x, from.y, *rests };
				const auto         added = gPool.Add(PointOf(at), element, a_r, n.cell ? PlaceOfCell(cell) : 0, size);
				if (added.id) {
					// the size the pool kept (held to 1 - 2): the model covers exactly the ground the mark hurts
					const auto* kept = gPool.Find(added.id);
					Show(added, at, element, a_r.life, under, kept ? kept->size : size);
				}
			}
		}

		void ForgetImpacts()
		{
			std::scoped_lock lock(gNotedLock);
			gOpen = false;
			gCaptureGen.fetch_add(1, std::memory_order_relaxed);
			gNoted.clear();
			gLastNoted.fill({});
			gLastNext = 0;
		}

		// an actor a mark may hurt: an enemy of the player's, alive - never a guard, a bystander or a horse
		bool Hurtable(RE::Actor* a_actor, RE::PlayerCharacter* a_player)
		{
			// a ghost and one the game lets nothing hurt are no one a mark burns; someone essential or protected falls to one knee as from
			// any blow
			const auto* base = a_actor ? a_actor->GetActorBase() : nullptr;
			if (!a_actor || a_actor == a_player || a_actor->IsDead() || a_actor->IsGhost() || (base && (base->IsGhost() || base->IsInvulnerable())) || a_actor->IsPlayerTeammate() || !a_actor->IsHostileToActor(a_player)) {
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

		Marks::Once gOnce;  // main thread: who was hurt when, so marks over each other hurt once

		void HurtAround(const std::vector<Marks::Due>& a_ticked, const std::vector<Marks::Mark>& a_spanned, const std::vector<Marks::Mark>& a_before,
			const Marks::Rules& a_r, const Settings& a_s,
			bool a_surge, RE::PlayerCharacter* a_player)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists || a_ticked.empty()) {
				return;
			}
			// the cheap test (inside a mark) first; whether one may be hurt is asked once, of those inside one
			static auto&                    actors = Kept::Make<std::vector<RE::NiPointer<RE::Actor>>>();
			static std::vector<std::int8_t> hurtable;  // -1 not asked yet
			actors.clear();
			// every way out, a throw included, lets the actors go (the vector keeps its room for the next tick)
			struct LetGo
			{
				~LetGo() { actors.clear(); }
			} letGo;
			// every actor loaded near the player: the high group the game updates fully, and the middle-high one beside it
			for (const auto* group : { &lists->highActorHandles, &lists->middleHighActorHandles }) {
				for (const auto& h : *group) {
					if (auto a = h.get(); a && a.get() != a_player) {
						actors.push_back(std::move(a));
					}
				}
			}
			hurtable.assign(actors.size(), -1);
			for (const auto& [id, when] : a_ticked) {
				// the mark as the tick found it: after the span's ageing, before this pass's impacts refreshed it (a bigger one must not
				// widen a tick already due); a mark that ended in the span as it was before it
				const Marks::Mark* mark = nullptr;
				if (const auto it = std::ranges::find(a_spanned, id, &Marks::Mark::id); it != a_spanned.end()) {
					mark = &*it;
				} else if (const auto old = std::ranges::find(a_before, id, &Marks::Mark::id); old != a_before.end()) {
					mark = &*old;
				}
				if (!mark) {
					continue;
				}
				const auto resistAv = mark->element == 1 ? RE::ActorValue::kResistFire :
				                      mark->element == 2 ? RE::ActorValue::kResistFrost :
				                                           RE::ActorValue::kResistShock;
				for (std::size_t i = 0; i < actors.size(); ++i) {
					auto& a = actors[i];
					if (!Marks::Inside(mark->at, PointOf(a->GetPosition()), Marks::Reach(*mark, a_r))) {
						continue;
					}
					if (hurtable[i] < 0) {
						hurtable[i] = Hurtable(a.get(), a_player) ? 1 : 0;
					}
					if (hurtable[i] == 0) {
						continue;
					}
					auto* av = a->AsActorValueOwner();
					if (!av) {
						continue;
					}
					const float hurt = Marks::Hurt(a_s.markHurtPerSecond, a_r.tick, a_surge, av->GetActorValue(resistAv));
					if (hurt > 0.0f && gOnce.Take(a->GetFormID(), when, a_r.tick)) {
						if (a_s.markKillCredit) {
							// the player as the attacker, the tuned numbers kept (no difficulty scaling)
							a->DoDamage(hurt, a_player, true);
						} else {
							av->DamageActorValue(RE::ActorValue::kHealth, hurt);
						}
						++gHurt;
						// asked again before another mark hurts it: this hurt may have killed it
						hurtable[i] = -1;
					}
				}
			}
		}
	}

	void NoteImpact(RE::Projectile* a_projectile, const RE::Projectile::ImpactData* a_impact)
	{
		// null: the game added no impact (the shooter's own body, a target it already holds)
		if (!a_projectile || !a_impact || !gOpen.load(std::memory_order_relaxed)) {
			return;
		}
		// the capture window this impact is heard in and the size marks take in it, read together under the lock the window opens and
		// closes under: the size is the one at the impact, and the window is checked again under the lock before it is queued
		std::uint32_t window = 0;
		float         size = 1.0f;
		{
			std::scoped_lock lock(gNotedLock);
			if (!gOpen.load(std::memory_order_relaxed)) {
				return;
			}
			window = gCaptureGen.load(std::memory_order_relaxed);
			size = gMarkSize.load(std::memory_order_relaxed);
		}
		const auto& rd = a_projectile->GetProjectileRuntimeData();
		if (!rd.spell || rd.shooter.native_handle() != gPlayerNative.load(std::memory_order_relaxed)) {
			return;
		}
		// values only, off the main thread too: what this AddImpact handed over and the projectile's own fields (its parent cell's
		// id); the place is worked out by the main thread (Capture)
		const auto* cell = a_projectile->GetParentCell();
		NotedImpact n{ a_impact->desiredTargetLoc, a_impact->negativeVelocity, rd.spell->GetFormID(), cell ? cell->GetFormID() : 0, size, a_impact->collidee };
		// on the main thread (the usual AddImpact) the struck actor's feet are read now, at the impact itself
		if (Crossfire::OnMainThread()) {
			if (const auto hit = a_impact->collidee.get(); hit && hit->As<RE::Actor>()) {
				n.feet = hit->GetPositionZ();
			}
		}
		std::scoped_lock lock(gNotedLock);
		// a window closed (and drained) or opened again since: this impact belongs to none
		if (window != gCaptureGen.load(std::memory_order_relaxed) || !gOpen.load(std::memory_order_relaxed)) {
			return;
		}
		// a spray still on the same ground is handed back the impact it already holds: that is no new impact. A new projectile
		// whose impact reuses a freed one's address is new
		const auto from = a_projectile->GetFormID();
		auto       last = std::ranges::find(gLastNoted, from, &LastImpact::from);
		if (last == gLastNoted.end()) {
			last = gLastNoted.begin() + static_cast<std::ptrdiff_t>(gLastNext);
			gLastNext = (gLastNext + 1) % gLastNoted.size();
			*last = { from, nullptr };
		}
		if (last->impact != a_impact && gNoted.size() < 64) {
			gNoted.push_back(n);
		}
		last->impact = a_impact;
	}

	bool MarksOpen() noexcept { return gOpen.load(std::memory_order_relaxed); }

	bool MarksAtRest() { return gPool.All().empty() && gLooks.empty() && gCrackles.empty() && !gOpen.load(std::memory_order_relaxed); }

	bool MarksQuiet() { return !gOpen.load(std::memory_order_relaxed); }

	float MarksNextChange(const Settings& a_s)
	{
		if (gPool.All().empty()) {
			return std::numeric_limits<float>::max();
		}
		// the pass wakes at the first of these and hands UpdateMarks the whole span slept (AdvanceSpan ages it exactly)
		float next = gPool.SecondsToNext(RulesOf(a_s));
		for (const auto& [id, c] : gCrackles) {
			next = (std::min)(next, c.next - gClock);
		}
		return next;
	}

	namespace
	{
		// the size the player's impacts are made at now, focus pull included (Surge.cpp publishes the same for its hit effects)
		[[nodiscard]] float ImpactNow(const Settings& a_s)
		{
			const auto surge = SurgeNow();
			return Surge::ImpactSize(surge.power * surge.pull, a_s.impactGrowth);
		}

		// the size a mark left now takes: as big as the player's spells and their impacts are (UpdateSurge ran earlier this frame: Meters.cpp's order)
		[[nodiscard]] float MarkSizeNow(const Settings& a_s) { return a_s.spellGrowth && a_s.impactsGrow ? ImpactNow(a_s) : 1.0f; }

		// a load door or fast travel is no game load: the marks left in another place end here, before any of them can hurt
		// an actor of this place standing at the same coordinates
		void DropElsewhere(RE::PlayerCharacter* player)
		{
			if (const auto here = PlaceOf(player)) {
				static std::vector<std::uint32_t> elsewhere;
				elsewhere.clear();
				gPool.DropElsewhere(here, elsewhere);
				for (const auto id : elsewhere) {
					EndLook(id);
				}
			}
		}

		// Overheating or in Surge: the hook hears the player's impacts, and the ones it heard since the last pass leave their marks
		void Hear(RE::PlayerCharacter* player, const Marks::Rules& r, const Settings& a_s)
		{
			gPlayerNative = player->GetHandle().native_handle();
			const float size = MarkSizeNow(a_s);
			// opening: a hook that raced the last closing may have left an impact behind; the new window's number and its first size
			// are published before the hook may hear anything, so an impact is noted with this window's size or not at all
			if (!gOpen.load(std::memory_order_relaxed)) {
				ForgetImpacts();
				{
					std::scoped_lock lock(gNotedLock);
					gCaptureGen.fetch_add(1, std::memory_order_relaxed);
					gMarkSize = size;
				}
				gOpen = true;
			}
			Capture(player, r, size);
			gMarkSize = size;  // the impacts landing before the next pass take this frame's size
		}

		// below that nothing new is captured and the hook hears nothing - but what it accepted while open still leaves its mark
		void Deaf(RE::PlayerCharacter* player, const Marks::Rules& r, const Settings& a_s)
		{
			if (!gOpen.load(std::memory_order_relaxed)) {
				return;
			}
			{
				// closed under the hook's lock: an impact the hook accepted after this enqueues no more (its window's number is gone)
				std::scoped_lock lock(gNotedLock);
				gOpen = false;
				gCaptureGen.fetch_add(1, std::memory_order_relaxed);
			}
			Capture(player, r, MarkSizeNow(a_s));
			ForgetImpacts();
		}

		// each shock mark crackles again every half second, as big as it is, while its cell is still loaded
		void Crackle(float a_dt)
		{
			gClock += std::isfinite(a_dt) ? std::clamp(a_dt, 0.0f, 60.0f) : 0.0f;
			for (auto& [id, c] : gCrackles) {
				if (gClock < c.next) {
					continue;
				}
				c.next = gClock + 0.5f;
				const auto* mark = gPool.Find(id);
				auto*       cell = c.cell ? RE::TESForm::LookupByID<RE::TESObjectCELL>(c.cell) : nullptr;
				if (mark && cell && cell->IsAttached()) {
					PlaySparksAt(c.at, cell, kShock, 1.6f * mark->size);
				}
			}
		}

		// one clock, the mark's: its look is given the time the mark has left at every pass (each half second at least), refreshed or with
		// MarkSeconds changed too, and a little over, so it is EndLook that ends it, never a clock of its own
		void KeepLooks(const Marks::Rules& r)
		{
			for (const auto& m : gPool.All()) {
				if (const auto it = gLooks.find(m.id); it != gLooks.end() && it->second) {
					it->second->lifetime = it->second->age + std::max(r.life - m.age, 0.0f) + 0.5f;
				}
			}
		}
	}

	void UpdateMarks(const MeterView& a_v, const Settings& a_s, float a_dt)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player || !a_s.enabled || !a_s.marks) {
			// once: nothing is left after the first release (an empty pool reads size 1, as ReleaseMarks leaves it), so a pass
			// with the marks off costs no lock or clear; an impact a racing hook noted meanwhile is forgotten at the next opening
			if (!MarksAtRest()) {
				ReleaseMarks();
			}
			return;
		}
		const auto r = RulesOf(a_s);
		const bool surge = a_v.state == Heat::Meter::State::kSurge;
		// kept from frame to frame so a frame allocates nothing (main thread only)
		static std::vector<std::uint32_t> ended;
		static std::vector<Marks::Due>    ticked;
		ended.clear();
		ticked.clear();
		DropElsewhere(player);
		// the marks already there age through this span first: an impact heard below lands now, at age 0 with its full tick timer. A mark that ticks and then ends within one span still hurts with that tick: its place, element and size from before
		static std::vector<Marks::Mark> before;
		before.assign(gPool.All().begin(), gPool.All().end());
		gPool.AdvanceSpan(a_dt, r, ended, ticked);
		static std::vector<Marks::Mark> spanned;
		spanned.assign(gPool.All().begin(), gPool.All().end());
		if (surge || (a_v.state == Heat::Meter::State::kBuilding && a_v.stage >= Heat::Stage::kOverheating)) {
			Hear(player, r, a_s);
		} else {
			Deaf(player, r, a_s);
			if (gPool.All().empty() && ended.empty()) {
				// nothing to place, age, end or hurt; a mark dropped elsewhere since still leaves the count at none
				gAlive = 0;
				gSize = 1.0f;
				return;
			}
		}
		for (const auto id : ended) {
			EndLook(id);
		}
		Crackle(a_dt);
		float largest = 1.0f;
		for (const auto& m : gPool.All()) {
			largest = (std::max)(largest, m.size);
		}
		gSize = largest;
		KeepLooks(r);
		if (a_s.markHurt) {
			HurtAround(ticked, spanned, before, r, a_s, surge, player);
		}
		gAlive = static_cast<std::uint32_t>(gPool.All().size());
	}

	void ReleaseMarks()
	{
		for (const auto& m : gPool.All()) {
			EndLook(m.id);
		}
		gLooks.clear();
		gCrackles.clear();
		gPool.Clear();
		gOnce.Clear();
		ForgetImpacts();
		gAlive = 0;
		gSize = 1.0f;
		gMarkSize = 1.0f;
	}

	MarksView MarksNow() { return { gAlive.load(), gMade.load(), gHurt.load(), gSize.load() }; }
}
