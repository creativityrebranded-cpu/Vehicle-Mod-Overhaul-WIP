// The driving architecture, whole: order, line maker, turns book, driver and check feedback drive a simulated car through the real code.
#include "driving_controller.h"
#include "lane_reservations.h"
#include "long_route_planner.h"
#include <chrono>
#include <cstdio>
#include <cstring>
using namespace path_planner; using Ask = driving_controller::PlanRequest;
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAIL %d: %s  ", __LINE__, #c); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
struct P { double x, y, z; };
struct Sim {
    double x = 0, y = 0, h = 0, v = 0, yaw = 0, t = 0, z = 0; bool air = false; driving_controller::VehicleController car; std::vector<Box> boxes, hidden; std::vector<P> road; double half = 1.6, roomL = 4, roomR = 4;
    driving_orders::Order order; double hit = 1e9, travelled = 0, stillBad = 0, worst = 0, planUs = 0, makeMs = 0; int plans = 0, shifts = 0, dir = 1; bool roomy = true; const char* why = ""; double stopAt = -1; double movedX = 0, movedY = 0, movedAt = 0, turnReal = 1; int delay = 3, hitDir = 0; std::vector<std::pair<int, driving_controller::Job>> jobs; steering_command::Command c;
    double Touch(const std::vector<Box>& bs) const { double least = 1e9; for (const auto& b : bs) for (int i = -8; i <= 8; ++i) for (int s = -2; s <= 2; ++s) { const double u = s * .5 * 1.25, l = i / 8.0 * 2.3, px = x + std::sin(h) * l + std::cos(h) * u, py = y + std::cos(h) * l - std::sin(h) * u, dx = px - b.x, dy = py - b.y;
            const double a = std::fabs(dx * std::cos(b.heading) - dy * std::sin(b.heading)) - b.halfWidth, e = std::fabs(dx * std::sin(b.heading) + dy * std::cos(b.heading)) - b.halfLength; if (z > b.top) continue; least = std::min(least, a > 0 || e > 0 ? std::hypot(std::max(a, 0.0), std::max(e, 0.0)) : std::max(a, e)); } return least; }
    void Tick() {  // 0.1 s: a decision, then six 60 Hz steps
        Line lane; if (!road.empty()) { int near = 0; double best = 1e9; for (int i = 0; i < int(road.size()); ++i) if (const double d = std::hypot(road[i].x - x, road[i].y - y); d < best) { best = d; near = i; }
            const int from = std::max(0, near - 3), n = std::min(64, int(road.size()) - from); lane = FromLane(road.data() + from, n, half, order.travel == driving_orders::Travel::Air); }
        driving_controller::PlanRequest a; a.now = t; a.car = 7; a.order = order; a.body = { x, y, z, h, v, {} }; a.can = steering_command::Can::Tyres(); a.air = steering_command::Can::Hover(); a.onWheels = !air; a.road = road.empty() ? nullptr : &lane; a.ground = 0; a.roomLeft = roomL; a.roomRight = roomR; a.boxes = &boxes; a.stopAt = stopAt; a.yawRate = yaw;
        a.floor = [](double, double, double& f) { f = 0; return true; };
        if (std::hypot(x - movedX, y - movedY) > .5 || c.speed < .5) { movedX = x; movedY = y; movedAt = t; } a.stuck = t - movedAt > 3;
        for (auto& j : jobs) if (--j.first <= 0) { const auto q = std::chrono::steady_clock::now(); driving_controller::Work(j.second); makeMs = std::max(makeMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - q).count()); } std::erase_if(jobs, [](auto& j) { return j.first <= 0; });
        const auto q = std::chrono::steady_clock::now(); c = car.Update(a, [&](driving_controller::Job&& j) { jobs.push_back({ delay, std::move(j) }); return true; }); planUs += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - q).count(); ++plans;
        air = c.air; const auto can = air ? a.air : a.can; why = c.why; if (c.speed > 0) { const int d = c.reverse ? -1 : 1; if (d != dir) ++shifts; dir = d; }
        for (int i = 0; i < 6; ++i) { const double dt = 1 / 60.0, want = c.reverse ? -c.speed : c.speed; v += std::clamp(want - v, -5 * dt, 5 * dt); double r;
            if (air) { r = std::clamp(3 * Wrap(c.bearing - h), -1.6, 1.6); z += std::clamp(c.z - z, -3 * dt, 5 * dt); } else { r = steering_command::YawRate(c, v, yaw, can); r = std::clamp(r, -std::fabs(v) * .22 * turnReal, std::fabs(v) * .22 * turnReal); z = std::max(0.0, z - 3 * dt); }
            yaw += std::clamp(r - yaw, -8 * dt, 8 * dt); h = Wrap(h + yaw * dt); const double ox = x, oy = y, was = hidden.empty() ? 1 : Touch(hidden); x += std::sin(h) * v * dt; y += std::cos(h) * v * dt; if (const double now_ = hidden.empty() ? 1 : Touch(hidden); now_ < 0 && now_ < was - 1e-6) { h = Wrap(h - yaw * dt); if (const double flat = Touch(hidden); flat < 0 && flat < was - 1e-6 && (!hitDir || (v > 0) == (hitDir > 0))) { hitDir = v > 0 ? 1 : -1; x = ox; y = oy; v = 0; } } else if (now_ > .1) hitDir = 0; travelled += std::fabs(v) * dt; }
        for (auto& b : boxes) if (b.moving) { b.x += b.vx * .1; b.y += b.vy * .1; }
        t += .1; if (!boxes.empty()) { std::vector<Box> still; for (const auto& b : boxes) still.push_back(b); hit = std::min(hit, Touch(still)); }
        if (c.speed < .1 && (!c.why || !*c.why)) stillBad += .1;
    }
    double Off() const { double best = 1e9; for (std::size_t i = 0; i + 1 < road.size(); ++i) { const double dx = road[i + 1].x - road[i].x, dy = road[i + 1].y - road[i].y, u = std::clamp(((x - road[i].x) * dx + (y - road[i].y) * dy) / (dx * dx + dy * dy), 0.0, 1.0); best = std::min(best, std::hypot(x - road[i].x - u * dx, y - road[i].y - u * dy)); } return best; }
    double Turned() const { int n = 0; double best = 1e9; for (int i = 0; i + 1 < int(road.size()); ++i) if (const double d = std::hypot(road[i].x - x, road[i].y - y); d < best) { best = d; n = i; } return std::fabs(Wrap(h - std::atan2(road[n + 1].x - road[n].x, road[n + 1].y - road[n].y))); }
};
static Sim Straight() { Sim s; for (int i = -10; i < 200; ++i) s.road.push_back({ 0, i * 2.0, 0 }); s.order.kind = driving_orders::Kind::FollowRoute; s.order.route = 1; s.order.speed = 10; s.order.travel = driving_orders::Travel::Wheels; return s; }
static Box Wall(double x, double y, double hw, double hl, double top = 2) { static int n = 0; Box b; b.x = x; b.y = y; b.halfWidth = hw; b.halfLength = hl; b.top = top; b.index = n++; return b; }
static void Run(Sim& s, double seconds, const char* name, bool talk = false) { const double end = s.t + seconds; while (s.t < end) { s.Tick(); if (talk && s.car.told.line) std::printf("   >> %4.1f line: %s -> %s visits %d legs %d len %.1f\n", s.t, s.car.told.why, s.car.told.result, s.car.told.visits, int(s.car.own.legs.size()), s.car.own.Length()); if (talk && int(s.t * 10) % 10 == 0) std::printf("   %4.1f %6.1f %6.1f h %5.0f v %5.1f ask %4.1f%s %s own=%d left=%.1f want=%s told=%s\n", s.t, s.x, s.y, s.h * 57.3, s.v, s.c.speed, s.c.reverse ? "R" : "", s.why, s.car.onOwn, s.c.left, s.car.wantWhy ? s.car.wantWhy : "-", s.car.told.result); }
    std::printf("%-34s y %6.1f off %5.2f turned %4.0f v %4.1f lines %d shifts %d room %5.2f plan %.0f us make %.0f ms (%s)\n", name, s.y, s.road.empty() ? 0.0 : s.Off(), s.road.empty() ? 0.0 : s.Turned() * 57.3, s.v, s.car.lines, s.shifts, s.hit, s.planUs / s.plans, s.makeMs, s.why); }

int main(int argc, char** argv) {
    const bool talk = argc > 1; auto on = [&](const char* n) { return talk && std::strstr(n, argv[1]) != nullptr; };
    { auto s = Straight(); s.x = 1.2; Run(s, 15, "road", on("road")); CHECK(s.y > 110 && s.Off() < .3, "y %.1f off %.2f", s.y, s.Off()); CHECK(s.car.lines == 0, "%d", s.car.lines); }
    for (double turned : { 60., 90., 135., 180., -120. }) { auto s = Straight(); s.h = turned / 57.2958; s.roomL = s.roomR = 5; char n[40]; std::snprintf(n, 40, "starts turned %.0f", turned); Run(s, 25, n, on("turned") && turned == atof(argc > 2 ? argv[2] : "180")); CHECK(s.y > 60 && s.Off() < .5 && s.Turned() < .2, "%s", n); }
    { auto s = Straight(); s.x = 9; s.h = .3; Run(s, 25, "off the road", on("off")); CHECK(s.y > 60 && s.Off() < .5, "off %.2f", s.Off()); }
    { auto s = Straight(); s.boxes = { Wall(1.6, 40, .8, 2) }; s.half = 2.4; Run(s, 15, "solid at the side", on("side")); CHECK(s.y > 90 && s.hit > .05, "y %.1f hit %.2f", s.y, s.hit); CHECK(s.car.lines == 0, "%d", s.car.lines); }
    { auto s = Straight(); s.boxes = { Wall(0, 40, 1.6, 1) }; s.half = 1.2; s.roomL = s.roomR = 5; Run(s, 35, "lane shut, road wide", on("shut")); CHECK(s.y > 60 && s.hit > 0 && s.Off() < .5, "y %.1f hit %.2f", s.y, s.hit); }
    { auto s = Straight(); s.boxes = { Wall(0, 40, 12, 1) }; Run(s, 20, "road fully shut", on("fully")); CHECK(s.y < 38 && s.hit > .3 && s.v < .3, "y %.1f hit %.2f", s.y, s.hit); CHECK(s.why && *s.why, "no reason"); }
    { auto s = Straight(); Box b = Wall(0, 25, .9, 2.3); b.owner = 9; b.moving = true; b.vy = 4; s.boxes = { b }; Run(s, 20, "behind a slow car", on("slow")); CHECK(s.hit > 1 && s.v > 2.5 && s.v < 5.5, "gap %.1f v %.1f", s.hit, s.v); CHECK(!std::strcmp(s.why, "follows_the_car_ahead"), "%s", s.why); }
    { auto s = Straight(); Box b = Wall(0, 40, .9, 2.3); b.owner = 9; b.waits = true; s.boxes = { b }; s.roomL = s.roomR = 2; Run(s, 15, "behind a waiting car, narrow", on("waiting")); CHECK(s.hit > 1 && s.y < 36 && s.v < .3, "y %.1f", s.y); CHECK(s.car.lines == 0, "went round"); }
    { auto s = Straight(); s.hidden = { Wall(0, 20, 1.4, .5) }; s.roomL = s.roomR = 5; Run(s, 45, "unseen solid (the check)", on("unseen")); CHECK(s.y > 40 && s.Off() < .6, "y %.1f", s.y); CHECK(s.car.lines >= 1, "no line"); }
    { auto s = Straight(); s.turnReal = .7; s.h = 3.14159; s.roomL = s.roomR = 5; Run(s, 45, "turns worse than it says", on("worse")); CHECK(s.y > 40 && s.Off() < .6, "y %.1f", s.y); CHECK(s.car.turnShare < 1, "%f", s.car.turnShare); }
    { auto s = Straight(); s.stopAt = 20; Sim q = s; for (int i = 0; i < 80; ++i) { q.stopAt = std::max(0.0, 20 - q.y); q.Tick(); } CHECK(q.v < .2 && q.y > 15 && q.y < 20.1, "stop line y %.1f", q.y); CHECK(!std::strcmp(q.why, "stop_line"), "%s", q.why); q.order.hold = "junction_right_of_way"; q.Tick(); CHECK(!std::strcmp(q.why, "junction_right_of_way"), "%s", q.why); }
    { Sim s; s.order.kind = driving_orders::Kind::FollowRoute; s.order.route = 2; s.order.speed = 10; s.order.travel = driving_orders::Travel::Wheels; s.half = 1.2; for (int i = 0; i < 20; ++i) s.road.push_back({ 0, i * 2.0, 0 }); for (int i = 1; i <= 20; ++i) { const double a = i / 20.0 * kPi; s.road.push_back({ 7 - 7 * std::cos(a), 38 + 7 * std::sin(a), 0 }); } for (int i = 1; i < 40; ++i) s.road.push_back({ 14, 38 - i * 2.0, 0 });
        double worst = 0; for (int i = 0; i < 180 && !(s.x > 10 && s.y < 10); ++i) { s.Tick(); worst = std::max(worst, s.Off()); } Run(s, .1, "hairpin 7 m"); CHECK(worst < .7 && s.x > 13 && s.y < 20, "worst %.2f x %.1f y %.1f", worst, s.x, s.y); }
    { Sim s; s.order.kind = driving_orders::Kind::GoTo; s.order.x = 12; s.order.y = 60; s.order.radius = 3; s.order.speed = 8; s.order.travel = driving_orders::Travel::Wheels; s.boxes = { Wall(0, 15, 6, .5), Wall(6, 30, .5, 8) }; Run(s, 40, "to a goal, open ground", on("goal")); CHECK(std::hypot(s.x - 12, s.y - 60) < 3.6 && s.hit > 0, "%.1f %.1f hit %.2f", s.x, s.y, s.hit); CHECK(s.c.done, "not done"); }
    { Sim s; s.h = 3.14159; s.order.kind = driving_orders::Kind::GoTo; s.order.y = 25; s.order.radius = 3; s.order.travel = driving_orders::Travel::Wheels; s.boxes = { Wall(-3.2, 0, .3, 14), Wall(3.2, 0, .3, 14), Wall(0, -9, 3, .3) }; Run(s, 45, "alley, facing the wrong way", on("alley")); CHECK(s.c.done && s.hit > -.05, "%.1f %.1f hit %.2f", s.x, s.y, s.hit); }
    { Sim s; s.order.kind = driving_orders::Kind::GoTo; s.order.y = 30; s.order.radius = 3; s.order.travel = driving_orders::Travel::Either; s.boxes = { Wall(0, 0 + 8, 12, .5), Wall(0, -8, 12, .5), Wall(-9, 0, .5, 9), Wall(9, 0, .5, 9) }; Run(s, 40, "walled in: takes the air", on("walled")); CHECK(s.c.done && s.hit > 0, "%.1f %.1f hit %.2f", s.x, s.y, s.hit); }
    { Sim s; s.order.kind = driving_orders::Kind::Follow; s.order.radius = 6; s.order.speed = 12; s.order.travel = driving_orders::Travel::Wheels; s.order.vy = 5; s.order.y = 20; for (int i = 0; i < 300; ++i) { s.order.y += .5; s.Tick(); } Run(s, .1, "follows a moving target"); CHECK(std::hypot(s.order.x - s.x, s.order.y - s.y) < 16, "gap %.1f", s.order.y - s.y); }
    { auto s = Straight(); s.order.travel = driving_orders::Travel::Air; for (auto& p : s.road) p.z = 6; s.z = 6; s.air = true; s.boxes = { Wall(0, 60, 14, 1, 10) }; Run(s, 25, "flies its lane over a wall", on("flies")); CHECK(s.y > 90 && s.hit > 0 && s.Off() < 1, "y %.1f hit %.2f", s.y, s.hit); }
    { using namespace lane_reservations; ReservationBook b; struct C { unsigned id; std::uint64_t from; double d, v = 6, waited = 0; double done = -1; }; std::vector<C> cars = { { 1, 1, 20 }, { 2, 2, 22 }, { 3, 1, 28 }, { 4, 1, 36 }, { 5, 3, 24 }, { 6, 1, 44 }, { 7, 1, 52 } }; double both = 0;
        for (double t = 0; t < 60; t += .1) { std::vector<lane_reservations::ReservationRequest> asks; for (auto& c : cars) { lane_reservations::ReservationRequest a; a.car = c.id; a.place = 1; a.approach = c.from; a.distance = std::max(0.0, c.d); a.speed = c.v; a.waited = c.waited; a.inside = c.d <= 0 && c.d > -12; a.gone = c.d <= -12; asks.push_back(a); } const auto ans = b.Decide(1, t, asks);
            for (auto& c : cars) { double cap = 8; for (const auto& a : ans) if (a.car == c.id && !a.go) { cap = std::min(cap, Pace(c.d, t, a.at)); cap = std::min(cap, std::sqrt(2 * 3.5 * std::max(0.0, c.d - .5))); } for (const auto& o : cars) if (o.from == c.from && o.d < c.d && c.d - o.d < 9) cap = std::min(cap, o.v); c.v += std::clamp(cap - c.v, -.6, .4); c.v = std::max(0.0, c.v); c.d -= c.v * .1; if (c.v < 4 && c.d > 0) c.waited += .1; if (c.d < -12 && c.done < 0) c.done = t; }
            for (const auto& c : cars) for (const auto& o : cars) if (c.id < o.id && c.from != o.from && c.d < 0 && c.d > -12 && o.d < 0 && o.d > -12) both += .1; }
        double last = 0; for (const auto& c : cars) { CHECK(c.done > 0, "car %u never went", c.id); last = std::max(last, c.done); std::printf("  book: car %u from %llu clear at %.1f waited %.1f\n", c.id, (unsigned long long)c.from, c.done, c.waited); } CHECK(both == 0, "two at once %.1f s", both); CHECK(cars[1].done < cars[6].done, "a side road waited for the whole queue"); CHECK(last < 35, "%.1f", last); }
    for (int broken = 0; broken < 2; ++broken) {  // A queue of four on a wide road: at a stop line for 40 s nobody passes; behind a car that has no reason to stand, they go round it.
        std::vector<Sim> cars; for (int i = 0; i < 4; ++i) { auto s = Straight(); for (int k = 200; k < 500; ++k) s.road.push_back({ 0, k * 2.0, 0 }); s.roomL = s.roomR = 5; s.y = 60 - 8.0 * i; cars.push_back(s); } double off = 0;
        for (int n = 0; n < 900; ++n) { std::vector<Box> bodies; for (int i = 0; i < 4; ++i) { Box b = Wall(cars[i].x, cars[i].y, 1.25, 2.3, 1.8); b.room = centrewell::margin::kVehicle; b.heading = cars[i].h; b.owner = i + 1; b.vx = std::sin(cars[i].h) * cars[i].v; b.vy = std::cos(cars[i].h) * cars[i].v; b.moving = cars[i].v > .3; b.waits = !b.moving; b.queued = driving_controller::Queues(i + 1, [&](std::uint32_t q) { return &cars[q - 1].c; }); bodies.push_back(b); }
            for (int i = 0; i < 4; ++i) { auto& s = cars[i]; s.boxes.clear(); for (int k = 0; k < 4; ++k) if (k != i) s.boxes.push_back(bodies[k]); if (i == 0) { s.order.hold = broken ? "no_driver_in_the_seat" : nullptr; s.stopAt = !broken && n < 400 ? std::max(0.0, 70 - s.y) : -1; } s.Tick(); if (n < 400) off = std::max(off, s.Off()); } }
        int gone = 0; double hit = 1e9; for (int i = broken; i < 4; ++i) { gone += cars[i].y > 90; hit = std::min(hit, cars[i].hit); } std::printf("%-34s went on %d, least room %.2f, off while waiting %.2f\n", broken ? "queue behind a dead car" : "queue at a stop line", gone, hit, off);
        CHECK(gone == 4 - broken, "%d", gone); CHECK(hit > 0, "%.2f", hit); if (!broken) CHECK(off < .2, "%.2f", off); }
    {   // The parts together: 14 cars on two crossing roads, one of them starts turned round, a solid narrows one road. Turns book -> order -> line -> driver -> check.
        std::vector<Sim> cars; std::vector<int> road; std::vector<double> waited(14, 0), since(14, 0); lane_reservations::ReservationBook book;
        for (int i = 0; i < 14; ++i) { auto s = Straight(); road.push_back(i % 2); s.road.clear(); s.roomL = s.roomR = 5; s.car = {};
            for (int k = -40; k < 600; ++k) if (i % 2) s.road.push_back({ k * 2.0, 60, 0 }); else s.road.push_back({ 0, k * 2.0, 0 });
            const double at = -9.0 * (i / 2); if (i % 2) { s.x = at; s.y = 60; s.h = kPi / 2; } else { s.x = 0; s.y = at + 20; } if (i == 12) s.h = kPi; cars.push_back(s); }
        const Box rock = Wall(1.9, 110, .8, 1.5); double nearest = 1e9, both = 0; std::vector<double> passed(14, -1);
        for (int n = 0; n < 900; ++n) { const double now = n * .1; std::vector<lane_reservations::ReservationRequest> asks; auto along = [&](int i) { return road[i] ? cars[i].x : cars[i].y - 60; };
            for (int i = 0; i < 14; ++i) { lane_reservations::ReservationRequest a; a.car = i + 1; a.place = 1; a.approach = 1 + road[i]; const double u = along(i); a.inside = u > -9 && u < 9; a.distance = a.inside ? 0 : -9 - u; a.gone = u >= 9; a.speed = cars[i].v; a.top = 10; a.through = 23; if (!a.gone && !a.inside && a.distance < 30 && cars[i].v < .3) waited[i] += .1; a.waited = waited[i]; if (!a.gone && a.distance > 60) continue; if (a.gone && passed[i] < 0) passed[i] = now; asks.push_back(a); }
            const auto turns = book.Decide(1, now, asks); std::vector<Box> bodies; for (int i = 0; i < 14; ++i) { Box b; b.x = cars[i].x; b.y = cars[i].y; b.heading = cars[i].h; b.halfWidth = 1.25; b.halfLength = 2.3; b.top = 1.8; b.room = centrewell::margin::kVehicle; b.owner = i + 1; b.index = 100 + i; b.vx = std::sin(cars[i].h) * cars[i].v; b.vy = std::cos(cars[i].h) * cars[i].v; b.moving = cars[i].v > .3; b.waits = !b.moving; b.queued = driving_controller::Queues(i + 1, [&](std::uint32_t q) { return &cars[q - 1].c; }); bodies.push_back(b); }
            for (int i = 0; i < 14; ++i) { auto& s = cars[i]; s.boxes = { rock }; for (int k = 0; k < 14; ++k) if (k != i && std::hypot(bodies[k].x - s.x, bodies[k].y - s.y) < 45) s.boxes.push_back(bodies[k]); s.stopAt = -1; s.order.speed = 10;
                for (const auto& t : turns) if (int(t.car) == i + 1 && !t.go) { const double d = -9 - along(i); s.stopAt = std::max(0.0, d); s.order.speed = std::min(10.0, std::max(2.0, lane_reservations::Pace(d, now, t.at))); }
                s.Tick(); }
            for (int i = 0; i < 14; ++i) for (int k = i + 1; k < 14; ++k) { nearest = std::min(nearest, std::hypot(cars[i].x - cars[k].x, cars[i].y - cars[k].y)); const double u = along(i), w = along(k); if (road[i] != road[k] && std::fabs(u) < 3.5 && std::fabs(w) < 3.5) both += .1; } }
        double last = 0; int through = 0; double off = 0, silent = 0; for (int i = 0; i < 14; ++i) { through += passed[i] >= 0; last = std::max(last, passed[i]); off = std::max(off, cars[i].Off()); silent = std::max(silent, cars[i].stillBad); if (passed[i] < 0) std::printf("   car %d at %.1f %.1f h %.0f v %.1f %s own=%d %s\n", i, cars[i].x, cars[i].y, cars[i].h * 57.3, cars[i].v, cars[i].why, cars[i].car.onOwn, cars[i].car.told.result); }
        std::printf("two crossing roads, 14 cars: %d through, last at %.0f s, nearest centres %.1f m, both roads in the middle %.1f s, off %.2f\n", through, last, nearest, both, off);
        CHECK(through == 14, "%d", through); CHECK(off < .3, "%.2f", off); CHECK(both == 0, "%.1f s", both); CHECK(nearest > 2.6, "%.2f m", nearest); CHECK(silent == 0, "stood without a reason %.1f s", silent); }
    { std::vector<Sim> all; for (int i = 0; i < 35; ++i) { auto s = Straight(); s.x = (i % 5) * .3; for (int k = 0; k < 40; ++k) s.boxes.push_back(Wall((k % 2 ? 1 : -1) * 4.5, k * 5.0, .5, 1)); all.push_back(s); } const auto q = std::chrono::steady_clock::now(); for (int i = 0; i < 100; ++i) for (auto& s : all) s.Tick(); const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - q).count() / 100; double us = 0; for (auto& s : all) us += s.planUs / s.plans; std::printf("35 cars, 40 solids each: %.2f ms per round of all cars (with the simulation %.1f)\n", us / 1000, ms); CHECK(us / 1000 < 4, "%.2f ms", us / 1000); }
    {   // Come-to-you, 2026-12-27: the goal cannot be reached on wheels. The car drives as near as it can on the ground before the air.
        Sim s; s.order.kind = driving_orders::Kind::GoTo; s.order.y = 25; s.order.radius = 2; s.order.speed = 8; s.order.travel = driving_orders::Travel::Either;
        s.boxes = { Wall(0, 20, 6, .5), Wall(0, 30, 6, .5), Wall(-6, 25, .5, 5), Wall(6, 25, .5, 5) };
        bool early = false; for (int i = 0; i < 100 && s.y < 10; ++i) { s.Tick(); early |= s.air; }
        CHECK(!early && s.y >= 10, "drives the part it can first: y %.1f flew %d", s.y, int(early)); }
    {   // Come-to-you, 2026-12-27: the goal is 30 m behind on open ground. It turns round; it does not reverse the whole way.
        Sim s; s.order.kind = driving_orders::Kind::GoTo; s.order.y = -30; s.order.radius = 3; s.order.speed = 12; s.order.travel = driving_orders::Travel::Wheels;
        double backed = 0; for (int i = 0; i < 400; ++i) { s.Tick(); if (s.v < -.1) backed += -s.v * .1; }
        std::printf("goal 30 m behind: backed %.1f m, at %.1f %.1f\n", backed, s.x, s.y);
        CHECK(backed < 11 && std::hypot(s.x, s.y + 30) < 4, "backed %.1f m, at %.1f %.1f", backed, s.x, s.y); }
    {   // 2026-12-27: a car in the air asking for a new line does not climb: heights are over the ground, not over itself.
        Task t; t.air = true; t.from = { 0, 0, 40, 0 }; t.ground = 0; t.gx = 0; t.gy = 20; t.radius = 3;
        const auto m = Make(t); double top = 0; for (const auto& p : m.line.p) top = std::max(top, p.z);
        CHECK(m.ok && top < 3, "ok %d top %.1f", int(m.ok), top); }
    {   // A goal shut in a small room, wheels only: it goes as near as it can and stays. No back and forth.
        Sim s; s.order.kind = driving_orders::Kind::GoTo; s.order.y = 25; s.order.radius = 2; s.order.speed = 8; s.order.travel = driving_orders::Travel::Wheels;
        s.boxes = { Wall(0, 20, 5, .5), Wall(0, 30, 5, .5), Wall(-5, 25, .5, 5), Wall(5, 25, .5, 5) };
        for (int i = 0; i < 200; ++i) s.Tick(); const double then = s.travelled; for (int i = 0; i < 300; ++i) s.Tick();
        std::printf("shut goal: travelled %.1f then %.1f more, at %.1f %.1f\n", then, s.travelled - then, s.x, s.y);
        CHECK(s.travelled - then < 3 && s.y > 9, "moved %.1f more, y %.1f", s.travelled - then, s.y); }
    {   // The long way, 2026-12-27: a wall 60 m wide between the car and a goal 60 m off. The local search alone cannot see round it.
        struct M { bool haveGround = true, blocked = false, objBlocked = false, objOverruled = false, free = false; float ground = 0, blockedZ = 1; };
        const Box wall = Wall(0, 30, 30, 3);
        auto sample = [&](double x, double y, double z) { M m; m.objBlocked = std::fabs(x - wall.x) <= wall.halfWidth && std::fabs(y - wall.y) <= wall.halfLength && z > 0 && z < 2; return m; };
        Line way; const char* why = ""; const bool got = long_route_planner::Find(sample, 0, 0, 0, 0, 60, 14, 1.25, way, why);
        CHECK(got && way.Length() > 70, "got %d why %s length %.0f", int(got), why, way.Length());
        Sim s; s.boxes = { wall }; s.order.kind = driving_orders::Kind::FollowRoute; s.order.route = 9; s.order.why = "goal_road"; s.order.speed = 12; s.order.travel = driving_orders::Travel::Wheels; s.roomL = s.roomR = 6;
        for (const auto& p : way.p) s.road.push_back({ p.x, p.y, p.z });
        int n = 0; for (; n < 600 && std::hypot(s.x, s.y - 60) > 15; ++n) s.Tick();
        std::printf("long way round a wall: there after %.0f s, at %.1f %.1f, room %.2f\n", n * .1, s.x, s.y, s.hit);
        CHECK(std::hypot(s.x, s.y - 60) <= 15 && s.hit > 0, "at %.1f %.1f hit %.2f", s.x, s.y, s.hit); }
    {   // 2026-12-27: a car in the air told to stop comes down; it does not hang there or switch to wheels mid-air.
        Sim s; s.air = true; s.z = 40; s.order.kind = driving_orders::Kind::Wait; s.order.z = 40; s.order.travel = driving_orders::Travel::Either;
        bool early = false; for (int i = 0; i < 200; ++i) { s.Tick(); early |= !s.air && s.z > 3; }
        CHECK(s.z < 2 && !early, "z %.1f switched early %d", s.z, int(early)); }
    {   // 2026-12-27 16:29: a car on the ground that reads 2.7 m "above" while turning round is not airborne.
        Sim s; s.air = true; s.z = 2.7; s.order.kind = driving_orders::Kind::GoTo; s.order.y = -30; s.order.radius = 3; s.order.travel = driving_orders::Travel::Either;
        s.Tick(); CHECK(!s.c.air, "took off"); }
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
