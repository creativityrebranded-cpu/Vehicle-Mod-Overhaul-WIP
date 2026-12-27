// Does a car swing about its line? The game's own code from the driver to the steering input (driver.h, wheelgrip.h, cornerforce.h), with the delays
// of a real run: 18 updates a second, the smoothing, the steering rate, the game's steering curve and the wheels' own time. FAST=1: 60 updates a second.
#include "steering_command.h"
#include "wheelgrip.h"
#include "cornerforce.h"
#include "carmodel.h"
#include <cstdio>
#include <deque>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
constexpr double pi = 3.14159265358979;
#include "keel_wave_chain.h"   // Chain: what turns the command into the steering input (old and new)
struct Road { std::vector<driveorder_P> p; };
struct Out { double flips = 0, steerFlips = 0, worst = 0, rms = 0, overshoot = 0; };
// kind 0 straight with a 1.2 m start offset, 1 a bend of 14 m radius after a straight, 2 rough: a sideways kick every 2 s
static Out Ride(int kind, double speed, double hz, double lock, bool old) {
    std::vector<driveorder_P> road; double rx = 0, ry = -10, rh = 0; for (int i = 0; i < 400; ++i) { road.push_back({ rx, ry, 0 }); const double s = i * 2.0; if (kind == 1 && s > 40 && s < 62) rh += 2 / 14.0; rx += std::sin(rh) * 2; ry += std::cos(rh) * 2; }
    double x = kind == 0 ? 1.2 : 0, y = 0, h = 0, v = speed, yaw = 0, wheel = 0, side = 0; steering_command::Memory mem; Chain chain(old); cornerforce::State cs; cs.sign = -1; steering_command::Command cmd; auto can = steering_command::Can::Tyres(); const double dt = 1 / 60.0, L = 3.0;
    double next = 0, input = 0, seenYaw = 0, lastSteer = 0, lastYaw = 0; Out o; int n = 0; double seconds = 14;
    for (int i = 0; i < int(seconds / dt); ++i) { const double t = i * dt;
        if (t >= next) { next += 1 / hz; int near = 0; double best = 1e9; for (int k = 0; k < int(road.size()); ++k) if (const double d = std::hypot(road[k].x - x, road[k].y - y); d < best) { best = d; near = k; }
            const int from = std::max(0, near - 3); const auto line = path_planner::FromLane(road.data() + from, std::min(60, int(road.size()) - from), 4.0, false); steering_command::Body b; b.x = x; b.y = y; b.heading = h; b.speed = v; steering_command::Limits lim; lim.want = speed; ChainDelay(can, chain, 1 / hz);
            cmd = steering_command::Drive(line, {}, b, can, lim, mem); input = chain.Input(cmd, v, seenYaw, can, lock, L, t, 1 / hz); }
        // the game: its steering curve, its wheels' own time, the turn the tyres make, and our corner forces
        wheel += std::clamp(carmodel::Shaped(input) * lock - wheel, -2.5 * dt, 2.5 * dt); const double wantYaw = v * std::tan(wheel) / L; yaw += (wantYaw - yaw) * (1 - std::exp(-dt / .12));
        cornerforce::Input in; in.dt = dt; in.speed = v; in.vSide = 0; in.yawRate = -yaw; in.wheelAngle = wheel; in.budget = 4; const auto c = cornerforce::Update(cs, in); yaw -= c.yawAccel * dt; seenYaw = yaw;
        if (kind == 2 && i % 120 == 60) { yaw += (i / 120) % 2 ? .5 : -.5; }
        h = path_planner::Wrap(h + yaw * dt); x += std::sin(h) * v * dt; y += std::cos(h) * v * dt; v += std::clamp(std::min(cmd.speed, speed) - v, -4 * dt, 4 * dt);
        double off = 1e9; for (std::size_t k = 0; k + 1 < road.size(); ++k) { const double dx = road[k + 1].x - road[k].x, dy = road[k + 1].y - road[k].y, u = std::clamp(((x - road[k].x) * dx + (y - road[k].y) * dy) / 4, 0.0, 1.0); off = std::min(off, std::hypot(x - road[k].x - u * dx, y - road[k].y - u * dy)); }
        if (t > 3) { o.worst = std::max(o.worst, off); o.rms += off * off; ++n; if (i % 30 == 0) { if (input * lastSteer < 0 && std::fabs(input - lastSteer) > .12) ++o.steerFlips; lastSteer = input; } if (std::fabs(yaw) > .15) { if (yaw * lastYaw < 0) ++o.flips; lastYaw = yaw; } }
        if (kind == 0) o.overshoot = std::max(o.overshoot, -x); }
    o.rms = std::sqrt(o.rms / std::max(1, n)); o.flips /= seconds - 3; o.steerFlips /= (seconds - 3) * 2; return o;
}
int main() {
    int slow = 0, swung = 0; for (double x = -1; x <= 1.001; x += .05) CHECK(std::fabs(carmodel::Shaped(carmodel::Unshaped(x)) - x) < 1e-9, "%.2f", x);
    const char* names[] = { "straight, starts 1.2 m aside", "bend of 14 m", "rough ground" };
    for (int kind = 0; kind < 3; ++kind) for (const double speed : { 3.0, 5.0, 8.0, 12.0 }) for (const double hz : { 18.0, 60.0 }) { const auto was = Ride(kind, speed, hz, .7854, true), is = Ride(kind, speed, hz, .7854, false);
        CHECK(is.flips <= (kind == 2 ? .6 : .1), "still swings: %.1f/s", is.flips); CHECK(is.steerFlips < .06, "steering flips %.0f %%", is.steerFlips * 100); CHECK(is.worst < .6, "aside %.2f", is.worst); CHECK(is.overshoot < .1, "past its line %.2f", is.overshoot);
        if (hz < 20 && speed >= 5) { ++slow; swung += was.flips > .2 || was.steerFlips > .1 || was.overshoot > .2; }
        std::printf("%-29s %4.0f m/s %2.0f updates/s | before: steer flips %3.0f %% turn flips %.1f/s aside rms %.2f worst %.2f past %.2f | now: %3.0f %% %.1f/s %.2f %.2f %.2f\n", names[kind], speed, hz, was.steerFlips * 100, was.flips, was.rms, was.worst, was.overshoot, is.steerFlips * 100, is.flips, is.rms, is.worst, is.overshoot); }
    std::printf("the build that ran swings in %d of %d of these\n", swung, slow); CHECK(swung >= slow * 2 / 3, "the old way should show the fault: %d of %d", swung, slow);
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
