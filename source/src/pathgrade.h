// A ground path never climbs faster than a road does (2026-12-24: a route point 1.7 m up over 1 m of run made cars leave the
// ground at a bend). Only rises are cut; descents and the first point (the car itself) are left alone.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
namespace pathgrade {
inline constexpr double kDriveRise = 0.6;  // about 31 degrees: above the steepest road slope in the shipped routes
template <class Points>
inline void LimitRise(Points& p, double grade = kDriveRise) {
    for (std::size_t i = 2; i < p.size(); ++i) p[i].z = std::min(p[i].z, p[i - 1].z + grade * std::hypot(p[i].x - p[i - 1].x, p[i].y - p[i - 1].y));
    for (std::size_t i = p.size() > 1 ? p.size() - 1 : 0; i-- > 1;) p[i].z = std::min(p[i].z, p[i + 1].z + grade * std::hypot(p[i + 1].x - p[i].x, p[i + 1].y - p[i].y));
}
}
