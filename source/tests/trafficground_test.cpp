#include "trafficground.h"
#include <cstdio>
int fails = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++fails; std::printf("FAIL %s\n", #x); } } while (0)
int main() {
    const std::string file = "[route.road]\nworld = w\ntype = path\npoints = 0 0 8, 10 0 9, 20 0 7\n"
                             "[route.lc_sky_x]\nworld = w\ntype = path\npoints = 0 0 80, 10 0 80\n"
                             "[route.marked]\nworld = w\ntype = path\nair = 1\npoints = 0 0 30, 10 0 30\n";
    std::string text = file;
    const trafficground::Lookup flat = [](double, double, double zRef, double window, double& z) { z = 0; return std::abs(zRef) <= window; };
    auto r = trafficground::Rewrite(text, "t.ini", "w", flat);
    CHECK(r.routes == 1 && r.moved == 3);
    CHECK(text.find("points = 0.00 0.00 0.00, 10.00 0.00 0.00, 20.00 0.00 0.00") != std::string::npos);
    CHECK(text.find("0 0 80, 10 0 80") != std::string::npos && text.find("0 0 30, 10 0 30") != std::string::npos);
    r = trafficground::Rewrite(text, "t.ini", "w", flat);
    CHECK(r.moved == 0);
    // a gap between two measured points follows them; nothing measured leaves the file alone
    text = file;
    const trafficground::Lookup gap = [](double x, double, double zRef, double window, double& z) { z = 0; return x != 10 && std::abs(zRef) <= window; };
    r = trafficground::Rewrite(text, "t.ini", "w", gap);
    CHECK(r.moved == 3 && r.unknown == 0);
    text = file;
    r = trafficground::Rewrite(text, "t.ini", "w", [](double, double, double, double, double&) { return false; });
    CHECK(r.moved == 0 && r.unknown == 3 && text == file);
    // Drive-only always snaps downward (even if built as air=1), never upward onto a ceiling; Mixed (both) and Hover keep authored Z.
    {
        std::string policy =
            "[route.drive_from_air]\nworld = w\ntype = path\nair = 1\ntravel = drive\npoints = 0 0 25, 10 0 12\n"
            "[route.tunnel]\nworld = w\ntype = path\ntravel = drive\npoints = 0 0 -10, 10 0 -10\n"
            "[route.mixed_lane]\nworld = w\ntype = path\ntravel = both\npoints = 0 0 18, 10 0 18\n"
            "[route.hover_lane]\nworld = w\ntype = path\ntravel = hover\npoints = 0 0 22, 10 0 22\n";
        auto pr = trafficground::Rewrite(policy, "p.ini", "w", flat);
        CHECK(pr.routes == 1 && pr.moved == 2);
        CHECK(policy.find("0.00 0.00 0.00, 10.00 0.00 0.00") != std::string::npos);
        CHECK(policy.find("0 0 -10, 10 0 -10") != std::string::npos);
        CHECK(policy.find("0 0 18, 10 0 18") != std::string::npos);
        CHECK(policy.find("0 0 22, 10 0 22") != std::string::npos);
    }
    // Overhead-bridge spike rejection: road at z=3.23 with overpass at z=7.80 over pts 1..2 (even with a 30 m return segment) snaps back to z=3.23.
    {
        std::string overpass =
            "[route.under_bridge]\nworld = w\ntype = path\ntravel = drive\n"
            "points = 0 0 3.23, 10 0 7.80, 20 0 7.75, 50 0 3.23\n";
        const trafficground::Lookup twoLevel = [](double x, double, double zRef, double window, double& z) {
            if ((x == 10 || x == 20) && std::abs(zRef - 7.80) <= window) { z = 7.80; return true; }
            if (x != 20 && std::abs(zRef - 3.23) <= window) { z = 3.23; return true; }
            return false;
        };
        auto ov = trafficground::Rewrite(overpass, "o.ini", "w", twoLevel);
        CHECK(ov.routes == 1 && ov.moved == 2);
        CHECK(overpass.find("0.00 0.00 3.23, 10.00 0.00 3.23, 20.00 0.00 3.23, 50.00 0.00 3.23") != std::string::npos);
    }
    std::printf("trafficground: %d checks, %d failed\n", checks, fails);
    return fails;
}
