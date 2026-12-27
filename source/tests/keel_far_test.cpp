// Far cars: moved once a step (no weaving), kept far while their body is away or their line is short, and made on the road. The rules are the
// game's own (virtualphysics.h, fleetrail_policy.h, handoffledger.h, spawnflow.h); "before" is what the build of 2026-12-26 23:02 did.
#include "virtualphysics.h"
#include "fleetrail_policy.h"
#include "near_far_handoff.h"
#include "traffic/spawnflow.h"
#include <cstdio>
#include <vector>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
using P3 = FvoFleetRailPoint;
static std::vector<P3> Lane() { std::vector<P3> r; double x = 0, y = 0, h = 0; for (int i = 0; i < 1600; ++i) { const double d = i * .5, k = (d > 40 && d < 80) ? 1 / 30. : (d > 110 && d < 140) ? -1 / 20. : (d > 200 && d < 215) ? 1 / 14. : (d > 215 && d < 230) ? -1 / 14. : 0; h += k * .5; x += .5 * std::sin(h); y += .5 * std::cos(h); r.push_back({ x, y, 0 }); } return r; }
struct Ride { int crosses = 0; double rms = 0, worst = 0, way = 0; };
// engine: 1 the game's step carries the body on by its speed, 0 it does not (a body it does not step), 2 it starts to half way.
static Ride Go(bool once, double v, double dt, int engine) {
    static const auto lane = Lane(); virtualphysics::Subscription sub{}; bicycle::Spec car; car.car.lock = .6; car.car.wheelbase = 3; car.maxSpeed = v + 6; fleetrail::Carried carried; Ride r;
    double x = 1.2, y = 0, vx = 0, vy = v, station = 0, next = 0, speed = v, sum = 0; fleetrail::Path path; int side = 0, n = 0; const double all = 420 / v;
    for (double t = 0; t < all; t += dt) {
        if (t >= next) { next += .75; std::size_t u = 0; double b = 1e9; for (std::size_t i = 0; i < lane.size(); ++i) if (const double d = std::hypot(lane[i].x - x, lane[i].y - y); d < b) { b = d; u = i; } std::vector<P3> w{ { x, y, 0 } }; for (std::size_t k = 1; k < 64 && u + 8 * k < lane.size(); ++k) w.push_back(lane[u + 8 * k]); if (w.size() < 3) break; path.Set(w.data(), unsigned(w.size())); station = path.Project(x, y, 0); }
        speed = fleetrail::Approach(speed, std::min(v, path.CornerSpeed(station)), dt); const auto a = path.At(station); station = path.Advance(station, speed * dt); const auto g = path.At(station), ahead = path.At(path.Advance(station, 4));
        virtualphysics::Command c{}; c.curX = x; c.curY = y; c.curVx = vx; c.curVy = vy; c.wantX = g.x; c.wantY = g.y; c.wantVx = (g.x - a.x) / dt; c.wantVy = (g.y - a.y) / dt; c.maxHorizMps = std::max(12., v + 6); c.maxVertMps = 16; c.gravityMps2 = 9.8; c.dt = dt; c.floor = { true, 0, true, 0, false }; c.car = &car; c.facing = std::atan2(ahead.x - g.x, ahead.y - g.y);
        carried.See({ x, y, 0 }); const double x0 = x, y0 = y; const auto o = virtualphysics::Step(sub, c); P3 put{ o.posX, o.posY, 0 }; if (once) put = carried.Place(put, { o.velX, o.velY, 0 }, dt);
        x = put.x; y = put.y; vx = o.velX; vy = o.velY; if (engine == 1 || (engine == 2 && t > all / 2)) { x += vx * dt; y += vy * dt; } r.way += std::hypot(x - x0, y - y0);
        double b = 1e9, e = 0; for (std::size_t i = 1; i < lane.size(); ++i) { const double dx = lane[i].x - lane[i - 1].x, dy = lane[i].y - lane[i - 1].y, d = std::hypot(x - lane[i].x, y - lane[i].y); if (d < b) { b = d; e = ((x - lane[i].x) * dy - (y - lane[i].y) * dx) / .5; } }
        if (t > 3) { sum += e * e; r.worst = std::max(r.worst, std::fabs(e)); ++n; if (std::fabs(e) > .1) { const int k = e > 0 ? 1 : -1; if (side && k != side) ++r.crosses; side = k; } } }
    r.rms = std::sqrt(sum / std::max(1, n)); return r; }
// A far car (900 m out) over `seconds`: its body is away for .12 s every 5 s; its line ends `end` m ahead. Who holds it?
struct Held { int toNear = 0; double farShare = 0; };
static Held Hold(bool now, double end, bool bodyGoes) {
    near_far_handoff::Engine e; Held h; bool owner = true; int ticks = 0, far_ = 0; std::uint64_t t = 100000;
    for (int i = 0; i < 1800; ++i, t += 16) { const bool body = !(bodyGoes && i % 300 < 8); const bool was = owner; const auto c = e.Decide(7, { 900, 900, 160, body, owner, false, 0 }, t);
        if (c.share >= 1) owner = false; else if (body && (now ? fleetrail::HasLine(end) : end >= 8.0)) owner = true; else owner = now && fleetrail::StaysFar(owner, true, c.share, end);
        h.toNear += was && !owner; far_ += owner; ++ticks; }
    h.farShare = double(far_) / ticks; return h; }
int main() {
    int swings = 0; for (const double v : { 3., 5., 8., 12. }) for (const double dt : { 1 / 60., 1 / 20. }) { const auto was = Go(false, v, dt, 1), is = Go(true, v, dt, 1), still = Go(true, v, dt, 0), half = Go(true, v, dt, 2);
        std::printf("%4.0f m/s %2.0f steps/s | before: crosses %2d, worst %5.2f m | now: %d, %.2f m | not carried by the game: %d, %.2f m\n", v, 1 / dt, was.crosses, was.worst, is.crosses, is.worst, still.crosses, still.worst);
        swings += was.worst > 3; CHECK(is.worst < 1.1 && is.crosses <= 6, "still swings %.2f %d", is.worst, is.crosses); CHECK(still.worst < 1.1, "%.2f", still.worst); CHECK(half.worst < 1.3, "%.2f", half.worst); CHECK(is.way > .85 * still.way && is.way < 1.15 * still.way, "way %.0f %.0f", is.way, still.way); }
    CHECK(swings >= 6, "the old way should swing: %d of 8", swings);
    const auto a = Hold(false, 200, true), b = Hold(true, 200, true), c = Hold(false, 3, false), d = Hold(true, 3, false);
    std::printf("body away .12 s every 5 s | before: given to near %d times | now: %d\n3 m of its line left      | before: far %.0f %% of the time | now: %.0f %%\n", a.toNear, b.toNear, c.farShare * 100, d.farShare * 100);
    CHECK(a.toNear >= 5, "%d", a.toNear); CHECK(!b.toNear && b.farShare == 1, "%d", b.toNear); CHECK(c.farShare < .05, "%.2f", c.farShare); CHECK(d.farShare == 1, "%.2f", d.farShare);
    CHECK(!fleetrail::StaysFar(true, true, .5, 200), "near you it is let go"); CHECK(!fleetrail::StaysFar(true, true, 0, 0), "no line at all: nothing to hold");
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
