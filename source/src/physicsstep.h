#pragma once
#include <cmath>
#include <cstdint>

namespace physicsstep {
// FUN_1423CB260 consumes its third argument in XMM2. Preserve the native float exactly when forwarding.
using Callback = std::uint64_t (*)(std::uintptr_t vehicle, std::uintptr_t context, float seconds);

// Custom control does not advance on paused, invalid or unusually long steps. The native callback still receives
// the unmodified value. Valid simulation intervals have no wall-clock-dependent floor, clamp or fallback.
inline double ModelSeconds(float seconds) {
    return std::isfinite(seconds) && seconds > 0.0f && seconds <= 0.25f ? double(seconds) : 0.0;
}
// Step result fix (2026-12-19, notes/STEP_RESULT_FIX_PLAN_20261219.md): the vehicle step returns 1 only when its chassis body is no
// longer allocated (FUN_1430A8340 via the body manager's +0x58 check); the action manager FUN_1430879E0 compares the low 32 bits with
// 1 and then drops that instance for good. Such a tick is the instance's last: never a live step.
inline bool ActionRemoved(std::uint64_t result) {
    return std::uint32_t(result) == 1u;
}
}
