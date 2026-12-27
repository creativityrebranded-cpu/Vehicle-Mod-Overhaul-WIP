#pragma once
// How fast a car on its wheels really goes, for the pedals. The physics step's own reading while that step is running; otherwise the way
// the car has really covered. Never a zero or an old number for "nobody measured it": with that the pedals floored a car that was already
// doing 15 m/s (2026-12-26 20:44 run, every car, up to 8 s). Pure; test: tests/keel_switch_test.cpp.
#include <algorithm>
#include <cmath>

namespace speed_tracker {
constexpr double freshMs = 400;     // a step older than this says nothing about now
struct Track {
    double vx = 0, vy = 0;
    void Reset() { vx = vy = 0; }
    void Moved(double dx, double dy, double dt) {
        if (!(dt > 0) || !std::isfinite(dx) || !std::isfinite(dy)) return;
        const double k = std::min(1.0, dt * 8.0); vx += (dx / dt - vx) * k; vy += (dy / dt - vy) * k;
    }
};
inline bool Fresh(unsigned long long stepAt, unsigned long long now) { return stepAt && now >= stepAt && now - stepAt <= freshMs; }
inline void Pick(const Track& t, bool fresh, double& vx, double& vy) { if (!fresh || !std::isfinite(vx) || !std::isfinite(vy)) { vx = t.vx; vy = t.vy; } }
}
