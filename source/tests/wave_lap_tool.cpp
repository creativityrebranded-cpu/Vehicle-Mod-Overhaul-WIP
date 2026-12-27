// lap tool (not a regular test): the simulated car over the user's own ring line. args: points file, m/s, updates/s
#include "trafficroute.h"
#include "steering_command.h"
#include "wheelgrip.h"
#include "cornerforce.h"
#include "carmodel.h"
#include <cstdio>
#include <cstdlib>
#include <map>
#include "keel_wave_chain.h"
int main(int n, char** a) {
    trafficdata::Route r; r.ring = false; r.closed = true; r.lanes = 1; r.width = 20; { FILE* f = std::fopen(a[1], "r"); double x, y, z, c; while (std::fscanf(f, "%lf %lf %lf %lf", &x, &y, &z, &c) == 4) { r.points.push_back({ x, y, z }); r.rounding.push_back(c); } std::fclose(f); }
    if (n > 7) { g_pid.P = std::atof(a[5]); g_pid.I = std::atof(a[6]); g_pid.D = std::atof(a[7]); } const double speed = std::atof(a[2]), hz = std::atof(a[3]); const bool old = n > 4 ? std::atoi(a[4]) != 0 : true; const auto line = trafficroute::Build(r); std::printf("points %zu span %.0f baked %d\n", r.points.size(), line.Span(), int(line.baked != nullptr));
    trafficdata::Vec p[64]; double pu[64]; double u = 30; trafficroute::SliceBaked(line, 0, u, 0, 64, p, pu); double x = p[0].x, y = p[0].y, z = p[0].z, h = std::atan2(p[1].x - x, p[1].y - y), v = speed, yaw = 0, wheel = 0, input = 0, next = 0, last = 0, lastYaw = 0, way = 0, sumOff = 0, worst = 0; int flips = 0, pairs = 0, yawFlips = 0, k = 0; const double lock = .7854, L = 3.3, dt = 1 / 60.0;
    Chain chain(old); cornerforce::State cs; cs.sign = -1; steering_command::Memory mem; steering_command::Command cmd; auto can = steering_command::Can::Tyres(); std::map<int, int> where; std::map<int, double> bend; double turn = 0; std::vector<double> A, X;
    for (int i = 0; i < 60 * 900 && way < 6400; ++i) { const double t = i * dt;
        if (t >= next) { next += 1 / hz; u = trafficroute::NearestProgress(line, 0, x, y, z, true, u); trafficroute::SliceBaked(line, 0, u, -3, 64, p, pu); const auto l = path_planner::FromLane(p, 64, 4, false); mem = {}; steering_command::Body b; b.x = x; b.y = y; b.z = p[3].z; b.heading = h; b.speed = v; steering_command::Limits lim; lim.want = speed; ChainDelay(can, chain, 1 / hz); cmd = steering_command::Drive(l, {}, b, can, lim, mem); z = p[3].z; input = chain.Input(cmd, v, yaw, can, lock, L, t, 1 / hz); A.push_back(chain.asked); X.push_back(input); }
        wheel += std::clamp(carmodel::Shaped(input) * lock - wheel, -2.5 * dt, 2.5 * dt); yaw += (v * std::tan(wheel) / L - yaw) * (1 - std::exp(-dt / .12)); cornerforce::Input in; in.dt = dt; in.speed = v; in.yawRate = -yaw; in.wheelAngle = wheel; in.budget = 4; yaw -= cornerforce::Update(cs, in).yawAccel * dt;
        h = path_planner::Wrap(h + yaw * dt); x += std::sin(h) * v * dt; y += std::cos(h) * v * dt; way += v * dt; v += std::clamp(std::min(cmd.speed, speed) - v, -4 * dt, 4 * dt); turn += std::fabs(yaw) * dt; sumOff += std::fabs(cmd.d); worst = std::max(worst, std::fabs(cmd.d)); ++k;
        if (i % 30 == 0) { ++pairs; if (input * last < 0 && std::fabs(input - last) > .12) { ++flips; ++where[int(u)]; } last = input; } if (std::fabs(yaw) > .3) { if (yaw * lastYaw < 0) ++yawFlips; lastYaw = yaw; } }
    std::printf("%.0f m/s %.0f/s: way %.0f m, steer flips %.0f %% of half seconds, body flips %d in %.0f s, aside mean %.2f worst %.2f, turned %.0f deg in all\n", speed, hz, way, 100.0 * flips / pairs, yawFlips, k * dt, sumOff / k, worst, turn * 57.3); double bestC = 0, slope = 0; int lag = 0; for (int q = 0; q < 14; ++q) { double ab = 0, aa = 0, bb = 0; for (std::size_t i = q; i < X.size(); ++i) { ab += A[i - q] * X[i]; aa += A[i - q] * A[i - q]; bb += X[i] * X[i]; } if (const double c = ab / std::sqrt(aa * bb + 1e-12); c > bestC) { bestC = c; lag = q; slope = ab / (aa + 1e-12); } } std::printf("   asked -> real: late %.0f ms, %.2f times, corr %.2f\n", lag * 1000 / hz, slope, bestC); if (n > 8) std::printf("where (road point: count):"); for (auto& [q, c] : where) std::printf(" %d:%d", q, c); std::printf("\n");
}
