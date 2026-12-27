#pragma once
// The handover engine's hands (2026-12-26, the user: the engine alone decides and communicates between virtual and real).
// Nothing else in the mod writes a model's hidden mark: other systems report what happened here, and read the answer.
#include <cstdint>
#include <vector>

namespace near_far_handoff { class Engine; }
namespace handoff_coordinator {
	near_far_handoff::Engine& TheEngine();  // the one handoff engine (handoffledger.h): near or far for every car, and every switch
	// Reports from the world.
	void DriverGuard(std::uintptr_t vehicle, std::uint32_t driverId);  // every frame, per driver: the engine shows or hides
	void DriverMade(std::uint32_t driverId);       // a driver just created or linked: hidden before a frame can show them
	void DriverReleased(std::uint32_t driverId);   // no longer traffic: visible again
	void CarModel(std::uint32_t id, bool ready);   // a new traffic car's model: hidden until ready

	void CarTaken(std::uint32_t vehicle);          // the player took it: no stand-in there again
	bool TakeTaken(std::uint32_t vehicle);         // the engine's own read of that report, once

	// Stand-ins: one swap in one step. parts: the real models, all hidden the same way; hidden remembers exactly what changed.
	struct Part { std::uintptr_t node; };
	void Swap(std::uintptr_t standIn, const Part* parts, int count, bool standInShows, std::vector<std::uintptr_t>& hidden);
}
