// Crossfire - SKSE plugin: the clashes and spell struggles
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// What a projectile is to Crossfire, worked out once for each combination of projectile record, spell, effect, ammo
// and enchantment, and remembered.
//
// Only hostile projectiles clash: an arrow, a bolt, or a spell with a hostile or detrimental effect. A spell that
// harms nobody (Magelight, a mod's invisible scripted marker) is never touched, so nothing that relies on its
// projectile arriving can break. Anything named in [Exclude] is never touched either.
//
// The element comes from the effect's keywords (the [Elements] lists), then its resist value, then "a shout's cone
// with no element is Force"; an arrow is Physical unless its enchantment has an element (Core::Classify).

#include "ClashShared.h"
#include "Plugin.h"
#include "Po3Tweaks.h"

#include <algorithm>
#include <initializer_list>
#include <string>

namespace Crossfire
{
	namespace
	{
		struct Key
		{
			const void* base;
			const void* spell;
			const void* effect;
			const void* ammo;
			const void* weapon;  // the bow or crossbow: [Exclude] can name one, so two bows sharing an arrow may differ
			const void* enchantment;
			bool        operator==(const Key&) const = default;
		};

		struct KeyHash
		{
			[[nodiscard]] std::size_t operator()(const Key& a_key) const noexcept
			{
				std::size_t h = 0;
				for (const void* p : { a_key.base, a_key.spell, a_key.effect, a_key.ammo, a_key.weapon, a_key.enchantment }) {
					h ^= std::hash<const void*>{}(p) + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
				}
				return h;
			}
		};

		std::unordered_map<Key, Info, KeyHash> gCache;
		// a record made in play was deleted since: its address and its id may be given to another, so what is kept by them is worked out anew
		std::atomic<bool> gFormGone{ false }, gSpellGone{ false };
		// each spell's look for the effects of ours that are no clash (hand effects, afterglows), kept with the cache above
		std::unordered_map<RE::FormID, SpellLook> gSpellLooks;

		[[nodiscard]] std::string_view ResistName(RE::ActorValue a_av) noexcept
		{
			switch (a_av) {
			case RE::ActorValue::kResistFire:
				return "ResistFire";
			case RE::ActorValue::kResistFrost:
				return "ResistFrost";
			case RE::ActorValue::kResistShock:
				return "ResistShock";
			case RE::ActorValue::kPoisonResist:
				return "PoisonResist";
			default:
				return {};
			}
		}

		// the effect's keywords' editor IDs (the game keeps every keyword's), at most 32
		struct Tags
		{
			std::array<std::string_view, 32> names{};
			std::size_t                      count{ 0 };

			explicit Tags(const RE::EffectSetting* a_effect)
			{
				for (std::uint32_t i = 0; a_effect && a_effect->keywords && i < a_effect->numKeywords && count < names.size(); ++i) {
					if (const auto* kw = a_effect->keywords[i]) {
						if (const char* id = kw->GetFormEditorID(); id && *id) {
							names[count++] = id;
						}
					}
				}
			}
			[[nodiscard]] std::span<const std::string_view> Span() const { return { names.data(), count }; }
		};

		[[nodiscard]] Core::Element ElementOf(const RE::EffectSetting* a_effect, bool a_voice, bool a_cone)
		{
			const Tags             tags(a_effect);
			const std::string_view resist = a_effect ? ResistName(a_effect->data.resistVariable) : std::string_view();
			const Core::MagicFacts facts{ tags.Span(), resist, a_voice, a_cone };
			return Core::Classify(facts, Live().keywords);
		}

		[[nodiscard]] std::optional<Core::Rgb> LightOf(const RE::EffectSetting* a_effect)
		{
			const auto* light = a_effect ? a_effect->data.light : nullptr;
			if (!light) {
				return std::nullopt;
			}
			// a black light lights nothing: the spell has none, and its design's own color stands for it everywhere
			const auto& c = light->data.color;
			return c.red || c.green || c.blue ? std::optional(Core::Rgb{ c.red, c.green, c.blue }) : std::nullopt;
		}

		// a record's editor ID through the shared helper (powerofthree's Tweaks is required: the game keeps few for spells, effects
		// and projectiles); empty when none is kept
		[[nodiscard]] std::string EditorIdOf(const RE::TESForm* a_form) { return Po3Tweaks::EditorID(a_form); }

		// the clash design: from the effect's tags, then words in the effect's, spell's and projectile's names and editor
		// IDs (EditorIdOf) and the projectile's model file, then its element, then its light's hue
		[[nodiscard]] Core::Look LookFor(const RE::EffectSetting* a_effect, const RE::MagicItem* a_spell, const RE::BGSProjectile* a_base,
			const Info& a_info)
		{
			const Tags  tags(a_effect);
			std::string words;
			const auto  add = [&](std::string_view a_text) {
				if (!a_text.empty()) {
					words.append(a_text).push_back(' ');
				}
			};
			const auto text = [](const char* a_text) { return a_text ? std::string_view(a_text) : std::string_view(); };
			if (a_effect) {
				add(text(a_effect->GetFullName()));
				add(EditorIdOf(a_effect));
			}
			if (a_spell) {
				add(text(a_spell->GetFullName()));
				add(EditorIdOf(a_spell));
			}
			if (a_base) {
				add(EditorIdOf(a_base));
				add(Core::FileOf(text(a_base->GetModel())));  // the file only: nearly every spell's folder is "Magic"
			}
			const Core::LookFacts facts{ a_info.element, tags.Span(), words, false, a_info.absorb,
				a_info.resist == RE::ActorValue::kResistMagic, a_info.light };
			return Core::LookOf(facts);
		}

		using Plugin::MainEffect;

		[[nodiscard]] bool Hostile(const RE::MagicItem* a_item, const RE::EffectSetting* a_effect)
		{
			if (a_effect && (a_effect->IsHostile() || a_effect->IsDetrimental())) {
				return true;
			}
			if (a_item) {
				for (const auto* e : a_item->effects) {
					if (e && e->baseEffect && (e->baseEffect->IsHostile() || e->baseEffect->IsDetrimental())) {
						return true;
					}
				}
			}
			return false;
		}

		// the spell's base cost: its override if it has one, otherwise what its effects cost
		[[nodiscard]] float CostOf(const RE::MagicItem* a_item)
		{
			if (!a_item) {
				return 0.0f;
			}
			if (const auto* data = a_item->GetData(); data && (data->flags & 1u) != 0 && data->costOverride > 0) {
				return static_cast<float>(data->costOverride);
			}
			float cost = 0.0f;
			for (const auto* e : a_item->effects) {
				if (e && std::isfinite(e->cost) && e->cost > 0.0f) {
					cost += e->cost;
				}
			}
			return cost;
		}

		[[nodiscard]] Info Work(RE::Projectile* a_projectile, const RE::BGSProjectile* a_base, const Key& a_key)
		{
			Info        info;
			auto&       rd = a_projectile->GetProjectileRuntimeData();
			const auto* spell = static_cast<const RE::MagicItem*>(a_key.spell);
			const auto* effect = static_cast<const RE::EffectSetting*>(a_key.effect);
			const auto* enchantment = static_cast<const RE::EnchantmentItem*>(a_key.enchantment);
			const auto  type = a_projectile->GetFormType();

			if (Excluded(a_base) || Excluded(spell) || Excluded(effect) || Excluded(rd.ammoSource) || Excluded(rd.weaponSource) || Excluded(enchantment)) {
				return info;
			}
			const bool arrow = type == RE::FormType::ProjectileArrow && !spell;
			const bool voice = spell && spell->GetSpellType() == RE::MagicSystem::SpellType::kVoicePower;
			info.cone = type == RE::FormType::ProjectileCone;

			if (arrow) {
				info.eligible = true;
				info.kind = Core::Kind::kArrow;
				info.skill = RE::ActorValue::kArchery;
				info.element = Core::Element::kPhysical;
				info.look = Core::Look::kPhysical;
				if (const auto* enchantEffect = MainEffect(enchantment)) {
					if (const auto e = ElementOf(enchantEffect, false, false); e != Core::Element::kArcane) {
						info.element = e;
					}
				}
				return info;
			}
			if (!spell || !Hostile(spell, effect)) {
				return info;  // not an arrow and harms nobody: never ours to touch
			}
			info.eligible = true;
			info.element = ElementOf(effect, voice, info.cone);
			info.cost = CostOf(spell);
			info.skill = voice ? RE::ActorValue::kNone : spell->GetAssociatedSkill();
			const bool concentration = spell->GetCastingType() == RE::MagicSystem::CastingType::kConcentration;
			info.staff = spell->GetSpellType() == RE::MagicSystem::SpellType::kStaffEnchantment;
			info.scroll = spell->GetSpellType() == RE::MagicSystem::SpellType::kScroll;
			info.absorb = effect && effect->data.archetype == RE::EffectArchetypes::ArchetypeID::kAbsorb;
			info.resist = effect ? effect->data.resistVariable : RE::ActorValue::kNone;
			if (const auto* top = spell->GetCostliestEffectItem(); top && std::isfinite(top->effectItem.magnitude)) {
				info.magnitude = top->effectItem.magnitude;
			}
			info.spell = spell;
			info.light = LightOf(effect);
			info.look = LookFor(effect, spell, a_base, info);
			switch (type) {
			case RE::FormType::ProjectileBeam:
				info.kind = Core::Kind::kBeam;
				info.shape = Core::Shape::kBeam;
				info.immune = true;
				break;
			case RE::FormType::ProjectileBarrier:
				info.kind = Core::Kind::kBarrier;
				info.shape = Core::Shape::kBarrier;
				info.immune = true;
				break;
			case RE::FormType::ProjectileCone:
				info.kind = voice ? Core::Kind::kVoice : Core::Kind::kCone;
				info.immune = true;
				break;
			case RE::FormType::ProjectileFlame:
				info.kind = Core::Kind::kStream;
				if (voice) {
					info.cost = Live().tuning.shoutStrength;  // a breath shout's spray: each particle a share of a shout
				}
				break;
			default:
				info.kind = voice ? Core::Kind::kVoice : Core::Kind::kSpell;
				break;
			}
			info.stream = Core::StreamOf(info.kind, concentration, voice);  // the switches are read live, not cached here
			return info;
		}
	}

	const Info& InfoOf(RE::Projectile* a_projectile, const RE::BGSProjectile* a_base)
	{
		auto&                      rd = a_projectile->GetProjectileRuntimeData();
		const RE::MagicItem*       spell = rd.spell;
		const RE::EffectSetting*   effect = rd.avEffect ? rd.avEffect : MainEffect(spell);
		const RE::EnchantmentItem* enchantment = nullptr;
		if (a_projectile->GetFormType() == RE::FormType::ProjectileArrow) {
			enchantment = static_cast<RE::ArrowProjectile*>(a_projectile)->GetArrowRuntimeData().enchantItem;
		}
		const Key key{ a_base, spell, effect, rd.ammoSource, rd.weaponSource, enchantment };
		if (const auto it = gCache.find(key); it != gCache.end()) {
			return it->second;
		}
		if (gCache.size() > 4096) {
			gCache.clear();  // cannot happen in a real game; a bound all the same
		}
		return gCache.emplace(key, Work(a_projectile, a_base, key)).first->second;
	}

	void ClearInfo()
	{
		gCache.clear();
		gSpellLooks.clear();
	}

	void FormGone(RE::FormID a_form) noexcept
	{
		// a plugin's own records stay for the session; the ones the game makes in play are numbered from FF000000
		if ((a_form >> 24) == 0xFF) {
			gFormGone.store(true, std::memory_order_relaxed);
			gSpellGone.store(true, std::memory_order_relaxed);
		}
	}

	void DropGone()
	{
		if (gFormGone.load(std::memory_order_relaxed) && gFormGone.exchange(false)) {
			gCache.clear();
		}
	}

	bool MayClash(const RE::MagicItem* a_spell)
	{
		const auto* effect = a_spell ? MainEffect(a_spell) : nullptr;
		return effect && !Excluded(a_spell) && !Excluded(effect) && !Excluded(effect->data.projectileBase) && Hostile(a_spell, effect);
	}

	SpellLook LookOfSpell(const RE::MagicItem* a_spell)
	{
		const RE::EffectSetting* effect = a_spell ? MainEffect(a_spell) : nullptr;
		if (!effect) {
			return {};
		}
		if (gSpellGone.load(std::memory_order_relaxed) && gSpellGone.exchange(false)) {
			gSpellLooks.clear();
		}
		if (const auto it = gSpellLooks.find(a_spell->GetFormID()); it != gSpellLooks.end()) {
			return it->second;
		}
		// the same facts InfoOf sorts a projectile by, so a spell in the hand and its bolt in the air look alike
		const bool voice = a_spell->GetSpellType() == RE::MagicSystem::SpellType::kVoicePower;
		Info       info;
		info.element = ElementOf(effect, voice, false);
		info.absorb = effect->data.archetype == RE::EffectArchetypes::ArchetypeID::kAbsorb;
		info.resist = effect->data.resistVariable;
		info.light = LightOf(effect);
		SpellLook sl;
		sl.look = LookFor(effect, a_spell, effect->data.projectileBase, info);
		sl.color = info.light.value_or(Core::LookTint(sl.look));
		if (gSpellLooks.size() > 4096) {
			gSpellLooks.clear();  // cannot happen in a real game; a bound all the same
		}
		gSpellLooks.emplace(a_spell->GetFormID(), sl);
		return sl;
	}

	RE::BGSExplosion* ExplosionOf(RE::Projectile* a_projectile, const RE::BGSProjectile* a_base)
	{
		if (auto* e = a_projectile->GetProjectileRuntimeData().explosion) {
			return e;
		}
		if (a_base && a_base->data.flags.any(RE::BGSProjectileData::BGSProjectileFlags::kExplosion)) {
			return a_base->data.explosionType;
		}
		return nullptr;
	}

	// an explosion that only shows: no damage of its own, no enchantment, no push, nothing it spawns or places (Incinerate's
	// burst, Fire's stand-in under some magic overhauls, pushes with force 7 and may knock people down)
	bool SafeExplosion(const RE::BGSExplosion* a_explosion)
	{
		using Flag = RE::BGSExplosionData::Flag;
		return a_explosion && !a_explosion->formEnchanting && !(a_explosion->data.damage > 0.0f) && !(a_explosion->data.force > 0.0f) &&
		       !a_explosion->data.flags.any(Flag::kKnockDown_Always) && !a_explosion->data.spawnProjectile && !a_explosion->data.impactPlacedObject;
	}

	namespace
	{
		RE::SpellItem*                                 gFear = nullptr;
		std::atomic<bool>                              gFearFound{ true };  // for the menu's thread
		std::atomic<unsigned>                          gArtMissing{ 0 };    // our designs whose mesh is not installed
		std::array<RE::BGSExplosion*, Core::kElements> gStandIn{};
		std::array<std::string, Core::kLooks>          gClashArt{};  // meshes\Crossfire\Clash<Look>.nif, when there is one
		// a pair's name looked up as given, no string made for it (each special-pair clash asks)
		struct NameHash
		{
			using is_transparent = void;
			[[nodiscard]] std::size_t operator()(std::string_view a_name) const noexcept { return std::hash<std::string_view>{}(a_name); }
		};
		// a pair's name -> its mesh, when there is one
		std::unordered_map<std::string, std::string, NameHash, std::equal_to<>> gPairArt;
		std::atomic<bool>                                                       gArtReady{ false };  // FindClashArt has run (DevBench may ask before)

		// a stand-in plays again and again while two streams grind: one that also flashes the screen shows by its model only
		[[nodiscard]] bool QuietStandIn(const RE::BGSExplosion* a_explosion)
		{
			return SafeExplosion(a_explosion) && !a_explosion->imageSpaceModifying;
		}
	}

	// For each element, the burst a clash shows for a spell that has none of its own (Firebolt, Ice Spike, Lightning
	// Bolt): the explosion of the costliest aimed spell of that element. Skyrim.esm's own spells first, so the look is the
	// game's; any plugin's when the game has none. Most spell explosions carry the spell's harm,
	// so one that does, pushes or flashes the screen is shown by its MODEL only (StandInModel) - never the explosion itself.
	// No copy of the explosion with the harm taken out is made at run time: forms made there crash the game after a load.
	void FindStandInBursts()
	{
		gStandIn = {};
		auto* data = RE::TESDataHandler::GetSingleton();
		if (!data) {
			return;
		}
		std::array<float, Core::kElements> best{};
		std::array<bool, Core::kElements>  vanilla{};
		for (auto* s : data->GetFormArray<RE::SpellItem>()) {
			if (!s || s->GetSpellType() != RE::MagicSystem::SpellType::kSpell || s->GetDelivery() != RE::MagicSystem::Delivery::kAimed) {
				continue;
			}
			const auto* effect = MainEffect(s);
			const auto* proj = effect ? effect->data.projectileBase : nullptr;
			if (!proj || !proj->data.flags.any(RE::BGSProjectileData::BGSProjectileFlags::kExplosion) || !proj->data.explosionType ||
				!Hostile(s, effect)) {
				continue;
			}
			const auto e = static_cast<std::size_t>(ElementOf(effect, false, false));
			if (e >= Core::kElements) {
				continue;
			}
			const bool  fromGame = (s->GetFormID() >> 24) == 0;
			const float cost = CostOf(s);
			if ((fromGame && !vanilla[e]) || (fromGame == vanilla[e] && cost > best[e])) {
				gStandIn[e] = proj->data.explosionType;
				best[e] = cost;
				vanilla[e] = fromGame;
			}
		}
		for (std::size_t e = 0; e < Core::kElements; ++e) {
			const auto* src = gStandIn[e];
			SKSE::log::info("stand-in burst for {}: {}", Core::ElementName(static_cast<Core::Element>(e)),
				src ? std::format("{:08X} ({}){}", src->GetFormID(), src->GetModel() ? src->GetModel() : "",
						  QuietStandIn(src) ? "" : ", its model only (the explosion hurts, pushes or flashes the screen)") :
					  std::string("none"));
		}
	}

	namespace
	{
		[[nodiscard]] std::string ArtIfThere(std::string_view a_file)
		{
			const auto                   name = std::format("Crossfire\\{}.nif", a_file);
			RE::BSResourceNiBinaryStream stream("meshes\\" + name);
			return stream.good() ? name : std::string();
		}
	}

	// Clash art: `meshes\Crossfire\Clash<Look>.nif` (loose or in an archive) plays where two projectiles meet, on top of
	// the burst, and `ClashPair<Pair>.nif` where a special pair meets; a mesh that is not there is simply not shown
	void FindClashArt()
	{
		std::size_t there = 0;
		for (std::size_t l = 0; l < Core::kLooks; ++l) {
			const auto look = Core::LookName(static_cast<Core::Look>(l));
			gClashArt[l] = ArtIfThere(std::format("Clash{}", look));
			if (!gClashArt[l].empty()) {
				SKSE::log::info("clash art for {}: meshes\\{}", look, gClashArt[l]);
				++there;
			}
		}
		gPairArt.clear();
		std::size_t found = 0;
		const auto  look = [&found](std::string_view a_pair) {
			if (auto art = ArtIfThere(std::format("ClashPair{}", a_pair)); !art.empty()) {
				gPairArt.emplace(std::string(a_pair), std::move(art));
				++found;
			}
		};
		for (const auto& d : Core::PairDesigns()) {
			look(d.name);
		}
		look("Resonance");
		gArtMissing = static_cast<unsigned>(Core::kLooks + Core::PairDesigns().size() + 1 - there - found);
		SKSE::log::info("pair art: {} of {} designs found", found, Core::PairDesigns().size() + 1);
		// the same spell meeting itself may have a design of its own look (lightning's Resonance has no rings)
		for (std::size_t l = 0; l < Core::kLooks; ++l) {
			const auto key = std::format("Resonance{}", Core::LookName(static_cast<Core::Look>(l)));
			if (auto art = ArtIfThere("ClashPair" + key); !art.empty()) {
				SKSE::log::info("pair art for {}: meshes\\{}", key, art);
				gPairArt.emplace(key, std::move(art));
			}
		}
		gArtReady = true;
	}

	bool ClashArtReady() { return gArtReady.load(); }

	MissingParts Missing()
	{
		if (!ClashArtReady()) {
			return {};
		}
		return { gArtMissing.load(), static_cast<unsigned>(Core::kLooks + Core::PairDesigns().size() + 1), !gFearFound.load(), !Po3Tweaks::KeepsEditorIDs() };
	}

	const char* ClashArt(Core::Look a_look)
	{
		const auto l = static_cast<std::size_t>(a_look);
		return l < gClashArt.size() && !gClashArt[l].empty() ? gClashArt[l].c_str() : nullptr;
	}

	const char* PairArt(std::string_view a_pair)
	{
		const auto it = a_pair.empty() ? gPairArt.end() : gPairArt.find(a_pair);
		return it != gPairArt.end() ? it->second.c_str() : nullptr;
	}

	RE::BGSExplosion* StandInBurst(Core::Element a_element)
	{
		const auto e = static_cast<std::size_t>(a_element);
		return e < gStandIn.size() && QuietStandIn(gStandIn[e]) ? gStandIn[e] : nullptr;
	}

	const char* StandInModel(Core::Element a_element)
	{
		const auto e = static_cast<std::size_t>(a_element);
		if (e >= gStandIn.size() || !gStandIn[e] || QuietStandIn(gStandIn[e])) {
			return nullptr;
		}
		// the game's empty explosion art (FXEmptyExplosion...) draws nothing: not worth a spawn every spark
		const char* m = gStandIn[e]->GetModel();
		return m && *m && std::string_view(m).find("FXEmpty") == std::string_view::npos ? m : nullptr;
	}

	// the cheapest of Skyrim.esm's own aimed Illusion fear spells (Fear itself), for "Winning scares weaker enemies"
	void FindFearSpell()
	{
		gFear = nullptr;
		auto* data = RE::TESDataHandler::GetSingleton();
		if (!data) {
			return;
		}
		// Skyrim.esm's own first; a magic overhaul may remake those so none fits - then the cheapest of any plugin
		for (const bool vanillaOnly : { true, false }) {
			float best = 0.0f;
			for (auto* s : data->GetFormArray<RE::SpellItem>()) {
				if (!s || s->GetSpellType() != RE::MagicSystem::SpellType::kSpell ||
					s->GetCastingType() != RE::MagicSystem::CastingType::kFireAndForget || s->GetDelivery() != RE::MagicSystem::Delivery::kAimed ||
					s->GetAssociatedSkill() != RE::ActorValue::kIllusion) {
					continue;
				}
				const auto* file = s->GetFile(0);
				if (!file || (vanillaOnly && _stricmp(std::string(file->GetFilename()).c_str(), "Skyrim.esm") != 0)) {
					continue;
				}
				// a fear spell and nothing else: an overhaul's spell that also hurts would hurt every enemy the finisher scares
				const auto* top = s->GetCostliestEffectItem();
				const bool  onlyFear = !s->effects.empty() && std::ranges::all_of(s->effects, [](const RE::Effect* a_e) {
					return a_e && a_e->baseEffect && a_e->baseEffect->data.archetype == RE::EffectArchetypes::ArchetypeID::kDemoralize;
				});
				if (!top || !top->baseEffect || !onlyFear) {
					continue;
				}
				const float cost = CostOf(s);
				if (!gFear || cost < best) {
					gFear = s;
					best = cost;
				}
			}
			if (gFear) {
				break;
			}
		}
		gFearFound = gFear != nullptr;
		if (gFear) {
			const auto* from = gFear->GetFile(0);
			SKSE::log::info("struggles: the fear spell for Intimidate is {:08X} {} ({})", gFear->GetFormID(), gFear->GetName(),
				from ? std::string(from->GetFilename()) : std::string("no file"));
		} else {
			SKSE::log::info("struggles: no aimed fear spell found in any plugin, so Intimidate is unavailable");
		}
	}

	RE::SpellItem* FearSpell() { return gFear; }

	void Survey()
	{
		auto* data = RE::TESDataHandler::GetSingleton();
		if (!data) {
			return;
		}
		std::size_t total = 0, withExplosion = 0, safe = 0;
		std::size_t byType[7]{};
		for (const auto* p : data->GetFormArray<RE::BGSProjectile>()) {
			if (!p) {
				continue;
			}
			++total;
			for (std::size_t bit = 0; bit < 7; ++bit) {
				if ((p->data.types.underlying() & (1u << bit)) != 0) {
					++byType[bit];
				}
			}
			if (p->data.flags.any(RE::BGSProjectileData::BGSProjectileFlags::kExplosion) && p->data.explosionType) {
				++withExplosion;
				safe += SafeExplosion(p->data.explosionType) ? 1 : 0;
			}
		}
		SKSE::log::info("{} projectile records: {} missile, {} lobber, {} beam, {} spray, {} cone, {} wall, {} arrow; {} explode, {} of those only show",
			total, byType[0], byType[1], byType[2], byType[3], byType[4], byType[5], byType[6], withExplosion, safe);
	}
}
