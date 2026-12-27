#pragma once
// The height a car is compared with its road line at. A drawn line can run metres above or below the ground the cars drive on (the foot of the ring
// road's ramp: 4 to 14 m). Taken as it is, that height made a car that drove correctly "displaced": its trip went back to joining, the join never
// ended (it wants less than 3 m), and the other arm of the hairpin could be the nearer one (run of 2026-12-26 21:31: 6 cars turned round there, 3 of
// 17 got through). So: a car that stands on real ground beside its line is on its line, unless the road has a deck of its own at the line's height
// (then it is under a bridge, or fell). Only where the road is driven. Pure; test: tests/keel_foot_test.cpp.
#include "trafficroute.h"

namespace road_elevation {
namespace rules { constexpr double close = 2.0, deck = 2.0, beside = 6.0; }  // m: no difference to speak of; a surface this near the line is its deck; this far aside at most
// ground(x, y, z, within, found): is a surface known within `within` m of height z there?
template <class Ground> double OnLine(const trafficroute::Line& l, const trafficroute::Trip& t, bool driven, double x, double y, double z, Ground&& ground) {
    if (!driven || l.error || t.lane < 0 || std::size_t(t.lane) >= l.lane.size() || l.lane[t.lane].size() < 2 || !std::isfinite(x + y + z)) return z;
    if (t.leg != trafficroute::Leg::Follow && t.leg != trafficroute::Leg::Join) return z;
    const auto p = trafficroute::At(l, t.lane, t.uKnown ? t.lastU : trafficroute::Nearest(l, t.lane, x, y));
    if (std::fabs(z - p.z) < rules::close || std::hypot(x - p.x, y - p.y) > rules::beside) return z;
    double f = 0; if (ground(p.x, p.y, p.z, rules::deck, f)) return z;           // the line has its own deck: the height counts
    return ground(x, y, z, rules::deck, f) ? p.z : z;                             // in the air or nothing known under it: the height counts
}
}
