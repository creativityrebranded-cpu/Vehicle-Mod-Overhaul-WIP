#pragma once

#include "fleetrail_api.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <vector>

namespace fleetrail {
// Actuator admission only. A queued far placement still owns this reference
// until physics consumes it, even if 3D or the pilot binding is between frames.
// Limit visible reference-only travel from the observed pose, including reprojection and late jobs.
inline double VisualStep(double distance,double speed,double dt) {
    if (!std::isfinite(distance)||!std::isfinite(speed)||!std::isfinite(dt)||dt<=0||speed<=0||distance<=0) return 0.0;
    return std::min(1.0,std::min(2.0,speed*std::min(dt,0.10))/distance);
}
inline constexpr bool PilotBudgetMayYield(int served,int overflowServed) {
    return served>=2 && overflowServed>0;
}
inline constexpr bool WaitingForPlacement(bool npc,bool birthHeld) {
    return npc && birthHeld;
}
inline constexpr bool MayCarryVirtual(bool npc, bool birthHeld, bool proving, bool stepping, bool bodyInScene) {
    return npc && !birthHeld && !proving && !stepping && !bodyInScene;
}

// Reference: outside the attached cells the engine drops the body and stops stepping the car, so the rail moves its
// reference (and seated driver) along the path instead. Reported to the add-on as Rail (2): the core owns its motion.
enum class Mode { Auto = 1, Rail = 2, Awaiting = 3, Reference = 4 };

// Soft switching between autopilot and the rail.
//  - The manager uses simtier::Decide for distance hysteresis. ExitAhead is diagnostic.
//  - Entry blend: the rail starts from the car's actual offset and speed and eases onto its line over kBlendSeconds.
//  - Exit ramp: for kRampMs after the rail hands back, autopilot's commanded speed may rise only kRampAccel m/s^2
//    above the rail's last speed. Braking is never limited.
namespace rules {
constexpr double kExitAheadMin = 30.0, kExitAheadMax = 80.0, kExitAheadSeconds = 2.5;
constexpr double kBlendSeconds = 1.0, kMaxBlendOffset = 6.0;
constexpr double kAccel = 2.5, kDecel = 4.0;        // m/s^2: rail speed changes
constexpr double kLateralAccel = 3.0;               // m/s^2: rail corner speed
constexpr double kCornerChord = 8.0;                // m: half chord used to measure a bend
constexpr unsigned long long kRampMs = 1500;
constexpr double kRampAccel = 2.5;
constexpr unsigned long long kReferenceStepMs = 250;  // how often a reference-mode car is moved
}

inline double ExitAhead(double speed)
{
    return std::clamp(speed * rules::kExitAheadSeconds, rules::kExitAheadMin, rules::kExitAheadMax);
}

// Relative movement (2026-12-24, the user: a car is moved from where it is, never put somewhere it can be seen leaving): the
// gap between the car and its line closes at no more than kEaseRate, however large it is.
constexpr double kEaseRate = 2.0;  // m/s
inline double EaseSeconds(double metres) { return std::max(rules::kBlendSeconds, 1.5 * metres / kEaseRate); }  // smoothstep's peak rate
inline FvoFleetRailPoint Eased(const FvoFleetRailPoint& offset, double dt)
{
    const double length = std::hypot(offset.x, offset.y, offset.z), left = length - kEaseRate * std::max(0.0, dt);
    if (!(left > 0.0)) return {};
    const double k = left / length;
    return {offset.x * k, offset.y * k, offset.z * k};
}

// One actuator with a distance share (2026-12-24, the user: where both are possible both work toward the same result, and one's
// part scales with distance to zero, so no switching point is ever seen). Share is the physics part: 1 pure physics, 0 pure rail.
// After any loading screen the rail has every car with a body for this long, then hands to distance's share over the ramp.
inline constexpr unsigned long long kLoadHoldMs = 3000, kLoadRampMs = 3000;
inline double LoadShare(unsigned long long loadedAt, unsigned long long now) {
    if (!loadedAt || now >= loadedAt + kLoadHoldMs + kLoadRampMs) return 1.0;
    return now <= loadedAt + kLoadHoldMs ? 0.0 : double(now - loadedAt - kLoadHoldMs) / double(kLoadRampMs);
}
constexpr double kShareNear = 140.0, kShareFar = 160.0;  // m; kShareFar is as far as colliders are counted on
constexpr double kShareRate = 1.0;                       // per second: the fastest the share changes, when a side drops out
inline double PhysicsShare(double metres)
{
    if (!std::isfinite(metres)) return 1.0;
    return std::clamp((kShareFar - metres) / (kShareFar - kShareNear), 0.0, 1.0);
}
inline double ShareToward(double share, double want, double dt)
{
    const double step = kShareRate * std::max(0.0, dt);
    return std::clamp(want, share - step, share + step);
}

// Output hysteresis (2026-12-24, the user): small differences are left to physics. A correction starts past `on` and stops once
// back within `off`; the distance that sets the share only moves after the car has moved past its slack.
constexpr double kMissOn = 0.5, kMissOff = 0.2;    // m off the line
constexpr double kSpeedOn = 1.0, kSpeedOff = 0.3;  // m/s from the line's speed
constexpr double kShareSlack = 2.5;                // m each way
inline bool Correcting(bool was, double miss, double on, double off) { return std::abs(miss) > (was ? off : on); }
inline double Slacked(double held, double metres)
{
    if (!std::isfinite(metres)) return held;
    return held < 0.0 ? metres : std::clamp(held, metres - kShareSlack, metres + kShareSlack);
}

// 1 at the start of the entry blend, 0 once it is over (smoothstep).
inline double BlendWeight(double seconds, double total = rules::kBlendSeconds)
{
    const double t = std::clamp(seconds / total, 0.0, 1.0);
    return 1.0 - t * t * (3.0 - 2.0 * t);
}

inline double Approach(double speed, double want, double dt)
{
    if (!std::isfinite(want)) return speed;
    return want > speed ? std::min(want, speed + rules::kAccel * dt) : std::max(want, speed - rules::kDecel * dt);
}

// Autopilot's speed ceiling during the exit ramp; infinity once it is over.
inline double RampCap(double railSpeed, unsigned long long sinceHandoffMs)
{
    if (sinceHandoffMs >= rules::kRampMs) return std::numeric_limits<double>::infinity();
    return railSpeed + rules::kRampAccel * double(sinceHandoffMs) / 1000.0;
}

inline double Length(const FvoFleetRailPoint& a, const FvoFleetRailPoint& b)
{
    return std::hypot(b.x - a.x, b.y - a.y, b.z - a.z);
}

class Path {
public:
    static constexpr unsigned kMaxPoints = 128;

    bool Set(const FvoFleetRailPoint* input, unsigned count)
    {
        if (!input || count < 2 || count > kMaxPoints) return false;
        std::vector<Knot> next;
        next.reserve(count);
        for (unsigned i = 0; i < count; ++i) {
            const auto p = input[i];
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) return false;
            const double segment = next.empty() ? 0.0 : Length(next.back().p, p);
            if (!std::isfinite(segment)) return false;
            if (!next.empty() && segment < 0.01) continue;
            const double s = next.empty() ? 0.0 : next.back().s + segment;
            if (!std::isfinite(s)) return false;
            next.push_back({p, s});
        }
        if (next.size() < 2) return false;
        knots_.swap(next);
        return true;
    }

    bool Same(const Path& other) const
    {
        return std::equal(knots_.begin(), knots_.end(), other.knots_.begin(), other.knots_.end(),
            [](const Knot& a, const Knot& b) {
                return a.p.x == b.p.x && a.p.y == b.p.y && a.p.z == b.p.z;
            });
    }

    double End() const { return knots_.empty() ? 0.0 : knots_.back().s; }

    double Advance(double station, double metres) const
    {
        return std::clamp(station + metres, 0.0, End());
    }

    FvoFleetRailPoint At(double station) const
    {
        if (knots_.empty()) return {};
        const auto it = std::lower_bound(knots_.begin(), knots_.end(), station,
            [](const Knot& a, double s) { return a.s < s; });
        if (it == knots_.begin()) return it->p;
        if (it == knots_.end()) return knots_.back().p;
        const auto& a = *(it - 1);
        const auto& b = *it;
        return Interpolate(a.p, b.p, (station - a.s) / (b.s - a.s));
    }

    double Project(double x, double y, double z) const
    {
        const FvoFleetRailPoint position{x, y, z};
        double best = std::numeric_limits<double>::infinity();
        double station = 0;
        for (std::size_t i = 1; i < knots_.size(); ++i) {
            const auto& a = knots_[i - 1];
            const auto& b = knots_[i];
            const double segment = b.s - a.s;
            const double t = std::clamp(((x - a.p.x) * (b.p.x - a.p.x) +
                (y - a.p.y) * (b.p.y - a.p.y) + (z - a.p.z) * (b.p.z - a.p.z))
                / (segment * segment), 0.0, 1.0);
            const double d = Length(position, Interpolate(a.p, b.p, t));
            if (d < best) {
                best = d;
                station = a.s + t * segment;
            }
        }
        return station;
    }

    // The station nearest a point, searching only `window` metres each side of where the car last was (cost does not grow
    // with the route). Nothing within 10 m there: the whole line is searched.
    double ProjectNear(double x, double y, double z, double around, double window = 30.0) const
    {
        const FvoFleetRailPoint position{x, y, z};
        double best = std::numeric_limits<double>::infinity(), station = 0;
        auto it = std::lower_bound(knots_.begin(), knots_.end(), around - window, [](const Knot& a, double s) { return a.s < s; });
        if (it != knots_.begin()) --it;
        for (; it != knots_.end() && it + 1 != knots_.end() && it->s <= around + window; ++it) {
            const auto& a = *it;
            const auto& b = *(it + 1);
            const double segment = b.s - a.s;
            const double t = std::clamp(((x - a.p.x) * (b.p.x - a.p.x) + (y - a.p.y) * (b.p.y - a.p.y) +
                (z - a.p.z) * (b.p.z - a.p.z)) / (segment * segment), 0.0, 1.0);
            const double d = Length(position, Interpolate(a.p, b.p, t));
            if (d < best) { best = d; station = a.s + t * segment; }
        }
        return best <= 10.0 ? station : Project(x, y, z);
    }

    // The speed the rail may hold here: the lowest corner cap within 60 m, each relaxed by the braking
    // distance to it. Infinity on a straight.
    double CornerSpeed(double station) const
    {
        double best = std::numeric_limits<double>::infinity();
        if (knots_.size() < 3) return best;
        for (double d = 0.0; d <= 60.0; d += 5.0) {  // 5 m apart, so the 2 x kCornerChord window never skips a bend
            const double s = station + d;
            if (s > End()) break;
            const double r = Radius(At(std::max(0.0, s - rules::kCornerChord)), At(s),
                                    At(std::min(End(), s + rules::kCornerChord)));
            if (!std::isfinite(r)) continue;
            const double cap = std::sqrt(rules::kLateralAccel * std::max(r, 3.0));
            best = std::min(best, std::sqrt(cap * cap + 2.0 * rules::kDecel * d));
        }
        return best;
    }

    static double Radius(const FvoFleetRailPoint& a, const FvoFleetRailPoint& b, const FvoFleetRailPoint& c)
    {
        const double ab = std::hypot(b.x - a.x, b.y - a.y), bc = std::hypot(c.x - b.x, c.y - b.y),
                     ca = std::hypot(a.x - c.x, a.y - c.y);
        const double area2 = std::abs((b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x));
        if (!(area2 > 1e-6)) return std::numeric_limits<double>::infinity();
        return ab * bc * ca / (2.0 * area2);
    }

private:
    struct Knot { FvoFleetRailPoint p; double s; };
    std::vector<Knot> knots_;

    static FvoFleetRailPoint Interpolate(const FvoFleetRailPoint& a, const FvoFleetRailPoint& b, double t)
    {
        return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    }
};
}
