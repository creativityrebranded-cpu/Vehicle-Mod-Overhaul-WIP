#pragma once

#include <cstdint>

// Quest-package pilots (2026-10-17): the data-driven way to send ANY actor to a vehicle. FVO_NPCPilots.esm
// (scripts/make_pilots_esm.py) holds one start-enabled quest with 6 pilot aliases and 6 vehicle aliases; each pilot alias
// carries a quest package "activate the vehicle alias". Filling the aliases with the engine's own ForceRefTo
// (Papyrus ReferenceAlias.ForceRefTo -> FUN_141ff7b80 -> FUN_140cfc990(quest, aliasId, ref, 6)) makes the actor run that package
// with a quest package's priority (above its own schedule), so it walks to the vehicle and activates it: the game's get-in.
namespace pilotquest
{
	// The plugin and its quest are loaded and running (probed every few seconds; logs once what it found).
	bool Available();
    void Reset(); // save/world load: discard cached forms and pending diagnostics
	// Slot 0..5: the vehicle alias, then the pilot alias; then the actor re-evaluates its packages. Returns false with the reason logged.
	bool Assign(int slot, std::uintptr_t npc, std::uintptr_t vehicle);
    // Traffic reserves its controller slot, then polls this owned native
    // service operation before handing the staged chassis to its pilot.
    bool AssignTraffic(int slot,std::uintptr_t npc,std::uintptr_t vehicle);
	// Logs (after delayMs) what the pilot alias holds and which package the actor runs; call from the main thread each frame via Tick.
	void Diagnose(int slot, std::uintptr_t npc, unsigned delayMs);
	void Tick();
	// The control test: points the slot's vehicle alias at another reference (any plain object).
	bool Retarget(int slot, std::uintptr_t ref, std::uintptr_t npc);
	// The second quest: the slot's pilot alias carries an ACTIVATE package on the vehicle alias (the game's own Activate handler for vehicles).
	// Empties both aliases of the slot (the actor goes back to its own packages).
	void Release(int slot);
    // Follower posts (2026-12-27): FVO_NPCPilots.esm quest 0xD80. The follower walks to the spot and stays; they fight as usual.
    constexpr int kPosts = 8;
    std::uint32_t CreateSpot(double x, double y, double z);  // a temporary marker reference (api_traffic.cpp); 0 = failed
    bool DeleteSpot(std::uint32_t id);                       // false = ask again later
    bool HoldAt(int slot, std::uintptr_t npc, std::uintptr_t spot);
    void Unhold(int slot, std::uintptr_t npc);
    // Followers through the game's own system (2026-12-27): queued; the FVO_FollowerCmd script runs each in turn.
    enum class Command : int { Recruit = 1, Release = 2, Wait = 3, Follow = 4, Attack = 5, StandDown = 6 };  // Attack: spot = the target
    // Fight from the spot: the combat "hold position" override for one post slot (quest 0xDA0).
    void CombatHold(int slot, std::uintptr_t npc, std::uintptr_t spot);
    void CombatRelease(int slot, std::uintptr_t npc);
    void Follower(Command op, std::uint32_t who, std::uint32_t spot = 0);
    // Separate 18-slot quest: queue / walk-away targets never consume driver aliases.
    bool RouteTraffic(int slot,std::uintptr_t npc,std::uintptr_t marker);
    void ReleaseTraffic(int slot,std::uintptr_t npc=0);
}
