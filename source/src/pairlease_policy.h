#pragma once
// Pair lifecycle Phase A (2026-12-19, notes/PAIR_LIFECYCLE_REDESIGN_20261219.md, code plan A1/A6/A9).
// Pure policy: no engine headers, so the offline tests can include it.
// The motion lease answers one question for every writer: may this vehicle be moved by a controller now?
// A traffic pair is not released while its birth hold stands (simple traffic step 1: far placement is gone).
#include <cstdint>

namespace pairlease {
enum class Why : std::uint8_t { Released, BirthHold, Recovery };
struct Answer { bool allow = true; Why why = Why::Released; };

inline constexpr Answer Decide(bool birthHeld) {
    if (birthHeld) return { false, Why::BirthHold };
    return { true, Why::Released };
}
inline constexpr const char* Name(Why w) { return w==Why::Recovery?"residency_recovery":w == Why::BirthHold ? "birth_hold" : "released"; }

// The Controller's output while a pair is held: no steering, no throttle, full brake, no boost, no vertical.
struct HeldDrive { float steer = 0.0f, accel = 0.0f, brake = 1.0f; bool boost = false, vertical = false; };
inline constexpr HeldDrive kHeldDrive{};

// Spot evidence is valid only for the placement it measured.
inline constexpr bool SpotCurrent(std::uint32_t storedGen, std::uint32_t currentGen) { return storedGen == currentGen; }

// C4: a retiring half is sent with its partner only when the partner is wanted hidden, not in flight and not held by the camera;
// a partner already gone or hidden is not waited for.
enum class PairHide { Single, Together, Wait };
inline constexpr PairHide DecidePairHide(bool hasPartner, bool partnerDone, bool partnerWanted, bool partnerPending) {
    if (!hasPartner || partnerDone) return PairHide::Single;
    if (!partnerWanted || partnerPending) return PairHide::Wait;
    return PairHide::Together;
}
}
