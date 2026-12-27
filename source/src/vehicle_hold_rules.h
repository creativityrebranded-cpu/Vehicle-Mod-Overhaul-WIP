#pragma once
// Two rules from the 2026-12-25 22:39 run, kept pure so they can be tested.
#include <cmath>
#include <cstdint>

namespace vehicle_hold_rules
{
    // A timer stamp moved forward over time in which nothing could move (F8, menus, loading): never past now, 0 stays unset.
    template <class T>
    inline void Skip(T& stamp, std::uint64_t gap, std::uint64_t now)
    {
        if (!stamp) return;
        const std::uint64_t moved = std::uint64_t(stamp) + gap;
        stamp = T(moved > now && std::uint64_t(stamp) <= now ? now : moved);
    }
    // Searching for a parking spot: sink 20 m below the car, but never below the floor fixed when the search began.
    constexpr double kParkSinkStepM = 20.0, kParkSinkMaxM = 40.0;
    inline double ParkFloor(double startZ, double destZ) { return std::isfinite(destZ) ? destZ : startZ - kParkSinkMaxM; }
    inline double ParkSink(double vehicleZ, double floorZ) { return vehicleZ - kParkSinkStepM > floorZ ? vehicleZ - kParkSinkStepM : floorZ; }
    // Wedged: asked to drive for kWedgeMs and never got kWedgeMoveM from where it was (rocking back and forth counts).
    // Stopped on purpose or frozen (expected = false) starts the count again.
    constexpr std::uint64_t kWedgeMs = 30000;
    constexpr double kWedgeMoveM = 4.0, kWedgeSetAheadM = 12.0, kWedgeClearM = 8.0;
    struct Wedge {
        double x = 0, y = 0, z = 0;
        std::uint64_t since = 0;
        bool Stuck(double px, double py, double pz, std::uint64_t now, bool expected) {
            if (!expected) { since = 0; return false; }
            if (!since || std::hypot(px - x, py - y, pz - z) > kWedgeMoveM) { x = px; y = py; z = pz; since = now; return false; }
            if (now - since < kWedgeMs) return false;
            since = now;
            return true;
        }
    };
}
