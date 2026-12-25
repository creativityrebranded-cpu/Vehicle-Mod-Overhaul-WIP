// RW-1 (2026-12-17): per-tile road width (road_widths) narrows one stretch of a road; older files and every other tile read as before.
#include "trafficroute.h"
#include "routefiles.h"
#include <cstdio>
#include <cmath>
static int g_fail = 0;
static void Check(bool ok, const char* what) { if (!ok) { ++g_fail; std::printf("FAIL %s\n", what); } }
static double Apart(const trafficroute::Line& l, int i) { const auto a = l.lane[0][i], b = l.lane[1][i]; return std::hypot(a.x - b.x, a.y - b.y); }
int main()
{
    using namespace roadplan;
    // Key round trip; bad text kept whole; no key when no tile has its own width.
    { Plan p; Check(ReadWidths("1 4 0 9 9 0", p) && p.widths.size() == 4 && p.widths[1] == 9, "read");
      Check(WriteWidths(p, 4) == "1 4 0 9 9 0", "write back");
      Plan q; Check(!ReadWidths("2 1 9", q) && WriteWidths(q, 1) == "2 1 9", "unknown version kept and written back");
      Plan r; Check(!ReadWidths("1 1 0.5", r), "under 1 m refused");
      Plan e; e.widths = {0, 0}; Check(WriteWidths(e, 2).empty(), "all zero: no key"); }
    // Taper: equal widths give the road width; a narrowed tile blends in over its neighbours.
    { Plan p; p.widths = {0, 9, 0, 0};
      Check(WidthAlong(p, 3, .5, 4, true, 13) == 13, "untouched tile keeps the road width");
      Check(std::fabs(WidthAlong(p, 1, 0, 4, true, 13) - 11) < 1e-9 && std::fabs(WidthAlong(p, 1, .5, 4, true, 13) - 9) > -1e-9, "narrowed tile starts at the mean");
      Check(std::fabs(WidthAlong(p, 0, 1, 4, true, 13) - WidthAlong(p, 1, 0, 4, true, 13)) < 1e-9, "continuous across a point");
      Plan none; Check(WidthAlong(none, 2, .3, 4, true, 13) == 13, "no widths: road width"); }
    // Insert / Remove / Reverse keep widths on their tiles.
    { Plan p; p.widths = {0, 9, 0}; Insert(p, 2); Check(p.widths.size() == 4 && p.widths[2] == 9, "split tile keeps its width");
      Remove(p, 2); Check(p.widths.size() == 3 && p.widths[1] == 9, "removed"); }
    // A two-way road: the lanes come closer on the narrowed stretch only.
    trafficdata::Route r; r.name = "rw"; r.ring = false; r.closed = false; r.lanes = 2; r.corridor = 5.5;
    for (int i = 0; i < 6; ++i) r.points.push_back({double(i) * 40.0, 0, 0});
    r.road.enabled = true; r.road.width = 13.136907354290628; r.road.edgeLeft = r.road.edgeRight = 1; r.road.tiles.resize(6);
    const auto wide = trafficroute::Build(r);
    Check(!wide.error && wide.lane.size() == 2, "wide road builds");
    r.road.widths = {0, 0, 9, 9, 0};
    const auto narrow = trafficroute::Build(r);
    Check(!narrow.error, "narrowed road builds");
    double mid = 0, far = 0; int midAt = -1;
    for (int i = 0; i < narrow.Count(); ++i) { const double s = narrow.ToSource(i);
        if (std::fabs(s - 3.0) < .3) { mid = Apart(narrow, i); midAt = i; }
        if (s < .3) far = Apart(narrow, i); }
    Check(midAt >= 0 && std::fabs(mid - 3.5) < .2, "lanes 3.5 m apart in the narrowed stretch");
    Check(std::fabs(far - Apart(wide, 0)) < 1e-6 && std::fabs(far - 5.57) < .1, "unchanged away from it");
    // The file round trip keeps the key.
    trafficdata::Data d; trafficdata::Read("[world.w]\nid = W\n\n[route.rw]\nworld = w\ntype = path\npoints = 0 0 0, 40 0 0, 80 0 0\nroad_widths = 1 2 9 0\n\n", "x", d);
    Check(d.routes.size() == 1 && d.routes[0].road.widths.size() == 2 && d.routes[0].road.widths[0] == 9, "reader takes road_widths");
    routefiles::Route e; e.closed = false; e.points = d.routes[0].points; e.road = d.routes[0].road;
    Check(routefiles::TravelLines(e).find("road_widths = 1 2 9 0") != std::string::npos, "writer keeps road_widths");
    std::printf("roadwidth_test: %s (%d failures)\n", g_fail ? "FAILED" : "passed", g_fail);
    return g_fail ? 1 : 0;
}
