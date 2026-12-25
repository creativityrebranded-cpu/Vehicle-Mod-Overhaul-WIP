#pragma once
// Continuous traffic motion controller policy (pure C++, offline-tested in continuousrail_test.cpp).
// Unifies routed traffic onto one continuous spline controller from 0 m to horizon:
//  1. Single-truth bidirectional road height (lifts underground points up AND lowers airborne ground-route points down).
//  2. Smooth headway braking behind both other traffic cars and the player / player's vehicle.
//  3. Contact-only Havok handoff (stays on rail until the player enters, rams, or damages the vehicle).
//  4. Zero mid-view pop-in (never hides an already-railed or grounded car for 3 s when 3D loads).
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace continuousrail
{
	constexpr double kRoadSearchNearM = 4.5;      // tight window first (prefers the closest deck on overpasses)
	constexpr double kRoadSearchWideM = 35.0;     // wide fallback (rescues underground or floating ground-route points)
	constexpr double kAirRouteGapM = 12.0;        // route line more than this above road is treated as an air route
	constexpr double kMaxVertRateMps = 14.0;      // smooth downward vertical slew when adjusting height in view
	constexpr double kMaxRiseRateMps = 60.0;      // fast upward slew so steep uphill climbs never lag underground
	constexpr double kPlayerStopM = 8.5;          // stop distance behind player or player's vehicle
	constexpr double kPlayerSlowM = 24.0;         // start braking distance behind player or player's vehicle
	constexpr double kPlayerLatM = 3.2;           // lateral corridor half-width for player yield
	constexpr double kContactDistM = 4.2;         // physical ram/contact distance from player vehicle
	constexpr unsigned long long kDisruptMs = 8000; // Havok physics duration after player ram/impact
	constexpr double kAirBoostOnM = 2.5;          // AGL above road/ground to ignite vertical hover thruster burn
	constexpr double kAirBoostOffM = 1.5;         // AGL below which hover thruster burn turns off (hysteresis)
	constexpr double kAirForwardBoostOnMps = 22.0;  // airborne rail speed to also ignite rear forward boosters
	constexpr double kAirForwardBoostOffMps = 18.0; // hysteresis off speed for rear forward boosters
	constexpr double kWellWrongWayOnRad = 1.134464; // 65 deg: forward-only well hands off to energy plan to reverse/3-point turn
	constexpr double kWellWrongWayOffRad = 0.785398; // 45 deg: aligned enough for forward well to resume safely
	constexpr double kSameWindowMaxShiftM = 1.5;   // max distance from car to new sliding-window path to keep blend active
	constexpr double kSingularWellMaxPeak = 12.0;  // reject centrewell numerical blow-ups above this grip peak
	constexpr double kSingularWellMaxLen = 200.0;  // reject centrewell numerical blow-ups above this path length (m)
	constexpr double kNarrowDeckHalfWidthM = 4.5;  // decks/ramps narrower than this clamp lateral pass strictly inside the deck
	constexpr double kNarrowDeckCurbMarginM = 0.35; // safety margin inside narrow deck curb
	constexpr double kFallenBelowDeckM = 4.0;      // ground car more than this below its measured road deck is stranded off-viaduct
	constexpr unsigned long long kFallenDeckHoldMs = 3000; // must stay below deck this long before out-of-view rescue
	// Mirrored rigid-body virtual-floor rail physics (matches native vehicle momentum + per-axis hysteresis, zero jitter):
	constexpr double kRailDeadbandXYM = 0.08;      // per-axis XY hysteresis cushion (m)
	constexpr double kRailDeadbandZM = 0.06;       // vertical hysteresis cushion on virtual floor (m)
	constexpr double kRailMaxAccelXY = 12.0;       // max horizontal acceleration (m/s^2, mimics native tyres/engine)
	constexpr double kRailMaxAccelZ = 14.0;        // max vertical acceleration (m/s^2, mimics suspension/thrusters)
	constexpr double kRailSpringK = 36.0;          // critically damped virtual suspension stiffness (s^-2)
	constexpr double kRailSpringDamp = 12.0;       // 2 * sqrt(kRailSpringK) = 12.0 -> zero oscillation
	constexpr double kRailHoverK = 16.0;           // critically damped air-route hover stiffness (s^-2)
	constexpr double kRailHoverDamp = 8.0;         // 2 * sqrt(kRailHoverK) = 8.0 -> smooth hover inertia

	struct VirtualBody {
		double vx = 0.0, vy = 0.0, vz = 0.0;
		bool seeded = false;
	};

	enum class RailBoost : std::uint8_t { None = 0, GroundOff = 1, HoverVert = 2, HoverForward = 3 };

	// Single-truth bidirectional height for a rail or ground-pilot sample.
	// If a road surface is above lineZ, ALWAYS lift (no air route flies underground).
	// If a road surface is below lineZ and !airRoute, ALWAYS lower onto the road.
	inline double ResolveHeight(double lineZ, bool haveRoad, double roadZ, bool airRoute,
	                            double prevZ, bool hasPrevZ, double dt)
	{
		if (!std::isfinite(lineZ)) return hasPrevZ ? prevZ : 0.0;
		double wantZ = lineZ;
		if (haveRoad && std::isfinite(roadZ)) {
			if (roadZ > lineZ || !airRoute) wantZ = roadZ;
		}
		if (!hasPrevZ || !std::isfinite(prevZ) || !(dt > 0.0)) return wantZ;
		const double clampedDt = std::min(dt, 0.25);
		const double upStep = kMaxRiseRateMps * clampedDt;
		const double downStep = kMaxVertRateMps * clampedDt;
		return std::clamp(wantZ, prevZ - downStep, prevZ + upStep);
	}

	// 1D headway speed cap behind the player or player's vehicle in the same lane.
	inline double PlayerHeadwayCap(double baseSpeed, double fwd, double lat, double dz)
	{
		if (!std::isfinite(baseSpeed) || baseSpeed <= 0.0) return 0.0;
		if (std::fabs(dz) > 4.5 || std::fabs(lat) >= kPlayerLatM) return baseSpeed;
		if (fwd <= -1.0 || fwd >= kPlayerSlowM) return baseSpeed;
		if (fwd <= kPlayerStopM) return 0.0;
		return std::min(baseSpeed, baseSpeed * ((fwd - kPlayerStopM) / (kPlayerSlowM - kPlayerStopM)));
	}

	// True when the continuous rail controller should own this routed traffic vehicle (0 m to horizon).
	inline bool KeepOnRail(bool playerDriving, bool disrupted, bool chassisReady, bool hasPath)
	{
		return !playerDriving && !disrupted && chassisReady && hasPath;
	}

	// True when a player vehicle is physically colliding with / ramming a traffic car, triggering Havok handoff.
	inline bool ContactDisrupt(double distXY, double dz, double playerSpeed)
	{
		return std::isfinite(distXY) && std::isfinite(dz) && std::isfinite(playerSpeed) &&
		       distXY < kContactDistM && std::fabs(dz) < 3.0 && playerSpeed > 2.0;
	}

	// Zero-pop-in visibility rule: never hide a car that is already on its rail or close to ground.
	inline bool ShouldHideNewModel(bool playerDriving, bool onRail, double offLineXY, double offLineZ,
	                               bool hasGround, double offGroundZ, unsigned long long ageMs)
	{
		if (playerDriving || ageMs >= 3000) return false;
		if (onRail && offLineXY <= 6.0 && offLineZ <= 6.0) return false;
		if (hasGround && offGroundZ <= 4.0) return false;
		return true;
	}

	// Hysteresis AGL check so airborne rail/blended cars ignite hover thruster burn VFX without flickering on bumps/overpasses.
	inline bool AirborneBoost(bool wasAirborne, bool haveGround, double agl)
	{
		if (!haveGround || !std::isfinite(agl)) return wasAirborne;
		return wasAirborne ? (agl > kAirBoostOffM) : (agl > kAirBoostOnM);
	}

	// Fast airborne cruise also lights rear forward booster VFX (matches main hover).
	inline bool AirForwardBoost(bool wasForward, bool airborne, double speed)
	{
		if (!airborne || !std::isfinite(speed)) return false;
		return wasForward ? (speed >= kAirForwardBoostOffMps) : (speed >= kAirForwardBoostOnMps);
	}

	// Unified booster VFX state for a FleetRail vehicle (pure rail, reference rail, or 140-160 m blend zone).
	inline RailBoost RailBoostMode(bool railOwner, double physicsShare, bool airborne, bool forwardBoost)
	{
		if (!railOwner) return RailBoost::None;
		if (airborne) return forwardBoost ? RailBoost::HoverForward : RailBoost::HoverVert;
		if (physicsShare <= 0.0) return RailBoost::GroundOff;
		return RailBoost::None;
	}

	// True when a lane car is turned too far sideways/backwards for the forward-only centre-line well to drive safely
	// (prevents driving straight forward into bridge guardrails instead of reversing / 3-point turning via energyplan).
	inline bool WellHeadingBad(bool recovering, double absHeadingErrRad)
	{
		if (!std::isfinite(absHeadingErrRad)) return false;
		return recovering ? (absHeadingErrRad > kWellWrongWayOffRad) : (absHeadingErrRad > kWellWrongWayOnRad);
	}

	// True when a refreshed FleetRail path is just a shifted sliding window of the same route (keep blend active, no 0.75 s flicker).
	inline bool SameRouteWindow(bool hadOld, double shiftDistM, double currentOffsetM)
	{
		return hadOld && std::isfinite(shiftDistM) && std::isfinite(currentOffsetM) &&
		       shiftDistM <= kSameWindowMaxShiftM && currentOffsetM <= kSameWindowMaxShiftM;
	}

	// Rejects singular / blown-up centrewell rollouts before they can command a hard swerve over a curb or parapet.
	inline bool SingularWell(double gripPeak, double pathLength, double maxOffset, double laneHalfWidth)
	{
		if (!std::isfinite(gripPeak) || !std::isfinite(pathLength) || !std::isfinite(maxOffset)) return true;
		const double maxAllowedOffset = std::max(3.5, (std::isfinite(laneHalfWidth) ? laneHalfWidth : 3.5) + 0.5);
		return gripPeak > kSingularWellMaxPeak || pathLength > kSingularWellMaxLen || maxOffset > maxAllowedOffset;
	}

	// Lateral pass half-limit on narrow decks/ramps so cars queue behind stopped traffic instead of swerving over curbs.
	// Returns <= 0 on wide roads where normal passing is unrestricted.
	inline double NarrowDeckLimit(double laneHalfWidth, double carHalfWidth)
	{
		if (!std::isfinite(laneHalfWidth) || !std::isfinite(carHalfWidth) || laneHalfWidth > kNarrowDeckHalfWidthM) return 0.0;
		return std::max(0.15, laneHalfWidth - carHalfWidth - kNarrowDeckCurbMarginM);
	}

	// True when a ground-route car has fallen off an elevated road/viaduct onto terrain well below the measured deck.
	inline bool FallenBelowDeck(bool haveDeckRoad, double deckZ, double carZ, unsigned long long belowMs)
	{
		return haveDeckRoad && std::isfinite(deckZ) && std::isfinite(carZ) &&
		       (deckZ - carZ) > kFallenBelowDeckM && belowMs >= kFallenDeckHoldMs;
	}

	// Clamps a rail position update (target - cur) per axis to the vehicle's physical max 3D velocity * dt,
	// guaranteeing no single-frame teleport or flicker beyond what the vehicle can physically handle.
	inline void ClampRailStep3D(double curX, double curY, double curZ,
	                            double& targetX, double& targetY, double& targetZ,
	                            double& velX, double& velY, double& velZ,
	                            double maxHorizMps, double maxVertMps, double dt)
	{
		if (!(dt > 0.0) || !std::isfinite(dt)) return;
		const double clampedDt = std::min(dt, 0.1);
		const double hCap = std::max(4.0, std::isfinite(maxHorizMps) ? maxHorizMps : 30.0);
		const double vCap = std::max(4.0, std::isfinite(maxVertMps) ? maxVertMps : 16.0);
		const double maxDX = hCap * clampedDt;
		const double maxDY = hCap * clampedDt;
		const double maxDZ = vCap * clampedDt;
		if (std::isfinite(curX) && std::isfinite(targetX)) {
			const double dx = std::clamp(targetX - curX, -maxDX, maxDX);
			targetX = curX + dx;
			velX = std::clamp(dx / clampedDt, -hCap, hCap);
		}
		if (std::isfinite(curY) && std::isfinite(targetY)) {
			const double dy = std::clamp(targetY - curY, -maxDY, maxDY);
			targetY = curY + dy;
			velY = std::clamp(dy / clampedDt, -hCap, hCap);
		}
		if (std::isfinite(curZ) && std::isfinite(targetZ)) {
			const double dz = std::clamp(targetZ - curZ, -maxDZ, maxDZ);
			targetZ = curZ + dz;
			velZ = std::clamp(dz / clampedDt, -vCap, vCap);
		}
	}

	// Deadband helper: returns 0 inside [-band, +band], smoothly ramps outside so micro-bumps never jitter.
	inline double Deadband(double err, double band)
	{
		if (!std::isfinite(err)) return 0.0;
		if (err > band) return err - band;
		if (err < -band) return err + band;
		return 0.0;
	}

	// Mirrored rigid-body virtual-floor physics step for FleetRail:
	// - Uses per-axis hysteresis (deadband) + finite 3D acceleration (true momentum/inertia) on X, Y, Z.
	// - On ground routes (!airRoute), treats floorZ as a virtual solid road floor with critically-damped suspension
	//   and gravity so the car rides hills/ramps smoothly and never sinks below floorZ or jitters.
	// - On air routes (airRoute), uses critically-damped hover dynamics with finite vertical thrust.
	inline void StepVirtualBody(VirtualBody& vb,
	                            double curX, double curY, double curZ,
	                            double curVx, double curVy, double curVz,
	                            double wantX, double wantY, double floorZ,
	                            double wantVx, double wantVy, double wantVz,
	                            bool airRoute, double gravityMps2,
	                            double maxHorizMps, double maxVertMps, double dt,
	                            double& outX, double& outY, double& outZ,
	                            double& outVx, double& outVy, double& outVz)
	{
		if (!vb.seeded) {
			vb.vx = std::isfinite(curVx) ? curVx : 0.0;
			vb.vy = std::isfinite(curVy) ? curVy : 0.0;
			vb.vz = std::isfinite(curVz) ? curVz : 0.0;
			vb.seeded = true;
		}
		const double clampedDt = std::clamp(std::isfinite(dt) ? dt : 0.016, 0.001, 0.1);
		const double hCap = std::max(4.0, std::isfinite(maxHorizMps) ? maxHorizMps : 30.0);
		const double vCap = std::max(4.0, std::isfinite(maxVertMps) ? maxVertMps : 16.0);
		const double g = std::clamp(std::isfinite(gravityMps2) ? gravityMps2 : 9.81, 1.0, 25.0);

		// Horizontal X/Y: deadband position error + desired spline velocity, slew velocity at physical acceleration cap.
		const double ex = Deadband(wantX - curX, kRailDeadbandXYM);
		const double ey = Deadband(wantY - curY, kRailDeadbandXYM);
		const double desVx = std::clamp((std::isfinite(wantVx) ? wantVx : 0.0) + ex * 3.0, -hCap, hCap);
		const double desVy = std::clamp((std::isfinite(wantVy) ? wantVy : 0.0) + ey * 3.0, -hCap, hCap);
		const double maxDvXY = kRailMaxAccelXY * clampedDt;
		vb.vx = std::clamp(vb.vx + std::clamp(desVx - vb.vx, -maxDvXY, maxDvXY), -hCap, hCap);
		vb.vy = std::clamp(vb.vy + std::clamp(desVy - vb.vy, -maxDvXY, maxDvXY), -hCap, hCap);

		// Vertical Z: virtual road floor suspension + gravity (ground) or critically-damped hover (air).
		const double ez = Deadband(floorZ - curZ, kRailDeadbandZM);
		const double targetVz = std::isfinite(wantVz) ? wantVz : 0.0;
		double az = 0.0;
		if (airRoute) {
			az = kRailHoverK * ez + kRailHoverDamp * (targetVz - vb.vz);
		} else {
			if (curZ > floorZ + 0.35) {
				// Airborne above the virtual floor: real planet gravity pulls the car smoothly down onto the road.
				az = -g;
			} else {
				// Virtual suspension contact on the virtual floor: critically damped spring-damper, zero bounce.
				az = kRailSpringK * ez + kRailSpringDamp * (targetVz - vb.vz);
			}
		}
		az = std::clamp(az, -kRailMaxAccelZ, kRailMaxAccelZ);
		vb.vz = std::clamp(vb.vz + az * clampedDt, -vCap, vCap);

		outX = curX + vb.vx * clampedDt;
		outY = curY + vb.vy * clampedDt;
		outZ = curZ + vb.vz * clampedDt;

		// Hard virtual-floor support on ground routes: wheels never sink beneath the virtual road surface.
		if (!airRoute && std::isfinite(floorZ) && outZ < floorZ - 0.05) {
			outZ = floorZ;
			if (vb.vz < targetVz) vb.vz = std::clamp(targetVz, -vCap, vCap);
		}

		outVx = vb.vx;
		outVy = vb.vy;
		outVz = vb.vz;
	}
}
