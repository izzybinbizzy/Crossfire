// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The bars (Heat.h). The player has a pair; with "Enemies build heat" on (off by default), every other actor that casts a
// spell gets a pair too, and its spells get the same bonus and penalties (no bars or hand lights for them; their
// Surge goes by itself when the gate lets it - an enemy has no key).
//
//   a cast         the game's spell cast event (main.cpp), queued with its element and whether it was dual cast; counted
//                  on the next frame. Held spells are not counted there: the pass adds their charge and heat for each frame
//                  a hand is casting one.
//   the pass       held spells, the Surge key (a press, and holding it for the focus gate), the cooling, the drain and
//                  the clocks (Heat::Meter::Tick), the slow magicka, a misfire's backlash, the hand lights (Hands.cpp), and
//                  what the bars and the Debug page show. It runs each frame only while something is above rest: a cast
//                  (SKSE's action event, the spell cast event), the key, a setting or a load wakes it, and it goes back to
//                  sleep by itself - on a cold mod the player's update hook does nothing else (main.cpp).
//   the bonus      Multiplier, asked by the effect hook in main.cpp as each new effect takes its perks, on whatever thread
//                  the game applies it: it reads what the pass published and waits on no lock a game call is made under.
//
// Slow magicka during the cooldown: part of each frame's natural regeneration is taken back (Heat::TakeBack). Nothing on
// the actor is changed for longer than that frame - no modifier on its magicka rate - so a crash in the middle of a
// cooldown leaves nothing behind, and a load or a restart has nothing to undo; the bars themselves are cleared on load.

#include "ClashShared.h"
#include "Kept.h"
#include "Plugin.h"
#include "Surge.h"

namespace Plugin
{
	namespace
	{
		constexpr float kMisfireFlash = 0.6f;  // seconds a misfire's sputter lasts
		constexpr float kWardWindow = 0.5f;    // seconds the pass keeps reading the ward after a hit on it
		constexpr float kStagger = 0.4f;       // a backlash's stagger, the game's own stagger graph value

		struct Track
		{
			Heat::Meter     meter;
			float           lastMagicka{ -1.0f };
			RE::ActorHandle actor;  // an enemy's (the player's is not needed)
			// the actor this track was made for: a form id can be given again to another (a dead summon's)
			const RE::Actor* made{ nullptr };
		};

		struct Cast
		{
			RE::FormID    actor{ 0 };  // a form id: the event's thread makes no handle
			RE::FormID    item{ 0 };   // a form id too: a spell made at run time may be gone by the frame that reads it
			bool          dual{ false };
			bool          handsUnread{ false };  // the event came off the main thread: the pass reads the hands
			std::uint64_t gen{ 0 };              // the change count of the settings it was judged by (ConfigNow)
		};

		// the main thread's: the pass asks the game about these actors, so no other thread may ever wait on them
		Track                                 gPlayer;
		std::unordered_map<RE::FormID, Track> gEnemies;          // by the actor's form id (other threads ask by it, no handle made)
		float                                 gMisfire{ 0.0f };  // a misfire's flash left, seconds
		// the enemies whose spells grow this pass (EnemiesGrowing): made fresh each pass, its room kept, so a pass allocates nothing
		auto& gEnemyGrowth = Kept::Make<std::vector<EnemyGrowth>>();
		// the ward power the player's ward has spent, as the pass last read it (-1: not read since the load)
		float gWardTaken{ -1.0f };
		// the game's ward-hit event: the pass reads the ward for half a second after one (the power is spent in that call)
		std::atomic<bool> gWardHit{ false };
		std::atomic<bool> gWardsFeedOn{ false };
		float             gWardWindow{ 0.0f };

		// with Enemy spells grow on, an enemy kept this pass whose spells are grown by its own Surge bar, as the player's are by theirs
		void NoteEnemyGrowth(const RE::NiPointer<RE::Actor>& a_actor, const Track& a_track, const Heat::Tuning& a_t, const Settings& a_s)
		{
			if (!a_s.enemySpellsGrow || !a_s.spellGrowth || gEnemyGrowth.size() >= kMostEnemiesGrowing) {
				return;
			}
			const float size = Surge::Growth(Surge::PhaseOf(a_track.meter.Now()), a_track.meter.Charge(a_t) / Heat::kFull, a_s.growthMax);
			if (size != 1.0f) {
				gEnemyGrowth.push_back({ a_actor, a_track.actor.native_handle(), size });
			}
		}

		std::mutex        gInLock;  // what other threads hand the pass; no game call is made under it
		std::vector<Cast> gCasts;

		std::atomic<bool> gKey{ false };
		// gInLock with each value: the change count each of these inputs was taken under, so a switch-off drops only those taken
		// before it (ResetAll) and keeps one made after Crossfire came back on
		std::uint64_t gKeyAt{ 0 }, gBenchStageAt{ 0 }, gBenchHeatAt{ 0 }, gBenchChargeAt{ 0 }, gBenchHoldAt{ 0 };
		// main thread: the change count the last switch-off read; a cast judged by older settings is never counted after it
		std::uint64_t              gOffGen{ 0 };
		std::atomic<bool>          gKeyHeld{ false };
		std::atomic<int>           gBenchStage{ -1 };
		std::atomic<bool>          gBenchHold{ false };  // DevBench's set=hold: the focus gate's key held by the bench, not the hand
		std::atomic<float>         gBenchHeat{ -1.0f };
		std::atomic<float>         gBenchCharge{ -1.0f };
		std::atomic<std::uint64_t> gBoosted{ 0 };

		std::atomic<bool>          gEnemiesAny{ false };  // an enemy has a meter: only then is leaving combat of any interest
		std::atomic<bool>          gEnemiesOn{ false };   // the Enemies switch as the pass last read it (a setting wakes the pass)
		std::atomic<std::uint32_t> gPlayerCasts{ 0 }, gMeterFrames{ 0 };

		std::mutex gViewLock;
		MeterView  gView;

		// each frame's charges and bonuses, for what asks on its own thread: TrueHUD for every bar it draws, the effect hook for every effect
		struct Published
		{
			float            charge{ 0.0f };
			float            bonus{ 1.0f };
			const RE::Actor* actor{ nullptr };
		};
		std::atomic<float>                        gPlayerCharge{ 0.0f };
		std::atomic<float>                        gPlayerBonus{ 1.0f };
		std::mutex                                gChargeLock;
		std::unordered_map<RE::FormID, Published> gEnemyNow;        // by the actor's form id, as gEnemies
		bool                                      gWasOn{ false };  // main thread: the mod ran last frame
		// main thread: the bar's state and readiness the sounds last heard (Cues.cpp), so each plays once at its change
		Heat::Meter::State gCueState{ Heat::Meter::State::kBuilding };
		bool               gCueReady{ false };
		std::vector<Cast>  gCastsNow;  // main thread: this frame's casts, swapped out of gCasts

		// updated in place, so a frame with the same enemies as the last allocates nothing
		void PublishCharges(float a_player, float a_bonus, const Heat::Tuning& a_enemyTuning)
		{
			gPlayerCharge = a_player;
			gPlayerBonus = a_bonus;
			// main thread: whether the last publish left any enemy's charge for the other threads
			static bool published = false;
			if (gEnemies.empty() && !published) {
				return;
			}
			std::lock_guard lock(gChargeLock);
			std::erase_if(gEnemyNow, [](const auto& a_kv) { return !gEnemies.contains(a_kv.first); });
			for (const auto& [key, track] : gEnemies) {
				gEnemyNow[key] = { track.meter.Charge(a_enemyTuning), track.meter.Bonus(a_enemyTuning), track.made };
			}
			published = !gEnemyNow.empty();
		}

		bool Counts(const SpellInfo& a_info, const Settings& a_s) { return Heat::BuildsHeat(a_info.facts, a_s.counts); }

		// a hand casting or holding a spell: its heat and the hand's look move every frame
		bool HandBusy(RE::PlayerCharacter* a_player)
		{
			for (std::size_t hand = 0; a_player && hand < 2; ++hand) {
				const auto* caster = a_player->GetActorRuntimeData().magicCasters[hand];
				if (caster && caster->currentSpell) {
					return true;
				}
			}
			return false;
		}

		// a ward held in a hand (any mod's: the effect that raises Ward Power, Dynamic Wards' test): what the ward feed reads
		bool WardHeld(RE::PlayerCharacter* a_player)
		{
			for (std::size_t hand = 0; a_player && hand < 2; ++hand) {
				const auto* caster = a_player->GetActorRuntimeData().magicCasters[hand];
				if (!caster || !caster->currentSpell) {
					continue;
				}
				// any of its effects that raises Ward Power: a mod's ward need not make it the costliest one
				for (const auto* e : caster->currentSpell->effects) {
					const auto* base = e ? e->baseEffect : nullptr;
					if (base && base->data.primaryAV == RE::ActorValue::kWardPower && !base->IsDetrimental()) {
						return true;
					}
				}
			}
			return false;
		}

		// an enemy's bars: no key, so Surge goes by itself when its gate lets it (the focus gate, which needs a key or
		// two charged hands, is the sweet spot for them)
		Heat::Tuning EnemyTuning(Heat::Tuning a_t)
		{
			if (a_t.mode == Heat::SurgeMode::kKey) {
				a_t.mode = Heat::SurgeMode::kAutomatic;
			}
			if (a_t.gate == Heat::Gate::kFocus) {
				a_t.gate = Heat::Gate::kSweetSpot;
			}
			return a_t;
		}

		// an actor whose spells build heat: the player, and with Enemies on, anyone alive and hostile to the player who is not on their side
		// (Marks.cpp's Hurtable) - never a court wizard or a bystander. Main thread: it asks the game about factions
		bool Heats(RE::Actor* a_actor, const Settings& a_s)
		{
			if (!a_actor) {
				return false;
			}
			if (a_actor->IsPlayerRef()) {
				return true;
			}
			auto* player = RE::PlayerCharacter::GetSingleton();
			if (!a_s.enemies || !player || a_actor->IsDead() || a_actor->IsPlayerTeammate() || !a_actor->IsHostileToActor(player)) {
				return false;
			}
			return !a_actor->IsCommandedActor() || a_actor->GetCommandingActor().get() != player;
		}

		Track* TrackOf(RE::Actor* a_actor, const Settings& a_s)
		{
			if (!a_actor) {
				return nullptr;
			}
			if (a_actor->IsPlayerRef()) {
				return &gPlayer;
			}
			if (!a_s.enemies) {
				return nullptr;
			}
			const auto key = a_actor->GetFormID();
			if (const auto it = gEnemies.find(key); it != gEnemies.end()) {
				if (it->second.made == a_actor) {
					return &it->second;
				}
				gEnemies.erase(it);
			}
			if (!Heats(a_actor, a_s)) {
				return nullptr;
			}
			auto& track = gEnemies[key];
			track.actor = a_actor->GetHandle();
			track.made = a_actor;
			return &track;
		}

		float CostOf(const RE::MagicItem* a_item, RE::Actor* a_actor)
		{
			const float c = a_item->CalculateMagickaCost(a_actor);
			return std::isfinite(c) ? std::max(c, 0.0f) : 0.0f;
		}

		RE::MagicCaster* HandCaster(RE::Actor* a_actor, std::size_t a_hand) { return a_actor->GetActorRuntimeData().magicCasters[a_hand]; }

		// a hand still holding a spell that builds heat (Held's own test): it goes on through a cooldown's end, and the game sends no
		// second cast event for it
		bool HoldingNow(RE::Actor* a_actor, const Settings& a_s)
		{
			for (std::size_t i = 0; a_actor && i < 2; ++i) {
				const auto* caster = HandCaster(a_actor, i);
				if (!caster || !caster->currentSpell || caster->state.get() != RE::MagicCaster::State::kCasting) {
					continue;
				}
				if (const auto info = Read(caster->currentSpell); info.held && Counts(info, a_s)) {
					return true;
				}
			}
			return false;
		}

		// the hands' held spells this frame
		void Held(RE::Actor* a_actor, Track& a_track, const Heat::Tuning& a_t, const Settings& a_s, float a_delta)
		{
			for (std::size_t i = 0; i < 2; ++i) {  // the left hand, the right hand
				auto* caster = HandCaster(a_actor, i);
				if (!caster || !caster->currentSpell || caster->state.get() != RE::MagicCaster::State::kCasting) {
					continue;
				}
				const auto info = Read(caster->currentSpell);
				if (info.held && Counts(info, a_s)) {
					a_track.meter.Hold(a_t, info.school, CostOf(caster->currentSpell, a_actor), a_delta, info.element);
				}
			}
		}

		// both hands holding a charged spell: the focus gate's other way in
		bool HandsCharged(RE::Actor* a_actor)
		{
			for (std::size_t i = 0; i < 2; ++i) {
				const auto* caster = HandCaster(a_actor, i);
				const auto  state = caster ? caster->state.get() : RE::MagicCaster::State::kNone;
				if (!caster || !caster->currentSpell || (state != RE::MagicCaster::State::kReady && state != RE::MagicCaster::State::kCharging)) {
					return false;
				}
			}
			return true;
		}

		// the share of magicka regeneration the game gives in a fight (its own setting, a third unless a mod changes it)
		float CombatRegen()
		{
			auto*       settings = RE::GameSettingCollection::GetSingleton();
			const auto* share = settings ? settings->GetSetting("fCombatMagickaRegenRateMult") : nullptr;
			return share ? std::clamp(share->GetFloat(), 0.0f, 1.0f) : 1.0f;
		}

		// slow magicka: part of this frame's regeneration, to take back once the meters' lock is let go -> how much
		float Regen(RE::Actor* a_actor, Track& a_track, const Heat::Tuning& a_t, float a_delta)
		{
			auto*       owner = a_actor->AsActorValueOwner();
			const float now = owner->GetActorValue(RE::ActorValue::kMagicka);
			const float regen = a_track.meter.MagickaRegen(a_t);
			float       back = 0.0f;
			if (regen < 1.0f && a_track.lastMagicka >= 0.0f && a_delta > 0.0f) {
				using enum RE::ActorValue;
				const float natural = Heat::NaturalRegen(owner->GetPermanentActorValue(kMagicka) + a_actor->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kTemporary, kMagicka),
					owner->GetActorValue(kMagickaRate), owner->GetActorValue(kMagickaRateMult), a_actor->IsInCombat() ? CombatRegen() : 1.0f, a_delta);
				back = Heat::TakeBack(a_track.lastMagicka, now, natural, regen);
			}
			a_track.lastMagicka = now - std::max(back, 0.0f);
			return back;
		}

		// a keyboard key's or mouse button's own state, for a release the key event never brought (an alt-tab, a pad unplugged)
		bool KeyStillDown(int a_code)
		{
			auto* input = RE::BSInputDeviceManager::GetSingleton();
			if (a_code >= 0 && a_code < 256) {
				auto* keyboard = input ? input->GetKeyboard() : nullptr;
				// the bytes IsPressed reads; IsPressed itself links device code CommonLib does not have
				return !keyboard || (keyboard->GetRuntimeData().curState[static_cast<std::size_t>(a_code)] & 0x80) != 0;
			}
			// mouse buttons are 256 + their DirectInput button (the wheel is never a key)
			if (const int button = a_code - 256; button >= 0 && button < 8) {
				auto* mouse = input ? input->GetMouse() : nullptr;
				return !mouse || (mouse->GetRuntimeData().dInputNextState.rgbButtons[static_cast<std::size_t>(button)] & 0x80) != 0;
			}
			// a gamepad's buttons and triggers off the game's own state of an XInput pad; another kind of pad is trusted
			if (const auto id = SettingsText::GamepadId(a_code); id != 0) {
				const auto* pad = input ? skyrim_cast<RE::BSWin32GamepadDevice*>(input->GetGamepad()) : nullptr;
				if (!pad) {
					return true;
				}
				const auto& now = pad->GetRuntimeData();
				return id == 0x0009 ? now.currentLT > 0.0f : id == 0x000A ? now.currentRT > 0.0f :
				                                                            (now.currentState.gamepad.buttons & id) != 0;
			}
			return true;
		}

		// a misfire with Backlash on: a stagger, and a bite out of the magicka pool
		void Backlash(RE::PlayerCharacter* a_player, const Heat::Tuning& a_t, bool a_log)
		{
			auto*       owner = a_player->AsActorValueOwner();
			const float pool = std::max(owner->GetPermanentActorValue(RE::ActorValue::kMagicka), 0.0f);
			const float bite = std::min(pool * std::clamp(a_t.backlashMagicka, 0.0f, 0.5f), owner->GetActorValue(RE::ActorValue::kMagicka));
			if (bite > 0.0f) {
				owner->DamageActorValue(RE::ActorValue::kMagicka, bite);
			}
			// no stagger on a horse, in a kill move or while ragdolled: those animation graphs do not take one
			const bool stagger = !a_player->IsOnMount() && !a_player->IsInKillMove() && !a_player->IsInRagdollState();
			if (stagger) {
				a_player->SetGraphVariableFloat("staggerMagnitude", kStagger);
				a_player->NotifyAnimationGraph("staggerStart");
			}
			if (a_log) {
				SKSE::log::info("misfire backlash: {}, {:.0f} magicka", stagger ? "a stagger" : "no stagger (mounted, a kill move or ragdolled)", bite);
			}
		}
	}

	void OnCast(RE::Actor* a_caster, RE::FormID a_spell)
	{
		if (!a_caster || a_spell == 0) {
			return;
		}
		// nobody else's cast wakes a cold mod unless their spells build heat - and nobody else's is looked up
		const bool player = a_caster->IsPlayerRef();
		// the switches as last published by the settings, not only as the pass last read them: Enemies turned on just before a
		// cast counts it; nothing is queued while Crossfire is off (the pass that switches it on keeps what came after)
		std::uint64_t gen = 0;
		const auto&   s = ConfigNow(gen);
		if (!s.enabled || (!player && !gEnemiesOn.load(std::memory_order_relaxed) && !s.enemies)) {
			return;
		}
		// only a spell, scroll, potion or enchantment counts and wakes the meters (the game's form map is safe from any thread;
		// nothing of the record is read here)
		if (!RE::TESForm::LookupByID<RE::MagicItem>(a_spell)) {
			return;
		}
		// the hands are read here only on the main thread (the cast's own moment, dual or not); an event from any other thread
		// hands on ids alone and the pass reads the hands (src/Meters.cpp, the casts' loop) - game objects stay on the main thread
		const bool main = Crossfire::OnMainThread();
		bool       dual = false;
		for (std::size_t i = 0; main && i < 2; ++i) {
			const auto* caster = HandCaster(a_caster, i);
			dual = dual || (caster && caster->GetIsDualCasting());
		}
		{
			std::lock_guard lock(gInLock);
			if (gCasts.size() < 256) {
				gCasts.push_back({ a_caster->GetFormID(), a_spell, dual, !main, gen });
			}
		}
		if (player) {
			PlayerBeganCast();
		} else {
			WakeMeters();
		}
	}

	void NoteActorLeft(RE::FormID)
	{
		// the next pass asks every tracked enemy whether it still heats (Heats), so the event only has to wake it
		if (gEnemiesAny.load(std::memory_order_relaxed)) {
			WakeMeters();
		}
	}

	const std::vector<EnemyGrowth>& EnemiesGrowing() { return gEnemyGrowth; }

	void WakeMeters() noexcept { gArmed.fetch_or(kMetersWoken, std::memory_order_relaxed); }

	void WardHit() noexcept
	{
		if (gWardsFeedOn.load(std::memory_order_relaxed)) {
			gWardHit.store(true, std::memory_order_relaxed);
			WakeMeters();
		}
	}
	bool MetersAwake() noexcept { return (gArmed.load(std::memory_order_relaxed) & (kMetersWoken | kMetersRunning | kMetersTimed)) != 0; }

	namespace
	{
		// main thread: a pass asleep on a timer - the time it sleeps for and the time slept so far
		float gTimedFor = 0.0f;
		float gTimedSum = 0.0f;
	}

	bool MetersDue(std::uint32_t a_armed, float a_delta) noexcept
	{
		const bool timed = (a_armed & kMetersTimed) != 0;
		if (timed) {
			gTimedSum += std::isfinite(a_delta) ? std::max(a_delta, 0.0f) : 0.0f;
		}
		return (a_armed & (kMetersWoken | kMetersRunning)) != 0 || (timed && gTimedSum >= gTimedFor);
	}
	void PlayerBeganCast() noexcept
	{
		gPlayerCasts.fetch_add(1, std::memory_order_relaxed);
		WakeMeters();
	}
	std::uint32_t PlayerCastsNow() noexcept { return gPlayerCasts.load(std::memory_order_relaxed); }
	std::uint32_t MeterFrames() noexcept { return gMeterFrames.load(std::memory_order_relaxed); }

	void PressSurgeKey()
	{
		// nothing is taken while Crossfire is off: a press then would fire Surge the moment it is switched on
		std::uint64_t gen = 0;
		if (!ConfigNow(gen).enabled) {
			return;
		}
		{
			std::lock_guard lock(gInLock);
			gKeyAt = gen;
			gKey = true;
		}
		WakeMeters();
	}
	void HoldSurgeKey(bool a_down)
	{
		gKeyHeld = a_down;
		WakeMeters();
	}
	namespace
	{
		// a bench value is taken only while Crossfire is on, stamped with the settings count that judged it (PressSurgeKey's way):
		// one sent while it is off would play the moment it is switched on
		template <class Set>
		bool TakeBench(std::uint64_t& a_at, Set&& a_set)
		{
			std::uint64_t gen = 0;
			if (!ConfigNow(gen).enabled) {
				return false;
			}
			{
				std::lock_guard lock(gInLock);
				a_at = gen;
				a_set();
			}
			WakeMeters();
			return true;
		}
	}

	bool BenchHoldSurgeKey(bool a_down)
	{
		// let go: always taken (it can only end a hold)
		if (!a_down) {
			std::lock_guard lock(gInLock);
			gBenchHold = false;
			return true;
		}
		return TakeBench(gBenchHoldAt, [] { gBenchHold = true; });
	}
	bool BenchSetCharge(float a_charge)
	{
		const float charge = std::isfinite(a_charge) ? std::clamp(a_charge, 0.0f, Heat::kFull) : 0.0f;
		return TakeBench(gBenchChargeAt, [charge] { gBenchCharge = charge; });
	}
	bool BenchSetHeat(float a_heat)
	{
		const float heat = std::isfinite(a_heat) ? std::clamp(a_heat, 0.0f, Heat::kFull) : 0.0f;
		return TakeBench(gBenchHeatAt, [heat] { gBenchHeat = heat; });
	}
	bool BenchForceStage(Heat::Stage a_stage)
	{
		return TakeBench(gBenchStageAt, [a_stage] { gBenchStage = static_cast<int>(a_stage); });
	}

	namespace
	{
		// the whole frame is the shared meter's slot after the passes' (FrameCost.h), reset with them at each load
		constexpr std::size_t kWholeFrame = 7;
	}

	void NoteFrameCost(float a_us) { ::FrameCost::Note(kWholeFrame, "the whole frame: the meters and the clashes", a_us); }

	FrameCost FrameCostNow()
	{
		const auto& s = ::FrameCost::Slots()[kWholeFrame];
		// asleep nothing of the mod runs: the average is 0, not the last run's; the worst stays
		return { MetersAwake() || Crossfire::Awake() ? s.usAvg.load(std::memory_order_relaxed) : 0.0f, s.usMax.load(std::memory_order_relaxed) };
	}

	namespace
	{
		// the meters' own state back to rest (main thread); the inputs other threads hand in are left as they are (ResetAll drops them)
		void ResetState()
		{
			gPlayer = {};
			gEnemies.clear();
			gEnemyGrowth.clear();
			gWardTaken = -1.0f;
			gEnemiesAny = false;
			gPlayerBonus = 1.0f;
			gPlayerCharge = 0.0f;
			{
				std::lock_guard lock(gChargeLock);
				gEnemyNow.clear();
			}
			{
				std::lock_guard lock(gViewLock);
				gView = {};
			}
			gMisfire = 0.0f;
			gWardWindow = 0.0f;
			gCueState = Heat::Meter::State::kBuilding;
			gCueReady = false;
		}
	}

	namespace
	{
		// the casts since the last frame, each on its caster's meter
		void TakeCasts(const Settings& a_s, const Heat::Tuning& a_t, const Heat::Tuning& a_enemy)
		{
			for (const auto& c : gCastsNow) {
				// judged by settings a switch-off has since overtaken: queued after that switch-off's own clear, and never counted
				if (c.gen <= gOffGen) {
					continue;
				}
				auto*       actor = RE::TESForm::LookupByID<RE::Actor>(c.actor);
				const auto* item = RE::TESForm::LookupByID<RE::MagicItem>(c.item);
				if (!item) {
					continue;
				}
				const auto info = Read(item);
				if (!Counts(info, a_s)) {
					continue;
				}
				bool dual = c.dual;
				for (std::size_t i = 0; c.handsUnread && actor && i < 2; ++i) {
					const auto* caster = HandCaster(actor, i);
					dual = dual || (caster && caster->GetIsDualCasting());
				}
				// every counted cast makes sure its caster has a meter; a held spell builds Heat while it is held (Held, below), not here
				if (auto* track = TrackOf(actor, a_s); track && !info.held) {
					track->meter.Cast(track == &gPlayer ? a_t : a_enemy, info.school, CostOf(item, actor), info.element, dual);
					if (a_s.debugLog && track == &gPlayer) {
						SKSE::log::info("cast {} ({}{}): charge {:.0f}, heat {:.0f}, {}", item->GetName(), Heat::SchoolName(info.school), dual ? ", dual" : "",
							gPlayer.meter.Charge(a_t), gPlayer.meter.HeatNow(), Heat::StageName(gPlayer.meter.StageNow(a_t)));
					}
				}
			}
		}

		// the key's and DevBench's values, each once - one taken under settings a switch-off has since overtaken was put in after that
		// switch-off's own clear, and never counts (as a cast's, above). True: the key misfired
		[[nodiscard]] bool TakeInputs(const Settings& a_s, const Heat::Tuning& a_t)
		{
			bool  misfired = false;
			bool  keyDown = false;
			int   benchStage = -1;
			float benchCharge = -1.0f, benchHeat = -1.0f;
			{
				std::lock_guard lock(gInLock);
				keyDown = gKey.exchange(false) && gKeyAt > gOffGen;
				benchStage = gBenchStageAt > gOffGen ? gBenchStage.load() : -1;
				benchCharge = gBenchChargeAt > gOffGen ? gBenchCharge.load() : -1.0f;
				benchHeat = gBenchHeatAt > gOffGen ? gBenchHeat.load() : -1.0f;
				gBenchStage = -1;
				gBenchCharge = gBenchHeat = -1.0f;
				if (gBenchHoldAt <= gOffGen) {
					gBenchHold = false;
				}
			}
			if (keyDown) {
				auto* ui = RE::UI::GetSingleton();
				if (ui && !ui->GameIsPaused()) {
					const auto r = gPlayer.meter.PressKey(a_t);
					if (r == Heat::Release::kMisfire) {
						gMisfire = kMisfireFlash;
						misfired = true;
					}
					if (a_s.debugLog) {
						static constexpr const char* kSaid[]{ "Surge", "not ready", "too cold", "too hot", "waiting to cool", "MISFIRE", "hold to focus" };
						SKSE::log::info("the Surge key: {} (heat {:.0f})", kSaid[static_cast<int>(r)], gPlayer.meter.HeatNow());
					}
				}
			}
			if (benchStage >= 0) {
				gPlayer.meter.ForceStage(a_t, static_cast<Heat::Stage>(std::clamp(benchStage, 0, 4)));
			}
			if (benchCharge >= 0.0f) {
				gPlayer.meter.SetCharge(a_t, benchCharge);
			}
			if (benchHeat >= 0.0f) {
				gPlayer.meter.SetHeat(benchHeat);
			}
			return misfired;
		}

		// a spell a held ward stops feeds the Surge bar. The game spends the ward's power on it (its damage, as Dynamic Wards reads it), so it
		// works with or without that mod; a power put back (a new ward) only re-reads. Read only while a ward is held: what was spent while none
		// was is forgotten, never fed late. a_building: the bars were filling as the frame began. True: a ward is held
		[[nodiscard]] bool FeedWard(RE::PlayerCharacter* a_player, const Heat::Tuning& a_t, bool a_building)
		{
			if (!a_t.wardsFeed || !WardHeld(a_player)) {
				gWardTaken = -1.0f;
				return false;
			}
			const auto spent = Heat::WardSpent(gWardTaken, -a_player->GetActorValueModifier(RE::ACTOR_VALUE_MODIFIER::kDamage, RE::ActorValue::kWardPower));
			if (spent.feed > 0.0f && a_building) {
				gPlayer.meter.Absorb(a_t, spent.feed);
			}
			gWardTaken = spent.mark;
			return true;
		}

		// magicka to take from an actor once the bars are done with
		using TakeBacks = std::vector<std::pair<RE::NiPointer<RE::Actor>, float>>;

		// every enemy's bars, one frame on; one gone, calmed or idle loses its meter
		void TickEnemies(const Settings& a_s, const Heat::Tuning& a_enemy, float dt, TakeBacks& a_back)
		{
			for (auto it = gEnemies.begin(); it != gEnemies.end();) {
				const auto actorPtr = it->second.actor.get();
				auto*      actor = actorPtr.get();
				auto&      track = it->second;
				// enemy meters switched off (or the actor gone): let go before anything of this frame is charged to it
				if (!actor || !a_s.enemies) {
					it = gEnemies.erase(it);
					continue;
				}
				// one no longer hostile (calmed, yielded, made a follower) or dead loses its meter before anything of this frame is charged
				// to it, so its spells stop taking the bonus (Multiplier). Asked of every tracked enemy each pass of the meters, not only
				// after a combat or death event (those still wake the pass): a change of side can come without one
				if (!Heats(actor, a_s)) {
					it = gEnemies.erase(it);
					continue;
				}
				Held(actor, track, a_enemy, a_s, dt);
				track.meter.Advance(a_enemy, dt);
				if (const float back = Regen(actor, track, a_enemy, dt); back > 0.0f) {
					a_back.emplace_back(actorPtr, back);
				}
				// an idle meter holds nothing: its next cast makes it anew - unless a hand still holds one that counts: a spell that went on past the
				// cooldown's end (Held ran before Advance ended it) builds again next frame, with no new cast to make the meter again
				if (track.meter.Idle() && !HoldingNow(actor, a_s)) {
					it = gEnemies.erase(it);
				} else {
					NoteEnemyGrowth(actorPtr, track, a_enemy, a_s);
					++it;
				}
			}
			gEnemiesAny = !gEnemies.empty();
		}

		// the player's bars as everything else sees them this frame
		[[nodiscard]] MeterView ViewOf(const Heat::Meter& m, const Heat::Tuning& a_t)
		{
			MeterView  view;
			const auto band = Heat::BandOf(a_t);
			view.charge = m.Charge(a_t);
			view.heat = m.HeatNow();
			view.stage = m.StageNow(a_t);
			view.state = m.Now();
			view.timer = m.Timer();
			view.timerOf = m.Now() == Heat::Meter::State::kSurge ? a_t.burst : std::max(a_t.cooldown, 0.1f);
			view.ready = m.Ready(a_t);
			view.gate = m.Gated(a_t);
			view.bandLow = band.low;
			view.redLine = band.red;
			view.redZone = m.RedZone(a_t);
			view.focus = std::clamp(m.FocusHeld() / std::max(a_t.focusSeconds, 0.05f), 0.0f, 1.0f);
			view.misfire = gMisfire / kMisfireFlash;
			view.misfires = m.Misfires();
			view.last = m.Last();
			view.bonus = m.Bonus(a_t);
			view.regen = m.MagickaRegen(a_t);
			view.enemies = gEnemies.size();
			return view;
		}

		// the cycle's beats, each heard once at its change (the sounds' own switches are read in PlayCue)
		void Beats(const MeterView& view, bool misfired)
		{
			if (misfired) {
				PlayCue(Cue::kMisfire);
				MeterEvent("crossfire.misfire", view);
			}
			if (view.state == Heat::Meter::State::kSurge && gCueState != Heat::Meter::State::kSurge) {
				PlayCue(Cue::kFire);
				MeterEvent("crossfire.surge", view);
			}
			if (view.state == Heat::Meter::State::kCooldown && gCueState == Heat::Meter::State::kSurge) {
				PlayCue(Cue::kBurnout);
				MeterEvent("crossfire.burnout", view);
			}
			if (view.ready && !gCueReady) {
				PlayCue(Cue::kReady);
				MeterEvent("crossfire.ready", view);
			}
			gCueState = view.state;
			gCueReady = view.ready;
		}

		// Crossfire went on or off since the last frame. Off: everything let go, its inputs too. On: only the state is let go - the inputs taken
		// since (casts, the key, DevBench's values; OnCast, PressSurgeKey and the bench take nothing while Crossfire is off) are the new
		// session's and stay where they are, so none taken during the reset is lost
		void Switched(bool a_on, std::uint64_t a_gen)
		{
			if (a_on) {
				ResetState();
				ReleaseHands();
				ReleaseSurge();
				ReleaseMarks();
			} else {
				gOffGen = a_gen;
				ReleaseAll(a_gen);
			}
		}

		// a frame while Crossfire is off: what other mods show of us is given back, and the pass goes to sleep
		void OffFrame(const Settings& a_s)
		{
			UpdateTrueHud({}, a_s);                               // TrueHUD's special bar
			UpdateArcColors({}, a_s);                             // Reticle Arcs' spell arcs, their own colors
			PublishCharges(0.0f, 1.0f, EnemyTuning(a_s.tuning));  // the enemies were let go: their charges with them
			{
				std::lock_guard lock(gViewLock);
				gView = {};
			}
			// a slider's change made before the switch still waits to be saved: awake until it is
			if (!SaveIfOwed()) {
				gArmed.fetch_and(~std::uint32_t{ kMetersRunning }, std::memory_order_relaxed);
			}
		}

		// what the bars alone say of the pass's sleep
		struct Rest
		{
			bool all{ false };    // nothing of them moves or waits
			bool quiet{ false };  // they move by whole points only: no enemy meter, no hand casting or focusing, no misfire flash
		};

		// the bars' own frame: what was taken in since the last, then the time, for the player and every enemy
		struct Ticked
		{
			MeterView view;
			Rest      rest;
			bool      misfired{ false };
		};
		[[nodiscard]] Ticked TickBars(RE::PlayerCharacter* a_player, const Settings& a_s, const Heat::Wake& a_wake, bool a_slept, TakeBacks& a_back)
		{
			const auto& t = a_s.tuning;
			const auto  enemyTuning = EnemyTuning(t);
			const float dt = a_wake.frame;
			gCastsNow.clear();
			{
				std::lock_guard lock(gInLock);
				gCastsNow.swap(gCasts);
			}
			// the time slept passes BEFORE this frame's casts, key and bench land: a cast made now is not cooled by the seconds slept before it, and
			// its grace starts now - under the tuning the pass went to sleep with: a setting changed during the sleep (its change is what woke the
			// pass) takes effect from the wake on, never over the time slept before it
			static std::optional<Heat::Tuning> sleptWith;
			if (a_slept) {
				gPlayer.meter.Advance(sleptWith ? *sleptWith : t, a_wake.slept);
			}
			sleptWith = t;
			// what the ward took since the last frame was taken in the state the frame starts in: never after this frame's casts, key or
			// DevBench's values (a Heat set ends a cooldown), nor after its time (a cooldown ending now feeds none)
			const bool building = gPlayer.meter.Now() == Heat::Meter::State::kBuilding;
			TakeCasts(a_s, t, enemyTuning);
			Ticked out;
			out.misfired = TakeInputs(a_s, t);

			Held(a_player, gPlayer, t, a_s, dt);
			if (t.mode != Heat::SurgeMode::kKey || !KeyStillDown(a_s.surgeKey)) {
				gKeyHeld = false;
			}
			const bool focusing = (t.mode == Heat::SurgeMode::kKey && (gKeyHeld.load() || gBenchHold.load())) || HandsCharged(a_player);
			gPlayer.meter.Focus(t, focusing, dt);
			gPlayer.meter.Advance(t, dt);
			const bool wardHeld = FeedWard(a_player, t, building);
			if (const float back = Regen(a_player, gPlayer, t, dt); back > 0.0f) {
				a_back.emplace_back(RE::NiPointer<RE::Actor>(a_player), back);
			}
			gMisfire = std::max(gMisfire - dt, 0.0f);
			TickEnemies(a_s, enemyTuning, dt, a_back);
			if (gWardHit.exchange(false, std::memory_order_relaxed)) {
				gWardWindow = kWardWindow;
			}
			gWardWindow = wardHeld ? (std::max)(gWardWindow - dt, 0.0f) : 0.0f;
			// never at rest while a hand holds a spell that counts: it goes on through a cooldown's end with no new cast to wake the pass
			out.rest.all = gEnemies.empty() && gPlayer.meter.Idle() && gMisfire <= 0.0f && gWardWindow <= 0.0f && !HoldingNow(a_player, a_s);
			out.rest.quiet = gEnemies.empty() && gMisfire <= 0.0f && !focusing && !HandBusy(a_player);
			out.view = ViewOf(gPlayer.meter, t);
			PublishCharges(out.view.charge, out.view.bonus, enemyTuning);
			Beats(out.view, out.misfired);
			return out;
		}

		// back to sleep once all of it is at rest; or, with nothing moving frame by frame, asleep until the bars next move a whole point or a
		// live mark next hurts, crackles or ends. A wake from anywhere ends either
		void SleepIfStill(const Rest& a_rest, const Settings& a_s)
		{
			if (SaveIfOwed()) {
				return;  // a slider's change waits to be saved: awake until it is
			}
			if (a_rest.all && SurgeAtRest() && HandsAtRest() && MarksAtRest()) {
				gArmed.fetch_and(~std::uint32_t{ kMetersRunning }, std::memory_order_relaxed);
			} else if (a_rest.quiet && SurgeQuiet() && HandsQuiet() && MarksQuiet()) {
				if (const float wait = (std::min)(gPlayer.meter.SecondsToNextChange(a_s.tuning), MarksNextChange(a_s)); wait > 0.05f) {
					gTimedFor = wait;
					gTimedSum = 0.0f;
					gArmed.fetch_or(kMetersTimed, std::memory_order_relaxed);
					gArmed.fetch_and(~std::uint32_t{ kMetersRunning }, std::memory_order_relaxed);
				}
			}
		}
	}

	void Frame(float a_delta)
	{
		// a timed sleep ends here: the whole time slept is caught up below (the meter's Advance is exact over any span)
		float      span = a_delta;
		const bool slept = (gArmed.load(std::memory_order_relaxed) & kMetersTimed) != 0;
		if (slept) {
			span = gTimedSum;
			gTimedSum = 0.0f;
			SurgeWoke();
		}
		// before anything is read: a wake from here on runs the pass again next frame
		gArmed.fetch_or(kMetersRunning, std::memory_order_relaxed);
		gArmed.fetch_and(~std::uint32_t{ kMetersWoken | kMetersTimed }, std::memory_order_relaxed);
		gMeterFrames.fetch_add(1, std::memory_order_relaxed);
		NewReadFrame();
		// the settings with their own change count: a cast judged by later settings (Crossfire back on) carries a later count, and a
		// switch-off this frame keeps it
		std::uint64_t readGen = 0;
		const auto    s = Config(readGen);
		gEnemiesOn = s.enemies;
		gEnemyGrowth.clear();  // made again below from the enemies kept; a pass that stops early leaves it empty (grown art goes back)
		// the frame's own time for the frame's work; a slept span only cools and drains the bars (Heat::SplitWake)
		const auto  wake = Heat::SplitWake(slept ? span : a_delta, a_delta);
		const float dt = wake.frame;
		auto*       player = RE::PlayerCharacter::GetSingleton();
		const bool  on = s.enabled && player;
		// a ward hit wakes the pass only while there is one to run: Crossfire on, with a player
		gWardsFeedOn = on && s.tuning.wardsFeed;
		if (on != std::exchange(gWasOn, on)) {
			Switched(on, readGen);
		}
		if (!on) {
			OffFrame(s);
			return;
		}
		// slow magicka, taken once the bars are done with: kept from frame to frame so a frame allocates nothing (main thread only)
		static auto& takeBack = Kept::Make<TakeBacks>();
		takeBack.clear();
		Ticked now;
		{
			const ::FrameCost::Scope cost{ 0, "the bars: casts, held spells, the key, the clocks" };
			now = TickBars(player, s, wake, slept, takeBack);
		}
		auto& view = now.view;
		if (now.misfired && s.tuning.backlash) {
			Backlash(player, s.tuning, s.debugLog);
		}
		for (const auto& [actor, back] : takeBack) {
			actor->AsActorValueOwner()->DamageActorValue(RE::ActorValue::kMagicka, back);
		}
		takeBack.clear();
		view.boosted = gBoosted.load();
		{
			// the spells grow with the charge, sputter in the cooldown and at a misfire - before the hand lights read it
			const ::FrameCost::Scope cost{ 1, "the spells' growth, red zone, focus and lingering effects" };
			UpdateSurge(view, s, dt);
		}
		{
			const ::FrameCost::Scope cost{ 2, "the hand lights" };
			UpdateHands(view.stage, view.stage, s);
		}
		{
			// Overheating fire / frost spells leave scorch / frost marks that hurt
			const ::FrameCost::Scope cost{ 3, "the scorch and frost marks" };
			// after a timed sleep the whole span slept: a mark is aged by it exactly (Marks::Pool::AdvanceSpan)
			UpdateMarks(view, s, slept ? wake.slept + wake.frame : dt);
		}
		ReleaseSpellsNow();
		{
			const ::FrameCost::Scope cost{ 4, "TrueHUD's bar and Reticle Arcs' colors" };
			UpdateTrueHud(view, s);
			UpdateArcColors(view, s);
		}
		{
			std::lock_guard lock(gViewLock);
			gView = view;
		}
		SleepIfStill(now.rest, s);
	}

	namespace
	{
		// an enemy with no meter has no published bonus
		float EnemyBonus(RE::Actor* a_actor)
		{
			// no enemy has a meter: no lock; and never a handle asked of the game off the main thread (it can make one)
			if (!gEnemiesAny.load(std::memory_order_relaxed)) {
				return 1.0f;
			}
			const auto      key = a_actor->GetFormID();
			std::lock_guard lock(gChargeLock);
			const auto      it = gEnemyNow.find(key);
			return it != gEnemyNow.end() && it->second.actor == a_actor ? it->second.bonus : 1.0f;
		}
	}

	float Multiplier(RE::Actor* a_caster, const RE::MagicItem* a_item, const RE::EffectSetting* a_effect)
	{
		// asleep: every meter is idle, and an idle meter gives no bonus
		if (!a_caster || !a_item || !a_effect || !MetersAwake()) {
			return 1.0f;
		}
		const auto& s = ConfigNow();
		// any thread: only the player, or an enemy whose meter the main thread already made (Heats judged it then)
		if (!s.enabled || (!a_caster->IsPlayerRef() && !s.enemies) || !Boosted(a_effect, s.boost)) {
			return 1.0f;
		}
		const auto info = Read(a_item);
		if (!Heat::KindCounts(info.facts.kind, s.counts)) {
			return 1.0f;
		}
		const float k = a_caster->IsPlayerRef() ? gPlayerBonus.load() : EnemyBonus(a_caster);
		if (k != 1.0f) {
			++gBoosted;
		}
		return k;
	}

	namespace
	{
		void ResetAll(std::uint64_t a_keepAfter)
		{
			ResetState();
			// the inputs handed in from other threads: a load or a switch-off drops what was meant for the game before - a cast taken
			// after Crossfire came back on (a later settings count than the switch-off's frame read) is the new session's and stays
			{
				std::lock_guard lock(gInLock);
				std::erase_if(gCasts, [a_keepAfter](const Cast& a_cast) { return a_cast.gen <= a_keepAfter; });
			}
			gKeyHeld = false;
			gWardHit = false;
			// the key and DevBench's values: each taken under later settings than the switch-off read (Crossfire back on) stays
			std::lock_guard lock(gInLock);
			if (gKeyAt <= a_keepAfter) {
				gKey = false;
			}
			if (gBenchHoldAt <= a_keepAfter) {
				gBenchHold = false;
			}
			if (gBenchStageAt <= a_keepAfter) {
				gBenchStage = -1;
			}
			if (gBenchHeatAt <= a_keepAfter) {
				gBenchHeat = -1.0f;
			}
			if (gBenchChargeAt <= a_keepAfter) {
				gBenchCharge = -1.0f;
			}
		}
	}

	void ReleaseAll(std::uint64_t a_keepAfter)
	{
		ResetAll(a_keepAfter);
		ReleaseHands();
		ReleaseSurge();
		ReleaseMarks();
	}

	MeterView PlayerView()
	{
		std::lock_guard lock(gViewLock);
		return gView;
	}

	float ChargeOf(RE::Actor* a_actor)
	{
		if (!a_actor) {
			return 0.0f;
		}
		if (a_actor->IsPlayerRef()) {
			return gPlayerCharge.load();
		}
		// TrueHUD asks this for every actor whose bar it draws, every frame: with no enemy meter, no lock; by form id, no handle
		if (!gEnemiesAny.load(std::memory_order_relaxed)) {
			return 0.0f;
		}
		const auto      key = a_actor->GetFormID();
		std::lock_guard lock(gChargeLock);
		const auto      it = gEnemyNow.find(key);
		return it != gEnemyNow.end() && it->second.actor == a_actor ? it->second.charge : 0.0f;
	}
}
