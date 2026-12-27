#pragma once
#include <algorithm>
#include <cstdint>

namespace healthlogic {
// A quiet interval starts after combat, not merely after the last successful hit.
// Clamp the healing interval to time actually spent beyond the quiet deadline.
inline double RepairSeconds(std::uint64_t now, std::uint64_t previous, std::uint64_t quietSince,
                            std::uint64_t delay, bool busy) {
    if (busy || !previous || now <= previous || now < quietSince || now - quietSince <= delay) return 0;
    const auto start = std::max(previous, quietSince + delay);
    return double(now - start) / 1000.0;
}
// A car with its model and no chassis is unhealthy (2026-12-26 run: your car, called to you after unloading, never got one back).
// Health waits for the game's own attach, then asks for a rebuild a few times; a chassis seen (or the model gone) starts afresh.
// The other bad states a car can be in (2026-12-26 runs), each with how long it must last, how often to retry and how many times.
enum class Ail : int { PositionLeft, StoppedUnloaded, DriverApart, Tipped, Count };
inline const char* Name(Ail a) { static const char* n[] = { "position_left_behind", "stopped_unloaded", "driver_apart", "tipped" }; return int(a) < int(Ail::Count) ? n[int(a)] : "?"; }
struct AilRule { std::uint64_t waitMs, retryMs; int tries; };  // tries 0 = as long as it lasts
inline constexpr AilRule kAilRules[] = { { 3000, 5000, 0 }, { 15000, 5000, 0 }, { 3000, 5000, 6 }, { 5000, 15000, 3 } };
struct AilCare { std::uint64_t since = 0, askedAt = 0; int tries = 0; };
inline bool RecoveryDue(AilCare& c, Ail a, bool sick, std::uint64_t now) {
    if (!sick) { c = {}; return false; }
    if (!c.since) { c.since = now; return false; }
    const AilRule& r = kAilRules[int(a)];
    if ((r.tries && c.tries >= r.tries) || now - c.since < r.waitMs || (c.askedAt && now - c.askedAt < r.retryMs)) return false;
    c.askedAt = now; ++c.tries;
    return true;
}
inline constexpr std::uint64_t kChassisWaitMs = 5000, kChassisRetryMs = 15000;
inline constexpr int kChassisTries = 3;
struct ChassisCare { std::uint64_t missingSince = 0, askedAt = 0; int tries = 0; };
inline bool ChassisDue(ChassisCare& c, bool hasModel, bool hasChassis, std::uint64_t now) {
    if (!hasModel || hasChassis) { c = {}; return false; }
    if (!c.missingSince) { c.missingSince = now; return false; }
    if (c.tries >= kChassisTries || now - c.missingSince < kChassisWaitMs || (c.askedAt && now - c.askedAt < kChassisRetryMs)) return false;
    c.askedAt = now; ++c.tries;
    return true;
}
}
