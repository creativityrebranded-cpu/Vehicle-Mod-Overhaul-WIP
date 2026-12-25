// Offline: the mod's own lane geometry and the mod's own road-shape question, over the route files.
//   road_coverage lanes <lanes.txt> <route folders...>                 one "world route lane x y z" line every 2 m of every lane
//   road_coverage lanesall ...                                          the same, with switched-off city files read too
//   road_coverage report <file.roadshapes> <mesh dir> <route folders...>   lane metres with a shape surface, per route world, and gaps
// The mesh dir is what scripts/extract_road_shapes.py --mesh-dir wrote (in game the meshes come from the game's loader).
#include "roadshapes.h"
#include "trafficdata.h"
#include "trafficroute.h"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace {
struct Sample { std::string world, route; int lane; double x, y, z; };
constexpr double kStep = 2.0, kWindow = 4.5;  // m: kWindow is the flight code's own question

std::vector<Sample> Lanes(const std::vector<std::filesystem::path>& folders, bool everyFile = false) {
    // Later folders replace a same-named file of an earlier one.
    std::map<std::string, std::filesystem::path> files;
    for (const auto& folder : folders) for (const auto& e : std::filesystem::directory_iterator(folder))
        if (e.is_regular_file() && e.path().extension() == ".ini") files[e.path().filename().string()] = e.path();
    trafficdata::Data d;
    for (const auto& [name, path] : files) {
        std::ifstream f(path, std::ios::binary); std::ostringstream s; s << f.rdbuf();
        std::string text = s.str();
        if (everyFile) for (std::size_t at; (at = text.find("enabled = 0")) != std::string::npos;) text[at + 10] = '1';  // switched-off city files too
        trafficdata::Read(text, name, d);
    }
    trafficdata::PreferEditor(d); trafficdata::ApplyLaneDefaults(d);
    std::vector<Sample> out;
    for (const auto& r : d.routes) {
        const auto line = trafficroute::Build(r); if (line.error) continue;
        std::string world = r.world.empty() ? "any" : trafficdata::Lower(r.world);
        if (world[0] == '#') world = "ed_" + world.substr(1);
        for (const int lane : trafficroute::Lanes(line, r.lanes)) {
            if (lane < 0 || lane >= int(line.lane.size())) continue;
            const auto& p = line.lane[std::size_t(lane)]; const int n = int(p.size()); if (n < 2) continue;
            double carry = 0;
            for (int i = 0; i < (line.closed ? n : n - 1); ++i) {
                const auto& a = p[std::size_t(i)]; const auto& b = p[std::size_t((i + 1) % n)];
                const double len = std::hypot(b.x - a.x, b.y - a.y); if (!(len > .01)) continue;
                double s = carry;
                for (; s < len; s += kStep) out.push_back({ world, r.name, lane, a.x + (b.x - a.x) * s / len, a.y + (b.y - a.y) * s / len, a.z + (b.z - a.z) * s / len });
                carry = s - len;
            }
        }
    }
    return out;
}

bool LoadMesh(const std::filesystem::path& file, roadshapes::Mesh& mesh) {
    std::ifstream f(file, std::ios::binary); std::uint32_t nv = 0, ni = 0;
    if (!f.read(reinterpret_cast<char*>(&nv), 4) || !f.read(reinterpret_cast<char*>(&ni), 4) || nv > 65536 || ni > (1u << 22)) return false;
    std::vector<float> v(std::size_t(nv) * 3); std::vector<std::uint16_t> i(ni);
    f.read(reinterpret_cast<char*>(v.data()), std::streamsize(v.size() * 4)); f.read(reinterpret_cast<char*>(i.data()), std::streamsize(i.size() * 2));
    return f && mesh.Build(v.data(), nv, i.data(), ni);
}

// Which city's frame a route world lies in, and the shift from that frame to the route's coordinates.
struct Lies { std::string city; double shift[3]{}; };
bool Where(const std::string& world, const roadshapes::Data& d, Lies& out) {
    std::string name = world.rfind("ed_", 0) == 0 ? world.substr(3) : world;
    for (const auto& f : d.frames) if (f.city == name) { out = { f.city, {} }; return true; }
    for (const auto& f : d.frames) if (!f.world.empty() && trafficdata::Lower(f.world) == name) { out = { f.city, { f.shift[0], f.shift[1], f.shift[2] } }; return true; }
    if (name == "akilaplanetworld159279724242171424") { out = { "akilacity", { -2000, -700, -4.15 } }; return true; }  // the game's log, by anchor
    return false;
}
}

int main(int argc, char** argv) {
    if (argc < 4) { std::puts("road_coverage lanes <out> <folders...> | report <file.roadshapes> <meshdir> <folders...>"); return 2; }
    const std::string mode = argv[1];
    if (mode == "lanes" || mode == "lanesall") {
        const auto samples = Lanes({ argv + 3, argv + argc }, mode == "lanesall");
        std::FILE* f = std::fopen(argv[2], "w"); if (!f) return 1;
        for (const auto& s : samples) std::fprintf(f, "%s %s %d %.3f %.3f %.3f\n", s.world.c_str(), s.route.c_str(), s.lane, s.x, s.y, s.z);
        std::fclose(f); std::printf("%zu lane samples\n", samples.size()); return 0;
    }
    if (mode != "report" || argc < 5) return 2;
    std::ifstream in(argv[2]); roadshapes::Data d; std::string why;
    if (!roadshapes::Parse(in, d, why)) { std::printf("data file unread: %s\n", why.c_str()); return 1; }
    std::vector<std::shared_ptr<roadshapes::Mesh>> meshes(d.meshes.size()); std::size_t missing = 0;
    for (std::size_t i = 0; i < d.meshes.size(); ++i) {
        char name[32]; std::snprintf(name, sizeof name, "%08x_%08x.tri", d.meshes[i].dir, d.meshes[i].file);
        auto m = std::make_shared<roadshapes::Mesh>(); if (LoadMesh(std::filesystem::path(argv[3]) / name, *m)) meshes[i] = m; else ++missing;
    }
    std::map<std::string, roadshapes::World> worlds;
    static const float none[3]{};
    for (const auto& f : d.frames) {
        auto& w = worlds[f.city]; w.Reset(d.meshes.size());
        for (std::size_t i = 0; i < d.meshes.size(); ++i) w.Add(int(i), meshes[i], d, { { &f, none } });
        std::printf("frame %s: %zu placements, %zu placed meshes\n", f.city.c_str(), f.places.size(), w.Instances());
    }
    std::printf("meshes %zu (unread %zu), bases %zu\n\n", d.meshes.size(), missing, d.bases.size());
    const auto samples = Lanes({ argv + 4, argv + argc });
    struct Tally { int all = 0, have = 0, air = 0, below = 0, nothing = 0, noCity = 0; double dz = 0; std::vector<double> off; };
    struct Gap { std::string world, route; int lane; double x, y, z, metres; const char* cause; };
    std::map<std::string, Tally> tally; std::vector<Gap> gaps; bool open = false;
    std::map<std::string, std::pair<int, int>> routes;  // world/route -> samples, with a surface
    for (const auto& s : samples) {
        auto& t = tally[s.world]; t.all++;
        Lies at; const char* cause = nullptr;
        if (!Where(s.world, d, at)) { t.noCity++; cause = "no_city_known_under_this_world"; }
        else {
            const auto& w = worlds[at.city]; roadshapes::Hit hit;
            const double x = s.x - at.shift[0], y = s.y - at.shift[1], z = s.z - at.shift[2];
            routes[s.world + "/" + s.route].first++;
            if (w.Height(x, y, z, kWindow, hit)) { t.have++; t.off.push_back(z - hit.z); routes[s.world + "/" + s.route].second++; }
            else if (w.Height(x, y, z - 102, 100, hit)) { t.air++; cause = "lane_over_4.5_m_above_the_surface_below"; }
            else if (w.Height(x, y, z + 30, 28, hit)) { t.below++; cause = "surface_only_above_the_lane"; }
            else { t.nothing++; cause = "no_placed_piece_under_the_lane(terrain_or_open_air)"; }
        }
        if (!cause) { open = false; continue; }
        if (open && !gaps.empty()) { auto& g = gaps.back(); if (g.world == s.world && g.route == s.route && g.lane == s.lane && g.cause == cause) { g.metres += kStep; continue; } }
        gaps.push_back({ s.world, s.route, s.lane, s.x, s.y, s.z, kStep, cause }); open = true;
    }
    int all = 0, have = 0;
    std::printf("%-44s %8s %8s %6s %8s %8s %8s %8s\n", "route world", "lane_m", "shape_m", "pct", "air_m", "above_m", "nopiece", "nocity");
    for (auto& [name, t] : tally) {
        all += t.all; have += t.have;
        std::printf("%-44s %8.0f %8.0f %5.1f%% %8.0f %8.0f %8.0f %8.0f\n", name.c_str(), t.all * kStep, t.have * kStep, 100.0 * t.have / t.all, t.air * kStep, t.below * kStep, t.nothing * kStep, t.noCity * kStep);
        if (!t.off.empty()) { std::sort(t.off.begin(), t.off.end()); std::printf("    lane above surface: p05 %.2f  median %.2f  p95 %.2f m\n", t.off[t.off.size() / 20], t.off[t.off.size() / 2], t.off[t.off.size() * 19 / 20]); }
    }
    std::printf("\nby route (lane m with a shape / all):\n");
    for (const auto& [name, r] : routes) std::printf("  %-70s %6.0f / %6.0f  %5.1f%%\n", name.c_str(), r.second * kStep, r.first * kStep, 100.0 * r.second / r.first);
    std::printf("TOTAL %.0f of %.0f lane m (%.1f%%)\n\nlongest gaps:\n", have * kStep, all * kStep, all ? 100.0 * have / all : 0.0);
    std::sort(gaps.begin(), gaps.end(), [](const Gap& a, const Gap& b) { return a.metres > b.metres; });
    for (std::size_t i = 0; i < gaps.size() && i < 30; ++i) { const auto& g = gaps[i]; std::printf("  %5.0f m %s/%s lane %d from %.0f,%.0f,%.1f %s\n", g.metres, g.world.c_str(), g.route.c_str(), g.lane, g.x, g.y, g.z, g.cause); }
    std::printf("gap stretches: %zu\n", gaps.size());
    return 0;
}
