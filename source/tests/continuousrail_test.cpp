#include "continuousrail.h"
#include <cmath>
#include <cstdio>

namespace
{
	int g_fail = 0;
	void Check(bool ok, const char* msg)
	{
		if (!ok) { std::fprintf(stderr, "FAIL: %s\n", msg); ++g_fail; }
	}
	bool Near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }
}

int main()
{
	using namespace continuousrail;
    struct Point {double x,y,z;};
    WakeTrail<Point> trail;
    for(int i=0;i<=100;i++)trail.Land({i*2.,0,0});
    trail.Land({200,4,1});
    Point body{},next{},end{200,4,1};
    int n=0;
    while(n<600 && trail.Next(body,end,1./60,next)){
        Check(trail.Gap(body,next)<=0.501 && (next.x>=199.7 || next.y==0),"wake follows confirmed bend within per-step budget");
        body=next;++n;
    }
    Check(n>390 && trail.Gap(body,end)<1 && !trail.syncing,"203m stale body catches up before handoff");
    trail.Land({80,90,0});
    Check(!trail.Next(body,{80,90,0},0.02,next),"unrelated body cannot snap to receipt");
    Check(DetachedPose(17.7,17.7,0) && !DetachedPose(1.0,0.3,0),"detached spawn body versus valid blend");
    Check(!SameDeck(-87.3,-167.5) && SameDeck(-165,-165.3),"discard the road under an overpass");

	// 1. Bidirectional height lock: lifts underground route points UP to roadZ (even on air routes!)
	Check(Near(ResolveHeight(-184.9, true, -161.5, false, 0, false, 0), -161.5), "lifts underground ground route to roadZ");
	Check(Near(ResolveHeight(-184.9, true, -161.5, true, 0, false, 0), -161.5), "lifts underground point even if flagged air");

	// 2. Bidirectional height lock: lowers airborne ground-route points DOWN to roadZ, but respects true air routes
	Check(Near(ResolveHeight(-45.5, true, -122.4, false, 0, false, 0), -122.4), "lowers airborne ground route to roadZ");
	Check(Near(ResolveHeight(-45.5, true, -122.4, true, 0, false, 0), -45.5), "preserves true air route height above road");

	// 3. Vertical slew: steep climbs lift fast (no lagging underground), descents stay smooth
	const double climbed = ResolveHeight(-161.5, true, -161.5, false, -170.0, true, 0.1);
	Check(Near(climbed, -170.0 + kMaxRiseRateMps * 0.1), "steep uphill climb lifts at rise rate");
	const double descended = ResolveHeight(-180.0, true, -180.0, false, -170.0, true, 0.1);
	Check(Near(descended, -170.0 - kMaxVertRateMps * 0.1), "descent slews smoothly at downward rate");

	// 4. Player headway braking
	Check(Near(PlayerHeadwayCap(20.0, 5.0, 0.5, 0.0), 0.0), "stops cleanly behind player in lane");
	Check(PlayerHeadwayCap(20.0, 16.0, 0.5, 0.0) < 20.0 && PlayerHeadwayCap(20.0, 16.0, 0.5, 0.0) > 0.0, "slows smoothly approaching player");
	Check(Near(PlayerHeadwayCap(20.0, 10.0, 5.0, 0.0), 20.0), "ignores player outside lane width");
	Check(Near(PlayerHeadwayCap(20.0, -5.0, 0.0, 0.0), 20.0), "ignores player behind car");

	// 5. Continuous rail ownership (0 m to horizon, contact-only handoff)
	Check(ContactDisrupt(3.5, 0.5, 8.0), "ramming contact triggers disruption");
	Check(!ContactDisrupt(10.0, 0.5, 20.0), "passing nearby does not disrupt");

	// 6. Zero-pop-in model visibility
	Check(!ShouldHideNewModel(false, true, 1.5, 1.0, false, 99.0, 0), "already-railed car is never hidden");
	Check(!ShouldHideNewModel(false, false, 10.0, 10.0, true, 1.2, 0), "grounded car is never hidden");
	Check(ShouldHideNewModel(false, false, 20.0, 20.0, true, 15.0, 100), "wildly displaced unrailed spawn is hidden briefly");
	Check(!ShouldHideNewModel(false, false, 20.0, 20.0, true, 15.0, 3000), "never stays hidden past 3 s");

	// 7. Unified airborne booster burn VFX across rail and blend modes
	Check(!AirborneBoost(false, true, 0.2), "ground car does not ignite hover boosters");
	Check(AirborneBoost(false, true, 3.0), "airborne rail car ignites hover boosters");
	Check(AirborneBoost(true, true, 2.0), "airborne hysteresis keeps boosters on at 2.0 m");
	Check(!AirborneBoost(false, true, 2.0), "ground hysteresis keeps boosters off at 2.0 m");
	Check(!AirborneBoost(true, true, 1.0), "landing turns hover boosters off");
	Check(AirborneBoost(true, false, 0.0), "missing ground sample preserves airborne state");
	Check(!AirborneBoost(false, false, 0.0), "missing ground sample preserves ground state");
	Check(AirForwardBoost(false, true, 25.0), "fast airborne cruise ignites forward boosters");
	Check(AirForwardBoost(true, true, 19.0), "forward booster hysteresis stays on at 19 m/s");
	Check(!AirForwardBoost(true, true, 16.0), "slowing down turns forward boosters off");
	Check(!AirForwardBoost(true, false, 30.0), "ground car never ignites air forward boosters");
	Check(RailBoostMode(true, 0.0, false, false) == RailBoost::GroundOff, "pure ground rail explicitly turns boosters off");
	Check(RailBoostMode(true, 0.0, true, false) == RailBoost::HoverVert, "airborne pure rail lights vertical boosters");
	Check(RailBoostMode(true, 0.5, true, true) == RailBoost::HoverForward, "airborne blend-zone car keeps boosters on continuously");
	Check(RailBoostMode(false, 1.0, true, true) == RailBoost::None, "non-rail car defers to main hover/pilot");


	// 9. Sliding-window rail path refresh (no 0.75 s entry_blend flicker)
	Check(SameRouteWindow(true, 0.3, 0.2), "small sliding-window shift keeps rail blend active");
	Check(!SameRouteWindow(true, 4.0, 0.2), "genuinely new route resets entry_blend");
	Check(!SameRouteWindow(false, 0.1, 0.0), "first path runs entry_blend");

	// 10. Tightened singularWell blow-up rejection (catches pilot=7 length=2056 / peak=27.4 / offset=4.19)

	// 11. Narrow-deck lateral pass clamp
	Check(Near(NarrowDeckLimit(3.5, 1.35), 1.8), "narrow ramp clamps lateral pass strictly inside deck");
	Check(Near(NarrowDeckLimit(6.5, 1.35), 0.0), "wide road does not restrict passing");

	// 12. Off-viaduct rescue
	Check(!FallenBelowDeck(true, -46.76, -47.0, 5000), "car on deck is not rescued");
	Check(!FallenBelowDeck(true, -46.76, -84.37, 1000), "brief drop waits for 3 s hold");
	Check(FallenBelowDeck(true, -46.76, -84.37, 3500), "car stranded 37 m below viaduct triggers rescue");
	Check(!FallenBelowDeck(false, -46.76, -84.37, 5000), "no measured road deck never triggers rescue");

	// 14. Mirrored rigid-body virtual-floor physics (momentum + per-axis hysteresis, zero jitter)
	{
		VirtualBody vb{};
		double ox = 0, oy = 0, oz = 0, ovx = 0, ovy = 0, ovz = 0;
		// Micro-bump inside deadband (0.04 m < 0.08 m): produces zero lateral jitter acceleration
		StepVirtualBody(vb, 0.04, 0.0, 0.03, 0.0, 10.0, 0.0, 0.0, 0.2, 0.0, 0.0, 10.0, 0.0, false, 9.81, 30.0, 16.0, 0.02, ox, oy, oz, ovx, ovy, ovz);
		Check(Near(ovx, 0.0) && Near(ovz, 0.0), "micro-bump inside per-axis deadband produces zero jitter");
		// Large lateral jump cannot reverse velocity instantaneously (bounded by kRailMaxAccelXY * dt)
		StepVirtualBody(vb, 0.0, 0.0, 0.0, 0.0, 10.0, 0.0, 10.0, 0.2, 0.0, 0.0, 10.0, 0.0, false, 9.81, 30.0, 16.0, 0.02, ox, oy, oz, ovx, ovy, ovz);
		Check(Near(ovx, kRailMaxAccelXY * 0.02), "momentum limits lateral acceleration to physical cap");
		// Virtual floor prevents sinking beneath floorZ on ground route
		VirtualBody vbFloor{};
		StepVirtualBody(vbFloor, 0.0, 0.0, -0.5, 0.0, 10.0, -5.0, 0.0, 0.2, 0.0, 0.0, 10.0, 0.0, false, 9.81, 30.0, 16.0, 0.02, ox, oy, oz, ovx, ovy, ovz);
		Check(oz >= -0.05 && ovz >= 0.0, "virtual road floor supports chassis and stops sinking");
		// Gravity pulls an airborne ground car smoothly down toward the virtual floor
		VirtualBody vbDrop{};
		StepVirtualBody(vbDrop, 0.0, 0.0, 2.0, 0.0, 10.0, 0.0, 0.0, 0.2, 0.0, 0.0, 10.0, 0.0, false, 9.81, 30.0, 16.0, 0.05, ox, oy, oz, ovx, ovy, ovz);
		Check(ovz < 0.0 && Near(ovz, -9.81 * 0.05), "gravity pulls airborne ground car smoothly down onto virtual floor");
	}

	if (g_fail) return 1;
	std::printf("continuousrail_test: all checks passed\n");
	return 0;
}
