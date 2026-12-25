#pragma once
// VirtualPhysics (Actuation layer — Section 8 of notes/VEHICLE_DECISION_DESIGN_20261106.md).
// Unified subscription-based rigid-body physics backend for every non-Havok traffic vehicle:
//   - Far ground rail (Mode::Rail, ground routes)
//   - Far air / flight rail (Mode::Rail, air routes + unified thruster burn VFX)
//   - Unloaded far Reference mode (Mode::Reference)
//   - 140-160 m Havok handoff seam (AssistRailStep aligns state so Havok <-> VirtualPhysics is seamless)
// Pure C++, zero engine calls, offline-tested in tests/virtualphysics_test.cpp.
#include "continuousrail.h"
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

		void ResetHandoff()
		{
			vbody.seeded = false;
			hasLastFloorZ = false;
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
	};

	struct Output
	{
		double posX = 0.0, posY = 0.0, posZ = 0.0;
		double velX = 0.0, velY = 0.0, velZ = 0.0;
		double floorZ = 0.0;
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
		}
		if (std::isfinite(z)) {
			sub.lastFloorZ = z;
			sub.hasLastFloorZ = true;
		}
	}

	// Unified rigid-body step over VirtualWorld's floor (ground suspension/gravity or air hover + per-axis hysteresis).
	inline Output Step(Subscription& sub, const Command& cmd)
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
		return out;
	}

	// Unified airborne thruster-burn VFX update for any subscribed vehicle (Mode::Rail, Mode::Reference, or blend seam).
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
