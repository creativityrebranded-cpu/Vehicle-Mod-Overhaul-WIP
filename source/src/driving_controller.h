#pragma once
// One car's driving, whole (DRIVING.md): Order -> Line -> Driver -> Command, with the Check's answer coming back in. Every AI car uses this,
// on a road or not, on wheels, in the air or far away. There is no other brain: a car the road's own line does not fit gets a line of its own
// from where it stands, and drives that.
// A new line is asked for only when: the order changed, the way is shut for good, the car is off its line, the line ran out, or the Check
// says the car was told to go and does not move. Until it comes the car keeps its old line, or stands and says so.
// Pure; the caller supplies the worker (Launch). Test: tests/keel_drive_test.cpp.
#include "driving_orders.h"
#include "steering_command.h"
#include "planworld.h"
#include <memory>
#include <mutex>

namespace driving_controller {
using path_planner::Line; using steering_command::Command;
namespace rules {
constexpr double shutFor = 1.2, carShutFor = 8.0;   // s standing before a solid / behind a car that does not go before a way round is made
constexpr double retry = 1.5, fitAngle = .75, fitOff = 2.5, creep = 2.5;
constexpr double blindFor = .5;                     // s a route car keeps its speed and heading before its first look at the road
constexpr double feltFor = 25, minTurnShare = .55;
}
struct Mail { std::mutex lock; bool ready = false; path_planner::Made made; std::uint64_t serial = 0; };
struct Job { std::shared_ptr<Mail> mail; std::uint64_t serial = 0; path_planner::Task task; };
inline void Work(Job& j) { auto m = path_planner::Make(j.task); std::lock_guard lk(j.mail->lock); j.mail->made = std::move(m); j.mail->serial = j.serial; j.mail->ready = true; }
using Launch = std::function<bool(Job&&)>;  // false: no worker free, asked again next update

struct PlanRequest {
    double now = 0; std::uint32_t car = 0; driving_orders::Order order; steering_command::Body body; steering_command::Can can, air; bool onWheels = true;
    const Line* road = nullptr; double roomLeft = 4, roomRight = 4;  // FollowRoute: the road now, and the whole road's room each side of its line
    double cap = 1e9, stopAt = -1; const char* stopFor = "stop_line";
    const std::vector<path_planner::Box>* boxes = nullptr; path_planner::Floor floor; double clear = 2.5;
    bool physical = true;                  // the game moves it (a far car is never stuck, off its line or in need of a way round)
    bool stuck = false; const char* stuckWhy = ""; double yawRate = std::nan(""); double ground = std::nan("");  // ground: under the car now
};
struct PlanResult { bool line = false; const char* why = ""; const char* result = ""; int visits = 0; };  // for the log: something about the line changed

class VehicleController {
public:
    std::uint32_t id = 0; Command last; Line own; bool onOwn = false, asked = false, flying = false; PlanResult told; double turnShare = 1; int lines = 0;
    const char* wantWhy = nullptr;

    Command Update(const PlanRequest& a, const Launch& launch) {
        using namespace rules; if (id != a.car) { const auto n = serial; *this = VehicleController{}; serial = n + 1; id = a.car; }
        told = {}; const bool road = a.order.kind == driving_orders::Kind::FollowRoute && a.road && a.road->Usable();
        const bool backAgain = at > 0 && a.now - at > 1.0; at = a.now;
        if (backAgain || !driving_orders::SameLine(order, a.order, a.body.x, a.body.y)) { if (order.kind != a.order.kind || order.route != a.order.route || order.travel != a.order.travel || backAgain) { Drop(); flying = false; } else if (onOwn) wantWhy = "the_goal_moved"; order = a.order; asked_ = -1; partBest = 1e18; }
        if (road) blindSince = -1; Learn(a); Take(a);
        boxes.clear(); if (a.boxes) boxes = *a.boxes;
        std::erase_if(felt, [&](const MotionFeedback& f) { return a.now > f.until; }); for (const auto& f : felt) boxes.push_back(f.box);
        const bool air = road ? a.order.travel == driving_orders::Travel::Air || (!a.onWheels && a.order.travel != driving_orders::Travel::Wheels) : flying || a.order.travel == driving_orders::Travel::Air
            || (!a.onWheels && a.order.travel != driving_orders::Travel::Wheels && std::isfinite(a.ground) && a.body.z - a.ground > (last.air ? 1.5 : 6.0));  // up in the air it stays flying until it is down
        steering_command::Can can = air ? a.air : a.can; can.turn *= air ? 1.0 : turnShare;
        steering_command::Limits lim; lim.want = a.order.speed; lim.cap = a.cap; lim.hold = a.order.hold; lim.stopAt = a.stopAt; lim.stopFor = a.stopFor;
        Command c;
        if (road) {
            const auto fit = path_planner::Project(*a.road, a.road->legs.front(), a.body.x, a.body.y, a.body.z);
            const double off = fit.ok ? std::fabs(path_planner::Wrap(a.body.heading - fit.heading)) : 9;
            const bool fits = !a.physical || air || (fit.ok && off < fitAngle && std::fabs(fit.d) < fit.half + fitOff && fit.gap < fit.half + fitOff + 2);
            if (onOwn && droveOwn && fits && off < .35 && std::fabs(fit.d) < fit.half + .3 && !BackingNow() && (OwnPiece() == path_planner::Piece::Lane || last.done || last.left < 1)) Drop();  // it has joined
            if (!a.physical || air) Drop();
            if (!onOwn && !fits && !wantWhy) wantWhy = off >= fitAngle ? "faces_away_from_the_road" : "off_the_road";
            if (onOwn) { Pass(); c = steering_command::Drive(own, boxes, a.body, can, Own(lim, a), ownMem); }
            else {
                c = steering_command::Drive(*a.road, boxes, a.body, can, lim, (roadMem.s = -1, roadMem.leg = 0, roadMem));
                if (air) Over(a, can, lim, c);
                if (!fits) { const bool side = off > 1.3 || std::fabs(fit.d) > fit.half + 8; if (side || !failed) { c.speed = 0; c.brake = true; c.wait = steering_command::Wait::Line; c.why = failed ? failed : "makes_a_line_back_to_the_road"; } else c.speed = std::min(c.speed, creep); }
            }
        } else if (a.order.kind == driving_orders::Kind::FollowRoute) {
            // It follows a road it has not looked at yet: the moment after far became near. It goes on as it was. It has no goal to make a line to
            // (2026-12-26 21:03: 18 cars braked here and made a line to a point nobody gave them, then left it).
            if (blindSince < 0) blindSince = a.now; const bool on = a.physical && !a.order.hold && a.now - blindSince <= blindFor && a.body.speed > 0;
            c.ok = true; c.bearing = a.body.heading; c.z = Height(a, air); c.air = air; c.speed = on ? std::min(a.body.speed, std::max(0.0, a.cap)) : 0; c.brake = !on; c.wait = on ? steering_command::Wait::None : steering_command::Wait::Order;
            c.why = a.order.hold ? a.order.hold : on ? "carries_on" : "looks_first"; last = c; return c;
        } else {
            const double way = std::hypot(a.order.x - a.body.x, a.order.y - a.body.y), pace = std::hypot(a.order.vx, a.order.vy);
            const bool there = way <= a.order.radius + .3 && (a.order.kind != driving_orders::Kind::Follow || pace < .5);
            if (there || a.order.kind == driving_orders::Kind::Wait) { if (there) Drop(); c.ok = true; c.brake = true; c.bearing = a.body.heading; c.z = Height(a, air); if (air && a.order.travel != driving_orders::Travel::Air && std::isfinite(a.ground) && (a.order.kind == driving_orders::Kind::Wait || a.order.z - a.ground < 4)) c.z = a.ground + .3; c.air = air; c.done = there && !(air && std::isfinite(a.ground) && a.body.z - a.ground > 4.0); c.wait = steering_command::Wait::Order; c.why = lim.hold ? lim.hold : "arrived"; last = c; return c; }
            if (a.order.kind == driving_orders::Kind::Follow) lim.want = std::min(lim.want, std::max(1.5, pace + .5 * (way - a.order.radius)));
            if (!onOwn && !wantWhy) wantWhy = "needs_a_line";
            if (onOwn) { Pass(); c = steering_command::Drive(own, boxes, a.body, can, lim, ownMem); if (!own.whole && !wantWhy && c.left < std::max(12.0, 1.5 * std::fabs(a.body.speed) + 8)) wantWhy = "the_line_runs_out"; if (c.done && !wantWhy) { wantWhy = "the_line_ended"; } }
            else { c.ok = true; c.brake = true; c.bearing = a.body.heading; c.z = Height(a, air); c.air = air; c.wait = steering_command::Wait::Line; c.why = failed ? failed : "makes_its_line"; }
        }
        Judge(a, c, road, air); if (asked) wantWhy = nullptr; droveOwn = onOwn;
        if (wantWhy) Request(a, launch, road, air, c);
        last = c; return c;
    }

private:
    struct MotionFeedback { path_planner::Box box; double until = 0; };
    driving_orders::Order order; steering_command::Memory roadMem, ownMem; std::vector<path_planner::Box> boxes; std::vector<MotionFeedback> felt; std::vector<std::pair<path_planner::Box, double>> over;
    std::shared_ptr<Mail> mail = std::make_shared<Mail>(); std::uint64_t serial = 0; double at = -1, blindSince = -1, asked_ = -1, shutSince = -1, carSince = -1, stuckAt = -1e9, turnAt = -1, flewAt = -1; const char* failed = nullptr; const char* askedWhy = ""; bool askedAir = false, droveOwn = false; double partBest = 1e18;  // how near the goal a part-way wheels line has got

    void Drop() { onOwn = false; own = {}; ownMem.Reset(); wantWhy = nullptr; if (asked) { ++serial; asked = false; } }
    // On its own line a car or person that just stands is a solid to keep clear of, not somebody to queue behind.
    void Pass() { for (auto& b : boxes) if (b.waits && !b.moving && !b.queued) b.waits = false; }
    bool BackingNow() const { return onOwn && ownMem.leg < int(own.legs.size()) && own.legs[ownMem.leg].dir < 0; }
    path_planner::Piece OwnPiece() const { return last.piece; }
    double Height(const PlanRequest& a, bool air) const { double z = a.body.z; if (air && a.floor) { double f; if (a.floor(a.body.x, a.body.y, f)) z = std::max(z, f + a.clear); } return z; }
    // On its own line back to the road a stop line still counts, measured on the road.
    steering_command::Limits Own(steering_command::Limits l, const PlanRequest& a) const { if (last.piece != path_planner::Piece::Lane) l.want = std::min(l.want, 6.0); if (last.piece != path_planner::Piece::Lane && a.stopAt > 3) l.stopAt = -1; return l; }
    // The real turning circle: what the nose did against what was asked at a clear turn (part 6 corrects part 5).
    void Learn(const PlanRequest& a) {
        const double v = std::fabs(a.body.speed), asks = std::fabs(last.curvature); if (!a.physical || !a.onWheels || v < .9 || v > 6 || !std::isfinite(a.yawRate) || asks < .8 * a.can.turn * turnShare) { turnAt = -1; return; }
        if (turnAt < 0) { turnAt = a.now; return; } if (a.now - turnAt < .5) return;
        const double real = std::fabs(a.yawRate) / v / a.can.turn; turnShare = std::clamp(turnShare + .1 * (std::clamp(real, rules::minTurnShare, 1.0) - turnShare), rules::minTurnShare, 1.0);
    }
    void Take(const PlanRequest& a) {
        if (!asked) return; path_planner::Made m; { std::lock_guard lk(mail->lock); if (!mail->ready || mail->serial != serial) return; m = std::move(mail->made); mail->ready = false; }
        asked = false;  // wheels that get only part of the way drive that part and look again; the air only where they get no nearer
        if (m.ok && !askedAir && a.order.kind != driving_orders::Kind::FollowRoute) {  // another part-way line must end nearer than the last one, else it is going back and forth
            if (!m.part) partBest = 1e18;
            else { const double left = std::hypot(a.order.x - m.line.p.back().x, a.order.y - m.line.p.back().y); if (left > partBest - 3) { m.ok = false; m.why = "no_nearer_on_wheels"; } else partBest = left; } }
        told = { true, askedWhy, m.why, m.visits };
        if (m.ok) { own = std::move(m.line); ownMem.Reset(); onOwn = true; droveOwn = false; wantWhy = nullptr; failed = nullptr; ++lines; flying = askedAir; if (askedAir) flewAt = a.now; shutSince = carSince = -1; return; }
        failed = m.why;
        // It takes off from a stand, its ground stretch driven first.
        if (!askedAir && a.order.travel == driving_orders::Travel::Either && a.order.kind != driving_orders::Kind::FollowRoute && !(onOwn && std::fabs(a.body.speed) > .4)) { flying = true; asked_ = -1; wantWhy = "wheels_have_no_way"; }  // the air, where it may
    }
    // Part 6's answer and the driver's own: is a new line due?
    void Judge(const PlanRequest& a, const Command& c, bool road, bool air) {
        using namespace rules; if (!a.physical) return;
        const bool still = std::fabs(a.body.speed) < .4;
        if (c.wait == steering_command::Wait::Solid && still) { if (shutSince < 0) shutSince = a.now; } else shutSince = -1;
        const bool queue = c.leader && std::any_of(boxes.begin(), boxes.end(), [&](const auto& b) { return b.owner == c.leader && b.queued; });
        if (c.wait == steering_command::Wait::Car && still && c.speed < .3 && !queue) { if (carSince < 0) carSince = a.now; } else carSince = -1;
        if (c.lost && onOwn && !wantWhy) wantWhy = "left_its_line";
        if (shutSince >= 0 && a.now - shutSince > shutFor && !wantWhy && !(road && air)) wantWhy = "the_way_is_shut";
        if (carSince >= 0 && a.now - carSince > carShutFor && !wantWhy && !air && (!road || a.roomLeft + a.roomRight > 4 * a.body.size.halfWidth + 1.5)) wantWhy = "the_car_ahead_does_not_go";
        if (a.stuck && a.now - stuckAt > 4 && c.speed > .3) {  // told to go and standing: something is there that nobody saw
            stuckAt = a.now; const double h = a.body.heading + (c.reverse ? path_planner::kPi : 0), d = a.body.size.halfLength + .45;
            MotionFeedback f; f.box.x = a.body.x + std::sin(h) * d; f.box.y = a.body.y + std::cos(h) * d; f.box.heading = h; f.box.halfWidth = a.body.size.halfWidth + .4; f.box.halfLength = .2; f.box.base = a.body.z; f.box.top = a.body.z + 1.5; f.box.what = "felt"; f.until = a.now + feltFor;
            for (auto& o : felt) if (std::hypot(o.box.x - f.box.x, o.box.y - f.box.y) < 3.5) { o.box.halfWidth = std::min(4.0, o.box.halfWidth + 1.0); f.box.halfWidth = std::max(f.box.halfWidth, o.box.halfWidth); o.until = f.until; }  // touched again: it is wider than thought
            felt.push_back(f);
            wantWhy = "told_to_go_and_does_not_move"; asked_ = -1;
        }
    }
    void Request(const PlanRequest& a, const Launch& launch, bool road, bool air, const Command& c) {
        using namespace rules; if (asked || !a.physical || (road && air) || (a.order.hold && a.order.kind != driving_orders::Kind::FollowRoute)) return;
        if (asked_ >= 0 && a.now - asked_ < (failed ? retry : .5)) return;
        if (!road && flying && a.order.travel == driving_orders::Travel::Either && flewAt >= 0 && a.now - flewAt > 12) { flying = air = false; flewAt = -1; }  // try the ground again
        Job j; j.mail = mail; j.serial = ++serial; auto& t = j.task; t.from = { a.body.x, a.body.y, a.body.z, a.body.heading }; t.size = a.body.size; t.air = air; t.spin = air; t.clear = a.clear;
        t.turn = (air ? .3 : a.can.turn * turnShare) * .88; t.floor = a.floor; t.ground = a.ground; t.boxes = boxes;
        for (auto& b : t.boxes) if (b.moving && std::hypot(b.vx, b.vy) < .5) b.moving = false;
        if (road) { t.turnRound = !std::strcmp(a.order.why, "goal_road"); t.toRoad = true; t.road = *a.road; t.roomLeft = a.roomLeft; t.roomRight = a.roomRight; const auto at_ = path_planner::Project(*a.road, a.road->legs.front(), a.body.x, a.body.y, a.body.z);
            t.roadFrom = at_.s + 2; const double past = !felt.empty() ? 2.0 : onOwn ? -1 : c.blockAt >= 0 ? c.blockAt : c.wait == steering_command::Wait::Car ? std::max(0.0, c.gap) : -1; if (past >= 0) t.roadFrom = at_.s + past + 2 * a.body.size.halfLength + 4; }
        else { t.gx = a.order.x; t.gy = a.order.y; t.gz = a.order.z; t.radius = a.order.radius; t.stop = a.order.kind != driving_orders::Kind::Follow; }
        askedWhy = wantWhy; askedAir = air; if (!launch(std::move(j))) { --serial; return; } asked = true; asked_ = a.now; wantWhy = nullptr;
    }
    // Flying the road: what cannot be passed beside is passed over.
    void Over(const PlanRequest& a, const steering_command::Can& can, const steering_command::Limits& lim, Command& c) {
        if (c.blockAt >= 0 && c.blockBox >= 0) { for (const auto& b : boxes) if (b.index == c.blockBox && b.top - a.body.z < 25) { if (std::none_of(over.begin(), over.end(), [&](const auto& o) { return std::hypot(o.first.x - b.x, o.first.y - b.y) < 1; })) over.push_back({ b, a.now + 12 }); break; } }
        std::erase_if(over, [&](const auto& o) { return a.now > o.second; }); if (over.empty()) return;
        Line up = *a.road; for (auto& p : up.p) for (const auto& [b, until] : over) if (std::hypot(p.x - b.x, p.y - b.y) < std::hypot(b.halfWidth, b.halfLength) + a.body.size.halfLength + 4) p.z = std::max(p.z, b.top + 1.0);
        steering_command::Memory mem; c = steering_command::Drive(up, boxes, a.body, can, lim, mem);
    }
};

// Does a standing car stand in a queue? It does when it waits for a stop line, a hold or its turn, or behind a car that itself waits for the one
// ahead of it. `of` gives a car's last command (null: not one of ours, or old). A ring of cars waiting for each other is no queue.
template <class Of> bool Queues(std::uint32_t car, Of&& of) {
    const Command* c = of(car); if (!c || c->speed >= .3) return false;
    if (c->wait == steering_command::Wait::Order) return !c->done && c->why && std::strcmp(c->why, "no_driver_in_the_seat") != 0 && std::strcmp(c->why, "the_route_ends_here") != 0;
    if (c->wait != steering_command::Wait::Car) return false;
    std::uint32_t at = c->leader; for (int i = 0; i < 64 && at; ++i) { if (at == car) return false; const Command* o = of(at); if (!o || o->wait != steering_command::Wait::Car) return i > 0 || (o && Queues(at, of)); at = o->leader; }
    return false;
}

// World's shapes as the one kind of box both the line maker and the driver use: one rule for what is in the way.
template <class Allowed> void Boxes(const std::vector<planworld::Shape>& shapes, double now, Allowed&& allowed, std::vector<path_planner::Box>& out) {
    out.clear();
    for (int i = 0; i < int(shapes.size()); ++i) { const auto& s = shapes[i]; using planworld::Source;
        if (s.unmeasured || s.expires < now || allowed(s)) continue;
        const bool car = s.source == Source::Vehicle, person = s.source == Source::Person, user = car || person;
        if (!user && !s.hazardMark && (!s.mayStop || s.source == Source::Ground || !(s.source == Source::Box || s.source == Source::Radar || s.source == Source::Contact || s.source == Source::Survey || s.support >= 2))) continue;
        path_planner::Box b; b.x = s.centre.x; b.y = s.centre.y; b.heading = s.heading; b.halfWidth = std::max(.05, s.halfWidth); b.halfLength = std::max(.05, s.halfLength);
        b.base = planworld::Base(s); b.top = std::max(planworld::Top(s), user ? b.base + .8 : b.base); b.owner = user ? s.owner : 0; b.index = i; b.person = person; b.mark = s.hazardMark;
        if (user) { b.moving = planworld::Moving(s); b.vx = s.velocity.x; b.vy = s.velocity.y; b.waits = !b.moving && !s.steerRound; b.queued = s.queued; }
        b.room = person ? centrewell::margin::kPerson : car ? centrewell::margin::kVehicle : s.hazardMark ? centrewell::margin::kHazardBox : s.source == Source::Box ? centrewell::margin::kGameBox : centrewell::margin::kSensor;
        b.what = person ? "person" : car ? "vehicle" : s.hazardMark ? "hazard_box" : "solid"; out.push_back(b);
    }
}
}
