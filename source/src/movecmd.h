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
    double roadZ = 0; std::uint64_t roadZAt = 0;   // the road's height under the car
    fleetrail::Path points;                        // the path ahead
    float look = 0, aimCorr = 0;                   // near movers: how far down `points` to aim, and the follower's correction
    bool On() const { return mover != Mover::None; }
    // The nose target from where the car is now: down the path points, plus what the follower added at plan time, never more than
    // 0.3 rad from the plan's own aim. No points (reverse, no follower): the plan's aim.
    float AimAt(double x, double y) const {
        if (look <= 0 || points.End() < 1.0) return aim;
        const auto p = points.At(points.Advance(points.Project(x, y, 0), look));
        if (std::hypot(p.x - x, p.y - y) < 1.0) return aim;
        const double want = std::atan2(p.x - x, p.y - y) + aimCorr;
        return float(aim + std::clamp(std::remainder(want - aim, 6.283185307179586), -0.3, 0.3));
    }
};
}
