#pragma once
// Saved pairs the game has not given back yet (2026-12-24), pure parts (tests/traffic_rules_test.cpp). Owner: the Census (generator.cpp).
// The game does not build a saved, non-persistent vehicle in an unloaded cell at load: it keeps it for that cell and builds it when the
// cell loads (FUN_14181b8e0 -> FUN_1418570b0). So a failed lookup means "not yet", and only the player having stood where the vehicle
// was saved proves it is gone.
#include <cstddef>
#include <cwchar>
#include <map>
#include <string>
#include <utility>
#include <vector>
namespace savedowed
{
    // Positions are rewritten every few seconds, so a moving vehicle can have been saved a little past its last one: the near reach
    // stays well inside the loaded cells.
    inline constexpr double kNearM = 100.0;
    inline constexpr unsigned long long kProofMs = 30000, kStepCapMs = 6000;
    // Adds play time spent near the place; leaving, or any cover, starts again. True: the game has had its chance to build it.
    inline bool NearProof(bool play, double distanceM, unsigned long long dt, unsigned long long& nearMs) {
        if (!play || !(distanceM <= kNearM)) { nearMs = 0; return false; }
        nearMs += dt < kStepCapMs ? dt : kStepCapMs;
        return nearMs >= kProofMs;
    }

    struct Facts {
        bool vehicle = false, vehicleUsable = false, vehicleActor = false, baseOk = false, busy = false;
        bool driver = false, driverUsable = false, driverActor = false, driverDead = false, aboard = false;
        bool surplus = false, proven = false;
    };
    enum class Find { Wait, Take, TakeVehicle, Forget };
    inline Find Decide(const Facts& f) {
        if (!f.vehicle) return f.proven ? Find::Forget : Find::Wait;
        if (f.vehicleActor || !f.baseOk) return Find::Forget;            // the id names something else now
        if (!f.vehicleUsable) return f.proven ? Find::Forget : Find::Wait;
        if (f.busy) return Find::Wait;
        // The car is the unit (rail-first): a found car is taken back at once, whatever its driver is doing.
        const bool person = f.driver && f.driverActor;
        if (person && f.driverDead && !f.surplus) return Find::Forget;   // the world's doing: the vehicle stays the world's
        if (person && f.driverUsable && !f.driverDead && f.aboard) return Find::Take;
        if (!f.surplus && !f.driver) return Find::Take;                   // a driver not built yet is waited for on the car
        return Find::TakeVehicle;                                        // an unlinked actor may belong to the world now
    }

    // One place is held for each owed record: its own key's place first, else the first free one. -1: no place (more saved than wanted).
    inline std::vector<int> AssignPlaces(const std::vector<std::wstring>& records, const std::vector<bool>& owed,
                                         const std::vector<std::wstring>& places, std::vector<bool> free) {
        std::vector<int> out(records.size(), -1);
        for (std::size_t r = 0; r < records.size(); ++r)
            if (owed[r])
                for (std::size_t i = 0; i < places.size(); ++i)
                    if (free[i] && places[i] == records[r]) { out[r] = int(i); free[i] = false; break; }
        std::size_t next = 0;
        for (std::size_t r = 0; r < records.size(); ++r) {
            if (!owed[r] || out[r] >= 0) continue;
            while (next < free.size() && !free[next]) ++next;
            if (next == free.size()) break;
            out[r] = int(next); free[next] = false;
        }
        return out;
    }

    // trafficpool.ini key `saved_at`: "vehicle x y, ..." (id hex, whole metres). Additive: older versions never read it.
    using Places = std::map<unsigned, std::pair<double, double>>;
    inline std::wstring FormatPlaces(const Places& places) {
        std::wstring out;
        for (const auto& [id, at] : places) {
            wchar_t b[64];
            std::swprintf(b, 64, L"%s%08X %.0f %.0f", out.empty() ? L"" : L", ", id, at.first, at.second);
            out += b;
        }
        return out;
    }
    inline Places ParsePlaces(const wchar_t* c) {
        Places out;
        while (c && *c) {
            unsigned id = 0; double x = 0, y = 0;
            if (std::swscanf(c, L"%x %lf %lf", &id, &x, &y) != 3) break;
            out[id] = {x, y};
            const auto comma = std::wcschr(c, L',');
            c = comma ? comma + 1 : nullptr;
        }
        return out;
    }
}
