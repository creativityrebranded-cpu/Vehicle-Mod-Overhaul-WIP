#pragma once
#include <cstdint>
#include <vector>
#include <string>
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
        const trafficpair::SeatPose& offset, std::uint64_t requestedAt, bool wreck = false);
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
    // The car is the player's (2026-12-26, notes/INTERACTION_CASES_20261226.md): nothing of FVO moves, hides, takes or re-seats it.
    bool PlayersCar(unsigned vehicle);
	// The garage list, per save: every car the player has taken. The read / select interface for the UI.
	struct GarageCar { unsigned vehicle = 0, base = 0; std::string name; bool selected = false; };
	std::vector<GarageCar> Garage();                 // any thread
	bool SelectGarage(unsigned vehicle);             // Summon, cover and the rest then call this car; 0 = the game's own vehicle
	unsigned GarageSelected();
	bool RemoveFromGarage(unsigned vehicle);         // theft: the car is no longer the player's
	// Name of the game's own vehicle (garage choice 0): the name it already carries if it differs from its type's, else one picked
	// once and kept with the save. "" when you have none. Main thread.
	std::string OwnVehicleName();
	// Gives loaded cars a name the game shows and saves ("Kestrel (REV-8)"); cars already named are left alone. Main thread.
	void NameRoadCars();
	// Random paint on the cars this mod named, never on your own. Startup only.
	void InstallCarPaint();
	void ForgetPlayerCars();                         // main menu: the next world starts with its own record
	// Summon of a garage car the game no longer has: a new one of the same type, same name. 0 = not remade.
	unsigned RemakeGarageCar(unsigned old, double x, double y, double z, double heading);
	bool ParkedOnPurpose(unsigned vehicle);  // left empty by choice: not recovered or reused as traffic
    void RestorePlayerTakeovers(const std::vector<unsigned>& vehicles);
    void RestorePlayerControl(fleetownershipstore::PlayerControl control);
    bool MoveVehicle(unsigned vehicle, double x, double y, double z, double heading);  // only while not in view
    unsigned long long LastLoadingAt();  // tick of the last loading screen seen (0: none)
    bool AdoptionPilotAllowed(unsigned vehicle, unsigned driver);
    std::uint64_t CaptureWheelHandoff(unsigned vehicle);
	void ReloadFiles();
}
