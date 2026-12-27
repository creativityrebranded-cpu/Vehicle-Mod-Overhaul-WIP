#pragma once
// The road book (ONECAR.md part 3; it replaced turnsbook.h's two books, the join places and the placement rule of traffic_main).
// Every claim on road space is here: junctions, narrow parts, places where a car joins its lane, and spots kept for a car being placed.
//  - A place is used by one conflicting car at a time. Cars of the same approach do not conflict: the one behind follows the one ahead.
//  - The first to arrive goes. A waiting car's claim grows, so nobody waits for ever. A booking once given is kept until used, lost
//    (signal, blocked exit) or the car has gone.
//  - The book also knows who follows whom (the core's drivers tell it). A car that has the turn but is held behind the one waiting for it
//    cannot use it: that is a circle, and the car in front goes (2026-12-26 21:03: FF1012A1 and FF10200B stood 40 s, 2 m apart).
//  - The answer is a time: 0 = go, otherwise when the place is free, so a car can slow early instead of stopping at the line.
// It answers who and when; the driver brakes. Pure; tests: tests/keel_onecar_test.cpp, keel_drive_test.cpp, keel_switch_test.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace lane_reservations {
namespace rules {
constexpr double reach = 60;       // m before the place a car may book
constexpr double claim = 1.5;      // s of arrival time a second of waiting is worth
constexpr double rank = 1.0;       // s of arrival time one step of the road's own priority is worth
constexpr double gap = .8;         // s between two conflicting users
constexpr double grace = 3;        // s a booking outlives a car nobody has seen
constexpr double slowest = 2;      // m/s: arrival is never reckoned slower than this
constexpr double stands = 5;       // s a car with the turn may stand before the others go first
constexpr double holdAt = 9;       // m from its lane a joining car waits; farther out it comes up
constexpr double fresh = 2;        // s a word about who holds whom counts
constexpr double samePlace = 15;   // m: cars joining a lane within this share one place
constexpr double laneRoom = 60;    // m of its lane a car being placed needs free of others
constexpr double spotKept = 30;    // s a spot stays kept for a car being placed, unless given back sooner
}
struct ReservationRequest {
    unsigned car = 0; int place = -1;
    std::uint64_t approach = 0;    // where it comes from; same approach = one queue
    double distance = 0;           // m to the edge of the place
    double speed = 0, top = 8;     // now, and what it would do unhindered (m/s)
    double through = 12;           // m from the edge until it is clear
    double waited = 0;             // s standing or slowed for this place
    int priority = 0;
    bool inside = false;
    bool ready = true;             // green, stop done, room beyond (a car that may not enter books nothing)
    bool gone = false;             // seen past the place
};
struct Answer { unsigned car = 0; bool go = false; double at = 0; unsigned waitsFor = 0; const char* why = ""; };
struct Booking { std::uint64_t approach = 0; double from = 0, to = 0, seen = 0; bool entered = false, given = false; double moved = 0, last = -1; };

struct Point { double x = 0, y = 0, z = 0; };
struct Joining { double since = 0, seen = 0; int place = 0; Point at; std::string route; int lane = 0; };

class ReservationBook {
    struct Held { unsigned by = 0; double at = -1e9; };
    struct Spot { Point at; double radius = 0, until = 0; };
    std::map<int, std::map<unsigned, Booking>> places;
    std::map<unsigned, Held> behind;                    // car -> the one it follows
    std::map<unsigned, std::map<int, Held>> waiting;    // car -> place -> who has that place before it
    std::map<unsigned, Joining> joins;
    std::map<unsigned, Spot> spots; mutable std::mutex spotLock;  // by the asker's own number (a pool slot); births run beside the turns: a lock of its own, taken last
    int joinPlaces = 2000000;
    bool Behind(unsigned car, unsigned other, double now) const {
        for (int step = 0; step < 12; ++step) { const auto it = behind.find(car); if (it == behind.end() || now - it->second.at > rules::fresh || !it->second.by) return false; if (it->second.by == other) return true; car = it->second.by; }
        return false;
    }
    bool HeldBy(unsigned car, unsigned other, int here, double now, int depth = 0) const {
        if (depth > 8) return false; if (car == other) return depth > 0;
        if (const auto it = behind.find(car); it != behind.end() && it->second.by && now - it->second.at <= rules::fresh && HeldBy(it->second.by, other, here, now, depth + 1)) return true;
        if (const auto it = waiting.find(car); it != waiting.end()) for (const auto& [place, w] : it->second) if (place != here && now - w.at <= rules::fresh && HeldBy(w.by, other, here, now, depth + 1)) return true;
        return false;
    }
public:
    void Reset() { places.clear(); behind.clear(); waiting.clear(); joins.clear(); std::lock_guard lk(spotLock); spots.clear(); }
    void Follows(unsigned car, unsigned leader, double now) { if (!car || car == leader) return; if (leader) behind[car] = { leader, now }; else behind.erase(car); }
    // Where a car joins its lane: fixed when it first asks, shared by those joining close by. Worked out anew from where the car stood, the
    // place moved with the car and every booking was lost (2026-12-26 20:49, 23 s of its turn given and taken back).
    Joining& Join(unsigned car, const std::string& route, int lane, Point nearest, double now) {
        for (auto it = joins.begin(); it != joins.end();) if (it->first != car && now - it->second.seen > 60) it = joins.erase(it); else ++it;
        auto& mine = joins.emplace(car, Joining{ now, now }).first->second; const bool lapsed = now - mine.seen > 3; if (lapsed) mine.since = now;
        const auto same = [&](const Joining& j) { return j.place && j.route == route && j.lane == lane && std::hypot(j.at.x - nearest.x, j.at.y - nearest.y) < rules::samePlace && std::fabs(j.at.z - nearest.z) < rules::samePlace; };
        if (lapsed || !same(mine)) {
            const Joining* shared = nullptr; for (const auto& [other, j] : joins) if (other != car && now - j.seen < 3 && same(j)) { shared = &j; break; }
            const int place = shared ? shared->place : ++joinPlaces; const Point at = shared ? shared->at : nearest; mine.place = place; mine.at = at; mine.route = route; mine.lane = lane;
        }
        mine.seen = now; return mine;
    }
    const Joining* Joins(unsigned car, double now) const { const auto it = joins.find(car); return it != joins.end() && now - it->second.seen < 3 ? &it->second : nullptr; }
    void Joined(unsigned car) { joins.erase(car); waiting.erase(car); }
    // A spot kept for a car that is being placed: nobody else is placed there or joins there meanwhile.
    void Keep(unsigned who, Point at, double radius, double now) { std::lock_guard lk(spotLock); spots[who] = { at, radius, now + rules::spotKept }; }
    void GiveBack(unsigned who) { std::lock_guard lk(spotLock); spots.erase(who); }
    bool SpotFree(unsigned who, Point at, double radius, double now) const {
        std::lock_guard lk(spotLock);
        for (const auto& [other, s] : spots) if (other != who && now <= s.until && std::fabs(s.at.z - at.z) < rules::samePlace && std::hypot(s.at.x - at.x, s.at.y - at.y) < s.radius + radius) return false;
        return true;
    }
    std::size_t Count(int place) const { const auto it = places.find(place); return it == places.end() ? 0 : it->second.size(); }
    std::vector<Answer> Decide(int place, double now, const std::vector<ReservationRequest>& asks) {
        using namespace rules;
        auto& book = places[place];
        for (const auto& a : asks) if (a.gone || (!a.inside && !a.ready)) book.erase(a.car);
        for (auto it = book.begin(); it != book.end();) {
            const bool asked = std::any_of(asks.begin(), asks.end(), [&](const ReservationRequest& a) { return a.car == it->first; });
            if (now < it->second.seen || (!asked && now - it->second.seen > grace)) it = book.erase(it); else ++it;
        }
        struct Turn { const ReservationRequest* a; double arrive, order; std::vector<unsigned> past; };
        std::vector<Turn> turns;
        for (const auto& a : asks) {
            if (!a.car || a.place != place || a.gone || (!a.inside && (a.distance < 0 || a.distance > reach))) continue;
            const double pace = std::max({ slowest, a.speed, .6 * a.top }), arrive = a.inside ? now : now + a.distance / pace;
            const auto had = book.find(a.car);
            if (had != book.end()) { auto& b = had->second; if (a.speed > .5 || !b.given) b.moved = now; else if (now - b.moved > stands) { b.given = false; b.last = now + stands; b.moved = now; } }
            double order = arrive - claim * std::min(600.0, std::max(0.0, a.waited)) - rank * a.priority;
            if (a.inside) order = -1e12;                                                           // it is there: everyone else waits
            else if (had != book.end() && had->second.given) order = -1e11 + had->second.from;       // a turn given is kept until used
            else if (had != book.end() && now < had->second.last) order = 1e6 + arrive;              // it had the turn and stood
            turns.push_back({ &a, arrive, order, {} });
        }
        // One queue per approach: a car never goes before the one ahead of it.
        for (auto& t : turns) for (const auto& o : turns)
            if (o.a != t.a && o.a->approach == t.a->approach && !t.a->inside && (o.a->inside || o.a->distance < t.a->distance)) t.order = std::max(t.order, o.order + 1e-6 * (t.a->distance + 1));
        // A circle: o goes before t, but o cannot move until t does. Then t goes first, whatever o has booked. Not when t stands behind o.
        for (auto& t : turns) if (!t.a->inside && (t.a->ready)) for (auto& o : turns)
            if (o.a != t.a && o.order < t.order && !Behind(t.a->car, o.a->car, now) && HeldBy(o.a->car, t.a->car, place, now)) {
                t.past.push_back(o.a->car); if (const auto had = book.find(o.a->car); had != book.end()) had->second.given = false;
            }
        for (auto& t : turns) for (const unsigned car : t.past) for (const auto& o : turns) if (o.a->car == car) t.order = std::min(t.order, o.order - 1);
        std::sort(turns.begin(), turns.end(), [](const Turn& a, const Turn& b) { return a.order != b.order ? a.order < b.order : a.a->car < b.a->car; });
        std::vector<Answer> out; std::map<unsigned, Booking> next;
        for (const auto& [car, b] : book) if (std::none_of(turns.begin(), turns.end(), [&](const Turn& t) { return t.a->car == car; })) next[car] = b;  // unseen, in grace
        for (const auto& t : turns) {
            const ReservationRequest& a = *t.a; Answer ans; ans.car = a.car;
            if (!a.inside && !a.ready) { ans.at = 1e9; ans.why = "not_ready_to_enter"; out.push_back(ans); continue; }
            const double use = a.through / std::max(slowest, std::max(a.speed, .5 * a.top));
            double from = t.arrive; unsigned blocker = 0; const auto was = book.find(a.car); const bool given = was != book.end() && was->second.given;
            const double room = given ? 0 : gap;                                                   // to get the turn takes the whole gap, to lose it a real overlap
            if (!a.inside) for (bool moved = true; moved;) {  // the first free time from its arrival on
                moved = false;
                for (const auto& [car, b] : next) if (b.approach != a.approach && std::find(t.past.begin(), t.past.end(), car) == t.past.end() && from < b.to + room && from + use > b.from - room) { from = b.to + gap; blocker = car; moved = true; }
            }
            ans.at = from; ans.go = a.inside || from <= t.arrive + .05;
            next[a.car] = { a.approach, from, from + use, now, a.inside, ans.go, was != book.end() ? was->second.moved : now, was != book.end() ? was->second.last : -1 }; ans.waitsFor = ans.go ? 0 : blocker;
            ans.why = a.inside ? "inside" : ans.go ? (t.past.empty() ? "its_turn" : "opens_a_circle") : "waits_its_turn";
            if (ans.go || !blocker) { if (const auto w = waiting.find(a.car); w != waiting.end()) { w->second.erase(place); if (w->second.empty()) waiting.erase(w); } } else waiting[a.car][place] = { blocker, now };
            out.push_back(ans);
        }
        if (next.empty()) places.erase(place); else book.swap(next);
        return out;
    }
};
// How fast to come up to a place that is free at `at`: arrive as it frees, not at a stop.
inline double Pace(double distance, double now, double at) { return at <= now ? 1e9 : std::max(0.0, distance) / std::max(.1, at - now); }
}
