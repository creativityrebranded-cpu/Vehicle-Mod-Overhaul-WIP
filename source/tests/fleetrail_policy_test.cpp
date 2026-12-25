#include "simtier.h"
#include "fleetrail_policy.h"

#include <cmath>
#include <cstdio>
#include <limits>

namespace {
int failures = 0;
int checks = 0;

void Check(bool ok, const char* name)
{
    ++checks;
    if (ok) return;
    std::fprintf(stderr, "FAIL %s\n", name);
    ++failures;
}

bool Near(double left, double right, double tolerance = 1e-8)
{
    return std::abs(left - right) < tolerance;
}

}

int main()
{
    using fleetrail::VisualStep;
    for(double gap:{10.4,15.1,18.,20.})
        Check(gap*VisualStep(gap,22,1.6)<=2.000001,"observed jumps cannot become one visual step");
    Check(VisualStep(0.7,14,.05)==1 && VisualStep(10,0,1)==0 && VisualStep(10,12,0)==0 &&
          VisualStep(std::numeric_limits<double>::quiet_NaN(),12,1)==0,"ordinary step, stop, pause and missing pose");
    Check(!fleetrail::PilotBudgetMayYield(10,0)&&fleetrail::PilotBudgetMayYield(11,1)&&
          !fleetrail::PilotBudgetMayYield(1,1),"near work cannot starve every overflow pilot");
    using fleetrail::WaitingForPlacement;
    Check(WaitingForPlacement(true,true)&&!WaitingForPlacement(false,true)&&!WaitingForPlacement(true,false),
          "only managed traffic in placement waits before starting recovery");
    using fleetrail::MayCarryVirtual;
    Check(MayCarryVirtual(true,false,false,false,false), "ordinary virtual lane allowed");
    Check(!MayCarryVirtual(true,false,false,true,false), "3D loss cannot override a live step");
    Check(!MayCarryVirtual(true,false,false,false,true), "a sleeping live body stays physical");
    Check(!MayCarryVirtual(true,true,false,false,false) &&
          !MayCarryVirtual(true,false,true,false,false) &&
          !MayCarryVirtual(false,false,false,false,false), "holds, proof and player ownership take priority");
    using simtier::Tier;
    const auto nearTier = Tier::NearPhysical, farTier = Tier::FarRail, absent = Tier::Unloaded;
    for (auto prior : {nearTier, farTier, absent}) {
        Check(simtier::Decide(prior, 161, true, 160, 20)==farTier, "beyond radius goes to rail");
        Check(simtier::Decide(prior, 139, true, 160, 20)==nearTier, "inside band returns to physics");
        Check(simtier::Decide(prior, 150, false, 160, 20)==absent, "missing model unloads");
        for (double d : {140., 150., 160.})
            Check(simtier::Decide(prior, d, true, 160, 20)==(prior==farTier?farTier:nearTier), "band preserves owner at both boundaries");
    }

    // Exit ahead distance.
    Check(Near(fleetrail::ExitAhead(0), fleetrail::rules::kExitAheadMin), "exit look-ahead has a minimum");
    Check(Near(fleetrail::ExitAhead(20), 50), "exit look-ahead grows with speed");
    Check(Near(fleetrail::ExitAhead(100), fleetrail::rules::kExitAheadMax), "exit look-ahead has a maximum");

    // Blends and ramps.
    Check(Near(fleetrail::BlendWeight(0), 1) && Near(fleetrail::BlendWeight(fleetrail::rules::kBlendSeconds), 0), "entry blend runs from 1 to 0");
    Check(fleetrail::BlendWeight(0.25) > fleetrail::BlendWeight(0.5) && fleetrail::BlendWeight(0.5) > fleetrail::BlendWeight(0.75), "entry blend falls steadily");
    Check(Near(fleetrail::Approach(10, 20, 1), 10 + fleetrail::rules::kAccel), "rail speeds up gradually");
    Check(Near(fleetrail::Approach(10, 0, 1), 10 - fleetrail::rules::kDecel), "rail slows gradually");
    Check(Near(fleetrail::Approach(10, 10.5, 1), 10.5), "rail reaches its target without overshoot");
    Check(Near(fleetrail::RampCap(12, 0), 12) && Near(fleetrail::RampCap(12, 1000), 12 + fleetrail::rules::kRampAccel), "exit ramp starts at the rail speed and rises");
    Check(std::isinf(fleetrail::RampCap(12, fleetrail::rules::kRampMs)), "exit ramp ends");

    // Path geometry.
    constexpr FvoFleetRailPoint points[] = {{0, 0, 0}, {0, 0, 0}, {10, 0, 0}, {10, 8, 6}};
    fleetrail::Path path;
    Check(path.Set(points, 4), "accept route with repeated point");
    Check(Near(path.End(), 20), "measure two three-dimensional segments");
    const auto afterTurn = path.At(15);
    Check(Near(afterTurn.x, 10) && Near(afterTurn.y, 4) && Near(afterTurn.z, 3), "interpolate a graded segment after a turn");
    Check(Near(path.Project(9, 4, 3), 15), "recover nearest station after switching modes");
    Check(Near(path.Advance(19, 10), path.End()), "stop at route end without overshoot");
    Check(Near(path.Advance(3, -10), 0), "clamp before route start");
    const FvoFleetRailPoint invalid[] = {{0, 0, 0}, {0, 0, std::numeric_limits<double>::infinity()}};
    Check(!path.Set(invalid, 2) && Near(path.End(), 20), "reject invalid path and preserve active path");

    // Corner speed.
    constexpr FvoFleetRailPoint straight[] = {{0, 0, 0}, {100, 0, 0}, {200, 0, 0}};
    fleetrail::Path line;
    Check(line.Set(straight, 3) && std::isinf(line.CornerSpeed(50)), "no corner cap on a straight");
    constexpr FvoFleetRailPoint bend[] = {{0, 0, 0}, {100, 0, 0}, {100, 100, 0}};
    fleetrail::Path corner;
    Check(corner.Set(bend, 3), "accept a right-angle route");
    const double atCorner = corner.CornerSpeed(100), before = corner.CornerSpeed(60), far = corner.CornerSpeed(10);
    Check(atCorner < 10, "slow at a sharp corner");
    Check(before > atCorner && far > before, "corner cap relaxes with braking distance");
    Check(std::isinf(far) || far > 15, "a corner beyond the look window does not slow the car");

    // relative movement: a gap closes at a bounded rate, never at once
    const FvoFleetRailPoint gap{0, 0, 10};
    Check(Near(fleetrail::Eased(gap, 0.5).z, 10 - fleetrail::kEaseRate * 0.5), "a gap closes at the ease rate");
    Check(Near(fleetrail::Eased(gap, 100).z, 0), "a gap ends at zero");
    const double total = fleetrail::EaseSeconds(10);
    double worst = 0;
    for (double t = 0; t < total; t += 0.01) worst = std::max(worst, 10 * (fleetrail::BlendWeight(t, total) - fleetrail::BlendWeight(t + 0.01, total)) / 0.01);
    Check(worst <= fleetrail::kEaseRate + 1e-6, "entry blend of a large gap never exceeds the ease rate");
    // one actuator: the physics share by distance
    Check(Near(fleetrail::PhysicsShare(0), 1) && Near(fleetrail::PhysicsShare(fleetrail::kShareNear), 1), "near is pure physics");
    Check(Near(fleetrail::PhysicsShare(150), 0.5) && Near(fleetrail::PhysicsShare(fleetrail::kShareFar), 0) && Near(fleetrail::PhysicsShare(900), 0), "share fades to nothing");
    Check(Near(fleetrail::ShareToward(1, 0, 0.25), 0.75) && Near(fleetrail::ShareToward(0, 1, 5), 1), "share never jumps faster than its rate");
    // output hysteresis
    Check(!fleetrail::Correcting(false, 0.4, fleetrail::kMissOn, fleetrail::kMissOff) && fleetrail::Correcting(false, 0.6, fleetrail::kMissOn, fleetrail::kMissOff), "a correction starts only past the on band");
    Check(fleetrail::Correcting(true, 0.3, fleetrail::kMissOn, fleetrail::kMissOff) && !fleetrail::Correcting(true, 0.1, fleetrail::kMissOn, fleetrail::kMissOff), "it runs until inside the off band");
    Check(Near(fleetrail::Slacked(-1, 150), 150) && Near(fleetrail::Slacked(150, 152), 150) && Near(fleetrail::Slacked(150, 155), 152.5), "the share distance ignores jitter inside its slack");
    // the near search gives the whole-line answer, and recovers when the car is elsewhere
    {
        fleetrail::Path longLine; std::vector<FvoFleetRailPoint> pts;
        for (int i = 0; i <= 60; ++i) pts.push_back({double(i) * 40, 0, 0});
        Check(longLine.Set(pts.data(), unsigned(pts.size())), "long line accepted");
        Check(Near(longLine.ProjectNear(503, 1, 0, 500), longLine.Project(503, 1, 0)), "near search matches the whole line");
        Check(Near(longLine.ProjectNear(1803, 1, 0, 500), 1803), "a car far from its last station is still found");
    }
    if (failures) return 1;
    std::printf("PASS fleet rail soft switching, reference mode rules and path policy (%d checks)\n", checks);
    return 0;
}
