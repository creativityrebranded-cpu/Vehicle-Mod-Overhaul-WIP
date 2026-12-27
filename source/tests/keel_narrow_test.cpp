// Narrow parts of a road: found from the road's own lanes, and shared by the turns book, one direction at a time.
#include "roadnetwork.h"
#include "lane_reservations.h"
#include <cstdio>
static int bad = 0, n_ = 0;
#define CHECK(c, ...) do { ++n_; if (!(c)) { ++bad; std::printf("FAIL %d: %s ", __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
static trafficdata::Route Road(const char* name, double width, double length) { trafficdata::Route r; r.name = name; r.ring = false; r.closed = false; r.lanes = 2; r.width = width; for (double y = 0; y <= length; y += 10) r.points.push_back({ 0, y, .8 }); return r; }
int main() {
    { roadnetwork::Network n; n.Build({ Road("wide", 8, 60) }, {}); CHECK(n.narrows.empty(), "%zu", n.narrows.size()); }
    { roadnetwork::Network n; n.Build({ Road("long", 2, 400) }, {}); CHECK(n.narrows.empty() && n.narrowTooLong == 1, "%zu %d", n.narrows.size(), n.narrowTooLong); }
    { auto one = Road("one_way", 2, 60); one.lanes = 1; roadnetwork::Network n; n.Build({ one }, {}); CHECK(n.narrows.empty(), "%zu", n.narrows.size()); }
    roadnetwork::Network n; n.Build({ Road("narrow", 2, 60) }, {}); CHECK(n.narrows.size() == 1, "%zu", n.narrows.size()); if (n.narrows.empty()) return 1;
    const auto& w = n.narrows[0]; const auto& l = n.lines[0]; CHECK(w.length > 50 && w.length < 70, "%.1f", w.length);
    CHECK(trafficroute::Direction(l, w.laneA) > 0 && trafficroute::Direction(l, w.laneB) < 0, "directions");
    CHECK(trafficroute::DistanceAlong(l, w.laneA, w.from, w.to) > 40 && trafficroute::DistanceAlong(l, w.laneB, w.to, w.from) > 40, "each lane enters at its own end");
    // Six cars, three from each end, sharing it.
    struct C { unsigned id; int way; double d, v = 6, waited = 0; }; std::vector<C> cars = { { 1, 0, 15 }, { 2, 1, 18 }, { 3, 0, 25 }, { 4, 1, 28 }, { 5, 0, 35 }, { 6, 1, 38 } }; lane_reservations::ReservationBook book; double both = 0; int done = 0; double t = 0;
    for (; t < 120 && done < 6; t += .1) { std::vector<lane_reservations::ReservationRequest> asks; for (auto& c : cars) { lane_reservations::ReservationRequest a; a.car = c.id; a.place = 1; a.approach = 1 + c.way; a.distance = std::max(0.0, c.d); a.speed = c.v; a.through = w.length + 11; a.waited = c.waited; a.inside = c.d <= 0 && c.d > -w.length; a.gone = c.d <= -w.length; asks.push_back(a); }
        for (const auto& a : book.Decide(1, t, asks)) for (auto& c : cars) if (c.id == a.car) { double cap = 8; if (!a.go) cap = std::min(lane_reservations::Pace(c.d, t, a.at), std::sqrt(7 * std::max(0.0, c.d - .5))); for (const auto& o : cars) if (o.way == c.way && o.d < c.d && c.d - o.d < 9) cap = std::min(cap, o.v); c.v = std::max(0.0, c.v + std::clamp(cap - c.v, -.6, .4)); if (c.v < .3 && c.d > 0) c.waited += .1; }
        done = 0; bool in[2] = {}; for (auto& c : cars) { c.d -= c.v * .1; done += c.d <= -w.length; if (c.d < 0 && c.d > -w.length) in[c.way] = true; } if (in[0] && in[1]) both += .1; }
    std::printf("narrow part %.0f m: %d of 6 through in %.0f s, both ways inside %.1f s\n", w.length, done, t, both); CHECK(done == 6, "%d", done); CHECK(both == 0, "%.1f", both);
    std::printf("%d checks, %d failed\n", n_, bad); return bad ? 1 : 0;
}
