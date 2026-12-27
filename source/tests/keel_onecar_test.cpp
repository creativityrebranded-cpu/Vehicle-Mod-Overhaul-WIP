// ONECAR.md: one car, one record. Part 1 (carpilot.h) and part 3 (roadbook.h), the game's own rules. The cars here move and keep their distance.
#include "vehicle_pilot_adapter.h"
#include "lane_reservations.h"
#include "vehicle_push_control.h"
#include <cstdio>
#include <cstring>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
using namespace lane_reservations;

// The 2026-12-26 21:03 deadlock. B is on the lane with the turn and stands behind A; A stands beside the lane, 2 m from its joining point, and waits
// for B's turn to be over. B may not drive through A. known: the book is told who is held behind whom.
struct Stand { double joined = -1, passed = -1; };
static Stand Circle(bool known) {
    ReservationBook book; double a = 2, b = 6; double va = 0, vb = 0, since = 0; Stand r;
    for (double t = 0; t < 60; t += .1) {
        const bool aThere = a > 0; const double room = aThere ? b - 2.5 : b + 40;   // A's tail sticks into the lane until it has joined
        const bool held = aThere && room < 4; if (known) book.Follows(2, held ? 1 : 0, t);
        std::vector<ReservationRequest> asks; if (aThere) { ReservationRequest x; x.car = 1; x.place = 7; x.approach = (1ull << 63) | 1; x.distance = a; x.speed = va; x.top = 3; x.waited = t - since; asks.push_back(x); }
        if (b > -10) { ReservationRequest y; y.car = 2; y.place = 7; y.approach = 1; y.distance = std::max(0.0, b); y.inside = b < 8; y.speed = vb; y.through = 10; asks.push_back(y); }
        bool go = false; for (const auto& w : book.Decide(7, t, asks)) if (w.car == 1) go = w.go;
        va = aThere && go ? 1.5 : 0; a -= va * .1; if (a <= 0 && r.joined < 0) r.joined = t;
        vb = held ? 0 : std::min(6.0, std::max(0.0, room)); if (!aThere) vb = 5; b -= vb * .1; if (b <= -10 && r.passed < 0) r.passed = t;
    }
    return r;
}
int main() {
    {   vehicle_pilot_adapter::Slots<9> s; s.Take(8, 0xA); CHECK(s.Itself(8) && s.Of(0xA) == 8, "the car has its slot");
        int may = 0, which = 0; for (int i = 1; i < 9; ++i) if (s.FreeFor(i, 0xA)) { ++may; which = i; } CHECK(may == 1 && which == 8, "its driver may sit only in slot 8: %d choices, %d", may, which);
        CHECK(!s.FreeFor(8, 0xB) && !s.FreeFor(8, 0) && s.FreeFor(1, 0xB) && !s.FreeFor(0, 0xB), "somebody else's job got the car's slot");
        s.ByJob(8, true); CHECK(!s.Itself(8) && s.HasJob(8) && s.Of(0xA) == 8, "driven by its driver, same slot"); s.Take(8, 0xA); CHECK(s.HasJob(8), "claiming its own slot again ended the job");
        s.ByJob(8, false); CHECK(s.Itself(8), "the driver gone, the car follows its route in the same slot"); s.ByJob(8, true); s.Take(8, 0xC); CHECK(!s.HasJob(8), "another car inherited the job"); s.Leave(8); CHECK(!s.Of(0xC) && s.FreeFor(8, 0xD), "left traffic"); s.ByJob(8, true); CHECK(!s.HasJob(8), "a job on an empty slot");
    }
    {   const auto before = Circle(false), now = Circle(true); std::printf("deadlock before: joined %.1f passed %.1f   now: joined %.1f passed %.1f\n", before.joined, before.passed, now.joined, now.passed);
        CHECK(before.joined < 0 && before.passed < 0, "without the follow list the scene does not show the deadlock"); CHECK(now.joined > 0 && now.joined < 5, "%.1f", now.joined); CHECK(now.passed > now.joined && now.passed < 15, "%.1f", now.passed);
    }
    {   // A circle over two places: 1 has place A and waits at B, 2 has place B and waits at A. Whoever the book picks, both get through.
        ReservationBook b; double at[3][2] = { {}, { 0, 0 }, { 0, 0 } }; double left[3] = { 0, 30, 30 }; int through = 0; double t = 0; (void)at;
        for (; t < 60 && through < 2; t += .1) { bool ok[3] = { false, true, true };
            for (int place = 1; place <= 2; ++place) { std::vector<ReservationRequest> asks; for (unsigned c = 1; c <= 2; ++c) { const bool first = (c == 1) == (place == 1); const double edge = first ? 20 : 10; if (left[c] < edge - 9) continue; ReservationRequest a; a.car = c; a.place = place; a.approach = c; a.distance = std::max(0.0, left[c] - edge); a.inside = left[c] <= edge; a.through = 8; a.speed = 3; asks.push_back(a); }
                for (const auto& w : b.Decide(place, t, asks)) for (const auto& a : asks) if (a.car == w.car && !w.go && a.distance < 1) ok[w.car] = false; }
            for (int c = 1; c <= 2; ++c) if (ok[c] && left[c] > 0) { left[c] -= .3; if (left[c] <= 0) ++through; } }
        CHECK(through == 2, "%d of 2 got through two places", through);
    }
    {   // Not a circle: the one behind never overtakes the one it stands behind, and a car really in the way still counts.
        ReservationBook b; b.Follows(1, 2, 0); ReservationRequest x; x.car = 1; x.place = 3; x.approach = 1; x.distance = 10; x.waited = 50; ReservationRequest y; y.car = 2; y.place = 3; y.approach = 2; y.distance = 4; y.inside = true;
        for (const auto& w : b.Decide(3, 0, { x, y })) CHECK(w.go == (w.car == 2), "car %u", w.car);
        ReservationBook c; c.Follows(2, 9, 0); for (const auto& w : c.Decide(3, 0, { x, y })) if (w.car == 1) CHECK(!w.go, "2 is held by somebody else and stands in the place: 1 must wait");
        ReservationBook d; d.Follows(2, 1, 0); for (const auto& w : d.Decide(3, 5, { x, y })) if (w.car == 1) CHECK(!w.go, "an old word (5 s) about who is behind whom still counted");
        ReservationBook e; e.Follows(2, 1, 0); e.Follows(2, 0, 1); for (const auto& w : e.Decide(3, 1, { x, y })) if (w.car == 1) CHECK(!w.go, "2 is free again");
    }
    {   ReservationBook b; const auto p = b.Join(1, "ring", 0, { 100, 0, 0 }, 0).place; CHECK(b.Join(2, "ring", 0, { 108, 0, 0 }, 0).place == p, "two that join 8 m apart share a place"); CHECK(b.Join(3, "ring", 1, { 108, 0, 0 }, 0).place != p, "another lane");
        CHECK(b.Join(1, "ring", 0, { 105, 0, 0 }, 1).at.x == 100, "the place moved with the car"); CHECK(b.Join(1, "ring", 0, { 105, 0, 0 }, 1.5).since == 0, "its waiting began anew"); b.Joined(1); CHECK(!b.Joins(1, 1.5) && b.Joins(2, 1.5), "joined");
        b.Keep(4, { 200, 0, 0 }, 8, 0); CHECK(!b.SpotFree(5, { 210, 0, 0 }, 8, 1) && b.SpotFree(4, { 210, 0, 0 }, 8, 1) && b.SpotFree(5, { 217, 0, 0 }, 8, 1) && b.SpotFree(5, { 200, 0, 40 }, 8, 1), "a kept spot"); CHECK(b.SpotFree(5, { 200, 0, 0 }, 8, 31), "kept for ever"); b.Keep(4, { 200, 0, 0 }, 8, 0); b.GiveBack(4); CHECK(b.SpotFree(5, { 200, 0, 0 }, 8, 1), "not given back"); }
    {   vehicle_push_control::Watch w; using vehicle_push_control::V; unsigned long long t = 1000; auto step = [&](V a, V b, V c, V d) { w.Step(77, a, b, c, d, t += 16); return w.Take(); };
        V v{ 0, 5, 0 }; for (int i = 0; i < 100; ++i) { V n{ 0, v.y + .13f, 0 }; CHECK(step(v, v, n, n).empty(), "ordinary driving told as a push"); v = n; }
        auto p = step({ 0, v.y - 12, 0 }, { 0, v.y - 12, 0 }, { 0, v.y - 12, 0 }, { 0, v.y - 12, 0 }); CHECK(p.size() == 1 && !std::strcmp(p[0].where, "between_steps") && p[0].sinceMs == 16, "a push by the world"); CHECK(step({ 9, 0, 0 }, { 9, 0, 0 }, { 9, 0, 0 }, { 9, 0, 0 }).empty(), "told twice at once");
        t += 1000; CHECK(step({ 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }, { 0, 0, 0 }).empty(), "an old speed counted"); p = step({ 0, 0, 0 }, { 0, 0, 0 }, { 0, 8, 0 }, { 0, 8, 0 }); CHECK(p.size() == 1 && !std::strcmp(p[0].where, "the_games_car_step"), "the game's own"); t += 600;
        w.Step(77, { 0, 8, 0 }, { 0, 8, 0 }, { 0, 8, 0 }, { 0, 8, 0 }, t); p = step({ 0, 8, 0 }, { 0, 8, 0 }, { 0, 8, 0 }, { 0, 1, 0 }); CHECK(p.size() == 1 && !std::strcmp(p[0].where, "ours_after_it"), "ours"); }
    {   vehicle_pilot_adapter::Slots<8> s; s.Take(5, 77); s.ByJob(5, true); CHECK(s.DrivesOn(5, 77) && s.Itself(5) && s.Of(77) == 5, "a traffic car stops with its driver");
        CHECK(!s.DrivesOn(5, 78) && !s.DrivesOn(3, 77) && !s.DrivesOn(3, 0), "another car or an empty slot drives on"); }
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
