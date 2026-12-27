// Road shapes, game side (user 2026-12-24: a height under every road of every route, at any distance, visited or not, with no
// collision and no rays). The data file FlyingVehicleOverhaul.roadshapes (scripts/extract_road_shapes.py; beside the DLL, else in
// the FVO data folder) says which meshes stand where. Each mesh the player's world needs is read through the game's own loader
// (BSCPUMeshDB, the call FUN_142bddba0 makes), a little each frame; roadshapes.h answers from them. A city that the game lays over its
// planet at a spot of its own is placed by one of its anchor references. A missing or unreadable mesh only leaves its pieces out;
// if the game code differs, there are no shape answers and worldroad's other sources stand alone. Pieces the data file does not
// place (or with no data file, all of them) are learned from the game's own cells: roadshapes_far.inl.
#include "roadshapes.h"
#include "roadlearn.h"
#include "roadshapes_run.h"
#include "addresses.h"
#include "game.h"
#include "log.h"
#include "fvopaths.h"
#include "runtimeforms.h"
#include "runtimecells.h"
#include "refcollect.h"
#include "trafficdata.h"
#include "trafficprofile.h"
#include <Windows.h>
#include <array>
#include <atomic>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <sstream>
#include <thread>
#include <tuple>
#include <unordered_set>

extern "C" int FVO_WorldName(char* out, int size);  // context.cpp

namespace roadshapes {
namespace {
using uptr = std::uintptr_t;
constexpr uptr kLoadRva = 0x24bbd00, kNameRva = 0x2b7dd0, kDropRva = 0x28caea0, kDbRva = 0x61df398;
constexpr std::uint32_t kMeshExt = 0x6873656du;  // "mesh"
constexpr std::uint32_t kMostPoints = 65536, kMostIndices = 1u << 21;
constexpr double kFrameMs = 0.75;                // ms of mesh reading and placing a frame (tightened from 1.5 ms to avoid spikes)
constexpr int kMaxMeshesPerFrame = 2;            // cap synchronous placements per frame so heavy meshes don't stack
constexpr ULONGLONG kAnchorEvery = 2000, kRetryAfter = 5000;
constexpr int kTries = 3, kFaults = 3;
struct MeshId { std::uint32_t file, ext, dir; };

// The game's own call, copied from FUN_142bddba0. 0: read; else its result, or -1 on a fault. Nothing that unwinds in here.
int LoadShape(uptr base, const MeshId* id, float* scale, std::int16_t* pos, std::uint16_t* idx, std::uint32_t* nv, std::uint32_t* ni) {
    __try {
        const uptr db = *reinterpret_cast<uptr*>(base + kDbRva); if (!db) return -2;
        using NameFn = uptr*(*)();
        using LoadFn = int(*)(uptr, uptr, const MeshId*, uptr*, char, void*);
        using DropFn = void(*)(uptr*);
        struct { std::uint64_t unset; uptr name; } opts{ 0, 0 };
        opts.name = *reinterpret_cast<NameFn>(base + kNameRva)();
        if (opts.name) InterlockedIncrement(reinterpret_cast<volatile long*>(opts.name + 0x10));
        uptr handle = 0;
        const int result = reinterpret_cast<LoadFn>(base + kLoadRva)(db + 0x10, db + 0x40, id, &handle, 1, &opts);
        reinterpret_cast<DropFn>(base + kDropRva)(&opts.name);
        if (result != 0 || !handle) return result ? result : -3;
        const uptr d = handle + 0x20;
        *nv = *reinterpret_cast<std::uint32_t*>(d); *ni = *reinterpret_cast<std::uint32_t*>(d + 4);
        *scale = *reinterpret_cast<float*>(d + 0x14);
        const auto* p = *reinterpret_cast<const std::int16_t**>(d + 0x18);
        const auto* i = *reinterpret_cast<const std::uint16_t**>(d + 0x50);
        int out = -4;  // counts out of range: copy nothing
        if (*nv && *nv <= kMostPoints && *ni && *ni <= kMostIndices && p && i) {
            std::memcpy(pos, p, std::size_t(*nv) * 3 * sizeof(std::int16_t)); std::memcpy(idx, i, std::size_t(*ni) * sizeof(std::uint16_t)); out = 0; }
        (*reinterpret_cast<void (***)(uptr)>(handle))[1](handle);  // release, as FUN_142bdbed0 does
        return out;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool Same(uptr at, const std::uint8_t (&want)[16]) {
    __try { return std::memcmp(reinterpret_cast<const void*>(at), want, 16) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
// Where an anchor reference stands, if it is loaded in the player's worldspace (as FVO_RefPos reads it).
bool RefAt(std::uint32_t id, float* out) {
    __try {
        const uptr ref = runtimeforms::Lookup(id);
        const uptr player = *reinterpret_cast<const uptr*>(game::Base() + addr::kPlayerCharacterPtr);
        if (!ref || !player) return false;
        const uptr cell = *reinterpret_cast<const uptr*>(ref + off::kRefParentCell), mine = *reinterpret_cast<const uptr*>(player + off::kRefParentCell);
        const uptr ws = cell ? *reinterpret_cast<const uptr*>(cell + off::kCellWorldspace) : 0;
        if (!ws || !mine || ws != *reinterpret_cast<const uptr*>(mine + off::kCellWorldspace)) return false;
        const float* p = reinterpret_cast<const float*>(ref + off::kRefPosition);
        out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
        return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

std::wstring DataFile() {
    HMODULE self = nullptr; wchar_t path[MAX_PATH * 4]{};
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&DataFile), &self) &&
        GetModuleFileNameW(self, path, DWORD(std::size(path)) - 1)) {
        std::wstring beside = path; const auto slash = beside.find_last_of(L"\\/");
        if (slash != std::wstring::npos) { beside.resize(slash + 1); beside += L"FlyingVehicleOverhaul.roadshapes";
            if (GetFileAttributesW(beside.c_str()) != INVALID_FILE_ATTRIBUTES) return beside; }
    }
    return fvopaths::File(L"FlyingVehicleOverhaul.roadshapes");
}

Data g_data;                       // written by the reader thread, then only read
std::atomic<int> g_read{ 0 };      // 0 not started, 1 reading, 2 ready, 3 none
std::shared_mutex g_lock;          // g_world
World g_world;
std::atomic<bool> g_hasInstances{ false };
struct Active { const Frame* frame; float shift[3]; };
struct Waiting { int mesh; const Active* city; int tries; ULONGLONG notBefore; };
std::vector<std::unique_ptr<Active>> g_active;
std::vector<std::shared_ptr<const Mesh>> g_shapes;  // read once, kept for the session
std::vector<Waiting> g_queue; std::size_t g_next = 0;
std::string g_name; ULONGLONG g_anchorAt = 0;
std::unordered_map<std::string, std::array<float, 3>> g_shifts;
void FindFar();  // the learned placements of this world (roadshapes_far.inl)
int g_faults = 0; bool g_codeChecked = false, g_codeOk = false;
struct Count { int loaded = 0, failed = 0, frames = 0; double ms = 0, worst = 0; bool told = true; } g_count;

void StartRead() {
    g_read = 1;
    std::thread([file = DataFile()] {
        std::ifstream f(file); std::string why;
        if (!f) { logger::Write("OBS system=world.roadshapes event=no_data reason=file_missing"); g_read = 2; return; }  // learned pieces only
        bool ok = false;
        try { ok = Parse(f, g_data, why); } catch (const std::exception& e) { why = e.what(); g_data = Data{}; }
        if (!ok) { logger::Write("OBS system=world.roadshapes event=no_data reason=file_damaged at=\"%s\"", why.c_str()); g_read = 2; return; }
        logger::Write("OBS system=world.roadshapes event=data_read meshes=%zu bases=%zu cities=%zu", g_data.meshes.size(), g_data.bases.size(), g_data.frames.size());
        g_read = 2;
    }).detach();
}
bool CodeOk() {
    if (g_codeChecked) return g_codeOk;
    g_codeChecked = true;
    static const std::uint8_t load[16]{ 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7c,0x24,0x18,0x4c };
    static const std::uint8_t name[16]{ 0x40,0x53,0x48,0x83,0xec,0x20,0xba,0xb8,0x00,0x00,0x00,0x65,0x48,0x8b,0x04,0x25 };
    static const std::uint8_t drop[16]{ 0x41,0x54,0x48,0x83,0xec,0x40,0x48,0x83,0x39,0x00,0x4c,0x8b,0xe1,0x0f,0x84,0x96 };
    const uptr base = game::Base();
    g_codeOk = Same(base + kLoadRva, load) && Same(base + kNameRva, name) && Same(base + kDropRva, drop);
    if (!g_codeOk) logger::Write("OBS system=world.roadshapes event=off reason=game_code_differs");
    return g_codeOk;
}
// A newly placed city: every mesh it needs goes on the queue (read once a session, placed a few a frame).
void Activate(const Frame& frame, const float* shift, const char* by) {
    auto a = std::make_unique<Active>(); a->frame = &frame; std::memcpy(a->shift, shift, sizeof a->shift);
    std::vector<char> wanted(g_data.meshes.size(), 0), used(g_data.bases.size(), 0);
    for (const auto& p : frame.places) used[std::size_t(p.base)] = 1;
    for (std::size_t b = 0; b < used.size(); ++b) if (used[b]) for (const auto& part : g_data.bases[b].parts) wanted[std::size_t(part.mesh)] = 1;
    for (std::size_t m = 0; m < wanted.size(); ++m) if (wanted[m]) { g_queue.push_back({ int(m), a.get(), 0, 0 }); g_count.told = false; }
    logger::Write("OBS system=world.roadshapes event=city_placed city=%s world=%s shift=%.2f,%.2f,%.2f placements=%zu queued=%zu reason=%s",
        frame.city.c_str(), g_name.c_str(), shift[0], shift[1], shift[2], frame.places.size(), g_queue.size() - g_next, by);
    g_active.push_back(std::move(a));
}
// Where the game laid each city is remembered ("city world x y z" lines), so its roads are known before any of it is loaded again.
std::wstring ShiftFile() { return fvopaths::File(L"RoadShapesCities.txt"); }
void ReadShifts() {
    g_shifts.clear();
    std::ifstream f(ShiftFile()); std::string city, world; std::array<float, 3> s{};
    while (f >> city >> world >> s[0] >> s[1] >> s[2]) g_shifts[city + " " + world] = s;
}
void KeepShift(const std::string& key, const float* shift) {
    if (const auto it = g_shifts.find(key); it != g_shifts.end() &&
        std::fabs(it->second[0] - shift[0]) < 0.01f &&
        std::fabs(it->second[1] - shift[1]) < 0.01f &&
        std::fabs(it->second[2] - shift[2]) < 0.01f) return;
    g_shifts[key] = { shift[0], shift[1], shift[2] };
    auto copy = g_shifts;
    std::thread([file = ShiftFile(), copy = std::move(copy)] {
        static std::mutex writing; std::lock_guard one(writing);
        const auto part = std::filesystem::path(file).concat(L".part");
        { std::ofstream f(part, std::ios::trunc); if (!f) return;
          for (const auto& [k, s] : copy) f << k << ' ' << s[0] << ' ' << s[1] << ' ' << s[2] << '\n'; }
        std::error_code e; std::filesystem::rename(part, file, e);
    }).detach();
}
void Restart() {
    g_anchorAt = 0; g_queue.clear(); g_next = 0; g_active.clear(); g_count = {};
    g_hasInstances.store(false, std::memory_order_relaxed);
    std::unique_lock lk(g_lock); g_world.Reset(g_data.meshes.size());
}
void FindCities(ULONGLONG now) {
    if (now < g_anchorAt) return;
    g_anchorAt = now + kAnchorEvery;
    FindFar();
    for (const auto& f : g_data.frames) {
        const Active* have = nullptr; for (const auto& a : g_active) if (a->frame == &f) have = a.get();
        if (!f.world.empty()) { if (!have && _stricmp(f.world.c_str(), g_name.c_str()) == 0) Activate(f, f.shift, "fixed_on_this_world"); continue; }
        const std::string key = f.city + " " + g_name;
        for (const auto& anchor : f.anchors) {
            float live[3]; if (!RefAt(anchor.id, live)) continue;
            const float shift[3] = { live[0] - anchor.at[0], live[1] - anchor.at[1], live[2] - anchor.at[2] };
            const bool moved = have && (std::fabs(have->shift[0] - shift[0]) > 1 || std::fabs(have->shift[1] - shift[1]) > 1 || std::fabs(have->shift[2] - shift[2]) > 1);
            if (!have) { KeepShift(key, shift); Activate(f, shift, "anchor"); }
            else if (moved) { KeepShift(key, shift); Restart(); return; }  // the remembered place was wrong: place everything again
            have = g_active.back().get(); break;
        }
        if (!have) if (const auto it = g_shifts.find(key); it != g_shifts.end()) Activate(f, it->second.data(), "remembered");
    }
}
// True: finished with this entry (read, or given up).
bool ReadOne(Waiting& w, ULONGLONG now) {
    const std::vector<std::pair<const Frame*, const float*>> city{ { w.city->frame, w.city->shift } };
    if (const auto& have = g_shapes[std::size_t(w.mesh)]) { std::unique_lock lk(g_lock); g_world.Add(w.mesh, have, g_data, city); g_hasInstances.store(g_world.Instances() > 0, std::memory_order_relaxed); return true; }
    static std::vector<std::int16_t> pos(std::size_t(kMostPoints) * 3);
    static std::vector<std::uint16_t> idx(kMostIndices);
    const MeshRef& ref = g_data.meshes[std::size_t(w.mesh)];
    const MeshId id{ ref.file, kMeshExt, ref.dir };
    float scale = 0; std::uint32_t nv = 0, ni = 0;
    const int r = LoadShape(game::Base(), &id, &scale, pos.data(), idx.data(), &nv, &ni);
    if (r == -1) ++g_faults;
    if (r != 0) {
        if (++w.tries < kTries) { w.notBefore = now + kRetryAfter; return false; }
        ++g_count.failed;
        logger::Write("OBS system=world.roadshapes event=mesh_unread result=%d points=%u indices=%u mesh=%s reason=its_pieces_have_no_shape", r, nv, ni, ref.path.c_str());
        return true;
    }
    std::vector<float> points(std::size_t(nv) * 3);
    for (std::size_t k = 0; k < points.size(); ++k) points[k] = pos[k] * (scale / 32767.0f);
    auto shape = std::make_shared<Mesh>();
    if (!std::isfinite(scale) || !shape->Build(points.data(), nv, idx.data(), ni)) {
        ++g_count.failed;
        logger::Write("OBS system=world.roadshapes event=mesh_unread result=bad_shape points=%u indices=%u mesh=%s reason=its_pieces_have_no_shape", nv, ni, ref.path.c_str());
        return true;
    }
    g_shapes[std::size_t(w.mesh)] = shape; ++g_count.loaded;
    std::unique_lock lk(g_lock); g_world.Add(w.mesh, shape, g_data, city);
    g_hasInstances.store(g_world.Instances() > 0, std::memory_order_relaxed);
    return true;
}
#include "roadshapes_far.inl"
void FindFar() {
    for (const auto& f : g_farFrames) {
        if (_stricmp(f.world.c_str(), g_name.c_str()) != 0) continue;
        bool have = false; for (const auto& a : g_active) have = have || a->frame == &f;
        if (!have) Activate(f, f.shift, "learned_from_game");
    }
}
}

bool Settled() { return g_read == 3 || (g_read == 2 && g_next >= g_queue.size()); }
namespace {
struct TickTimer {
    LARGE_INTEGER from{}; TickTimer() { QueryPerformanceCounter(&from); }
    ~TickTimer() { LARGE_INTEGER q{}, now{}; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&now);
        const double ms = 1000.0 * double(now.QuadPart - from.QuadPart) / double(q.QuadPart);
        if (ms >= 8.0) logger::Write("OBS system=world.roadshapes event=slow step=whole_update ms=%.1f", ms); }
};
}
void Tick(bool loading) {
    const TickTimer timer;
    if (g_read == 0) StartRead();
    if (g_read != 2) return;
    Learn();  // loading screens included: far route cells are read under them
    if (loading) return;
    char world[256]{}; if (!FVO_WorldName(world, sizeof world)) return;  // interiors: keep the last world's shapes
    if (g_name != world) {
        g_name = world;
        g_shapes.resize(g_data.meshes.size()); ReadShifts();
        LARGE_INTEGER q{}, a{}, b{}; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
        Restart();
        QueryPerformanceCounter(&b); logger::Write("OBS system=world.roadshapes event=slow step=restart ms=%.1f", 1000.0 * double(b.QuadPart - a.QuadPart) / double(q.QuadPart));
    }
    const ULONGLONG now = GetTickCount64();
    {
        LARGE_INTEGER q{}, a{}, b{}; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
        FindCities(now);
        QueryPerformanceCounter(&b); const double took = 1000.0 * double(b.QuadPart - a.QuadPart) / double(q.QuadPart);
        if (took >= 4.0) logger::Write("OBS system=world.roadshapes event=slow step=find_cities ms=%.1f", took);
    }
    if (g_next >= g_queue.size() || g_faults >= kFaults || !CodeOk()) return;
    LARGE_INTEGER q{}, a{}, b{}; QueryPerformanceFrequency(&q); QueryPerformanceCounter(&a);
    double ms = 0; int doneThisFrame = 0; ++g_count.frames;
    do {
        Waiting w = g_queue[g_next];
        if (w.notBefore > now) break;
        ++g_next;
        LARGE_INTEGER from{}, to{}; QueryPerformanceCounter(&from);
        const bool read = ReadOne(w, now);
        QueryPerformanceCounter(&to); const double took = 1000.0 * double(to.QuadPart - from.QuadPart) / double(q.QuadPart);
        if (took >= 4.0) logger::Write("OBS system=world.roadshapes event=slow step=read_mesh ms=%.1f", took);
        if (!read) g_queue.push_back(w);  // again later, at the back
        ++doneThisFrame;
        QueryPerformanceCounter(&b); ms = 1000.0 * double(b.QuadPart - a.QuadPart) / double(q.QuadPart);
    } while (g_next < g_queue.size() && ms < kFrameMs && doneThisFrame < kMaxMeshesPerFrame && g_faults < kFaults);
    g_count.ms += ms; if (ms > g_count.worst) g_count.worst = ms;
    if (g_faults >= kFaults) logger::Write("OBS system=world.roadshapes event=off reason=mesh_loader_faults");
    if (g_next >= g_queue.size() && !g_count.told) {
        g_count.told = true;
        std::shared_lock lk(g_lock);
        logger::Write("OBS system=world.roadshapes event=ready world=%s meshes=%d unread=%d placed=%zu frames=%d total_ms=%.1f worst_frame_ms=%.2f",
            g_name.c_str(), g_count.loaded, g_count.failed, g_world.Instances(), g_count.frames, g_count.ms, g_count.worst);
    }
}

bool Height(double x, double y, double zRef, double window, double& z, float* n) {
    std::shared_lock lk(g_lock);
    Hit hit;
    if (!g_world.Height(x, y, zRef, window, hit)) return false;
    z = hit.z; if (n) for (int q = 0; q < 3; ++q) n[q] = hit.n[q];
    return true;
}

void Note(double x, double y, double z) {
    if (g_read != 2 || !g_hasInstances.load(std::memory_order_relaxed)) return;
    std::unique_lock lk(g_lock);
    const int mesh = g_world.Note(x, y, z);
    if (mesh >= 0) logger::Write("OBS system=world.roadshapes event=mesh_distrusted agreed=%d rays_through=%d at=%.1f,%.1f,%.1f mesh=%s reason=rays_go_through_it",
        g_world.Agreed(mesh), g_world.Through(mesh), x, y, z, g_data.meshes[std::size_t(mesh)].path.c_str());
}
}
