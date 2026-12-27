// Who sits in a traffic car, from far to near: a stand-in until the real driver is there, and the real one asked for where he can be made.
// Runs the game's own rules: planowner.h (which cars), handoffledger.h (stand-in or not), traffic/spawnflow.h (when to ask).
#include "planowner.h"
#include "near_far_handoff.h"
#include "traffic/spawnflow.h"
#include <algorithm>
#include <cstdio>
static int bad = 0, done_ = 0;
#define CHECK(c, ...) do { ++done_; if (!(c)) { ++bad; std::printf("FAILED line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
int main() {
    using namespace planowner; static Table t; const auto car = [&](std::uint32_t id, Owner o, Life l, std::uint32_t driver) { t.Claim(id, o, trafficrank::Rank::Parked, -1, 1, "test"); if (o == Owner::Traffic) t.Traffic(id, driver, 0, 1, l, "test"); };
    car(1, Owner::Traffic, Life::Driving, 0); car(2, Owner::Traffic, Life::Driving, 77); car(3, Owner::Traffic, Life::Proving, 0); car(4, Owner::Traffic, Life::Recovering, 0);
    car(5, Owner::Traffic, Life::Born, 0); car(6, Owner::Traffic, Life::Broken, 0); car(7, Owner::Traffic, Life::Retiring, 0); car(8, Owner::Parked, Life::None, 0); car(9, Owner::Player, Life::None, 0);
    std::uint32_t ids[16]{}; const int n = t.TrafficCars(ids, 16); const auto has = [&](std::uint32_t id) { return std::find(ids, ids + n, id) != ids + n; };
    CHECK(has(1) && has(3) && has(4), "a car on the road without a driver is not listed"); CHECK(has(2), "nor one with"); for (std::uint32_t id : { 5u, 6u, 7u, 8u, 9u }) CHECK(!has(id), "car %u is listed", id); CHECK(t.TrafficCars(ids, 2) == 2, "more than asked for");
    // One car comes from 700 m to 20 m; the ground is loaded within 260 m, as in the 20:44 run. Before: only cars with a made driver were listed, asked by distance alone.
    for (int now = 0; now < 2; ++now) {
        double empty = 0, madeAt = -1, wait = 0; int refused = 0, fails = 0; bool real = false;
        for (double d = 700; d > 20; d -= 20 * .1) {
            const bool loaded = d < 260; wait -= .1;
            if (!real && wait <= 0 && (now ? spawnflow::AskForDriver(d, 400, loaded ? 1 : 0) : d <= 400)) { if (loaded) { real = true; madeAt = d; } else { ++refused; wait = 5 << std::min(fails++, 5); } }
            const bool listed = now ? true : real, someone = real || (listed && near_far_handoff::StandInShows(false, false, real)); if (!someone) empty += .1;
        }
        std::printf("%s: seat empty %.1f s, refused %d, real driver at %.0f m\n", now ? "now   " : "before", empty, refused, madeAt);
        if (now) { CHECK(empty == 0, "%.1f", empty); CHECK(refused == 0, "%d", refused); CHECK(madeAt > 250, "%.0f", madeAt); } else { CHECK(empty > 5 && refused > 0, "the old way does not show the fault"); }
    }
    CHECK(!near_far_handoff::StandInShows(true, false, false), "a dead driver's or a taken car's seat was filled"); CHECK(!near_far_handoff::StandInShows(false, false, true), "two in one seat");
    CHECK(spawnflow::AskForDriver(100, 250, -1), "an older core that cannot say must still be asked"); CHECK(!spawnflow::AskForDriver(300, 250, 1), "beyond the range");
    std::printf("%d checks, %d failed\n", done_, bad); return bad ? 1 : 0;
}
