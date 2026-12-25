#pragma once
#ifndef FVO_RELEASE
#include <array>
#include "fvolimits.h"
namespace renderwatch {
struct Pair {unsigned car{},driver{};bool operator==(const Pair&)const=default;};
struct Roster {std::array<Pair,fvolimits::kVehicles> rows{};unsigned size{};};
void Install();
bool Enabled();
void Reset();
void Frame(unsigned world,const Roster& roster);
}
#endif
