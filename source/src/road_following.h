#pragma once
// ONECAR.md part 1: the road is the car's, not its driver's. A traffic car's trip (the add-on's) is stepped by whoever gives the goal: its
// driver's job, or the car's own pilot while nobody sits there. Same trip, same slot, so the road stays when somebody sits down or gets out.
// Before (run of 2026-12-26 21:31): only a driver's job asked for the road. 27 cars flew from point to point without one, 52 s in the middle.
// Pure; main thread. Test: tests/keel_road_test.cpp.
#include "fvo_addon_api.h"
#include "routeguidance.h"
#include <cstdint>

namespace road_following {
namespace rules { constexpr std::uint64_t nearMs = 50, farMs = 500; }  // as often as a driver's job asks (routeguidance keeps a road .8 s)
struct Answer { bool go = false; FvoTripGoal goal{}; const char* why = ""; bool asked = false; };
class Trip {
    std::uint32_t car = 0; void* user = nullptr; std::uint64_t at = 0; int result = 0; FvoTripGoal goal{};
public:
    // take(user, goal): called each time the trip was stepped, to fetch its road (routeguidance::Capture).
    template <class Take> Answer Update(std::uint32_t id, const FvoTripClaim* trip, std::uint64_t now, bool isFar, double x, double y, double z, Take&& take) {
        Answer a; if (!trip || !trip->step) { *this = {}; a.why = "no_trip_yet"; return a; }
        if (car != id || user != trip->user) { *this = {}; car = id; user = trip->user; }
        if (!at || now - at >= (isFar ? rules::farMs : rules::nearMs)) {
            FvoTripGoal g{}; result = trip->step(user, x, y, z, &g); at = now; a.asked = true; if (!result) { goal = g; take(user, goal); } }
        a.go = !result; a.goal = goal; a.why = result ? "its_trip_ended" : "its_own_trip"; return a;
    }
    void Clear() { *this = {}; }
};
// Does a traffic car fly here? Its road says so. Without one it stays on the ground: "no road" used to mean "fly".
inline bool Flies(int pilot, std::uint64_t now, bool hoverAsked, const char** why) {
    const auto* lane = routeguidance::Get(pilot, now); if (!lane) lane = routeguidance::Grace(pilot, now, 4000);
    if (!lane) { *why = hoverAsked ? "traffic: its trip asks for the hover" : "traffic without a road: on the ground"; return hoverAsked; }
    *why = lane->travel == 1 ? "lane travel: drive (road)" : lane->travel == 2 ? "lane travel: hover (lift)" : "lane travel: both"; return lane->travel != 1;
}
}
