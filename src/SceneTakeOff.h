// SceneTakeOff - a light of ours out of the scene, the way that leaves no promoted shadow caster behind
// Copyright (C) 2026 izzydoingit
// GPL-3.0-or-later; see the LICENSE file and the notice at the top of main.cpp.
//
// Each plugin carries its own copy of this file, kept byte for byte the master's in Tools\Shared Plugin Code\ by
// PC Runner\shared code sync.py. The same removal as LightKit::TakeOff, for the plugins that carry no LightKit.h.

#pragma once

#include "PCH.h"

#include <algorithm>

namespace SceneTakeOff
{
	// Off the scene by its NiLight, the engine's own removal: a light Open Shaders' Promote made a shadow caster stays when removed
	// by its BSLight. One still in the add queue, which the lookup by NiLight does not search, goes by its BSLight. Main thread. The
	// scene's light-queue lock is held over the look and the removal: it is reentrant, and every writer of the scene's lists takes it
	// first (Signatures 106326 +0x94, 106335 +0x29, 106336), so no other thread moves the light from the queue into a list between them
	inline void TakeOff(RE::ShadowSceneNode* a_scene, const RE::NiPointer<RE::BSLight>& a_bs)
	{
		if (!a_scene || !a_bs) {
			return;
		}
		auto&                     data = a_scene->GetRuntimeData();
		const RE::BSSpinLockGuard guard(data.lightQueueLock);
		const auto                is = [&](const auto& a_one) { return a_one.get() == a_bs.get(); };
		// new or filed again, and not looked at yet: the game may empty its removal queue alone (106336, a body's 3D or equipment
		// changing), and an entry left in the add queue would then bring the light back with no owner
		for (auto it = std::ranges::find_if(data.lightQueueAdd, is); it != data.lightQueueAdd.end(); it = std::ranges::find_if(data.lightQueueAdd, is)) {
			data.lightQueueAdd.erase(it);
		}
		if (std::ranges::any_of(data.lightQueueRemove, is)) {
			return;
		}
		const bool active = std::ranges::any_of(data.activeLights, is) || std::ranges::any_of(data.activeShadowLights, is);
		if (auto* light = a_bs->light.get(); light && active) {
			a_scene->RemoveLight(light);
		} else {
			a_scene->RemoveLight(a_bs);
		}
	}
}
