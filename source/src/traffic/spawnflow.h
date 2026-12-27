#pragma once
// Spawn flow v3 (notes/SPAWN_FLOW_20261106.html; WORKING_MANDATE.md "Spawn flow, one purpose per step"; change cards in
// notes/spawn-build-20261107/CHANGE_CARDS.md). One spawn tick in code order. Each step owns one purpose and only its own output:
//   1 Window (when)  2 Census (every pair and its one state)  3 Demand (wanted slots and models)  4 Arbiter (which slot, create now)
//   5 Siting (the birth pose or one reason)  6 Birth (make it, frozen; generator.cpp, through the service queue, decides nothing)
//   7 Health (the only judge; never removes)  8 Handoff (release to the driving pipeline)  9 Retirement (the only remover)  10 Ledger.
// Steps 3-6 run only while the Window is open. Every value a step decides with lives in `rules` below.
// Pure: no engine calls, no files. Tests: tests/spawnflow_test.cpp.
#include "../fieldbox.h"
#include "../fieldboxapi.h"
#include "../planowner.h"
#include "../spawnrule.h"
#include "spawnhealth.h"
#include <cstdint>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace spawnflow {
// The rules table: every spawn decision value (mandate card item 7).
namespace rules {
inline constexpr double factoryPoseHorizontal = 2.0, factoryPoseVertical = 2.5;
inline constexpr double dropMargin = .3;            // m: births stand this far above the field floor and drop (user, 2026-11-06)
inline constexpr int maxCreatePerTick = 1;          // Arbiter: at most one create request per tick
inline constexpr int maxWaitingCovered = 24;        // Arbiter: sliding window of in-flight pairs under cover (safe vs 79-actor crash; 2026-11-23)
// Batches under cover (2026-11-21 / 2026-11-23): async sliding window; 6 creates/tick keeps lifecycle queue saturated without expiring proofs.
inline constexpr int maxCreatePerTickCovered = 6;
inline constexpr int maxLookCovered = 64;           // Arbiter: slots looked at per tick
// Health's verdict values (models, spots, every stage, the seat time) live in spawnhealth::rules: one rule (card HR1).
inline constexpr double departureGapRadii = 1.0;    // Siting: forward clearance in units of the new chassis radius
inline constexpr unsigned long long noBodyMs = 30000;   // Health: staged with a model but no physics body this long is a fault
inline constexpr double fellBelow = 200.0, fellBelowFloor = 20.0;  // Health: this far under its birth height (or the known floor), a pair has gone through the world
inline constexpr double uncontrolledDownSpeed = 30.0, uncontrolledSideSpeed = 5.0;  // Health: falling through the world versus following a slope or descending normally
inline constexpr unsigned long long fallSampleMinMs = 250, fallSampleMaxMs = 2500;
inline constexpr unsigned long long judgeEveryMs = 1000;  // Health: how often a pair is judged
inline constexpr unsigned long long maxObservedWaitMs = 1500;
inline constexpr unsigned long long seatedNoTripMs = 60000;  // a handoff or a new car's first path not seen for this long is given up
inline constexpr unsigned long long readinessEveryMs = 5000;  // Ledger: a waiting pair's readiness line
inline constexpr double undergroundClearance = 200.0;  // Retirement: a confirmed fallen model this far under baked terrain counts as concealed
// Live road fill in play (LV-3, 2026-11-20; replaces the test-only spawnNearPlayer mode, card TS1): the Arbiter's play limits. Every value is a first,
// conservative choice: no creation cost was ever logged (the 2026-11-20 22:49 X fill: chassis 0.28 s and driver 0.12 s from queue to completion, no frame
// data), so the build logs traffic.live create_ms and tick_ms for the next run to measure.
inline constexpr int maxWaitingPlay = 2;            // Arbiter in play: pairs still being proved at once
inline constexpr int maxLookPlay = 8;               // Arbiter in play: slots looked at per tick (checks are cheap; one create per tick at most)
inline constexpr double liveRadius = 240.0;         // Demand: a slot within this horizontal distance of the player is in the live stretch (the loaded area's wall is ~250 m: loadedarea notes)
}

// Factory Siting checks the live reference against the authored bay or road join.
inline bool FactoryPose(double dx, double dy, double dz) {
    return std::hypot(dx, dy) <= rules::factoryPoseHorizontal &&
           std::abs(dz) <= rules::factoryPoseVertical;
}

// ---------- 1 Window: when spawning may happen ----------
struct Window { bool open = false, cover = false; const char* why = ""; bool emptyCar = false; };  // emptyCar: seat a driver in play
// Step 2 (2026-12-19): the addon's stored placement state, the hold alone (simple traffic step 1: every car is born at its own spot, so the
// far route states are gone). Changed only through Apply.
enum class Hold : std::uint8_t { Free, Birth };
struct PlaceState { Hold hold = Hold::Free; };
enum class PlaceEvent : std::uint8_t { BornDirect, ReHold, Released, RestoredStaged, RestoredFree };
inline const char* Name(PlaceEvent e) { constexpr const char* n[]{ "born_direct", "re_hold", "released", "restored_staged", "restored_free" }; return n[int(e)]; }
inline const char* Name(Hold h) { constexpr const char* n[]{ "free", "birth" }; return n[int(h)]; }
// The one transition function. false: refused, nothing changed (each caller already checks the same condition; a refusal is a Ledger bug).
inline constexpr bool Apply(PlaceState& s, PlaceEvent e) {
    switch (e) {
    case PlaceEvent::BornDirect: s = { Hold::Birth }; return true;
    case PlaceEvent::ReHold: if (s.hold != Hold::Free) return false; s.hold = Hold::Birth; return true;
    case PlaceEvent::Released: if (s.hold == Hold::Free) return false; s.hold = Hold::Free; return true;
    case PlaceEvent::RestoredStaged: s.hold = Hold::Birth; return true;
    case PlaceEvent::RestoredFree: s.hold = Hold::Free; return true;
    }
    return false;
}  // a release lands asynchronously: only a lasting combination counts
// Playing: open too, for spots the player cannot see (UnseenSpot): a road that lost a car fills again before the next loading screen.
inline Window WindowNow(int screen, bool reset, bool panelCover, bool playing = false) {
    Window w; w.cover = screen >= 2;
    if (!screen) { w.why = "no_screen"; return w; }
    if (screen == 1 && playing) { w.open = true; w.why = "unseen_in_play"; return w; }
    if (!spawnrule::Open(screen, reset)) { w.why = screen == 1 ? "in_play" : "map_without_x"; return w; }
    if (screen == 2 && !panelCover) { w.why = "x_panel_not_covering"; return w; }
    w.open = true; w.why = screen == 3 ? "loading_screen" : "x_panel";
    return w;
}

// In play a car is made only where nobody can see it arrive. exposure: 1 in sight, 2 out of sight, 0 not known yet (asked again).
inline constexpr double unseenNearM = 80.0, unseenFarM = 300.0;  // nearer it would be heard and met at once; farther its cell is not loaded
inline bool UnseenSpot(int exposure, double metres) { return exposure == 2 && metres >= unseenNearM && metres <= unseenFarM; }

// ---------- 2 Census: the one state per pair ----------
// The traffic part of the driving design's Owner Record (planowner::Table, Owner::Traffic). World = a stronger owner (player, job,
// combat) or the world itself (dead, out on the ground); traffic does nothing to it.
enum class Life : int { None, Born, Proving, Driving, Recovering, Broken, World, Retiring, Gone };
inline const char* Name(Life l) { constexpr const char* n[]{ "none", "born", "proving", "driving", "recovering", "broken", "world", "retiring", "gone" }; return n[int(l)]; }
// A real driver is asked for once the car is near enough and the ground under it is loaded (-1: the core cannot say, so ask and see).
inline bool AskForDriver(double distance, double range, int loaded) { return distance <= range && loaded != 0; }
// Census rejects transitions the flow never makes, so a bug shows as a refused change in the Ledger, not as a silent state.
inline bool Allowed(Life from, Life to) {
    if (from == to) return true;
    switch (to) {
    case Life::None: return true;                                             // a slot emptied (reset, save load)
    case Life::Born: return from == Life::None || from == Life::Gone;
    case Life::Proving: return from == Life::Born || from == Life::None;      // None: a pair restored from the save
    case Life::Driving: return from == Life::Proving || from == Life::Recovering || from == Life::None || from == Life::Born;
    case Life::Recovering: return from == Life::Driving || from == Life::Proving;
    // EV-1 (2026-11-07, user: "we cant have empty vehicles"): a pair the world had (driver dead or out) becomes Broken once Health
    // confirms its vehicle empty; Retirement then removes both halves out of sight. World -> Retiring stays refused.
    case Life::Broken: return from != Life::Retiring && from != Life::Gone;
    case Life::World: return from != Life::Retiring && from != Life::Gone;
    case Life::Retiring: return from != Life::Gone && from != Life::World;
    case Life::Gone: return from == Life::Retiring;
    }
    return false;
}
// Census to the Owner Record's traffic metadata (planowner::Life has no World or Gone: those rows are not traffic's).
inline planowner::Life ToOwner(Life l) {
    switch (l) {
    case Life::Born: return planowner::Life::Born; case Life::Proving: return planowner::Life::Proving;
    case Life::Driving: return planowner::Life::Driving; case Life::Recovering: return planowner::Life::Recovering;
    case Life::Broken: return planowner::Life::Broken; case Life::Retiring: return planowner::Life::Retiring;
    default: return planowner::Life::None;
    }
}
// Control the core readers consume (trafficcensusapi.h): 0 held, 1 driving pipeline, 2 world's, 3 retire.
inline int Control(Life l) { return l == Life::Driving ? 1 : l == Life::World ? 2 : (l == Life::Broken || l == Life::Retiring || l == Life::Gone) ? 3 : 0; }

// ---------- 7 Health records (read by Demand and Siting) ----------
// spawnhealth::Store (card HR1): every stage, models and spots, one rule; kept across loads by the generator (card HR2).
using Records = spawnhealth::Store;

// ---------- 3 Demand: a model for a wanted slot ----------
// Your Types first (userSkips: the route/lane vehicle rules and [types] skip), Health's model verdicts second (card DR1):
// a rejected model is left out unless you allowed it or its trial is due; of the rest, the first in the dealt order with odds of at
// least spawnhealth::rules::preferOdds, else the one with the best odds. order: the slot's dealt order (VehicleBase's seeded round).
// Returns 0 with *why when nothing is allowed; a pick names a trial ("health_trial") or low odds ("best_odds_left").
template <class UserSkips>
unsigned Model(const std::vector<unsigned>& order, std::size_t start, UserSkips userSkips, Records& health, const char** why) {
    *why = order.empty() ? "no_vehicle_types" : "every_type_left_out";
    bool healthOnly = false; unsigned best = 0; double bestOdds = -1;
    for (std::size_t k = 0; k < order.size(); ++k) {
        const unsigned id = order[(start + k) % order.size()];
        if (userSkips(id)) continue;
        if (health.ModelRejected(id)) { if (health.ModelTrial(id)) { *why = "health_trial"; return id; } healthOnly = true; continue; }
        const double odds = health.Odds(id);
        if (odds >= spawnhealth::rules::preferOdds) { *why = ""; return id; }
        if (odds > bestOdds) { bestOdds = odds; best = id; }
    }
    if (best) { *why = "best_odds_left"; return best; }
    if (healthOnly) *why = "health_rejected_every_allowed_type";
    return 0;
}

// ---------- 4 Arbiter: which slot first, create now ----------
struct Candidate { int slot = -1; double distance = 0; unsigned coverage = 0; };
// Nearest the player first; equal distance keeps slot order (stable, so the same save fills the same way).
inline void Order(std::vector<Candidate>& c) {
    std::stable_sort(c.begin(),c.end(),[](const Candidate& a,const Candidate& b){
        return a.coverage==b.coverage?a.distance<b.distance:a.coverage<b.coverage;
    });
}
// createLimit: the Arbiter's per-tick create limit (default the design's 1). In flight: rules::maxWaitingCovered under cover, rules::maxWaitingPlay in play.
inline bool MayCreate(const Window& w, int madeThisTick, int waiting, int createLimit = rules::maxCreatePerTick) { return w.open && madeThisTick < createLimit && waiting < (w.cover ? rules::maxWaitingCovered : rules::maxWaitingPlay); }
// The speaker spends one grant on a fleet pair or a driver repair. Completing either operation spends no grant.
// The per-tick create limit for this window: a batch under cover, one at a time in play.
inline int CreateLimit(const Window& w) { return w.cover ? rules::maxCreatePerTickCovered : rules::maxCreatePerTick; }
struct BirthBudget {
    int granted = 0;
    int limit = rules::maxCreatePerTick;   // creates per tick
    bool Admit(const Window& window, bool repair) {
        if (!window.open || (repair && !window.cover && !window.emptyCar) || granted >= limit) return false;
        ++granted;
        return true;
    }
};

// ---------- 4b Live road fill in play (LV-3, 2026-11-20) ----------
// In play the arbiter fills a physical fleet shortfall in the same slot order as the covered fill; the N rings (trafficsight.h) only rank it.
// Its limits are rules::maxWaitingPlay and rules::maxLookPlay above.

// ---------- 5 Siting: the birth pose, or one reason ----------
// Sources only: the field box at the slot (Field Provider), the model's bounds, other vehicles (occupied), Health's spot verdict.
struct Pose { double x = 0, y = 0, z = 0, heading = 0; };
inline const char* VehicleSpacing(const Pose& site, double radius, double halfHeight,
                                 const Pose& other, double otherRadius, double otherHalfHeight) {
    const double dx = other.x - site.x, dy = other.y - site.y;
    if (!(std::fabs(other.z - site.z) < halfHeight + otherHalfHeight)) return nullptr;
    const double clearance = radius + otherRadius;
    if (std::hypot(dx, dy) < clearance) return "another_vehicle_there";
    const double front = dx * std::cos(site.heading) + dy * std::sin(site.heading);
    if (front <= 0 || front >= clearance + radius * rules::departureGapRadii) return nullptr;
    const double side = dy * std::cos(site.heading) - dx * std::sin(site.heading);
    return std::fabs(side) < radius ? "departure_gap_occupied" : nullptr;
}
struct Site { bool ok = false; Pose pose; double floor = 0; bool defaultBox = false; const char* why = ""; };
// The floor of a box under (x, y): its bottom face plane.
inline bool FloorAt(const fieldbox::Box& b, double x, double y, double& z) {
    const auto a = fieldbox::AxesOf(b); if (std::fabs(a.up.z) < .2) return false;   // a box on its side has no floor to stand on
    const auto p0 = fieldbox::World(b, { 0, 0, -b.halfHeight });
    z = p0.z - (a.up.x * (x - p0.x) + a.up.y * (y - p0.y)) / a.up.z; return std::isfinite(z);
}
// Simple traffic step 1 (2026-12-19): the spot's height is the route's own. Inside its tile box: that box's floor plane; otherwise (no box,
// or a lane point the picked tile does not hold) the lane point's height. A height source only, never a refusal: the box no longer decides.
// 2026-12-26: a box floor far from the lane counts only where there is ground at that height (ground(z)). One box lay 27 m below its road and a
// car was made there; another was 7 m below a line that itself hangs above the ground, and was right.
inline constexpr double kBoxOffLane = 4.0;
template <class Ground> Site SimpleSite(bool haveBox, const FvoFieldBoxV1& raw, Pose lane, double originAbove, Ground&& ground) {
    Site r; r.pose = lane;
    if (!std::isfinite(lane.x) || !std::isfinite(lane.y) || !std::isfinite(lane.z) || !std::isfinite(lane.heading)) { r.why = "invalid_lane_point"; return r; }
    r.floor = lane.z; r.why = "lane_point_height";
    fieldbox::Box b; double floor = 0;
    if (haveBox && fieldboxapi::ToBox(raw, b) && FloorAt(b, lane.x, lane.y, floor) &&
        std::fabs(fieldbox::Local(b, { lane.x, lane.y, floor }).y) <= b.halfLength + .01 &&
        (std::fabs(floor - lane.z) <= kBoxOffLane || ground(floor))) {
        r.floor = floor; r.defaultBox = fieldboxapi::IsDefault(raw); r.why = r.defaultBox ? "default_box_floor" : "authored_box_floor";
    }
    r.pose.z = r.floor + originAbove + rules::dropMargin;
    r.ok = true;
    return r;
}

// ---------- 7 Health: the pair verdict and its control ----------
struct ObservedWait {
    unsigned long long at=0, elapsed=0;
    void Observe(bool waiting,bool play,unsigned long long now) {
        if(!waiting){*this={};return;}
        if(!play){at=0;return;}
        if(at&&now>at)elapsed+=std::min<unsigned long long>(now-at,rules::maxObservedWaitMs);
        at=now;
    }
};
// A seat signal may disappear in the same frame as the cell. Only a
// continuously observed local dismount transfers a traffic car to the world.
inline bool GroundExit(ObservedWait& wait,bool missingSeat,bool models,bool body,bool standing,
                       bool local,bool play,unsigned long long now){
    wait.Observe(missingSeat && models && body && standing && local,play,now);
    return wait.elapsed>=2500;
}
inline bool SeatAttemptSpent(int reply,bool pending) {return !pending&&reply!=-3&&reply!=1;}
enum class Verdict : int { Proving, Healthy, Recovering, Broken, World };
inline bool UncontrolledDescent(double side, double drop, unsigned long long ms) {
    if (ms < rules::fallSampleMinMs || ms > rules::fallSampleMaxMs) return false;
    const double seconds = ms * 0.001;
    return side <= rules::uncontrolledSideSpeed * seconds && drop >= rules::uncontrolledDownSpeed * seconds;
}
// A map floor may belong to the deck above an authored road. Require a real
// descent before treating that floor discrepancy as a terminal fault.
inline bool FellThroughWorld(bool belowMappedFloor, bool deepBelowBirth, bool descending) {
    return deepBelowBirth || (belowMappedFloor && descending);
}
// Relocation (notes/RELOCATION_DOER_AND_COMMUNICATOR_20261120.md): a pair that is being relocated gets no fall verdict from distance or
// descent; once its receipt says applied, the fall baseline is the destination instead of the birth height.
inline bool DeepBelowBase(bool haveBase, double baseZ, double z) { return haveBase && z < baseZ - rules::fellBelow; }
// Health only. Require both maps and the remembered lane to agree. Never use
// this test to snap a vehicle to the nearest road or another level.
struct BuriedRestore {
    unsigned long long at=0;
    double x=0,y=0,z=0;
    bool Observe(bool eligible,unsigned long long now,double px,double py,double pz,
                 double xy,double dz,int floors,double nav,double baked){
        if(!eligible||!now||(floors&3)!=3||!std::isfinite(nav)||!std::isfinite(baked)||
           !std::isfinite(px)||!std::isfinite(py)||!std::isfinite(pz)||!std::isfinite(dz)||
           !(xy>=0&&xy<=8)||dz>=-2*rules::fellBelowFloor||
           std::min(nav,baked)-pz<=rules::fellBelowFloor){at=0;return false;}
        if(!at||now<at||now-at>2000||std::hypot(px-x,py-y,pz-z)>0.5){
            at=now;x=px;y=py;z=pz;return false;
        }
        return now-at>=250;
    }
};
inline bool JudgeFall(bool relocating, bool belowMappedFloor, bool deepBelowBase, bool descending) { return !relocating && FellThroughWorld(belowMappedFloor, deepBelowBase, descending); }
inline const char* Name(Verdict v) { constexpr const char* n[]{ "proving", "healthy", "recovering", "broken", "world" }; return n[int(v)]; }
struct Facts {
    bool taken = false, dead = false, outOnGround = false, fighting = false;   // the world's
    bool gaveUp = false;                                                       // the car itself could not be made or found
    bool bad = false; bool badWaitOver = false;                                // a driving car that went wrong; waited long enough
    const char* fault = nullptr;                                               // a fact seen at a step: no body, fell, floating
    bool spotFailed = false;                                                   // ST-C: failed two imperceptible spot tests (core FVO_SpotTestV1)
    bool misplaced = false;                                                    // ST-A3: off its lane or tipped at the arrival settle check
    bool canRejoin = false; // an owned fleet chassis, not stock or a world-owned actor
    const char* badWhy = nullptr;                                              // PF-1: which self-report made a driving pair bad (null: the core record)
};
// SR-3 Demand: a new pair only when its route has trip room left beyond the pairs of that route still being proved. left < 0: unknown
// (no limit applied).
inline bool RouteHasRoom(int left, int provingSameRoute) { return left < 0 || provingSameRoute < left; }
struct Judgement { Verdict verdict = Verdict::Proving; Life life = Life::Proving; const char* why = ""; };
inline Judgement Judge(const Facts& f) {
    if (f.taken) return { Verdict::World, Life::World, "taken_by_the_player" };
    if (f.dead) return { Verdict::World, Life::World, "driver_dead" };
    if (f.fighting) return { Verdict::World, Life::World, "in_a_fight" };
    if (f.outOnGround) return { Verdict::World, Life::World, "driver_out_on_the_ground" };
    if (f.gaveUp) return { Verdict::Broken, Life::Broken, "gave_up" };
    if (f.fault) return { Verdict::Broken, Life::Broken, f.fault };
    if (f.canRejoin && (f.misplaced || f.spotFailed || f.bad))
        return { Verdict::Recovering, Life::Recovering, f.misplaced ? "rejoin_misplaced" :
            f.spotFailed ? "rejoin_spot" : f.badWhy ? f.badWhy : "rejoin_lane" };
    if (f.spotFailed) return { Verdict::Broken, Life::Broken, "failed_spot_test" };
    if (f.misplaced) return { Verdict::Broken, Life::Broken, "misplaced_at_arrival" };
    if (f.bad) return f.badWaitOver ? Judgement{ Verdict::Broken, Life::Broken, f.badWhy ? f.badWhy : "did_not_recover" } : Judgement{ Verdict::Recovering, Life::Recovering, f.badWhy ? f.badWhy : "recovering" };
    return { Verdict::Healthy, Life::Driving, "healthy" };
}

// What a pair still waits for, in the order the flow needs it (Ledger: a wait always names its reason).
inline const char* Waiting(bool vehicleModel, bool driverModel, bool body, bool aboard, bool sitting) {
    return !vehicleModel ? "no_vehicle_model" : !driverModel ? "no_driver_model" : !body ? "no_physics_body" : !aboard ? "not_aboard" : !sitting ? "not_sitting" : "waiting_release";
}

// ---------- 9 Retirement: the only remover ----------
// Never a pair the world owns; only under cover or out of sight.
struct Removal { bool now = false; const char* why = ""; };
inline bool QueueFallRetirement(Verdict verdict, Life life, bool uncontrolled, bool queued, bool playerTook) {
    return verdict == Verdict::Broken && life != Life::World && uncontrolled && !queued && !playerTook;
}
// A confirmed fall may separate a pair from the player vertically. Sight is evaluated separately.
inline double RetirementDistance(double horizontal, double vertical, bool fell) {
    return fell ? std::hypot(horizontal, vertical) : horizontal;
}
inline bool DeepFallCandidate(bool fell, double depth, double notice) {
    return fell && std::isfinite(depth) && std::isfinite(notice) && notice > 0 && depth >= notice;
}
inline bool BelowBakedTerrain(bool known, double terrainZ, double modelZ) {
    return known && std::isfinite(terrainZ) && std::isfinite(modelZ) &&
           terrainZ - modelZ >= rules::undergroundClearance;
}
inline Removal MayRemove(bool worldOwned, bool cover, bool unseen) {
    if (worldOwned) return { false, "world_owns_it" };
    if (cover) return { true, "under_cover" };
    if (unseen) return { true, "out_of_sight" };
    return { false, "waiting_unseen" };
}
enum class PopulationAction { FleetBirth, DriverRepair, Retirement, FleetPath, StockDriver };
struct PopulationRequest {
    PopulationAction action;
    Window window{};
    bool worldOwned=false, unseen=false, worldComplete=true, sited=true, profileHasRoom=true;
};
inline Removal ArbitratePopulation(const PopulationRequest& request, BirthBudget* budget=nullptr) {
    if (request.action == PopulationAction::Retirement)
        return MayRemove(request.worldOwned, request.window.cover, request.unseen);
    if (request.action == PopulationAction::FleetPath)
        return request.worldOwned ? Removal{false, "world_owns_it"} :
               !request.sited ? Removal{false, "no_committed_path"} : Removal{true, "fleet_path_granted"};
    if (!request.window.open) return {false, request.window.why};
    if (request.action == PopulationAction::FleetBirth) {
        if (!request.profileHasRoom) return {false, "traffic_profile_full"};
        if (!request.worldComplete) return {false, "world_vehicle_list_incomplete"};
        if (!request.sited) return {false, "field_or_spacing_refused"};
    }
    if (!budget || !budget->Admit(request.window, request.action == PopulationAction::DriverRepair))
        return {false, "birth_budget_or_window"};
    return {true, "birth_granted"};
}
// Simple traffic step 2 (2026-12-19, E2): is one half of a pair unseen? beyond = past the notice distance; exposure 2 = the rays
// find the line of sight blocked (the standing rule). driverSeen = the engine's visibility mask on the pair's driver (1 seen, 0 hidden,
// -1 unknown). E2 is used only to refuse (design table): a seen driver keeps the pair even when the rays say hidden. A hidden driver
// never frees a car by itself: the hull can stand past a corner the driver is behind.
struct Unseen { bool yes = false; const char* rule = ""; };
inline Unseen HalfUnseen(bool hasModel, bool beyond, int driverSeen, int exposure) {
    if (!hasModel) return { true, "no_model" };
    if (!beyond) return { false, "near" };
    if (driverSeen == 1) return { false, "driver_seen" };
    if (exposure == 2) return { true, "far_and_out_of_sight" };
    return { false, "far_in_sight_or_unknown" };
}

// ---------- 10 Ledger: one line per window ----------
struct Tally {
    int made = 0, kept = 0, empty = 0, retired = 0; std::map<std::string, int> refused;
    void Refuse(const char* why) { ++refused[why ? why : "unknown"]; }
    void Clear() { *this = Tally{}; }
    // "made=2 kept=10 empty=3 retired=1 refused=no_field_box:2,another_vehicle_there:1"
    int Line(char* out, std::size_t n) const {
        int w = std::snprintf(out, n, "made=%d kept=%d empty=%d retired=%d refused=", made, kept, empty, retired);
        bool first = true;
        for (const auto& [k, v] : refused) { if (w < 0 || std::size_t(w) >= n) break; w += std::snprintf(out + w, n - std::size_t(w), "%s%s:%d", first ? "" : ",", k.c_str(), v); first = false; }
        if (first && w >= 0 && std::size_t(w) < n) w += std::snprintf(out + w, n - std::size_t(w), "none");
        return w;
    }
};
}
