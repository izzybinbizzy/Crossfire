// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// Spell struggles, on the game's main thread, inside the pass (ClashPass.cpp). Two hostile streams - sprays, held beams,
// breath - that meet lock together, and the stronger caster pushes the meeting point back until it breaks through.
// Core decides everything that can be decided without the game (who may lock, how hard each side pushes, the contest
// over time, where the meeting point is); this file reads the actors, feeds Core, and carries out what each step says:
// a locked beam or spray is cut short at the meeting point (a spray's hits past it dropped), the loser pays magicka for being
// pushed back, and a breakthrough breaks the loser's cast, staggers and hurts them.

#include "ClashShared.h"
#include "Plugin.h"
#include "Translation.h"

#include "CrossfireAPI.h"

#include <cstdio>
#include <cstring>
#include <limits>

namespace Crossfire
{
	namespace
	{
		using Core::Vec3;

		// one side of a struggle, as it was when the lock began (the class of actor, its name) and as it last streamed
		struct SideRec
		{
			RE::ObjectRefHandle            ref;
			bool                           player{ false }, npc{ false }, dragon{ false }, creature{ false };
			bool                           breath{ false };
			Info                           leading;  // its costliest stream seen, kept when it is not seen for a frame
			float                          power{ 1.0f };
			RE::MagicSystem::CastingSource source{ RE::MagicSystem::CastingSource::kOther };
			std::string                    name;
		};

		struct Rec
		{
			SideRec a, b;
		};

		// a locked beam cut short: its own range, to give back when it is no longer locked
		struct BeamHold
		{
			RE::ProjectileHandle handle;
			RE::FormID           form{ 0 };       // a spray's key in gFlameCut
			float                range0{ 0.0f };  // how far it reaches, for the cut: its own range, else its record's
			float                kept{ 0.0f };    // its own range field as found, given back exactly (0 stays 0)
			bool                 held{ false };   // this frame
		};

		Core::StruggleBook                          gBook;
		std::unordered_map<std::uint64_t, Rec>      gRecs;
		std::unordered_map<std::uint32_t, BeamHold> gBeams;
		// a locked spray's reach and where the spray stood, both taken on the main thread - read by the FlameProjectile hit
		// hook, which may run off it: keyed by the projectile's form id, a field read there, never a handle made there
		struct FlameCut
		{
			float      reach{ 0.0f };
			Core::Vec3 from;
			bool       occupied{ false };  // someone other than the two casters stands in it before the meeting point
		};
		std::mutex                                                  gFlameCutLock;
		std::unordered_map<RE::FormID, FlameCut>                    gFlameCut;
		std::atomic<std::size_t>                                    gFlameCuts{ 0 };  // gFlameCut's size, read by the hooks first
		std::unordered_set<std::uint64_t>                           gTried;           // pairs that may not lock this frame
		std::unordered_map<std::uint32_t, std::vector<std::size_t>> gBy;              // shooter -> its streams this frame
		std::span<const StreamRef>                                  gStreams;
		std::uint64_t                                               gEngagements = 0;
		std::uint32_t                                               gFrame = 0;
		Heat::Meter::State                                          gMyState{ Heat::Meter::State::kBuilding };  // the player's bar last frame
		std::mutex                                                  gViewLock;
		StruggleView                                                gView;
		// gView.active for the render thread's cheap look (the struggle bar sleeps on it)
		std::atomic<bool> gViewLive{ false };

		[[nodiscard]] RE::NiPointer<RE::Actor> ActorOf(const RE::ObjectRefHandle& a_handle)
		{
			auto  ref = a_handle.get();
			auto* actor = ref ? ref->As<RE::Actor>() : nullptr;
			return RE::NiPointer<RE::Actor>(actor);
		}

		[[nodiscard]] bool Alive(RE::Actor* a_actor)
		{
			return a_actor && !a_actor->IsDead() && !a_actor->IsDisabled() && a_actor->Is3DLoaded();
		}

		// an actor's kind, by a keyword of Skyrim.esm on its race or its own record. Actor::IsDragon and IsHumanoid ask the default-object
		// table, which CommonLibSSE-NG reads at the wrong place on AE (the plugin framework, section 2)
		[[nodiscard]] bool IsKind(RE::Actor* a_actor, const RE::BGSKeyword* a_kind)
		{
			if (!a_actor || !a_kind) {
				return false;
			}
			const auto* race = a_actor->GetRace();
			const auto* base = a_actor->GetActorBase();
			return (race && race->HasKeyword(a_kind)) || (base && base->HasKeyword(a_kind));
		}

		[[nodiscard]] bool IsDragon(RE::Actor* a_actor)
		{
			static auto* const kDragon = RE::TESForm::LookupByID<RE::BGSKeyword>(0x35D59);  // ActorTypeDragon
			return IsKind(a_actor, kDragon);
		}

		[[nodiscard]] bool IsPerson(RE::Actor* a_actor)
		{
			static auto* const kPerson = RE::TESForm::LookupByID<RE::BGSKeyword>(0x13794);  // ActorTypeNPC
			return IsKind(a_actor, kPerson);
		}

		// a shooter's streams this frame, or null
		[[nodiscard]] const std::vector<std::size_t>* StreamsOf(std::uint32_t a_shooter)
		{
			const auto it = gBy.find(a_shooter);
			return it != gBy.end() ? &it->second : nullptr;
		}

		[[nodiscard]] float AV(RE::Actor* a_actor, RE::ActorValue a_av)
		{
			auto*       owner = a_actor ? a_actor->AsActorValueOwner() : nullptr;
			const float v = owner ? owner->GetActorValue(a_av) : 0.0f;
			return std::isfinite(v) ? v : 0.0f;
		}

		// Alteration, Conjuration, Destruction, Illusion, Restoration as 0..4; -1 for anything else
		[[nodiscard]] int SchoolIndex(RE::ActorValue a_av) noexcept
		{
			const auto i = static_cast<int>(a_av) - static_cast<int>(RE::ActorValue::kAlteration);
			return i >= 0 && i < 5 ? i : -1;
		}

		[[nodiscard]] const char* SchoolName(int a_i) noexcept
		{
			constexpr const char* kNames[]{ "Alteration", "Conjuration", "Destruction", "Illusion", "Restoration" };
			return a_i >= 0 && a_i < 5 ? kNames[a_i] : "Level";
		}

		[[nodiscard]] Vec3 ActorPoint(RE::Actor* a_actor) { return V(a_actor->GetPosition()) + Vec3{ 0.0f, 0.0f, 100.0f }; }

		// where a side's stream comes from, first match wins: a beam's own start; the hand's magic node (read through the
		// caster field - never GetMagicCaster, which may make one); the side's particle nearest its actor; the actor + 100 z
		[[nodiscard]] Vec3 MuzzleOf(RE::Actor* a_actor, RE::MagicSystem::CastingSource a_source, const std::vector<std::size_t>* a_streams)
		{
			const Vec3 at = V(a_actor->GetPosition());
			if (a_streams) {
				for (const auto i : *a_streams) {
					const auto& s = gStreams[i];
					if (s.info->stream == Core::Stream::kBeam && Core::Finite(s.now)) {
						return s.now;
					}
				}
			}
			if (const auto i = std::to_underlying(a_source); i < 4) {
				if (auto* mc = a_actor->GetActorRuntimeData().magicCasters[i]; mc && mc->magicNode) {
					const Vec3 p = V(mc->magicNode->world.translate);
					if (Core::Finite(p) && Core::Length(p - at) < 1000.0f) {
						return p;
					}
				}
			}
			if (a_streams) {
				float best = std::numeric_limits<float>::max();
				Vec3  bestP{};
				for (const auto i : *a_streams) {
					const auto& s = gStreams[i];
					const float d = Core::Length(s.now - at);
					if (std::isfinite(d) && d < best) {
						best = d;
						bestP = s.now;
					}
				}
				if (best < std::numeric_limits<float>::max()) {
					return bestP;
				}
			}
			return ActorPoint(a_actor);
		}

		[[nodiscard]] float ReachOf(const StreamRef& a_s)
		{
			if (a_s.info->stream == Core::Stream::kBeam) {
				// a locked beam's range is the cut Enforce wrote at the front: its reach is the range it had before
				const auto  held = gBeams.find(a_s.native);
				const float r = held != gBeams.end() ? held->second.range0 : a_s.projectile->GetProjectileRuntimeData().range;
				return Core::StreamReach(std::isfinite(r) && r > 0.0f ? r : a_s.base->data.range, 0.0f, 0.0f);
			}
			return Core::StreamReach(a_s.base->data.range, a_s.base->data.speed, a_s.base->data.lifetime);
		}

		// the words of the shout this breath came from: 1..3, 1 if not found
		[[nodiscard]] int WordsOf(RE::Actor* a_actor, const RE::MagicItem* a_spell)
		{
			if (auto* shout = a_actor ? a_actor->GetCurrentShout() : nullptr) {
				for (int i = 0; i < 3; ++i) {
					if (shout->variations[i].spell && shout->variations[i].spell == a_spell) {
						return i + 1;
					}
				}
			}
			return 1;
		}

		[[nodiscard]] bool DualCasting(RE::Actor* a_actor, RE::MagicSystem::CastingSource a_source)
		{
			if (const auto i = std::to_underlying(a_source); i < 4) {
				if (auto* mc = a_actor->GetActorRuntimeData().magicCasters[i]) {
					return mc->GetIsDualCasting();
				}
			}
			return false;
		}

		// one side's push, from the live actor
		[[nodiscard]] Core::Caster CasterOf(RE::Actor* a_actor, const SideRec& a_side, bool a_twoHands, bool a_opposesPlayer,
			const Core::Config& a_cfg)
		{
			const auto&          sc = a_cfg.struggle;
			Core::Caster         c;
			const float          level = static_cast<float>(a_actor->GetLevel());
			const int            own = SchoolIndex(a_side.leading.skill);
			std::array<float, 5> schools{};
			if (sc.skillSource == 0 && own >= 0) {
				schools[static_cast<std::size_t>(own)] = AV(a_actor, a_side.leading.skill);
			} else {
				for (int i = 0; i < 5; ++i) {
					schools[static_cast<std::size_t>(i)] = AV(a_actor, static_cast<RE::ActorValue>(static_cast<int>(RE::ActorValue::kAlteration) + i));
				}
			}
			const float picked = Core::PickSkill(std::span<const float, 5>(schools), own, sc.skillSource);
			c.skill = Core::MagicSkill(picked, level, a_side.creature, a_side.breath);
			c.level = level;
			c.cost = a_side.breath ? sc.breathStrength : std::max(a_side.leading.cost, a_cfg.tuning.minSpellStrength);
			c.school = !a_side.breath && own >= 0;
			c.paysMagicka = !a_side.breath && !a_side.leading.staff && !a_side.leading.scroll;
			if (c.paysMagicka) {
				const float max = std::max(1.0f, a_actor->GetActorValueMax(RE::ActorValue::kMagicka));
				c.magicka = std::clamp(AV(a_actor, RE::ActorValue::kMagicka) / max, 0.0f, 1.0f);
			}
			c.dual = a_twoHands || a_side.leading.staff || DualCasting(a_actor, a_side.source);
			c.mult = Core::PowerMult(a_opposesPlayer, a_side.dragon, a_side.breath ? WordsOf(a_actor, a_side.leading.spell) : 0, sc);
			return c;
		}

		// the side's streams this frame that come at the other side: which are seen, the costliest, two hands at once
		struct Seen
		{
			bool             seen{ false };
			bool             streaming{ false };  // any stream at all (for kDeclined)
			bool             twoHands{ false };
			const StreamRef* leading{ nullptr };
		};

		// a stream of one side comes at the other: a beam aims at it; a spray or breath sits at the hand, so the corridor alone held a
		// lock for a caster who had turned away - it is in the corridor AND aims at the other side
		[[nodiscard]] bool Aims(const StreamRef& a_s, Vec3 a_from, Vec3 a_to)
		{
			if (a_s.info->stream == Core::Stream::kBeam) {
				return Core::BeamAims(a_s.now, a_s.dir, a_to, a_s.radius);
			}
			return Core::InCorridor(Core::Project(a_s.now, a_from, a_to), Core::Length(a_to - a_from), a_s.radius) &&
			       Core::BeamAims(a_s.now, a_s.dir, a_to, a_s.radius);
		}

		[[nodiscard]] Seen Look(std::uint32_t a_shooter, Vec3 a_from, Vec3 a_to)
		{
			Seen       out;
			const auto it = gBy.find(a_shooter);
			if (it == gBy.end()) {
				return out;
			}
			out.streaming = !it->second.empty();
			bool sources[4]{};
			for (const auto i : it->second) {
				const auto& s = gStreams[i];
				if (!Aims(s, a_from, a_to)) {
					continue;
				}
				out.seen = true;
				if (const auto k = std::to_underlying(s.source); k < 4) {
					sources[k] = true;
				}
				if (!out.leading || s.info->cost > out.leading->info->cost) {
					out.leading = &s;
				}
			}
			out.twoHands = sources[0] && sources[1];  // the left and the right hand; the voice is no hand
			return out;
		}

		void Take(SideRec& a_side, const StreamRef& a_s)
		{
			a_side.leading = *a_s.info;
			a_side.power = a_s.power;
			a_side.source = a_s.source;
			a_side.breath = a_s.info->stream == Core::Stream::kBreath;
		}

		// a stream entry of this shooter to take an explosion from (its costliest one)
		[[nodiscard]] const StreamRef* AnyStream(std::uint32_t a_shooter)
		{
			const auto it = gBy.find(a_shooter);
			if (it == gBy.end() || it->second.empty()) {
				return nullptr;
			}
			const StreamRef* best = nullptr;
			for (const auto i : it->second) {
				if (!best || gStreams[i].info->cost > best->info->cost) {
					best = &gStreams[i];
				}
			}
			return best;
		}

		// a_grind: a spark between two pulses, which shows no design; a pulse, a lock's start, shove and end show theirs
		void BurstFor(std::uint32_t a_first, std::uint32_t a_second, Vec3 a_at, std::uint64_t a_key, const Core::Config& a_cfg, bool a_grind = false)
		{
			if (!a_cfg.struggle.lockBursts) {
				return;
			}
			// the designs only on the lock's pulse (Core::kKnotBeat): on every spark they stack up and wash the picture white
			const auto* first = AnyStream(a_first);
			const auto* second = AnyStream(a_second);
			BurstLock(first ? first->entry : kNoEntry, second ? second->entry : kNoEntry, a_at, a_key, a_cfg, !a_grind);
		}

		void Shake(float a_base, Vec3 a_at, float a_seconds, const Core::Config& a_cfg)
		{
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!player || !Core::Finite(a_at)) {
				return;
			}
			const float strength = Core::ShakeStrength(a_base, Core::Length(a_at - V(player->GetPosition())), a_cfg.struggle);
			if (strength > 0.0f) {
				RE::ShakeCamera(strength, N(a_at), a_seconds);
			}
		}

		void Message(const std::string& a_text, const Core::Config& a_cfg)
		{
			if (a_cfg.struggle.messages && !a_text.empty()) {
				RE::SendHUDMessage::ShowHUDMessage(a_text.c_str());
			}
		}

		// "began", "overwhelmed" ... to other plugins (CFST) and, with ModEvents on, to Papyrus
		void Tell(std::uint8_t a_event, const Core::Struggle& a_s, const Rec& a_r, Vec3 a_at, std::uint8_t a_winner, const Core::Config& a_cfg)
		{
			CrossfireAPI::Struggle msg;
			msg.event = a_event;
			msg.elementA = static_cast<std::uint8_t>(a_r.a.leading.element);
			msg.elementB = static_cast<std::uint8_t>(a_r.b.leading.element);
			msg.winner = a_winner;
			msg.x = a_at.x;
			msg.y = a_at.y;
			msg.z = a_at.z;
			msg.balance = a_s.balance;
			auto ra = a_r.a.ref.get();
			auto rb = a_r.b.ref.get();
			msg.shooterA = ra ? ra->GetFormID() : 0;
			msg.shooterB = rb ? rb->GetFormID() : 0;
			if (auto* messaging = SKSE::GetMessagingInterface()) {
				messaging->Dispatch(CrossfireAPI::kStruggle, &msg, sizeof(msg), nullptr);
			}
			if (!a_cfg.modEvents) {
				return;
			}
			if (auto* source = SKSE::GetModCallbackEventSource()) {
				constexpr const char* kNames[]{ "began", "overwhelmed", "gave way", "draw", "ended" };
				float                 num = 0.0f;
				if (a_winner == 1) {
					num = a_r.a.player ? 1.0f : (a_r.b.player ? -1.0f : 0.0f);
				} else if (a_winner == 2) {
					num = a_r.b.player ? 1.0f : (a_r.a.player ? -1.0f : 0.0f);
				}
				auto*                  sender = a_winner == 2 ? rb.get() : ra.get();
				SKSE::ModCallbackEvent event{ "Crossfire_Struggle",
					std::format("{},{},{}", kNames[std::min<std::size_t>(a_event, 4)], Core::ElementName(a_r.a.leading.element),
						Core::ElementName(a_r.b.leading.element)),
					num, sender };
				source->SendEvent(&event);
			}
		}

		[[nodiscard]] bool CanStagger(RE::Actor* a_actor, bool a_player, const Core::Config& a_cfg)
		{
			const auto& sc = a_cfg.struggle;
			if (!sc.stagger || (a_player && !sc.staggerPlayer) || !a_actor) {
				return false;
			}
			return !a_actor->IsDead() && !a_actor->IsInKillMove() && !a_actor->IsOnMount() && !a_actor->IsInRagdollState() && !IsDragon(a_actor);
		}

		// a_from: where the blow comes from, so the one staggered reels away from it
		void Stagger(RE::Actor* a_actor, float a_magnitude, Vec3 a_from)
		{
			a_actor->SetGraphVariableFloat("staggerDirection", Core::StaggerDirection(V(a_actor->GetPosition()), a_actor->GetAngleZ(), a_from));
			a_actor->SetGraphVariableFloat("staggerMagnitude", a_magnitude);
			a_actor->NotifyAnimationGraph("staggerStart");
		}

		// dead of the hit just dealt, or dying of it before the game has said so: never someone the game only brings to their knees (an
		// essential one, or a protected one at anyone's hand but the player's)
		[[nodiscard]] bool Killed(RE::Actor* a_loser, bool a_byPlayer)
		{
			if (a_loser->IsDead()) {
				return true;
			}
			return AV(a_loser, RE::ActorValue::kHealth) <= 0.0f && !a_loser->IsEssential() && (a_byPlayer || !a_loser->IsProtected());
		}

		void BreakCast(RE::Actor* a_actor, const SideRec& a_side, const Core::Config& a_cfg)
		{
			if (!a_cfg.struggle.breakCast || a_side.breath || a_side.dragon || !a_side.leading.spell) {
				return;
			}
			for (auto* mc : a_actor->GetActorRuntimeData().magicCasters) {
				if (mc && mc->currentSpell == a_side.leading.spell) {
					mc->InterruptCast(false);  // only the hand that lost
				}
			}
		}

		// the game's own Fear on up to 8 enemies of the player near the victim and below its level
		void Intimidate(RE::Actor* a_victim)
		{
			auto* fear = FearSpell();
			auto* player = RE::PlayerCharacter::GetSingleton();
			auto* lists = RE::ProcessLists::GetSingleton();
			auto* caster = player ? player->GetMagicCaster(RE::MagicSystem::CastingSource::kInstant) : nullptr;
			if (!fear || !player || !lists || !caster) {
				return;
			}
			const auto level = a_victim->GetLevel();
			const Vec3 at = V(a_victim->GetPosition());
			int        n = 0;
			lists->ForEachHighActor([&](RE::Actor* a) {
				if (n >= 8) {
					return RE::BSContainer::ForEachResult::kStop;
				}
				if (a && a != a_victim && Alive(a) && a->GetLevel() < level && a->IsHostileToActor(player) &&
					Core::Length(V(a->GetPosition()) - at) <= 1750.0f) {
					caster->CastSpellImmediate(fear, false, a, 1.0f, false, 1000.0f, player);
					++n;
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
		}

		// one struggle with all it stands on this frame
		struct Duel
		{
			std::uint64_t            key{ 0 };
			Core::Struggle&          s;
			Rec&                     r;
			RE::NiPointer<RE::Actor> a, b;  // may be null: a side can unload in the middle of a lock
			Core::Front              front{};
			// where the streams meet, or half way between the casters while there is no front
			[[nodiscard]] Vec3 Middle() const { return front.valid ? front.point : Core::Lerp(s.muzzleA, s.muzzleB, 0.5f); }
		};

		// every stream this shooter has in the frame goes now
		void Fizzle(std::uint32_t a_shooter)
		{
			if (const auto* streams = StreamsOf(a_shooter)) {
				for (const auto i : *streams) {
					Snuff(gStreams[i].entry);
				}
			}
		}

		void Overwhelmed(Duel& a_d, bool a_aWon, const Core::Config& a_cfg)
		{
			auto&       a_s = a_d.s;
			auto&       a_r = a_d.r;
			const auto& sc = a_cfg.struggle;
			auto&       gs = Counters();
			SideRec&    W = a_aWon ? a_r.a : a_r.b;
			SideRec&    L = a_aWon ? a_r.b : a_r.a;
			RE::Actor*  winner = a_aWon ? a_d.a.get() : a_d.b.get();
			RE::Actor*  loser = a_aWon ? a_d.b.get() : a_d.a.get();
			const auto  lShooter = a_aWon ? a_s.b : a_s.a;
			const float lead = std::abs(a_s.lead);
			gs.overwhelms.fetch_add(1, std::memory_order_relaxed);

			// the burst first: a projectile leaves its cell as it is killed, and the loser's burst needs one to be placed in
			const Vec3 at = a_d.Middle();
			BurstFor(a_aWon ? a_s.a : a_s.b, lShooter, at, a_d.key, a_cfg);
			// 1. every stream of the loser goes now (it keeps fizzling while it reels: Reeling)
			Fizzle(lShooter);
			bool killed = false;
			if (loser) {
				BreakCast(loser, L, a_cfg);  // 2
				if (CanStagger(loser, L.player, a_cfg)) {
					Stagger(loser, Core::StaggerFor(a_s.lead, sc), a_aWon ? a_s.muzzleA : a_s.muzzleB);  // 3
				}
				if (sc.overwhelmDamage > 0.0f && winner) {  // 4
					const float resist = W.leading.resist == RE::ActorValue::kNone ? 0.0f : AV(loser, W.leading.resist);
					const float hit = Core::OverwhelmHit(W.leading.magnitude * W.power, a_s.lead, resist, sc);
					if (hit > 0.0f) {
						loser->DoDamage(hit, winner, false);
						if (W.leading.absorb) {
							const float missing = -winner->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kHealth);
							if (std::isfinite(missing) && missing > 0.0f) {
								winner->AsActorValueOwner()->RestoreActorValue(RE::ActorValue::kHealth, std::min(hit, missing));
							}
						}
					}
				}
				killed = Killed(loser, W.player);                     // 5
				if (killed && sc.finishers && !L.player && winner) {  // 6
					if (auto* proc = loser->GetActorRuntimeData().currentProcess) {
						const Vec3 from = a_aWon ? a_s.muzzleA : a_s.muzzleB;
						proc->KnockExplosion(loser, N(from), sc.finisherForce * (0.5f + lead));
					}
				}
				if (killed && sc.intimidate && W.player) {  // 7
					Intimidate(loser);
				}
			}
			if (W.player) {  // 8
				gs.won.fetch_add(1, std::memory_order_relaxed);
				// a staff and a scroll teach nothing in the game, so nothing here
				if (!W.breath && !W.leading.staff && !W.leading.scroll && sc.xp > 0.0f && W.leading.skill != RE::ActorValue::kNone) {
					if (auto* player = RE::PlayerCharacter::GetSingleton()) {
						player->AddSkillExperience(W.leading.skill, killed ? 2.0f * sc.xp : sc.xp);
					}
				}
			}
			if (L.player) {
				gs.lost.fetch_add(1, std::memory_order_relaxed);
			}
			if (W.player) {  // 9
				Message(Translation::Fill(Translation::T("{} is overwhelmed."), L.name), a_cfg);
			} else if (L.player) {
				Message(Translation::Fill(Translation::T("Overwhelmed by {}."), W.name), a_cfg);
			}
			Shake(1.0f, at, 0.6f, a_cfg);  // 10
			Tell(1, a_s, a_r, at, a_aWon ? 1 : 2, a_cfg);
			if (a_cfg.debugLog) {
				SKSE::log::info("struggle: {} overwhelms {} (lead {:.2f}, {:.1f} s){}", W.name, L.name, a_s.lead, a_s.age, killed ? ", killed" : "");
			}
		}

		void Ended(Core::StruggleEvent a_event, Duel& a_d, bool a_aWon, const Core::Config& a_cfg)
		{
			auto&      gs = Counters();
			auto&      a_s = a_d.s;
			auto&      a_r = a_d.r;
			const Vec3 at = a_d.Middle();
			const auto key = a_d.key;
			switch (a_event) {
			case Core::StruggleEvent::kOverwhelmed:
				Overwhelmed(a_d, a_aWon, a_cfg);
				break;
			case Core::StruggleEvent::kGaveWay:
				{
					gs.gaveWay.fetch_add(1, std::memory_order_relaxed);
					// aWon: B stopped
					const SideRec& stopped = a_aWon ? a_r.b : a_r.a;
					const SideRec& other = a_aWon ? a_r.a : a_r.b;
					if (other.player && !stopped.player) {
						Message(Translation::Fill(Translation::T("{} gives way."), stopped.name), a_cfg);
					}
					BurstFor(a_s.a, a_s.b, at, key, a_cfg);
					Shake(0.3f, at, 0.3f, a_cfg);
					Tell(2, a_s, a_r, at, 0, a_cfg);
					break;
				}
			case Core::StruggleEvent::kDraw:
				{
					gs.draws.fetch_add(1, std::memory_order_relaxed);
					BurstFor(a_s.a, a_s.b, at, key, a_cfg);
					const float half = 0.5f * Core::StaggerFor(0.0f, a_cfg.struggle);
					for (auto [actor, side] : { std::pair<RE::Actor*, SideRec*>{ a_d.a.get(), &a_r.a }, std::pair<RE::Actor*, SideRec*>{ a_d.b.get(), &a_r.b } }) {
						if (!actor) {
							continue;
						}
						if (CanStagger(actor, side->player, a_cfg)) {
							Stagger(actor, half, at);
						}
						BreakCast(actor, *side, a_cfg);
					}
					if (a_r.a.player || a_r.b.player) {
						Message(Translation::T("The spells burst between the casters."), a_cfg);
					}
					Tell(3, a_s, a_r, at, 0, a_cfg);
					break;
				}
			case Core::StruggleEvent::kReleased:
			case Core::StruggleEvent::kCalledOff:
				Tell(4, a_s, a_r, at, 0, a_cfg);
				break;
			default:
				break;
			}
			constexpr const char* kNames[]{ "none", "overwhelmed", "gave way", "draw", "released", "called off", "gone" };
			StruggleEvent(kNames[std::min<std::size_t>(std::to_underlying(a_event), 6)], a_r.a.name, a_r.b.name, a_s.balance, a_s.age);
			if (a_cfg.debugLog && a_event != Core::StruggleEvent::kOverwhelmed) {
				SKSE::log::info("struggle: {} vs {} ended: {} (balance {:.2f}, {:.1f} s)", a_r.a.name, a_r.b.name,
					kNames[std::min<std::size_t>(std::to_underlying(a_event), 6)], a_s.balance, a_s.age);
			}
		}

		// someone other than the two casters, alive, in a locked spray between its hand and the meeting point
		[[nodiscard]] bool SomeoneBetween(const StreamRef& a_stream, const Core::Struggle& a_s, float a_reach)
		{
			auto* lists = RE::ProcessLists::GetSingleton();
			if (!lists) {
				return false;
			}
			const auto stands = [&](RE::Actor* a) {
				return a && !a->IsDead() && !a->IsDisabled() &&
				       Core::StandsInStream(V(a->GetPosition()) + Vec3{ 0.0f, 0.0f, 0.6f * a->GetHeight() }, a_stream.now, a_stream.dir, a_reach);
			};
			// the player is in none of the lists
			if (auto* player = RE::PlayerCharacter::GetSingleton(); player) {
				if (const auto me = player->GetHandle().native_handle(); me != a_s.a && me != a_s.b && stands(player)) {
					return true;
				}
			}
			return std::ranges::any_of(lists->highActorHandles, [&](const RE::ActorHandle& a_h) {
				const auto native = a_h.native_handle();
				return native != a_s.a && native != a_s.b && stands(a_h.get().get());
			});
		}

		// cut each side's beams and sprays at the front
		void Enforce(const Core::Struggle& a_s, const Core::Front& a_front, const Core::Config& a_cfg)
		{
			if (!a_front.valid) {
				return;
			}
			for (const bool sideA : { true, false }) {
				const auto it = gBy.find(sideA ? a_s.a : a_s.b);
				if (it == gBy.end()) {
					continue;
				}
				for (const auto i : it->second) {
					const auto& s = gStreams[i];
					// only a stream that comes at the other side is part of the lock (Look's test): one aimed elsewhere - the other hand's
					// spray at another foe - is never cut, and one that turned away is let go (RestoreBeams gives its range back)
					if (!Aims(s, sideA ? a_s.muzzleA : a_s.muzzleB, sideA ? a_s.muzzleB : a_s.muzzleA)) {
						continue;
					}
					// every stream that locks is a beam or a spray, and a spray (Flames, Frostbite, a breath) is ONE long-lived
					// FlameProjectile at the hand that reaches out to its range (ClashClassify: ProjectileFlame -> kStream), so
					// both are cut at the front
					const bool flame = s.projectile->GetFormType() == RE::FormType::ProjectileFlame;
					// BeamsStop is about beams only; a spray is always stopped at the front
					if (!flame && !a_cfg.struggle.beamsStop) {
						continue;
					}
					auto& rd = s.projectile->GetProjectileRuntimeData();
					auto [h, fresh] = gBeams.try_emplace(s.native);
					if (fresh) {
						h->second.handle = s.handle;
						h->second.form = s.projectile->GetFormID();
						h->second.range0 = std::isfinite(rd.range) && rd.range > 0.0f ? rd.range : s.base->data.range;
						h->second.kept = rd.range;
					}
					const float cut = Core::BeamCut(a_front, s.now, s.dir, h->second.range0);
					if (std::isfinite(cut) && cut > 0.0f) {
						rd.range = cut;
						// measured with two AI mages locked 9.9 s: both kept losing health through the whole lock - a
						// FlameProjectile does not honour a range written after launch.
						// Its hits are dropped past the cut instead (FlameAddImpact, main.cpp's hook)
						if (flame) {
							const bool       occupied = SomeoneBetween(s, a_s, cut);
							std::scoped_lock lock(gFlameCutLock);
							gFlameCut.insert_or_assign(h->second.form, FlameCut{ cut, s.now, occupied });
							gFlameCuts = gFlameCut.size();
						}
					}
					h->second.held = true;
				}
			}
		}

		void RestoreBeams(bool a_all)
		{
			for (auto it = gBeams.begin(); it != gBeams.end();) {
				if (!a_all && it->second.held) {
					it->second.held = false;
					++it;
					continue;
				}
				if (auto ref = it->second.handle.get()) {
					ref->GetProjectileRuntimeData().range = it->second.kept;
				}
				{
					std::scoped_lock lock(gFlameCutLock);
					gFlameCut.erase(it->second.form);
					gFlameCuts = gFlameCut.size();
				}
				it = gBeams.erase(it);
			}
		}

		// the lock may go on: both casters stand near and are enemies still, and their streams, placed where they are now, reach each other
		[[nodiscard]] bool Holding(Duel& a_d, Vec3 a_me, const Core::Config& a_cfg)
		{
			auto& s = a_d.s;
			auto& r = a_d.r;
			bool  valid = Alive(a_d.a.get()) && Alive(a_d.b.get());
			if (valid) {
				const float da = Core::Length(V(a_d.a->GetPosition()) - a_me), db = Core::Length(V(a_d.b->GetPosition()) - a_me);
				valid = da <= a_cfg.maxDistance && db <= a_cfg.maxDistance;
			}
			if (valid && a_cfg.ignoreAllies) {
				valid = a_d.a->IsHostileToActor(a_d.b.get()) || a_d.b->IsHostileToActor(a_d.a.get());
			}
			if (valid) {
				const Vec3 ma = MuzzleOf(a_d.a.get(), r.a.source, StreamsOf(s.a));
				const Vec3 mb = MuzzleOf(a_d.b.get(), r.b.source, StreamsOf(s.b));
				float      reachA = s.reachA, reachB = s.reachB;
				if (const auto* la = AnyStream(s.a)) {
					reachA = ReachOf(*la);
				}
				if (const auto* lb = AnyStream(s.b)) {
					reachB = ReachOf(*lb);
				}
				Core::Place(s, ma, mb, reachA, reachB);
				const float D = Core::Length(s.muzzleB - s.muzzleA);
				valid = D >= Core::KeepGap(a_cfg.struggle) && Core::InReach(D, s.reachA, s.reachB);
			}
			return valid;
		}

		// Surge Breakpoint: the player's Surge released in the lock shoves it, harder on the beat
		void Released(Duel& a_d, bool a_mine, float a_left, Vec3 a_me, const Core::Config& a_cfg)
		{
			auto& s = a_d.s;
			auto& r = a_d.r;
			if (const float shove = Core::Breakpoint(s, a_mine, a_left, a_cfg.struggle); shove > 0.0f) {
				Plugin::PlayCue(Plugin::Cue::kShove);
				if (const auto f = Core::FrontOf(s); f.valid) {
					BurstFor(s.a, s.b, f.point, a_d.key, a_cfg);
					Shake(0.4f + shove, a_me, 0.4f, a_cfg);
				}
				StruggleEvent(s.shoveOnBeat ? "breakpoint on the beat" : "breakpoint", r.a.name, r.b.name, s.balance, s.age);
				if (a_cfg.debugLog) {
					SKSE::log::info("Surge Breakpoint: the lock shoved {:.2f}{} at {:.1f} s", shove, s.shoveOnBeat ? " (on the beat)" : "", s.age);
				}
			}
		}

		void Drain(RE::Actor* a_actor, float a_amount)
		{
			const float cur = a_actor && a_amount > 0.0f ? AV(a_actor, RE::ActorValue::kMagicka) : 0.0f;
			if (cur > 0.0f) {
				a_actor->AsActorValueOwner()->DamageActorValue(RE::ActorValue::kMagicka, std::min(a_amount, cur));
			}
		}

		// what a step of the contest asks for, in the game: magicka paid, sparks, the beat felt, an ending
		void CarryOut(Duel& a_d, const Core::StruggleStep& step, Vec3 a_me, const Core::Config& a_cfg)
		{
			auto& s = a_d.s;
			auto& r = a_d.r;
			Drain(a_d.a.get(), step.drainA);
			Drain(a_d.b.get(), step.drainB);
			if (step.spark && a_d.front.valid) {
				BurstFor(s.a, s.b, a_d.front.point, a_d.key, a_cfg, !step.beat);
			}
			// the lock thumps on its pulse, the beat Surge Breakpoint is timed to
			if (step.beat && s.phase == Core::Phase::kLocked && (r.a.player || r.b.player) && a_d.front.valid) {
				const float towardMe = std::max(0.0f, r.a.player ? -s.balance : s.balance);
				Shake(0.15f * (0.5f + towardMe), a_me, 0.3f, a_cfg);
			}
			if (step.event != Core::StruggleEvent::kNone && step.event != Core::StruggleEvent::kGone) {
				Ended(step.event, a_d, step.aWon, a_cfg);
			}

			// fronts: each side's stream ends where they meet; a loser that reels has nothing left
			if (s.phase == Core::Phase::kLocked) {
				Enforce(s, a_d.front, a_cfg);
			} else if (s.phase == Core::Phase::kBroken) {
				Fizzle(s.aWon ? s.b : s.a);
			}
		}

		void Publish(const Core::Config& a_cfg)
		{
			StruggleView v;
			const auto&  sc = a_cfg.struggle;
			v.bar = sc.bar;
			auto*      player = RE::PlayerCharacter::GetSingleton();
			const auto me = player ? player->GetHandle().native_handle() : 0;
			for (const auto& [key, s] : gBook) {
				if (s.phase != Core::Phase::kLocked || (s.a != me && s.b != me)) {
					continue;
				}
				const auto rit = gRecs.find(key);
				if (rit == gRecs.end()) {
					continue;
				}
				const bool     meA = s.a == me;
				const SideRec& mine = meA ? rit->second.a : rit->second.b;
				const SideRec& theirs = meA ? rit->second.b : rit->second.a;
				v.active = true;
				v.balance = meA ? s.balance : -s.balance;  // + : pushing toward them (A pushes toward +1)
				v.seconds = s.age;
				v.shoveAge = s.shoveAge;
				v.shoveOnBeat = s.shoveOnBeat;
				v.myColor = mine.leading.light.value_or(Core::LookTint(mine.leading.look));
				v.theirColor = theirs.leading.light.value_or(Core::LookTint(theirs.leading.look));
				v.mine = static_cast<std::uint8_t>(mine.leading.element);
				v.theirs = static_cast<std::uint8_t>(theirs.leading.element);
				auto       actorMe = ActorOf(mine.ref);
				auto       actorThem = ActorOf(theirs.ref);
				const auto skillOf = [](RE::Actor* a, const SideRec& side) {
					if (!a) {
						return 0;
					}
					if (side.breath) {
						return static_cast<int>(std::min<std::uint16_t>(a->GetLevel(), 100));
					}
					const int own = SchoolIndex(side.leading.skill);
					return static_cast<int>(own >= 0 ? AV(a, side.leading.skill) : static_cast<float>(a->GetLevel()));
				};
				v.mySkill = skillOf(actorMe.get(), mine);
				v.theirSkill = skillOf(actorThem.get(), theirs);
				std::snprintf(v.school, sizeof(v.school), "%s", mine.breath ? "Thu'um" : SchoolName(SchoolIndex(mine.leading.skill)));
				std::snprintf(v.theirSchool, sizeof(v.theirSchool), "%s", theirs.breath ? "Thu'um" : SchoolName(SchoolIndex(theirs.leading.skill)));
				// a name cut to its buffer ends before a letter it cannot hold whole (UTF-8), so the bar never draws half a letter
				const auto copyName = [](char* a_to, std::size_t a_size, std::string_view a_name) {
					std::size_t n = (std::min)(a_name.size(), a_size - 1);
					if (n < a_name.size()) {
						while (n > 0 && (static_cast<unsigned char>(a_name[n]) & 0xC0) == 0x80) {
							--n;
						}
					}
					std::memcpy(a_to, a_name.data(), n);
					a_to[n] = '\0';
				};
				copyName(v.foe, sizeof(v.foe), theirs.name);
				copyName(v.me, sizeof(v.me), mine.name);
				break;
			}
			gViewLive.store(v.active, std::memory_order_relaxed);
			std::scoped_lock lock(gViewLock);
			gView = v;
		}
	}

	namespace Struggles
	{
		bool Reeling(std::uint32_t a_shooter) { return a_shooter != 0 && gBook.Loser(a_shooter); }

		bool Holds(std::uint32_t a, std::uint32_t b) { return gBook.Holds(a, b); }

		bool Active() { return gBook.Size() != 0 || !gBeams.empty(); }

		bool Cutting() noexcept { return gFlameCuts.load(std::memory_order_relaxed) != 0; }

		bool FlamePicksNone(RE::Projectile* a_flame)
		{
			if (!a_flame || gFlameCuts.load() == 0) {
				return false;
			}
			const auto       form = a_flame->GetFormID();
			std::scoped_lock lock(gFlameCutLock);
			const auto       it = gFlameCut.find(form);
			return it != gFlameCut.end() && !it->second.occupied;
		}

		bool FlameHitPastFront(RE::Projectile* a_flame, const RE::NiPoint3& a_at)
		{
			if (!a_flame || gFlameCuts.load() == 0) {
				return false;
			}
			const auto form = a_flame->GetFormID();
			FlameCut   cut;
			{
				std::scoped_lock lock(gFlameCutLock);
				const auto       it = gFlameCut.find(form);
				if (it == gFlameCut.end()) {
					return false;
				}
				cut = it->second;
			}
			return Core::Length(Core::Vec3{ a_at.x, a_at.y, a_at.z } - cut.from) > cut.reach;
		}

		void Reset(bool a_restoreBeams)
		{
			if (a_restoreBeams) {
				RestoreBeams(true);
			}
			gBeams.clear();
			{
				std::scoped_lock lock(gFlameCutLock);
				gFlameCut.clear();
				gFlameCuts = 0;
			}
			gBook.Clear();
			gRecs.clear();
			gTried.clear();
			gBy.clear();
			gStreams = {};
			gViewLive.store(false, std::memory_order_relaxed);
			std::scoped_lock lock(gViewLock);
			gView = {};
		}

		void Frame(std::span<const StreamRef> a_streams, const Core::Config& a_cfg, float a_delta, std::uint32_t a_frame)
		{
			const auto& sc = a_cfg.struggle;
			if (!sc.enabled) {
				if (Active()) {
					Reset(true);
				}
				return;
			}
			gStreams = a_streams;
			gFrame = a_frame;
			// a shooter seen last frame keeps its list for reuse; one not seen is forgotten, so the map never grows
			std::erase_if(gBy, [](const auto& a_entry) { return a_entry.second.empty(); });
			for (auto& [who, list] : gBy) {
				list.clear();
			}
			gTried.clear();
			for (std::size_t i = 0; i < a_streams.size(); ++i) {
				gBy[a_streams[i].shooter].push_back(i);
			}

			auto*      player = RE::PlayerCharacter::GetSingleton();
			const Vec3 me = player ? V(player->GetPosition()) : Vec3{};
			const auto meHandle = player ? player->GetHandle().native_handle() : 0;
			// kept from frame to frame so a frame allocates nothing (main thread only)
			static std::vector<std::uint64_t> gone;
			gone.clear();
			// Surge Breakpoint: the player's Surge released this frame (the meters ran just before this pass)
			const auto mine = Plugin::PlayerView();
			const bool released = mine.state == Heat::Meter::State::kSurge && gMyState != Heat::Meter::State::kSurge;
			gMyState = mine.state;
			for (auto& [key, s] : gBook) {
				auto rit = gRecs.find(key);
				if (rit == gRecs.end()) {
					gone.push_back(key);  // cannot happen; forget it
					continue;
				}
				Duel         duel{ key, s, rit->second, ActorOf(rit->second.a.ref), ActorOf(rit->second.b.ref) };
				Core::Sight  sight;
				Core::Caster ca, cb;
				if (s.phase == Core::Phase::kLocked) {
					sight.valid = Holding(duel, me, a_cfg);
					// only a lock that may go on, its streams placed where they are now, so the burst lands at this front. The Surge left after this
					// frame, plus the step this frame's Advance takes off the raised push: both end together
					if (sight.valid && released && meHandle && (s.a == meHandle || s.b == meHandle)) {
						Released(duel, s.a == meHandle, mine.timer + Core::StepOf(a_delta), me, a_cfg);
					}
					if (sight.valid) {
						auto&      r = duel.r;
						const Seen sa = Look(s.a, s.muzzleA, s.muzzleB);
						const Seen sb = Look(s.b, s.muzzleB, s.muzzleA);
						sight.seenA = sa.seen;
						sight.seenB = sb.seen;
						if (sa.leading) {
							Take(r.a, *sa.leading);
						}
						if (sb.leading) {
							Take(r.b, *sb.leading);
						}
						ca = CasterOf(duel.a.get(), r.a, sa.twoHands, r.b.player, a_cfg);
						cb = CasterOf(duel.b.get(), r.b, sb.twoHands, r.a.player, a_cfg);
					}
				} else if (s.phase == Core::Phase::kDeclined) {
					// a pair whose chance missed waits until one of them stops: any stream at all counts
					sight.seenA = StreamsOf(s.a) && !StreamsOf(s.a)->empty();
					sight.seenB = StreamsOf(s.b) && !StreamsOf(s.b)->empty();
				}
				const auto step = Core::Advance(s, ca, cb, sight, a_delta, sc);
				if (s.phase == Core::Phase::kLocked || step.event != Core::StruggleEvent::kNone) {
					duel.front = Core::FrontOf(s);
				}
				CarryOut(duel, step, me, a_cfg);
				if (step.event == Core::StruggleEvent::kGone) {
					gone.push_back(key);
				}
			}
			RestoreBeams(false);
			for (const auto k : gone) {
				gRecs.erase(k);
				gBook.Erase(k);
			}
			Publish(a_cfg);
		}

		bool TryBegin(const StreamRef& a, const StreamRef& b, Core::Vec3 a_point, const Core::Config& a_cfg)
		{
			const auto& sc = a_cfg.struggle;
			const auto  key = Core::PairKey(a.shooter, b.shooter);
			if (auto* s = gBook.Find(a.shooter, b.shooter)) {
				return s->phase == Core::Phase::kLocked || s->phase == Core::Phase::kBroken;
			}
			if (gTried.contains(key) || !a.actor || !b.actor || !a.shooter || !b.shooter) {
				return false;
			}
			if (gBook.Engaged(a.shooter) || gBook.Engaged(b.shooter)) {
				gTried.insert(key);
				return false;
			}
			const auto side = [](const StreamRef& s) {
				Core::LockSide l;
				l.stream = s.info->stream;
				l.actor = true;
				l.alive = Alive(s.actor);
				l.player = s.player;
				l.npc = IsPerson(s.actor);
				l.dragon = IsDragon(s.actor);
				return l;
			};
			const auto la = side(a), lb = side(b);
			const auto action = a_cfg.reactions[static_cast<std::size_t>(a.info->element)][static_cast<std::size_t>(b.info->element)];
			if (!Core::MayLock(la, lb, action, sc)) {
				gTried.insert(key);
				return false;
			}
			const Vec3 ma = MuzzleOf(a.actor, a.source, StreamsOf(a.shooter));
			const Vec3 mb = MuzzleOf(b.actor, b.source, StreamsOf(b.shooter));
			if (!Core::Facing(ma, a.dir, mb, b.dir, sc.minGap)) {
				gTried.insert(key);
				return false;
			}
			const bool bothBeams = la.stream == Core::Stream::kBeam && lb.stream == Core::Stream::kBeam;
			const bool breath = la.stream == Core::Stream::kBreath || lb.stream == Core::Stream::kBreath;
			const bool dragon = la.dragon || lb.dragon;
			const auto seed = Core::Mix(key ^ (++gEngagements << 17) ^ gFrame);
			const auto s = Core::Begin(a.shooter, b.shooter, { .reaction = action, .point = a_point, .muzzleA = ma, .muzzleB = mb, .reachA = ReachOf(a), .reachB = ReachOf(b), .bothBeams = bothBeams, .breath = breath, .dragon = dragon }, seed, sc);

			// the record, in the struggle's own order (a < b)
			const bool       swapped = s.a != a.shooter;
			const StreamRef& first = swapped ? b : a;
			const StreamRef& second = swapped ? a : b;
			Rec              r;
			for (auto [rec, sref] : { std::pair<SideRec*, const StreamRef*>{ &r.a, &first }, std::pair<SideRec*, const StreamRef*>{ &r.b, &second } }) {
				rec->ref = sref->shooterHandle;
				rec->player = sref->player;
				rec->npc = IsPerson(sref->actor);
				rec->dragon = IsDragon(sref->actor);
				rec->creature = !rec->player && !rec->npc && !rec->dragon;
				const char* name = sref->actor->GetDisplayFullName();
				rec->name = name && *name ? name : Translation::T("Someone");
				Take(*rec, *sref);
			}
			auto& put = gBook.Put(s);
			gRecs.insert_or_assign(key, r);
			if (put.phase != Core::Phase::kLocked) {
				return false;  // the chance missed: they pass through each other until one stops
			}
			auto& gs = Counters();
			gs.struggles.fetch_add(1, std::memory_order_relaxed);
			BurstFor(put.a, put.b, a_point, key, a_cfg);
			if (r.a.player || r.b.player) {
				Shake(0.5f, a_point, 0.4f, a_cfg);
			}
			Tell(0, put, r, a_point, 0, a_cfg);
			if (a_cfg.debugLog) {
				auto       aa = ActorOf(r.a.ref), ab = ActorOf(r.b.ref);
				const bool na = r.b.player, nb = r.a.player;
				const auto pa = aa ? CasterOf(aa.get(), r.a, false, na, a_cfg) : Core::Caster{};
				const auto pb = ab ? CasterOf(ab.get(), r.b, false, nb, a_cfg) : Core::Caster{};
				const auto kind = [](const SideRec& a_side) { return a_side.dragon ? "a dragon" : a_side.creature ? "a creature" :
					                                                                                                "a person"; };
				SKSE::log::info(
					"struggle: {} ({}, {} {:.0f}, level {:.0f}, magicka {:.2f}, log power {:.2f}) locks with {} ({}, {} {:.0f}, level {:.0f}, "
					"magicka {:.2f}, log power {:.2f}); lead {:.2f}, meet at {:.2f}",
					r.a.name, kind(r.a), SchoolName(SchoolIndex(r.a.leading.skill)), pa.skill, pa.level, pa.magicka, Core::LogPower(pa, sc), r.b.name, kind(r.b),
					SchoolName(SchoolIndex(r.b.leading.skill)), pb.skill, pb.level, pb.magicka, Core::LogPower(pb, sc),
					Core::Advantage(pa, pb, sc), put.startShare);
			}
			StruggleEvent("locked", r.a.name, r.b.name, 0.0f, 0.0f);  // balance 0: the streams have just met
			return true;
		}
	}

	StruggleView StruggleNow()
	{
		std::scoped_lock lock(gViewLock);
		return gView;
	}

	bool StruggleLive() noexcept { return gViewLive.load(std::memory_order_relaxed); }
}
