// Arcane Overdrive - SKSE plugin (SpellMasteryHeat.dll, its first name)
// Copyright (C) 2026 izzydoingit
//
// This program is free software: you can redistribute it and/or modify it under the terms of the GNU
// General Public License as published by the Free Software Foundation, either version 3 of the License,
// or (at your option) any later version. See LICENSE.txt.
//
// Two bars. Casting fills the Overdrive bar (faster in one school; switching school costs some; it drains a few seconds
// after your last cast). Casting FAST builds Heat, which cools when you ease off: its stages - Warm, Hot, Overheating -
// each give your spells a little more power and the lights on your casting hands a little more reach. A full Overdrive
// bar goes when Heat lets it (by default only in the sweet spot: too cold does nothing, too hot misfires): a short burst
// at the top bonus, then a cooldown with slower magicka. It needs no plugin (.esp) and no script, and writes nothing
// into the save.
//
// THE FILES, AND WHAT EACH ONE IS FOR
//   main.cpp        this file - the hooks (the player's update; each effect as it lands; each art effect as it starts), the
//                   spell cast and hit events, the player's 3D rebuilt, the Overdrive key, and the order things start in
//   Heat.h          the two bars as plain numbers: the charge, the heat, its stages and gate, misfires, Overdrive, the
//                   cooldown, penalties, which spells count - tests/test_heat.cpp
//   Scaled.h        the light scaler of the fading module Illuminated and RELight - Spell Lighting NG share (FadeGlow.h
//                   Glow::Scaled), copied unchanged - tests/test_heat.cpp
//   IniText.h       a settings file's lines as plain text (the same file in each of these plugins) - tests/test_heat.cpp
//   SettingsText.h  the settings, their keys in the two files, the three presets, and key names - tests/test_heat.cpp
//   Settings.cpp    the settings files, Data\SKSE\Plugins\SpellMasteryHeat.ini (the menu's) and SpellMasteryHeat
//                   Advanced.ini (every number), and the one shared copy
//   Spells.cpp      what a spell is to the meter (school, kind, held, element) and which effects are boosted
//   Meters.cpp      the bars: casts, held spells, the key, the clocks, slow magicka, a misfire's backlash, the bonus
//   Hands.cpp       the lights on the casting hands, scaled (and the optional hand glow of its own)
//   Menu.cpp        the settings and debug pages in SKSE Menu Framework
//   TrueHud.cpp     the Overdrive bar as TrueHUD's special bar, colored by the Heat
//   Arcs.cpp        both bars as Reticle Arcs arcs round the crosshair
//   Overload.h      the overcharge on the spells as plain numbers: growth with the bar, the red zone, the focus, the sputter - tests
//   Overload.cpp    puts them on the casting art in the hands, the player's projectiles, explosions, hazards and hit effects
//   Marks.h         the scorch / frost marks as plain numbers: the cap, the refresh, the lifetime, the hurt ticks - tests
//   Marks.cpp       hears of the Overheating impacts, shows each mark with a vanilla hazard's model, hurts who stands in it
//   DevBench.cpp    what DevBench can read and do
//   Clash*          the clashes and spell struggles (Crossfire's code): ClashCore.* the game-free core - tests/test_clash.cpp;
//                   ClashPass.cpp the pass, each frame a projectile flies; ClashStruggle.cpp locked streams; ClashClassify.cpp what a projectile
//                   is; ClashAim.cpp auto lock; ClashLights.cpp the light a design casts; ClashSettings.cpp the files;
//                   ClashMenu.cpp its two pages; ClashDevBench.cpp
//   Plugin.h        what they share      PCH.h  what they all include
//   MenuStyle.h     the menu look every plugin of ours shares (Dynamic Wards' copy is the master)
//   RuntimeGuard.h, Translation.h, FrameCost.h (what each pass costs)  shared word for word (Tools\Shared Plugin Code is the master)
//   DevBenchAPI.*, SKSEMenuFramework.h, TrueDirectionalMovementAPI.h, TrueHUDAPI.h, ReticleArcsAPI.h  other authors'
//                   headers, copied unchanged (their licenses beside them; TDM's and TrueHUD's are GPL-3.0, as this plugin)

#include "Plugin.h"
#include "ClashShared.h"
#include "Guarded.h"
#include "RuntimeGuard.h"
#include "Translation.h"

namespace
{
	using Safe::Guarded;

	// ------------------------------------------------------------------ the player's update, while a pass is awake
	struct PlayerUpdate
	{
		static void thunk(RE::PlayerCharacter* a_this, float a_delta)
		{
			func(a_this, a_delta);
			// a cold mod stops here: a cast, a projectile, the key, a setting or a load wakes a pass, and each pass ends itself. The
			// hook itself stays: other mods chain this slot, so it cannot be taken out again, and nothing else calls a plugin each frame
			if (!Plugin::MetersAwake() && !Crossfire::Awake()) {
				return;
			}
			const auto start = std::chrono::steady_clock::now();
			if (Plugin::MetersAwake()) {
				Guarded("the meters", [&] { Plugin::Frame(a_delta); });
			}
			// asked again after the meters: they may have just hung an afterglow, which this pass fades (ClashLights.cpp)
			if (Crossfire::Awake()) {
				// the clashes and spell struggles (ClashPass.cpp)
				const ::FrameCost::Scope cost{ 5, "the clashes and spell struggles" };
				Guarded("the clashes", [&] { Crossfire::Update(a_delta); });
			}
			Plugin::NoteFrameCost(std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - start).count());
		}
		static inline REL::Relocation<decltype(thunk)> func;
		static void                                    Install()
		{
			REL::Relocation<std::uintptr_t> vtbl{ RE::PlayerCharacter::VTABLE[0] };
			func = vtbl.write_vfunc(REL::Relocate(0xAD, 0xAD, 0xAF), thunk);  // Actor::Update: 0xAD SE/AE, 0xAF VR
		}
	};

	// ------------------------------------------------------------------ each new effect, as it takes its perks
	// The damage bonus: ActiveEffect::AdjustForPerks (slot 0x00 of each effect class's table) is where the game sets a new
	// effect's final magnitude from the caster's perks, before the effect starts; the caster's bonus multiplies it right
	// after. MagicTarget::AddTarget's magnitude and power were tried first and measured to change nothing (a Firebolt hit the
	// same with either raised). Hooked: the value-modifier classes (damage and drains) and the other harmful ones.
	template <class T>
	struct PerksAdjusted
	{
		static void thunk(T* a_this, RE::Actor* a_caster, RE::MagicTarget* a_target)
		{
			func(a_this, a_caster, a_target);
			// a new effect only: one already running has had its bonus, and a second adjustment would compound it
			if (a_caster && a_this->elapsedSeconds <= 0.0f && a_this->spell && a_this->effect && a_this->effect->baseEffect &&
				std::isfinite(a_this->magnitude)) {
				const float k = Guarded("the spell bonus", 1.0f, [&] { return Plugin::Multiplier(a_caster, a_this->spell, a_this->effect->baseEffect); });
				if (k != 1.0f) {
					a_this->magnitude *= k;
				}
			}
		}
		static inline REL::Relocation<decltype(thunk)> func;
		static void                                    Install()
		{
			REL::Relocation<std::uintptr_t> vtbl{ T::VTABLE[0] };
			func = vtbl.write_vfunc(0x00, thunk);
		}
	};

	template <class... T>
	void InstallPerksAdjusted()
	{
		(PerksAdjusted<T>::Install(), ...);
	}

	// ------------------------------------------------------------------ each explosion and hazard as it is made
	// Initialize (SE/AE 0xA2, VR 0xA3) runs once as one is made: it is noted, and Overload.cpp grows the player's to the size
	// their spells had then
	template <class T>
	struct Made
	{
		static void thunk(T* a_this)
		{
			func(a_this);
			Guarded("an explosion or hazard made", [&] { Plugin::NoteSpawned(a_this); });
		}
		static inline REL::Relocation<decltype(thunk)> func;
		static void                                    Install()
		{
			REL::Relocation<std::uintptr_t> vtbl{ T::VTABLE[0] };
			func = vtbl.write_vfunc(REL::Relocate(0xA2, 0xA2, 0xA3), thunk);
		}
	};

	// ------------------------------------------------------------------ each art effect as it starts on someone
	// ReferenceEffect::Init (0x36), as Light Placer by powerof3 (GPL-3.0) hooks it: the player's spells' hit art is noted here,
	// so Overload.cpp never walks every effect in the world for it
	struct ArtStarted
	{
		static bool thunk(RE::ModelReferenceEffect* a_this)
		{
			const bool started = func(a_this);
			// asleep nothing is grown, so there is nothing to note or time
			if (started && Plugin::MetersAwake()) {
				const auto start = std::chrono::steady_clock::now();
				Guarded("an art effect started", [&] { Plugin::NoteHitArt(a_this); });
				// many threads start art at once and FrameCost::Note is a read, then a store: one at a time, and a game thread
				// never waits for it (a busy meter skips that sample)
				static std::mutex            costLock;
				std::unique_lock<std::mutex> lock(costLock, std::try_to_lock);
				if (lock.owns_lock()) {
					::FrameCost::Note(6, "an art effect starts (each, after it)", std::chrono::duration<float, std::micro>(std::chrono::steady_clock::now() - start).count());
				}
			}
			return started;
		}
		static inline REL::Relocation<decltype(thunk)> func;
		static void                                    Install()
		{
			REL::Relocation<std::uintptr_t> vtbl{ RE::ModelReferenceEffect::VTABLE[0] };
			func = vtbl.write_vfunc(0x36, thunk);
		}
	};

	// ------------------------------------------------------------------ the player's 3D rebuilt (SKSE's own event)
	// the hand magic nodes are found again only then (Hands.cpp), never by a timed search of the whole skeleton
	class NodeSink final : public RE::BSTEventSink<SKSE::NiNodeUpdateEvent>
	{
	public:
		static NodeSink* Get()
		{
			static NodeSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(const SKSE::NiNodeUpdateEvent* a_event, RE::BSTEventSource<SKSE::NiNodeUpdateEvent>*) override
		{
			if (a_event && a_event->reference && a_event->reference->IsPlayerRef()) {
				Plugin::PlayerNodesChanged();
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------------ a loading screen ending
	// it empties the scene's lists: a light of ours left hanging lights nothing and holds its entry, so each is let go and made again
	class LoadingSink final : public RE::BSTEventSink<RE::MenuOpenCloseEvent>
	{
	public:
		static LoadingSink* Get()
		{
			static LoadingSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(const RE::MenuOpenCloseEvent* a_event, RE::BSTEventSource<RE::MenuOpenCloseEvent>*) override
		{
			Guarded("a loading screen", [&] {
				if (a_event && !a_event->opening && std::string_view(a_event->menuName.c_str()) == RE::LoadingMenu::MENU_NAME) {
					if (auto* tasks = SKSE::GetTaskInterface()) {
						tasks->AddTask([]() {
							Guarded("a loading screen ended", [] {
								Plugin::RenewHandGlow();
								Crossfire::ClearLights();
							});
						});
					}
				}
			});
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------------ the game's spell cast event
	class CastSink final : public RE::BSTEventSink<RE::TESSpellCastEvent>
	{
	public:
		static CastSink* Get()
		{
			static CastSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event, RE::BSTEventSource<RE::TESSpellCastEvent>*) override
		{
			if (a_event && a_event->object) {
				if (auto* actor = a_event->object->As<RE::Actor>()) {
					Guarded("a spell cast", [&] { Plugin::OnCast(actor, RE::TESForm::LookupByID<RE::MagicItem>(a_event->spell)); });
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------------ the player's spells hitting someone (the lingering hit effects)
	class HitSink final : public RE::BSTEventSink<RE::TESHitEvent>
	{
	public:
		static HitSink* Get()
		{
			static HitSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(const RE::TESHitEvent* a_event, RE::BSTEventSource<RE::TESHitEvent>*) override
		{
			if (a_event && a_event->cause && a_event->cause->IsPlayerRef() && a_event->target && a_event->source) {
				if (auto* target = a_event->target->As<RE::Actor>()) {
					Guarded("a hit", [&] { Plugin::NoteHit(target, a_event->source); });
				}
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------------ her hand beginning or firing a spell (SKSE's own event)
	// the earliest word of a cast, a held spell's too: it wakes the meters' pass. A sink only notes (it may be an animation thread)
	class ActionSink final : public RE::BSTEventSink<SKSE::ActionEvent>
	{
	public:
		static ActionSink* Get()
		{
			static ActionSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(const SKSE::ActionEvent* a_event, RE::BSTEventSource<SKSE::ActionEvent>*) override
		{
			Guarded("a spell action", [&] {
				using T = SKSE::ActionEvent::Type;
				const auto type = a_event && a_event->actor ? a_event->type.get() : T::kWeaponSwing;
				if ((type == T::kSpellCast || type == T::kSpellFire) && a_event->actor->IsPlayerRef()) {
					Plugin::PlayerBeganCast();
				}
			});
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------------ an actor leaving combat or dying (the game's own events)
	// an enemy's meter is asked about then, never on a clock (Meters.cpp)
	class CombatSink final : public RE::BSTEventSink<RE::TESCombatEvent>
	{
	public:
		static CombatSink* Get()
		{
			static CombatSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(const RE::TESCombatEvent* a_event, RE::BSTEventSource<RE::TESCombatEvent>*) override
		{
			if (a_event && a_event->actor && a_event->newState.get() == RE::ACTOR_COMBAT_STATE::kNone) {
				Guarded("an actor leaving combat", [&] { Plugin::NoteActorLeft(a_event->actor->GetFormID()); });
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	class DeathSink final : public RE::BSTEventSink<RE::TESDeathEvent>
	{
	public:
		static DeathSink* Get()
		{
			static DeathSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(const RE::TESDeathEvent* a_event, RE::BSTEventSource<RE::TESDeathEvent>*) override
		{
			if (a_event && a_event->actorDying) {
				Guarded("an actor dying", [&] { Plugin::NoteActorLeft(a_event->actorDying->GetFormID()); });
			}
			return RE::BSEventNotifyControl::kContinue;
		}
	};

	// ------------------------------------------------------------------ the Overdrive key
	// Any key: keyboard keys by their DirectInput scan code, mouse buttons from 256, gamepad buttons 266-281 (the
	// numbering SKSE plugins share - SettingsText::GamepadCode). While the menu waits for a key ("Set the key"), the next key pressed becomes it
	// (Esc cancels); otherwise the set key starts Overdrive when the meter is ready.
	std::atomic<bool> gCapture{ false };

	int CodeOf(const RE::ButtonEvent& a_button)
	{
		const auto id = a_button.GetIDCode();
		switch (a_button.GetDevice()) {
		case RE::INPUT_DEVICE::kKeyboard:
			return static_cast<int>(id);
		case RE::INPUT_DEVICE::kMouse:
			// the wheel turns in steps, never held: no key
			if (id == RE::BSWin32MouseDevice::Keys::kWheelUp || id == RE::BSWin32MouseDevice::Keys::kWheelDown) {
				return -1;
			}
			return 256 + static_cast<int>(id);
		case RE::INPUT_DEVICE::kGamepad:
			return Plugin::SettingsText::GamepadCode(id);
		default:
			return -1;
		}
	}

	class InputSink final : public RE::BSTEventSink<RE::InputEvent*>
	{
	public:
		static InputSink* Get()
		{
			static InputSink sink;
			return &sink;
		}
		RE::BSEventNotifyControl ProcessEvent(RE::InputEvent* const* a_event, RE::BSTEventSource<RE::InputEvent*>*) override
		{
			Guarded("the Overdrive key", [&] {
				for (auto* e = a_event ? *a_event : nullptr; e; e = e->next) {
					const auto* button = e->AsButtonEvent();
					if (button && (button->IsDown() || button->IsUp())) {
						Button(*button);
					}
				}
			});
			return RE::BSEventNotifyControl::kContinue;
		}

	private:
		std::atomic<int> held{ -1 };  // the key held for the focus gate

		void Button(const RE::ButtonEvent& a_button)
		{
			const int code = CodeOf(a_button);
			if (code < 0) {
				return;
			}
			if (a_button.IsDown() && gCapture.exchange(false)) {
				if (code != 1) {  // Esc cancels
					Plugin::ApplySetting("OverdriveKey", code);
					Plugin::SaveSettings();
					SKSE::log::info("Overdrive key set: {} ({})", Plugin::SettingsText::KeyName(code), code);
				}
				return;
			}
			// a release always lets go, whatever the settings say now, so the focus gate cannot stay held
			if (a_button.IsUp()) {
				if (code == held.load()) {
					held = -1;
					Plugin::HoldOverdriveKey(false);
				}
				return;
			}
			// a press in a pausing menu (the console, the map) would fire Overdrive as the menu closes
			auto*      ui = RE::UI::GetSingleton();
			const auto s = Plugin::Config();
			if (!ui || ui->GameIsPaused() || !s.enabled || s.tuning.mode != Heat::OverdriveMode::kKey || code != s.overdriveKey) {
				return;
			}
			held = code;
			Plugin::HoldOverdriveKey(true);
			Plugin::PressOverdriveKey();
		}
	};

	// a spray's hits (FlameProjectile::AddImpact, vfunc 0xBD): while it is locked in a struggle, a hit past the meeting point
	// is dropped - the foe's spray stops where the two meet. The slot returns the impact it added, or null, and the game's caller
	// tests it (read in the exe); CommonLib's header says void
	struct FlameAddImpact
	{
		static RE::Projectile::ImpactData* thunk(RE::FlameProjectile* a_this, RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_at, const RE::NiPoint3& a_velocity,
			RE::hkpCollidable* a_collidable, std::int32_t a_arg6, std::uint32_t a_arg7)
		{
			if (Guarded("a spray's hit", false, [&] {
					if (!Crossfire::OnMainThread()) {
						Crossfire::Counters().impactsOffThread.fetch_add(1, std::memory_order_relaxed);
					}
					return Crossfire::Struggles::FlameHitPastFront(a_this, a_at);
				})) {
				return nullptr;
			}
			auto* impact = func(a_this, a_ref, a_at, a_velocity, a_collidable, a_arg6, a_arg7);
			Guarded("an impact", [&] { Plugin::NoteImpact(a_this, impact); });
			return impact;
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// every other projectile's impacts (Projectile::AddImpact, the same slot): the marks hear of an impact here (Marks.cpp)
	template <class T>
	struct Impact
	{
		static RE::Projectile::ImpactData* thunk(T* a_this, RE::TESObjectREFR* a_ref, const RE::NiPoint3& a_at, const RE::NiPoint3& a_velocity, RE::hkpCollidable* a_collidable,
			std::int32_t a_arg6, std::uint32_t a_arg7)
		{
			auto* impact = func(a_this, a_ref, a_at, a_velocity, a_collidable, a_arg6, a_arg7);
			Guarded("an impact", [&] { Plugin::NoteImpact(a_this, impact); });
			return impact;
		}
		static inline REL::Relocation<decltype(thunk)> func;
		static void                                    Install()
		{
			REL::Relocation<std::uintptr_t> vtbl{ T::VTABLE[0] };
			func = vtbl.write_vfunc(REL::Relocate(0xBD, 0xBD, 0xBE), thunk);
		}
	};

	// every projectile as its 3D loads (Load3D, 0x6A on every runtime): spells, arrows, traps and scripted casts alike wake the clash pass
	template <class T>
	struct Loaded
	{
		static RE::NiAVObject* thunk(T* a_this, bool a_backgroundLoading)
		{
			auto* root = func(a_this, a_backgroundLoading);
			Crossfire::Wake();
			return root;
		}
		static inline REL::Relocation<decltype(thunk)> func;
		static void                                    Install()
		{
			REL::Relocation<std::uintptr_t> vtbl{ T::VTABLE[0] };
			func = vtbl.write_vfunc(0x6A, thunk);
		}
	};

	template <class... T>
	void InstallProjectiles()
	{
		(Impact<T>::Install(), ...);
		(Loaded<T>::Install(), ...);
	}

	// a concentration spray hurts what its target pick finds (FlameProjectile::RunTargetPick, vfunc 0xB7; measured in
	// Crossfire: its damage does not come through AddImpact). While the spray is locked the only thing past the meeting point
	// is the other caster, so a locked spray picks no target at all
	struct FlameTargetPick
	{
		static bool thunk(RE::FlameProjectile* a_this)
		{
			return Guarded("a spray's target pick", false, [&] { return Crossfire::Struggles::FlameLocked(a_this); }) ? false : func(a_this);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	// auto lock: a one-shot bolt (Lightning Bolt) is aimed as it picks its target (BeamProjectile::RunTargetPick, the same slot)
	struct BeamTargetPick
	{
		static bool thunk(RE::BeamProjectile* a_this)
		{
			Guarded("a bolt's auto lock", [&] { Crossfire::LockBeam(a_this); });
			return func(a_this);
		}
		static inline REL::Relocation<decltype(thunk)> func;
	};

	void OnDataLoaded()
	{
		Plugin::LoadSettings();
		PlayerUpdate::Install();
		// the value modifiers, then the rest of "All harmful spell effects": fear, frenzy, calm, paralysis, stagger, disarm, turn
		// undead, banish. A fear spell's level cap is checked before this, so the bonus never raises it (measured in game)
		InstallPerksAdjusted<RE::ValueModifierEffect, RE::DualValueModifierEffect, RE::AbsorbEffect, RE::AccumulatingValueModifierEffect,
			RE::PeakValueModifierEffect, RE::TargetValueModifierEffect, RE::DemoralizeEffect, RE::FrenzyEffect, RE::CalmEffect,
			RE::ParalysisEffect, RE::StaggerEffect, RE::DisarmEffect, RE::TurnUndeadEffect, RE::BanishEffect>();
		Made<RE::Explosion>::Install();
		Made<RE::Hazard>::Install();
		ArtStarted::Install();
		InstallProjectiles<RE::MissileProjectile, RE::ArrowProjectile, RE::ConeProjectile, RE::BeamProjectile, RE::BarrierProjectile, RE::GrenadeProjectile>();
		Loaded<RE::FlameProjectile>::Install();  // its impacts are FlameAddImpact's, below
		if (auto* holder = RE::ScriptEventSourceHolder::GetSingleton()) {
			holder->AddEventSink<RE::TESSpellCastEvent>(CastSink::Get());
			holder->AddEventSink<RE::TESHitEvent>(HitSink::Get());
			holder->AddEventSink<RE::TESCombatEvent>(CombatSink::Get());
			holder->AddEventSink<RE::TESDeathEvent>(DeathSink::Get());
		}
		if (auto* actions = SKSE::GetActionEventSource()) {
			actions->AddEventSink(ActionSink::Get());
		}
		if (auto* input = RE::BSInputDeviceManager::GetSingleton()) {
			input->AddEventSink(InputSink::Get());
		}
		if (auto* nodes = SKSE::GetNiNodeUpdateEventSource()) {
			nodes->AddEventSink(NodeSink::Get());
		}
		if (auto* ui = RE::UI::GetSingleton()) {
			ui->AddEventSink<RE::MenuOpenCloseEvent>(LoadingSink::Get());
		}
		SKSE::log::info("hooked the player update, each effect as it lands, each explosion / hazard as it is made, each art effect as it starts, each projectile as it loads and hits; listening for spell casts, the player's hits, leaving combat, deaths, her 3D rebuilt and the Overdrive key");
		// the clashes and spell struggles
		Crossfire::LoadSettings();
		Crossfire::Survey();
		Crossfire::FindFearSpell();
		Crossfire::FindStandInBursts();
		Crossfire::FindClashArt();
		REL::Relocation<std::uintptr_t> flame{ RE::FlameProjectile::VTABLE[0] };
		FlameAddImpact::func = flame.write_vfunc(REL::Relocate(0xBD, 0xBD, 0xBE), FlameAddImpact::thunk);    // SE/AE 0xBD, VR 0xBE
		FlameTargetPick::func = flame.write_vfunc(REL::Relocate(0xB7, 0xB7, 0xB8), FlameTargetPick::thunk);  // SE/AE 0xB7, VR 0xB8
		REL::Relocation<std::uintptr_t> beam{ RE::BeamProjectile::VTABLE[0] };
		BeamTargetPick::func = beam.write_vfunc(REL::Relocate(0xB7, 0xB7, 0xB8), BeamTargetPick::thunk);
		SKSE::log::info("clashes: {}", Translation::Load("Data/SKSE/Plugins/SpellMasteryHeat Clash/Translation.json"));
		Plugin::RegisterMenu();
		Crossfire::RegisterMenu();  // its two pages in Arcane Overdrive's section
	}
}

namespace Plugin
{
	void CaptureKey(bool a_on) { gCapture = a_on; }
	bool CapturingKey() { return gCapture.load(); }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	// the wrong game: loaded but idle - a false here makes SKSE add its own "exit game?" box over the guard's
	if (!RuntimeGuard::RightGame("Arcane Overdrive", "Arcane Overdrive", "Arcane Overdrive - VR")) {
		return true;
	}
	SKSE::log::info("Arcane Overdrive {} loading", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string());
	SKSE::GetMessagingInterface()->RegisterListener([](SKSE::MessagingInterface::Message* a_msg) {
		if (!a_msg) {
			return;
		}
		Guarded("SKSE's message", [&] {
			switch (a_msg->type) {
			case SKSE::MessagingInterface::kPostLoad:
				Plugin::OfferToDevBench();
				Crossfire::OfferToDevBench();
				Crossfire::FindTdm();
				Plugin::FindTrueHud();
				Plugin::RegisterArcBar();  // Reticle Arcs takes add-on bars now or never
				break;
			case SKSE::MessagingInterface::kDataLoaded:
				OnDataLoaded();
				break;
			case SKSE::MessagingInterface::kPreLoadGame:
			case SKSE::MessagingInterface::kPostLoadGame:
			case SKSE::MessagingInterface::kNewGame:
				Crossfire::Reset();  // every projectile and caster handle belongs to the world going away
				// each pass runs once after a load (the bars take their place), then sleeps until something happens
				Crossfire::Wake();
				Plugin::WakeMeters();
				if (a_msg->type == SKSE::MessagingInterface::kPostLoadGame) {
					break;
				}
				// every meter belongs to the world going away; hand lights go back as they were found
				Plugin::ReleaseAll();
				Plugin::ForgetTrueHud();
				::FrameCost::Reset();  // each pass's worst time, and the whole frame's, starts again with each game
				break;
			default:
				break;
			}
		});
	});
	return true;
}
