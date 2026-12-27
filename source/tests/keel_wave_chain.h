#pragma once
// What lies between the driver's command and the wheels' input. Ours is the game's own code. The game's steering controller (FUN_141324650, read in
// the decompiled exe) is: err = asked - input; sum += err * frame; input += P err + I sum + D (err - last) / frame, once per time we send. Its
// three numbers are in the game's data and were not read: P, I, D here are FITTED to the run of 2026-12-26 22:40 (late by 200-300 ms, 1.4 times too far).
#include "steering_command.h"
#include "wheelgrip.h"
#include "carmodel.h"
using driveorder_P = struct { double x, y, z; };
struct Pid { double P = .1, I = 1.0, D = 0, frame = 1 / 60.0; };
inline Pid g_pid;
struct Chain { bool old; double eased = 0, x = 0, sum = 0, lastErr = 0, asked = 0; wheelgrip::Steer st; explicit Chain(bool o) : old(o) {}
    double Input(const steering_command::Command& c, double v, double yaw, const steering_command::Can& can, double lock, double L, double t, double) {
        const double most = fvolimits::MaxWheeledYawRate(v), target = std::clamp(steering_command::YawRate(c, v, yaw, can), -most, most); eased += (target - eased) * .3;
        const double wheel = std::atan(L * eased / std::max(2.0, std::fabs(v))); asked = wheelgrip::SmoothSteer(st, std::clamp(wheel / lock, -1.0, 1.0), v, L, lock, 1.0, t).steer;
        if (!old) return x = carmodel::Unshaped(asked);
        const double e = asked - x; sum += e * g_pid.frame; x = std::clamp(x + g_pid.P * e + g_pid.I * sum + g_pid.D * (e - lastErr) / g_pid.frame, -1.0, 1.0); lastErr = e; return x; } };
inline void ChainDelay(steering_command::Can&, const Chain&, double) {}
