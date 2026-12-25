// Feedback batch 1 R (2026-12-19): move receipts (src/stepreceipt.h). The placement in-flight table (P) went with far dispatch (simple traffic step 1).
// Offline logic only: never proof of behaviour in game.
#include "stepreceipt.h"
#include <cstdio>
static int failed = 0, checks = 0;
static void Check(bool ok, const char* what) { ++checks; std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++failed; }
int main() {
    using stepreceipt::Receipt;
    stepreceipt::Table t;
    const auto s1 = t.Issue(7, 1000);
    Check(s1 != 0, "R serial is never 0");
    Check(t.Of(7, s1, 1010, true) == Receipt::Pending, "R queued move is pending");
    t.Resolve(7, s1, true);
    Check(t.Of(7, s1, 1020, true) == Receipt::Landed, "R written reference lands");
    t.Resolve(7, s1, false);
    Check(t.Of(7, s1, 1030, true) == Receipt::Landed, "R a later drop cannot undo a landed move");
    const auto s2 = t.Issue(7, 2000);
    t.Resolve(7, s1, false);
    Check(t.Of(7, s2, 2010, true) == Receipt::Pending, "R a stale result cannot finish a newer move");
    Check(t.Of(7, s1, 2010, true) == Receipt::None, "R the replaced serial reads None");
    t.Resolve(7, s2, false);
    Check(t.Of(7, s2, 2020, true) == Receipt::Dropped, "R dropped move reads Dropped");
    const auto s3 = t.Issue(9, 3000);
    bool lost = false;
    Check(t.Of(9, s3, 3000 + stepreceipt::kLostMs + 500, false, &lost) == Receipt::Pending && !lost, "R paused time never ages a receipt");
    Check(t.Of(9, s3, 3000 + stepreceipt::kLostMs + 600, true) == Receipt::Pending, "R play time counts from the last look");
    t.Of(9, s3, 3000 + stepreceipt::kLostMs + 1500, true);
    Check(t.Of(9, s3, 3000 + 2 * stepreceipt::kLostMs + 1600, true, &lost) == Receipt::Dropped && lost, "R pending past kLostMs of play time is lost");
    t.Resolve(9, s3, true);
    Check(t.Of(9, s3, 9000, true) == Receipt::Dropped, "R a late landing does not revive a lost move");
    t.Resolve(5, 0, true);
    Check(t.Of(5, 0, 9000, true) == Receipt::None, "R serial 0 (SyncOne crossing) has no receipt");
    t.Reset();
    Check(t.Of(7, s2, 9000, true) == Receipt::None, "R reset clears every receipt");

    std::printf("%d/%d passed\n", checks - failed, checks);
    return failed ? 1 : 0;
}
