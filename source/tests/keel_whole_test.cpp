// ONECAR.md, all parts together: 24 cars on one ring road, from the moment they are placed until they have driven past you. The game's own rules:
// carpilot.h (one slot), planowner.h + handoffledger.h + spawnflow.h (who sits there), roadbook.h (joins, a crossing, spots), drivedesk.h (the driving).
// Far cars are carried exactly; near ones have weight, a real turning circle and other cars in their way.
#include "vehicle_pilot_adapter.h"
#include "road_following.h"
#include "driving_controller.h"
#include "near_far_handoff.h"
#include "planowner.h"
#include "lane_reservations.h"
#include "traffic/spawnflow.h"
#include <cstdio>
#include <cstring>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
constexpr double kPi = 3.14159265358979, kR = 160, kLong = 2 * kPi * kR;   // the ring; you stand at angle 0 and it is loaded round you
struct P { double x, y, z; };
static P At(double s) { const double a = s / kR; return { kR * std::sin(a), kR * std::cos(a), 0 }; }
static double On(double x, double y) { double a = std::atan2(x, y); if (a < 0) a += 2 * kPi; return a * kR; }
static double Ahead(double from, double to) { double d = std::fmod(to - from, kLong); return d < 0 ? d + kLong : d; }
struct Car {
    road_following::Trip mine, drivers; int noRoad = 0; unsigned id = 0; double x = 0, y = 0, h = 0, v = 0, yaw = 0; bool near = false, joining = false, driver = false, was = false; double joinSince = 0, still = 0, worstStill = 0, lapped = 0, lastS = 0, emptySeat = 0, jump = 0, off = 0; int slot = 0, restarts = 0;
    driving_controller::VehicleController desk; steering_command::Command c; double driverAt = -1; std::vector<path_planner::Box> boxes;
};
static int StepCar(void* u, double, double, double, FvoTripGoal* g) { (void)u; *g = {}; return 0; }
static int LaneOf(void* u, FvoLaneGuidanceV1* out) { const auto& c = *static_cast<Car*>(u); const double s = On(c.x, c.y); FvoLaneGuidanceV1 l; l.identity = 1; l.travel = 1; l.speed = 8; for (int k = 0; k < 40; ++k) { const auto p = At(s - 6 + k * 3.0); l.points[l.count++] = { p.x, p.y, 0 }; } *out = l; return 1; }
int main() {
    routeguidance::provider = &LaneOf;
    static planowner::Table owners; vehicle_pilot_adapter::Slots<64> slots; lane_reservations::ReservationBook book; std::vector<Car> cars; double hits = 0; int bothInside = 0; double lastBoth = -9; const double crossAt = 60, crossHalf = 7;
    for (int i = 0; i < 24; ++i) {   // placed: 20 on the road, 4 beside it that must join. Every spot is kept in the book first.
        Car c; c.id = 0x100 + i; c.joining = i >= 20; const double s = c.joining ? ((i - 20) * 5 + 1.5) * kLong / 20 : i * kLong / 20; const auto p = At(s); const double a = s / kR, out = c.joining ? 7 : 0;
        CHECK(book.SpotFree(i, { p.x, p.y, 0 }, 4, 0), "spot %d", i); book.Keep(i, { p.x, p.y, 0 }, 4, 0); c.x = p.x + out * std::sin(a); c.y = p.y + out * std::cos(a); c.h = a + kPi / 2; c.lastS = s;
        for (int k = 63; k >= 1 && !c.slot; --k) if (slots.FreeFor(k, c.id) && !slots.Car(k)) c.slot = k; slots.Take(c.slot, c.id);
        owners.Claim(c.id, planowner::Owner::Traffic, trafficrank::Rank::Parked, c.slot, 0, "t"); owners.Traffic(c.id, 0, i, 1, planowner::Life::Driving, "t"); cars.push_back(c); }
    for (int i = 0; i < 24; ++i) book.GiveBack(i);
    struct Mine { double d = -40; bool inside = false; }; Mine across; double acrossWait = 0; int acrossDone = 0;   // cars of another road over the crossing
    std::vector<std::pair<int, std::pair<Car*, driving_controller::Job>>> jobs; const double dt = .05; double t = 0;
    for (; t < 150; t += dt) {
        // Who may enter: the crossing and the joins, one book.
        std::map<unsigned, double> stop;
        { std::vector<lane_reservations::ReservationRequest> asks; for (auto& c : cars) { if (c.joining) continue; const double s = On(c.x, c.y), d = Ahead(s, crossAt - crossHalf); lane_reservations::ReservationRequest a; a.car = c.id; a.place = 1; a.approach = 1; a.speed = c.v; a.through = 2 * crossHalf + 5; a.inside = Ahead(crossAt - crossHalf, s) < 2 * crossHalf + 2.3; if (!a.inside && d > 60) continue; a.distance = a.inside ? 0 : d; a.waited = c.v < .3 && d < 30 ? c.still : 0; asks.push_back(a); }
          lane_reservations::ReservationRequest o; o.car = 9999; o.place = 1; o.approach = 2; o.speed = 6; o.through = 19; o.distance = std::max(0.0, -across.d); o.inside = across.d > 0; o.waited = acrossWait; if (across.d > -60) asks.push_back(o);
          int ring = 0; for (const auto& a : asks) if (a.inside && a.car != 9999) ++ring; if (ring && across.d > 0) { ++bothInside; if (t - lastBoth > 1) { std::printf("both inside at %.1f: across %.1f, ring", t, across.d); for (const auto& a : asks) if (a.inside && a.car != 9999) std::printf(" %X at %.1f v %.1f", a.car, Ahead(crossAt - crossHalf, On(cars[a.car - 0x100].x, cars[a.car - 0x100].y)), a.speed); std::printf("\n"); } lastBoth = t; }
          for (const auto& w : book.Decide(1, t, asks)) { if (w.car == 9999) { if (w.go || across.d < -3) { across.d += 6 * dt; } else acrossWait += dt; if (across.d > 19) { across.d = -90; acrossWait = 0; ++acrossDone; } } else if (!w.go) for (const auto& a : asks) if (a.car == w.car) stop[w.car] = a.distance; }
          if (across.d <= -60) across.d += 6 * dt; }
        for (auto& c : cars) { book.Follows(c.id, c.c.wait == steering_command::Wait::Car ? c.c.leader : 0, t); if (!c.joining) continue;
            const double s = On(c.x, c.y); const auto n = At(s); const auto j = book.Join(c.id, "ring", 0, { n.x, n.y, 0 }, t); std::vector<lane_reservations::ReservationRequest> asks; lane_reservations::ReservationRequest me; me.car = c.id; me.place = j.place; me.approach = (1ull << 63) | c.id; me.distance = std::hypot(j.at.x - c.x, j.at.y - c.y); me.speed = c.v; me.top = 3; me.waited = t - j.since; asks.push_back(me);
            const double js = On(j.at.x, j.at.y); for (auto& o : cars) if (&o != &c && !o.joining) { lane_reservations::ReservationRequest a; a.car = o.id; a.place = j.place; a.approach = 1; a.speed = o.v; a.through = 10; const double os = On(o.x, o.y); a.inside = Ahead(js - 8, os) < 16; if (!a.inside && o.v < .5) continue; a.distance = a.inside ? 0 : Ahead(os, js); if (a.distance > lane_reservations::rules::reach) continue; asks.push_back(a); }
            bool go = false; for (const auto& w : book.Decide(j.place, t, asks)) if (w.car == c.id) go = w.go; if (go || me.distance > lane_reservations::rules::holdAt) stop.erase(c.id); else stop[c.id] = 0;
            if (std::fabs(std::hypot(c.x, c.y) - kR) < .8) { c.joining = false; book.Joined(c.id); } }
        std::uint32_t road[64]; const int listed = owners.TrafficCars(road, 64);
        for (std::size_t i = 0; i < cars.size(); ++i) { auto& c = cars[i]; const double dist = std::hypot(c.x, c.y - kR); const double s = On(c.x, c.y);
            const bool was = c.near; c.near = c.near ? dist < 160 : dist < 145; const bool blind = c.near && !was;   // it becomes near: this update it has not looked yet
            // The seat: the real driver is asked for once the ground is loaded, then takes a moment; the car keeps its slot and its flight.
            if (!c.driver && c.driverAt < 0 && spawnflow::AskForDriver(dist, 250, dist < 200)) c.driverAt = t + 1.5; if (!c.driver && c.driverAt >= 0 && t >= c.driverAt) { c.driver = true; int sit = 0; for (int k = 1; k < 64; ++k) if (slots.FreeFor(k, c.id)) sit = k; if (sit != c.slot) ++c.restarts; slots.ByJob(sit, true); }
            if (c.driver && dist > 280) { c.driver = false; c.driverAt = -1; if (!slots.DrivesOn(c.slot, c.id)) ++c.restarts; if (slots.Of(c.id) != c.slot) ++c.restarts; }
            const bool list = std::find(road, road + listed, c.id) != road + listed; if (!c.driver && !(list && near_far_handoff::StandInShows(false, false, false))) c.emptySeat += dt;
            // Its road, the cars near it, and one driving for both far and near.
            c.boxes.clear(); for (auto& o : cars) if (&o != &c && std::hypot(o.x - c.x, o.y - c.y) < 45) { path_planner::Box b; b.x = o.x; b.y = o.y; b.heading = o.h; b.halfWidth = 1.25; b.halfLength = 2.3; b.top = 2; b.owner = o.id; b.moving = o.v > .3; b.vx = o.v * std::sin(o.h); b.vy = o.v * std::cos(o.h); b.waits = !b.moving; b.queued = !b.moving && driving_controller::Queues(o.id, [&](std::uint32_t q) -> const steering_command::Command* { for (auto& e : cars) if (e.id == q) return &e.c; return nullptr; }); b.what = "vehicle"; c.boxes.push_back(b); }
            P pts[40]; for (int k = 0; k < 40; ++k) pts[k] = At(s - 6 + k * 3.0); if (c.joining) { const P me{ c.x, c.y, 0 }; for (int k = 0; k < 40; ++k) { pts[k] = At(s - 6 + k * 3.0); const double along = -6 + k * 3.0, w = std::clamp(1 - along / 18, 0.0, 1.0), out = std::hypot(me.x, me.y) - kR, a = (s + along) / kR; pts[k].x += w * out * std::sin(a); pts[k].y += w * out * std::cos(a); } }
            const auto line = path_planner::FromLane(pts, 40, 1.8, false);
            // Its road: from its own trip, asked by its driver or by its own pilot. No road, no driving.
            const std::uint64_t ms = std::uint64_t(t * 1000) + 1; const FvoTripClaim trip{ &StepCar, &c, "" }; (c.driver ? c.drivers : c.mine).Update(c.id, &trip, ms, !c.near, c.x, c.y, 0, [&](void* u, const FvoTripGoal&) { routeguidance::Capture(c.slot, u, ms); });
            const bool hasRoad = routeguidance::Get(c.slot, ms) != nullptr; c.noRoad += !hasRoad;
            driving_controller::PlanRequest a; a.now = t + 1; a.car = c.id; a.order.kind = driving_orders::Kind::FollowRoute; a.order.route = 1; a.order.speed = c.joining ? 3 : 8; a.order.travel = driving_orders::Travel::Wheels; if (c.joining && stop.count(c.id)) a.order.hold = "waits_its_turn";
            a.body = { c.x, c.y, 0, c.h, c.v, {} }; a.can = c.near ? steering_command::Can::Tyres() : steering_command::Can::Far(); a.physical = c.near; a.road = blind || !hasRoad ? nullptr : &line; a.boxes = &c.boxes; a.roomLeft = a.roomRight = 4; if (!c.joining && stop.count(c.id)) { a.stopAt = stop[c.id]; a.stopFor = "its_turn"; }
            for (auto& j : jobs) if (j.second.first == &c && --j.first <= 0) driving_controller::Work(j.second.second); std::erase_if(jobs, [&](const auto& j) { return j.second.first == &c && j.first <= 0; });
            const double before = c.v; c.c = c.desk.Update(a, [&](driving_controller::Job&& j) { jobs.push_back({ 4, { &c, std::move(j) } }); return true; });
            const double want = c.c.reverse ? -c.c.speed : c.c.speed; for (int k = 0; k < 3; ++k) { const double d = dt / 3; c.v += std::clamp(want - c.v, -6 * d, 4 * d); if (c.near) { const double r = std::clamp(steering_command::YawRate(c.c, c.v, c.yaw, a.can), -std::fabs(c.v) * .22, std::fabs(c.v) * .22); c.yaw += std::clamp(r - c.yaw, -8 * d, 8 * d); } else c.yaw = c.c.curvature * c.v; c.h += c.yaw * d; c.x += std::sin(c.h) * c.v * d; c.y += std::cos(c.h) * c.v * d; }
            if (blind) c.jump = std::max(c.jump, before - c.v); if (!c.joining) c.off = std::max(c.off, std::fabs(std::hypot(c.x, c.y) - kR));
            if (std::fabs(c.v) < .3) { c.still += dt; c.worstStill = std::max(c.worstStill, c.still); } else c.still = 0; const double moved = Ahead(c.lastS, On(c.x, c.y)); if (moved < kLong / 2) c.lapped += moved; else c.lapped -= kLong - moved; c.lastS = On(c.x, c.y); }
        for (std::size_t i = 0; i < cars.size(); ++i) for (std::size_t j = i + 1; j < cars.size(); ++j) if (std::hypot(cars[i].x - cars[j].x, cars[i].y - cars[j].y) < 2.4) hits += dt;
    }
    int laps = 0, restarts = 0, joined = 0, made = 0; int noRoad = 0; double still = 0, empty = 0, jump = 0, off = 0, least = 1e9; for (auto& c : cars) { laps += c.lapped > kLong; restarts += c.restarts; joined += !c.joining; made += c.desk.lines; noRoad += c.noRoad; still = std::max(still, c.worstStill); empty += c.emptySeat; jump = std::max(jump, c.jump); off = std::max(off, c.off); least = std::min(least, c.lapped); }
    std::printf("24 cars, %.0f s: least way %.0f m, joined %d of 24, longest stand %.1f s, touching %.1f s, off the middle %.2f m, speed lost at the switch %.2f m/s, seat empty %.1f s, pilots changed %d, own lines %d, crossing cars through %d, both roads inside %d\n", t, least, joined, still, hits, off, jump, empty, restarts, made, acrossDone, bothInside);
    std::printf("updates without a road: %d\n", noRoad); CHECK(noRoad == 0, "%d", noRoad); CHECK(joined == 24, "%d", joined); CHECK(least > 500, "a car got only %.0f m", least); CHECK(still < 20, "stood %.1f s", still); CHECK(hits == 0, "touching %.1f s", hits); CHECK(off < 1.2, "%.2f m off", off); CHECK(jump < .5, "%.2f", jump); CHECK(empty == 0, "%.1f", empty); CHECK(restarts == 0, "%d", restarts); CHECK(acrossDone >= 4, "%d", acrossDone); CHECK(bothInside == 0, "%d", bothInside);
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
