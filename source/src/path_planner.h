#pragma once
// The Line maker (DRIVING.md part 2): ONE line from the car's own nose to the end of its order. A line is a row of points; each says which way
// the car faces along it (forward or backing), how much room it has, how high it is, wheels or air, and what the piece is for.
//  - FromLane: the road's own line, when the car already fits it. The driver brings a small offset in by itself.
//  - Make: any other start (turned, off the road, blocked, no road at all): a search over what this car can really do (its turning circle,
//    forward and back), round every solid, to the road ahead or to the goal. It runs off the game thread.
// It decides where. Never how fast, never who goes first. Pure; test: tests/keel_drive_test.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <limits>
#include <queue>
#include <vector>

namespace path_planner {
inline constexpr double kPi = 3.14159265358979323846;
inline double Wrap(double a) { return std::remainder(a, 2 * kPi); }

enum class Piece : std::uint8_t { Lane, Join, Open, BackUp, TurnRound, Climb };
inline const char* Name(Piece p) {
    switch (p) { case Piece::Join: return "join"; case Piece::Open: return "open_ground"; case Piece::BackUp: return "back_up"; case Piece::TurnRound: return "turn_round"; case Piece::Climb: return "climb"; default: return "lane"; }
}
struct Point { double x = 0, y = 0, z = 0, half = 1; int dir = 1; bool air = false; Piece piece = Piece::Lane; };  // half: room for the car's CENTRE each side
struct Leg { int a = 0, b = 0, dir = 1; bool air = false; };  // points a..b driven one way

struct Line {
    std::vector<Point> p; std::vector<double> s; std::vector<Leg> legs;
    bool stopAtEnd = false;   // the car stops where the line ends (else the line goes on past what is known)
    bool whole = true;        // it reaches the order's end (else the farthest point found on the way)
    const char* why = "";
    void Add(const Point& q) {
        if (!p.empty() && std::hypot(q.x - p.back().x, q.y - p.back().y) < 1e-3) { if (legs.empty() || (q.dir == p.back().dir)) return; }
        s.push_back(p.empty() ? 0.0 : s.back() + std::hypot(q.x - p.back().x, q.y - p.back().y));
        const int i = int(p.size()); p.push_back(q);
        if (legs.empty()) legs.push_back({ i, i, q.dir, q.air });
        else if (q.dir != legs.back().dir) legs.push_back({ i - 1, i, q.dir, q.air });  // the turning point belongs to both legs
        else legs.back().b = i;
    }
    bool Usable() const { return p.size() >= 2 && s.back() > .3; }
    double Length() const { return s.empty() ? 0.0 : s.back(); }
};
struct Spot { double s = 0, d = 0, heading = 0, z = 0, half = 1, gap = 1e18; int at = 0; bool ok = false; };  // d: + right of travel; heading: the way of travel

inline Spot At(const Line& l, const Leg& g, double s) {
    Spot o; if (g.b <= g.a) return o;
    int i = int(std::upper_bound(l.s.begin() + g.a, l.s.begin() + g.b, s) - l.s.begin()) - 1; i = std::clamp(i, g.a, g.b - 1);
    const auto& a = l.p[i]; const auto& b = l.p[i + 1]; const double len = std::max(1e-9, l.s[i + 1] - l.s[i]), u = std::clamp((s - l.s[i]) / len, 0.0, 1.0);
    o.s = s; o.heading = std::atan2(b.x - a.x, b.y - a.y); o.z = a.z + (b.z - a.z) * u; o.half = a.half + (b.half - a.half) * u; o.at = i; o.ok = true; return o;
}
inline void World(const Line& l, const Leg& g, double s, double d, double& x, double& y) {
    const Spot o = At(l, g, s); const auto& a = l.p[o.at]; const double run = s - l.s[o.at];
    x = a.x + std::sin(o.heading) * run + std::cos(o.heading) * d; y = a.y + std::cos(o.heading) * run - std::sin(o.heading) * d;
}
// Nearest place on the leg between stations lo and hi. z (when finite) keeps a road over another road apart.
inline Spot Project(const Line& l, const Leg& g, double x, double y, double z = std::nan(""), double lo = -1e18, double hi = 1e18) {
    Spot best; double least = 1e30;
    for (int i = g.a; i < g.b; ++i) {
        if (l.s[i + 1] < lo || l.s[i] > hi) continue;
        const auto& a = l.p[i]; const auto& b = l.p[i + 1]; const double dx = b.x - a.x, dy = b.y - a.y, l2 = dx * dx + dy * dy; if (l2 < 1e-9) continue;
        const double u = std::clamp(((x - a.x) * dx + (y - a.y) * dy) / l2, 0.0, 1.0), qx = a.x + u * dx, qy = a.y + u * dy, qz = a.z + u * (b.z - a.z);
        const double flat = std::hypot(x - qx, y - qy), over = std::isfinite(z) ? std::max(0.0, std::fabs(z - qz) - 2.0) : 0.0, dist = flat + 3 * over;
        if (dist < least) { least = dist; const double len = std::sqrt(l2);
            best = { l.s[i] + u * len, ((x - a.x) * dy - (y - a.y) * dx) / len, std::atan2(dx, dy), qz, a.half + (b.half - a.half) * u, flat, i, true }; }
    }
    return best;
}
template <class Pts> Line FromLane(const Pts& pts, int count, double half, bool air) {
    Line l; l.why = "road";
    for (int i = 0; i < count; ++i) l.Add({ double(pts[i].x), double(pts[i].y), double(pts[i].z), half, 1, air, Piece::Lane });
    return l;
}

// What stands or moves in the world: one box each (World's shapes, one rule; drivedesk fills it).
struct Box {
    double x = 0, y = 0, heading = 0, halfWidth = .2, halfLength = .2, base = 0, top = 1, room = .15;  // room: extra distance kept from it
    double vx = 0, vy = 0; bool moving = false, waits = false, queued = false, person = false, mark = false;  // waits: an occupied car standing in traffic
    std::uint32_t owner = 0; int index = -1; const char* what = "solid";
};
struct Pose { double x = 0, y = 0, z = 0, heading = 0; };
struct Size { double halfWidth = 1.25, halfLength = 2.3, height = 2, climb = .35; };
using Floor = std::function<bool(double, double, double&)>;

struct Task {                       // everything Make needs, copied: it runs on another thread
    Pose from; Size size; double turn = .2;  // turn: tightest curvature the car really makes (1/m)
    bool air = false, spin = false; double clear = 2.5;  // air: height kept over what is under it; spin: it can turn on the spot
    double ground = std::nan("");  // the ground under the car now: in the air, heights are measured from it where the floor is unknown (never from the car)
    std::vector<Box> boxes; Floor floor;
    Line road; double roadFrom = 0, roomLeft = 4, roomRight = 4;  // a road to get back on: from station roadFrom, room of the whole road each side
    double gx = 0, gy = 0, gz = 0, radius = 2; bool stop = true;  // else a goal
    bool toRoad = false, turnRound = false;  // turnRound: a road on the way to a goal: it turns round to join it, as to a goal
};

namespace rules {
constexpr double cell = .5, step = 1.0, reach = 40; constexpr int side = 160, bins = 36;
constexpr double back = 1.6, shift = 4.0, bend = .25, offRoad = 3.0, near_ = .5, spin = .35;  // m of driving each is worth
constexpr double corner = .35;  // m: the body's corners outside its three circles, and half a cell
constexpr double backShort = 9.0, backLong = 4.0;  // to a goal, past backShort metres in one go backing costs backLong a metre: it turns round
constexpr double roomWanted = 1.5;  // m beside the car kept from solids on the way to a goal, where there is room
constexpr double drop = 1.1; constexpr int visits = 120000;
}

class Ground {  // the ground round the car as cells: how far to the nearest solid, and the way left to the goal
public:
    double x0 = 0, y0 = 0; std::vector<float> dist, togo, lane; std::vector<std::uint8_t> solid;
    static constexpr int n = rules::side;
    static int Id(int i, int j) { return j * n + i; }
    bool Cell(double x, double y, int& i, int& j) const { i = int(std::floor((x - x0) / rules::cell)); j = int(std::floor((y - y0) / rules::cell)); return i >= 0 && j >= 0 && i < n && j < n; }
    void Mid(int i, int j, double& x, double& y) const { x = x0 + (i + .5) * rules::cell; y = y0 + (j + .5) * rules::cell; }
    void Build(const Task& t, double cx, double cy, double lift) {
        x0 = cx - rules::reach; y0 = cy - rules::reach; solid.assign(n * n, 0); dist.assign(n * n, 1e6f); lane.assign(n * n, 0);
        std::vector<float> z(n * n / 4, std::nanf(""));
        if (t.floor) for (int j = 0; j < n / 2; ++j) for (int i = 0; i < n / 2; ++i) { double f; if (t.floor(x0 + (2 * i + 1) * rules::cell, y0 + (2 * j + 1) * rules::cell, f)) z[j * n / 2 + i] = float(f); }
        auto ground = [&](int i, int j) { const float f = z[(j / 2) * (n / 2) + i / 2]; return std::isfinite(f) ? double(f) : t.air && std::isfinite(t.ground) ? t.ground : t.from.z; };
        if (!t.air) for (int j = 1; j < n - 1; ++j) for (int i = 1; i < n - 1; ++i) {  // an edge no wheel takes
            const double a = ground(i, j); if (std::fabs(ground(i + 1, j) - a) > rules::drop || std::fabs(ground(i, j + 1) - a) > rules::drop) solid[Id(i, j)] = 1; }
        for (const auto& b : t.boxes) {
            if (b.moving) continue;
            const double r = std::hypot(b.halfWidth, b.halfLength) + rules::cell, c = std::cos(b.heading), s = std::sin(b.heading);
            const int i0 = std::max(0, int((b.x - r - x0) / rules::cell)), i1 = std::min(n - 1, int((b.x + r - x0) / rules::cell));
            const int j0 = std::max(0, int((b.y - r - y0) / rules::cell)), j1 = std::min(n - 1, int((b.y + r - y0) / rules::cell));
            const double grow = .5 * rules::cell + std::max(0.0, b.room - .15);
            for (int j = j0; j <= j1; ++j) for (int i = i0; i <= i1; ++i) {
                double x, y; Mid(i, j, x, y); const double dx = x - b.x, dy = y - b.y;
                if (std::fabs(dx * c - dy * s) > b.halfWidth + grow || std::fabs(dx * s + dy * c) > b.halfLength + grow) continue;
                const double under = ground(i, j) + (t.air ? lift : 0.0);
                if (b.top > under + (t.air ? 0.0 : t.size.climb) && b.base < under + t.size.height) solid[Id(i, j)] = 1;
            }
        }
        const float q = float(rules::cell), r2 = q * 1.41421f;  // two passes: distance to the nearest solid
        for (int k = 0; k < n * n; ++k) if (solid[k]) dist[k] = 0;
        auto pull = [&](int i, int j, int di, int dj, float w) { const int a = i + di, b = j + dj; if (a >= 0 && b >= 0 && a < n && b < n) dist[Id(i, j)] = std::min(dist[Id(i, j)], dist[Id(a, b)] + w); };
        for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i) { pull(i, j, -1, 0, q); pull(i, j, 0, -1, q); pull(i, j, -1, -1, r2); pull(i, j, 1, -1, r2); }
        for (int j = n - 1; j >= 0; --j) for (int i = n - 1; i >= 0; --i) { pull(i, j, 1, 0, q); pull(i, j, 0, 1, q); pull(i, j, 1, 1, r2); pull(i, j, -1, 1, r2); }
        if (t.toRoad && t.road.Usable()) {  // how far each cell lies outside the road (0: on it)
            const auto& g = t.road.legs.front();
            for (int j = 0; j < n; j += 2) for (int i = 0; i < n; i += 2) { double x, y; Mid(i, j, x, y); const auto o = Project(t.road, g, x, y, t.from.z);
                const float out = o.ok ? float(std::max({ 0.0, o.d - t.roomRight, -t.roomLeft - o.d, o.gap - std::max(t.roomLeft, t.roomRight) })) : 1e3f;
                lane[Id(i, j)] = lane[Id(i + 1, j)] = lane[Id(i, j + 1)] = lane[Id(i + 1, j + 1)] = out; }
        }
    }
    double Dist(double x, double y) const { int i, j; return Cell(x, y, i, j) ? dist[Id(i, j)] : 1e6; }
    // Room round the body: three circles along its length against the nearest solid.
    double Clear(double x, double y, double h, const Size& z) const {
        const double off = std::max(0.0, z.halfLength - z.halfWidth * .8), sx = std::sin(h) * off, sy = std::cos(h) * off;
        return std::min({ Dist(x, y), Dist(x + sx, y + sy), Dist(x - sx, y - sy) }) - z.halfWidth;
    }
    template <class Goals> void Way(const Goals& goals, double body) {  // the shortest way left from every cell (a car's width, no turning)
        togo.assign(n * n, 1e9f); using E = std::pair<float, int>; std::priority_queue<E, std::vector<E>, std::greater<E>> q;
        for (const auto& [x, y] : goals) { int i, j; if (Cell(x, y, i, j)) { togo[Id(i, j)] = 0; q.push({ 0.f, Id(i, j) }); } }
        while (!q.empty()) { const auto [c, k] = q.top(); q.pop(); if (c > togo[k]) continue; const int i = k % n, j = k / n;
            for (int dj = -1; dj <= 1; ++dj) for (int di = -1; di <= 1; ++di) { if (!di && !dj) continue; const int a = i + di, b = j + dj; if (a < 0 || b < 0 || a >= n || b >= n) continue;
                const int m = Id(a, b); const float w = float(rules::cell * (di && dj ? 1.41421 : 1.0)) * (dist[m] < body ? 12.f : 1.f), v = c + w; if (v < togo[m]) { togo[m] = v; q.push({ v, m }); } } }
    }
};

// part: only as near as it could get; shut from there.
struct Made { Line line; bool ok = false, part = false; const char* why = ""; int visits = 0; double lift = 0; };

inline Made Search(const Task& t, double lift) {
    using namespace rules; Made out; out.lift = lift;
    double tx = t.gx, ty = t.gy; const Leg roadLeg = t.toRoad && t.road.Usable() ? t.road.legs.front() : Leg{};
    if (t.toRoad && !t.road.Usable()) { out.why = "no_road_given"; return out; }
    const double way = std::hypot(tx - t.from.x, ty - t.from.y), far_ = reach - 10; bool cut = false;
    if (!t.toRoad && way > far_) { tx = t.from.x + (tx - t.from.x) * far_ / way; ty = t.from.y + (ty - t.from.y) * far_ / way; cut = true; }  // as far as the world is known
    static thread_local Ground g; g.Build(t, t.from.x, t.from.y, lift);
    std::vector<std::pair<double, double>> goals;
    if (t.toRoad) for (double s = t.roadFrom; s <= std::min(t.road.Length(), t.roadFrom + 30); s += 1.0) { double x, y; World(t.road, roadLeg, s, 0, x, y); if (g.Dist(x, y) > t.size.halfWidth) goals.push_back({ x, y }); }
    else goals.push_back({ tx, ty });
    if (goals.empty()) { out.why = "the_road_ahead_is_full"; return out; }
    g.Way(goals, t.size.halfWidth);
    struct Node { double x, y, h; float cost; int from; std::int8_t dir, steer; float backed = 0; };  // backed: metres reversed in one go so far
    static thread_local std::vector<Node> nodes; static thread_local std::vector<float> best; nodes.clear(); best.assign(std::size_t(side) * side * bins * 2, 1e9f);
    using E = std::pair<float, int>; std::priority_queue<E, std::vector<E>, std::greater<E>> open;
    auto key = [&](double x, double y, double h, int dir) -> long { int i, j; if (!g.Cell(x, y, i, j)) return -1; const int b = int(std::floor((Wrap(h) + kPi) / (2 * kPi) * bins)) % bins; return ((long(Ground::Id(i, j)) * bins) + b) * 2 + (dir < 0); };
    auto left = [&](double x, double y) { int i, j; return g.Cell(x, y, i, j) ? double(g.togo[Ground::Id(i, j)]) : 1e9; };
    const double startClear = g.Clear(t.from.x, t.from.y, t.from.heading, t.size), startLeft = left(t.from.x, t.from.y);
    int si, sj; const double startOut = g.Cell(t.from.x, t.from.y, si, sj) ? g.lane[Ground::Id(si, sj)] : 0.0;
    nodes.push_back({ t.from.x, t.from.y, t.from.heading, 0, -1, 0, 0 }); open.push({ float(startLeft), 0 });
    int end = -1, closest = 0; double closestLeft = startLeft, joinS = 0;
    while (!open.empty() && out.visits < visits) {
        const auto [f, id] = open.top(); open.pop(); const Node c = nodes[id];
        if (const long k = id ? key(c.x, c.y, c.h, c.dir) : -1; k >= 0 && c.cost > best[k] + 1e-4f) continue;
        ++out.visits;
        const double rest = left(c.x, c.y); if (rest < closestLeft - .25 && c.dir >= 0) { closestLeft = rest; closest = id; }
        if (t.toRoad) { if (rest < 3 && c.dir >= 0) { const auto o = Project(t.road, roadLeg, c.x, c.y, t.from.z);
            if (o.ok && o.s >= t.roadFrom - .5 && std::fabs(o.d) < .5 && o.gap < .8 && std::fabs(Wrap(o.heading - c.h)) < .2) { end = id; joinS = o.s; break; } } }
        else if (std::hypot(c.x - tx, c.y - ty) <= std::max(.8, cut ? 3.0 : t.radius * .7)) { end = id; break; }
        for (int dir : { 1, -1 }) for (int st = -2; st <= 2; ++st) {
            const double kappa = t.turn * st * .5; double x = c.x, y = c.y, h = c.h; bool hit = false; double tight = 1e6; const double run = step * .5;
            for (int m = 0; m < 2 && !hit; ++m) { const double mid = h + .5 * dir * run * kappa; x += std::sin(mid) * dir * run; y += std::cos(mid) * dir * run; h += dir * run * kappa;
                const double cl = g.Clear(x, y, h, t.size); tight = std::min(tight, cl);
                const double gone = std::hypot(x - t.from.x, y - t.from.y); hit = cl < corner && !(gone < 4 && cl >= startClear + .15 * gone - .05); }  // touching at the start: only outward
            if (hit) continue;
            const long k = key(x, y, h, dir); if (k < 0) continue;
            const double backed = dir < 0 ? c.backed + step : 0.0;
            double cost = c.cost + step * (dir < 0 ? ((!t.toRoad || t.turnRound) && backed > backShort ? backLong : back) : 1.0) + bend * std::abs(st - c.steer) + .1 * std::abs(st);
            if (c.dir && c.dir != dir) cost += shift; if (tight < near_) cost += near_ - tight;
            if (t.toRoad) { int i, j; g.Cell(x, y, i, j); const double o = g.lane[Ground::Id(i, j)]; if (o > startOut + 2.0 && o > 1.0) continue; if (o > 0) cost += offRoad * step; }
            if (!t.toRoad && tight < roomWanted) cost += roomWanted - std::max(tight, near_);  // to a goal it keeps well off things where it can
            if (cost >= best[k]) continue; best[k] = float(cost);
            const double r = left(x, y); if (r > 1e8) continue;
            nodes.push_back({ x, y, h, float(cost), id, std::int8_t(dir), std::int8_t(st), float(backed) }); open.push({ float(cost + r), int(nodes.size()) - 1 });
        }
        if (t.spin) for (int turn : { -1, 1 }) { const double h = Wrap(c.h + turn * 2 * kPi / bins); const long k = key(c.x, c.y, h, 1); const double cost = c.cost + spin; if (k < 0 || cost >= best[k] || g.Clear(c.x, c.y, h, t.size) < std::min(0.0, startClear)) continue;
            best[k] = float(cost); nodes.push_back({ c.x, c.y, h, float(cost), id, 1, 0 }); open.push({ float(cost + left(c.x, c.y)), int(nodes.size()) - 1 }); }
    }
    if (end < 0) { if (t.toRoad || closest == 0 || startLeft - closestLeft < 3) {  // part of the way back to a road is no way
        out.why = out.visits >= visits ? "searched_too_long" : "no_way_past_the_solids"; return out; } end = closest; out.line.whole = false; out.part = true; }
    std::vector<int> chain; for (int i = end; i >= 0; i = nodes[i].from) chain.push_back(i);
    std::reverse(chain.begin(), chain.end());
    double turned = 0; bool backs = false; for (std::size_t i = 1; i < chain.size(); ++i) { turned += std::fabs(Wrap(nodes[chain[i]].h - nodes[chain[i - 1]].h)); backs |= nodes[chain[i]].dir < 0; }
    for (std::size_t i = 0; i < chain.size(); ++i) {
        const Node& c = nodes[chain[i]]; const int dir = c.dir ? c.dir : chain.size() > 1 ? (nodes[chain[1]].dir < 0 ? -1 : 1) : 1; Point q; q.x = c.x; q.y = c.y; q.dir = dir; q.air = t.air;
        double z = t.air && std::isfinite(t.ground) ? t.ground : t.from.z; if (t.floor) t.floor(c.x, c.y, z); q.z = t.air ? z + lift : z; q.half = std::clamp(g.Clear(c.x, c.y, c.h, t.size) - .2, .05, .6);
        q.piece = dir < 0 ? Piece::BackUp : turned > 2.4 && backs ? Piece::TurnRound : t.air && lift > t.clear + 1 ? Piece::Climb : t.toRoad ? Piece::Join : Piece::Open;
        out.line.Add(q);
    }
    out.line.whole = out.line.whole && !cut; out.line.stopAtEnd = !out.line.whole || t.stop; out.line.why = t.toRoad ? "back_to_the_road" : "to_the_goal";
    if (t.toRoad && out.line.whole) {  // the road goes on from where the car joins it
        for (std::size_t i = 0; i < t.road.p.size(); ++i) if (t.road.s[i] > joinS + .5) out.line.Add(t.road.p[i]);
        out.line.stopAtEnd = false;
    }
    out.ok = out.line.Usable(); out.why = out.ok ? out.line.why : "already_there"; return out;
}
// In the air the lowest height with a way is taken: over the ground, then over what is in the way.
inline Made Make(const Task& t) {
    if (!t.air) return Search(t, 0);
    Made m; for (double up : { t.clear, t.clear + 4, t.clear + 9, t.clear + 18, t.clear + 35 }) { m = Search(t, up); if (m.ok && m.line.whole) return m; }
    return m;
}
}
