#include "flightsave.h"
#include "trafficprofile.h"
#include "flightsavelogic.h"
#include "fvopaths.h"
#include "log.h"

#include <Windows.h>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <string>
#include <unordered_set>
#include <algorithm>

namespace flightsave {
namespace {
std::mutex g_lock;
flightsavelogic::Record g_now;          // published by PlayerTick
bool g_pending = false;                 // a loaded save's record waits for the seat
flightsavelogic::Record g_request;
std::string g_requestKey;
unsigned long long g_firstAsk = 0;      // first PlayerTick with a world after the load
struct Seen { double x = 0, y = 0, speed = 0; unsigned long long at = 0; };
std::map<std::uint32_t, Seen> g_seen;          // this world's traffic, measured
std::map<std::uint32_t, double> g_savedSpeeds; // the loaded save's, each used once
struct Spot { double v[4]; };
std::map<std::uint32_t, Spot> g_places;         // where empty vehicles belong
std::unordered_set<std::uint32_t> g_loadedVehicles;  // all vehicle ids recorded in the loaded save (survives SavedSpeed erase)

// The name pointers come from the game's own save and load routines; copy them under SEH so a bad pointer only costs
// the record. No C++ objects in this function (SEH).
bool CopyName(const char* name, char* out, std::size_t size) {
    out[0] = 0;
    if (!name) return false;
    __try {
        std::size_t i = 0;
        for (; i + 1 < size && name[i]; ++i) out[i] = name[i];
        out[i] = 0;
        return i > 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
}
std::wstring Folder() { return fvopaths::Dir() + L"\\FlightStates"; }
std::wstring FileFor(const std::string& key) { return Folder() + L"\\" + std::wstring(key.begin(), key.end()) + L".txt"; }
}

void Publish(std::uint32_t vehicle, float z, int gear) {
    std::lock_guard lk(g_lock);
    g_now = vehicle ? flightsavelogic::Record{ vehicle, z, gear } : flightsavelogic::Record{};
}

void OnSave(const char* saveName) {
    char raw[300];
    const bool named = CopyName(saveName, raw, sizeof raw);
    const std::string key = named ? flightsavelogic::Key(raw) : std::string();
    flightsavelogic::Record now;
    { std::lock_guard lk(g_lock); now = g_now; }
    std::string speeds;
    {
        std::lock_guard lk(g_lock);
        const auto ms = GetTickCount64();
        for (const auto& [id, s] : g_seen)
            if (ms - s.at < 5000 && s.speed >= 0.5) { char line[48]; std::snprintf(line, sizeof line, "speed=%08X,%.2f\n", unsigned(id), s.speed); speeds += line; }
        for (const auto& [id, p] : g_places) {
            char line[128]; std::snprintf(line, sizeof line, "place=%08X,%.2f,%.2f,%.2f,%.3f\n", unsigned(id), p.v[0], p.v[1], p.v[2], p.v[3]); speeds += line;
        }
    }
    if (key.empty()) { logger::Write("Saved hover: save name unreadable; no record (hover %s)", now.vehicle ? "on" : "off"); return; }
    if (fvopaths::Dir().empty()) return;
    const auto file = FileFor(key);
    if (!now.vehicle && speeds.empty()) {
        // Hover off: an older record under this name (a reused quicksave or autosave slot) must not come back.
        if (DeleteFileW(file.c_str())) logger::Write("Saved hover: save '%s' (key %s): hover off, old record removed", raw, key.c_str());
        else logger::Write("Saved hover: save '%s' (key %s): hover off, nothing recorded", raw, key.c_str());
        return;
    }
    CreateDirectoryW(Folder().c_str(), nullptr);
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << flightsavelogic::Format(now) << speeds;  // older builds read the first lines only
    logger::Write("OBS system=traffic.speeds event=saved cars=%zu", std::size_t(std::count(speeds.begin(), speeds.end(), '\n')));
    out.close();
    logger::Write("Saved hover: save '%s' (key %s): vehicle %08X at z %.1f, gear %d %s", raw, key.c_str(), now.vehicle, double(now.z), now.gear,
        out ? "recorded" : "NOT recorded (file write failed)");
}

void OnLoad(const char* saveName) {
    char raw[300];
    const bool named = CopyName(saveName, raw, sizeof raw);
    // Use the existing protected copy only. Do not alias distinct names by sanitizing punctuation.
    if (named && std::char_traits<char>::length(raw) < sizeof raw - 1) trafficprofile::NoteLoadedName(raw);
    const std::string key = named ? flightsavelogic::Key(raw) : std::string();
    std::lock_guard lk(g_lock);
    g_now = {};
    g_pending = false; g_firstAsk = 0; g_requestKey = key;
    g_seen.clear(); g_savedSpeeds.clear(); g_places.clear(); g_loadedVehicles.clear();
    if (key.empty()) { logger::Write("Saved hover: load name unreadable; the vehicle loads as before"); return; }
    std::ifstream in(FileFor(key), std::ios::binary);
    if (!in) { logger::Write("Saved hover: load '%s' (key %s): no record", raw, key.c_str()); return; }
    std::stringstream text; text << in.rdbuf();
    std::istringstream lines(text.str());
    for (std::string line; std::getline(lines, line);) {
        unsigned id = 0; double v = 0;
        if (std::sscanf(line.c_str(), "speed=%X,%lf", &id, &v) == 2 && id && std::isfinite(v) && v > 0 && v <= 150) { g_savedSpeeds[id] = v; g_loadedVehicles.insert(id); }
        Spot p{};
        if (std::sscanf(line.c_str(), "place=%X,%lf,%lf,%lf,%lf", &id, &p.v[0], &p.v[1], &p.v[2], &p.v[3]) == 5 && id &&
            std::isfinite(p.v[0]) && std::isfinite(p.v[1]) && std::isfinite(p.v[2]) && std::isfinite(p.v[3])) { g_places[id] = p; g_loadedVehicles.insert(id); }
    }
    logger::Write("OBS system=traffic.speeds event=loaded cars=%zu", g_savedSpeeds.size());
    flightsavelogic::Record r;
    if (!flightsavelogic::Parse(text.str(), r)) { logger::Write("Saved hover: load '%s' (key %s): record unreadable; ignored", raw, key.c_str()); return; }
    g_request = r; g_pending = true;
    logger::Write("Saved hover: load '%s' (key %s): vehicle %08X was hovering at z %.1f, gear %d; waiting for you at its wheel",
        raw, key.c_str(), r.vehicle, double(r.z), r.gear);
}

void Track(std::uint32_t vehicle, double x, double y) {
    std::lock_guard lk(g_lock);
    auto& s = g_seen[vehicle];
    const auto ms = GetTickCount64();
    if (s.at && ms - s.at < 500) return;
    const double v = s.at && ms - s.at < 2000 ? std::hypot(x - s.x, y - s.y) * 1000.0 / double(ms - s.at) : 0.0;
    s = { x, y, v <= 150.0 ? v : 0.0, ms };
}

bool SavedSpeed(std::uint32_t vehicle, double& speed) {
    std::lock_guard lk(g_lock);
    const auto it = g_savedSpeeds.find(vehicle);
    if (it == g_savedSpeeds.end()) return false;
    speed = it->second; g_savedSpeeds.erase(it);
    return true;
}

void SetPlace(std::uint32_t vehicle, double x, double y, double z, double heading) {
    std::lock_guard lk(g_lock);
    g_places[vehicle] = { { x, y, z, heading } };
    if (vehicle) g_loadedVehicles.insert(vehicle);
}
bool Place(std::uint32_t vehicle, double (&out)[4]) {
    std::lock_guard lk(g_lock);
    const auto it = g_places.find(vehicle);
    if (it == g_places.end()) return false;
    for (int i = 0; i < 4; ++i) out[i] = it->second.v[i];
    return true;
}
bool KnownVehicle(std::uint32_t vehicle) {
    if (!vehicle) return false;
    std::lock_guard lk(g_lock);
    return g_loadedVehicles.count(vehicle) != 0;
}

bool TakeRestore(std::uint32_t driven, double z, int& gear) {
    std::lock_guard lk(g_lock);
    if (!g_pending) return false;
    const unsigned long long now = GetTickCount64();
    if (!g_firstAsk) g_firstAsk = now;
    const auto verdict = flightsavelogic::Decide(g_request, driven, z, now - g_firstAsk);
    if (verdict == flightsavelogic::Verdict::Wait) return false;
    g_pending = false;
    if (verdict != flightsavelogic::Verdict::Restore) {
        logger::Write("Saved hover: not restored (%s): saved vehicle %08X z %.1f, now driving %08X z %.1f, %.1f s after the world came back",
            flightsavelogic::Name(verdict), g_request.vehicle, double(g_request.z), driven, z, (now - g_firstAsk) / 1000.0);
        return false;
    }
    gear = g_request.gear;
    logger::Write("Saved hover: restoring on vehicle %08X at z %.1f (saved %.1f), gear %d, %.1f s after the world came back",
        driven, z, double(g_request.z), gear, (now - g_firstAsk) / 1000.0);
    return true;
}
}
