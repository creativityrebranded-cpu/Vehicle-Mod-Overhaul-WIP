#pragma once
// Drawn-only driver (2026-12-26, notes/VIRTUAL_DRIVER_RESEARCH_20261226.md): the pure part. NiTransform rotations are three
// padded rows, then translation and scale. The engine composes rows: world translate = parent translate + scale * sum(local[i] *
// parent row i), world rows = local rows x parent rows. Measured 2026-12-26 (run 00:29): the column form put the copy at
// (-0.26, 0.23) from the car while the driver sat at (0.24, 0.25).
#include <cmath>

namespace far_driver_proxy {
// The world transform of a child: the engine's row composition (the inverse of Relative).
inline void Compose(const float parent[16], const float local[16], float world[16]) {
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            world[4 * i + j] = local[4 * i] * parent[j] + local[4 * i + 1] * parent[4 + j] + local[4 * i + 2] * parent[8 + j];
        world[4 * i + 3] = 0.0f;
        world[12 + i] = parent[12 + i] + parent[15] * (local[12] * parent[i] + local[13] * parent[4 + i] + local[14] * parent[8 + i]);
    }
    world[15] = parent[15] * local[15];
}

// The seated driver relative to their vehicle: local such that attaching it under the vehicle's root puts it where the driver is.
inline bool Relative(const float vehicle[16], const float driver[16], float local[16]) {
    for (int i = 0; i < 16; ++i)
        if (i % 4 != 3 || i == 15)
            if (!std::isfinite(vehicle[i]) || !std::isfinite(driver[i])) return false;
    if (vehicle[15] <= 0.01f || driver[15] <= 0.01f) return false;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j)
            local[4 * i + j] = driver[4 * i] * vehicle[4 * j] + driver[4 * i + 1] * vehicle[4 * j + 1] + driver[4 * i + 2] * vehicle[4 * j + 2];
        local[4 * i + 3] = 0.0f;
        local[12 + i] = (vehicle[4 * i] * (driver[12] - vehicle[12]) + vehicle[4 * i + 1] * (driver[13] - vehicle[13]) +
                         vehicle[4 * i + 2] * (driver[14] - vehicle[14])) / vehicle[15];
    }
    local[15] = driver[15] / vehicle[15];
    return true;
}
}
