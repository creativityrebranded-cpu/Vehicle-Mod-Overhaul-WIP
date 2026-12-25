// worldroad.h
#include "worldroad.h"
#include "roadshapes_run.h"
#include "routesurvey_run.h"
#include "fvopaths.h"
#include "log.h"
#include <Windows.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

extern "C" int FVO_WorldName(char* out, int size);  // context.cpp

namespace worldroad {
namespace {
constexpr double kLevel = 2.0;      // heights closer than this in one 1 m square are one level
constexpr std::size_t kMost = 2000000;
std::shared_mutex g_lock;
std::unordered_map<std::uint64_t, std::vector<float>> g_cells;  // 1 m squares -> level heights
std::string g_world;
std::size_t g_count = 0; bool g_dirty = false;
std::uint64_t g_saved = 0, g_worldCheckAt = 0;

std::uint64_t Key(int x, int y) { return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y); }
void Put(int x, int y, float z) {  // g_lock held. Same level: the lower one stays (a car's roof never replaces the road).
    auto& v = g_cells[Key(x, y)];
    for (float& have : v) if (std::fabs(have - z) < kLevel) { if (z < have - .02f) { have = z; g_dirty = true; } return; }
    if (g_count >= kMost) return;
    v.push_back(z); ++g_count; g_dirty = true;
}
bool Level(int x, int y, double zRef, double window, double& z) {  // g_lock held
    const auto it = g_cells.find(Key(x, y)); if (it == g_cells.end()) return false;
    bool found = false;
    for (const float have : it->second) if (std::fabs(have - zRef) <= window && (!found || std::fabs(have - zRef) < std::fabs(z - zRef))) { z = have; found = true; }
    return found;
}
std::filesystem::path File(const std::string& world) {
    return std::filesystem::path(fvopaths::File((L"RoadSurface_" + std::wstring(world.begin(), world.end()) + L".txt").c_str()));
}
void Save() {  // g_lock held: only the copy is made here; the writing is off the game's thread (no hitch)
    if (!g_dirty || g_world.empty()) return;
    std::vector<std::pair<std::uint64_t, float>> copy; copy.reserve(g_count);
    for (const auto& [k, v] : g_cells) for (const float z : v) copy.emplace_back(k, z);
    g_dirty = false;
    std::thread([file = File(g_world), copy = std::move(copy)] {
        static std::mutex writing; std::lock_guard one(writing);
        const auto part = std::filesystem::path(file).concat(L".part");
        { std::ofstream f(part, std::ios::binary | std::ios::trunc); if (!f) return;
          f << "# FVO road surface v1\n";
          char line[64];
          for (const auto& [k, z] : copy) { std::snprintf(line, sizeof line, "%d %d %.3f\n", int(std::uint32_t(k >> 32)), int(std::uint32_t(k)), z); f << line; } }
        std::error_code e; std::filesystem::rename(part, file, e);
        logger::Write("OBS system=world.road event=saved levels=%zu ok=%d", copy.size(), int(!e));
    }).detach();
}
// Height and tilt of the saved grid at (x, y).
bool Saved(double x, double y, double zRef, double window, Road& out) {  // g_lock held
    const int ix = int(std::floor(x)), iy = int(std::floor(y));
    double z = 0; if (!Level(ix, iy, zRef, window, z)) return false;
    double e = 0, w = 0, n = 0, s = 0;
    const bool he = Level(ix + 1, iy, z, .8, e), hw = Level(ix - 1, iy, z, .8, w), hn = Level(ix, iy + 1, z, .8, n), hs = Level(ix, iy - 1, z, .8, s);
    const double gx = he && hw ? (e - w) * .5 : he ? e - z : hw ? z - w : 0, gy = hn && hs ? (n - s) * .5 : hn ? n - z : hs ? z - s : 0;
    const double len = std::sqrt(gx * gx + gy * gy + 1);
    out.z = z; out.n[0] = float(-gx / len); out.n[1] = float(-gy / len); out.n[2] = float(1 / len);
    return true;
}
}

const char* Name(Source s) { return s == Source::Ray ? "ray" : s == Source::Saved ? "saved" : s == Source::Shape ? "shape" : "none"; }

bool At(double x, double y, double zRef, double window, Road& out) {
    out = Road{};
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(zRef)) return false;
    double z = 0;
    // 1. Live solid physics raycast from this session (highest truth near the player).
    if (routesurvey::FloorAt(x, y, zRef, window, z)) {
        float shapeN[3] = { 0, 0, 1 }; double sz = 0;
        if (roadshapes::Height(x, y, z, 1.5, sz, shapeN)) { out.n[0] = shapeN[0]; out.n[1] = shapeN[1]; out.n[2] = shapeN[2]; }
        else { std::shared_lock lk(g_lock); Road tmp; if (Saved(x, y, z, 1.5, tmp)) { out.n[0] = tmp.n[0]; out.n[1] = tmp.n[1]; out.n[2] = tmp.n[2]; } }
        out.z = z; out.source = Source::Ray;
        return true;
    }
    // 2. Engine static road/bridge meshes (works at any distance with zero physics, never polluted by transient hits).
    if (roadshapes::Height(x, y, zRef, window, z, out.n)) { out.z = z; out.source = Source::Shape; return true; }
    // 3. Self-healing saved cache fallback for unbaked terrain/dirt roads.
    {
        std::shared_lock lk(g_lock);
        if (Saved(x, y, zRef, window, out)) { out.source = Source::Saved; return true; }
    }
    return false;
}

void ClearAir(double x, double y, double lowZ, double highZ) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(lowZ) || !std::isfinite(highZ) || highZ - lowZ < 1.2) return;
    std::unique_lock lk(g_lock);
    if (g_world.empty()) return;
    const auto it = g_cells.find(Key(int(std::floor(x)), int(std::floor(y))));
    if (it == g_cells.end()) return;
    auto& v = it->second;
    const std::size_t before = v.size();
    v.erase(std::remove_if(v.begin(), v.end(), [&](float have) { return have > lowZ + 0.5 && have < highZ - 0.5; }), v.end());
    if (v.size() != before) { g_count -= (before - v.size()); g_dirty = true; }
}

void Record(double x, double y, double z, double nz) {
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || (nz >= 0 && nz < .7)) return;
    roadshapes::Note(x, y, z);
    std::unique_lock lk(g_lock);
    if (g_world.empty()) return;
    Put(int(std::floor(x)), int(std::floor(y)), float(z));
}

void Tick(bool loading) {
    if (loading) return;
    const ULONGLONG now = GetTickCount64();
    if (g_worldCheckAt && now - g_worldCheckAt < 500) return;
    g_worldCheckAt = now;
    char w[256]{}; if (!FVO_WorldName(w, sizeof w)) return;
    std::string world = w;
    for (char& c : world) if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';
    bool changed = false;
    {
        std::shared_lock lk(g_lock);
        changed = (world != g_world);
    }
    if (changed) {
        std::unique_lock lk(g_lock);
        if (world != g_world) {
            Save(); g_cells.clear(); g_count = 0; g_dirty = false; g_world = world;
            std::ifstream f(File(world)); std::string line;
            while (std::getline(f, line)) { int x, y; float z; if (line.empty() || line[0] == '#' || std::sscanf(line.c_str(), "%d %d %f", &x, &y, &z) != 3) continue; Put(x, y, z); }
            g_dirty = false;
            logger::Write("OBS system=world.road event=loaded world=%s squares=%zu levels=%zu", world.c_str(), g_cells.size(), g_count);
        }
    }
    if (now - g_saved >= 30000) {
        g_saved = now;
        std::vector<std::pair<std::uint64_t, float>> copy;
        std::string saveWorld;
        {
            std::shared_lock lk(g_lock);
            if (!g_dirty || g_world.empty()) return;
            copy.reserve(g_count);
            for (const auto& [k, v] : g_cells) for (const float z : v) copy.emplace_back(k, z);
            saveWorld = g_world;
        }
        { std::unique_lock lk(g_lock); g_dirty = false; }
        std::thread([file = File(saveWorld), copy = std::move(copy)] {
            static std::mutex writing; std::lock_guard one(writing);
            const auto part = std::filesystem::path(file).concat(L".part");
            { std::ofstream f(part, std::ios::binary | std::ios::trunc); if (!f) return;
              f << "# FVO road surface v1\n";
              char line[64];
              for (const auto& [k, z] : copy) { std::snprintf(line, sizeof line, "%d %d %.3f\n", int(std::uint32_t(k >> 32)), int(std::uint32_t(k)), z); f << line; } }
            std::error_code e; std::filesystem::rename(part, file, e);
            logger::Write("OBS system=world.road event=saved levels=%zu ok=%d", copy.size(), int(!e));
        }).detach();
    }
}
}
