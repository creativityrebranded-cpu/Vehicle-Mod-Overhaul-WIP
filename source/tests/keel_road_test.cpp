// carroad.h: a traffic car has its road from the first moment, with or without a driver. movecmd.h + railforce.h: the lift onto the road on a ramp.
// Both are the game's own code; "before" is the rule of the build that ran on 2026-12-26 21:31, written out here.
#include "road_following.h"
#include "movecmd.h"
#include "railforce.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
struct Slot { double y = 0; int steps = 0, travel = 1; bool ended = false; } g_slot;
static int StepIt(void* u, double, double y, double, FvoTripGoal* g) { auto& s = *static_cast<Slot*>(u); ++s.steps; s.y = y; if (s.ended) return 1; *g = { 0, y + 20, 0, 1, 1, 0, 8 }; return 0; }
static int Lane(void* u, FvoLaneGuidanceV1* out) { auto& s = *static_cast<Slot*>(u); FvoLaneGuidanceV1 l; l.identity = 9; l.travel = s.travel; l.speed = 8; for (int i = 0; i < 40; ++i) l.points[l.count++] = { 0, s.y - 6 + i * 2.0, 0 }; *out = l; return 1; }
// One car on a ramp of 1 in 1.7 (30 degrees) going down at 3.2 m/s: gravity, springs at the road, the road's height measured every `every` seconds.
struct Ride { int thrown = 0; double highest = 0, deepest = 0; };
static Ride Ramp(bool now, double every, double grade) {
    movecmd::Command m; Ride r; const double n = std::sqrt(1 + grade * grade); m.road[0] = 0; m.road[1] = float(grade / n); m.road[2] = float(1 / n); double y = 0, z = .1, vz = -3.2 * grade, next = 0; const double dt = 1 / 60.0;
    for (int i = 0; i < 600; ++i) { const double t = i * dt, vy = 3.2, road = -grade * y; if (t >= next) { next = t + every; m.roadZ = road; m.roadX = 0; m.roadY = y; m.roadZAt = 1; }
        const double deck = now ? m.RoadUnder(0, y, true) : m.roadZ, below = deck + .1 - z, slope = -(m.road[1] * vy) / m.road[2]; if (z < deck - .1) { const double lift = now ? railforce::LiftOnto(below, slope) : std::clamp(below * 6, .5, 10.0); if (vz < lift) { if (lift - vz > 2.5) ++r.thrown; vz = lift; } }
        const double gap = z - road; vz += -9.8 * dt; if (gap < .1) vz += ((.1 - gap) * 220 + std::max(0.0, (slope - vz)) * 14) * dt; z += vz * dt; y += vy * dt; r.highest = std::max(r.highest, z - road); r.deepest = std::min(r.deepest, z - road); }
    return r;
}
int main() {
    routeguidance::provider = &Lane; const FvoTripClaim trip{ &StepIt, &g_slot, "car journey" }; road_following::Trip mine, drivers; const char* why = ""; std::uint64_t now = 1000; double y = 0;
    auto take = [&](void* u, const FvoTripGoal&) { routeguidance::Capture(7, u, now); };
    {   const bool before = !routeguidance::Get(7, now) || routeguidance::Get(7, now)->travel != 1; CHECK(before, "before: a car without a driver flies"); CHECK(!road_following::Flies(7, now, false, &why), "no road yet: it must not fly"); }
    int without = 0, flew = 0; const void* owner = nullptr;
    for (int i = 0; i < 1200; ++i, now += 16, y += .1) {   // 19 s: nobody, then a driver, then nobody again. The trip is asked by one of them, never both.
        const bool driver = i >= 400 && i < 800; auto& who = driver ? drivers : mine; const auto a = who.Update(0x500, &trip, now, false, 0, y, 0, take);
        CHECK(a.go, "stopped: %s", a.why); without += !routeguidance::Get(7, now); flew += road_following::Flies(7, now, false, &why); if (!owner) owner = routeguidance::frames[7].lane.count ? &g_slot : nullptr; }
    std::printf("19 s, nobody - driver - nobody: %d updates without a road, %d in the air, trip asked %d times\n", without, flew, g_slot.steps); CHECK(!without, "%d", without); CHECK(!flew, "%d", flew); CHECK(g_slot.steps > 250 && g_slot.steps < 420, "%d", g_slot.steps);
    { const int was = g_slot.steps; for (int i = 0; i < 125; ++i, now += 16) { mine.Update(0x500, &trip, now, true, 0, y, 0, take); CHECK(routeguidance::Get(7, now), "a far car lost its road"); } CHECK(g_slot.steps - was <= 6, "far: asked %d times in 2 s", g_slot.steps - was); }
    g_slot.ended = true; now += 600; { const auto a = mine.Update(0x500, &trip, now, false, 0, y, 0, take); CHECK(!a.go && !std::strcmp(a.why, "its_trip_ended"), "%s", a.why); } g_slot.ended = false;
    { Slot other; const FvoTripClaim t2{ &StepIt, &other, "car journey" }; const auto a = mine.Update(0x500, &t2, now + 1, false, 0, y, 0, take); CHECK(a.go && a.asked && other.steps == 1, "a new trip is asked at once"); }
    { const auto a = mine.Update(0x500, nullptr, now, false, 0, y, 0, take); CHECK(!a.go && !std::strcmp(a.why, "no_trip_yet"), "%s", a.why); }
    g_slot.travel = 2; now += 100; mine.Update(0x500, &trip, now, false, 0, y, 0, take); CHECK(road_following::Flies(7, now, false, &why), "a road set to hover is flown"); CHECK(road_following::Flies(7, now + 3000, false, &why), "a late road keeps its kind");
    for (const double grade : { .58, -.58, 0.0 }) for (const double every : { .1, .25, 1.0 }) { const auto was = Ramp(false, every, grade), is = Ramp(true, every, grade);
        std::printf("%s, height read every %.2f s: thrown %d times before, %d now; highest over the road %.2f m before, %.2f now; deepest %.2f now\n", grade > 0 ? "down the ramp" : grade < 0 ? "up the ramp  " : "level        ", every, was.thrown, is.thrown, was.highest, is.highest, is.deepest);
        CHECK(!is.thrown, "%d", is.thrown); CHECK(is.highest < .3, "%.2f", is.highest); CHECK(is.deepest > -.3, "%.2f", is.deepest); if (grade > 0) CHECK(was.thrown > 0, "the old rule should show the fault"); }
    {   movecmd::Command m; m.road[1] = .5f; m.road[2] = .866f; m.roadZ = 5; CHECK(m.RoadUnder(0, 2, false) == 5, "slope not known: the height as it is"); CHECK(std::fabs(m.RoadUnder(0, 100, true) - m.RoadUnder(0, 6, true)) < 1e-9, "carried too far"); }
    {   movecmd::Command m; m.roadZ = 5; CHECK(m.RoadUnder(3, 3, true) == 5, "level road"); CHECK(std::fabs(railforce::LiftOnto(1, 0) - 6) < 1e-9 && railforce::LiftOnto(0, 0) == .5, "level road: the lift as it was"); }
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
