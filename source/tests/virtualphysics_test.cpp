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
	{ // a far car's image on its route (2026-12-26): stepped every frame it never stands still, jumps or goes back
		struct Road { double y; } road{ 0.0 };
		virtualphysics::Subscription sub;
		bicycle::Spec spec{};
		double x = 0.0, y = 0.0, z = 0.0, vx = 0.0, vy = 10.0, vz = 0.0;
		double back = 0.0, biggest = 0.0, side = 0.0;
		int still = 0;
		for (int i = 0; i < 600; ++i) {
			road.y = y;
			virtualphysics::Command c{};
			c.curX = x; c.curY = y; c.curZ = z; c.curVx = vx; c.curVy = vy; c.curVz = vz;
			c.dt = 1.0 / 60.0; c.wantY = y + 10.0 * c.dt; c.wantVy = 10.0; c.maxHorizMps = 16.0;
			c.floor.haveRoad = c.floor.haveGround = true;
			c.car = &spec;
			c.routeCtx = &road;
			c.route = [](const void* ctx, double ahead, double& wx, double& wy, double& wvx, double& wvy) {
				wx = 0.0; wy = static_cast<const Road*>(ctx)->y + 10.0 * ahead; wvx = 0.0; wvy = 10.0; return true; };
			const auto o = virtualphysics::Step(sub, c);
			const double moved = o.posY - y;
			if (moved < -back) back = -moved;
			if (moved > biggest) biggest = moved;
			if (i > 60 && moved < 0.05) ++still;
			side = std::fmax(side, std::fabs(o.posX));
			x = o.posX; y = o.posY; z = o.posZ; vx = o.velX; vy = o.velY; vz = o.velZ;
		}
		std::printf("image on route: travelled %.1f m, back %.3f, biggest step %.3f, still %d, sideways %.3f\n", y, back, biggest, still, side);
		Check(y > 80.0 && y < 115.0, "it keeps the route's pace");
		Check(back < 1e-6 && still == 0, "it never goes back or stands still");
		Check(biggest < 0.3 && side < 0.1, "no jumps and no sideways snaps");
	}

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

	// The car subscriber: its own engine and turn limits, and the same result at a high and a low rate.
	{
		bicycle::Spec spec{};
		const auto drive = [&](double rate, double seconds, double vx, double vy) {
			Subscription sub{};
			Command c{};
			c.car = &spec; c.gravityMps2 = 9.81; c.dt = rate;
			c.wantVx = vx; c.wantVy = vy;
			Output o{};
			for (double t = 0; t < seconds - 1e-9; t += rate) {
				c.wantX = vx * (t + rate); c.wantY = vy * (t + rate);
				o = Step(sub, c);
				c.curX = o.posX; c.curY = o.posY; c.curZ = o.posZ; c.curVx = o.velX; c.curVy = o.velY; c.curVz = o.velZ;
			}
			return o;
		};
		const auto soon = drive(0.05, 1.0, 0.0, 12.0);
		Check(soon.byCar && std::hypot(soon.velX, soon.velY) <= spec.accel * 1.0 + 0.05, "a car speeds up no faster than its engine");
		const auto fast = drive(0.05, 4.0, 0.0, 8.0), slow = drive(1.0, 4.0, 0.0, 8.0);
		Check(std::hypot(fast.posX - slow.posX, fast.posY - slow.posY) < 0.5, "a slow rate ends where a fast rate does");
		const auto side = drive(0.05, 0.5, 8.0, 0.0);
		Check(std::fabs(side.posX) < 0.5, "a car cannot move sideways from rest");
		Check(Interval(50.0, true) == 0.0 && Interval(100.0, false) < Interval(600.0, false), "rate follows view and distance");

		// The car record: values as the game holds them.
		carcap::Drive d; d.mass = 2000; d.radius = 0.5; d.friction = 2.0; d.minRpm = 1000; d.optRpm = 5500; d.maxRpm = 7500; d.maxTorque = 500;
		d.torqueAtMin = d.torqueAtMax = 0.8; d.primary = 3.5; d.reverse = -2.0; d.share = 1.0; d.brakeTorque = 6000; d.gears = 2; d.gear[0] = 2.0; d.gear[1] = 1.0; d.shiftDown = 3500; d.shiftUp = 6500; d.shiftDelay = 0.2;
		const double v = 5500.0 / 60.0 / (2.0 * 3.5) * 6.283185307 * 0.5;  // first gear at the optimum rpm
		Check(d.Valid() && Near(d.Accel(v), 500 * 7.0 / 0.5 / 2000), "acceleration is the game's torque through the gear to the wheel");
		Check(Near(d.Brake(), 6000 / 0.5 / 2000.0), "braking is the game's brake torque at the wheel");
		Check(d.Top() > v && d.Accel(d.Top() + 1.0) == 0.0, "no drive past the top gear's limiter");
		carcap::Drive heavy = d; heavy.mass = 4000;
		Check(Near(heavy.Accel(v), d.Accel(v) / 2), "a heavier car inherits a slower pull");
		bicycle::Spec own; own.drive = d; bicycle::State rest; const auto pulled = bicycle::Step(rest, bicycle::Control{0, 10}, own, 0.1);
		Check(Near(pulled.speed, d.Accel(0) * 0.1) || std::fabs(pulled.speed - d.Accel(0) * 0.1) < 1e-6, "the car model uses the car's own pull");
		Check(!carcap::Drive{}.Valid(), "an unread car keeps the fallback values");

		// A turn at a slow update rate: with its route, the car ends where the fast rate puts it.
		const auto turn = [](double rate) {
			const auto route = [](const void* from, double ahead, double& x, double& y, double& vx, double& vy) {
				const double a = 9.0 * (*static_cast<const double*>(from) + ahead) / 30.0;
				x = 30 - 30 * std::cos(a); y = 30 * std::sin(a); vx = 9 * std::sin(a); vy = 9 * std::cos(a); return true;
			};
			bicycle::Spec k; Subscription sub{}; Command c{}; Output o{};
			c.car = &k; c.gravityMps2 = 9.81; c.dt = rate; c.curVy = 9.0; c.route = route;
			for (int i = 0; i * rate < 5.0 - 1e-9; ++i) {
				const double from = i * rate; c.routeCtx = &from;
				route(&from, rate, c.wantX, c.wantY, c.wantVx, c.wantVy);
				o = Step(sub, c);
				c.curX = o.posX; c.curY = o.posY; c.curVx = o.velX; c.curVy = o.velY;
			}
			return o;
		};
		const auto quick = turn(0.05), rare = turn(1.0);
		Check(std::hypot(quick.posX - rare.posX, quick.posY - rare.posY) < 0.5, "a slow update rate follows the same turn");
	}

	if (g_fail) return 1;
	std::printf("virtualphysics_test: all checks passed\n");
	return 0;
}
