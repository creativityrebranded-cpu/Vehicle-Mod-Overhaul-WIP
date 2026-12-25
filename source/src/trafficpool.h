#pragma once
#include <cstdint>
#include <vector>
#include "fleetownershipstore.h"
#ifndef FVO_RELEASE
#include <optional>
namespace trafficpair { struct SeatPose; }
#endif
// Stable traffic fleet facade: the addon reconciles configuration and the core validates engine actions.
namespace trafficpool
{
	void Tick();   // main thread, every frame
	bool WellHiddenFar(unsigned vehicleId,double distance);  // past the distance that vehicle can be made out at
	bool PutBack(unsigned id,double x,double y,double z,std::uint64_t generation); // Undo a builder drop under the same active birth hold.
	int PairHealth(unsigned vehicleId);  // trafficpair::PairHealth as an int; a vehicle that is no traffic pair is 0 (unproven)
	void Reset();  // a save load
	bool MayHideParked(unsigned id,const char* reason,bool protectedPlacement);
	bool MadeVehicle(std::uint32_t id);  // the traffic addon made or reused it since the load
	bool IsMadeDriver(std::uint32_t driverId);  // FVO-created traffic driver (proving, driving, or retiring)
	int MadeDrivers(std::uint32_t* vehicles, std::uint32_t* drivers, int max);  // snapshot of all FVO-made (vehicle, driver) pairs
	// Ghost shield coverage (main thread): a run-time (0xFF) vehicle that is not the player's, not taken by the player, not one of
	// the mod's own placements.
	bool TrafficVehicle(std::uint32_t vehicleId);
	bool IsLinkedTrafficDriver(std::uint32_t driverId);  // a 0xFF driver seen seat-linked to a TrafficVehicle (sticky)
	void NoteLinkedTrafficDriver(std::uint32_t driverId, std::uint32_t vehicleId);  // register one seen seated right now
	int LinkedTrafficDrivers(std::uint32_t* vehicles, std::uint32_t* drivers, int max);  // snapshot of the sticky set
#ifndef FVO_RELEASE
    std::optional<std::uint64_t> FastSeatBirth(unsigned vehicle, std::uint64_t trial,
        const trafficpair::SeatPose& offset, std::uint64_t requestedAt);
#endif
    void WorldActionsAllowed(bool allowed); // main scheduler: false during save loads and world teardown
    void ArrivalChecks(int& rayChecked,int& mapOnly,bool reset); // arrival placements since the last reset, by clearance check
	// Start/Swap requests reconciliation; existing identities and live trips are retained.
	// Legacy lane-place arguments are accepted for ABI compatibility, never airborne relocation.
	struct RushPlace { double x, y, z, heading; };
	void Rush(const RushPlace* places, int count);
	void RushTick();  // main thread, housekeeping frames (paused) and every Tick
	// phase 1 reconciliation; moved reports retained identities, skipped reports pending admission
	struct RushState { bool active = false; int phase = 0, total = 0, done = 0, moved = 0, made = 0, skipped = 0, placed = 0, seated = 0, driving = 0; };
	RushState RushStatus();
	// Everyday traffic (stage 2, 2026-10-29): core's civil scan hands the pick to FVO_Traffic.dll; 1 = it started a trip.
	int Everyday();
	// FVO_Traffic.dll is attached; ask it to re-read its traffic files (any thread).
	bool AddonAttached();
	// KO-1 (2026-11-08): the player took this vehicle (pull-out, hand-over, hijack); traffic lets go of it and its birth hold releases to the player.
	void NotePlayerTook(unsigned vehicle, const char* why);
    bool PlayerOwnsHandoff(unsigned vehicle);
    std::vector<unsigned> SavePlayerTakeovers();
    void RestorePlayerTakeovers(const std::vector<unsigned>& vehicles);
    void RestorePlayerControl(fleetownershipstore::PlayerControl control);
    bool MoveVehicle(unsigned vehicle, double x, double y, double z, double heading);  // only while not in view
    unsigned long long LastLoadingAt();  // tick of the last loading screen seen (0: none)
    bool AdoptionPilotAllowed(unsigned vehicle, unsigned driver);
    std::uint64_t CaptureWheelHandoff(unsigned vehicle);
	void ReloadFiles();
}
