#pragma once
// Which follower each vehicle belongs to (2026-12-27, the user: "each follower gets a record of their own vehicles"; "keep rules
// friendly"). You give one by looking at it and tapping the follower button. Driving it does not take it back. A vehicle has one
// owner; one that is not listed is nobody's (yours as before). Saved with the game. Pure: tests/keel_button_test.cpp.
#include <cstdint>
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace follower_vehicle_owners
{
    struct Owners
    {
        std::vector<std::pair<std::uint32_t, std::uint32_t>> list;  // vehicle, follower
        std::uint32_t Of(std::uint32_t vehicle) const { for (const auto& e : list) if (e.first == vehicle) return e.second; return 0; }
        void Drop(std::uint32_t vehicle) { std::erase_if(list, [&](const auto& e) { return e.first == vehicle; }); }
        void Give(std::uint32_t vehicle, std::uint32_t follower) { Drop(vehicle); if (vehicle && follower) list.push_back({ vehicle, follower }); }
        void Rename(std::uint32_t from, std::uint32_t to) { for (auto& e : list) if (e.first == from) e.first = to; }  // the game renumbered it
        std::vector<std::uint32_t> Cars(std::uint32_t follower) const { std::vector<std::uint32_t> out; for (const auto& e : list) if (e.second == follower) out.push_back(e.first); return out; }
        std::string Save() const { std::string out; for (const auto& e : list) { char t[24]; std::snprintf(t, sizeof t, "%08X %08X\n", e.first, e.second); out += t; } return out; }
        void Load(const std::vector<std::string>& lines) { list.clear(); for (const auto& l : lines) { unsigned v = 0, n = 0; if (std::sscanf(l.c_str(), "%x %x", &v, &n) == 2) Give(v, n); } }
    };
}
