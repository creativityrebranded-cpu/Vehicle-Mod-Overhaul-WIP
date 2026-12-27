#pragma once
// The Driver (DRIVING.md part 4): along ONE line, every update, for wheels, hover and far cars alike.
//  1. The well: the middle of the line pulls in, solids push out, inside hard edges (centrewell.h; one convex problem).
//  2. The fastest safe speed over that path: bends, grip, room, climb, what is ahead, the booking, the end.
//  3. Steering toward the same path. Steering and speed are one answer.
// It never backs up or turns round on its own: that is the line's business. When it stops it says what it waits for.
// Pure; test: tests/keel_drive_test.cpp.
#include "centrewell.h"
#include "path_planner.h"
#include "pathfollow.h"

namespace steering_command {
using path_planner::Wrap; using path_planner::kPi;
enum class Mover : std::uint8_t { Wheels, Hover, Far };
struct Can {                        // part 5: what the mover in use says it can do
    Mover mover = Mover::Wheels;
    double turn = fvolimits::kAckermannMaxCurvature, grip = 3.5, accel = 4.0, brake = 3.5, damp = .45, top = 20, back = 3.0, climb = 5.0;
    static Can Tyres() { return {}; }
    static Can Rail() { Can c; c.grip = 4.5; c.accel = 5.5; c.brake = 4.5; c.damp = .15; return c; }
    static Can Hover() { Can c; c.mover = Mover::Hover; c.turn = .6; c.grip = 6; c.accel = 7; c.brake = 5; c.damp = .25; c.top = 26; return c; }
    static Can Far() { Can c; c.mover = Mover::Far; c.damp = 0; return c; }
};
struct Body { double x = 0, y = 0, z = 0, heading = 0, speed = 0; path_planner::Size size; };  // z: under the wheels; speed: along the nose
struct Limits {
    double want = 12, cap = 1e9;                  // the order's speed; the handoff's own ramp
    const char* hold = nullptr;                   // stand, for this
    double stopAt = -1; const char* stopFor = "stop_line";  // m ahead of the car
};
enum class Wait : std::uint8_t { None, Order, Line, Solid, Car, End, Shift };  // what a slow or standing car waits for
struct Command {
    bool ok = false, reverse = false, brake = false, air = false, lost = false, done = false, turnOnly = false;
    double speed = 0, curvature = 0, bearing = 0, z = 0, offset = 0;  // curvature: of the nose's turn while driving this way, + right
    Wait wait = Wait::None; const char* why = ""; int blockBox = -1; double blockAt = -1; std::uint32_t leader = 0; double gap = 1e9;
    double s = 0, d = 0, headingErr = 0, left = 0, peakTurn = 0; path_planner::Piece piece = path_planner::Piece::Lane; pathfollow::Path path;
};
struct Memory { int leg = 0; double s = -1; centrewell::Memory sides; void Reset() { *this = {}; } };

namespace rules {
constexpr double standoff = 2.0, headway = .9;   // m and s kept behind another road user
constexpr double stopGap = 1.0;                  // m before a solid
constexpr double offWheels = 1.0, offHover = .8; // rad off the line: wheels need a new line, the hover turns first
constexpr double tight = .35, tightSpeed = 5.0, fullLock = 3.2, creepBack = 1.8;  // m of room each side under which the car slows, and to what
constexpr double legEnd = .35;
}

// The 60 Hz step: the turn rate of the nose for this command at the car's real speed.
inline double YawRate(const Command& c, double speed, double rightYaw, const Can& can) {
    const double v = std::max(std::fabs(speed), c.speed), most = can.mover == Mover::Hover ? fvolimits::kMaxYawRate : fvolimits::MaxWheeledYawRate(v);
    const double yaw = std::clamp((c.reverse ? -v : v) * c.curvature, -most, most);
    return can.damp > 0 && std::isfinite(rightYaw) && v > .2 ? std::clamp(yaw - can.damp * (rightYaw - yaw), -most, most) : yaw;
}

inline Command Drive(const path_planner::Line& line, const std::vector<path_planner::Box>& boxes, const Body& b, const Can& can, const Limits& lim, Memory& mem) {
    using namespace rules; Command o; o.bearing = b.heading; o.z = b.z;
    auto stand = [&](Wait w, const char* why) { o.speed = 0; o.brake = true; o.wait = w; o.why = why; o.ok = true; return o; };
    if (!line.Usable()) return stand(Wait::Line, "no_line");
    const auto& sz = b.size; const double v = std::fabs(b.speed);
    mem.leg = std::clamp(mem.leg, 0, int(line.legs.size()) - 1);
    // Where the car is on its line. Along one leg only forward progress is looked for, so a line that crosses itself is no trouble.
    path_planner::Spot at;
    for (;;) {
        const auto& g = line.legs[mem.leg]; at = path_planner::Project(line, g, b.x, b.y, b.z, mem.s < 0 ? -1e18 : mem.s - 4, mem.s < 0 ? 1e18 : mem.s + 12 + v);
        if (!at.ok) at = path_planner::Project(line, g, b.x, b.y, b.z);
        if (!at.ok) return stand(Wait::Line, "not_on_its_line");
        if (mem.leg + 1 < int(line.legs.size()) && line.s[g.b] - at.s < legEnd && v < .45) { ++mem.leg; mem.s = line.s[g.b]; continue; }
        break;
    }
    mem.s = at.s; const auto& g = line.legs[mem.leg]; const bool back = g.dir < 0, last = mem.leg + 1 == int(line.legs.size());
    const double travel = b.heading + (back ? kPi : 0), e = Wrap(travel - at.heading), left = line.s[g.b] - at.s;
    o.reverse = back; o.air = g.air; o.s = at.s; o.d = at.d; o.headingErr = e; o.left = line.Length() - at.s; o.piece = line.p[std::min(at.at + 1, g.b)].piece; o.ok = true;
    const bool ends = !last || line.stopAtEnd;
    if (can.mover == Mover::Wheels) o.lost = std::fabs(e) > offWheels || std::fabs(at.d) > at.half + 3.0;
    else o.lost = at.gap > 12;

    // 1. The well.
    const double brake = std::max(1.0, can.brake), range = std::clamp(v * v / (2 * brake) + v + 12, 16.0, 80.0), ahead = ends ? std::min(range, std::max(left, 2.0)) : std::min(range, std::max(left, 4.0));
    centrewell::Problem w; w.step = std::max(1.0, range / 80); const int n = std::clamp(int(ahead / w.step) + 1, 3, 90); w.Reset(n);
    w.a = 1; w.c = 12 + .6 * v * v; w.y0 = at.d; w.slope0 = std::clamp(std::tan(std::clamp(e, -.7, .7)), -.8, .8);
    std::vector<double> want(n, 1e9), room(n), z(n);
    for (int i = 0; i < n; ++i) { const auto p = path_planner::At(line, g, at.s + i * w.step); room[i] = p.half; z[i] = p.z;
        const double ease = std::max(0.0, std::fabs(at.d) - .35 * i * w.step);  // off the line now: the edge closes on the car's way in
        w.Bound(i, -std::max(p.half, at.d < 0 ? ease : 0.0), std::max(p.half, at.d > 0 ? ease : 0.0)); }
    std::vector<centrewell::Obstacle> obs; std::vector<int> which; struct Lead { double s, d, half, len, pace; std::uint32_t id; bool person; }; std::vector<Lead> leads;
    double climbFirst = 1e9;
    for (const auto& q : boxes) {
        const double dx = q.x - b.x, dy = q.y - b.y, r = std::hypot(q.halfWidth, q.halfLength); if (std::hypot(dx, dy) > ahead + r + 10) continue;
        const bool user = q.moving || q.waits;
        if (user) {  // another road user: where it will be while the car gets there
            for (double t = 0; t <= (q.moving ? 3.0 : 0.0); t += .5) {
                const auto p = path_planner::Project(line, g, q.x + q.vx * t, q.y + q.vy * t, q.base, at.s - 8, at.s + ahead + 4); if (!p.ok || std::fabs(p.z - q.base) > 3.5) continue;
                const double c = std::fabs(std::cos(q.heading - p.heading)), s = std::fabs(std::sin(q.heading - p.heading));
                const double side = p.gap > std::fabs(p.d) + .5 ? 1e9 : p.d;  // past either end of the line it is not beside it
                Lead l{ p.s - at.s, side, q.halfWidth * c + q.halfLength * s, q.halfLength * c + q.halfWidth * s, q.vx * std::sin(p.heading) + q.vy * std::cos(p.heading), q.owner, q.person };
                if (l.s <= 0 || std::fabs(l.d) > 1e8) continue;
                if (t > 0 && (std::max(0.0, l.s - l.len - sz.halfLength) > (v + 2) * (t + 1.0) || l.pace > v * .5)) continue;  // it has gone by when the car comes
                leads.push_back(l);
            }
            continue;
        }
        double s0 = 1e18, s1 = -1e18, d0 = 1e18, d1 = -1e18, pz = at.z; bool near = false; const double c = std::cos(q.heading), s = std::sin(q.heading);
        for (int k = 0; k < 5; ++k) { const double u = k == 4 ? 0 : (k & 1 ? 1 : -1) * q.halfWidth, l = k == 4 ? 0 : (k & 2 ? 1 : -1) * q.halfLength;
            const auto p = path_planner::Project(line, g, q.x + c * u + s * l, q.y - s * u + c * l, q.base, at.s - 6, at.s + ahead + 6); if (!p.ok) continue;
            if (p.gap > std::fabs(p.d) + .3) continue;  // off the line's end
            near = true; s0 = std::min(s0, p.s); s1 = std::max(s1, p.s); d0 = std::min(d0, p.d); d1 = std::max(d1, p.d); pz = p.z; }
        if (!near) continue;
        if (g.air && q.top > b.z - .3 && q.top <= pz && q.base < b.z + sz.height) {  // to be flown over, and the car is not up there yet
            const double gap = s0 - at.s - sz.halfLength; if (s1 - at.s + sz.halfLength > 0 && d0 < at.d + sz.halfWidth + .5 && d1 > at.d - sz.halfWidth - .5) climbFirst = std::min(climbFirst, gap < .6 ? 0.0 : (gap - .5) * can.climb / (q.top + .3 - b.z)); }
        if (q.top <= pz + (g.air ? 0.0 : sz.climb) || q.base >= pz + sz.height) continue;  // driven over, flown over, or passed under
        const double wide = sz.halfWidth + q.room, rel0 = s0 - at.s - sz.halfLength, rel1 = s1 - at.s + sz.halfLength;
        if (rel1 < -.2 || rel0 > ahead + 2) continue;
        if (d0 - wide > w.hi[std::clamp(int(rel0 / w.step), 0, n - 1)] && d0 - wide > at.half) continue; if (d1 + wide < -at.half && d1 + wide < w.lo[std::clamp(int(rel0 / w.step), 0, n - 1)]) continue;
        const unsigned id = q.owner ? q.owner : unsigned(std::int64_t(std::floor(q.x * 2)) * 73856093 ^ std::int64_t(std::floor(q.y * 2)) * 19349663) | 1u;
        obs.push_back({ id, rel0, rel1, d0 - wide, d1 + wide, mem.sides.Side(id) }); which.push_back(q.index);
    }
    std::vector<int> order(obs.size()); for (int i = 0; i < int(order.size()); ++i) order[i] = i; std::sort(order.begin(), order.end(), [&](int a, int c) { return obs[a].s0 < obs[c].s0; });
    std::vector<centrewell::Obstacle> sorted; for (int i : order) sorted.push_back(obs[i]);
    // Solids that overlap leave no gap between them: one solid, so the sides cannot be chosen against each other.
    std::vector<centrewell::Obstacle> joined; std::vector<int> joinedBox;
    for (std::size_t i = 0; i < sorted.size(); ++i) { bool in = false; for (auto& j : joined) if (sorted[i].s0 <= j.s1 && sorted[i].s1 >= j.s0 && sorted[i].left <= j.right && sorted[i].right >= j.left) {
            j.s0 = std::min(j.s0, sorted[i].s0); j.s1 = std::max(j.s1, sorted[i].s1); j.left = std::min(j.left, sorted[i].left); j.right = std::max(j.right, sorted[i].right); if (!j.kept) j.kept = sorted[i].kept; in = true; break; }
        if (!in) { joined.push_back(sorted[i]); joinedBox.push_back(which[order[i]]); } }
    const auto sides = centrewell::Choose(w, joined); centrewell::ApplySides(w, joined, sides); mem.sides.Update(joined, sides);
    const auto sol = centrewell::Solve(w); int m = std::max(sol.n, 0); if (!sol.ok && sol.blockAt < 0) m = 0;
    std::vector<double> y(n, 0.0); for (int i = 0; i < n; ++i) y[i] = i < m ? sol.y[i] : m > 0 ? sol.y[m - 1] : at.d;
    if (sol.blockAt >= 0) { o.blockAt = sol.blockAt * w.step; for (std::size_t k = 0; k < joined.size(); ++k) if (joined[k].s0 <= o.blockAt + w.step && joined[k].s1 >= o.blockAt - w.step) { o.blockBox = joinedBox[k]; break; } }

    // 2. The path, and the fastest safe speed over it.
    std::vector<double> px(n), py(n); for (int i = 0; i < n; ++i) path_planner::World(line, g, at.s + i * w.step, y[i], px[i], py[i]);
    const double top = std::max(0.0, std::min({ lim.want, lim.cap, back ? can.back : can.top }));
    double peak = 0;
    auto lineBend = [&](double s) { const double r = 1.2, a0 = std::max(line.s[g.a], s - r), a1 = std::min(line.s[g.b], s + r); if (a1 - a0 < .6) return 0.0;
        return Wrap(path_planner::At(line, g, a1 - 1e-6).heading - path_planner::At(line, g, a0).heading) / std::max(1.0, a1 - a0); };
    for (int i = 0; i < n; ++i) {
        want[i] = top; const int h = std::max(1, int(std::lround(2.0 / w.step))), a = i - h, c = i + h;
        double k = std::fabs(lineBend(at.s + i * w.step));  // the line's own bend, also right here where the path has no point behind it
        if (a >= 0 && c < n) { const double x1 = px[i] - px[a], y1 = py[i] - py[a], x2 = px[c] - px[i], y2 = py[c] - py[i], bend = Wrap(std::atan2(x2, y2) - std::atan2(x1, y1)); k = std::max(k, std::fabs(bend) / std::max(.5, .5 * (std::hypot(x1, y1) + std::hypot(x2, y2)))); }
        if (!g.air && k > .7 * can.turn && i * w.step < 25) want[i] = std::min(want[i], fullLock);  // near its tightest turn there is no steering left to correct with
        if (k > 1e-3) { want[i] = std::min(want[i], std::max(1.5, std::sqrt(can.grip / k))); peak = std::max(peak, k * std::min(top, want[i])); }
        if (!g.air && i < sol.n && std::min(w.hi[i] - y[i], y[i] - w.lo[i]) < 0.02 && w.hi[i] - w.lo[i] < 2 * tight && w.hi[i] - w.lo[i] < 2 * room[i] - .05) want[i] = std::min(want[i], tightSpeed);
        if (g.air && z[i] > b.z + .5) want[i] = std::min(want[i], std::max(.5, i * w.step * can.climb / (z[i] - b.z)));  // up before over
    }
    o.peakTurn = peak;
    const char* why = "drives"; Wait wait = Wait::None; double target = top;
    auto limit = [&](double cap, Wait r, const char* name) { if (cap < target - 1e-6) { target = std::max(0.0, cap); wait = r; why = name; } };
    if (lim.hold) limit(0, Wait::Order, lim.hold);
    for (int i = 0; i < n; ++i) if (want[i] < top) limit(std::sqrt(want[i] * want[i] + 2 * brake * i * w.step), Wait::None, "slows_for_the_line");
    if (std::fabs(e) > .26) limit(std::max(1.5, top * std::max(.35, std::cos(e))), Wait::None, "turns_in");
    auto stopIn = [&](double m_) { return m_ <= .15 ? 0.0 : std::sqrt(2 * brake * m_); };
    if (ends) { const double cap = left < legEnd ? 0.0 : std::max(.5, stopIn(left - .2)); limit(cap, last ? Wait::End : Wait::Shift, last ? "end_of_the_line" : "changes_direction"); }
    const bool made = !g.air && can.mover != Mover::Far && line.p[g.a].piece != path_planner::Piece::Lane && path_planner::At(line, g, at.s).half < 1;  // a line made for this car, with little room
    const double out = made ? std::fabs(at.d) - at.half : 0;
    if (out > .1) limit(creepBack, Wait::None, "comes_back_onto_its_line"); if (out > .9) o.lost = true;
    if (climbFirst < 1e8) limit(climbFirst, Wait::None, "climbs_first");
    if (lim.stopAt >= 0) limit(stopIn(lim.stopAt - 1.5), Wait::Order, lim.stopFor);
    if (o.blockAt >= 0) limit(stopIn(o.blockAt - stopGap), Wait::Solid, "a_solid_is_in_the_way");
    for (const auto& l : leads) {
        const double gap = l.s - l.len - sz.halfLength, yAt = y[std::clamp(int(l.s / w.step), 0, n - 1)];
        if (std::fabs(l.d - yAt) > l.half + sz.halfWidth + (l.person ? .7 : .4) && std::fabs(l.d - at.d) > l.half + sz.halfWidth + .2) continue;
        if (gap < o.gap) { o.gap = gap; o.leader = l.id; }
        const double pace = std::max(0.0, l.pace), keep = standoff + headway * std::min(v, pace), free = gap - keep;
        limit(free <= 0 ? std::max(0.0, pace + free * .8) : std::min(pace + free * .8, std::sqrt(pace * pace + 2 * brake * free)), Wait::Car, l.person ? "waits_for_a_person" : "follows_the_car_ahead");
    }
    if (last && line.stopAtEnd && left < legEnd) o.done = true;
    o.wait = wait; o.why = why; o.speed = target < .15 ? 0 : target; o.brake = o.speed <= 0;

    // 3. Steering: the bend of the line a moment ahead plus the bend of the well's own way in (it starts at the car's real place and heading,
    // so nothing is left to correct). No point is aimed at: aiming cuts the inside of a bend.
    const double soon = .2 * v + .3;
    double inBend = 0; if (n >= 4) inBend = (.65 * (y[0] - 2 * y[1] + y[2]) + .35 * (y[1] - 2 * y[2] + y[3])) / (w.step * w.step);
    double kappa = lineBend(at.s + soon) + inBend; if (std::fabs(e) > .7) kappa = e > 0 ? -can.turn : can.turn;
    if (made && std::fabs(e) <= .7) kappa = lineBend(at.s + soon) - e / 1.6 - .22 * (at.d - y[std::min(1, n - 1)]);
    kappa = std::clamp(kappa, -can.turn, can.turn);
    const double reachM = std::clamp(.55 * std::max(v, o.speed) + 2.0, 2.5, 11.0); double run = 0; int aim = 1;  // the hover flies toward a bearing
    while (aim < n - 1 && run < reachM) { run += std::hypot(px[aim] - px[aim - 1], py[aim] - py[aim - 1]); ++aim; }
    const double toward = left < 1.0 && ends ? path_planner::At(line, g, line.s[g.b]).heading : std::atan2(px[aim] - b.x, py[aim] - b.y), alpha = Wrap(toward - travel);
    o.curvature = back ? -kappa : kappa; o.offset = y[std::min(aim, n - 1)];
    o.bearing = can.mover == Mover::Hover ? (back ? Wrap(toward - kPi) : toward) : Wrap(b.heading + std::clamp(kappa * reachM * .5, -1.2, 1.2));
    if (can.mover == Mover::Hover && std::fabs(alpha) > offHover) { o.turnOnly = true; if (o.speed > 0) { o.speed = 0; o.why = "turns_to_its_line_first"; } }
    if (g.air) { o.z = std::max(path_planner::At(line, g, at.s + .4 * v).z, path_planner::At(line, g, at.s + std::max(1.0, v)).z); }
    else o.z = at.z;
    for (int i = 0; i < std::max(m, 2) && i < n && o.path.count < pathfollow::kMaxPoints; i += std::max(1, n / pathfollow::kMaxPoints + 1)) { o.path.x[o.path.count] = px[i]; o.path.y[o.path.count] = py[i]; ++o.path.count; }
    return o;
}
}
