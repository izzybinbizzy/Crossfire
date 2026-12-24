// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The overcharge on the spells themselves (Surge.h has the numbers). On the main thread, in the meters' pass (Meters.cpp's
// Frame, before the hand lights), each frame while any of it moves - SurgeAtRest ends it:
//   - GROWTH: the casting art in each of the player's hands and every spell projectile of the player's are scaled by the
//     Surge bar's fill (Surge::Growth, eased so it never jumps) and their own animations run faster by the ferocity
//     (every time controller under them: the particle emitters, the flicker, the texture scroll). It is the game's own
//     model, made bigger and fiercer - nothing new is drawn. A beam is not scaled (that would stretch it past its target).
//     The player's explosions and hazards keep the size their spells had when they were made (the hooks in main.cpp note
//     each one), and the hit effects the player's spells leave on targets run as fiercely as the spells.
//   - THE RED ZONE: Heat in the red outside Surge makes the spells pulse, stutter and blink out (Surge::WildAt),
//     each hand and each projectile on its own, the hand lights blinking with them.
//   - THE FOCUS: as Surge fires the spells draw in and swell back (Surge::FocusPull), then hold steady.
//   - BURNOUT: through the cooldown, with Burnout flicker on, the spells sputter out and back (Surge::Shows) and the
//     hand lights dip with them (HandLightFactor, read by Hands.cpp).
//   - OUR OWN EFFECTS (meshes\Crossfire\<Focus|Sparks><Fire|Frost|Shock|Arcane>.nif): as Surge fires, motes rush
//     into each casting hand and flare there (Focus flare); in the red zone a hand spits a few sparks when its spell swells
//     or blinks out (Sparks in the red). Each is played once where the hand is, as the game plays an impact - no form is
//     made - and moved with the hand while it lasts. The look is the hand's spell's element; a model that is not installed
//     is never asked for.
//   - LINGERING, each capped and scaled by the Heat: after heavy
//     casting (Hot or hotter as a hand's cast ends) the hand keeps spitting embers / frost / sparks a while (Hand embers) and a
//     light of the spell's color hangs on it and fades out (Hand afterglow); whoever the player's spell hits (Warm or hotter)
//     gets a light that fades out on them (Hit afterglow) and smoulders a moment (Smoulder). The embers and smoulder are the
//     Sparks models above; the lights are ClashLights.cpp's.
// Every value is written from a remembered base, as the hand lights are (Hands.cpp): a value someone else has written since
// is taken as the new base, and a node or controller no longer ours is put back as it was found.

#include "ClashShared.h"
#include "Kept.h"
#include "Surge.h"
#include "Plugin.h"
#include "Wait.h"

#include <chrono>
#include <array>
#include <iterator>
#include <optional>

namespace Plugin
{
	namespace
	{
		constexpr std::uint32_t kKeepFrames = 2;  // a node or controller not met in this pass or the last is put back (which pass, not how long)
		constexpr float         kEaseRate = 6.0f;
		constexpr float         kWildEaseRate = 8.0f;
		constexpr std::size_t   kMostSpawned = 32;
		constexpr std::size_t   kMostGrown = 64;    // the player's spells in flight grown in a frame
		constexpr float         kSparkGap = 0.3f;   // a hand spits sparks at most this often, seconds
		constexpr float         kFlareLife = 1.0f;  // how long the game keeps each effect: past its last particle
		constexpr float         kSparkLife = 0.8f;
		constexpr std::uint32_t kSpawnFlags = 7;     // as the clash bursts are played (ClashPass.cpp ModelHere)
		constexpr float         kEmberGap = 0.35f;   // a lingering hand or target spits again this often, seconds
		constexpr std::size_t   kMostLingering = 8;  // hands and targets lingering at once
		constexpr float         kHitAgain = 0.6f;    // the same target lingers again at most this often (a stream hits many times a second)

		// our effect models: [effect][look], look = a hand shape (Crossfire::Core::HandShape: 0 magic, 1 fire, 2 frost, 3 shock);
		// the burnout's steam has one model, kept as look 0
		enum Effect : std::size_t
		{
			kFlare,
			kSparks,
			kVent
		};
		constexpr std::array<const char*, 3>      kEffectNames{ "Focus", "Sparks", "Vent" };
		constexpr std::array<const char*, 4>      kLookNames{ "Arcane", "Fire", "Frost", "Shock" };
		std::array<std::array<std::string, 4>, 3> gModels{};  // the model's name under meshes\, empty when it is not installed
		constexpr std::size_t                     kModelCount = 2 * 4 + 1;
		constexpr float                           kVentLife = 1.3f;     // a puff of steam: past its last particle
		constexpr float                           kVentSeconds = 2.0f;  // the steam rises this long from the burnout's start
		constexpr float                           kVentGap = 0.7f;      // a hand puffs again this often: three puffs
		bool                                      gModelsRead = false;

		struct Grown
		{
			RE::NiPointer<RE::NiAVObject> node;
			float                         base{ 1.0f }, written{ -1.0f };
			bool                          culled{ false };  // we hid it (the sputter)
			std::uint32_t                 frame{ 0 };
			int                           sizeStep{ -1 }, speedStep{ -1 };  // the 1 % steps last written (Surge::SizeStep)
			float                         speed{ 1.0f };                    // the ferocity last written, exactly
			bool                          shown{ true };
			// the controllers sped under it (gControllers' keys, looked up there, never followed): a steady model asks only its own
			std::vector<const RE::NiTimeController*> ctrls;
		};

		struct Sped
		{
			RE::NiPointer<RE::NiTimeController> ctrl;
			float                               base{ 1.0f }, written{ -1.0f };
			std::uint32_t                       frame{ 0 };
			const RE::NiAVObject*               root{ nullptr };  // the model it was sped under: compared only, never followed
		};

		// an explosion or hazard made while the spells were grown
		struct Spawned
		{
			RE::FormID          id{ 0 };  // as the hook noted it
			RE::ObjectRefHandle ref;      // taken on the main thread, at its first look
			float               size{ 1.0f };
			bool                hazard{ false };
			bool                owned{ false };  // read as the player's
			Wait                wait{};          // for its model
		};

		auto&         gNodes = Kept::Make<std::unordered_map<RE::NiAVObject*, Grown>>();
		auto&         gControllers = Kept::Make<std::unordered_map<RE::NiTimeController*, Sped>>();
		std::uint32_t gFrame = 1;
		float         gPower = 1.0f;  // eased
		// the growth's target last frame, and a timed sleep just ended (main thread)
		float        gTarget = 1.0f;
		bool         gSnap = false;
		float        gWild = 0.0f;  // eased
		float        gTime = 0.0f;
		float        gFocusFrom = -1.0f;
		Surge::Phase gPhase = Surge::Phase::kBuilding;

		// from the hooks, any thread: form ids, never a handle made there, each with the impact size the pass published when it was made
		struct NotedSpawn
		{
			RE::FormID id{ 0 };
			float      size{ 1.0f };
		};
		std::mutex              gNoteLock;
		std::vector<NotedSpawn> gNoted;
		std::vector<Spawned>    gSpawned;            // main thread
		std::atomic<float>      gImpactNow{ 1.0f };  // the size an explosion or hazard of the player's made now takes (Surge::ImpactSize)

		float                      gSparkAt[2]{ -10.0f, -10.0f };  // when each hand last spat sparks
		std::uint32_t              gSparkTick[2]{ 0, 0 };          // the red zone's step each hand last looked at
		std::atomic<float>         gPowerNow{ 1.0f }, gWildNow{ 0.0f }, gPullNow{ 1.0f };
		std::atomic<float>         gLight[2]{ 1.0f, 1.0f };
		std::atomic<std::size_t>   gArts{ 0 }, gProjectiles{ 0 }, gOut{ 0 }, gImpacts{ 0 }, gHits{ 0 };
		std::atomic<std::uint32_t> gExplosions{ 0 }, gHazards{ 0 }, gFlares{ 0 }, gFlashes{ 0 }, gSparks{ 0 }, gModelsFound{ 0 }, gVents{ 0 };
		// main thread: until when the burnout's steam rises, and each hand's next puff
		float gVentUntil{ -1.0f };
		float gVentNext[2]{ 0.0f, 0.0f };

		// once, on the main thread: which of our effect models are installed (loose or in an archive)
		void FindModels()
		{
			std::uint32_t found = 0;
			for (std::size_t e = 0; e < kEffectNames.size(); ++e) {
				for (std::size_t l = 0; l < (e == kVent ? 1 : kLookNames.size()); ++l) {
					const auto                   name = e == kVent ? std::string("Crossfire\\Vent.nif") :
					                                                 std::format("Crossfire\\{}{}.nif", kEffectNames[e], kLookNames[l]);
					RE::BSResourceNiBinaryStream stream("meshes\\" + name);
					gModels[e][l] = stream.good() ? name : std::string();
					found += stream.good() ? 1 : 0;
				}
			}
			gModelsFound = found;
			// marked read only here: a scan a throw broke off is tried again by the next call; a missing model stays missing
			gModelsRead = true;
			SKSE::log::info("effect models found: {} of {}", found, kModelCount);
		}

		// a hand's spell: the one it is casting, else the one it holds
		[[nodiscard]] const RE::MagicItem* SpellOfHand(RE::PlayerCharacter* a_player, std::size_t a_hand, const RE::MagicCaster* a_caster)
		{
			const RE::MagicItem* spell = a_caster ? a_caster->currentSpell : nullptr;
			if (!spell && a_hand < 2) {
				spell = a_player->GetActorRuntimeData().selectedSpells[a_hand];
			}
			return spell;
		}

		// our effects that ride along with a hand while they last (a temp effect stays where it was played)
		struct Riding
		{
			RE::NiPointer<RE::BSTempEffect> effect;
			std::size_t                     hand{ 0 };
			float                           until{ 0.0f };
			RE::NiPointer<RE::NiAVObject>   follow;  // a hit target's node it rides with instead of a hand
		};
		auto& gRiding = Kept::Make<std::vector<Riding>>();  // main thread

		[[nodiscard]] bool Finite(const RE::NiPoint3& a_p) { return std::isfinite(a_p.x) && std::isfinite(a_p.y) && std::isfinite(a_p.z); }

		// where a hand is now: its casting art, else its magic node
		[[nodiscard]] const RE::NiAVObject* HandNode(RE::PlayerCharacter* a_player, std::size_t a_hand)
		{
			auto* caster = a_hand < 2 ? a_player->GetActorRuntimeData().magicCasters[a_hand] : nullptr;
			if (!caster) {
				return nullptr;
			}
			if (const auto* art = caster->castingArtData.attachedArt.get()) {
				return art;
			}
			return caster->GetMagicNode();
		}

		// one of our effects as it is to play
		struct Showing
		{
			Effect                              effect{};
			std::size_t                         look{ 0 };
			float                               scale{ 1.0f }, life{ 1.0f };
			std::optional<Crossfire::Core::Rgb> color{};            // the spell's, taken once its mesh is in
			RE::NiAVObject*                     follow{ nullptr };  // a hit target's node it rides with instead of the hand
			bool                                rides{ true };      // false: it stays where it rose
		};

		// an effect played once where a hand is, as the game plays an impact, then kept on what it rides with. False: nothing was played
		bool PlayAt(RE::PlayerCharacter* a_player, std::size_t a_hand, const RE::NiAVObject* a_at, const Showing& a_what)
		{
			const auto& model = gModels[a_what.effect][a_what.look];
			auto*       cell = a_player->GetParentCell();
			const auto& at = a_at->world.translate;
			if (model.empty() || !cell || !Finite(at)) {
				return false;
			}
			auto* shown = RE::BSTempEffectParticle::Spawn(cell, a_what.life, model.c_str(), RE::NiPoint3{}, at, a_what.scale, kSpawnFlags, nullptr);
			if (shown && a_what.color) {
				Crossfire::TintArt(shown, *a_what.color);
			}
			if (shown && a_what.rides && gRiding.size() < 32) {
				gRiding.push_back({ RE::NiPointer<RE::BSTempEffect>(shown), a_hand, gTime + a_what.life, RE::NiPointer<RE::NiAVObject>(a_what.follow) });
			}
			return shown != nullptr;
		}

		// once a frame: each riding effect moved by as much as its hand moved
		void Ride(RE::PlayerCharacter* a_player)
		{
			std::erase_if(gRiding, [&](Riding& r) {
				auto* shown = static_cast<RE::BSTempEffectParticle*>(r.effect.get());
				if (!shown || !a_player || gTime > r.until) {
					return true;
				}
				const auto* hand = r.follow ? r.follow.get() : HandNode(a_player, r.hand);
				auto*       object = shown->particleObject.get();
				if (hand && object && Finite(hand->world.translate) && Finite(object->world.translate)) {
					object->local.translate += hand->world.translate - object->world.translate;
				}
				return false;
			});
		}

		// ------------------------------------------------------------------ lingering
		struct Lingering
		{
			RE::NiPointer<RE::NiAVObject> on;  // a hit target's node; empty for a hand (looked up afresh each time)
			std::size_t                   hand{ 2 };
			std::size_t                   look{ 0 };
			float                         scale{ 1.0f };
			float                         next{ 0.0f }, until{ 0.0f };
			const RE::NiAVObject*         top{ nullptr };          // a target's: the top of its tree when hit (Crossfire::TopOf), only compared
			Crossfire::Core::Rgb          color{ 255, 255, 255 };  // the spell's (Crossfire::LookOfSpell), for its embers' tint
		};
		// by form id: the hit event's thread makes no handle
		struct NotedHit
		{
			RE::FormID target{ 0 };
			RE::FormID source{ 0 };
			// its Heat's share past Warm when it landed, by that moment's Warm: judged as it was, whatever changed since
			float share{ 0.0f };
		};
		struct RecentHit
		{
			RE::FormID target{ 0 };
			float      at{ 0.0f };
		};
		auto&                      gLingering = Kept::Make<std::vector<Lingering>>();  // main thread
		std::vector<RecentHit>     gRecentHits;
		RE::FormID                 gCasting[2]{ 0, 0 };  // each hand's spell being cast last frame, by form id (a spell made in play can go)
		std::mutex                 gHitLock;
		std::vector<NotedHit>      gNotedHits;  // from the hit event, any thread
		std::atomic<std::uint32_t> gEmbers{ 0 }, gAfterglows{ 0 }, gHitGlows{ 0 }, gSmoulders{ 0 };

		// Surge::Lingers from one of the Heat bar's stages up, as the bar shows it
		[[nodiscard]] float LingersNow(Heat::Meter::State a_state, float a_heat, float a_from) noexcept
		{
			return Surge::Lingers(a_state == Heat::Meter::State::kSurge ? Surge::Phase::kSurge : Surge::Phase::kBuilding, a_heat / Heat::kFull, a_from / Heat::kFull);
		}

		// a hand's cast just ended: from Hot up its embers keep falling and its light fades out
		void CastEnded(RE::PlayerCharacter* a_player, std::size_t a_hand, const RE::MagicItem* a_spell, const MeterView& a_v, const Settings& a_s)
		{
			const float k = LingersNow(a_v.state, a_v.heat, Heat::ThresholdsOf(a_s.tuning)[1]);  // from Hot, as the stage shown reads it
			if (k <= 0.0f) {
				return;
			}
			// one look for every effect of a spell: its clash design's family and color (Crossfire::LookOfSpell)
			const auto sl = Crossfire::LookOfSpell(a_spell);
			const auto shape = Crossfire::Core::HandShape(sl.look);
			if (a_s.handEmbers) {
				std::erase_if(gLingering, [a_hand](const Lingering& l) { return l.hand == a_hand; });
				if (gLingering.size() < kMostLingering) {
					// as big as the spell: the embers grow with the spells' own growth
					gLingering.push_back({ {}, a_hand, shape, (0.6f + 0.4f * k) * std::sqrt(gPower), gTime, gTime + 1.5f + 2.5f * k, nullptr, sl.color });
				}
			}
			// on the third-person hand in both views: the caster's own node is the first-person one in first person
			if (a_s.handAfterglow) {
				if (const auto spot = HandLightSpot(a_player, a_hand); spot.node) {
					if (Crossfire::LightAfterglow(spot.node, sl.color, 180.0f + 120.0f * k, 0.8f + 0.8f * k, 0.8f + 1.4f * k, spot.at)) {
						++gAfterglows;
					}
				}
			}
		}

		// the hits noted since the last frame: from Warm up, a light that fades out on the target and a smoulder on them
		void TakeHits(const Settings& a_s)
		{
			static std::vector<NotedHit> hits;  // main thread: kept, so the swap below hands the shared list its room back
			hits.clear();
			{
				std::scoped_lock lock(gHitLock);
				hits.swap(gNotedHits);
			}
			// on the real clock: gTime stands still while the pass sleeps between hits, so a hit after a sleep was held back as recent
			static const auto start = std::chrono::steady_clock::now();
			const float       now = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
			std::erase_if(gRecentHits, [now](const RecentHit& r) { return now - r.at > kHitAgain; });
			if (!(a_s.hitAfterglow || a_s.smoulder)) {
				return;
			}
			static const RE::BSFixedString chest{ "NPC Spine2 [Spn2]" };
			for (const auto& h : hits) {
				// each hit by its share past Warm as it landed (NoteHit): a hit taken after a sleep or a settings change is judged as it was
				const float k = h.share;
				if (k <= 0.0f) {
					continue;
				}
				if (std::ranges::any_of(gRecentHits, [&h](const RecentHit& r) { return r.target == h.target; })) {
					continue;
				}
				auto*       target = RE::TESForm::LookupByID<RE::Actor>(h.target);
				const auto* spell = RE::TESForm::LookupByID<RE::MagicItem>(h.source);
				auto*       root = target ? target->Get3D() : nullptr;
				if (!Counted(spell) || !root || target->IsDead()) {
					continue;
				}
				// an afterglow and a smoulder are a harmful spell's, on someone who is no friend: a heal cast on a follower leaves neither
				const auto* effect = MainEffect(spell);
				auto*       player = RE::PlayerCharacter::GetSingleton();
				if (!effect || !(effect->IsHostile() || effect->IsDetrimental()) || !player || !target->IsHostileToActor(player)) {
					continue;
				}
				auto* at = root->GetObjectByName(chest);
				at = at ? at : root;
				gRecentHits.push_back({ h.target, now });
				const auto sl = Crossfire::LookOfSpell(spell);
				if (auto* node = a_s.hitAfterglow ? at->AsNode() : nullptr) {
					// it hangs at the chest, higher than a hand: brighter and wider than the hand's to reach the ground round them
					if (Crossfire::LightAfterglow(node, sl.color, 240.0f + 120.0f * k, (1.4f + 1.0f * k) * a_s.hitGlowStrength, 1.2f + 1.5f * k)) {
						++gHitGlows;
					}
				}
				if (a_s.smoulder && gLingering.size() < kMostLingering) {
					gLingering.push_back({ RE::NiPointer<RE::NiAVObject>(at), 2, Crossfire::Core::HandShape(sl.look), 0.5f + 0.3f * k, gTime,
						gTime + 1.5f + 2.0f * k, Crossfire::TopOf(at), sl.color });
				}
			}
		}

		// once a frame: each lingering hand or target spits its embers again, until its time is up
		void Linger(RE::PlayerCharacter* a_player)
		{
			std::erase_if(gLingering, [a_player](Lingering& l) {
				// a target's node keeps its parent when the actor unloads: the top of its tree tells
				if (gTime > l.until || (l.on && (!l.on->parent || Crossfire::TopOf(l.on.get()) != l.top))) {
					return true;
				}
				if (gTime < l.next) {
					return false;
				}
				l.next = gTime + kEmberGap;
				const bool            hand = !l.on;
				const RE::NiAVObject* at = hand ? HandNode(a_player, l.hand) : l.on.get();
				if (at && PlayAt(a_player, hand ? l.hand : 0, at, { .effect = kSparks, .look = l.look, .scale = l.scale, .life = kSparkLife, .color = l.color, .follow = l.on.get() })) {
					++(hand ? gEmbers : gSmoulders);
				}
				return false;
			});
		}

		// a_forget: nothing else of ours is on it either (its speed is its own) - at its own size and showing it is then let go
		void Grow(RE::NiAVObject* a_node, float a_scale, bool a_shows, bool a_forget = true)
		{
			if (!a_node) {
				return;
			}
			// back at its own size and showing: put back and forgotten, so nothing keeps scanning for it every frame. One still sped
			// (a beam, never scaled) stays held, so Steady can spare it the walk of its controllers each frame
			if (a_scale == 1.0f && a_shows && a_forget) {
				if (const auto known = gNodes.find(a_node); known != gNodes.end()) {
					auto& g = known->second;
					if (a_node->local.scale == g.written) {
						a_node->local.scale = g.base;
					}
					if (g.culled) {
						a_node->SetAppCulled(false);
					}
					gNodes.erase(known);
				}
				return;
			}
			auto [it, added] = gNodes.try_emplace(a_node);
			auto& g = it->second;
			if (added) {
				g.node.reset(a_node);
				g.base = a_node->local.scale;
			} else if (a_node->local.scale != g.written) {
				g.base = a_node->local.scale;  // someone else wrote it since (the game re-made the art): that is its size now
			}
			g.frame = gFrame;
			const float want = std::isfinite(g.base) && g.base > 0.0f ? g.base * a_scale : a_node->local.scale;
			a_node->local.scale = want;
			g.written = want;
			if (!a_shows && !a_node->GetAppCulled()) {
				a_node->SetAppCulled(true);
				g.culled = true;
			} else if (a_shows && g.culled) {
				a_node->SetAppCulled(false);
				g.culled = false;
			}
		}

		// A controller's clock is frequency x time + phase (time since its start for an app-init one, the game's clock
		// otherwise): a new frequency alone jumps the clock by seconds, and a held stream's particle system then threw its
		// flames far off at every red-zone step. The phase moves with it, so the clock runs on from where it stood.
		void Retime(RE::NiTimeController* a_ctrl, float a_frequency)
		{
			const float old = a_ctrl->frequency;
			if (old == a_frequency || !std::isfinite(a_frequency)) {
				return;
			}
			const bool appInit = a_ctrl->flags.any(RE::NiTimeController::Flag::kAnimType_AppInit);
			a_ctrl->phase = Surge::RetimedPhase(a_ctrl->phase, appInit ? a_ctrl->lastTime - a_ctrl->startTime : a_ctrl->lastTime, old, a_frequency);
			a_ctrl->frequency = a_frequency;
		}

		void Speed(RE::NiTimeController* a_ctrl, float a_ferocity, const RE::NiAVObject* a_root)
		{
			auto [it, added] = gControllers.try_emplace(a_ctrl);
			auto& s = it->second;
			if (added) {
				s.ctrl.reset(a_ctrl);
				s.base = a_ctrl->frequency;
				if (const auto held = gNodes.find(const_cast<RE::NiAVObject*>(a_root)); held != gNodes.end()) {
					held->second.ctrls.push_back(a_ctrl);
				}
			} else if (a_ctrl->frequency != s.written) {
				s.base = a_ctrl->frequency;
			}
			s.frame = gFrame;
			s.root = a_root;
			const float want = std::isfinite(s.base) && s.base > 0.0f ? s.base * a_ferocity : a_ctrl->frequency;
			Retime(a_ctrl, want);
			s.written = a_ctrl->frequency;
		}

		// every time controller under a model: on its nodes, its geometry (a particle system's emitters) and their shaders
		void SpeedAll(RE::NiAVObject* a_root, float a_ferocity)
		{
			if (!a_root) {
				return;
			}
			// back at the game's own speed: what was sped under this model is given its own clock back now, not left a step off it
			if (a_ferocity == 1.0f) {
				std::erase_if(gControllers, [a_root](auto& a_kv) {
					auto& s = a_kv.second;
					if (s.root != a_root) {
						return false;
					}
					if (s.ctrl && s.ctrl->frequency == s.written) {
						Retime(s.ctrl.get(), s.base);
					}
					return true;
				});
				return;
			}
			RE::BSVisit::TraverseScenegraphObjects(a_root, [&](RE::NiAVObject* a_obj) {
				for (auto* c = a_obj->GetControllers(); c; c = c->GetNext()) {
					Speed(c, a_ferocity, a_root);
				}
				if (auto* geom = a_obj->AsGeometry()) {
					if (const auto& prop = geom->GetGeometryRuntimeData().shaderProperty) {
						for (auto* c = prop->GetControllers(); c; c = c->GetNext()) {
							Speed(c, a_ferocity, a_root);
						}
					}
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// the player's hit art in the scene, sped at its 1 % step (SpeedHits): found once, held while it hangs there
		struct HitRoot
		{
			RE::NiPointer<RE::NiAVObject> root;
			int                           speedStep{ -1 };
		};
		constexpr std::size_t kMostHitRoots = 32;
		auto&                 gHitRoots = Kept::Make<std::vector<HitRoot>>();  // main thread

		// the model already holds this size, speed and showing, to 1 % (Surge::SizeStep): nothing is written or walked, it is only
		// kept from being put back (its controllers stay held with it, PutBack)
		[[nodiscard]] bool Steady(RE::NiAVObject* a_node, float a_size, float a_speed, bool a_shows)
		{
			const auto it = a_node ? gNodes.find(a_node) : gNodes.end();
			if (it == gNodes.end()) {
				return false;
			}
			auto& g = it->second;
			// the 1 % steps hold a model grown a step off its own; neutral is put back exactly
			if ((a_size == 1.0f && g.written != g.base) || (a_speed == 1.0f && g.speed != 1.0f)) {
				return false;
			}
			if (g.sizeStep != Surge::SizeStep(a_size) || g.speedStep != Surge::SizeStep(a_speed) || g.shown != a_shows ||
				a_node->local.scale != g.written) {
				return false;
			}
			// sped: a controller under it another writer changed since (its frequency no longer ours) takes that as its new base -
			// the model is walked again (Speed reads it), as its size is when its scale moved
			if (a_speed != 1.0f && std::ranges::any_of(g.ctrls, [a_node](const RE::NiTimeController* a_ctrl) {
					const auto found = gControllers.find(const_cast<RE::NiTimeController*>(a_ctrl));
					if (found == gControllers.end()) {
						return false;
					}
					const auto& s = found->second;
					return s.root == a_node && s.ctrl && s.ctrl->frequency != s.written;
				})) {
				return false;
			}
			g.frame = gFrame;
			return true;
		}

		void MarkSteady(RE::NiAVObject* a_node, float a_size, float a_speed, bool a_shows)
		{
			if (const auto it = a_node ? gNodes.find(a_node) : gNodes.end(); it != gNodes.end()) {
				it->second.sizeStep = Surge::SizeStep(a_size);
				it->second.speedStep = Surge::SizeStep(a_speed);
				it->second.speed = a_speed;
				it->second.shown = a_shows;
			}
		}

		// one grown model this frame: written and walked only when it does not already hold all of it
		void GrowModel(RE::NiAVObject* a_node, float a_size, float a_speed, bool a_shows)
		{
			if (!Steady(a_node, a_size, a_speed, a_shows)) {
				Grow(a_node, a_size, a_shows, a_speed == 1.0f);
				SpeedAll(a_node, a_speed);
				MarkSteady(a_node, a_size, a_speed, a_shows);
			}
		}

		void PutBack()
		{
			std::erase_if(gNodes, [](auto& a_kv) {
				auto& g = a_kv.second;
				if (gFrame - g.frame <= kKeepFrames) {
					return false;
				}
				if (g.node && g.node->local.scale == g.written) {
					g.node->local.scale = g.base;
				}
				if (g.node && g.culled) {
					g.node->SetAppCulled(false);
				}
				return true;
			});
			std::erase_if(gControllers, [](auto& a_kv) {
				auto& s = a_kv.second;
				if (gFrame - s.frame <= kKeepFrames) {
					return false;
				}
				// a steady model is not walked each frame: its controllers stay while the model itself is held
				if (const auto held = gNodes.find(const_cast<RE::NiAVObject*>(s.root)); held != gNodes.end() && gFrame - held->second.frame <= kKeepFrames) {
					return false;
				}
				if (std::ranges::any_of(gHitRoots, [&s](const HitRoot& a_h) { return a_h.root.get() == s.root; })) {
					return false;
				}
				if (s.ctrl && s.ctrl->frequency == s.written) {
					Retime(s.ctrl.get(), s.base);
				}
				return true;
			});
		}

		// the player's spell projectiles this frame (PlayerSpellsNow); the lists are kept from frame to frame so a frame allocates nothing
		auto&                 gSpellProjectiles = Kept::Make<std::vector<RE::NiPointer<RE::Projectile>>>();  // let go at the end of every frame (ReleaseSpellsNow)
		std::uint32_t         gSpellsFrame{ 0 };                                                             // the frame they were gathered in; 0: none
		constexpr std::size_t kMostSpells = 128;                                                             // the player's own; more is a modded storm, not a look
		// the player's spell projectiles as their 3D loads (main.cpp's Load3D hook, any thread): form ids only, never a handle made there
		std::mutex                 gSpellLock;
		std::vector<RE::FormID>    gNotedSpells;  // gSpellLock
		std::vector<RE::FormID>    gMySpells;     // main thread: the noted ones still flying
		std::atomic<bool>          gNoteSpells{ false };
		std::atomic<std::uint32_t> gMyNative{ 0 };  // the player's handle, for the hook's thread
		// Enemy spells grow: the growing enemies' handles for the hook's thread (published each pass, 0 = none), their projectiles
		// noted there as the player's are, and kept here while they fly
		std::array<std::atomic<std::uint32_t>, kMostEnemiesGrowing> gShooters{};
		std::size_t                                                 gShootersShown = 0;  // main thread: how many the last pass published
		std::vector<RE::FormID>                                     gNotedTheirs;        // gSpellLock
		std::vector<RE::FormID>                                     gTheirSpells;        // main thread: the noted ones still flying

		[[nodiscard]] bool GrowingShooter(std::uint32_t a_handle) noexcept
		{
			return a_handle && std::ranges::any_of(gShooters, [a_handle](const auto& a_s) { return a_s.load(std::memory_order_relaxed) == a_handle; });
		}

		// the pass's list into the hook's array: only the slots that change are written
		void PublishShooters(const std::vector<EnemyGrowth>& a_growing)
		{
			const std::size_t n = (std::min)(a_growing.size(), gShooters.size());
			for (std::size_t i = 0; i < (std::max)(n, gShootersShown); ++i) {
				const std::uint32_t want = i < n ? a_growing[i].handle : 0;
				if (gShooters[i].load(std::memory_order_relaxed) != want) {
					gShooters[i].store(want, std::memory_order_relaxed);
				}
			}
			gShootersShown = n;
		}

		// an enemy's spells: the art in its hands and its projectiles in flight, at its own Surge bar's size (Meters.cpp)
		std::size_t GrowEnemySpells(const std::vector<EnemyGrowth>& a_growing, std::size_t& a_projectiles)
		{
			std::size_t arts = 0;
			for (const auto& e : a_growing) {
				for (std::size_t hand = 0; e.actor && hand < 2; ++hand) {
					auto* caster = e.actor->GetActorRuntimeData().magicCasters[hand];
					if (auto* art = caster && (!caster->currentSpell || Counted(caster->currentSpell)) ? caster->castingArtData.attachedArt.get() : nullptr) {
						GrowModel(art, e.size, Surge::Ferocity(e.size), true);
						++arts;
					}
				}
			}
			// the spent ones go first: a list full of them must not shut a new projectile out of the cap
			std::erase_if(gTheirSpells, [](RE::FormID a_id) {
				auto* proj = RE::TESForm::LookupByID<RE::Projectile>(a_id);
				return !proj || proj->IsDeleted() || proj->IsDisabled();
			});
			{
				std::scoped_lock lock(gSpellLock);
				for (const auto id : gNotedTheirs) {
					if (gTheirSpells.size() < kMostSpells && std::ranges::find(gTheirSpells, id) == gTheirSpells.end()) {
						gTheirSpells.push_back(id);
					}
				}
				gNotedTheirs.clear();
			}
			// each while it lives and its caster still grows (a form id of a dead projectile may be given to another)
			std::erase_if(gTheirSpells, [&](RE::FormID a_id) {
				auto* proj = RE::TESForm::LookupByID<RE::Projectile>(a_id);
				if (!proj || proj->IsDeleted() || proj->IsDisabled() || !proj->GetProjectileRuntimeData().spell) {
					return true;
				}
				const auto shooter = proj->GetProjectileRuntimeData().shooter.native_handle();
				const auto it = std::ranges::find(a_growing, shooter, &EnemyGrowth::handle);
				// its shooter not growing now: kept, but not grown (PutBack gives its model back), so it grows again with its shooter -
				// its loaded 3D sends no second Load3D
				if (it == a_growing.end() || !Counted(proj->GetProjectileRuntimeData().spell)) {
					return false;
				}
				if (auto* root = proj->Get3D()) {
					const bool beam = proj->GetFormType() == RE::FormType::ProjectileBeam;
					GrowModel(root, beam ? 1.0f : it->size, Surge::Ferocity(it->size), true);
					++a_projectiles;
				}
				return false;
			});
			return arts;
		}

		// the casting art in the player's hands as the game copies it (NoteArtCopy, any thread): the art objects those hands hold and the size
		// a new copy is made at, both published by the pass; the copies sized there wait, locked, for the pass to take them
		struct Copied
		{
			RE::NiPointer<RE::NiAVObject> node;
			float                         base{ 1.0f }, written{ 1.0f };
			Wait                          wait{};  // to be seen in a hand
		};
		constexpr std::size_t      kMostCopies = 8;
		std::atomic<bool>          gSizeArt{ false };
		std::atomic<float>         gCopySize{ 1.0f };
		std::atomic<bool>          gCopiesWaiting{ false };
		std::atomic<std::uint32_t> gCopiesSized{ 0 };
		std::mutex                 gCopyLock;
		// under gCopyLock
		auto& gCopies = Kept::Make<std::vector<Copied>>();
		// main thread: taken from gCopies, not yet seen in a hand
		auto& gUnattached = Kept::Make<std::vector<Copied>>();

		// one of the two is above the other in the scene (a few levels at most: an art copy and the node it is attached as)
		[[nodiscard]] bool Related(const RE::NiAVObject* a_one, const RE::NiAVObject* a_two) noexcept
		{
			if (!a_one || !a_two) {
				return false;
			}
			const auto above = [](const RE::NiAVObject* a_low, const RE::NiAVObject* a_high) {
				const RE::NiAVObject* at = a_low->parent;
				for (int i = 0; at && i < 8; ++i, at = at->parent) {
					if (at == a_high) {
						return true;
					}
				}
				return false;
			};
			return above(a_one, a_two) || above(a_two, a_one);
		}

		// a sized copy given back its own size, if what it holds is still ours
		void PutCopyBack(const Copied& a_c)
		{
			if (a_c.node && a_c.node->local.scale == a_c.written) {
				a_c.node->local.scale = a_c.base;
			}
		}

		// main thread, before the hands are grown: a sized copy a hand holds now is taken as grown, with the size the game made it at
		// as its base, so the pass never grows it twice; one inside a hand's art (or holding it), or never attached, is put back
		// a_leftCaster, a_rightCaster: the player's
		void TakeCopies(const RE::ActorMagicCaster* a_leftCaster, const RE::ActorMagicCaster* a_rightCaster, std::uint32_t a_frame,
			std::unordered_map<RE::NiAVObject*, Grown>& a_nodes, float a_delta)
		{
			const auto attached = [](const RE::ActorMagicCaster* a_caster) -> RE::NiAVObject* { return a_caster ? a_caster->castingArtData.attachedArt.get() : nullptr; };
			// a hand still waiting for its art's copy: with none waiting, a copy no hand holds is another caster's of the same art
			const auto waits = [&attached](const RE::ActorMagicCaster* a_caster) { return a_caster && a_caster->castingArt && !attached(a_caster); };
			auto*      left = attached(a_leftCaster);
			auto*      right = attached(a_rightCaster);
			const bool waiting = waits(a_leftCaster) || waits(a_rightCaster);
			if (gCopiesWaiting.exchange(false, std::memory_order_acq_rel)) {
				std::scoped_lock lock(gCopyLock);
				std::ranges::move(gCopies, std::back_inserter(gUnattached));
				gCopies.clear();
			}
			std::erase_if(gUnattached, [&](Copied& a_c) {
				auto* node = a_c.node.get();
				if (node && (node == left || node == right)) {
					if (auto [it, added] = a_nodes.try_emplace(node); added) {
						it->second.node = a_c.node;
						it->second.base = a_c.base;
						it->second.written = a_c.written;
						it->second.frame = a_frame;
					}
					return true;
				}
				if (!node || Related(node, left) || Related(node, right) || !waiting || a_c.wait.Over(a_delta, Wait::kInHand)) {
					PutCopyBack(a_c);
					return true;
				}
				return false;
			});
		}

		// every sized copy given back its size and forgotten (switched off, a game loading)
		void DropCopies()
		{
			gSizeArt = false;
			gCopySize = 1.0f;
			{
				std::scoped_lock lock(gCopyLock);
				std::ranges::move(gCopies, std::back_inserter(gUnattached));
				gCopies.clear();
				gCopiesWaiting = false;
			}
			for (const auto& c : gUnattached) {
				PutCopyBack(c);
			}
			gUnattached.clear();
		}

		[[nodiscard]] std::uint32_t SeedOf(const void* a_ptr) noexcept { return static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(a_ptr) >> 4); }

		// the explosions and hazards made since the last frame take the size they were made at (only while it is over 1 and impacts
		// grow); the player's are grown until they are gone, the rest dropped. -> how many were grown this frame
		std::size_t GrowSpawned(RE::PlayerCharacter* a_player, bool a_on, float a_delta)
		{
			// the spent ones go first: a list full of them must not shut a new one out of the cap
			std::erase_if(gSpawned, [](const Spawned& a_sp) {
				const auto ref = a_sp.ref.get();
				return a_sp.ref && (!ref || ref->IsDeleted() || ref->IsDisabled());
			});
			{
				std::scoped_lock lock(gNoteLock);
				for (const auto& n : gNoted) {
					const bool known = std::ranges::any_of(gSpawned, [&n](const Spawned& a_sp) { return a_sp.id == n.id; });
					if (a_on && n.size > 1.001f && !known && gSpawned.size() < kMostSpawned) {
						gSpawned.push_back({ n.id, {}, n.size });
					}
				}
				gNoted.clear();
			}
			std::size_t grown = 0;
			std::erase_if(gSpawned, [&](Spawned& a_sp) {
				if (!a_sp.ref) {
					auto* made = RE::TESForm::LookupByID<RE::TESObjectREFR>(a_sp.id);
					if (!made) {
						return true;
					}
					a_sp.ref = made->GetHandle();
				}
				const auto ref = a_sp.ref.get();
				if (!ref || ref->IsDeleted() || ref->IsDisabled()) {
					return true;
				}
				if (!a_sp.owned) {
					RE::Actor* owner = nullptr;
					// a placed explosion by the game's own type info: As<> knows only the base record's form type, so it never matched
					// the owner handle is typed Actor but may hold an Activator (Helgen's meteors): an actor only by its form
					const auto asActor = [](RE::Actor* a_owner) { return a_owner ? static_cast<RE::TESForm*>(a_owner)->As<RE::Actor>() : nullptr; };
					if (auto* x = skyrim_cast<RE::Explosion*>(ref.get())) {
						auto& xd = x->GetExplosionRuntimeData();
						owner = asActor(xd.actorOwner.get().get());
						// a spell's explosion says which spell; one that does not count stays as it was made
						if (const auto* from = xd.magicCaster ? xd.magicCaster->currentSpell : nullptr; from && !Counted(from)) {
							return true;
						}
					} else if (auto* z = ref->As<RE::Hazard>()) {
						owner = asActor(z->GetHazardRuntimeData().ownerActor.get().get());
						a_sp.hazard = true;
					}
					if (!a_player || owner != a_player) {
						return true;
					}
					a_sp.owned = true;
					++(a_sp.hazard ? gHazards : gExplosions);
				}
				auto* root = ref->Get3D();
				if (!root) {
					return a_sp.wait.Over(a_delta, Wait::kModel);
				}
				// a hazard's art loops, so faster reads fiercer; an explosion would only end sooner
				GrowModel(root, a_sp.size, a_sp.hazard ? Surge::Ferocity(a_sp.size) : 1.0f, true);
				++grown;
				return false;
			});
			return grown;
		}

		// The hit art the player's spells leave on their targets: its start only arms the walk (ModelReferenceEffect::Init, main.cpp -
		// Light Placer by powerof3, GPL-3.0, finds effect art the same way); the effects come from the game's own list and are never
		// kept, as one kept from Init can die under its reference. The walk ends itself when none of the player's is left.
		std::atomic<bool> gNoteHitArt{ false };
		std::atomic<bool> gHitArtStarted{ false };
		bool              gHitArtAlive{ false };
		// main thread: a model still on its way is looked for again next frame - for two seconds at most (an effect on a target
		// that never gets its 3D would keep the walk running every frame for its whole life)
		bool gHitArtRetry{ false };
		Wait gHitArtWait{};

		void ClearHitArt()
		{
			gHitArtStarted = false;
			gHitArtRetry = false;
			gHitArtWait = {};
			gHitArtAlive = false;
			gHitRoots.clear();
		}

		// the hit art runs as fiercely as the spells. -> how many were sped
		std::size_t SpeedHits(float a_ferocity, float a_delta)
		{
			if (a_ferocity == 1.0f) {
				// let go: PutBack gives their controllers back once nothing holds them. An art still on someone is looked for
				// again the next time the spells grow fierce: one walk then, nothing while they stay calm
				if (!gHitRoots.empty()) {
					gHitArtStarted = true;
				}
				gHitRoots.clear();
				gHitArtRetry = false;
				gHitArtAlive = false;
				return 0;
			}
			// an art that left the scene (its effect ended) is let go
			std::erase_if(gHitRoots, [](const HitRoot& a_h) { return !a_h.root || !a_h.root->parent; });
			// the world's effects are walked only when a new one of the player's started (or one is still on its way), never on a
			// frame with none
			const bool fresh = gHitArtStarted.exchange(false);
			if (fresh) {
				gHitArtWait = {};
			}
			if (fresh || gHitArtRetry) {
				auto* lists = RE::ProcessLists::GetSingleton();
				auto* player = RE::PlayerCharacter::GetSingleton();
				bool  waiting = false;
				if (lists && player) {
					lists->ForEachModelEffect([&](RE::ModelReferenceEffect* a_effect) {
						auto*       ctl = a_effect && !a_effect->finished ? skyrim_cast<RE::ActiveEffectReferenceEffectController*>(a_effect->controller) : nullptr;
						const auto* effect = ctl ? ctl->effect : nullptr;
						if (!effect || effect->caster.get().get() != player) {
							return RE::BSContainer::ForEachResult::kContinue;
						}
						auto* root = a_effect->artObject3D.get();
						if (!root || !root->parent) {
							// its model is still on its way (the game clones it on a task): looked for again next frame
							waiting = true;
						} else if (gHitRoots.size() < kMostHitRoots &&
								   std::ranges::none_of(gHitRoots, [root](const HitRoot& a_h) { return a_h.root.get() == root; })) {
							gHitRoots.push_back({ RE::NiPointer<RE::NiAVObject>(root), -1 });
						}
						return RE::BSContainer::ForEachResult::kContinue;
					});
				}
				gHitArtRetry = waiting && !gHitArtWait.Over(a_delta, Wait::kModel);
			}
			// sped once, and again when the ferocity's 1 % step changes or another writer changed a speed under it (Speed takes that as its new base)
			const int step = Surge::SizeStep(a_ferocity);
			for (const auto& [ctrl, s] : gControllers) {
				if (s.ctrl && s.ctrl->frequency != s.written) {
					if (const auto h = std::ranges::find_if(gHitRoots, [&s](const HitRoot& a_h) { return a_h.root.get() == s.root; }); h != gHitRoots.end()) {
						h->speedStep = -1;
					}
				}
			}
			for (auto& h : gHitRoots) {
				if (h.speedStep != step) {
					SpeedAll(h.root.get(), a_ferocity);
					h.speedStep = step;
				}
			}
			gHitArtAlive = !gHitRoots.empty() || gHitArtRetry || gHitArtStarted.load();
			// the hit art held now (DevBench's 'hits')
			return gHitRoots.size();
		}
	}

	const std::vector<RE::NiPointer<RE::Projectile>>& PlayerSpellsNow(RE::PlayerCharacter* a_player)
	{
		auto& out = gSpellProjectiles;
		if (gSpellsFrame == gFrame) {
			return out;
		}
		gSpellsFrame = gFrame;
		out.clear();
		// the spent ones go first: a list full of them must not shut a new projectile out of the cap
		std::erase_if(gMySpells, [](RE::FormID a_id) {
			auto* proj = RE::TESForm::LookupByID<RE::Projectile>(a_id);
			return !proj || proj->IsDeleted() || proj->IsDisabled();
		});
		{
			std::scoped_lock lock(gSpellLock);
			for (const auto id : gNotedSpells) {
				if (gMySpells.size() < kMostSpells && std::ranges::find(gMySpells, id) == gMySpells.end()) {
					gMySpells.push_back(id);
				}
			}
			gNotedSpells.clear();
		}
		if (!a_player) {
			gMySpells.clear();
			return out;
		}
		// each noted one while it lives and is still the player's (a form id of a dead projectile may be given to another)
		std::erase_if(gMySpells, [&](RE::FormID a_id) {
			auto* proj = RE::TESForm::LookupByID<RE::Projectile>(a_id);
			if (!proj || proj->IsDeleted() || proj->IsDisabled()) {
				return true;
			}
			auto& rd = proj->GetProjectileRuntimeData();
			if (!rd.spell || rd.shooter.get().get() != a_player) {
				return true;
			}
			// kept, not handed on, while it does not count (a switch may be turned on while it flies)
			if (!Counted(rd.spell)) {
				return false;
			}
			out.push_back(RE::NiPointer<RE::Projectile>(proj));
			return false;
		});
		return out;
	}

	bool NotingSpells() noexcept { return gNoteSpells.load(std::memory_order_relaxed); }

	bool SizingHandArt() noexcept { return gSizeArt.load(std::memory_order_relaxed); }

	void NoteArtCopy(const RE::BGSArtObject* a_art, RE::TESObjectREFR* a_ref, RE::NiAVObject* a_copy)
	{
		// off the main thread only the art is known, and an NPC casting the same art makes a copy that matches it too: such a copy is
		// left as the game made it, and the pass grows it once it is seen in the hand (GrowModel), a frame later at most
		if (!a_art || !a_copy || !Crossfire::OnMainThread()) {
			return;
		}
		// someone else's copy, when the game names whose it is
		if (a_ref && !a_ref->IsPlayerRef()) {
			return;
		}
		// the game passes NO reference with a hand's casting art (read in game): a copy is the player's when its art is the
		// one a hand of theirs holds now AND that hand still awaits its copy, read off their casters on the main thread (the caster's own
		// update) - the copy can come in the same frame the art is set. Another caster's copy of the same art at that moment is put back
		// by the pass (TakeCopies: as soon as no hand of the player's waits for one)
		bool  mine = false;
		auto* player = RE::PlayerCharacter::GetSingleton();
		for (std::size_t hand = 0; player && hand < 2 && !mine; ++hand) {
			const auto* caster = player->GetActorRuntimeData().magicCasters[hand];
			mine = caster && caster->castingArt == a_art && !caster->castingArtData.attachedArt && Counted(SpellOfHand(player, hand, caster));
		}
		if (!mine) {
			return;
		}
		const float size = gCopySize.load(std::memory_order_relaxed);
		const float base = a_copy->local.scale;
		if (!std::isfinite(size) || !(size > 0.0f) || size == 1.0f || !std::isfinite(base) || !(base > 0.0f)) {
			return;
		}
		std::scoped_lock lock(gCopyLock);
		// nothing is sized that is not remembered: a full list leaves the copy as the game made it (the pass grows it). DropCopies
		// clears the switch before it takes this lock, so a copy whose size was read before a reset is left as the game made it
		if (gCopies.size() >= kMostCopies || !gSizeArt.load(std::memory_order_relaxed) || gCopySize.load(std::memory_order_relaxed) != size) {
			return;
		}
		// the copy is this thread's alone until the game attaches it: written before anyone shows it
		const float want = base * size;
		// remembered before it is sized: a failed insert leaves the copy as the game made it, never sized with no record
		gCopies.push_back({ RE::NiPointer<RE::NiAVObject>(a_copy), base, want, {} });
		a_copy->local.scale = want;
		gCopiesWaiting.store(true, std::memory_order_release);
		gCopiesSized.fetch_add(1, std::memory_order_relaxed);
	}

	void NoteProjectileLoaded(RE::Projectile* a_projectile)
	{
		const auto me = gMyNative.load(std::memory_order_relaxed);
		if (!a_projectile || !me) {
			return;
		}
		const auto& rd = a_projectile->GetProjectileRuntimeData();
		const auto  shooter = rd.shooter.native_handle();
		if (!rd.spell || (shooter != me && !GrowingShooter(shooter))) {
			return;
		}
		std::scoped_lock lock(gSpellLock);
		auto&            noted = shooter == me ? gNotedSpells : gNotedTheirs;  // an enemy's whose spells grow (Enemy spells grow)
		// the newest kept: a long cold stretch of noting must not fill the list with spent ids and shut new ones out
		if (noted.size() >= kMostSpells) {
			noted.erase(noted.begin());
		}
		noted.push_back(a_projectile->GetFormID());
	}

	void ReleaseSpellsNow()
	{
		gSpellProjectiles.clear();  // keeps its room, lets the projectiles go
		gSpellsFrame = 0;
	}

	void NoteSpawned(RE::TESObjectREFR* a_ref)
	{
		const float size = gImpactNow.load(std::memory_order_relaxed);
		if (!a_ref || !(size > 1.001f)) {
			return;  // impacts are not grown now: nothing made now would be either
		}
		const auto id = a_ref->GetFormID();
		if (id == 0) {
			return;
		}
		std::scoped_lock lock(gNoteLock);
		if (gNoted.size() < 256) {
			gNoted.push_back({ id, size });
		}
	}

	bool NotingHitArt() noexcept { return gNoteHitArt.load(std::memory_order_relaxed); }

	void NoteHitArt(RE::ModelReferenceEffect* a_effect)
	{
		if (!a_effect || !gNoteHitArt.load(std::memory_order_relaxed)) {
			return;
		}
		// the player's by the handle the pass published: no handle looked up on this thread
		const auto  me = gMyNative.load(std::memory_order_relaxed);
		auto*       ctl = me ? skyrim_cast<RE::ActiveEffectReferenceEffectController*>(a_effect->controller) : nullptr;
		const auto* effect = ctl ? ctl->effect : nullptr;
		if (effect && effect->caster.native_handle() == me) {
			gHitArtStarted = true;
		}
	}

	void NoteHit(RE::Actor* a_target, RE::FormID a_source)
	{
		// asleep the bars are cold, and a hit at cold leaves nothing
		if (!a_target || !a_source || !MetersAwake()) {
			return;
		}
		// the Heat and the Warm it is judged against, both of this moment
		const auto       view = PlayerView();
		const float      share = LingersNow(view.state, view.heat, Heat::ThresholdsOf(ConfigNow().tuning)[0]);
		std::scoped_lock lock(gHitLock);
		if (gNotedHits.size() < 64) {
			gNotedHits.push_back({ a_target->GetFormID(), a_source, share });
		}
	}

	namespace
	{
		// one frame of the bars as the spells show it
		struct Moment
		{
			RE::PlayerCharacter* player{ nullptr };
			const MeterView&     v;
			const Settings&      s;
			Surge::Phase         phase{};
			bool                 growing{ false };  // Spell growth is on
			bool                 fired{ false };    // Surge began this frame
			bool                 sputter{ false };  // the burnout's flicker, or a misfire's
			float                flicker{ 0.0f };   // how far along that sputter is
			float                pull{ 1.0f };      // the focus as Surge fires
			float                ferocity{ 1.0f };
			float                dip{ 1.0f };  // of the hand lights in the burnout
			bool                 firstPerson{ false };
			// anything at all acts on the spells now
			[[nodiscard]] bool Active() const { return gPower != 1.0f || sputter || gWild > 0.0f || pull != 1.0f; }
			// one hand or projectile, by its own seed, is not sputtered out right now
			[[nodiscard]] bool Lit(std::uint32_t a_seed) const { return !sputter || Surge::Shows(gTime, flicker, a_seed); }
		};

		// the clocks and the eased values moved on by a frame, and what they make of the bars
		[[nodiscard]] Moment NextMoment(RE::PlayerCharacter* a_player, const MeterView& a_v, const Settings& a_s, float a_dt)
		{
			++gFrame;
			gTime += std::isfinite(a_dt) ? std::clamp(a_dt, 0.0f, 0.25f) : 0.0f;
			Moment m{ .player = a_player, .v = a_v, .s = a_s };
			m.phase = Surge::PhaseOf(a_v.state);
			m.growing = a_s.spellGrowth;
			gTarget = m.growing ? Surge::Growth(m.phase, a_v.charge / Heat::kFull, a_s.growthMax) : 1.0f;
			gPower = Surge::Ease(gPower, gTarget, kEaseRate, a_dt);
			// back from a timed sleep the bars moved a point or so meanwhile, a step the growth is written at anyway (SizeStep); and settled is
			// back to exactly 1 when the bar is empty, so nothing is touched any more
			if (std::exchange(gSnap, false) || std::abs(gPower - gTarget) < 0.002f) {
				gPower = gTarget;
			}
			m.fired = m.phase == Surge::Phase::kSurge && gPhase != Surge::Phase::kSurge;
			if (m.fired) {
				gFocusFrom = gTime;
			}
			// Surge spent: the hands let off steam for a moment as the burnout starts
			if (m.phase == Surge::Phase::kBurnout && gPhase == Surge::Phase::kSurge) {
				gVentUntil = gTime + kVentSeconds;
				gVentNext[0] = gVentNext[1] = gTime;
			}
			gPhase = m.phase;
			m.pull = m.growing && a_s.surgeFocus && m.phase == Surge::Phase::kSurge ? Surge::FocusPull(gTime - gFocusFrom) : 1.0f;
			const float wild = a_s.redZoneWild ? Surge::RedDepth(a_v.redZone, a_v.heat / Heat::kFull, a_v.redLine / Heat::kFull, a_s.wildness) : 0.0f;
			gWild = m.phase == Surge::Phase::kSurge ? 0.0f : Surge::Ease(gWild, wild, kWildEaseRate, a_dt);  // Surge focuses it at once
			if (wild == 0.0f && gWild < 0.01f) {
				gWild = 0.0f;
			}
			m.ferocity = Surge::Ferocity(gPower);
			// a misfire sputters the spells for a moment, burnout flicker or not
			const float left = a_v.timerOf > 0.0f ? a_v.timer / a_v.timerOf : 0.0f;
			const bool  misfire = a_v.misfire > 0.0f;
			m.sputter = misfire || (a_s.burnoutFlicker && m.phase == Surge::Phase::kBurnout);
			m.flicker = misfire ? a_v.misfire : left;
			// the burnout dips the hand lights and brings them back - a hand-light change, so behind Light growth like the stages' growth (Hands.cpp)
			m.dip = a_s.lightGrowth && m.phase == Surge::Phase::kBurnout ? Surge::BurnoutDip(left) : 1.0f;
			// in first person the spell in hand grows at most to the menu's First-person spell size (Surge::HandSize)
			const auto* camera = RE::PlayerCamera::GetSingleton();
			m.firstPerson = camera && camera->IsInFirstPerson();
			return m;
		}

		// Surge fires: motes rush into the hand, and the mod's biggest moment gets a light of its own that fades out
		void FlareHand(const Moment& a_m, std::size_t a_hand, const RE::NiAVObject* a_art, const RE::MagicItem* a_held)
		{
			const auto sl = Crossfire::LookOfSpell(a_held);
			if (a_art && PlayAt(a_m.player, a_hand, a_art, { .effect = kFlare, .look = Crossfire::Core::HandShape(sl.look), .scale = std::sqrt(gPower), .life = kFlareLife, .color = sl.color })) {
				++gFlares;
			}
			if (const auto spot = HandLightSpot(a_m.player, a_hand); spot.node && Crossfire::LightAfterglow(spot.node, sl.color, 340.0f, 2.4f, 0.7f, spot.at)) {
				++gFlashes;
			}
		}

		// a spit of sparks when the red zone swells the hand's spell or blinks it out, once per step of it, as big as the spell
		void SpitHand(const Moment& a_m, std::size_t a_hand, const RE::NiAVObject* a_art, const RE::MagicItem* a_held, bool a_beat)
		{
			const auto step = Surge::Step(gTime, 12.0);
			if (step == gSparkTick[a_hand]) {
				return;
			}
			gSparkTick[a_hand] = step;
			if (!a_beat || gTime - gSparkAt[a_hand] < kSparkGap) {
				return;
			}
			const auto sl = Crossfire::LookOfSpell(a_held);
			if (PlayAt(a_m.player, a_hand, a_art, { .effect = kSparks, .look = Crossfire::Core::HandShape(sl.look), .scale = std::sqrt(gPower), .life = kSparkLife, .color = sl.color })) {
				gSparkAt[a_hand] = gTime;
				++gSparks;
			}
		}

		// the burnout's steam: a puff now and then off a hand that holds a spell, left where it rose
		void VentHand(const Moment& a_m, std::size_t a_hand, bool a_counted)
		{
			if (a_m.phase != Surge::Phase::kBurnout || gTime >= gVentUntil || gTime < gVentNext[a_hand]) {
				return;
			}
			gVentNext[a_hand] = gTime + kVentGap;
			const auto* at = a_counted ? HandNode(a_m.player, a_hand) : nullptr;
			if (at && PlayAt(a_m.player, a_hand, at, { .effect = kVent, .life = kVentLife, .rides = false })) {
				++gVents;
			}
		}

		// one hand: its art's size, speed and showing, its light, and what it gives off. A hand whose spell does not count (a shout, a staff
		// with their switch off) shows nothing of the bars. True: its spell shows
		bool UpdateHand(const Moment& a_m, std::size_t a_hand, std::size_t& a_arts)
		{
			const auto  seed = static_cast<std::uint32_t>(0x51ED + a_hand * 0x9E37);
			const auto  wild = Surge::WildAt(gTime, gWild, seed);
			const bool  lit = a_m.Lit(seed);
			const bool  shows = lit && wild.shows;
			auto*       caster = a_m.player->GetActorRuntimeData().magicCasters[a_hand];
			auto*       art = caster ? caster->castingArtData.attachedArt.get() : nullptr;
			const auto* held = SpellOfHand(a_m.player, a_hand, caster);
			const bool  counted = Counted(held);
			gLight[a_hand] = counted ? Surge::LightWhen(lit) * Surge::WildLight(wild) * a_m.dip : 1.0f;
			if (art && counted && (a_m.Active() || gNodes.contains(art))) {
				GrowModel(art, Surge::HandSize(gPower * a_m.pull * wild.size, a_m.firstPerson, a_m.s.firstPersonGrowth), a_m.ferocity * wild.speed, shows);
				++a_arts;
			} else if (art && !counted && gNodes.contains(art)) {
				GrowModel(art, 1.0f, 1.0f, true);
			}
			if (a_m.fired && a_m.s.focusFlare && counted) {
				FlareHand(a_m, a_hand, art, held);
			}
			if (art && counted && a_m.s.redSparks && gWild > 0.0f) {
				SpitHand(a_m, a_hand, art, held, wild.size > 1.0f || !wild.shows);
			}
			if (a_m.s.burnoutSteam) {
				VentHand(a_m, a_hand, counted);
			}
			const RE::MagicItem* casting = caster ? caster->currentSpell : nullptr;
			if (gCasting[a_hand] && !casting) {
				if (const auto* ended = RE::TESForm::LookupByID<RE::MagicItem>(gCasting[a_hand]); Counted(ended)) {
					CastEnded(a_m.player, a_hand, ended, a_m.v, a_m.s);
				}
			}
			gCasting[a_hand] = casting ? casting->GetFormID() : 0;
			return shows;
		}

		// the player's spells in flight, each pulsing on its own; a beam is never scaled. -> how many
		std::size_t UpdateFlying(const Moment& a_m)
		{
			std::size_t n = 0;
			for (const auto& proj : PlayerSpellsNow(a_m.player)) {
				if (n >= kMostGrown) {
					break;
				}
				if (auto* root = proj->Get3D()) {
					const auto seed = SeedOf(proj.get());
					const auto wild = Surge::WildAt(gTime, gWild, seed);
					const bool beam = proj->GetFormType() == RE::FormType::ProjectileBeam;
					GrowModel(root, beam ? 1.0f : gPower * a_m.pull * wild.size, a_m.ferocity * wild.speed, a_m.Lit(seed) && wild.shows);
					++n;
				}
			}
			return n;
		}

		// what the hooks' threads read until the next frame: whose spells are noted, and the size a new copy, explosion or hazard is made at
		void TellHooks(const Moment& a_m, bool a_impacts)
		{
			const float size = gPower * a_m.pull;
			gNoteHitArt = a_impacts;
			gMyNative = a_m.player->GetHandle().native_handle();
			// while anything can act on the player's spells in flight - growth, the red zone's wildness, the burnout's flicker or a misfire's sputter -
			// they are known from their launch (a projectile launched just before would keep its size or never pulse otherwise)
			gNoteSpells = a_m.growing || a_m.s.redZoneWild || a_m.s.burnoutFlicker || a_m.s.tuning.misfire;
			// a new copy of a hand's art is made at the size the art has now (the red zone's beat is the pass's own, frame by frame)
			gCopySize.store(a_m.growing ? Surge::HandSize(size, a_m.firstPerson, a_m.s.firstPersonGrowth) : 1.0f, std::memory_order_relaxed);
			gSizeArt.store(a_m.growing && size != 1.0f, std::memory_order_relaxed);
			gImpactNow = a_impacts ? Surge::ImpactSize(size, a_m.s.impactGrowth) : 1.0f;
		}
	}

	void UpdateSurge(const MeterView& a_v, const Settings& a_s, float a_dt)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;  // the meters' pass runs this only while Crossfire is on, with a player; switched off, ReleaseSurge lets everything go
		}
		if (!gModelsRead && (a_s.focusFlare || a_s.redSparks || a_s.handEmbers || a_s.smoulder || a_s.burnoutSteam)) {
			FindModels();
		}
		const auto  m = NextMoment(player, a_v, a_s, a_dt);
		std::size_t arts = 0, projectiles = 0, out = 0;
		const auto& casters = player->GetActorRuntimeData().magicCasters;
		TakeCopies(casters[0], casters[1], gFrame, gNodes, a_dt);
		for (std::size_t hand = 0; hand < 2; ++hand) {
			out += UpdateHand(m, hand, arts) ? 0 : 1;
		}
		TakeHits(a_s);
		Linger(player);
		if (m.Active() || !gNodes.empty()) {
			projectiles = UpdateFlying(m);
		}
		const bool impactsOn = m.growing && a_s.impactsGrow;
		const auto hits = SpeedHits(impactsOn ? m.ferocity : 1.0f, a_dt);
		// Enemy spells grow (off by default): each enemy mage's own Surge bar grows its spells
		const auto& enemies = EnemiesGrowing();
		PublishShooters(enemies);
		if (!enemies.empty() || !gTheirSpells.empty()) {
			arts += GrowEnemySpells(enemies, projectiles);
		}
		Ride(player);
		if (!impactsOn) {
			gSpawned.clear();  // switched off: what was grown goes back (PutBack, below)
			ClearHitArt();
		}
		gImpacts = GrowSpawned(player, impactsOn, a_dt);
		TellHooks(m, impactsOn);
		PutBack();
		gPowerNow = gPower;
		gWildNow = gWild;
		gPullNow = m.pull;
		gArts = arts;
		gProjectiles = projectiles;
		gOut = out;
		gHits = hits;
	}

	void ReleaseSurge()
	{
		ReleaseSpellsNow();
		{
			std::scoped_lock lock(gNoteLock);
			gNoted.clear();
		}
		{
			std::scoped_lock lock(gSpellLock);
			gNotedSpells.clear();
			gNotedTheirs.clear();
		}
		gMySpells.clear();
		gNoteSpells = false;
		PublishShooters({});
		gTheirSpells.clear();
		gSpawned.clear();
		DropCopies();
		gNoteHitArt = false;
		ClearHitArt();
		gRiding.clear();
		gLingering.clear();
		gRecentHits.clear();
		gCasting[0] = gCasting[1] = 0;
		gVentUntil = -1.0f;
		gVentNext[0] = gVentNext[1] = 0.0f;
		{
			std::scoped_lock lock(gHitLock);
			gNotedHits.clear();
		}
		gFrame += kKeepFrames + 2;
		PutBack();
		gPower = 1.0f;
		gWild = 0.0f;
		gPhase = Surge::Phase::kBuilding;
		gPowerNow = 1.0f;
		gImpactNow = 1.0f;
		gWildNow = 0.0f;
		gPullNow = 1.0f;
		gLight[0] = 1.0f;
		gLight[1] = 1.0f;
		gArts = 0;
		gProjectiles = 0;
		gOut = 0;
		gImpacts = 0;
		gHits = 0;
		gExplosions = 0;
		gHazards = 0;
		gFlares = 0;
		gFlashes = 0;
		gSparks = 0;
		gEmbers = 0;
		gAfterglows = 0;
		gHitGlows = 0;
		gSmoulders = 0;
		gVents = 0;
		gCopiesSized = 0;
		gSparkAt[0] = gSparkAt[1] = -10.0f;
		gSparkTick[0] = gSparkTick[1] = 0;
		// the clock starts again with every load: a float clock run for days loses its fraction
		gTime = 0.0f;
		gFocusFrom = -1.0f;
	}

	void SurgeWoke() { gSnap = true; }

	bool SurgeQuiet()
	{
		// a grown model this pass no longer saw (its projectile gone, its enemy no longer growing) waits for PutBack a few passes on:
		// no sleep until it is given back - a model still seen each pass does not keep the pass awake
		const auto nodeWaiting = [](const auto& a_kv) { return a_kv.second.frame != gFrame; };
		// a steady model's controllers are not walked each pass (PutBack): only one whose model is not held this pass is waiting
		const auto ctrlWaiting = [](const auto& a_kv) {
			const auto held = gNodes.find(const_cast<RE::NiAVObject*>(a_kv.second.root));
			return a_kv.second.frame != gFrame && (held == gNodes.end() || held->second.frame != gFrame);
		};
		if (std::ranges::any_of(gNodes, nodeWaiting) || std::ranges::any_of(gControllers, ctrlWaiting)) {
			return false;
		}
		return std::abs(gPower - gTarget) < 0.002f && gWild == 0.0f && gPullNow.load() == 1.0f && gPhase == Surge::Phase::kBuilding &&
		       gSpawned.empty() && gRiding.empty() && gLingering.empty() && !gHitArtAlive && gUnattached.empty() &&
		       !gCopiesWaiting.load(std::memory_order_relaxed) && !gCasting[0] && !gCasting[1] && gLight[0].load() == 1.0f &&
		       gLight[1].load() == 1.0f;
	}

	// enemy spells kept while no shooter grows (gTheirSpells) need no pass: nothing grows them, and a shooter growing again wakes it
	bool SurgeAtRest()
	{
		return gPower == 1.0f && gWild == 0.0f && gNodes.empty() && gControllers.empty() && gSpawned.empty() && gRiding.empty() && gLingering.empty() &&
		       gUnattached.empty() && !gCopiesWaiting.load(std::memory_order_relaxed) && gShootersShown == 0 &&
		       gRecentHits.empty() && !gCasting[0] && !gCasting[1] && !gHitArtAlive && gLight[0].load() == 1.0f && gLight[1].load() == 1.0f &&
		       !(gTime < gVentUntil);
	}

	float HandLightFactor(std::size_t a_hand) { return a_hand < 2 ? gLight[a_hand].load() : 1.0f; }

	void FindEffectModels()
	{
		if (!gModelsRead) {
			FindModels();
		}
	}

	bool PlaySparksAt(const RE::NiPoint3& a_at, RE::TESObjectCELL* a_cell, std::size_t a_shape, float a_scale)
	{
		// a shock mark can crackle with every hand effect switched off: its models are looked up here then
		if (!gModelsRead) {
			FindModels();
		}
		const auto& model = gModels[kSparks][a_shape < kLookNames.size() ? a_shape : 0];
		if (model.empty() || !a_cell || !a_cell->IsAttached() || !Finite(a_at)) {
			return false;
		}
		// where it was played, never ridden: a mark stays where it lies
		return RE::BSTempEffectParticle::Spawn(a_cell, kSparkLife, model.c_str(), RE::NiPoint3{}, a_at, a_scale, kSpawnFlags, nullptr) != nullptr;
	}

	SurgeView SurgeNow()
	{
		return { gPowerNow.load(), gArts.load(), gProjectiles.load(), gOut.load(), gWildNow.load(), gPullNow.load(), gImpacts.load(), gHits.load(),
			gExplosions.load(), gHazards.load(), gFlares.load(), gSparks.load(), gModelsFound.load(), gEmbers.load(), gAfterglows.load(), gHitGlows.load(),
			gSmoulders.load(), gCopiesSized.load(), gFlashes.load(), gVents.load() };
	}
}
