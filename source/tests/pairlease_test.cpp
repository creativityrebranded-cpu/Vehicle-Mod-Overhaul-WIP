// Pair lifecycle Phase A (2026-12-19): the motion lease policy. Simple traffic step 1: the lease is the birth hold alone
// (far dispatch, its claim table and the held-move watch are gone). Offline logic only: never proof of behaviour in game.
#include "pairlease_policy.h"
#include <cstdio>
#include <string_view>
static int failed = 0, checks = 0;
static void Check(bool ok, const char* what) { ++checks; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++failed; }

int main() {
    using namespace pairlease;
    // A1: one answer for every mover
    Check(Decide(false).allow && Decide(false).why == Why::Released, "A1 released pair may move");
    Check(!Decide(true).allow && Decide(true).why == Why::BirthHold, "A1 birth hold refuses");
    Check(std::string_view(Name(Why::BirthHold)) == "birth_hold" && std::string_view(Name(Why::Released)) == "released", "A1 names");
    Check(kHeldDrive.steer == 0 && kHeldDrive.accel == 0 && kHeldDrive.brake == 1 && !kHeldDrive.boost && !kHeldDrive.vertical, "A2 held drive is neutral with full brake");
    // A6
    Check(SpotCurrent(3, 3) && !SpotCurrent(2, 3), "A6 spot evidence only for its own placement");
    // C4: retiring pair hides together or waits
    Check(DecidePairHide(false, false, false, false) == PairHide::Single, "C4 no partner: single hide");
    Check(DecidePairHide(true, true, false, false) == PairHide::Single, "C4 partner already gone or hidden: single");
    Check(DecidePairHide(true, false, false, false) == PairHide::Wait, "C4 partner not wanted hidden yet: wait");
    Check(DecidePairHide(true, false, true, true) == PairHide::Wait, "C4 partner job in flight: wait");
    Check(DecidePairHide(true, false, true, false) == PairHide::Together, "C4 both ready: one job");
    std::printf("%d/%d passed\n", checks - failed, checks);
    return failed ? 1 : 0;
}
