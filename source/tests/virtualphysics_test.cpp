#include "virtualphysics.h"
#include <cmath>
#include <cstdio>

namespace
{
	int g_fail = 0;
	void Check(bool ok, const char* msg)
	{
		if (!ok) { std::fprintf(stderr, "FAIL: %s\n", msg); ++g_fail; }
	}
	bool Near(double a, double b, double eps = 1e-5) { return std::fabs(a - b) <= eps; }
}

int main()
{
	using namespace virtualphysics;

	// 1. Seam alignment from Havok preserves momentum with zero discontinuity
	{
		Subscription sub{};
		SyncFromHavok(sub, 12.0, -4.0, 0.5, 10.0);
		Check(sub.vbody.seeded && Near(sub.vbody.vx, 12.0) && Near(sub.vbody.vy, -4.0) && Near(sub.lastFloorZ, 10.0),
		      "SyncFromHavok aligns 3D velocity and floor height at 140-160 m seam");
	}

	// 2. Ground subscription rides virtual road floor smoothly and never sinks
	{
		Subscription sub{};
		Command cmd{};
		cmd.curX = 0.0; cmd.curY = 0.0; cmd.curZ = 9.5;
		cmd.curVx = 0.0; cmd.curVy = 15.0; cmd.curVz = -3.0;
		cmd.wantX = 0.0; cmd.wantY = 0.3; cmd.wantZ = 10.0;
		cmd.wantVx = 0.0; cmd.wantVy = 15.0; cmd.wantVz = 0.0;
		cmd.floor = {true, 10.0, true, 10.0, false};
		cmd.dt = 0.02;
		const auto out = Step(sub, cmd);
		Check(out.posZ >= 9.95 && out.velZ >= 0.0, "ground subscriber supported by virtual floor");
	}

	// 3. Air subscription maintains hover altitude and lights thruster VFX seamlessly
	{
		Subscription sub{};
		const auto b1 = UpdateBoost(sub, true, 0.0, false, true, 25.0, 24.0);
		Check(b1 == continuousrail::RailBoost::HoverForward && sub.airborne && sub.wasBoosted,
		      "fast airborne subscriber lights vertical + forward boosters");
		Command cmd{};
		cmd.curZ = 35.0; cmd.wantZ = 35.0;
		cmd.floor = {true, 10.0, true, 10.0, true};
		cmd.dt = 0.02;
		const auto out = Step(sub, cmd);
		Check(Near(out.floorZ, 35.0) && Near(out.posZ, 35.0), "air subscriber preserves air-route altitude");
		// Handoff to ground Auto clears boost VFX once when no hover pilot takes over
		const auto b2 = UpdateBoost(sub, false, 1.0, false, true, 0.5, 5.0);
		Check(b2 == continuousrail::RailBoost::GroundOff && !sub.wasBoosted,
		      "leaving airborne rail to ground clears boost VFX cleanly");
		const auto b3 = UpdateBoost(sub, false, 1.0, false, true, 0.5, 5.0);
		Check(b3 == continuousrail::RailBoost::None, "subsequent ground ticks defer cleanly");
	}

	// 4. Reference mode subscriber (unloaded far car) uses the same virtual floor height & momentum
	{
		Subscription sub{};
		Command cmd{};
		cmd.curX = 0.0; cmd.curY = 0.0; cmd.curZ = 20.0;
		cmd.curVx = 0.0; cmd.curVy = 10.0; cmd.curVz = 0.0;
		cmd.wantX = 0.0; cmd.wantY = 1.0; cmd.wantZ = 25.0;  // raw route Z floating 5 m above road
		cmd.wantVx = 0.0; cmd.wantVy = 10.0; cmd.wantVz = 0.0;
		cmd.floor = {true, 20.0, true, 20.0, false};
		cmd.dt = 0.1;
		const auto out = Step(sub, cmd);
		Check(Near(out.floorZ, 20.0), "Reference subscriber resolves onto virtual road floor instead of floating");
	}

	if (g_fail) return 1;
	std::printf("virtualphysics_test: all checks passed\n");
	return 0;
}
