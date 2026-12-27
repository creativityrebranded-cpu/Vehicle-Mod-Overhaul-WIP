// ONECAR.md part 4: a far car becomes near while it drives (drivedesk.h, the game's own driving). At that moment it has not looked at its road yet.
// It must keep its speed and its way. The car here has weight. With the code as it was on 2026-12-26 this fails: it braked and made a line to 0,0.
#include "driving_controller.h"
#include <cstdio>
#include <cstring>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
struct Out { double least = 1e9, off = 0, y = 0; int lines = 0; const char* first = ""; };
static Out Switch(double speed, double blind, const char* hold = nullptr) {
    driving_controller::VehicleController car; struct P { double x, y, z; }; std::vector<P> pts; for (int i = 0; i < 64; ++i) pts.push_back({ 700, 900 + i * 3.0, 0 }); const auto road = path_planner::FromLane(pts.data(), 64, 1.4, false);
    std::vector<path_planner::Box> boxes; double x = 700.3, y = 905, h = 0, v = speed; Out o; const double dt = .05;
    for (int i = 0; i < 160; ++i) {
        const double t = 10 + i * dt; driving_controller::PlanRequest a; a.now = t; a.car = 5; a.order.kind = driving_orders::Kind::FollowRoute; a.order.route = 3; a.order.speed = speed; a.order.travel = driving_orders::Travel::Wheels; a.order.hold = hold;
        a.body.x = x; a.body.y = y; a.body.heading = h; a.body.speed = v; a.can = steering_command::Can::Tyres(); a.road = i * dt < blind ? nullptr : &road; a.boxes = &boxes;
        const auto c = car.Update(a, [](driving_controller::Job&& j) { driving_controller::Work(j); return true; }); if (!i) o.first = c.why;
        const double to = c.reverse ? -c.speed : c.speed; v += std::clamp(to - v, -7 * dt, 3 * dt); h += c.curvature * v * dt; x += std::sin(h) * v * dt; y += std::cos(h) * v * dt;
        if (i < 60) o.least = std::min(o.least, v); o.off = std::max(o.off, std::fabs(x - 700));
    }
    o.y = y; o.lines = car.lines; return o;
}
int main() {
    for (const double speed : { 5.0, 12.0 }) for (const double blind : { .05, .3 }) {
        const auto o = Switch(speed, blind); std::printf("%4.0f m/s, first look after %.2f s: slowest %.1f m/s, off the road's middle %.1f m, lines made %d (%s)\n", speed, blind, o.least, o.off, o.lines, o.first);
        CHECK(o.least > speed * .9, "it braked to %.1f", o.least); CHECK(o.lines == 0, "%d lines made", o.lines); CHECK(o.off < .8, "%.1f m off", o.off); CHECK(o.y > 905 + speed * 6, "y %.0f", o.y); }
    { const auto o = Switch(8, 60); CHECK(o.y < 905 + 20 && o.lines == 0, "no road at all: it must stop, y %.0f, lines %d", o.y, o.lines); }
    { const auto o = Switch(5, .05, "waits_to_be_placed"); CHECK(o.y < 910 && !std::strcmp(o.first, "waits_to_be_placed"), "a held car drove on (%s)", o.first); }
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
