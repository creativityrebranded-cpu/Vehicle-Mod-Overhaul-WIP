#pragma once
// VirtualPhysics (Actuation layer — Section 8 of notes/VEHICLE_DECISION_DESIGN_20261106.md).
// Unified subscription-based rigid-body physics backend for every non-Havok traffic vehicle:
//   - Far ground rail (Mode::Rail, ground routes)
//   - Far air / flight rail (Mode::Rail, air routes + unified thruster burn VFX)
//   - Unloaded far Reference mode (Mode::Reference)
//   - 140-160 m Havok handoff seam (AssistRailStep aligns state so Havok <-> VirtualPhysics is seamless)
// Pure C++, zero engine calls, offline-tested in tests/virtualphysics_test.cpp.
#include "continuousrail.h"
#include "bicycle.h"
#include <algorithm>
#include <cmath>

namespace virtualphysics
{
	struct FloorInput
	{
		bool haveRoad = false;
		double roadZ = 0.0;
		bool haveGround = false;
		double groundZ = 0.0;
		bool airRoute = false;
	};

	// Per-vehicle VirtualPhysics subscription state (replaces scattered rail/boost/floor flags).
	struct Subscription
	{
		continuousrail::VirtualBody vbody{};
		double lastFloorZ = 0.0;
		bool hasLastFloorZ = false;
		bool airborne = false;
		bool airFastBoost = false;
		bool wasBoosted = false;
		// The car model's own state (heading, speed, steering input), carried between steps.
		bool haveCar = false;
		bicycle::State car{};

		void ResetHandoff()
		{
			vbody.seeded = false;
			hasLastFloorZ = false;
			haveCar = false;
		}
	};

	struct Command
	{
		double curX = 0.0, curY = 0.0, curZ = 0.0;
		double curVx = 0.0, curVy = 0.0, curVz = 0.0;
		double wantX = 0.0, wantY = 0.0, wantZ = 0.0;
		double wantVx = 0.0, wantVy = 0.0, wantVz = 0.0;
		double maxHorizMps = 30.0;
		double maxVertMps = 16.0;
		double gravityMps2 = 9.81;
		double dt = 0.016;
		FloorInput floor{};

		// A car subscriber: on the ground it moves by the same car model the driving plan uses (bicycle.h), never a point.
		const bicycle::Spec* car = nullptr;
		double facing = 0.0;  // heading atan2(x, y) to start from
		double grade = 0.0;   // rise per metre along the nose
		// The subscriber's route, when it has one: where it should be `ahead` seconds after the start of this step. Without it the step
		// assumes a straight line back from the wanted point, which loses a turn when the step is long.
		bool (*route)(const void* ctx, double ahead, double& x, double& y, double& vx, double& vy) = nullptr;
		const void* routeCtx = nullptr;
	};

	struct Output
	{
		double posX = 0.0, posY = 0.0, posZ = 0.0;
		double velX = 0.0, velY = 0.0, velZ = 0.0;
		double floorZ = 0.0;
		double heading = 0.0;
		bool byCar = false;
	};

	// Single handoff seam aligner (140-160 m blend zone): keeps VirtualPhysics momentum & floor aligned
	// with live Havok physics so entering or leaving pure VirtualPhysics has zero velocity discontinuity.
	inline void SyncFromHavok(Subscription& sub, double vx, double vy, double vz, double z)
	{
		if (std::isfinite(vx) && std::isfinite(vy) && std::isfinite(vz)) {
			sub.vbody.vx = vx;
			sub.vbody.vy = vy;
			sub.vbody.vz = vz;
			sub.vbody.seeded = true;
			sub.haveCar = false;  // the real body moved it: the car model starts again from there
		}
		if (std::isfinite(z)) {
			sub.lastFloorZ = z;
			sub.hasLastFloorZ = true;
		}
	}

	// Unified rigid-body step over VirtualWorld's floor (ground suspension/gravity or air hover + per-axis hysteresis).
	inline constexpr double kGripG = 0.8;       // sideways grip as a share of gravity
	inline constexpr double kCarLostM = 8.0;    // further than this to the side of its line: the rail takes it back
	inline constexpr double kCarBehindM = 40.0; // falling behind is physics (it speeds up as a car does); this far is lost
	inline constexpr double kSliceS = 0.05;     // a slow caller's step is taken in slices, so the rate does not change the result
	inline constexpr double kMaxStepS = 2.0;

	// How often a virtual car needs stepping (seconds). 0: every frame. The motion is the same at any rate.
	inline double Interval(double distanceM, bool inView)
	{
		if (inView) return 0.0;
		return distanceM < 150.0 ? 0.1 : distanceM < 400.0 ? 0.5 : 1.0;
	}

	// The car's ground motion: steer at where it should be, then the car's own engine, brake, turn and grip limits.
	inline void DriveCar(Subscription& sub, const Command& cmd, double dt, Output& out)
	{
		const bicycle::Spec& k = *cmd.car;
		{
			const double dx = cmd.wantX - cmd.curX, dy = cmd.wantY - cmd.curY, v = std::hypot(cmd.wantVx, cmd.wantVy);
			const double side = v > 0.1 ? std::fabs(dx * cmd.wantVy - dy * cmd.wantVx) / v : std::hypot(dx, dy);
			if (side > kCarLostM || std::hypot(dx, dy) > kCarBehindM) { sub.haveCar = false; return; }
		}
		if (!sub.haveCar) {
			sub.car = {};
			sub.car.heading = cmd.facing;
			sub.car.speed = cmd.curVx * std::sin(cmd.facing) + cmd.curVy * std::cos(cmd.facing);
			sub.haveCar = true;
		}
		bicycle::State s = sub.car;
		s.x = cmd.curX; s.y = cmd.curY;
		const double fx = std::sin(s.heading), fy = std::cos(s.heading);
		const double wantSpeed = std::hypot(cmd.wantVx, cmd.wantVy);
		const bool backing = wantSpeed > 0.1 && cmd.wantVx * fx + cmd.wantVy * fy < -0.5 * wantSpeed;
		const double along = (cmd.wantX - s.x) * fx + (cmd.wantY - s.y) * fy;
		double speed = (backing ? -wantSpeed : wantSpeed) + std::clamp(along * 0.8, -3.0, 3.0);
		if (wantSpeed <= 0.1 && std::fabs(along) < 0.5) speed = 0.0;
		const double aimX = cmd.wantX - s.x + cmd.wantVx * 0.6, aimY = cmd.wantY - s.y + cmd.wantVy * 0.6;
		double input = 0.0;
		if (std::hypot(aimX, aimY) > 0.3 && (wantSpeed > 0.1 || std::fabs(along) >= 0.5)) {
			const bool rear = backing || speed < 0.0;
			const double aim = std::atan2(rear ? -aimX : aimX, rear ? -aimY : aimY);
			input = std::clamp(std::remainder(aim - s.heading, 6.283185307179586) * 2.0, -1.0, 1.0) * (rear ? -1.0 : 1.0);
		}
		// Grip: no faster than the turn it is making can hold.
		const double turn = std::fabs(std::tan(carmodel::WheelAngle(k.car, input, std::fabs(s.speed))));
		if (turn > 1e-4) {
			const double most = std::sqrt((k.drive.Valid() ? k.drive.friction : kGripG) * std::clamp(cmd.gravityMps2, 1.0, 25.0) * std::max(1.0, k.car.wheelbase) / turn);
			speed = std::clamp(speed, -most, most);
		}
		const bicycle::State n = bicycle::Step(s, { input, speed }, k, dt, cmd.grade);
		sub.car = n;
		out.posX = n.x; out.posY = n.y;
		out.velX = n.speed * std::sin(n.heading); out.velY = n.speed * std::cos(n.heading);
		out.heading = n.heading;
		out.byCar = true;
		sub.vbody.vx = out.velX; sub.vbody.vy = out.velY;
	}

	inline Output StepSlice(Subscription& sub, const Command& cmd)
	{
		const bool air = cmd.floor.airRoute || sub.airborne;
		const double floorZ = continuousrail::ResolveHeight(
			cmd.wantZ, cmd.floor.haveRoad, cmd.floor.roadZ, air,
			sub.lastFloorZ, sub.hasLastFloorZ, cmd.dt);
		sub.lastFloorZ = floorZ;
		sub.hasLastFloorZ = true;

		Output out{};
		out.floorZ = floorZ;
		continuousrail::StepVirtualBody(
			sub.vbody,
			cmd.curX, cmd.curY, cmd.curZ,
			cmd.curVx, cmd.curVy, cmd.curVz,
			cmd.wantX, cmd.wantY, floorZ,
			cmd.wantVx, cmd.wantVy, cmd.wantVz,
			air, cmd.gravityMps2, cmd.maxHorizMps, cmd.maxVertMps, cmd.dt,
			out.posX, out.posY, out.posZ, out.velX, out.velY, out.velZ);
		if (cmd.car && !air) DriveCar(sub, cmd, std::clamp(cmd.dt, 0.001, kSliceS), out);
		else sub.haveCar = false;
		return out;
	}

	// One step of any length up to kMaxStepS: the same equations whatever the caller's rate.
	inline Output Step(Subscription& sub, const Command& cmd)
	{
		const double total = std::clamp(std::isfinite(cmd.dt) ? cmd.dt : 0.016, 0.001, kMaxStepS);
		const int slices = std::max(1, int(std::ceil(total / kSliceS - 1e-9)));
		Command c = cmd;
		c.dt = total / slices;
		// wantX / wantY are where it should be at the end of the step; each slice aims at its own share of the way.
		const double endX = cmd.wantX, endY = cmd.wantY;
		Output out{};
		for (int i = 0; i < slices; ++i) {
			c.wantX = endX - cmd.wantVx * c.dt * (slices - 1 - i);
			c.wantY = endY - cmd.wantVy * c.dt * (slices - 1 - i);
			double x, y, vx, vy;
			if (cmd.route && cmd.route(cmd.routeCtx, c.dt * (i + 1), x, y, vx, vy)) { c.wantX = x; c.wantY = y; c.wantVx = vx; c.wantVy = vy; }
			out = StepSlice(sub, c);
			c.curX = out.posX; c.curY = out.posY; c.curZ = out.posZ;
			c.curVx = out.velX; c.curVy = out.velY; c.curVz = out.velZ;
		}
		return out;
	}

	// Unified airborne thruster-burn VFX update for any subscribed vehicle (Mode::Rail, Mode::Reference, or blend seam).
	// The far rail's steering (designed against sideways sliding): heading is 65% the way the car is moving and 35% the line
	// it follows, once it is moving faster than 1.5 m/s. Returns the direction to face.
	inline void Align(double velX, double velY, double& lineX, double& lineY)
	{
		const double v = std::hypot(velX, velY), len = std::hypot(lineX, lineY);
		if (!(v > 1.5)) return;
		if (len > 0.1) {
			lineX = 0.65 * (velX / v) + 0.35 * (lineX / len);
			lineY = 0.65 * (velY / v) + 0.35 * (lineY / len);
		} else {
			lineX = velX; lineY = velY;
		}
	}
	// The turn rate that brings a car facing (forwardX, forwardY) onto a direction, plus the curve's own rate.
	inline double YawRate(double forwardX, double forwardY, double dirX, double dirY, double feed = 0.0)
	{
		const double len = std::hypot(dirX, dirY);
		if (!(len > 0.05) || !std::isfinite(forwardX) || !std::isfinite(forwardY)) return 0.0;
		const double tx = dirX / len, ty = dirY / len;
		const double err = std::atan2(forwardX * ty - forwardY * tx, forwardX * tx + forwardY * ty);
		return std::isfinite(err) ? std::clamp(err * 5.0 + feed, -3.5, 3.5) : 0.0;
	}
	inline continuousrail::RailBoost UpdateBoost(Subscription& sub, bool railOwner, double physicsShare,
	                                             bool pilotHovering, bool haveGround, double agl, double speedMps)
	{
		sub.airborne = continuousrail::AirborneBoost(sub.airborne, haveGround, agl);
		sub.airFastBoost = continuousrail::AirForwardBoost(sub.airFastBoost, sub.airborne, speedMps);
		auto rb = continuousrail::RailBoostMode(railOwner, physicsShare, sub.airborne, sub.airFastBoost);
		if (rb == continuousrail::RailBoost::HoverVert || rb == continuousrail::RailBoost::HoverForward) {
			sub.wasBoosted = true;
		} else if (sub.wasBoosted) {
			sub.wasBoosted = false;
			if (!pilotHovering && rb == continuousrail::RailBoost::None) rb = continuousrail::RailBoost::GroundOff;
		}
		return rb;
	}
}
