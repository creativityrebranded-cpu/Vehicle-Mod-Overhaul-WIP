#pragma once
// The driving's place in the game: each car's desk, the worker that makes lines off the game thread, and the last command of every car for
// whoever reads it (radar, health, the route editor's view, the spot test). Decides nothing. The driving itself: drivedesk.h.
#include "driving_controller.h"
#include "fvolimits.h"
#include <windows.h>
#include <atomic>
#include <optional>

namespace driving_world_snapshot {
inline constexpr int kSlots = fvolimits::kPilotSlots;
struct View {                         // the last command, as readers need it
    std::uint64_t at = 0; std::uint32_t vehicle = 0; bool ok = false, goal = false, reverse = false, hover = false, ownLine = false;
    double speed = 0;                 // signed: backing is negative
    pathfollow::Path path; steering_command::Command cmd; const char* why = "";
    std::uint64_t spotPulseSerial = 0; bool testRefused = false, factorySpotPulse = false;  // the health check's short push
};
struct FloorProbeRequest { std::uint32_t vehicle = 0, body = 0; double snapshot = 0, x = 0, y = 0, z = 0, carX = 0, carY = 0, carZ = 0, carHeight = 0; };
struct Probe { int index = -1; FloorProbeRequest ask; };
struct Scene {                        // what the last look at the world gave this car (looked at 4 times a second, driven more often)
    std::uint32_t vehicle = 0; std::uint64_t route = 0; bool goal = false; double at = -1, x = 0, y = 0, want = 12, end = 1e9, roomLeft = 4, roomRight = 4, overFloor = std::nan(""), facing = std::nan("");
    path_planner::Line road; std::vector<path_planner::Box> boxes; std::vector<Probe> probes;
};

inline driving_controller::VehicleController g_desk[kSlots];      // game thread only
inline Scene g_scene[kSlots];              // game thread only
inline std::mutex g_viewLock; inline View g_view[kSlots];
inline std::optional<FloorProbeRequest> g_probe, g_probeLast;  // game thread only (your own car)
inline std::atomic<int> g_making{ 0 };
inline constexpr int kMaking = 3;          // lines made at once

inline View Latest(int idx) { if (idx < 0 || idx >= kSlots) return {}; std::lock_guard lk(g_viewLock); return g_view[idx]; }
inline void Publish(int idx, const View& v) { if (idx < 0 || idx >= kSlots) return; std::lock_guard lk(g_viewLock); g_view[idx] = v; }
inline std::optional<FloorProbeRequest> TakeFloorProbe() { auto p = g_probe; g_probe.reset(); return p; }

struct WorkItem { driving_controller::Job job; HMODULE module = nullptr; };
inline void CALLBACK Make(PTP_CALLBACK_INSTANCE inst, void* ctx) {
    std::unique_ptr<WorkItem> w(static_cast<WorkItem*>(ctx)); FreeLibraryWhenCallbackReturns(inst, w->module);
    try { driving_controller::Work(w->job); }
    catch (...) { std::lock_guard lk(w->job.mail->lock); w->job.mail->made = {}; w->job.mail->made.why = "line_maker_out_of_memory"; w->job.mail->serial = w->job.serial; w->job.mail->ready = true; }
    g_making.fetch_sub(1);
}
inline bool Launch(driving_controller::Job&& j) {
    if (g_making.fetch_add(1) >= kMaking) { g_making.fetch_sub(1); return false; }
    auto w = std::make_unique<WorkItem>(); w->job = std::move(j);
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS, reinterpret_cast<LPCWSTR>(&Make), &w->module)) { g_making.fetch_sub(1); return false; }
    auto* raw = w.release(); if (TrySubmitThreadpoolCallback(Make, raw, nullptr)) return true;
    FreeLibrary(raw->module); delete raw; g_making.fetch_sub(1); return false;
}
// The ground round a car, one level per place: spread outward from under the car, so a ramp is followed and a bridge above is not.
template <class Levels> path_planner::Floor Patch(double x, double y, double z, Levels&& levels) {
    constexpr int half = 13, n = 2 * half + 1; constexpr double step = 3; auto h = std::make_shared<std::vector<float>>(n * n, std::nanf("")); std::vector<int> todo{ half * n + half }; (*h)[todo[0]] = float(z); std::vector<bool> seen(n * n); seen[todo[0]] = true;
    for (std::size_t k = 0; k < todo.size(); ++k) { const int i = todo[k] % n, j = todo[k] / n; const float from = (*h)[todo[k]];
        for (auto [di, dj] : { std::pair{ 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } }) { const int a = i + di, b = j + dj; if (a < 0 || b < 0 || a >= n || b >= n || seen[b * n + a]) continue;
            float lv[4]; const int c = levels(x + (a - half) * step, y + (b - half) * step, lv, 4); float best = 2.0f, got = std::nanf(""); for (int q = 0; q < c; ++q) if (std::fabs(lv[q] - from) < best) { best = std::fabs(lv[q] - from); got = lv[q]; }
            if (std::isfinite(got)) { seen[b * n + a] = true; (*h)[b * n + a] = got; todo.push_back(b * n + a); } } }
    return [h, x, y](double px, double py, double& out) {
        const double u = (px - x) / step + half, v = (py - y) / step + half; const int i = int(std::floor(u)), j = int(std::floor(v)); if (i < 0 || j < 0 || i + 1 >= n || j + 1 >= n) return false;
        const float a = (*h)[j * n + i], b = (*h)[j * n + i + 1], c = (*h)[(j + 1) * n + i], d = (*h)[(j + 1) * n + i + 1]; const double fu = u - i, fv = v - j;
        if (std::isfinite(a) && std::isfinite(b) && std::isfinite(c) && std::isfinite(d)) { out = (a * (1 - fu) + b * fu) * (1 - fv) + (c * (1 - fu) + d * fu) * fv; return true; }
        const float near_ = (*h)[(j + (fv > .5)) * n + i + (fu > .5)]; if (!std::isfinite(near_)) return false; out = near_; return true; };
}
}
