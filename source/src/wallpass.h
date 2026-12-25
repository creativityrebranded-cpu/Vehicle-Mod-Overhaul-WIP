#pragma once
// Pure decision for LoadedAreaBound::FilterTouches / MoveBack (loadedarea.cpp).
// Keeps Starfield's loaded-area boundary from throwing far, parked, saved, or driverless
// traffic vehicle bodies to the box edge (including right after load when g_idCount == 0),
// while leaving projectiles, clutter, NPCs, and the player's manually driven rover under
// the game's normal loaded-area rescue.
namespace wallpass
{
	struct Facts {
		bool inBodySet = false;     // body id already published to the physics-thread body set
		bool hasOwner = false;      // body resolves to a valid owning reference
		bool listed = false;        // actively flown vehicle/driver (or player rover under FVO autopilot)
		bool ownRover = false;      // player's own rover (only passes when listed)
		bool madeVehicle = false;   // created or reused by the traffic addon since load
		bool emptyHeld = false;     // empty vehicle held far from the player
		bool savedVehicle = false;  // vehicle recorded in FlightStates for the loaded save
		bool knownVehicle = false;  // non-player vehicle with a tracked VehicleRuntimeComponent or built chassis
	};

	inline bool Allow(const Facts& f)
	{
		if (f.inBodySet) return true;
		if (!f.hasOwner) return false;
		if (f.listed) return true;
		if (f.ownRover) return false;
		return f.madeVehicle || f.emptyHeld || f.savedVehicle || f.knownVehicle;
	}
}
