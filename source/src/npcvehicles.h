#pragma once
#include "fvo_addon_api.h"
#include "handoff.h"

#include <cstdint>

#include "vcontract.h"

// NPCs getting into vehicles (notes/NPC_VEHICLE_ENTRY_RESEARCH_20261018.md, notes/MINTING_STATUS_20261018.md). The BOARD key (;) sends the
// NPC the player faces to the nearest free vehicle: the FVO_NPCPilots.esm quest package walks it there (running in combat or when the vehicle
// is over 40 m away), the seat keyword is given, and the instant seat puts it in (the animated entry is paused: kAnimatedEntry = false);
// aboard it follows the player. The EXIT key (Insert) and RequestExit take NPCs out (the game's dismount, then the instant exit). The context
// engine (context.cpp) can also board fighters by itself. Player refusals happen before entry animation. The sit action carries
// its actual actor into the player-only completion hook, so NPC completions never clear the player's seating state.
namespace npcvehicles
{
    // Queue the game's animated passenger entry; true means accepted, completion is logged later.
    bool RequestPassengerBoard(std::uintptr_t player, std::uintptr_t vehicle);
    std::uint32_t PlayerBoarding();  // the car you are getting into now (0: none); it stands until you are in
    // Dedicated timetable owns decisions; normal combat/escort AI must not touch this leased job.
    int ClaimScheduled(std::uintptr_t actor,std::uintptr_t vehicle);
    void ReleaseScheduled(int pilot,std::uint32_t expectedVehicle);
    bool ScheduledLease(int pilot,std::uint32_t actor,std::uint32_t vehicle);
    bool PrepareScheduledSeat(std::uintptr_t actor,std::uintptr_t vehicle);
	void Install(); // pre-entry gate and actor-scoped completion hooks
	void BeginFrame(); // native driver index once per frame, before world::Publish
	void Tick();   // main thread, every frame
	void Reset();  // a save load
	// Rail first (2026-12-24): a car drives without an NPC job. A job's pilot slot, and the cases where a person at the car stops the
	// traffic movers: getting out, the job settling, or a dead driver still in the seat. Main thread.
	bool PilotSlotUsed(int pilot);
	bool DriverKilled(std::uint32_t vehicle);  // the driver it was made with is dead: its seat stays empty and it stays where it is
	bool CarYields(std::uint32_t vehicleId);
	bool UsesVehicle(std::uint32_t vehicleId);  // an NPC job is boarding / driving it
	bool IsTrafficDriver(std::uint32_t driverId);  // an active cold-start traffic job owns this NPC driver
	// The player out of a wreck the gentle way: the game's animated get-out, else its get-up (vtable +0xB30). True when asked.
	bool BeginPlayerExit();
	// Every vehicle an NPC job has (not idle) and its NPC (form ids); returns how many were written. Main thread.
	int FlownVehicles(std::uint32_t* vehicles, std::uint32_t* drivers, int max);
    std::uint64_t PoseGeneration(std::uint32_t vehicle); // Zero while the relocation doer owns this pose.
    // Changes when a relocation of this vehicle starts and when it ends (low bit set while it is in progress); 0 = never relocated (always in
    // release builds). Consumers that compare positions over time re-base their baseline when it changes. Main thread.
    std::uint64_t RelocationMark(std::uint32_t vehicle);
	// The pilot (1..) whose NPC drives this vehicle (a job following), else 0.
	int PilotFor(std::uint32_t vehicleId);
	// Anyone (a job NPC, a gang driver, a stranger) sits in the driver seat of this vehicle.
	bool HasDriver(std::uint32_t vehicleId);
	// ---- Exit service (spec: vcontract.h ExitRequest / SeatState; polled). An actor aboard any vehicle gets out; a job's driver also ends its job and the
	// vehicle is Unassigned from its profile. Modes: Auto = wait landed, the game's animated dismount, then the instant exit; Normal = the first two (Refused
	// if they fail); Quick = the dismount with a short watch; Instant = the game's instant exit at once. After it the actor stands at the request's point or
	// beside the vehicle away from the player. Eject bypasses landing and exits outside the hull at its current altitude (NPCs only).
	bool RequestExit(std::uintptr_t actor, const vcontract::ExitRequest& req);
	int UnloadVehicle(std::uintptr_t vehicle, const vcontract::ExitRequest& req, bool includeDriver);  // how many were asked
	vcontract::SeatState ExitStateOf(std::uintptr_t actor);
	// Boarding for vcontract::SeatProvider::board: asDriver only (companion seats are not solved). The NPC walks, gets in, then follows like a job.
	bool BoardNpc(std::uintptr_t actor, std::uintptr_t vehicle, bool asDriver);
	// The game's instant seat for an NPC standing at the vehicle (no walk, no job): the city traffic's pilots (citytraffic.cpp).
	// True when the NPC is in that vehicle afterwards.
	bool SeatNow(std::uintptr_t actor, std::uintptr_t vehicle);
    // Once-only initialization of an authored air-traffic actor/vehicle pair.
    // Uses the native snap interaction; not a pedestrian entry-site request.
    // Scheduled traffic only: put the leased driver back in after a vehicle reload dropped it. True when seated after.
    bool ReseatScheduled(int pilot,std::uintptr_t actor,std::uintptr_t vehicle);
    // Inside create-reference only (the "on created" hook): seat a just-created actor before it joins the world.
    // -1 fault, 0 no interaction, 1 interaction built but not snapped, 2 seated.
    int SeatNewborn(std::uintptr_t actor,std::uintptr_t vehicle);
    int SitState(std::uintptr_t actor);   // 0 not sitting, -1 unreadable, else the game's sit state
    int SeatDriver(std::uintptr_t actor,std::uintptr_t vehicle);  // the one way into the seat of their own car: 2 seated, 1 on the way, 0 not yet, -3 out in the world
	// A driver not sitting, too far for a snap, written straight to the vehicle: from there the snap can seat them. True: moved.
	void HoldAtVehicle(std::uintptr_t actor,std::uintptr_t vehicle);  // a linked driver, not by the game's mover (FUN_142062F50 releases the seat): position written, model along with it
	double SeatDistance(std::uintptr_t actor,std::uintptr_t vehicle);  // models' distance when both are loaded: a flying driver's reference lags behind
	bool DriverLeaving(std::uintptr_t actor);  // on the way out: an exit in progress, a pull-out standing up, or a job in a leaving phase
    bool ResumeSavedSeat(std::uintptr_t actor,std::uintptr_t vehicle); // reuse saved interaction; never build another
	std::uintptr_t VehicleOf(std::uintptr_t actor);  // the vehicle the actor sits in, 0 when none
	// ---- For the context engine (context.cpp): main thread only.
	bool IsInCombat(std::uintptr_t actor);
	bool IsDead(std::uintptr_t actor);
	std::vector<std::uint32_t> JobVehicles();  // cars an NPC job is using
	std::vector<std::uint32_t> FollowerVehicles();  // cars one of the player's followers is assigned to
	bool OwnedByPlayer(std::uintptr_t vehicle);
	// The actor's combat state for the context engine: IsInCombat (vtable +0xB58) and the combat target handle (+0x298, the invalid handle = none). `fighting` = either one.
	struct CombatState { bool inCombat; std::uint32_t target; bool hasTarget; bool fighting; };
	CombatState CombatOf(std::uintptr_t actor);
	bool LooksLikeActor(std::uintptr_t ref);  // the form type check the NPC code uses (characters are class Character, which an RTTI name test for "Actor" misses)
	bool IsAlly(std::uintptr_t actor);  // one of the player's followers
	bool IsInCombat(std::uint32_t actorFormId);  // by form id (false when not loaded)
	struct JobInfo { std::uint32_t npc, vehicle; bool following, pursuit; };
	int Jobs(JobInfo* out, int cap);    // every NPC vehicle job that is not idle (boarding or following)
	bool SetVehicleProfile(std::uint32_t vehicleId, bool pursuit);  // a following job: escort (false) or pursuit (true)
	const char* ProfileOf(std::uint32_t vehicleId);  // "escort" / "pursuit" for a vehicle an NPC drives, else null
	// Any thread (vehicleaim's projectile launch hook): the led world aim point (player chest + velocity x flight time,
	// ref +0x8C frame) for a job allowed to fire whose vehicle or NPC is `shooterFormId`; false otherwise.
	bool AimFor(std::uint32_t shooterFormId, double& x, double& y, double& z);
	// The player's own vehicle's context behaviours (vehicleflight: overwatch, scout). The nearest enemy of the player around (x, y, z) within `range`:
	// fighting actors hostile to the player, enemies in vehicles first; `count` = how many enemies there are; 0 when none.
	std::uintptr_t EnemyNear(std::uintptr_t player, double x, double y, double z, double range, bool& inVehicle, int& count);
	// The vehicle weapon of a vehicle no NPC job drives (the player's own rover on overwatch): held while `fire`; the shots are turned at (x, y, z).
	bool FireVehicleWeapon(std::uint32_t vehicleId, bool fire, double x, double y, double z, std::uint32_t target = 0, std::uint32_t targetVehicle = 0);
	bool SetCombatFocus(std::uint32_t target); // 0 clears the player's explicit focus; native hostility is retained
	std::uint32_t CombatFocus();       // the focused person (a focused vehicle's current driver)
	std::uint32_t CombatFocusVehicle(); // the focused vehicle, 0 when a person on foot (or nothing) is focused
	bool IsVehicleRef(std::uintptr_t ref);   // a vehicle reference
	// Crew orders (2026-10-20, the user: with followers, the vehicle buttons send a follower to drive the player's own vehicle and do what was asked).
	// Follow: the follower drives it after the player (an escort: it defends, rescues, scouts); Marker: it flies to the player's map marker and
	// does the Auto behaviour there (vehicleflight::GetAutoMode: stop / orbit / patrol).
	// Recall (N), Cover (U) and Guard (T while covering) are the player's overrides (overrides.h): Recall drives to the player and the driver gets out
	// for the player; Cover follows and defends the player without chasing; Guard holds the point set by SetCrewGuard and defends from there.
	void Continuity();  // per-save record of follower driving orders (flightsave)
	// Follower orders on a held scanner button (2026-12-26): attack / get in / get out / regroup / pick a follower.
	void FollowerOrdersTick();
	// What a tap of the follower key would do now (the label under the follower bars). Main thread.
	struct FollowerPrompt { const char* tap = ""; bool attackOnDouble = false; std::uint32_t picked = 0; };
	FollowerPrompt CurrentFollowerPrompt();
	// A bounty when someone sees you take a car that nobody owns. Main thread.
	void CrimeTick();
	// A key item per garage car: handed out, taken back, and using one summons the car. Main thread.
	void GarageKeyTick();
	// For the follower life bars (UI). Main thread. vehicleHealth < 0 = on foot. order is a static string.
	struct FollowerStatus { std::uint32_t id = 0; char name[48] = ""; float health = 1.0f; const char* order = ""; float vehicleHealth = -1.0f; };
	int FollowerStatuses(FollowerStatus* out, int max);  // how many were written
	enum class CrewOrder : int { None = 0, Follow = 1, Marker = 2, Hold = 3, Recall = 4, Cover = 5, Guard = 6 };
	// A follower free to drive (on foot, not busy, alive) within `range` metres of (x, y); 0 when none.
	std::uintptr_t FreeFollower(std::uintptr_t player, double x, double y, double range);
	// That follower walks to `vehicle` (the player's own one allowed) and drives it with `order`; false when nobody could be sent.
	bool CrewBoard(std::uintptr_t player, std::uintptr_t vehicle, CrewOrder order);
	void BoardFollower(std::uint32_t npc, std::uint32_t vehicle);  // that follower gets in (0: the nearest free car)
	CrewOrder CrewOrderOf(std::uint32_t vehicleId);       // None: no crew job on that vehicle
	void SetCrewOrder(std::uint32_t vehicleId, CrewOrder order);
	bool SetCrewGuard(std::uint32_t vehicleId, double x, double y, double z);  // Guard at (x, y, z); false: no crew job on that vehicle
	void ReleaseCrew(std::uint32_t vehicleId);             // the crew driver gets out
	// Civil tasks (2026-10-20, the user: everyday traffic). The NPC walks to the vehicle, drives it and finally parks it in a clear spot and gets out:
	//  transit: to (x, y), then it walks the rest of its way; patrol: two laps round the vehicle's parking place, then home; a fight ends any task.
	bool StartTransit(std::uintptr_t actor, std::uintptr_t vehicle, double x, double y);
	bool StartPatrol(std::uintptr_t actor, std::uintptr_t vehicle);
	// The player rides `vehicle` as a passenger: its driver (seated, or posed in the driver seat) gets an autopilot job if it
	// has none, so the vehicle drives itself. true when a job flies it.
	bool AdoptDriver(std::uintptr_t vehicle);
	// Passenger control: the seated driver of `vehicle` gets an autopilot job again (no walk, no trip); true when it has one.
	bool StartSeatedForPassenger(std::uintptr_t vehicle);
	// Return home: a following job's vehicle flies back to where it was taken from and parks there (false: no home known, or already there).
	bool SendHome(std::uint32_t vehicleId);
	int CivilJobs();                                         // jobs running a civil task now
	int EnemyJobs();                                         // jobs of non-allied NPCs (fight boarding, pursuit) now
	// The actor may take this vehicle: unowned, or owned by the actor or a faction it belongs to (never the player's).
	bool MayUse(std::uintptr_t actor, std::uintptr_t vehicle);
	// An enemy in a fight may take this vehicle (2026-10-21, the user): one its own faction (or itself) owns, or an unowned one
	// standing in its own camp (the place's owner is its faction). Parked town vehicles stay put. Never the player's.
	bool FighterMayTake(std::uintptr_t actor, std::uintptr_t vehicle);
	// Main thread: the game's own exit for the player (FUN_141952530, with its obstruction checks); true when it let them out.
	bool ExitPlayer(bool force = false);  // force: when the game's exit refuses, end the seat interaction (a wreck)
	// The NPC flying pilot `pilot` (1..) is in a fight / its combat AI chose to retreat or flee (travelmode: both hover).
	bool PilotFighting(int pilot);
	bool PilotFleeing(int pilot);
	bool ActorFree(std::uintptr_t actor);                    // alive, on foot, no job, not a follower
	// Supply run: drives to (x, y) (another settlement / outpost), waits there, comes back, parks.
	bool StartSupply(std::uintptr_t actor, std::uintptr_t vehicle, double x, double y);
	// An addon's scripted trip (fvo_addon_api.h): boards, then flies the addon's goal each frame, then parks at home.
	bool StartScripted(std::uintptr_t actor, std::uintptr_t vehicle, const struct FvoTripClaim& claim);
	// The same for a driver already sitting in the vehicle (the cold-start pool): no walk, no boarding; the job takes it aboard.
	bool StartScriptedSeated(std::uintptr_t actor, std::uintptr_t vehicle, const struct FvoTripClaim& claim);
	// Pre-armed traffic pilot: bound in the same call as the vehicle's creation (no readiness waits); flies once the model exists.
	bool TrafficPilotFree();
    bool TrafficPackageReady(unsigned vehicle, unsigned driver);
    handoff::WheelAdmission AdmitWheelOutput(int pilot, unsigned vehicle);
#ifndef FVO_RELEASE
    std::uint64_t StartFactoryLease(std::uintptr_t actor, std::uintptr_t vehicle, const FvoTripClaim& claim);
    std::uint64_t StartFactoryStockLease(std::uintptr_t actor, std::uintptr_t vehicle);
    bool CheckFactoryLease(unsigned vehicle, unsigned driver, std::uint64_t token);
    bool FactoryStockTransferReady(std::uintptr_t actor, std::uintptr_t vehicle, std::uint64_t lease);
    bool FactoryStockTransferBusy();
    std::uint64_t StartFactoryStockTransfer(std::uintptr_t actor, std::uintptr_t vehicle, std::uint64_t lease,
        double x, double y, double z, double heading);
    bool PromoteFactoryStockTransfer(std::uintptr_t actor, std::uintptr_t vehicle, std::uint64_t lease,
        std::uint64_t serial, double x, double y, double z, double heading, const FvoTripClaim& claim);
    bool DepartFactoryLease(std::uintptr_t actor, std::uintptr_t vehicle, std::uint64_t token);
    bool CancelFactoryLease(unsigned vehicle, unsigned driver, std::uint64_t token);
    void FactoryLeaseReleased(unsigned vehicle);
    std::uint64_t FactoryLeaseOf(int pilot, unsigned vehicle, bool releasedOnly);
    std::uint64_t FactoryStockLeaseOf(int pilot, unsigned vehicle, bool releasedOnly);
#endif
	// The base form lists a driver's seat (seat 0 in its seat list, with a keyword): a driver can be seated in it (2026-10-30).
	bool BaseHasDriverSeat(std::uintptr_t baseForm);
	bool StartTrafficArmed(std::uintptr_t actor, std::uintptr_t vehicle, const struct FvoTripClaim& claim);
	// Why StartScriptedSeated would refuse now ("" = it would not): asked BEFORE a trip is claimed, so a refused start never
	// takes a traffic slot (2026-10-29 log: one pool vehicle claimed and dropped a trip every 2 s for 80 s).
	const char* ScriptedRefusal(std::uintptr_t actor, std::uintptr_t vehicle);
	// Ends the NPC job driving this vehicle (the traffic model restart); the driver stays aboard. False: no job had it.
	bool EndJobOf(std::uint32_t vehicleId, const char* why);
	// The player took this car: civil trips and scheduled leases on it end (crew orders and fights stay).
	void LetGoForPlayer(std::uint32_t vehicleId);
	// The car's owner is one particular person (not a faction, not the player).
	bool OwnedByPerson(std::uintptr_t vehicle);
	// Recall: every escort drops its fight for `ms` and comes back into formation.
	void Recall(unsigned ms);
	// The player's stance (the stance key, 2026-10-21): it sets the Combat and Weapons classes of the player's own vehicle and every follower's
	// vehicle. Defend (the start), Attack, Hold fire (defend, weapons held). The player's seat still never fires by itself.
	enum class Stance : int { Defend = 0, Attack = 1, HoldFire = 2 };
	Stance CycleStance();
	Stance CurrentStance();
	// Witness reactions (2026-10-20, notes/VEHICLE_BEHAVIOUR_RESEARCH_20261020.md): a crash at (x, y, z) -> calm bystanders within 10 m flee
	// (ActionFleeStart), within 25 m cower (ActionCower). Never followers, quest NPCs, anyone fighting or in a vehicle. settings.ini [witness] enabled=0 off.
	// Friendship gate for every vehicle damage source: allied drivers/owners are protected, including the player's allies. Neutrals remain damageable.
	// Main thread only.
	bool VehicleFriendlyToShooter(std::uintptr_t vehicle, std::uint32_t shooterFormId);
	// Actual seated driver (player included), 0 when empty or unreadable. Main thread only.
	std::uint32_t VehicleDriverId(std::uint32_t vehicleId);
	bool VehicleInCombat(std::uint32_t vehicleId, std::uint32_t departedDriver = 0);
	void VehicleAggression(std::uintptr_t vehicle, std::uint32_t shooterId, bool reportCrime=true);
	void WitnessCrash(double x, double y, double z, const char* why);
	// The actor's current AI package (FUN_1418ddb70), 0 when none: a change is a schedule switch (shift change).
	std::uintptr_t CurrentPackage(std::uintptr_t actor);
	bool HostileToPlayer(std::uintptr_t actor);
	std::uint32_t NativeEnemyId(std::uintptr_t actor); // native combat target, validated hostility
	bool AreHostile(std::uintptr_t a, std::uintptr_t b);
	bool AreAllies(std::uintptr_t a, std::uintptr_t b);
	// Native damage callbacks: uncached engine relations, with atomically published crew membership.
	bool FriendlyActorDamage(std::uintptr_t victim, std::uintptr_t attacker);
	// Enemy patrol convoy: the second vehicle follows `leadVehicleId`'s patrol at 12 m and parks when the lead's job ends.
	bool StartConvoy(std::uintptr_t actor, std::uintptr_t vehicle, std::uint32_t leadVehicleId);
}
