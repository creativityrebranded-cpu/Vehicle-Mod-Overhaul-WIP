#pragma once
// Ground routes lie on the ground (2026-12-24, the user: "unless a route is defined as an air route it must be snapped into the
// ground so that the route itself is the solved thing"). Every point of a route that is not an air route is moved to the surface
// under it and written back to its file, so every reader gets the solved line. Pure: tests/trafficground_test.cpp.
#include "trafficdata.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace trafficground {
// The surface within `window` of zRef at (x, y).
using Lookup = std::function<bool(double x, double y, double zRef, double window, double& z)>;
struct Result { int routes = 0, moved = 0, unknown = 0; };
constexpr double kDeepest = 60.0, kBridge = 60.0, kSame = .15;

// Drive-only routes ALWAYS snap to the surface regardless of how they were built.
// Mixed (Both) and Air (Hover / IsAir without explicit Drive) keep their authored Z.
inline bool ShouldSnap(const trafficdata::Route& r) {
    if (r.travel == routepolicy::Travel::Drive) return true;
    if (r.hasTravel && (r.travel == routepolicy::Travel::Both || r.travel == routepolicy::Travel::Hover)) return false;
    return !trafficdata::IsAir(r);
}
// First surface at or below the point, looking downward only (never pulls a tunnel/underpass point up onto a roof).
inline bool Below(const Lookup& at, const trafficdata::Vec& p, double& z) {
    for (double down = 0; down <= kDeepest; down += 2.0)
        if (at(p.x, p.y, p.z + 1.0 - down, 1.5, z) && z <= p.z + 0.3) return true;
    return false;
}
// Points with no surface under them follow the measured neighbours on both sides when those are close enough; else they stay.
// Overhead-bridge spike rejection: if a short run of points (<= 6 pts, <= kBridge m) jumps steeply upward (> 2 m, grade > 0.30)
// onto an overhead structure and drops right back down to the road on the other side, re-query at the lower chord height
// (picking the real road deck under the overpass) or interpolate smoothly across the shadowed span.
inline int Solve(std::vector<trafficdata::Vec>& pts, const Lookup& at, int& unknown) {
    const std::size_t n = pts.size();
    std::vector<double> origZ(n, 0), drop(n, 0); std::vector<bool> known(n, false);
    for (std::size_t i = 0; i < n; ++i) {
        origZ[i] = pts[i].z;
        double z = 0;
        if (Below(at, pts[i], z)) { known[i] = true; drop[i] = z - pts[i].z; }
    }
    for (std::size_t i = 0; i < n; ++i) {
        double d = drop[i];
        if (!known[i]) {
            double before = 0, after = 0; std::size_t a = i, b = i;
            while (a > 0 && !known[a]) { before += std::hypot(pts[a].x - pts[a - 1].x, pts[a].y - pts[a - 1].y); --a; }
            while (b + 1 < n && !known[b]) { after += std::hypot(pts[b + 1].x - pts[b].x, pts[b + 1].y - pts[b].y); ++b; }
            if (!known[a] || !known[b] || before + after > kBridge || !(before + after > 0)) { ++unknown; continue; }
            d = drop[a] + (drop[b] - drop[a]) * before / (before + after);
        }
        pts[i].z = origZ[i] + d;
    }
    // Pass 2: reject overhead-structure spikes (abrupt climb > 2 m & grade > 0.25 that returns to the lower road within 80 m,
    // regardless of how long the return segment is).
    for (std::size_t a = 0; a + 2 < n; ++a) {
        const double dStart = std::hypot(pts[a + 1].x - pts[a].x, pts[a + 1].y - pts[a].y);
        const double jumpUp = pts[a + 1].z - pts[a].z;
        if (!(jumpUp > 2.0) || !(dStart > 0.1) || !(jumpUp / dStart > 0.25)) continue;
        double span = dStart, peakZ = pts[a + 1].z;
        std::size_t b = 0;
        for (std::size_t k = a + 2; k < n && k <= a + 8 && span <= 80.0; ++k) {
            span += std::hypot(pts[k].x - pts[k - 1].x, pts[k].y - pts[k - 1].y);
            if (pts[k].z > peakZ) peakZ = pts[k].z;
            if (peakZ - pts[k].z > 2.0 && std::abs(pts[k].z - pts[a].z) <= 3.0) {
                b = k;
                break;
            }
        }
        if (!b || !(span > 0.0)) continue;
        double walked = 0.0;
        for (std::size_t k = a + 1; k < b; ++k) {
            walked += std::hypot(pts[k].x - pts[k - 1].x, pts[k].y - pts[k - 1].y);
            const double chordZ = pts[a].z + (pts[b].z - pts[a].z) * (walked / span);
            double lowerZ = 0.0;
            pts[k].z = at(pts[k].x, pts[k].y, chordZ, 2.0, lowerZ) ? lowerZ : chordZ;
        }
        a = b - 1;
    }
    int moved = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (std::abs(pts[i].z - origZ[i]) <= kSame) { pts[i].z = origZ[i]; continue; }
        ++moved;
    }
    return moved;
}
// Rewrites only the `points =` line of each ground path route of this world; every other byte of the file stays.
inline Result Rewrite(std::string& text, const std::string& file, const std::string& world, const Lookup& at) {
    Result out; trafficdata::Data d; trafficdata::Read(text, file, d);
    for (const auto& r : d.routes) {
        if (r.ring || r.removed || r.points.size() < 2 || !ShouldSnap(r) || !trafficdata::SameWorld(d, r.world, world)) continue;
        const auto head = text.find("[route." + r.name + "]"); if (head == std::string::npos) continue;
        std::size_t line = head, stop = text.find("\n[", head + 1); if (stop == std::string::npos) stop = text.size();
        for (;;) {
            line = text.find('\n', line); if (line == std::string::npos || line >= stop) break; ++line;
            std::size_t k = line; while (k < stop && (text[k] == ' ' || text[k] == '\t')) ++k;
            if (text.compare(k, 6, "points") != 0) continue;
            const auto eq = text.find('=', k); auto end = text.find('\n', k); if (end == std::string::npos) end = text.size();
            if (eq == std::string::npos || eq > end) continue;
            if (end > eq && text[end - 1] == '\r') --end;
            auto pts = r.points; const int moved = Solve(pts, at, out.unknown);
            if (!moved) break;
            std::string list = " ";
            for (std::size_t i = 0; i < pts.size(); ++i) {
                char b[96]; std::snprintf(b, sizeof b, "%s%.2f %.2f %.2f", i ? ", " : "", pts[i].x, pts[i].y, pts[i].z); list += b;
            }
            text.replace(eq + 1, end - eq - 1, list); ++out.routes; out.moved += moved; break;
        }
    }
    return out;
}
}
