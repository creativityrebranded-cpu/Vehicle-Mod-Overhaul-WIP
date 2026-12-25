#pragma once
// Camera ray answers. Simple traffic step 2 (2026-12-19): the camera forecast (mouse rates, cone projection, retirement evidence
// cache) was deleted; traffic visibility is the engine's own actor visibility mask (E2, api_traffic.cpp DriverSeen). What stays:
// reading one camera ray's answer (environment rays, the diagnostic factory occlusion) and the evidence enum older add-ons share.
#include <cstdint>
#include <cmath>

namespace cameravisibility {
enum class Evidence : int { Unknown, Outside, MouseTurn, Waiting, Visible, Occluded };

namespace rules {
inline constexpr std::uint64_t rayMs = 180;
inline constexpr double originGuard = 1, targetGuard = .5;
}

inline Evidence RayEvidence(bool answered, bool hit, double distance, double length, double hull) {
    if (!answered || !std::isfinite(length) || length <= 0) return Evidence::Waiting;
    if (!hit) return Evidence::Visible;
    if (!std::isfinite(distance) || distance <= rules::originGuard || distance > length + rules::targetGuard)
        return Evidence::Waiting;
    return distance < length - hull - rules::targetGuard ? Evidence::Occluded : Evidence::Visible;
}
}
