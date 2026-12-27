#pragma once
// ONECAR.md part 1: a traffic car has one pilot slot, from when it first drives until it leaves traffic. A driver's job takes the slot that
// already flies the car, so nothing stops and nothing starts when somebody sits down or gets out; only who gives the goal changes.
// Before (2026-12-26): the car's pilot and the driver's were two slots, and the change between them lost the car's body for 6 s.
// Slot 0 is the player's own vehicle and never a traffic car's. Main thread. Pure; test: tests/keel_onecar_test.cpp.
#include <cstddef>
#include <cstdint>

namespace vehicle_pilot_adapter {
template <std::size_t N> class Slots {
    std::uint32_t car[N]{};
    bool job[N]{};       // a driver's job gives this car's goal; otherwise the car follows its own route
public:
    std::uint32_t Car(int s) const { return s >= 1 && s < int(N) ? car[s] : 0; }
    int Of(std::uint32_t id) const { if (id) for (std::size_t s = 1; s < N; ++s) if (car[s] == id) return int(s); return 0; }
    // May a job for this car sit in slot s? Its own slot if it has one, else one that no car holds. id 0: no car of its own (a passenger).
    bool FreeFor(int s, std::uint32_t id) const { if (s < 1 || s >= int(N)) return false; const int own = Of(id); return own ? own == s : !car[s]; }
    void Take(int s, std::uint32_t id) { if (s >= 1 && s < int(N)) { if (car[s] != id) job[s] = false; car[s] = id; } }
    void Leave(int s) { if (s >= 1 && s < int(N)) { car[s] = 0; job[s] = false; } }
    void ByJob(int s, bool on) { if (s >= 1 && s < int(N) && car[s]) job[s] = on; }
    bool HasJob(int s) const { return s >= 1 && s < int(N) && job[s]; }
    // The driver is gone (let go, not dead, not out) and the car is still traffic: it flies on by itself. False: the caller must stop the flight.
    bool DrivesOn(int s, std::uint32_t id) { if (!id || Car(s) != id) return false; job[s] = false; return true; }
    // The car's own route gives the goal: true for a car nobody drives, and while its driver is still sitting down.
    bool Itself(int s) const { return Car(s) && !job[s]; }
};
}
