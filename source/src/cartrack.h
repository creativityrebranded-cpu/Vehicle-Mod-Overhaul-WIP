// The car path recorder (2026-12-24): one story per car. Observation only; nothing here moves or decides anything.
#pragma once
#include <cmath>
#include <string>

namespace cartrack
{
	enum Flag : unsigned { kUnderGround = 1, kInAir = 2, kOffRoute = 4, kStopped = 8, kBodyApart = 16 };
	struct Point { double x = 0, y = 0, z = 0; };
	struct Look {
		Point car, body, route; double ground = 0;
		bool hasBody = false, hasGround = false, hasRoute = false;
		bool terrainOnly = false;  // the ground is the terrain height: a road deck may stand above it, so it cannot say in_air
	};
	constexpr double kUnderM = 5.0, kAirM = 4.0, kOffRouteM = 8.0, kBodyM = 5.0, kStillM = 0.5, kStillS = 5.0;
	constexpr double kPathM = 10.0, kPathS = 1.0, kMoveNoteS = 0.05;  // a path line every 10 m, or once a second while moving

	// stillSeconds: how long the car has not moved. A car is only "stopped" when it has a route to be on.
	inline unsigned Flags(const Look& l, double stillSeconds) {
		unsigned f = 0;
		if (l.hasGround && l.car.z < l.ground - kUnderM) f |= kUnderGround;
		// Above the ground is only wrong when the route under it is a ground route (an air route's points stand well above).
		if (l.hasGround && !l.terrainOnly && l.car.z > l.ground + kAirM && !(l.hasRoute && l.route.z > l.ground + kAirM)) f |= kInAir;
		if (l.hasRoute && std::hypot(l.car.x - l.route.x, l.car.y - l.route.y) > kOffRouteM) f |= kOffRoute;
		if (l.hasRoute && stillSeconds >= kStillS) f |= kStopped;
		if (l.hasBody && std::hypot(std::hypot(l.body.x - l.car.x, l.body.y - l.car.y), l.body.z - l.car.z) > kBodyM) f |= kBodyApart;
		return f;
	}
	inline std::string Names(unsigned f) {
		if (!f) return "ok";
		static const char* const names[] = { "under_ground", "in_air", "off_route", "stopped", "body_apart" };
		std::string s;
		for (int i = 0; i < 5; ++i) if (f & (1u << i)) { if (!s.empty()) s += '+'; s += names[i]; }
		return s;
	}
	// A move faster than any car drives (150 m/s), with 5 m of slack.
	inline bool Jumped(double moved, double seconds) { return moved > 150.0 * seconds + 5.0; }

	// Named by whoever moves a car or its body; a jump with no name in the last moments is "cause_unknown". `who` must be a literal.
	void Moved(unsigned vehicle, const char* who);
	// A body has just been built for this car (any thread). The watch goes to the new bodies first, the farthest cars first,
	// so the first code that moves one is caught.
	void Born(unsigned vehicle, unsigned bodyId);
	void Tick(const unsigned* vehicles, int count);  // the game thread, every frame
	// The function trace: which function acted on which car, on which thread, and who called it (module offsets; the FVO
	// ones resolve with the build's .map file). The same call from the same place prints at most once a second, with a count.
	void Trace(unsigned vehicle, const char* function);
	void TraceRef(unsigned long long ref, const char* function);
}
