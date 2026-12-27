#pragma once
// One update's reading of a lane car : the Frame World fills, the line point, and the field
// tests World uses on shapes. Types and pure tests only, no decision. Moved out of the old plan runner (planrun.h, removed 2026-11-14,
// kept outside FVO in fvo-removed-20261114/deciders); names kept so health and logs read the same.
#include "fieldbox.h"
#include "fieldslice.h"
#include "planrules.h"
#include "planworld.h"
#include "spottest.h"
#include <limits>

namespace planrun {
using planbranch::Branch; using planbranch::Family; using planbranch::kSamples; using planbranch::kStep;
using planworld::Shape; using planworld::Verdict;

struct LinePoint { double x = 0, y = 0, z = 0, yaw = 0; };

struct Frame {  // only what somebody reads
    double now = 0, lateral = 0, want = 10, brake = 6, topSpeed = 20, lineEnd = 1e9, goalDistance = 1e9;
    planworld::Car car;
    fieldslice::Slice slice;   // World's own record of this car's ray volume
    const char* wantWhy = "";  // why `want` is below the car's top speed; empty: it is not
    planbranch::Lanes lanes;
    const fieldbox::Box* field = nullptr; int fieldCount = 0; bool contained = false;  // the field boxes round the car
};

// Fix B (2026-11-07): how sure World is of a shape. Ray hits are sure when enough of them agree (Shape.support, counted by World), the
// surface normal is known and the hit is fresh; other sources (boxes, vehicles, people, contacts) are always sure.
inline bool Sure(const Shape& s, double now) {
    if (s.source != planworld::Source::Ray) return true;
    return s.support >= planbranch::rules::confirmHits && s.haveNormal && now - s.seenAt <= planbranch::rules::freshHit;
}

inline bool ProjectionInRoute(const Shape& s, double t, const Frame& f, const planworld::Projection& q) {
    if (t <= 0 || !f.contained || !f.field || f.fieldCount <= 0) return true;
    const auto& at = q.at;
    const double reach = std::max(s.halfWidth, s.halfLength) + q.margin;
    for (int k = 0; k < f.fieldCount; ++k) if (fieldbox::Contains(f.field[k], { at.x, at.y, at.z }, reach)) return true;
    return false;
}
inline bool ProjectionInRoute(const Shape& s, double t, const Frame& f) {
    return ProjectionInRoute(s, t, f, planworld::Project(s, t));
}
inline bool SolidAllowed(const Shape& s, const Frame& f) {
    if (s.hazardMark) return false;  // a hazard box is a mark, not a structure the route runs through
    if (s.source != planworld::Source::Ray && s.source != planworld::Source::Box && s.source != planworld::Source::Ground && s.source != planworld::Source::Survey && s.source != planworld::Source::Volume && s.source != planworld::Source::Radar) return false;
    for (int k = 0; k < f.fieldCount && f.field; ++k) if (f.field[k].solids && fieldbox::Contains(f.field[k], { s.centre.x, s.centre.y, s.centre.z }, .5)) return true;
    return false;
}
// Real distance travelled along the road (the lane window's station restarts with each window); a jump is a move, not travel.
struct Odometer {
    bool have = false; double x = 0, y = 0, distance = 0;
    double Step(double nx, double ny, double yaw) {
        if (have) { const double dx = nx - x, dy = ny - y; if (std::hypot(dx, dy) < 30) distance += dx * std::sin(yaw) + dy * std::cos(yaw); }
        have = true; x = nx; y = ny; return distance;
    }
};
}
