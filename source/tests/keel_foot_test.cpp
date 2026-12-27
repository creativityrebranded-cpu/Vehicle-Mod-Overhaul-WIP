// The foot of the ring road's ramp, with the line's real points (38-62) and the ground the cars stood on there (-61.7). trafficroute.h and
// roadheight.h are the game's own code; "before" is the car's own height taken as it is, as in the build that ran on 2026-12-26 21:31.
#include "road_elevation.h"
#include <cstdio>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
using namespace trafficroute; using V = trafficdata::Vec;
static const double pts[][4] = { {-99.97,1958.39,19.16,0},{-88.64,1948.8,19.94,0},{-77.07,1939.5,20.37,0},{-29.95,1902.31,20.34,0},{-12.48,1888.91,20.37,20},{-22.99,1874.95,20.11,0},{-144.44,1720.59,-53.69,0},{-146.34,1707.3,-42.81,20},
    {-176.26,1738.11,-37.11,20},{-141.66,1753.29,-59.69,0},{-121.77,1755.69,-69.31,20},{-95.93,1757.52,-82.34,0},{-69.59,1757.8,-91.72,0},{-62.01,1755.75,-94.77,0},{-54.16,1748.73,-97.89,0},{-48.87,1746.21,-98.05,20},{-46.9,1741.86,-93.02,20},{-48.14,1738.15,-96.8,20},{-50.48,1732.79,-95.0,0},{-58.53,1689.94,-116.59,0},{-64.66,1654.46,-131.84,0} };
static Line line;
static double GroundAt(double x, double y, double z) {  // the slab at the foot; elsewhere the road's own surface under the line
    if (x < -128 && y > 1700 && y < 1775) return -61.7;
    const auto p = At(line, 0, NearestProgress(line, 0, x, y, z, false, 0)); return p.z; }
static bool Known(double x, double y, double z, double within, double& f) { f = GroundAt(x, y, z); return std::fabs(f - z) <= within; }
struct Out { double through = 0; int joins = 0, behind = 0, waits = 0; };
// It drives the line's way over the real ground from before the foot; whenever the trip is asked again (every 3 s, as after a far drive) it may rejoin.
static Out Drive(bool now) {
    Out o; Trip t; t.leg = Leg::Follow; t.lane = 0; t.lap = true; double u = 0; const double from = [&] { double best = 1e9, at = 0; for (double q = 0; q < line.Span(); q += .05) { const auto p = At(line, 0, q); if (const double d = std::hypot(p.x + 100, p.y - 1777); d < best) { best = d; at = q; } } return at; }();
    t.lastU = u = from; t.uKnown = true; t.targetU = line.Span(); double way = 0; auto p = At(line, 0, u); double x = p.x, y = p.y, z = GroundAt(x, y, p.z);
    for (int i = 0; i < 1200 && u < line.Span() - 1; ++i) { const double lz = now ? road_elevation::OnLine(line, t, true, x, y, z, Known) : z;
        if (i % 60 == 30 && t.leg == Leg::Follow && RejoinIfDisplaced(line, t, { x, y, lz }, 3.0)) ++o.joins;
        const auto g = Step(line, t, x, y, lz, 3.0, 4.0); if (t.leg == Leg::Join) { ++o.waits; }
        const auto a = At(line, 0, u), b = At(line, 0, u + .02); const double fx = b.x - a.x, fy = b.y - a.y; if ((g.x - x) * fx + (g.y - y) * fy < -.3 * std::hypot(fx, fy)) ++o.behind;
        if (t.leg == Leg::Join) continue;  // it stands until it has joined
        const double was = u; u = LeadU(line, 0, u, .25); if (u <= was) break; const auto q = At(line, 0, u); x = q.x; y = q.y; z = GroundAt(x, y, q.z); way += .25; }
    o.through = u / line.Span(); return o; }
int main() {
    trafficdata::Route r; r.ring = false; r.closed = false; r.lanes = 1; r.width = 20; for (const auto& p : pts) { r.points.push_back({ p[0], p[1], p[2] }); r.rounding.push_back(p[3]); } line = Build(r); CHECK(!line.error, "no line");
    const auto was = Drive(false), is = Drive(true);
    std::printf("before: %.0f %% of the way, went back to joining %d times, %d updates stuck in the join, road pointed behind %d times\nnow:    %.0f %%, %d, %d, %d\n", was.through * 100, was.joins, was.waits, was.behind, is.through * 100, is.joins, is.waits, is.behind);
    CHECK(was.joins > 0 && was.waits > 200, "the old rule should show the fault"); CHECK(is.through > .95, "%.2f", is.through); CHECK(!is.joins && !is.waits && !is.behind, "%d %d %d", is.joins, is.waits, is.behind);
    {   Trip t; t.leg = Leg::Follow; t.uKnown = true; t.lastU = 5.4; const auto p = At(line, 0, t.lastU); auto deck = [&](double, double, double z, double within, double& f) { for (const double q : { p.z, p.z - 9 }) if (std::fabs(q - z) <= within) { f = q; return true; } return false; };
        CHECK(road_elevation::OnLine(line, t, true, p.x, p.y, p.z - 9, deck) == p.z - 9, "fallen from a bridge that is there: it is off its road"); CHECK(RejoinIfDisplaced(line, t, { p.x, p.y, p.z - 9 }, 3.0), "and rejoins"); }
    {   Trip t; t.leg = Leg::Follow; t.uKnown = true; t.lastU = 9.0; const auto p = At(line, 0, t.lastU); auto none = [](double, double, double, double, double&) { return false; }; auto slab = [](double, double, double z, double within, double& f) { f = -61.7; return std::fabs(f - z) <= within; };
        CHECK(road_elevation::OnLine(line, t, true, p.x, p.y, p.z - 9, none) == p.z - 9, "in the air: the height counts"); CHECK(road_elevation::OnLine(line, t, true, p.x + 20, p.y, -61.7, slab) == -61.7, "far beside: counts"); CHECK(road_elevation::OnLine(line, t, false, p.x, p.y, p.z - 9, slab) == p.z - 9, "a hover road: counts"); }
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
