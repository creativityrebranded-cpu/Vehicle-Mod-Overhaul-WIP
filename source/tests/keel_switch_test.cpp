// The switch from one pilot to the next, and a joining car's turn (2026-12-26 20:44 run). The car here has weight: it does what its pedals say,
// not what it was told. Runs the game's own rules: bodybinding.h, carspeed.h, railtyres.h, roadbook.h. "before" = the rules as they were.
#include "bodybinding.h"
#include "speed_tracker.h"
#include "railtyres.h"
#include "lane_reservations.h"
#include <cstdio>
#include <vector>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Run { double top = 0, blind = 0, end = 0; };
// Pilot 1 drives; pilot 0 waited in the car and lets go of it at t = 0 (6 s guard). `every`: s between two decisions; `steps`: the physics runs for us.
static Run Switch(bool now, double want, double every, bool steps = true) {
    const std::uintptr_t car = 0x1000; const std::uint32_t body = 0x0300A1C0; std::uintptr_t has[2] = { 0, car }, mine[2] = { car, car };
    bool guard = now ? bodybinding::KeepsClaim(car, 0, has) : true; if (now && bodybinding::LosesClaim(0, 1, mine[0], car, false)) guard = false;
    double x = 0, v = 0, seen = 0, lastX = 0, lastT = 0, next = 0; unsigned long long stepAt = 0; railtyres::State pedal; railtyres::Signed p; speed_tracker::Track track; Run r;
    for (int i = 0; i < 60 * 12; ++i) {
        const double t = i / 60.0; const auto ms = 1000 + (unsigned long long)(t * 1000);
        const bodybinding::Binding b[2] = { { body, guard && t < 6 }, { body, true } };
        const bool mineNow = steps && bodybinding::Owner(body, b) == 1; if (mineNow) { seen = v; stepAt = ms; }
        if (t >= next) {
            next = t + every; double vx = 0, vy = seen; track.Moved(0, x - lastX, t - lastT); const double dt = t - lastT; lastX = x; lastT = t;
            if (now) speed_tracker::Pick(track, speed_tracker::Fresh(stepAt, ms), vx, vy);
            p = railtyres::StepSigned(pedal, want, vy, .2, dt); if (std::fabs(vy - v) > 2) r.blind += every;
        }
        v += (p.pedal * 8.0 - .15 * v) / 60; x += v / 60; r.top = std::max(r.top, std::fabs(v)); r.end = v;   // 8 m/s2 at full pedal, a little drag
    }
    return r;
}

// Joining cars beside a busy lane. Returns how often a turn given was taken back; every car must get in, never two at once.
static void Joins() {
    lane_reservations::ReservationBook book; struct C { unsigned id; bool join; double d, v, waited = 0, in = -1; bool go = false; }; std::vector<C> cars;
    for (int i = 0; i < 3; ++i) cars.push_back({ unsigned(1 + i), true, 8.0 + i * 5, 0 }); for (int i = 0; i < 12; ++i) cars.push_back({ unsigned(10 + i), false, 12.0 + i * 17, 5 });
    int back = 0; double both = 0;
    for (int n = 0; n < 1500; ++n) {
        const double t = n * .1; std::vector<lane_reservations::ReservationRequest> asks;
        for (auto& c : cars) { if (c.d < -10 || c.d > 60) continue; lane_reservations::ReservationRequest a; a.car = c.id; a.place = 1; a.approach = c.join ? 1000 + c.id : 1; a.inside = c.d <= 0; a.distance = std::max(0.0, c.d); a.speed = c.v; a.top = c.join ? 3 : 8; a.through = c.join ? 12 : 10; a.waited = c.join ? c.waited : 0; asks.push_back(a); }
        for (const auto& w : book.Decide(1, t, asks)) for (auto& c : cars) if (c.id == w.car) { if (c.go && !w.go) ++back; c.go = w.go; }
        int side = 0, lane = 0;
        for (auto& c : cars) { if (c.d < -10) { if (c.in < 0) c.in = t; continue; }
            double cap = c.join ? 3 : 5; if (c.d > 0 && !c.go && c.d <= 60) cap = std::min(cap, std::sqrt(2 * 3 * std::max(0.0, c.d - 1.0)));
            for (const auto& o : cars) if (!c.join && !o.join && o.d < c.d && c.d - o.d < 8) cap = std::min(cap, o.v);
            c.v += std::clamp(cap - c.v, -.5, .25); c.v = std::max(0.0, c.v); c.d -= c.v * .1; c.waited += c.join ? .1 : 0; if (c.d <= -1 && c.d > -8) (c.join ? side : lane)++; }
        if (side > 1 || (side && lane)) both += .1;
    }
    double last = 0; for (const auto& c : cars) { CHECK(c.in > 0, "car %u never got in", c.id); if (c.join) last = std::max(last, c.in); }
    std::printf("joins: turns taken back %d, two at once %.1f s, last joiner in after %.1f s\n", back, both, last); CHECK(back <= 2, "%d", back); CHECK(both == 0, "%.1f", both); CHECK(last < 40, "%.1f", last);
}

int main() {
    for (double every : { .05, .25 }) for (double want : { 3.0, 5.0, -3.0 }) {
        const auto a = Switch(false, want, every), b = Switch(true, want, every);
        std::printf("told %4.1f m/s, decided every %.2f s: before top %.1f m/s, blind %.1f s | now top %.1f, blind %.1f s, at the end %.1f\n", want, every, a.top, a.blind, b.top, b.blind, b.end);
        CHECK(a.top > 12, "the old rules do not show the runaway: %.1f", a.top); CHECK(b.top < std::fabs(want) + 1.5, "%.1f", b.top); CHECK(b.blind < .5, "%.1f", b.blind); CHECK(std::fabs(b.end - want) < .8, "%.1f", b.end);
    }
    for (double every : { .05, .25 }) { const auto c = Switch(true, 5, every, false); std::printf("no step at all, decided every %.2f s: top %.1f m/s\n", every, c.top); CHECK(c.top < 7.5, "%.1f", c.top); }
    {   // A turn given is kept; a car that has it and stands gives it up.
        lane_reservations::ReservationBook b; auto ask = [](unsigned id, double d, double v, double w) { lane_reservations::ReservationRequest a; a.car = id; a.place = 1; a.approach = id; a.distance = d; a.speed = v; a.waited = w; a.top = 5; return a; };
        auto go = [](const std::vector<lane_reservations::Answer>& r, unsigned id) { for (const auto& a : r) if (a.car == id) return a.go; return false; };
        CHECK(go(b.Decide(1, 0, { ask(1, 20, 4, 0) }), 1), "first"); bool kept = true; for (int i = 1; i < 30; ++i) kept &= go(b.Decide(1, i * .1, { ask(1, 20 - i * .4, 4, 0), ask(2, 14, 0, 20 + i * .1) }), 1); CHECK(kept, "taken back by one that waited longer");
        lane_reservations::ReservationBook s; s.Decide(1, 0, { ask(1, 10, 0, 0) }); bool other = false; for (int i = 1; i < 120; ++i) other |= go(s.Decide(1, i * .1, { ask(1, 10, 0, 0), ask(2, 12, 0, 0) }), 2); CHECK(other, "one that stands with the turn holds everybody");
    }
    Joins();
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
