// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The lights on the player's casting hands grow with the heat. This plugin makes no light of its own unless asked (Hand
// glow): it scales the ones other mods hang there - Illuminated's (through Light Placer) or RELight's - anything that is a
// NiPointLight under a hand's magic node ("NPC L MagicNode [LMag]" and
// "NPC R MagicNode [RMag]", in both the first- and the third-person skeleton). The casting art those mods light
// attaches there.
//
// The scaling is the fading module's, exactly (GlowScaled.h, shared code): each light's fade and radius are multiplied from a remembered
// base value - whatever the light holds that we did not write is its new base - so running twice in a frame never
// compounds, and another plugin scaling the same light the same way (Illuminated's Brightness, the fading module in
// Illuminated or RELight - Spell Lighting NG) is noticed and held
// instead of driven to white. A light no longer under a hand is put back as it was found, unless someone else has
// written it since. Only fade and radius are touched (the game rewrites a light's lod dimmer every frame) - and, on Community
// Shaders' inverse-square lighting, where the reach comes from the fade and the cutoff and never the radius, the cutoff too,
// moved as Illuminated moves it (HandFactor::ReachCutoffFactor), so the reach grows with Heat there as on ENB and Vanilla.
//
// Hand glow: on a hand with a spell in it, weapons drawn, Warm or hotter, and no other light under it, a light of this
// plugin's own (made and registered the ReLight way - one master light cloned for every use - after ReLight by Truman,
// github.com/TrumanGIT/ReLight, GPL-3.0-or-later), in the spell's own color - the one every effect of ours gives it
// (Crossfire::LookOfSpell), so the glow, the afterglow after it and the sparks agree. It stands down the
// moment another mod lights that hand.
// Illuminated's and RELight's own hand lights take the factor from those mods themselves where they export
// SetHandLightFactor / OwnsHandLight: the factor is handed on only when it changes, and a light either mod owns is never
// scaled here, so nothing of ours runs for it each frame. Without the exports every hand light is scaled as above.
// Everything here runs on the main thread, from the meters' pass (Meters.cpp), and not at all while the hands are cold.

#ifndef WIN32_LEAN_AND_MEAN
#	define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#	define NOMINMAX
#endif
#include "ClashShared.h"
#include "Kept.h"
#include "HandFactor.h"
#include "LightWords.h"
#include "Plugin.h"
#include "SceneTakeOff.h"

#include <Windows.h>

namespace Plugin
{
	namespace
	{
		constexpr const char*   kNodes[2]{ "NPC L MagicNode [LMag]", "NPC R MagicNode [RMag]" };
		constexpr std::uint32_t kKeepFrames = 2;  // a light not met in this pass or the last is put back (which pass, not how long)
		constexpr float         kOwnReach = 160.0f, kOwnFade = 0.9f;

		struct Seen
		{
			RE::NiPointer<RE::NiPointLight> light;
			Glow::Scaled                    fade, radius, cutoff;  // cutoff: inverse-square lights only
			std::uint32_t                   frame{ 0 };
			bool                            owned{ false };     // Illuminated or RELight writes it and takes the factor itself
			bool                            noCutoff{ false };  // its cutoff word was 1, none of its own: scaled from 0.05, given 1 back
		};

		// Illuminated's and RELight's exports, looked up once at data load (FindHandLightOwners)
		using SetFactorFn = bool (*)(std::uint32_t, float) noexcept;
		using OwnsFn = bool (*)(const void*) noexcept;
		struct Owner
		{
			const char*        name{ nullptr };
			SetFactorFn        setFactor{ nullptr };
			OwnsFn             owns{ nullptr };
			HandFactor::Handed handed[2];
		};
		std::array<Owner, 2> gOwners{};
		std::size_t          gOwnerCount{ 0 };

		struct Own
		{
			RE::NiPointer<RE::NiPointLight> light;
			RE::NiPointer<RE::BSLight>      registered;
			RE::NiNode*                     node{ nullptr };  // compared only, never followed
			// what was last written to it: written again only on a change
			std::uint32_t color{ 0xFFFFFFFFu };  // 0x00RRGGBB; a new light's matches no color
			float         factor{ -1.0f };
		};

		std::uint32_t gFrame = 1;
		auto&         gLights = Kept::Make<std::unordered_map<RE::NiPointLight*, Seen>>();
		auto&         gOwn = Kept::Make<std::array<Own, 2>>();
		using Clock = std::chrono::steady_clock;
		Clock::time_point        gLitAt[2]{};                                // when another mod's light last shone on each hand
		Clock::time_point        gRefusedAt[2]{};                            // when the scene last refused our light there
		constexpr auto           kDarkFor = std::chrono::milliseconds(500);  // a light that flickers is still a light on the hand
		constexpr auto           kRefusedFor = std::chrono::seconds(2);
		std::atomic<std::size_t> gScaled{ 0 }, gFrozen{ 0 }, gOwnCount{ 0 }, gOwned{ 0 };
		std::atomic<float>       gFactor[2]{ 1.0f, 1.0f };

		using LightWords::Scene;

		// x and y are a light's reach, z its size
		void SetReach(RE::NiLight::LIGHT_RUNTIME_DATA& a_data, float a_reach)
		{
			a_data.radius.x = a_reach;
			a_data.radius.y = a_reach;
		}

		void Restore(Seen& a_seen)
		{
			if (!a_seen.light) {
				return;
			}
			auto& data = a_seen.light->GetLightRuntimeData();
			data.fade = a_seen.fade.Restore(data.fade);
			if (a_seen.radius.Written()) {
				SetReach(data, a_seen.radius.Restore(data.radius.x));
			}
			if (a_seen.cutoff.Written() && LightWords::InverseSquare(a_seen.light.get())) {
				const float now = LightWords::Cutoff(a_seen.light.get());
				// a light with no cutoff of its own gets exactly 1 back, while the word is still ours; any other base as it was
				if (a_seen.noCutoff && now == a_seen.cutoff.written) {
					LightWords::ClearCutoff(a_seen.light.get());
				} else if (now == a_seen.cutoff.written) {
					// the word still ours: the light's own cutoff back exactly (a 0.005 of another mod's is not clamped); another writer's
					// cutoff since ours is theirs and is left as they wrote it
					LightWords::RestoreCutoff(a_seen.light.get(), a_seen.cutoff.Restore(now));
				}
			}
		}

		// no call at all without the exports; with them, only for a light not claimed yet
		bool OwnedByOther(const RE::NiPointLight* a_light)
		{
			for (std::size_t i = 0; i < gOwnerCount; ++i) {
				if (gOwners[i].owns(a_light)) {
					return true;
				}
			}
			return false;
		}

		// the factor of a hand handed to each mod that takes it, only when it changed; a mod that refuses it owns nothing from then on
		void HandOn(std::size_t a_hand, float a_factor)
		{
			for (std::size_t i = 0; i < gOwnerCount;) {
				auto& owner = gOwners[i];
				if (!owner.handed[a_hand].Changed(a_factor) || owner.setFactor(static_cast<std::uint32_t>(a_hand), owner.handed[a_hand].sent)) {
					++i;
					continue;
				}
				SKSE::log::warn("{} refused the hand-light factor; its hand lights are scaled here from now on", owner.name);
				owner = gOwners[--gOwnerCount];
				gOwners[gOwnerCount] = {};
				// every light taken as owned is met again, and asked again of those left
				std::erase_if(gLights, [](const auto& a_entry) { return a_entry.second.owned; });
			}
		}

		bool gLeftAlone = false;  // set once at post-load: a mod that fades the hand lights and takes no factor

		void Scale(RE::NiPointLight* a_light, float a_factor)
		{
			// nothing to scale (Light growth off, or the factor back at 1): a light we wrote is given back and forgotten, one we never
			// wrote is not remembered at all - so a hand that only carries another mod's light keeps nothing of ours awake
			if (a_factor == 1.0f) {
				if (const auto known = gLights.find(a_light); known != gLights.end()) {
					Restore(known->second);
					gLights.erase(known);
				}
				return;
			}
			auto [it, added] = gLights.try_emplace(a_light);
			auto& seen = it->second;
			if (added) {
				seen.light.reset(a_light);
			}
			// asked again until owned: a mod may claim its light a frame after hanging it, and a light scaled here AND by its owner
			// would take the factor twice
			if (!seen.owned && OwnedByOther(a_light)) {
				Restore(seen);
				seen.fade = {};
				seen.radius = {};
				seen.cutoff = {};
				seen.noCutoff = false;
				seen.owned = true;
			}
			seen.frame = gFrame;
			if (seen.owned) {
				return;  // its owner takes the factor itself
			}
			auto& data = a_light->GetLightRuntimeData();
			data.fade = seen.fade.Apply(data.fade, a_factor);
			SetReach(data, seen.radius.Apply(data.radius.x, a_factor));
			// inverse square: the cutoff moved from its own base so the light reaches a_factor times as far at a_factor times the fade
			if (const float raw = LightWords::InverseSquare(a_light) ? LightWords::Cutoff(a_light) : 0.0f; raw > 0.0f && std::isfinite(raw)) {
				// a word that is not our own write is a new base: 1 there means none of its own, drawn at 0.05
				if (!seen.cutoff.Written() || raw != seen.cutoff.written) {
					seen.noCutoff = raw == LightWords::kNoCutoff;
				}
				const float before = seen.noCutoff && raw == LightWords::kNoCutoff ? LightWords::kNoCutoffDrawn : raw;
				const float factor = HandFactor::ReachCutoffFactor(a_factor, (std::max)(a_factor, 0.05f), seen.fade.base, seen.cutoff.BaseFor(before), data.radius.z);
				// another mod's light takes the scaled cutoff exactly, below 0.01 or above 0.99 too (a light's own 0.01 scaled for a bigger
				// reach goes below 0.01); a value that is no cutoff is refused, and 1 or more (1 means none of its own) is held at 0.99; our own
				// lights keep the 0.01 to 0.99 of LightWords::Write
				const float want = seen.cutoff.Apply(before, factor);
				LightWords::RestoreCutoff(a_light, std::isfinite(want) && want > 0.0f ? (want < 1.0f ? want : 0.99f) : before);
				seen.cutoff.written = LightWords::Cutoff(a_light);  // as written: our own write, never read back as another's
			}
		}

		// ---- our own light (Hand glow)
		void DropOwn(Own& a_own)
		{
			// by its NiLight: a light Open Shaders' Promote made a shadow caster leaves no caster behind
			if (a_own.registered) {
				SceneTakeOff::TakeOff(Scene(), a_own.registered);
			}
			if (a_own.light && a_own.light->parent) {
				a_own.light->parent->DetachChild(a_own.light.get());
			}
			a_own = {};
		}

		// a light that can be seen: not hidden by its own mod, not dark, not a marker of a unit or less
		[[nodiscard]] bool Shines(RE::NiPointLight* a_light)
		{
			const auto& data = a_light->GetLightRuntimeData();
			return !a_light->GetAppCulled() && data.fade > 0.01f && data.radius.x > 1.0f;
		}

		// false when the scene refused the light
		bool KeepOwn(Own& a_own, const HandSpot& a_spot, Crossfire::Core::Rgb a_color, float a_factor)
		{
			auto* const node = a_spot.node;
			if (!node) {
				DropOwn(a_own);
				return true;
			}
			if (!a_own.light || a_own.node != node || a_own.light->parent != node) {
				DropOwn(a_own);
				auto*                           scene = Scene();
				RE::NiPointer<RE::NiPointLight> light(LightWords::Clone());
				if (!scene || !light) {
					return false;
				}
				light->name = LightWords::kHandGlow;
				auto& data = light->GetLightRuntimeData();
				data.radius = { kOwnReach, kOwnReach, LightWords::kSize };
				light->SetLightAttenuation(kOwnReach);
				light->local.translate = a_spot.at;
				node->AttachChild(light.get(), true);
				RE::NiUpdateData update{};
				light->Update(update);
				auto* registered = LightWords::Register(light.get(), false);
				if (!registered) {
					node->DetachChild(light.get());
					return false;
				}
				a_own.light = std::move(light);
				a_own.registered.reset(registered);
				a_own.node = node;
			}
			// its brightness and reach follow the stage directly (it is ours alone), written when they change (a new light starts at -1)
			const std::uint32_t color = (static_cast<std::uint32_t>(a_color.r) << 16) | (static_cast<std::uint32_t>(a_color.g) << 8) | a_color.b;
			if (a_own.color == color && a_own.factor == a_factor) {
				return true;
			}
			a_own.color = color;
			a_own.factor = a_factor;
			auto&       data = a_own.light->GetLightRuntimeData();
			const float fade = kOwnFade * a_factor;
			const float reach = kOwnReach * a_factor;
			// the color at full strength (its brightest channel 1), as the clash light hangs its own (ClashLights.cpp Hang)
			const float top = static_cast<float>((std::max)({ a_color.r, a_color.g, a_color.b }));
			data.diffuse = top > 0.0f ? RE::NiColor{ a_color.r / top, a_color.g / top, a_color.b / top } : RE::NiColor{ 1.0f, 1.0f, 1.0f };
			data.fade = fade;
			SetReach(data, reach);
			// the falloff goes with the reach, as on the clash light: without it the glow grew on paper and lit no further
			a_own.light->SetLightAttenuation(reach);
			if (LightWords::LightLimitFix()) {
				LightWords::Write(a_own.light.get(), fade, reach);
			}
			return true;
		}

		// a hand's magic node in one skeleton (a_view 0 first person, 1 third), searched by name only when that skeleton is
		// another, its node left it, or SKSE says the player's 3D was rebuilt (PlayerNodesChanged): a name search walks the whole skeleton
		struct FoundNode
		{
			RE::NiAVObject*           root{ nullptr };
			RE::NiPointer<RE::NiNode> node;
			std::uint32_t             rebuilt{ 0 };
			// the player's casts when the last search ran: a node not found (a skeleton still being built) is searched again at the next one
			std::uint32_t asked{ 0 };
		};
		auto&                      gFound = Kept::Make<std::array<FoundNode, 4>>();  // per hand and skeleton; let go in ReleaseHands
		std::atomic<std::uint32_t> gRebuilt{ 1 };

		RE::NiNode* MagicNodeOf(RE::PlayerCharacter* a_player, std::size_t a_hand, std::size_t a_view)
		{
			static const RE::BSFixedString kNames[2]{ kNodes[0], kNodes[1] };
			auto*                          root = a_player->Get3D(a_view == 0);
			auto&                          f = gFound[a_hand * 2 + a_view];
			const auto                     rebuilt = gRebuilt.load(std::memory_order_relaxed);
			const bool                     stillMissing = root && !f.node && f.asked != PlayerCastsNow();
			if (f.root != root || f.rebuilt != rebuilt || (f.node && !f.node->parent) || stillMissing) {
				auto* obj = root ? root->GetObjectByName(kNames[a_hand]) : nullptr;
				f.root = root;
				f.node.reset(obj ? obj->AsNode() : nullptr);
				f.rebuilt = rebuilt;
				f.asked = PlayerCastsNow();
			}
			return f.node.get();
		}

		// the hand's magic nodes in both skeletons, and the caster's own (the one in view)
		std::array<RE::NiNode*, 3> NodesOf(RE::PlayerCharacter* a_player, std::size_t a_hand)
		{
			std::array<RE::NiNode*, 3> nodes{};
			if (auto* caster = a_player->GetActorRuntimeData().magicCasters[a_hand]) {
				nodes[0] = caster->magicNode;
			}
			for (std::size_t v = 0; v < 2; ++v) {
				auto* node = MagicNodeOf(a_player, a_hand, v);
				if (node && node != nodes[0] && node != nodes[1]) {
					nodes[v + 1] = node;
				}
			}
			return nodes;
		}

	}

	// in BOTH views on the third-person body: the caster's own node is the first-person one in first person, and a light under the
	// first-person skeleton lights nothing in the world on ENB / Vanilla (measured). Hidden with that body in first person, the light
	// still shines
	HandSpot HandLightSpot(RE::PlayerCharacter* a_player, std::size_t a_hand)
	{
		const auto* magic = a_player && a_hand < 2 ? MagicNodeOf(a_player, a_hand, 1) : nullptr;
		if (!magic || !magic->parent) {
			return {};
		}
		return { magic->parent, magic->local.translate };
	}

	void PlayerNodesChanged() noexcept { gRebuilt.fetch_add(1, std::memory_order_relaxed); }

	namespace
	{
		// every light we scaled back as we found it, and our own taken down
		void PutAllBack()
		{
			for (auto& [light, seen] : gLights) {
				Restore(seen);
			}
			gLights.clear();
			DropOwn(gOwn[0]);
			DropOwn(gOwn[1]);
			HandOn(0, 1.0f);
			HandOn(1, 1.0f);
			gScaled = 0;
			gFrozen = 0;
			gOwnCount = 0;
			gOwned = 0;
			gFactor[0] = 1.0f;
			gFactor[1] = 1.0f;
		}
	}

	namespace
	{
		// one hand: every other mod's light on it scaled by the factor, and our own there where nothing else lights it
		void LightHand(RE::PlayerCharacter* player, std::size_t hand, float factor, Heat::Stage a_stage, bool drawn, const Settings& a_s)
		{
			const auto nodes = NodesOf(player, hand);
			const auto now = Clock::now();
			for (auto* node : nodes) {
				RE::BSVisit::TraverseScenegraphLights(node, [&](RE::NiPointLight* a_light) {
					// ours (the glow, the cast's afterglow) neither count as another mod's light nor are scaled
					if (a_light && a_light->name != LightWords::kHandGlow && a_light->name != LightWords::kClash) {
						if (Shines(a_light)) {
							gLitAt[hand] = now;
						}
						if (!gLeftAlone) {
							Scale(a_light, factor);
						}
					}
					return RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			// our own light: only where nothing else lights the hand
			const auto* item = player->GetEquippedObject(hand == 0);
			const auto* spell = item ? item->As<RE::MagicItem>() : nullptr;
			const bool  lit = now - gLitAt[hand] <= kDarkFor;
			// a scene that refused it is asked again after a rest, not with a new light every frame
			const bool rests = now - gRefusedAt[hand] <= kRefusedFor;
			const bool want = a_s.handGlow && drawn && spell && !lit && !rests && a_stage >= Heat::Stage::kWarm;
			const auto color = want ? Crossfire::LookOfSpell(spell).color : Crossfire::Core::Rgb{ 255, 235, 204 };
			if (!KeepOwn(gOwn[hand], want ? HandLightSpot(player, hand) : HandSpot{}, color,
					Heat::LightFactor(std::max(a_s.lightPerStage, 0.15f), a_stage) * HandLightFactor(hand))) {
				gRefusedAt[hand] = now;
			}
		}

		// lights that left the hands go back as they were
		void LetGoOfLeft()
		{
			std::size_t frozen = 0, owned = 0;
			for (auto it = gLights.begin(); it != gLights.end();) {
				if (gFrame - it->second.frame > kKeepFrames) {
					Restore(it->second);
					it = gLights.erase(it);
				} else {
					frozen += it->second.fade.frozen ? 1 : 0;
					owned += it->second.owned ? 1 : 0;
					++it;
				}
			}
			gScaled = gLights.size() - owned;
			gOwned = owned;
			gFrozen = frozen;
			gOwnCount = (gOwn[0].light ? 1u : 0u) + (gOwn[1].light ? 1u : 0u);
		}
	}

	void UpdateHands(Heat::Stage a_left, Heat::Stage a_right, const Settings& a_s)
	{
		auto* player = RE::PlayerCharacter::GetSingleton();
		if (!player) {
			return;
		}
		const Heat::Stage stages[2]{ a_left, a_right };
		// the burnout's sputter dips the light with its spell (Surge.cpp; 1 otherwise)
		const float factors[2]{ (a_s.lightGrowth ? Heat::LightFactor(a_s.lightPerStage, a_left) : 1.0f) * HandLightFactor(0),
			(a_s.lightGrowth ? Heat::LightFactor(a_s.lightPerStage, a_right) : 1.0f) * HandLightFactor(1) };
		// cold, with nothing dipped: no light to scale and no glow of our own wanted, so the hands are not walked at all
		// ... nor with the glow switched off, whatever the stage
		const bool glows = a_s.handGlow && (a_left >= Heat::Stage::kWarm || a_right >= Heat::Stage::kWarm);
		if (factors[0] == 1.0f && factors[1] == 1.0f && !glows) {
			if (!gLights.empty() || gOwn[0].light || gOwn[1].light) {
				PutAllBack();
			}
			// the published factors go back to neutral too, also when no light was there to put back
			gFactor[0] = 1.0f;
			gFactor[1] = 1.0f;
			HandOn(0, 1.0f);
			HandOn(1, 1.0f);
			return;
		}
		++gFrame;
		const bool drawn = player->AsActorState()->IsWeaponDrawn();
		for (std::size_t hand = 0; hand < 2; ++hand) {
			const float factor = factors[hand];
			gFactor[hand] = factor;
			HandOn(hand, factor);
			LightHand(player, hand, factor, stages[hand], drawn, a_s);
		}
		LetGoOfLeft();
	}

	bool HandsAtRest() { return gLights.empty() && !gOwn[0].light && !gOwn[1].light; }

	// nothing on the hands needs a frame of ours: every light there is Illuminated's or RELight's, which take the factor
	// themselves, and no glow of ours hangs (it follows the hand's spell and the draw, looked at each frame it runs)
	bool HandsQuiet() { return !gOwn[0].light && !gOwn[1].light && gScaled.load(std::memory_order_relaxed) == 0; }

	void FindHandLightOwners()
	{
		struct HandLightMod
		{
			const wchar_t* dll;
			const char*    name;
		};
		static constexpr HandLightMod kMods[]{ { L"Illuminated.dll", "Illuminated" }, { L"RELightSpellLightingNG.dll", "RELight" } };
		gOwnerCount = 0;
		gLeftAlone = false;
		for (const auto& [dll, name] : kMods) {
			const auto module = ::GetModuleHandleW(dll);
			if (!module) {
				continue;
			}
			const auto setFactor = reinterpret_cast<SetFactorFn>(::GetProcAddress(module, "SetHandLightFactor"));
			const auto owns = reinterpret_cast<OwnsFn>(::GetProcAddress(module, "OwnsHandLight"));
			if (!setFactor || !owns) {
				// it writes the fade of every light under a hand itself: a second scaler on the same light has the two reading each other's
				// writes, and the light goes wrong for a second or more each time they meet
				gLeftAlone = true;
				SKSE::log::warn("{} is loaded in a version from before Crossfire: the hand lights do not grow with the Heat beside it. A newer version of it brings that back", name);
				continue;
			}
			gOwners[gOwnerCount++] = { name, setFactor, owns, {} };
			SKSE::log::info("{} takes the hand-light factor: its own hand lights are scaled by it, only on a change", name);
		}
	}

	void RenewHandGlow()
	{
		DropOwn(gOwn[0]);
		DropOwn(gOwn[1]);
		gOwnCount = 0;
	}

	void ReleaseHands()
	{
		PutAllBack();
		gFound = {};
	}

	HandsView HandsNow()
	{
		return { gScaled.load(), gFrozen.load(), gOwnCount.load(), { gFactor[0].load(), gFactor[1].load() }, gOwned.load() };
	}
}
