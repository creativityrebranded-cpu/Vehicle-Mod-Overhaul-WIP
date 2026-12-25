#include "../src/cartrack.h"
#include <cstdio>
int main() {
	using namespace cartrack;
	int bad = 0;
	const auto check = [&](bool ok, const char* what) { if (!ok) { ++bad; std::printf("FAIL %s\n", what); } };
	Look l; l.hasGround = true; l.ground = 3; l.hasRoute = true; l.route = { 0, 0, 3 }; l.car = { 0, 0, 3.5 };
	check(Flags(l, 0) == 0, "on the road is fine");
	l.car.z = -104; check(Flags(l, 0) == kUnderGround, "under the map");
	l.car.z = 45; check(Flags(l, 0) == kInAir, "in the air on a ground route");
	l.route.z = 45; check(Flags(l, 0) == 0, "flying on an air route");
	l.route.z = 3; l.car = { 20, 0, 3 }; check(Flags(l, 6) == (kOffRoute | kStopped), "off route and stopped");
	l.car = { 0, 0, 3 }; l.hasBody = true; l.body = { 0, 600, 3 }; check(Flags(l, 0) == kBodyApart, "body elsewhere");
	l.hasGround = false; l.hasBody = false; l.car.z = -104; check(Flags(l, 0) == 0, "no ground known: no claim");
	l.hasGround = true; l.ground = -11; l.terrainOnly = true; l.hasRoute = false; l.car.z = 3; check(Flags(l, 0) == 0, "terrain under a road deck is not in_air");
	l.ground = 3; l.car.z = -104; check(Flags(l, 0) == kUnderGround, "terrain still says under the map");
	check(Names(kUnderGround | kStopped) == "under_ground+stopped", "names");
	check(!Jumped(5, 0.1) && Jumped(990, 0.3), "jumps");
	std::printf(bad ? "cartrack: %d FAILED\n" : "cartrack: ok\n", bad);
	return bad != 0;
}
