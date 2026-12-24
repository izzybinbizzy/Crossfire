// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The light a clash's design casts: one real light in the spell's color, hung on the design's mesh where the two met, flaring
// and then fading with it, so the ground and the design's smoke, stones and blood are lit as they are thrown (scene-lit
// parts show nothing at night without a light).
// The light is made, registered and (with Community Shaders) written the one way (LightWords.h, after ReLight by Truman).
// Main thread only.

#include "ClashShared.h"
#include "Kept.h"
#include "LightCurve.h"
#include "LightWords.h"
#include "SceneTakeOff.h"

namespace Crossfire
{
	namespace
	{
		constexpr float       kReach = 320.0f;            // units, at 100 % and a burst scale of 1
		constexpr float       kFade = 2.2f;               // its peak brightness at 100 %
		constexpr float       kLife = LightCurve::kLife;  // seconds: gone well before the design's 2 s
		constexpr std::size_t kMostLights = 24;           // all of ours at once
		constexpr std::size_t kMostGlows = 16;            // of them afterglows: the rest kept for clashes

		struct Lit
		{
			RE::NiPointer<RE::NiNode>             root;
			RE::NiPointer<RE::NiPointLight>       light;
			RE::NiPointer<RE::BSLight>            bs;
			RE::NiPointer<RE::NiInterpController> dimmer;  // the game's dimmer moves its fade; none on VR before Address Library 0.295.0
			float                                 peak{ 0.0f };
			float                                 age{ 0.0f };
			bool                                  placed{ false };  // its design has been in the world (has had a parent)
			float                                 life{ kLife };
			bool                                  glow{ false };   // an afterglow: it starts at its peak and only fades
			const RE::NiAVObject*                 top{ nullptr };  // an afterglow: the top of its node's tree when hung, only compared
		};
		auto&                    gLit = Kept::Make<std::vector<Lit>>();
		std::atomic<std::size_t> gLitCount{ 0 };  // gLit's size, for DevBench's thread

		using LightWords::Scene;

		// the game's own dimmer on a light: its fade moved along the keys by the engine, so nothing of ours writes it each frame (the
		// plugin framework 7a). The calls as CommonLib-NG names them (pull request #477 by ItzIvy05, MIT; our pinned CommonLib has not
		// got them), the controller set up as Ivy's Baked Goods and Soul Gem Hub set theirs up. On VR the ids are in the Address
		// Library only from 0.295.0 (Creatures' DimmerReady): with an older one our own fade runs, as a missing id stops the game
		namespace Dimmer
		{
			[[nodiscard]] bool Ready()
			{
#ifdef ENABLE_SKYRIM_VR
				static const bool ready = [] {
					const bool ok = REL::IDDB::get().IsVRAddressLibraryAtLeastVersion("0.295.0");
					if (!ok) {
						SKSE::log::warn("VR Address Library older than 0.295.0: clash lights fade by Crossfire's own code until it is updated");
					}
					return ok;
				}();
				return ready;
#else
				return true;
#endif
			}

			template <class T>
			[[nodiscard]] T* Made(REL::RelocationID a_id)
			{
				using func_t = T*();
				REL::Relocation<func_t> func{ a_id };
				return func();
			}

			// the keys written into the dimmer's own data, and its clock started again
			void Play(RE::NiInterpController* a_dimmer, const LightCurve::Keys& a_keys)
			{
				auto* interpolator = a_dimmer ? netimmerse_cast<RE::NiFloatInterpolator*>(a_dimmer->GetInterpolator(0)) : nullptr;
				auto* data = interpolator ? interpolator->floatData.get() : nullptr;
				auto* keys = data ? data->keys : nullptr;
				if (!keys || data->numKeys < LightCurve::kKeys) {
					return;
				}
				// each key by the engine's own stride (the data's key size): its linear keys are walked as the game walks them
				// a key size the data does not name (0) is a plain key's (time and value), the size of the linear keys ReplaceAnim was given
				const auto stride = data->keySize ? data->keySize : static_cast<std::uint8_t>(sizeof(RE::NiFloatKey));
				for (std::uint32_t i = 0; i < LightCurve::kKeys; ++i) {
					auto* key = keys->GetKeyAt(i, stride);
					key->SetTime(a_keys[i].time);
					key->SetValue(a_keys[i].value);
				}
				a_dimmer->hiKeyTime = a_keys.back().time;
				a_dimmer->Start(0.0f);
			}

			// a dimmer on a_light that plays a_keys once and holds the last (dark) key; nullptr when the game made none or cannot
			[[nodiscard]] RE::NiPointer<RE::NiInterpController> Hang(RE::NiLight* a_light, const LightCurve::Keys& a_keys)
			{
				if (!a_light || !Ready()) {
					return nullptr;
				}
				RE::NiPointer<RE::NiInterpController>  dimmer(Made<RE::NiInterpController>(RELOCATION_ID(72049, 73695)));
				RE::NiPointer<RE::NiFloatInterpolator> interpolator(Made<RE::NiFloatInterpolator>(RELOCATION_ID(71088, 72686)));
				RE::NiPointer<RE::NiFloatData>         data(Made<RE::NiFloatData>(RELOCATION_ID(71069, 72667)));
				if (!dimmer || !interpolator || !data) {
					return nullptr;
				}
				using keys_t = RE::NiFloatKey*(std::uint32_t);
				using replace_t = void(RE::NiFloatData*, RE::NiFloatKey*, std::uint32_t, RE::NiFloatData::KeyType);
				REL::Relocation<keys_t>    newKeys{ RELOCATION_ID(72540, 74222) };
				REL::Relocation<replace_t> replaceAnim{ RELOCATION_ID(71071, 72669) };
				// no keys from the game: no dimmer, so the light fades by our own look (UpdateLights) as on an older VR library
				auto* keys = newKeys(LightCurve::kKeys);
				if (!keys) {
					return nullptr;
				}
				replaceAnim(data.get(), keys, LightCurve::kKeys, RE::NiFloatData::KeyType::kLink);
				interpolator->floatData = data;
				dimmer->SetInterpolator(interpolator.get(), 0);
				using Flag = RE::NiTimeController::Flag;
				dimmer->flags.reset(Flag::kCycleType_Mask);
				dimmer->flags.set(Flag::kCycleType_Clamp, Flag::kAnimType_AppInit, Flag::kComputeScaledTime);
				dimmer->frequency = 1.0f;
				dimmer->phase = 0.0f;
				dimmer->loKeyTime = 0.0f;
				dimmer->SetTarget(a_light);
				Play(dimmer.get(), a_keys);
				return dimmer;
			}
		}

		void LetGo(Lit& a_lit, RE::ShadowSceneNode* a_scene)
		{
			if (a_lit.dimmer) {
				a_lit.dimmer->Stop();
			}
			// by its NiLight: a light Open Shaders' Promote made a shadow caster leaves no caster behind
			SceneTakeOff::TakeOff(a_scene, a_lit.bs);
			if (a_lit.light && a_lit.light->parent) {
				a_lit.light->parent->DetachChild(a_lit.light.get());
			}
		}

		// a light to hang on a node
		struct Ask
		{
			Core::Rgb    color;
			float        reach{ 0.0f };      // units
			float        peak{ 0.0f };       // at its brightest
			float        nodeScale{ 1.0f };  // the node's own scale, undone
			float        life{ 0.0f };       // seconds
			bool         glow{ false };      // an afterglow, else a clash's flash
			RE::NiPoint3 at{};               // where on the node, in its own units
		};

		// a color at full strength: its brightest channel 1
		[[nodiscard]] RE::NiColor Full(Core::Rgb a_c)
		{
			const float top = static_cast<float>((std::max)({ a_c.r, a_c.g, a_c.b }));
			return top > 0.0f ? RE::NiColor{ a_c.r / top, a_c.g / top, a_c.b / top } : RE::NiColor{ 1.0f, 1.0f, 1.0f };
		}

		// an afterglow on a node that already has one: that one starts again, so there is one per hand and per target. False: it has none
		bool Renew(RE::NiNode* a_root, const Ask& a_ask)
		{
			const auto color = Full(a_ask.color);
			// renewed in place only while the node still hangs in the tree it was hung in (UpdateLights ends a light whose tree changed)
			const auto* tree = TopOf(a_root);
			const auto  same = std::ranges::find_if(gLit, [a_root, tree](const Lit& a_lit) { return a_lit.glow && a_lit.root.get() == a_root && a_lit.top == tree; });
			if (same == gLit.end() || !same->light) {
				return false;
			}
			// a renewal not shown yet (age still 0: no fade update since) keeps its peak, so two in one frame keep the brighter
			same->peak = std::max({ a_ask.peak, same->light->GetLightRuntimeData().fade, same->age == 0.0f ? same->peak : 0.0f });
			same->age = 0.0f;
			same->life = a_ask.life;
			auto&       was = same->light->GetLightRuntimeData();
			const float reach = std::max(a_ask.reach, was.radius.x);  // the hotter of the two casts
			was.diffuse = color;
			was.radius = { reach, reach, LightWords::kSize };
			same->light->SetLightAttenuation(reach);
			if (LightWords::LightLimitFix()) {
				LightWords::Write(same->light.get(), same->peak, was.radius.x);
			} else {
				was.ambient = { color.red * 0.1f, color.green * 0.1f, color.blue * 0.1f };
			}
			Dimmer::Play(same->dimmer.get(), LightCurve::GlowKeys(same->peak, a_ask.life));
			return true;
		}

		// one light hung on a node. True when a light was hung or renewed
		bool Hang(RE::NiNode* a_root, const Ask& a_ask)
		{
			auto* scene = Scene();
			if (!a_root || !scene || !(a_ask.peak > 0.0f) || !(a_ask.life > 0.0f)) {
				return false;
			}
			// the clash pass fades it (UpdateLights), and sleeps on otherwise
			Wake();
			if (a_ask.glow) {
				if (Renew(a_root, a_ask)) {
					return true;
				}
				if (std::ranges::count_if(gLit, [](const Lit& a_lit) { return a_lit.glow; }) >= static_cast<std::ptrdiff_t>(kMostGlows)) {
					return false;
				}
			}
			const auto color = Full(a_ask.color);
			if (gLit.size() >= kMostLights) {
				return false;
			}
			gLit.reserve(kMostLights);  // before the light goes into the scene: the push_back below then cannot fail and leave it unowned
			auto* light = LightWords::Clone();
			if (!light) {
				return false;
			}
			light->name = LightWords::kClash;
			auto& data = light->GetLightRuntimeData();
			data.diffuse = color;
			data.fade = 0.0f;
			data.radius = { a_ask.reach, a_ask.reach, LightWords::kSize };
			light->SetLightAttenuation(a_ask.reach);
			if (LightWords::LightLimitFix()) {
				LightWords::Write(light, a_ask.peak, a_ask.reach);
			} else {
				data.ambient = { color.red * 0.1f, color.green * 0.1f, color.blue * 0.1f };  // RE::Light's rule: a tenth of the diffuse
			}
			// the node (a design's mesh, a hand, a body) may be scaled and the light hangs inside it: its own scale undoes that
			light->local.translate = a_ask.at;
			light->local.scale = 1.0f / a_ask.nodeScale;
			a_root->AttachChild(light, true);
			RE::NiUpdateData update{};
			light->Update(update);
			auto* bs = LightWords::Register(light, !a_ask.glow);
			if (!bs) {
				a_root->DetachChild(light);
				return false;
			}
			if (a_ask.glow) {
				light->GetLightRuntimeData().fade = a_ask.peak;
			}
			auto dimmer = Dimmer::Hang(light, a_ask.glow ? LightCurve::GlowKeys(a_ask.peak, a_ask.life) : LightCurve::FlashKeys(a_ask.peak));
			gLit.push_back({ RE::NiPointer<RE::NiNode>(a_root), RE::NiPointer<RE::NiPointLight>(light), RE::NiPointer<RE::BSLight>(bs), std::move(dimmer),
				a_ask.peak, 0.0f,
				a_root->parent != nullptr, a_ask.life, a_ask.glow, a_ask.glow ? TopOf(a_root) : nullptr });
			gLitCount = gLit.size();
			return true;
		}
	}

	void LightDesign(RE::NiAVObject* a_root, Core::Rgb a_color, float a_scale, float a_percent)
	{
		const float scale = std::isfinite(a_scale) && a_scale > 0.0f ? a_scale : 1.0f;
		Hang(a_root ? a_root->AsNode() : nullptr, { .color = a_color, .reach = kReach * scale, .peak = kFade * a_percent / 100.0f, .nodeScale = scale, .life = kLife });
	}

	bool LightAfterglow(RE::NiNode* a_node, Core::Rgb a_color, float a_reach, float a_fade, float a_seconds, const RE::NiPoint3& a_at)
	{
		const float nodeScale = a_node && std::isfinite(a_node->world.scale) && a_node->world.scale > 0.0f ? a_node->world.scale : 1.0f;
		return Hang(a_node, { .color = a_color, .reach = a_reach, .peak = a_fade, .nodeScale = nodeScale, .life = std::clamp(a_seconds, 0.1f, 10.0f), .glow = true, .at = a_at });
	}

	void UpdateLights(float a_delta)
	{
		if (gLit.empty()) {
			return;
		}
		auto*       scene = Scene();
		const float dt = std::isfinite(a_delta) ? std::clamp(a_delta, 0.0f, 0.25f) : 0.0f;
		std::erase_if(gLit, [&](Lit& a_lit) {
			a_lit.age += dt;
			// an afterglow's node keeps its parent when its actor unloads: the top of its tree tells
			const bool inWorld = a_lit.root && a_lit.root->parent && (!a_lit.top || TopOf(a_lit.root.get()) == a_lit.top);
			a_lit.placed = a_lit.placed || inWorld;
			// done, or its design or actor was taken out of the world before its time (a load, a cell change)
			if (a_lit.age >= a_lit.life || !a_lit.root || !a_lit.light || (a_lit.placed && !inWorld)) {
				LetGo(a_lit, scene);
				return true;
			}
			// the game's dimmer moves its fade: only a light without one (VR before Address Library 0.295.0) is written here
			if (a_lit.dimmer) {
				return false;
			}
			// the fade alone, as the dimmer writes it: the cutoff word stays the one written at the peak (Hang), so on inverse-square
			// lighting the reach shrinks with the fade on both routes
			auto& data = a_lit.light->GetLightRuntimeData();
			data.fade = a_lit.peak * (a_lit.glow ? LightCurve::Glow(a_lit.age, a_lit.life) : LightCurve::Flash(a_lit.age));
			return false;
		});
		gLitCount = gLit.size();
	}

	void ClearLights()
	{
		auto* scene = Scene();
		for (auto& lit : gLit) {
			LetGo(lit, scene);
		}
		gLit.clear();
		gLitCount = 0;
	}

	std::size_t LightsLit() { return gLitCount.load(); }
}
