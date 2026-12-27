#pragma once
// VirtualWorld (World layer — Section 2 of notes/VEHICLE_DECISION_DESIGN_20261106.md).
// Pure read-only virtual surface truth shared by all near planners and far VirtualPhysics subscribers.
// Queries worldroad (Ray -> Shape -> Saved) first, falling back to navmap terrain so high-altitude air
// routes and unloaded far cells always resolve from one authoritative floor source without duplicate work.
#include "continuousrail.h"
#include "navmap.h"
#include "worldroad.h"
#include <cmath>

namespace virtualworld
{
	struct FloorSample
	{
		bool haveRoad = false;    // true when a measured road/bridge deck was found
		double roadZ = 0.0;       // measured road deck height (m)
		bool haveGround = false;  // true when either road deck or terrain navmap was found
		double groundZ = 0.0;     // best ground height below refZ (m)
		double agl = 0.0;         // height above groundZ (m) when haveGround is true
		bool airRoute = false;    // true when refZ is well above the road deck (air lane)
	};

	// Single authoritative floor query for any world point (x, y, refZ).
	// Decides nothing; returns pure geometry facts for Route, Plan, and VirtualPhysics.
	// allowNavmap MUST be false on worker/Havok physics threads (navmap is main-thread only; worldroad is thread-safe).
	inline FloorSample QueryFloor(double x, double y, double refZ, bool prevAirHint = false, bool allowNavmap = false)
	{
		FloorSample out{};
		if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(refZ)) return out;
		worldroad::Road road{};
		bool haveRoad = worldroad::At(x, y, refZ, continuousrail::kRoadSearchNearM, road);
		if (!haveRoad) haveRoad = worldroad::At(x, y, refZ, continuousrail::kRoadSearchWideM, road);
		if (haveRoad && std::isfinite(road.z)) {
			out.haveRoad = true;
			out.roadZ = road.z;
			out.haveGround = true;
			out.groundZ = road.z;
			out.agl = refZ - road.z;
			out.airRoute = (out.agl > continuousrail::kAirRouteGapM) || prevAirHint;
			return out;
		}
		if (allowNavmap) {
			const auto floor = navmap::At(x, y, refZ + 2.0);
			if (floor.haveGround && std::isfinite(floor.ground)) {
				out.haveGround = true;
				out.groundZ = double(floor.ground);
				out.agl = refZ - out.groundZ;
				out.airRoute = (out.agl > continuousrail::kAirRouteGapM) || prevAirHint;
				return out;
			}
		}
		out.airRoute = prevAirHint;
		return out;
	}

	// The body's tilt from the road under its front, rear and sides (nose up and left side up are positive).
	struct Attitude { bool ok = false; double pitch = 0.0, roll = 0.0; };
	inline Attitude QueryAttitude(double x, double y, double roadZ, double heading, double halfLength, double halfWidth)
	{
		const double fx = std::sin(heading), fy = std::cos(heading), rx = fy, ry = -fx;
		const auto f = QueryFloor(x + fx * halfLength, y + fy * halfLength, roadZ);
		const auto b = QueryFloor(x - fx * halfLength, y - fy * halfLength, roadZ);
		const auto r = QueryFloor(x + rx * halfWidth, y + ry * halfWidth, roadZ);
		const auto l = QueryFloor(x - rx * halfWidth, y - ry * halfWidth, roadZ);
		Attitude out{};
		for (const auto* s : { &f, &b, &r, &l })
			if (!s->haveRoad || std::fabs(s->roadZ - roadZ) > 1.5) return out;
		out.ok = true;
		out.pitch = std::atan2(f.roadZ - b.roadZ, 2.0 * halfLength);
		out.roll = std::atan2(l.roadZ - r.roadZ, 2.0 * halfWidth);
		return out;
	}
}
