#pragma once
// ONECAR.md part 6: who changed a car's speed. Every physics step of a car is seen in three parts: between two steps (the world: contacts, and
// anything else that writes the body), the game's own car step (wheels, engine), and ours after it. A jump in one of them no car can make by
// itself is a push, and is told once per car and half second. It only watches. Pure; test: tests/keel_onecar_test.cpp.
#include <array>
#include <cmath>
#include <cstdint>
#include <mutex>
#include <vector>

namespace vehicle_push_control {
namespace rules {
constexpr double jump = 2.5;         // m/s in one step; full brakes or full pedal make about .2
constexpr unsigned long long fresh = 200, quiet = 500;  // ms: an older last speed says nothing; one push is told once
}
struct V { float x = 0, y = 0, z = 0; };
inline double Far(V a, V b) { return std::sqrt(double(a.x - b.x) * (a.x - b.x) + double(a.y - b.y) * (a.y - b.y) + double(a.z - b.z) * (a.z - b.z)); }
struct Push { std::uint32_t body = 0; const char* where = ""; V from, to; unsigned long long at = 0, sinceMs = 0; };
class Watch {
    struct Row { std::uint32_t body = 0; V last; unsigned long long at = 0, told = 0; };
    std::array<Row, 512> rows{}; std::vector<Push> out; std::mutex lock;
public:
    // start, beforeGame, afterGame, end: the body's speed at the start of its step, around the game's own part, and when we are through.
    void Step(std::uint32_t body, V start, V beforeGame, V afterGame, V end, unsigned long long now) {
        if (!body) return; std::lock_guard lk(lock); Row* r = nullptr; Row* old = &rows[body % rows.size()];
        for (std::size_t i = 0; i < 8; ++i) { auto& x = rows[(body + i) % rows.size()]; if (x.body == body) { r = &x; break; } if (x.at < old->at) old = &x; }
        if (!r) { r = old; *r = { body }; }
        Push p; p.body = body; p.at = now; p.sinceMs = r->at ? now - r->at : 0;
        if (r->at && now - r->at <= rules::fresh && Far(r->last, start) > rules::jump) { p.where = "between_steps"; p.from = r->last; p.to = start; }
        else if (Far(beforeGame, afterGame) > rules::jump) { p.where = "the_games_car_step"; p.from = beforeGame; p.to = afterGame; }
        else if (Far(start, beforeGame) > rules::jump) { p.where = "ours_before_it"; p.from = start; p.to = beforeGame; }
        else if (Far(afterGame, end) > rules::jump) { p.where = "ours_after_it"; p.from = afterGame; p.to = end; }
        r->last = end; r->at = now;
        if (*p.where && (!r->told || now - r->told >= rules::quiet) && out.size() < 32) { r->told = now; out.push_back(p); }
    }
    std::vector<Push> Take() { std::lock_guard lk(lock); std::vector<Push> t; t.swap(out); return t; }
};
}
