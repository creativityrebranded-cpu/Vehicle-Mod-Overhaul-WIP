#pragma once
// One movement command for every car (2026-12-24, user design). The Controller fills it, the movers only read it.
//   mover   Rail (velocity push / placed along points) or Physics (the game's pedals and tyres); None = no command.
//   mode    Ground or Air (the jump: vertical motion stays the game's).
//   gear    1 forward, -1 reverse.      until   when the command stops counting.
//   speed   m/s along `course`.         points  the path ahead (the rail far away is placed along it).
//   road/roadZ: the ground under the car (tilt and ROAD height; each mover adds the car's ride height).
#include "simtier.h"       // corridorwall::Barrier
#include "fleetrail_policy.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace movecmd {
enum class Mover : std::uint8_t { None, Rail, Physics };
enum class Mode : std::uint8_t { Ground, Air };
struct Command {
    Mover mover = Mover::None;
    Mode mode = Mode::Ground;
    int gear = 1;
    std::uint64_t until = 0;
    double speed = 0;                              // m/s, along course (near) or along points (far)
    float course = 0;                              // world direction of travel, atan2(x, y)
    float yawRate = 0;                             // rad/s about world up (+ = turn left)
    float aim = 0, maxYaw = 1.6f; bool aimValid = false;  // the nose's target, closed at 60 Hz
    corridorwall::Barrier wall{};                  // the road's side edges
    float road[3] = { 0, 0, 1 }; std::uint64_t roadAt = 0;  // the road's up vector
    double roadZ = 0; std::uint64_t roadZAt = 0;   // the road's height where it was measured
    double roadX = 0, roadY = 0;                   // where that was: the car has moved on since (up to 3 s)
    // The road's height under (x, y) now: that height carried along the road's slope, at most 6 m. On a ramp the height alone was old, so a
    // car going down read as sunk in the road and was thrown up (2026-12-26 21:31: 473 times).
    double RoadUnder(double x, double y, bool slopeKnown) const {
        double dx = x - roadX, dy = y - roadY; if (!slopeKnown || !(road[2] > 0.5f)) return roadZ;
        if (const double d = std::sqrt(dx * dx + dy * dy); d > 6) { dx *= 6 / d; dy *= 6 / d; }
        return roadZ - (road[0] * dx + road[1] * dy) / road[2];
    }
    fleetrail::Path points;                        // the path ahead
    bool On() const { return mover != Mover::None; }
};
}
