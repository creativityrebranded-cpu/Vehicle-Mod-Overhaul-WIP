#pragma once
// The Order (DRIVING.md part 1): the one thing a car has been told to do. Exactly one per car per update. A hold is part of the order: it
// has a reason and it ends when its owner stops renewing it. Pure; test: tests/keel_drive_test.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace driving_orders {
enum class Kind : std::uint8_t { Wait, FollowRoute, GoTo, Follow, Park };
inline const char* Name(Kind k) {
    switch (k) { case Kind::FollowRoute: return "follow_route"; case Kind::GoTo: return "go_to"; case Kind::Follow: return "follow"; case Kind::Park: return "park"; default: return "wait"; }
}
enum class Travel : std::uint8_t { Either, Wheels, Air };  // Either: wheels, and the air only where wheels have no way

struct Order {
    Kind kind = Kind::Wait;
    std::uint64_t route = 0;               // FollowRoute: the lane's identity
    double x = 0, y = 0, z = 0, radius = 2;  // where it ends (GoTo, Follow, Park)
    double vx = 0, vy = 0;                 // Follow: the target's own movement
    double speed = 12;                     // m/s wanted
    Travel travel = Travel::Either;
    const char* hold = nullptr;            // stand, for this reason (null: go)
    const char* why = "";
};

struct Goal { double x = 0, y = 0, z = 0, radius = 2, vx = 0, vy = 0, speed = 12; bool keepGoing = false, hold = false, preferAir = false, hoverPossible = true, wheelsOnly = false, airOnly = false; };
inline Order FromGoal(const Goal& g) {
    Order o; o.x = g.x; o.y = g.y; o.z = g.z; o.radius = std::max(1.5, g.radius); o.vx = g.vx; o.vy = g.vy; o.speed = g.speed;
    o.kind = g.hold ? Kind::Wait : g.keepGoing ? Kind::Follow : Kind::GoTo;
    o.travel = !g.hoverPossible || g.wheelsOnly ? Travel::Wheels : g.airOnly || g.preferAir ? Travel::Air : Travel::Either;
    if (g.hold) o.hold = "told_to_wait";
    return o;
}
// Does the line made for `was` still serve `now`? (a moving target may drift a tenth of the way to it, 2 m at least)
inline bool SameLine(const Order& was, const Order& now, double carX, double carY) {
    if (was.kind != now.kind || was.travel != now.travel) return false;
    if (now.kind == Kind::FollowRoute) return was.route == now.route;
    const double way = std::hypot(now.x - carX, now.y - carY);
    return std::hypot(now.x - was.x, now.y - was.y) <= std::max(2.0, .1 * way);
}
}
