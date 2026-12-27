#include "healthlogic.h"
#include "farrail.h"
// Spawn flow v3 (src/traffic/spawnflow.h): each step alone, then the flow cases from notes/SPAWN_FLOW_20261106.html.
// Offline logic only: never proof of behaviour in game.
#include "near_far_handoff.h"
#include "../src/far_driver_proxy.h"
#include "vehicle_hold_rules.h"
#include "traffic/spawnflow.h"
#include "traffic/continuity.h"
#include "traffic/leaderrule.h"
#include "traffic/retiringrecord.h"
#include "handoff.h"
#include <thread>
#include "traffic/roadclearance.h"
#include "tilebox.h"
#include "spawnrule.h"
#include <cstdio>
#include <cmath>
#include <string>
#include <cstring>
static int failed = 0, checks = 0;
static void Check(bool ok, const char* what) { ++checks; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++failed; }
static bool Near(double a, double b, double e = .05) { return std::fabs(a - b) <= e; }
using namespace spawnflow;

static const auto groundThere = [](double) { return true; };
static FvoFieldBoxV1 FlatBox(double cz, double w = 10, double h = 5, std::uint32_t faces = 1) {
    FvoFieldBoxV1 f; f.version = 2; f.cx = 0; f.cy = 20; f.cz = cz + h / 2; f.halfWidth = w / 2; f.halfLength = 20; f.halfHeight = h / 2; f.faces = faces; return f;
}

int main() {
    {
        using namespace trafficcontinuity;
        ObservedWait exit;
        for(unsigned i=1;i<=12;++i)
            Check(!GroundExit(exit,true,true,i%2==0,true,i%2==1,true,1000*i),"streaming seat loss stays managed");
        for(unsigned i=13;i<=17;++i)GroundExit(exit,true,true,true,true,true,true,1000*i);
        Check(exit.elapsed>=2500 && !GroundExit(exit,false,true,true,true,true,true,18000),"confirmed dismount and reseat");
        Progress leader;leader.queuedUntil=9000;
        bool requested=false;
        for(unsigned i=1;i<=8;i++)requested=leader.Stalled(i*1000,1,2,3,true);
        Check(requested && !leader.Stalled(8500,1,7,3,true),"queued leader gets an early recovery request until movement");
        Check(!leader.Stalled(8700,1,7,3,false),"traffic hold resets the timer");
        const Pose foot{0,0,0,0},car{10,0,-3.5,0};
        auto previous=car;
        for(int i=1;i<=6;i++){
            auto sample=MergePoint(Pose{0,4.*i,0,0},foot,car,4.*i);
            Check(sample.y>previous.y && std::fabs(sample.x-previous.x)<=2.51 && sample.x<=previous.x,
                  "ramp rejoin moves forward instead of targeting a perpendicular point");
            previous=sample;
        }
        Check(previous.x==0 && previous.z==0 && previous.y==24,"merge continues on original lane");
        const spawnflow::Pose rear{0,-4,0,0},mid{0,0,0,0},steep{0,4,5,0},front{0,4,0,0};
        Check(SiteCost(rear,mid,front,8)<SiteCost(rear,mid,steep,0),"siting prefers a nearby stable lane span");
        Check(SiteCost(rear,mid,front,0)<SiteCost(rear,mid,front,4),"siting retains stable seed");
        std::map<unsigned,int> working{{0xFF10001D,1},{0xFF10001C,2}};
        const auto snapshot=working;
        Check(FreshBirth(working,0xFF10001D) && working.size()==1 && working.contains(0xFF10001C) &&
              snapshot.size()==2 && !FreshBirth(working,0),"fresh ID cannot restore a stale journey or modify snapshot");
        spawnflow::Facts f; f.canRejoin=true; f.misplaced=true;
        Check(spawnflow::Judge(f).verdict==spawnflow::Verdict::Recovering,"misplaced vehicle keeps its identity");
        f.misplaced=false; f.bad=f.badWaitOver=true;
        Check(spawnflow::Judge(f).verdict==spawnflow::Verdict::Recovering,"off-path remains in recovery after timeout");
        f.taken=true;
        Check(spawnflow::Judge(f).verdict==spawnflow::Verdict::World,"player takeover outranks recovery");
        f.taken=false;f.fault="no_physics_body";
        Check(spawnflow::Judge(f).verdict==spawnflow::Verdict::Broken,"no body retains native safety guards");
        Progress p;bool stuck=false;
        for(unsigned i=1;i<=20;++i)stuck=p.Stalled(1000*i,double(i%2),0,0,true);
        Check(stuck && !p.Stalled(21000,8,0,0,true),"oscillation detected and actual motion clears timer");
        Check(!p.Stalled(50000,8,0,0,true)&&!p.Stalled(51000,8,0,0,false),"pause and holds cannot cause recovery");
        Check(DeckGap(0,-87,-167,true,4)==0 && DeckGap(0,-87,-90,true,4)==2 && DeckGap(2,-87,0,false,4)==2,"avoid a sudden switch to lower deck");
    }
    // R2: leaders
    Check(leaderrule::Decide(false,false)==leaderrule::Skip::None, "R2 healthy released car leads");
    Check(leaderrule::Decide(true,true)==leaderrule::Skip::NotReleased, "R2 held wins over broken");
    Check(leaderrule::Decide(false,true)==leaderrule::Skip::Broken, "R2 broken car is not a leader");
    // Placement (simple traffic step 1): the stored state is the hold alone, changed by one transition function
    { using namespace spawnflow; PlaceState s;
      Check(Apply(s,PlaceEvent::BornDirect)&&s.hold==Hold::Birth, "P2 birth: held");
      Check(Apply(s,PlaceEvent::Released)&&s.hold==Hold::Free, "P2 release frees it");
      Check(!Apply(s,PlaceEvent::Released), "P2 releasing a free pair is refused");
      Check(Apply(s,PlaceEvent::ReHold)&&s.hold==Hold::Birth&&!Apply(s,PlaceEvent::ReHold), "P2 restored-in-air re-hold only from free");
      Check(Apply(s,PlaceEvent::RestoredFree)&&s.hold==Hold::Free, "P2 restore free");
      Check(Apply(s,PlaceEvent::BornDirect)&&s.hold==Hold::Birth, "P2 a new birth overwrites everything");
      int refusedChanged=0;
      for(int h=0;h<2;++h)for(int e=0;e<5;++e){PlaceState x{Hold(h)};const PlaceState y=x;
          if(!Apply(x,PlaceEvent(e))&&x.hold!=y.hold)++refusedChanged;}
      Check(refusedChanged==0, "P2 every refused transition leaves the state unchanged (10 cases)"); }
    BuriedRestore restore{};
    const auto sample=[&](unsigned ms,bool covered=true,int flags=3,double z=-60,double xy=2,double lane=-60){
        return restore.Observe(covered,ms,1,2,z,xy,lane,flags,0,2);
    };
    Check(!sample(100)&&!sample(120)&&!sample(420,false)&&!sample(500),"cover loss cancels burial proof");
    Check(!sample(800,true,1)&&!sample(1100,true,2),"single floor cannot prove burial");
    Check(!sample(1400,true,3,-60,12)&&!sample(1800,true,3,-60,1,0),"unrelated road and lower lane protected");
    Check(!sample(2100)&&!sample(2400,true,3,-70)&&!sample(5000)&&sample(5300),"stationary buried restore needs two recent samples");
    Check(!sample(5700,true,3,NAN)&&!sample(6100,true,3,-2),"invalid and normal positions protected");
    {
        using spawnrule::RetirementCurrent;
        Check(!spawnrule::ProvenCover(2,false)&&!spawnrule::ProvenCover(1,true)&&!spawnrule::ProvenCover(0,true),"plain map, play and unready world are not covered");
        Check(!RetirementCurrent(2,1,false,true,1)&&!RetirementCurrent(3,1,false,true,1),"cover-to-play needs a fresh play check");
        Check(!RetirementCurrent(1,2,false,false,25)&&!RetirementCurrent(1,0,false,false,25),"menu transition cannot hide models");
        Check(RetirementCurrent(1,1,false,true,20)&&!RetirementCurrent(1,1,false,true,350),"play grant only while fresh");
        Check(!RetirementCurrent(1,1,false,false,10),"photo mode holds live removal");
        Check(RetirementCurrent(1,2,true,false,800)&&RetirementCurrent(3,3,false,false,700),"real cover still permits retirement");
    }
    using Preparation=spawnrule::Preparation;
    constexpr auto limit=spawnrule::kResetLimitMs;
    Check(spawnrule::DecidePreparation(true,true,false,50000)==Preparation::Filling,
        "the editor's old cutoff cannot close an active preparation");
    Check(spawnrule::DecidePreparation(true,false,true,limit-1)==Preparation::Settling,
        "nearby handoffs can hold preparation within the same deadline");
    Check(spawnrule::DecidePreparation(true,true,true,limit)==Preparation::TimedOut,
        "admission and settling both use one hard deadline");
    Check(spawnrule::DecidePreparation(true,false,false,100)==Preparation::Complete &&
        spawnrule::DecidePreparation(false,true,true,100)==Preparation::CoverLost,
        "preparation publishes distinct completion and cover-loss results");
    Check(!spawnrule::IsPreparation(0)&&spawnrule::IsPreparation(int(Preparation::Filling)),
        "the editor recognizes new status values and retains the legacy path");
    Check(retiringrecord::RecoveryBaseMatches(0x6001111,0x6001111,0x6002222)&&
        !retiringrecord::RecoveryBaseMatches(0x6001111,0x6002222,0x6002222)&&
        !retiringrecord::RecoveryBaseMatches(0x6001111,0,0x6002222),
        "late Census evidence requires an observed exact base for an identified saved vehicle");
    Check(retiringrecord::RecoveryBaseMatches(0,0x6002222,0x6002222)&&
        retiringrecord::RecoveryBaseMatches(0,0xFE001111,0x6002222)&&
        !retiringrecord::RecoveryBaseMatches(0,0x6001111,0x6002222),
        "late Census keeps the old base-less compatibility rules");
    spawnflow::PopulationRequest parked{spawnflow::PopulationAction::Retirement};
    parked.window.cover=true;parked.worldOwned=true;
    Check(!spawnflow::ArbitratePopulation(parked).now,"covered parked cleanup cannot hide a reserved or protected chassis");
    parked.worldOwned=false;parked.window.cover=false;parked.unseen=false;
    Check(!spawnflow::ArbitratePopulation(parked).now,"parked cleanup without concealment waits on the same arbiter");
    parked.unseen=true;
    Check(spawnflow::ArbitratePopulation(parked).now,"an unprotected concealed parked duplicate can receive a retirement grant");

    using Phase=handoff::Phase;
    handoff::Progress handoff;
    Check(handoff.Observe(false,true,true,true,true,true,9)==Phase::Seat,"handoff requires the actual seat even when later evidence exists");
    Check(handoff.Observe(true,false,true,true,true,true,9)==Phase::Package,"handoff waits for package confirmation");
    Check(handoff.Observe(true,true,false,true,true,true,9)==Phase::Binding,"handoff waits for controller binding");
    Check(handoff.Observe(true,true,true,true,false,false,9)==Phase::Binding,"handoff waits for a valid baseline observation");
    Check(handoff.Observe(true,true,true,true,true,false,9)==Phase::Release,"a staged chassis can release before its first dynamic step");
    handoff.beforeRelease=9;
    Check(handoff.Observe(true,true,true,false,true,true,9)==Phase::Physics,"a step from before release does not confirm driving");
    Check(handoff.Observe(true,true,true,false,true,false,10)==Phase::Physics,"a stale step does not confirm driving");
    Check(handoff.Observe(true,true,true,false,true,true,10)==Phase::Driving,"a fresh later step confirms driving");
    Check(handoff.Observe(false,true,true,false,true,true,11)==Phase::Seat,"loss of seat evidence sends a pending handoff back to seat proof");

    struct Pedals { float steer=0,accel=0,brake=0;bool boost=false,vert=false; bool direct=false; };
    handoff::WheelMailbox<Pedals> mailbox;
    std::atomic<bool> done=false, coherent=true;
    mailbox.Publish(12,{0,0,0,true,false},1);
    std::thread writer([&] {
        for(unsigned i=1;i<20000;++i)mailbox.Publish(12,{float(i),float(i),float(i),true,false},i+1);
        done=true;
    });
    do {
        Pedals read;std::uint64_t authority=0;
        if(mailbox.Read(12,read,authority)&&
           (read.steer!=read.accel||read.accel!=read.brake||!read.boost||read.vert||read.brake!=float(authority-1)))
            coherent=false;
    } while(!done);
    writer.join();
    Check(coherent,"wheel reader never sees a mixed command or authority");
    mailbox.Clear();
    Pedals read;std::uint64_t authority=0;
    Check(!mailbox.Read(12,read,authority),"a cleared pilot cannot return an old wheel frame");
    const auto lease = handoff::wheelGeneration.load();
    mailbox.PublishAdmitted(12,{0,.5f,0,false,false,true},{true,lease});
    Check(mailbox.Read(12,read,authority) && read.direct,"direct steering arrives with its command");
    Check(mailbox.Read(12,read,authority) && handoff::WheelGrantCurrent(authority) && read.accel == .5f,
          "an admitted handoff uses the shared wheel publisher");
    ++handoff::wheelGeneration;
    Check(!handoff::WheelGrantCurrent(lease), "a handoff revocation invalidates an in-flight wheel grant");
    mailbox.PublishAdmitted(12,{0,.5f,0,false,false},{true,lease});
    Check(!mailbox.Read(12,read,authority), "a revoked grant cannot republish a wheel command");
    mailbox.PublishAdmitted(12,{0,.5f,0,false,false},{true,0});
    Check(mailbox.Read(12,read,authority) && handoff::WheelGrantCurrent(authority) && read.accel == .5f,
          "other owners use the same publisher without a revocable grant");
    mailbox.PublishAdmitted(12,{0,.5f,0,false,false},{false,0});
    Check(!mailbox.Read(12,read,authority), "a denied handoff clears the existing wheel command");

    Check(spawnrule::Presentation(false,true,true,false)==2 &&
        spawnrule::Open(spawnrule::Presentation(false,true,true,false),true),
        "the running photo editor Start/Swap panel opens the same covered birth window");
    Check(spawnrule::Presentation(false,true,false,false)==1 && !spawnrule::Open(1,true) &&
        spawnrule::Presentation(false,false,true,false)==0 && spawnrule::Presentation(true,false,true,false)==3,
        "ordinary play stays closed and the native loading cover has precedence");
    using RoadResult = FvoRoadClearance;
    const FvoRoadSiteV1 roadSite{-1, 0, 5, 0, 8, 6};
    roadclearance::Range roadCells{};
    Check(roadclearance::Cells(roadSite, roadCells) && roadCells.left == -1 && roadCells.right == 0 &&
        roadCells.bottom == -1 && roadCells.top == 0, "road clearance covers the adjacent exterior cells across coordinate zero");
    {
        FvoRoadSiteV1 nearEdge{92,50,0,0,3,2};roadclearance::Range east{},west{};
        const bool eastValid=roadclearance::Cells(nearEdge,east,3);nearEdge.heading=3.14159265358979;
        Check(eastValid&&roadclearance::Cells(nearEdge,west,3)&&east.right==1&&west.right==0,
            "an adjacent cell is required for a departure toward it and avoided when the verified footprint stays inside");
    }
    const auto clear = [] { return RoadResult::Clear; };
    const auto attached = [](int, int) { return RoadResult::Clear; };
    const auto savedSeatless = [&] {
        return VehicleSpacing({roadSite.x, roadSite.y, roadSite.z, roadSite.heading}, 8, 6, {19, 0, 5}, 8, 6)
            ? RoadResult::Occupied : RoadResult::Clear;
    };
    Check(roadclearance::Verify(roadCells, savedSeatless, attached) == RoadResult::Occupied,
        "persistent seatless vehicle blocks the departure gap without a Census row");
    Check(roadclearance::Verify(roadCells, [] { return RoadResult::Unknown; }, attached) == RoadResult::Unknown,
        "an incomplete saved-vehicle scan cannot prove an empty road");
    Check(roadclearance::Verify(roadCells, clear, [](int x, int y) {
        return x == 0 && y == 0 ? RoadResult::Unknown : RoadResult::Clear;
    }) == RoadResult::Unknown, "one unobserved exterior cell defers the birth");
    Check(roadclearance::Verify(roadCells, clear, attached) == RoadResult::Clear &&
        roadclearance::Verify(roadCells, savedSeatless, attached) == RoadResult::Occupied,
        "the same site can change from clear at grant to occupied before commit");
    const FvoRoadProofV1 roadProof{roadSite, 1, 1000};
    FvoTrafficBirthV1 birth{FvoBirthSource::Fleet, FvoBirthWindow::Panel, 1, 1, 0, 2, 0, -1, 0, 5, 0};
    Check(roadclearance::Matches(roadProof, birth) &&
        roadclearance::Fresh(roadProof.at, 1250, roadclearance::ProofMs(false)) &&
        !roadclearance::Fresh(roadProof.at, 1251, roadclearance::ProofMs(false)) &&
        !roadclearance::Fresh(roadProof.at, 999, roadclearance::ProofMs(false)), "road receipts are time-bound and reject clock reversal");
    birth.heading = 1;
    Check(!roadclearance::Matches(roadProof, birth), "a road receipt does not transfer to a different birth pose");

    ObservedWait readiness;
    readiness.Observe(true,true,1000);
    readiness.Observe(true,true,2000);
    readiness.Observe(true,false,3000);
    readiness.Observe(true,true,45000);
    Check(readiness.elapsed==1000,"readiness waits count live samples and exclude time spent paused");
    readiness.Observe(false,true,46000);
    Check(readiness.elapsed==0,"readiness resets when its prerequisite returns or the pair leaves its observation range");
    Check(!SeatAttemptSpent(0,true)&&!SeatAttemptSpent(1,false)&&!SeatAttemptSpent(-3,false)&&
          SeatAttemptSpent(0,false)&&SeatAttemptSpent(2,false),"seat retry budget excludes queued, linked-only and out-of-reach replies");
    std::vector<Candidate> distributed{{1,1,4},{4,90,1},{2,12,2},{0,1,0},{6,200,3}};
    Order(distributed);
    Check(distributed[0].slot==0&&distributed[1].slot==4&&distributed[2].slot==2&&distributed[3].slot==6,
          "kilometre arbiter: broad coverage precedes a nearby infill");
    Check(RetirementDistance(10, -500, true) > 350 && RetirementDistance(10, -500, false) == 10,
          "FI-5: vertical distance applies only to a confirmed fall");
    Check(RetirementDistance(10, -25, true) < 350 && !MayRemove(false, false, false).now,
          "FI-5: near or visible traffic still waits");
    Check(DeepFallCandidate(true, 500, 350) && !DeepFallCandidate(false, 500, 350) &&
          !DeepFallCandidate(true, 20, 350) && !DeepFallCandidate(true, -500, 350) &&
          !DeepFallCandidate(true, 500, 0), "FF-3: only a confirmed fall currently deep below the player is eligible");
    Check(MayRemove(false, true, false).now && !MayRemove(true, true, true).now,
          "FF-3: both loaded halves must be unseen unless covered and the pair is traffic-owned");
    Check(BelowBakedTerrain(true, 12, -188) && !BelowBakedTerrain(true, 12, -187) &&
          !BelowBakedTerrain(false, 12, -1000) && !BelowBakedTerrain(true, NAN, -1000),
          "RU-1: terrain must be measured and deep below it is distinct from shallow or unknown");
    const bool undergroundCar=BelowBakedTerrain(true, 12, -400);
    Check(MayRemove(false, false, undergroundCar && BelowBakedTerrain(true, 8, -380)).now &&
          !MayRemove(false, false, undergroundCar && BelowBakedTerrain(true, 8, 7)).now &&
          !MayRemove(true, false, undergroundCar).now,
          "RU-1: both underground models may retire without camera evidence, a surfaced driver or World ownership still blocks");
    Check(UncontrolledDescent(0.2, 75, 1000) && !UncontrolledDescent(12, 33, 1000) &&
          !UncontrolledDescent(0, 12, 1000) && !UncontrolledDescent(0, 300, 3000) &&
          !UncontrolledDescent(0, 100, 100), "FF-5: observed free fall is distinct from road, normal descent and stale or brief samples");
    Check(!FellThroughWorld(true,false,UncontrolledDescent(0,0,1000)),
          "stacked deck replay: a stationary pair below a map floor is not a fall");
    Check(FellThroughWorld(true,false,UncontrolledDescent(0,40,1000)),
          "a fresh fast descent below the map floor confirms a fall");
    Check(FellThroughWorld(false,true,false),
          "keep the deep displacement proof if map evidence is missing");
    Check(QueueFallRetirement(Verdict::Broken, Life::Driving, true, false, false) &&
          !QueueFallRetirement(Verdict::Broken, Life::Driving, true, true, false),
          "RF-1: a confirmed fall queues job cleanup once");
    Check(!QueueFallRetirement(Verdict::Recovering, Life::Driving, true, false, false) &&
          !QueueFallRetirement(Verdict::Broken, Life::Driving, false, false, false) &&
          !QueueFallRetirement(Verdict::Broken, Life::World, true, false, false) &&
          !QueueFallRetirement(Verdict::Broken, Life::Driving, true, false, true),
          "RF-1: uncertain, recoverable and player or World-owned pairs cannot queue fall cleanup");
    Check(QueueFallRetirement(Verdict::Broken, Life::Driving, true, false, false) &&
          !MayRemove(false, false, false).now && MayRemove(false, false, true).now,
          "RF-1: a fall can release the job while removal still waits for visibility");
    // 1 Window
    Check(WindowNow(3, false, false).open, "window: loading screen is open");
    Check(WindowNow(2, true, true).open && WindowNow(2, true, true).cover, "window: X panel is open and covered");
    Check(!WindowNow(2, false, false).open, "window: the plain local map is closed");
    Check(!WindowNow(1, true, false).open && !std::strcmp(WindowNow(1, true, false).why, "in_play"), "window: never in play");
    for (bool preparing : {false,true}) for (bool panel : {false,true}) {
        Check(!WindowNow(1, preparing, panel).open, "play never admits road births");
        Check(WindowNow(2, preparing, panel).open==(preparing && panel), "panel requires both preparation and cover");
        Check(WindowNow(3, preparing, panel).open, "loading cover is independent of panel");
    }
    Check(MayCreate(Window{true, false, "diagnostic"}, 0, rules::maxWaitingPlay - 1) && !MayCreate(Window{true, false, "diagnostic"}, 0, rules::maxWaitingPlay), "arbiter (uncovered): smaller waiting cap in play");
    {   const auto w = Window{true, false, "diagnostic"};   // DW-2: the global live pause is gone; the arbiter's per-tick limit is a parameter, the in-flight cap is the rule
        Check(MayCreate(w, 0, 0) && !MayCreate(w, 1, 0) && MayCreate(w, 3, 0, 4) && !MayCreate(w, 4, 0, 4) && !MayCreate(w, 0, rules::maxWaitingPlay, 4), "arbiter: in play one create per tick by default, more only when the caller raises the limit; the in-flight cap stays rules::maxWaitingPlay");
        BirthBudget b; b.limit = 3; Check(b.Admit(w, false) && b.Admit(w, false) && b.Admit(w, false) && !b.Admit(w, false), "arbiter: the birth budget follows its per-tick limit"); }
    {   const auto play = WindowNow(1, false, false, true);
        Check(play.open && !play.cover && CreateLimit(play) == 1 && !MayCreate(play, 1, 0) && MayCreate(play, 0, 1) && !MayCreate(play, 0, rules::maxWaitingPlay), "play: one unseen car at a time, two on the way at most");
        Check(UnseenSpot(2, 150) && !UnseenSpot(1, 150) && !UnseenSpot(0, 150) && !UnseenSpot(2, 60) && !UnseenSpot(2, 400), "play: only out of sight, not close, and where the ground is loaded"); }
    const auto loading = WindowNow(3, false, false);
    const auto panel = WindowNow(2, true, true);
    BirthBudget repairFirst, fleetFirst, play;
    Check(repairFirst.Admit(loading, true) && !repairFirst.Admit(loading, false), "birth arbiter: repair and fleet share the loading tick's grant");
    Check(fleetFirst.Admit(panel, false) && !fleetFirst.Admit(panel, true), "birth arbiter: fleet and repair share the X tick's grant");
    Check(!play.Admit(WindowNow(2, false, false), false) && !play.Admit(WindowNow(1, false, false), true) && play.granted == 0,
          "birth arbiter: closed windows never spend the grant");
    const auto diagnostic = Window{true, false, "diagnostic"};  // a synthetic uncovered window
    Check(!play.Admit(diagnostic, true) && play.Admit(diagnostic, false), "birth arbiter: a synthetic uncovered window is for fleet requests only");
    PopulationRequest fleetRequest{PopulationAction::FleetBirth,panel};
    BirthBudget population;
    fleetRequest.profileHasRoom=false;
    Check(!ArbitratePopulation(fleetRequest,&population).now&&population.granted==0,"population: full traffic profile blocks a chassis");
    fleetRequest.profileHasRoom=true;fleetRequest.worldComplete=false;
    Check(!ArbitratePopulation(fleetRequest,&population).now&&population.granted==0,"population: an incomplete vehicle list blocks siting");
    fleetRequest.worldComplete=true;fleetRequest.sited=false;
    Check(!ArbitratePopulation(fleetRequest,&population).now&&population.granted==0,"population: the field and spacing must accept the pose");
    fleetRequest.sited=true;
    Check(ArbitratePopulation(fleetRequest,&population).now,"population: an allowed birth spends the shared grant");
    PopulationRequest existingVehicle{PopulationAction::FleetPath};
    Check(ArbitratePopulation(existingVehicle, &population).now, "population: visible existing car receives its committed path outside birth window");
    existingVehicle.unseen = true;
    Check(ArbitratePopulation(existingVehicle, &population).now, "population: concealment is irrelevant to existing-car path assignment");
    existingVehicle.worldOwned = true;
    Check(!ArbitratePopulation(existingVehicle, &population).now, "population: a car owned by the player is outside traffic scope");
    existingVehicle.worldOwned = false;
    existingVehicle.sited = false;
    Check(!ArbitratePopulation(existingVehicle, &population).now, "population: the executor needs a committed path");

    PopulationRequest retirement{PopulationAction::Retirement};
    Check(!ArbitratePopulation(retirement).now,"population: a visible retirement waits");
    retirement.unseen=true;
    Check(ArbitratePopulation(retirement,&population).now,"population: retirement uses concealment and does not spend a birth grant");
    retirement.worldOwned=true;
    Check(!ArbitratePopulation(retirement).now,"population: a pair outside traffic scope cannot be retired");

    // 2 Census
    Check(Allowed(Life::None, Life::Born) && Allowed(Life::Born, Life::Proving) && Allowed(Life::Proving, Life::Driving), "census: the birth path");
    Check(!Allowed(Life::World, Life::Retiring), "census: never retires what the world owns");
    Check(!Allowed(Life::Driving, Life::Gone) && Allowed(Life::Retiring, Life::Gone), "census: gone only through retirement");
    Check(Allowed(Life::None, Life::Driving), "census: a saved pair restored as driving");
    Check(Control(Life::Driving) == 1 && Control(Life::World) == 2 && Control(Life::Broken) == 3 && Control(Life::Proving) == 0, "census: control for core readers");
    Check(ToOwner(Life::Recovering) == planowner::Life::Recovering && ToOwner(Life::World) == planowner::Life::None, "census: owner record metadata");
    {   planowner::Table t; t.Claim(0xFF000001, planowner::Owner::Traffic, trafficrank::Rank::Parked, 3, 0, "spawn");
        Check(t.Traffic(0xFF000001, 0xFF000002, 4, 0x1234, ToOwner(Life::Proving), "born"), "census: traffic metadata on the owner record");
        t.Claim(0xFF000001, planowner::Owner::Player, trafficrank::Rank::Parked, 0, .5, "player");
        Check(!t.Traffic(0xFF000001, 0, 4, 0, planowner::Life::Driving, "x"), "census: no traffic metadata once a stronger owner holds it"); }

    // 7 Health records, read by 3 Demand
    // Seat reports at different spots (card HR1: a model is blamed only when its fails come from several spots).
    auto seat = [](Records& r, unsigned model, bool sat, int spot) { return r.Report(spawnhealth::Stage::Seat, model, "s" + std::to_string(spot), sat); };
    Records h;
    Check(!seat(h, 0xA, false, 1).modelRejected && seat(h, 0xA, false, 2).modelRejected && h.ModelRejected(0xA), "health: model rejected after 2 failed seats at 2 spots, never sat");
    seat(h, 0xB, true, 1); seat(h, 0xB, false, 2); seat(h, 0xB, false, 3); seat(h, 0xB, false, 4);
    Check(!h.ModelRejected(0xB), "health: a model that sat 1 of 4 is kept");
    {   Records r; seat(r, 0xD, true, 1); for (int k = 0; k < 5; ++k) seat(r, 0xD, false, 2 + k);   // 1 of 6
        Check(!r.ModelRejected(0xD) && seat(r, 0xD, false, 9).modelRejected && r.ModelRejected(0xD), "health (HR1): a model that sat 1 of 7 is rejected (mostly fails)");
        Records q; seat(q, 0xE, true, 1); seat(q, 0xE, true, 2); for (int k = 0; k < 4; ++k) seat(q, 0xE, false, 3 + k);
        Check(!q.ModelRejected(0xE), "health (HR1): a model that sat 2 of 6 is kept"); }
    const std::vector<unsigned> order{ 0xA, 0xB, 0xC };
    const char* why = "";
    Check(Model(order, 0, [](unsigned) { return false; }, h, &why) == 0xC, "demand (DR1): rejected A left out, B (1 of 4) under preferOdds, unknown C taken");
    Check(Model({ 0xA, 0xB }, 0, [](unsigned) { return false; }, h, &why) == 0xB && !std::strcmp(why, "best_odds_left"), "demand (DR1): low odds still used when nothing better is allowed");
    Check(Model(order, 0, [](unsigned id) { return id == 0xB; }, h, &why) == 0xC, "demand: your types first, then health");
    Check(Model(order, 0, [](unsigned id) { return id != 0xA; }, h, &why) == 0 && !std::strcmp(why, "health_rejected_every_allowed_type"), "demand: none left names health");
    Check(Model({}, 0, [](unsigned) { return false; }, h, &why) == 0 && !std::strcmp(why, "no_vehicle_types"), "demand: no types");
    h.Clear(); Check(!h.ModelRejected(0xA), "health: verdicts are reversible (reset)");

    // 4 Arbiter
    std::vector<Candidate> c{ { 0, 300 }, { 1, 40 }, { 2, 120 }, { 3, 40 } }; Order(c);
    Check(c[0].slot == 1 && c[1].slot == 3 && c[2].slot == 2 && c[3].slot == 0, "arbiter: nearest first, stable");
    Check(MayCreate(WindowNow(3, false, false), 0, 0) && !MayCreate(WindowNow(3, false, false), 1, 0), "arbiter: one create per tick");
    Check(!MayCreate(WindowNow(3, false, false), 0, rules::maxWaitingCovered), "arbiter: waiting cap");
    Check(CreateLimit(WindowNow(3, false, false)) == rules::maxCreatePerTickCovered && CreateLimit(Window{true, false, "diagnostic"}) == rules::maxCreatePerTick,
          "arbiter: a batch of creates per tick under cover, one in play");
    {   const auto w = WindowNow(3, false, false);
        Check(MayCreate(w, rules::maxCreatePerTickCovered - 1, 0, CreateLimit(w)) && !MayCreate(w, rules::maxCreatePerTickCovered, 0, CreateLimit(w)),
              "arbiter: the covered batch stops at its limit"); }
    Check(!MayCreate(WindowNow(1, false, false), 0, 0), "arbiter: closed window creates nothing");
    Check(WindowNow(2,true,true).open,"window: X can fill gaps while its panel covers the world");
    Check(!WindowNow(2,true,false).open,"window: the ordinary map cannot keep an expired X admission open");
    Check(WindowNow(3,false,false).open,"window: first arrival has independent loading-screen cover");

    // 5 Siting
    {
        const Pose site{};
        const auto overlap=VehicleSpacing(site,3,2,{5,0,0},3,2);
        const auto ahead=VehicleSpacing(site,3,2,{8,0,0},3,2);
        Check(overlap&&!std::strcmp(overlap,"another_vehicle_there"),"siting: preserve hull overlap");
        Check(ahead&&!std::strcmp(ahead,"departure_gap_occupied"),"siting: leave room to depart");
        Check(!VehicleSpacing(site,3,2,{8,4,0},3,2),"siting: departure gap does not block the adjacent lane");
        Check(!VehicleSpacing(site,3,2,{8,0,5},3,2),"siting: departure gap does not block another elevation");
        Check(!VehicleSpacing(site,3,2,{-8,0,0},3,2),"siting: non-overlapping vehicle behind does not block departure");
        const auto turned=VehicleSpacing({0,0,0,1.5707963267948966},3,2,{0,8,0},3,2);
        Check(turned&&!std::strcmp(turned,"departure_gap_occupied"),"siting: departure gap follows the lane heading");
    }
    // Simple traffic step 1: the spot's height is the route's own (box floor inside its tile, else the lane point); the box never refuses.
    Pose lane{ 2, 20, 99, 0 };
    {   // 2026-12-26, the two spots of the 21:31 run: a box 27 m under its road with nothing there, and one 8 m under a line that hangs over the ground
        const auto nothing = [](double) { return false; }; const auto slab = [](double z) { return std::fabs(z + 61.7) <= 2; };
        const auto deep = SimpleSite(true, FlatBox(-109), { 0, 20, -82, 0 }, .9, nothing); Check(deep.ok && std::fabs(deep.floor + 82) < .01, "siting: a box under the road with no ground there is not its floor");
        const auto foot = SimpleSite(true, FlatBox(-61.7), { 0, 20, -53.7, 0 }, .9, slab); Check(foot.ok && std::fabs(foot.floor + 61.7) < .01, "siting: a box on real ground under a hanging line is its floor"); }
    auto s = SimpleSite(true, FlatBox(10), lane, .9, groundThere);
    Check(s.ok && Near(s.floor, 10) && Near(s.pose.z, 10 + .9 + rules::dropMargin) && !std::strcmp(s.why, "authored_box_floor"), "siting: box floor + rest height + drop margin");
    Check(Near(s.pose.x, 2) && Near(s.pose.y, 20), "siting: on the lane point");
    {   const auto none = SimpleSite(false, {}, lane, .9, groundThere);
        Check(none.ok && Near(none.floor, 99) && !std::strcmp(none.why, "lane_point_height"), "siting: no box: the lane point's height, still a birth"); }
    {   const auto outside = SimpleSite(true, FlatBox(10), { 0, 80, 50, 0 }, .9, groundThere);
        Check(outside.ok && Near(outside.floor, 50) && !std::strcmp(outside.why, "lane_point_height"), "siting: a lane point outside its tile uses its own height (was refused: 18 of 46 empty slots, 22:11 run)"); }
    {   const auto narrow = SimpleSite(true, FlatBox(10, 2, 1), lane, .9, groundThere);
        Check(narrow.ok, "siting: box size never refuses (the field-box rules are gone)"); }
    Check(!SimpleSite(true, FlatBox(10), { NAN, 20, 0, 0 }, .9, groundThere).ok, "siting: an invalid lane point is refused");
    {   auto f = FlatBox(10); f.pitch = std::atan2(4.0, 40.0);   // rising 4 m over the tile
        auto up = SimpleSite(true, f, { 0, 30, 0, 0 }, .9, groundThere);
        Check(up.ok && up.floor > 10.9 && up.floor < 11.1, "siting: a pitched floor gives its height at the lane point"); }
    {   // Default box (tilebox) for a route with no road_boxes: the same Siting answer, flagged default.
        trafficdata::Route r; r.ring = false; r.lanes = 2; r.corridor = 5; r.travel = routepolicy::Travel::Drive; r.points = { { 0, 0, 10 }, { 0, 40, 10 } };
        const auto line = trafficroute::Build(r); FvoFieldBoxV1 f;
        Check(tilebox::TileBox(r, line, 0, f) && fieldboxapi::IsDefault(f), "siting: an old route gets the default box");
        const auto d = SimpleSite(true, f, { 0, 20, 10, 0 }, .9, groundThere);
        Check(d.ok && d.defaultBox && Near(d.floor, 10, .3) && !std::strcmp(d.why, "default_box_floor"), "siting: default box floor at the route height");
        r.travel = routepolicy::Travel::Hover; FvoFieldBoxV1 g; tilebox::TileBox(r, line, 0, g);
        { const auto h = SimpleSite(true, g, { 0, 20, 10, 0 }, .9, groundThere);
          Check(h.ok && Near(h.floor, 10, .3), "siting: a hover-only route is sited like any route (user, 2026-11-22)"); } }

    // 7 Health verdicts
    Facts f;
    f = {}; Check(Judge(f).verdict == Verdict::Healthy && Judge(f).life == Life::Driving, "health: healthy drives");
    f.bad = true; Check(Judge(f).verdict == Verdict::Recovering, "health: bad waits as recovering");
    f.badWaitOver = true; Check(Judge(f).verdict == Verdict::Broken, "health: did not recover");
    { Facts g; g.spotFailed = true; Check(Judge(g).verdict == Verdict::Broken && !std::strcmp(Judge(g).why, "failed_spot_test"), "health: failed spot test is broken (ST-C)");
      g.taken = true; Check(Judge(g).verdict == Verdict::World, "health: the world owns it first, even with a failed spot test"); }
    { Facts g; g.misplaced = true; Check(Judge(g).verdict == Verdict::Broken && !std::strcmp(Judge(g).why, "misplaced_at_arrival"), "health: misplaced at arrival is broken (ST-A3)"); }
    f.taken = true; Check(Judge(f).verdict == Verdict::World, "health: the player's car is the world's, before anything else");
    f = {}; f.outOnGround = true; f.gaveUp = true; Check(Judge(f).verdict == Verdict::World, "health: a driver out on the ground is the world's");
    f = {}; f.fault = "no_physics_body"; Check(Judge(f).verdict == Verdict::Broken && !std::strcmp(Judge(f).why, "no_physics_body"), "health: a step's fault is judged by Health, with its reason");
    f.taken = true; Check(Judge(f).verdict == Verdict::World, "health: the world still comes first");
    Check(!std::strcmp(Waiting(true, false, true, true, true), "no_driver_model"), "ledger: a wait names what is missing");
    Check(!std::strcmp(Waiting(true, true, false, false, false), "no_physics_body") && !std::strcmp(Waiting(true, true, true, true, false), "not_sitting") && !std::strcmp(Waiting(true, true, true, true, true), "waiting_release"), "ledger: in the order the flow needs it");

    // 9 Retirement
    Check(!MayRemove(true, true, true).now, "retirement: never the world's");
    Check(MayRemove(false, true, false).now && MayRemove(false, false, true).now, "retirement: under cover or out of sight");
    Check(!MayRemove(false, false, false).now, "retirement: waits while seen");
    // PF-1 self-reports: recovering first, broken after the wait, the fact named.
    {   Facts f; f.bad = true; f.badWhy = "self_report_not_moving";
        Check(Judge(f).verdict == Verdict::Recovering && !std::strcmp(Judge(f).why, "self_report_not_moving"), "PF-1: a self-report: recovering, named");
        f.badWaitOver = true; Check(Judge(f).verdict == Verdict::Broken && !std::strcmp(Judge(f).why, "self_report_not_moving"), "PF-1: still after the wait: broken, named");
        Facts g; g.bad = true; Check(!std::strcmp(Judge(g).why, "recovering"), "PF-1: the core record's bad keeps its old reason"); }
    // Simple traffic step 2 (E2): the mask on the driver only refuses; the rays still decide past the notice distance.
    Check(HalfUnseen(false, false, 1, 0).yes && !std::strcmp(HalfUnseen(false, false, 1, 0).rule, "no_model"), "E2: no model is unseen");
    Check(!HalfUnseen(true, false, 0, 2).yes, "E2: near is never unseen, even hidden");
    Check(!HalfUnseen(true, true, 1, 2).yes && !std::strcmp(HalfUnseen(true, true, 1, 2).rule, "driver_seen"), "E2: a seen driver vetoes the rays");
    Check(!HalfUnseen(true, true, 0, 0).yes && !HalfUnseen(true, true, 0, 1).yes, "E2: a hidden driver alone never frees the car");
    Check(HalfUnseen(true, true, 0, 2).yes && HalfUnseen(true, true, -1, 2).yes && !HalfUnseen(true, true, -1, 1).yes, "E2: far and rays hidden frees unless the driver is seen");

    // 10 Ledger
    Tally t; t.made = 2; t.Refuse("no_field_box"); t.Refuse("no_field_box"); t.Refuse("another_vehicle_there");
    char line[200]; t.Line(line, sizeof line);
    Check(!std::strcmp(line, "made=2 kept=0 empty=0 retired=0 refused=another_vehicle_there:1,no_field_box:2"), "ledger: one line per window");
    Tally e; e.Line(line, sizeof line); Check(std::strstr(line, "refused=none") != nullptr, "ledger: nothing refused");

    // Flow: a model whose driver never sits is left out by Demand; the car already made is not judged for it.
    {   Records hr;
        seat(hr, 0x77, false, 1); seat(hr, 0x77, false, 2);
        const char* w = ""; Check(Model({ 0x77, 0x78 }, 0, [](unsigned) { return false; }, hr, &w) == 0x78, "flow: the failing model is left out next window");
        Check(MayRemove(false, true, false).now && Allowed(Life::Retiring, Life::Gone), "flow: broken -> retiring -> gone under cover"); }
    // Flow: "Player steals a car" -> world, never on the retire list.
    {   Facts p; p.taken = true; const auto j = Judge(p);
        Check(j.life == Life::World && !Allowed(j.life, Life::Retiring) && !MayRemove(true, true, true).now, "flow: a stolen car is never retired"); }
    // Flow: "New car to the road": window -> arbiter -> siting -> born -> driving (no driver needed).
    {   const auto w = WindowNow(3, false, false); Check(MayCreate(w, 0, 0), "flow: window open, arbiter may create");
        const auto site = SimpleSite(true, FlatBox(10), lane, .9, groundThere); Check(site.ok, "flow: sited");
        Check(Allowed(Life::None, Life::Born) && Allowed(Life::Born, Life::Driving), "flow: born, driving");
        Facts p; Check(Judge(p).life == Life::Driving, "flow: a car with nobody in it is healthy and drives"); }
    // SR-3 Demand: a new pair only with trip room left on its route.
    {   Check(RouteHasRoom(2, 1) && !RouteHasRoom(2, 2) && !RouteHasRoom(0, 0), "demand (SR-3): room left beyond the cars with no path yet");
        Check(RouteHasRoom(-1, 50), "demand (SR-3): unknown room (no such route here) applies no limit"); }

    // 8 Handoff
    {
        BirthBudget budget;
        PopulationRequest path{PopulationAction::FleetPath};
        Check(ArbitratePopulation(path,&budget).now&&budget.granted==0,
              "fleet path: an existing pair receives its path in play without a birth window or creation budget");
        path.worldOwned=true;
        Check(!ArbitratePopulation(path).now,"fleet path: a player-owned pair cannot be reassigned");
        path.worldOwned=false;
        path.sited=false;
        Check(!ArbitratePopulation(path).now,"fleet path: a real pair needs a committed route before assignment");
    }

    // Relocation hold and re-base (Health)
    { Check(!JudgeFall(true, true, true, true), "relocating: no fall verdict, even when it looks deep, under the floor and descending");
      Check(JudgeFall(false, false, true, false), "not relocating: a deep drop from the baseline is a fall as before");
      Check(JudgeFall(false, true, false, true), "not relocating: under the floor and descending is a fall as before");
      Check(!JudgeFall(false, true, false, false), "not relocating: a floor discrepancy without descent is still not a fall");
      Check(DeepBelowBase(true, 10.0, -300.0) && !DeepBelowBase(true, 10.0, 0.0) && !DeepBelowBase(false, 10.0, -300.0), "the fall baseline: deep below it, not near it, and none known means none");
      Check(!DeepBelowBase(true, -88.0, -90.0) && DeepBelowBase(true, -88.0, -400.0), "re-based to a destination far below the birth height, a fall is judged from there"); }
    // 2026-12-25: frozen time and the parking sink floor
    { std::uint64_t stamp = 1000; vehicle_hold_rules::Skip(stamp, 500, 5000); Check(stamp == 1500, "frozen time is taken out of a timer");
      std::uint64_t unset = 0; vehicle_hold_rules::Skip(unset, 500, 5000); Check(unset == 0, "an unset timer stays unset");
      std::uint64_t fresh = 4900; vehicle_hold_rules::Skip(fresh, 500, 5000); Check(fresh == 5000, "a timer never passes now");
      const double floor = vehicle_hold_rules::ParkFloor(20.0, std::nan(""));
      double z = 20.0; for (int i = 0; i < 100; ++i) z = vehicle_hold_rules::ParkSink(z, floor);
      Check(z == -20.0, "with no destination height the parking sink stops 40 m down");
      double y = 330.0; for (int i = 0; i < 100; ++i) y = vehicle_hold_rules::ParkSink(y, vehicle_hold_rules::ParkFloor(330.0, 2.0));
      Check(y == 2.0, "a high arrival still sinks to its destination"); }
    { vehicle_hold_rules::Wedge w; int fired = 0;
      for (std::uint64_t t = 1000; t <= 41000; t += 1000) fired += w.Stuck((t / 1000) % 2 ? 0.0 : 2.0, 0, 0, t, true);
      Check(fired == 1, "rocking in place for 30 s of driving is wedged, once");
      vehicle_hold_rules::Wedge m; fired = 0;
      for (std::uint64_t t = 1000; t <= 90000; t += 1000) fired += m.Stuck(double(t) / 1000.0, 0, 0, t, true);
      Check(fired == 0, "a car creeping 1 m/s is not wedged");
      vehicle_hold_rules::Wedge h; fired = 0;
      for (std::uint64_t t = 1000; t <= 90000; t += 1000) fired += h.Stuck(0, 0, 0, t, t % 20000 != 0);
      Check(fired == 0, "a car stopped on purpose or frozen starts the count again"); }
    { // drawn-only driver: the seat offset is kept on any other car pose (2026-12-26)
      const float car[16] = {0,1,0,0, -1,0,0,0, 0,0,1,0, 10,20,30,1};            // turned 90 degrees
      const float man[16] = {0,1,0,0, -1,0,0,0, 0,0,1,0, 9,20.5f,30.4f,1};       // same heading, seated near it
      float local[16]{};
      Check(far_driver_proxy::Relative(car, man, local), "a seated driver gives a local transform");
      Check(std::fabs(local[0] - 1) < 1e-5 && std::fabs(local[5] - 1) < 1e-5 && std::fabs(local[1]) < 1e-5, "facing the same way as the car");
      Check(std::fabs(local[12] - .5f) < 1e-4 && std::fabs(local[13] - 1) < 1e-4 && std::fabs(local[14] - .4f) < 1e-4, "offset is in the car's own axes");
      // the numbers of run 00:29: the game reported the seat offset as -0.35, 0.01, 0.60
      const float c2[16] = {-.691f,-.723f,0,0, .723f,-.691f,0,0, 0,0,1,0, -877.67f,1583.69f,-161.40f,1};
      const float d2[16] = {-.691f,-.723f,0,0, .723f,-.691f,0,0, 0,0,1,0, -877.43f,1583.94f,-160.80f,1};
      Check(far_driver_proxy::Relative(c2, d2, local) && std::fabs(local[12] + .35f) < .02f && std::fabs(local[13]) < .02f && std::fabs(local[14] - .6f) < .02f, "run 00:29: the offset matches the game's measured seat");
      // drawn back the engine's way (rows), it lands where the driver sat
      Check(std::fabs(local[12] * c2[0] + local[13] * c2[4] - .24f) < .01f && std::fabs(local[12] * c2[1] + local[13] * c2[5] - .25f) < .01f, "run 00:29: the copy lands on the driver's spot");
      float bad[16]{}; std::memcpy(bad, car, sizeof bad); bad[15] = 0;
      Check(!far_driver_proxy::Relative(bad, man, local), "a car with no scale is refused"); }
    { // the copy under a hull node lands on the seat and stays with the hull when the hull moves (2026-12-26)
      const float base[16] = {-.691f,-.723f,0,0, .723f,-.691f,0,0, 0,0,1,0, 100,200,30,1};
      const float seat[16] = {1,0,0,0, 0,1,0,0, 0,0,1,0, -.35f,0,.6f,1};
      const float hull[16] = {0,1,0,0, -1,0,0,0, 0,0,1,0, 101,201,30.5f,1};
      float seatWorld[16]{}, local[16]{}, back[16]{};
      far_driver_proxy::Compose(base, seat, seatWorld);
      Check(far_driver_proxy::Relative(hull, seatWorld, local), "the seat is expressed on the hull node");
      far_driver_proxy::Compose(hull, local, back);
      Check(std::fabs(back[12] - seatWorld[12]) < 1e-3 && std::fabs(back[13] - seatWorld[13]) < 1e-3 && std::fabs(back[14] - seatWorld[14]) < 1e-3, "hung from the hull it is on the seat");
      float moved[16]{}; std::memcpy(moved, hull, sizeof moved); moved[12] += 7;
      far_driver_proxy::Compose(moved, local, back);
      Check(std::fabs(back[12] - seatWorld[12] - 7) < 1e-3, "the hull moves 7 m and the copy goes with it"); }
    { // one handoff module (2026-12-26): order, waiting, rollback, emergency, reused ids, the standing rules
      using namespace near_far_handoff;
      Engine e; std::string did; Answer move = Answer::Ready; bool real = true;
      const char* names = "RMDC";
      for (int s = 0; s < kSystems; ++s) {
          e.systems[s].change = [&, s](std::uint32_t, SimTier, std::uint32_t) { did += names[s]; };
          e.systems[s].undo = [&, s](std::uint32_t, SimTier, std::uint32_t) { did += char(names[s] + 32); };
      }
      e.systems[int(Subsystem::Movement)].check = [&](std::uint32_t, SimTier, std::uint32_t) { return move; };
      e.systems[int(Subsystem::Driver)].verify = [&](std::uint32_t, SimTier) { return real; };
      e.See(1, 7, SimTier::Near, 0);
      e.Want(1, SimTier::Far, 500); Check(!e.Find(1)->busy, "it stays a while before it may switch again");
      e.Want(1, SimTier::Far, 3000); e.Tick(3000, 8);
      Check(did == "RMDC" && e.Find(1)->side == SimTier::Far, "far: route, movement, driver, controls");
      did.clear(); move = Answer::NotYet; e.Want(1, SimTier::Near, 6000); e.Tick(6000, 8);
      Check(did == "DCR" && e.Find(1)->busy && e.Find(1)->side == SimTier::Far, "near: the driver first, and physics waits until it is ready");
      did.clear(); e.Tick(17000, 8);
      Check(did == "rcd" && !e.Find(1)->busy && e.Find(1)->side == SimTier::Far, "too slow: undone, the old side stays");
      move = Answer::Ready; real = false; did.clear(); e.Want(1, SimTier::Near, 30000); e.Tick(30000, 8);
      Check(e.Find(1)->side == SimTier::Far && e.Totals().rolledBack == 2, "a switch that did not really happen is rolled back");
      move = Answer::Failed; did.clear(); e.Emergency(1, 31000); e.Tick(31000, 8);
      Check(did == "DCRM" && e.Find(1)->side == SimTier::Near, "wrecked or taken: near at once, checks or not");
      e.See(1, 9, SimTier::Near, 32000);
      Check(e.Totals().stale == 1 && e.Find(1)->identity == 9, "a reused id gets a new ledger");
      Check(!Broken(true, false, false, true, true) && !Broken(false, true, true, false, true), "one mover and one driver is right");
      Check(Broken(false, true, true, true, true) && Broken(true, true, false, true, true) && Broken(false, true, false, false, true), "two or none is wrong"); }
    { // the gradual handoff (2026-12-26): no step at either end, halfway in the middle, never outside 0..1
      Check(farrail::BlendShare(1, 0, 0, 1.5) == 1 && farrail::BlendShare(1, 0, 1.5, 1.5) == 0 && farrail::BlendShare(1, 0, 9, 1.5) == 0, "physics eases out to nothing");
      Check(std::fabs(farrail::BlendShare(1, 0, 0.75, 1.5) - 0.5) < 1e-9 && farrail::BlendShare(1, 0, 0.05, 1.5) > 0.99, "it starts gently");
      Check(farrail::BlendShare(0, 1, 0.3, 1.5) > 0 && farrail::BlendShare(0, 1, 0.3, 1.5) < farrail::BlendShare(0, 1, 0.9, 1.5), "and eases back in");
      Check(farrail::BlendShare(0, 0, 0, 0) == 0, "no blend asked: the rail alone"); }
    { // a switch that takes time: the engine waits for it, and the next system waits too (2026-12-26)
      using namespace near_far_handoff;
      Engine e; std::string did; Answer blend = Answer::NotYet;
      for (int s = 0; s < kSystems; ++s) e.systems[s].change = [&, s](std::uint32_t, SimTier, std::uint32_t) { did += "RMDC"[s]; };
      e.systems[int(Subsystem::Movement)].settled = [&](std::uint32_t, SimTier, std::uint32_t) { return blend; };
      e.See(1, 7, SimTier::Near, 0); e.Want(1, SimTier::Far, 3000); e.Tick(3000, 8); e.Tick(3500, 8);
      Check(did == "RM" && e.Find(1)->busy, "the movement is switched once and the driver waits for the blend");
      blend = Answer::Ready; e.Tick(4500, 8);
      Check(did == "RMDC" && !e.Find(1)->busy && e.Find(1)->side == SimTier::Far, "then the rest, and it is complete");
      blend = Answer::Failed; did.clear(); e.Want(1, SimTier::Near, 9000); e.Tick(9000, 8);
      Check(!e.Find(1)->busy && e.Find(1)->side == SimTier::Far && e.Totals().rolledBack == 1, "a blend that fails keeps the old side"); }
    { // health: a car with a model and no chassis is rebuilt, a few times, not at once
      using namespace healthlogic; ChassisCare c;
      Check(!ChassisDue(c, true, false, 1000) && !ChassisDue(c, true, false, 5000), "the game's own attach gets its chance first");
      Check(ChassisDue(c, true, false, 6000) && !ChassisDue(c, true, false, 11000), "then one rebuild, and a wait");
      Check(ChassisDue(c, true, false, 21000) && ChassisDue(c, true, false, 36000) && !ChassisDue(c, true, false, 90000), "three tries at most");
      Check(!ChassisDue(c, true, true, 91000) && c.tries == 0, "a chassis seen starts afresh");
      Check(!ChassisDue(c, false, false, 92000) && !c.missingSince, "no model, nothing to do"); }
    { // health: a car's other bad states are recovered after a while, and left alone once well
      using namespace healthlogic; AilCare c;
      Check(!RecoveryDue(c, Ail::Tipped, true, 1000) && !RecoveryDue(c, Ail::Tipped, true, 3000), "not at once");
      Check(RecoveryDue(c, Ail::Tipped, true, 6000) && !RecoveryDue(c, Ail::Tipped, true, 9000), "then once, and a wait");
      Check(!RecoveryDue(c, Ail::Tipped, false, 10000) && c.tries == 0, "well again starts afresh");
      AilCare s; RecoveryDue(s, Ail::StoppedUnloaded, true, 1000);
      int n = 0; for (std::uint64_t at = 16000; at <= 41000; at += 1000) n += RecoveryDue(s, Ail::StoppedUnloaded, true, at);
      Check(n == 6, "a stopped car is moved on every five seconds for as long as it stands"); }
    std::printf("spawnflow_test: %d checks, %d failed\n%s\n", checks, failed, failed ? "FAILED" : "ALL PASS");
    return failed ? 1 : 0;
}
