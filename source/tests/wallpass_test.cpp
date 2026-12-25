#include "wallpass.h"
#include <cstdio>

namespace
{
	int g_failures = 0;
	void Check(bool cond, const char* name)
	{
		if (!cond) {
			std::fprintf(stderr, "FAIL: %s\n", name);
			++g_failures;
		}
	}
}

int main()
{
	using wallpass::Allow;
	using wallpass::Facts;

	// 1. Right after load (listed == false, g_idCount == 0): saved traffic car must pass.
	{
		Facts f{};
		f.hasOwner = true;
		f.savedVehicle = true;
		Check(Allow(f), "saved traffic vehicle passes at load when no pilots are listed");
	}

	// 2. Older save without FlightStates: any non-player vehicle with a component/built chassis passes.
	{
		Facts f{};
		f.hasOwner = true;
		f.knownVehicle = true;
		Check(Allow(f), "known non-player vehicle passes on older saves without FlightStates");
	}

	// 3. Empty-held or traffic-made vehicle passes even when no pilots are listed.
	{
		Facts f{};
		f.hasOwner = true;
		f.emptyHeld = true;
		Check(Allow(f), "empty-held vehicle passes with no active pilots");

		Facts m{};
		m.hasOwner = true;
		m.madeVehicle = true;
		Check(Allow(m), "made traffic vehicle passes with no active pilots");
	}

	// 4. Player's own rover under manual driving does NOT bypass LoadedAreaBound.
	{
		Facts f{};
		f.hasOwner = true;
		f.ownRover = true;
		f.knownVehicle = true;
		f.savedVehicle = true;
		Check(!Allow(f), "player rover under manual control stays under normal LoadedAreaBound");
	}

	// 5. Player's own rover under FVO autopilot (listed == true) DOES pass.
	{
		Facts f{};
		f.hasOwner = true;
		f.ownRover = true;
		f.listed = true;
		Check(Allow(f), "player rover under FVO autopilot passes");
	}

	// 6. Non-vehicle world bodies (projectiles, clutter, unowned bodies, NPCs) do NOT pass.
	{
		Facts unowned{};
		Check(!Allow(unowned), "unowned body does not pass");

		Facts clutter{};
		clutter.hasOwner = true;
		Check(!Allow(clutter), "non-vehicle reference does not pass");
	}

	// 7. Body already in published body set passes immediately.
	{
		Facts f{};
		f.inBodySet = true;
		Check(Allow(f), "body in published body set passes");
	}

	if (g_failures) return 1;
	std::printf("wallpass_test: all checks passed\n");
	return 0;
}
