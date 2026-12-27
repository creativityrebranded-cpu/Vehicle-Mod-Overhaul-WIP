#pragma once
// The long way to a goal (2026-12-27, user: "A* ... avoid collision ... then like traffic we use the same system and just drive").
// Owner: Route (design section 4). Past the line maker's reach (driveline.h, about 30 m) a goal car gets ONE road: autoroute.h's A*
// over what the map remembers, ending anywhere inside the goal's radius. The car then drives that road as traffic drives a lane
// (drivedesk.h FollowRoute). No second finder and no second driver. Cells are 4 m: thinner things are the driver's own boxes to miss.
// Pure: tests/keel_drive_test.cpp.
#include <algorithm>
#include <cmath>
#include "autoroute.h"
#include "path_planner.h"

namespace long_route_planner
{
    inline constexpr double kFrom = 35.0;     // m: farther than this the long way is used; nearer, the line maker alone
    inline constexpr double kLongest = 250.0;  // m: a farther goal gets a road this long towards it, then the next
    inline constexpr double kRoom = 1.5;       // m kept from walls and objects beside the car's half width

    // Sample(x, y, z): what the map remembers there (navmap::Sample's haveGround, ground, blocked, blockedZ, objBlocked, objOverruled, free).
    template <class Sample>
    inline bool Find(Sample&& sample, double cx, double cy, double cz, double gx, double gy, double radius, double halfWidth,
        path_planner::Line& out, const char*& why)
    {
        using namespace autoroute;
        out = path_planner::Line{};
        const double whole = std::hypot(gx - cx, gy - cy);
        if (!(whole > 1.0) || !std::isfinite(whole)) { why = "no_distance"; return false; }
        const bool cut = whole > kLongest;
        if (cut) { gx = cx + (gx - cx) * kLongest / whole; gy = cy + (gy - cy) * kLongest / whole; }
        constexpr double margin = 40;
        const double x0 = std::min(cx, gx) - margin, y0 = std::min(cy, gy) - margin;
        const int nx = std::clamp(int(std::ceil((std::fabs(cx - gx) + 2 * margin) / kXY)), 4, 96);
        const int ny = std::clamp(int(std::ceil((std::fabs(cy - gy) + 2 * margin) / kXY)), 4, 96);
        Grid g; g.Resize(x0, y0, cz - 8.5, nx, ny, 10);  // the car's ground is a solid cell's top; 8 m down, 12 m up
        for (int k = 0; k < g.nz; ++k) for (int j = 0; j < ny; ++j) for (int i = 0; i < nx; ++i) {
            const auto m = sample(g.X(i), g.Y(j), g.Z(k)); auto& v = g.At(i, j, k);
            if ((m.haveGround && g.Z(k) <= m.ground) || (m.blocked && std::fabs(m.blockedZ - g.Z(k)) <= kZ && m.blockedZ > (m.haveGround ? m.ground : cz) + .4) || (m.objBlocked && !m.objOverruled))
                v.state = State::Solid;
            else if (!m.haveGround && g.Z(k) <= cz) v.state = State::Solid;  // never seen: taken as level with the car, at the unknown price above it
            else if (m.free || (m.haveGround && g.Z(k) > m.ground)) v.state = State::Free;
        }
        Params p; p.drive = true; p.halfWidth = halfWidth + kRoom; p.height = 2; p.maxStep = 2.0; p.nearWallExtra = 2.0; p.budget = 150000;
        auto snap = [&](double x, double y) { Point at{ x, y, cz + .5 };
            for (int dk = -2; dk <= 3; ++dk) { const int k = g.K(cz + .5) + dk; if (g.Inside(g.I(x), g.J(y), k) && detail::Passable(g, g.I(x), g.J(y), k, p)) { at.z = g.Z(k); break; } }
            return at; };
        const Point from = snap(cx, cy);
        Result r = Search(g, from, snap(gx, gy), p);
        // Anywhere inside the radius will do: the goal's own cell shut, the ring around it, the car's side first.
        const double toCar = std::atan2(cx - gx, cy - gy);
        for (int n = 0; !r.ok && !cut && radius > 4 && n < 8; ++n) {
            const double a = toCar + (n % 2 ? 1 : -1) * ((n + 1) / 2) * path_planner::kPi / 4;
            r = Search(g, from, snap(gx + std::sin(a) * radius * .7, gy + std::cos(a) * radius * .7), p);
        }
        why = r.why;
        if (!r.ok || r.points.size() < 2) return false;
        double px = cx, py = cy, pz = cz;
        out.Add({ cx, cy, cz, 1.6 });
        for (std::size_t n = 1; n < r.points.size(); ++n) {
            const auto& q = r.points[n];
            const double len = std::hypot(q.x - px, q.y - py);
            const int steps = std::max(1, int(std::ceil(len / 2.0)));
            double qz = q.z;
            for (int s = 1; s <= steps; ++s) {
                const double f = double(s) / steps, x = px + (q.x - px) * f, y = py + (q.y - py) * f;
                double z = pz + (q.z - pz) * f - .5;
                const auto m = sample(x, y, z); if (m.haveGround && std::fabs(m.ground - z) < 2.5) z = m.ground;
                out.Add({ x, y, z, 1.6 }); qz = z;
                if (!cut && std::hypot(x - gx, y - gy) <= std::max(3.0, radius * .7)) { n = r.points.size(); break; }  // inside: there
            }
            px = q.x; py = q.y; pz = qz + .5;
        }
        out.stopAtEnd = true; out.why = "long_way";
        return out.Usable();
    }
}
