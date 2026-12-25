#pragma once
// R2 (2026-12-19): which cars are not following leaders. Comfort only: the core plans against every vehicle body whatever its label
// (WorldThisFrame over world::VehiclesAndHeld), so skipping a leader removes the polite headway cap, never the obstacle. Offline tested.
namespace leaderrule {
enum class Skip { None, NotReleased, Broken };
inline constexpr Skip Decide(bool held, bool broken) { return held ? Skip::NotReleased : broken ? Skip::Broken : Skip::None; }
inline constexpr const char* Name(Skip s) { return s == Skip::NotReleased ? "not_released" : s == Skip::Broken ? "broken" : "none"; }
inline constexpr double kBrokenListMaxAgeS = 3.0;
}
