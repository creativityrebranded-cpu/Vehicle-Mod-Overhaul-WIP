#pragma once
#include <cstdint>

// Wheel output admission. A pilot step is not a FleetRail step or a sleep test.
namespace wakepolicy {
struct Request {
    std::uintptr_t vehicle{}, instance{};
    std::uint32_t form{}, body{};
    std::uint64_t step{}, requested{};
};
inline bool Current(const Request& r, std::uintptr_t vehicle, std::uintptr_t instance,
                    std::uint32_t body, std::uint64_t step, std::uint64_t now) {
    return r.vehicle && r.form && r.instance && r.body && r.step &&
           r.vehicle == vehicle && r.instance == instance && r.body == body &&
           r.step == step && now >= r.requested && now - r.requested < 250 &&
           r.requested > step && r.requested - step > 300;
}
}
