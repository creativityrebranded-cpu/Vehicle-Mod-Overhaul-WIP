#pragma once
// The Check (DRIVING.md part 6, step 1, 2026-12-26): did the car do what it was told, and if not, why. It only watches: nothing reads its
// answer to drive. Movement is measured from the car's position, never from a speed reading (a far car's speed can read 0 while it moves).
// One Sample per AI car per planning update; test: tests/keel_movecheck_test.cpp.
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>

namespace motion_health_check {
inline constexpr std::uint64_t kStillMs = 3000;   // under kMovedM in this time = standing
inline constexpr double kMovedM = 0.5, kGoSpeed = 0.5, kPush = 0.05;
inline constexpr std::uint64_t kFreshMs = 600, kStepMs = 1500, kGapMs = 1000;

struct Sample {
    std::uint64_t ms = 0;
    double x = 0, y = 0, z = 0;
    bool playing = true;            // false: menu, map, loading: nothing may move, nothing is counted
    double asked = 0;               // the plan's speed, m/s, either direction
    bool brake = false, arrived = false;
    const char* why = "";           // the plan's own reason
    const char* hold = "";          // the order's hold reason, "" = not held
    const char* brain = "";
    bool farSide = false;               // virtual physics moves it
    bool placement = false;         // traffic holds it until it is placed
    std::uint64_t sentAt = 0;       // when the last command reached the wheels, hover or rail
    double sent = 0;                // what was sent: pedal, thrust or rail speed (0 = no push)
    bool body = false;              // it has a physics body
    std::uint64_t stepAt = 0;       // the last physics step of that body
    bool contact = false, tipped = false;
};
enum class State : std::uint8_t { Fine, Stopped, Stuck };  // Stopped: told to stop. Stuck: told to go and standing
inline const char* Name(State s) { return s == State::Stuck ? "told_to_go" : s == State::Stopped ? "told_to_stop" : "fine"; }

struct Car {
    double x = 0, y = 0, z = 0; std::uint64_t movedAt = 0, seenAt = 0, goSince = 0, stopSince = 0, contactAt = 0;
    State state = State::Fine; std::string cause; std::uint64_t since = 0;
};
struct Event { bool tell = false, ended = false; State state = State::Fine; std::string cause; double seconds = 0; };
struct Total { double watched = 0; std::map<std::string, double> seconds; };  // since the last Take

class Check {
public:
    std::map<std::uint32_t, Car> cars;

    // Told to go and standing: the first link of the chain that is broken, from the order to the ground.
    static const char* Broken(const Sample& s, bool touched) {
        if (s.placement) return "waiting_to_be_placed";
        if (s.farSide) return "far_mover_does_not_move_it";
        if (!s.body) return "no_physics_body";
        if (!s.sentAt || s.ms > s.sentAt + kFreshMs) return "no_command_reached_it";
        if (std::fabs(s.sent) < kPush) return "command_sent_without_a_push";
        if (!s.stepAt || s.ms > s.stepAt + kStepMs) return "body_not_simulated";
        if (s.tipped) return "tipped_over";
        if (touched) return "pushing_against_something";
        return "pushed_but_does_not_move";
    }

    Event Look(std::uint32_t id, const Sample& s) {
        Event e; auto [it, fresh] = cars.try_emplace(id); Car& c = it->second;
        const bool gap = fresh || s.ms < c.seenAt || s.ms - c.seenAt > kGapMs || !s.playing;
        const double step = gap ? 0.0 : double(s.ms - c.seenAt) / 1000.0;
        c.seenAt = s.ms;
        if (s.contact) c.contactAt = s.ms;
        if (gap || std::hypot(std::hypot(s.x - c.x, s.y - c.y), s.z - c.z) >= kMovedM) { c.x = s.x; c.y = s.y; c.z = s.z; c.movedAt = s.ms; }
        const bool go = std::fabs(s.asked) > kGoSpeed;
        if (gap) c.goSince = c.stopSince = 0;
        if (go) { c.stopSince = 0; if (!c.goSince) c.goSince = s.ms; } else { c.goSince = 0; if (!c.stopSince) c.stopSince = s.ms; }
        if (s.playing) total.watched += step;

        State now = State::Fine; std::string cause;
        const bool still = s.playing && s.ms - c.movedAt >= kStillMs;
        if (still && go && s.ms - c.goSince >= kStillMs) { now = State::Stuck; cause = Broken(s, c.contactAt && s.ms - c.contactAt <= 1000); }
        else if (still && !go && !s.arrived && s.ms - c.stopSince >= kStillMs) {
            now = State::Stopped; cause = s.hold && *s.hold ? s.hold : s.why && *s.why ? s.why : "no_reason_given";
        }
        if (now != State::Fine) total.seconds[std::string(Name(now)) + ":" + cause] += step;
        if (now == c.state && cause == c.cause) return e;
        if (now == State::Fine) { e = { true, true, c.state, c.cause, double(s.ms - c.since) / 1000.0 }; c.since = 0; }
        else { if (!c.since) c.since = s.ms; e = { true, false, now, cause, double(s.ms - c.movedAt) / 1000.0 }; }
        c.state = now; c.cause = cause;
        return e;
    }
    // The summary since the last call; cars not seen for 10 s are forgotten (ids are reused).
    Total Take(std::uint64_t ms) {
        std::erase_if(cars, [&](const auto& c) { return ms > c.second.seenAt + 10000; });
        Total t; std::swap(t, total); return t;
    }

private:
    Total total;
};
}
