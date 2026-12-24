// Crossfire - SKSE plugin
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see LICENSE.txt and the notice at the top of main.cpp.
//
// The ground under a point: one ray of the game's own, straight down, for a burst's pieces to land on (ClashPass.cpp) and a mark to
// lie on (Marks.cpp). Main thread only.

#pragma once

#include <algorithm>
#include <cmath>
#include <optional>

namespace GroundRay
{
	// where a ray for the ground under an impact starts: a little back the way the spell came, so it never starts in the surface that
	// was struck (a ceiling, seen from below, is not the ground)
	[[nodiscard]] inline RE::NiPoint3 StartAt(const RE::NiPoint3& a_impact, const RE::NiPoint3& a_back) noexcept
	{
		const float n = std::sqrt(a_back.x * a_back.x + a_back.y * a_back.y + a_back.z * a_back.z);
		return std::isfinite(n) && n > 1e-3f ? a_impact + a_back * (8.0f / n) : a_impact + RE::NiPoint3{ 0.0f, 0.0f, 8.0f };
	}

	// the first thing within a_reach under a_from that is no one's body and no projectile, or none. The ray carries an actor's own group:
	// without one it meets every layer, water and triggers too
	[[nodiscard]] inline std::optional<RE::NiPoint3> Below(const RE::TESObjectCELL* a_cell, RE::NiPoint3 a_from, RE::Actor* a_group, float a_reach)
	{
		auto* world = a_cell ? a_cell->GetbhkWorld() : nullptr;
		if (!world || !a_group || !std::isfinite(a_from.x) || !std::isfinite(a_from.y) || !std::isfinite(a_from.z) || !(a_reach > 0.0f)) {
			return std::nullopt;
		}
		const float bottom = a_from.z - a_reach;
		RE::CFilter own{};
		a_group->GetCollisionFilterInfo(own);
		const float               scale = RE::bhkWorld::GetWorldScale();
		const RE::BSReadLockGuard lock(world->worldLock);
		// a body in the way is passed: the next ray starts inside it, and a ray never meets what it starts in. A body has some twenty parts
		for (int i = 0; i < 24 && a_from.z > bottom; ++i) {
			RE::bhkPickData pick;
			pick.rayInput.from = a_from * scale;
			pick.rayInput.to = RE::NiPoint3{ a_from.x, a_from.y, bottom } * scale;
			pick.rayInput.filterInfo.SetSystemGroup(own.GetSystemGroup());
			pick.rayInput.filterInfo.SetCollisionLayer(RE::COL_LAYER::kLineOfSight);
			world->PickObject(pick);
			if (!pick.rayOutput.HasHit()) {
				return std::nullopt;
			}
			a_from.z -= (a_from.z - bottom) * std::clamp(pick.rayOutput.hitFraction, 0.0f, 1.0f);
			using enum RE::COL_LAYER;
			const auto layer = pick.rayOutput.rootCollidable->GetCollisionLayer();
			const bool body = layer == kBiped || layer == kDeadBip || layer == kBipedNoCC || layer == kCharController;
			const bool spell = layer == kProjectile || layer == kSpell || layer == kConeProjectile;  // the clashing ones hang right where the ray starts
			if (!body && !spell) {
				return a_from;
			}
			a_from.z -= 2.0f;
		}
		return std::nullopt;
	}
}
