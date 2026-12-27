#include "flightsave.h"
#include "vehicle_registry.h"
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
std::map<std::string, std::string> g_sections;        // this world's lines from other modules
std::vector<std::string> g_loadedLines;               // the loaded save's lines
unsigned g_generation = 0; bool g_ready = false;
double g_nowX = 0, g_nowY = 0, g_requestX = 0, g_requestY = 0; bool g_requestAt = false;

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

void Section(const char* tag, const std::string& lines) {
    std::lock_guard lk(g_lock);
    if (lines.empty()) g_sections.erase(tag); else g_sections[tag] = lines;
}
bool Loaded(const char* tag, unsigned& generation, std::vector<std::string>& values) {
    std::lock_guard lk(g_lock);
    if (!g_ready || generation == g_generation) return false;
    generation = g_generation; values.clear();
    const std::string head = std::string(tag) + "=";
    for (const auto& line : g_loadedLines) if (line.rfind(head, 0) == 0) values.push_back(line.substr(head.size()));
    return true;
}
bool Ready() { std::lock_guard lk(g_lock); return g_ready; }
void OnLoaded() { std::lock_guard lk(g_lock); g_ready = true; }
void Forget() {
    std::lock_guard lk(g_lock);
    g_now = {};
    g_pending = false; g_firstAsk = 0; g_requestKey.clear();
    { std::lock_guard record(vehicle_registry::Lock()); vehicle_registry::Records().cars.clear(); }
    g_sections.clear(); g_loadedLines.clear(); ++g_generation; g_ready = true; g_requestAt = false;
}
void Publish(std::uint32_t vehicle, float x, float y, float z, int gear) {
    std::lock_guard lk(g_lock);
    g_nowX = x; g_nowY = y;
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
        { std::lock_guard record(vehicle_registry::Lock()); speeds += vehicle_registry::Records().Save(GetTickCount64()); }  // every vehicle, one line each
        for (const auto& [tag, lines] : g_sections) speeds += lines;
        if (now.vehicle) { char line[64]; std::snprintf(line, sizeof line, "at=%.2f,%.2f\n", g_nowX, g_nowY); speeds += line; }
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
    logger::Write("OBS system=record event=saved lines=%zu bytes=%zu", std::size_t(std::count(speeds.begin(), speeds.end(), '\n')), speeds.size());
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
    { std::lock_guard record(vehicle_registry::Lock()); vehicle_registry::Records().cars.clear(); }
    g_sections.clear(); g_loadedLines.clear(); ++g_generation; g_ready = false; g_requestAt = false;
    if (key.empty()) { logger::Write("Saved hover: load name unreadable; the vehicle loads as before"); return; }
    std::ifstream in(FileFor(key), std::ios::binary);
    if (!in) { logger::Write("Saved hover: load '%s' (key %s): no record", raw, key.c_str()); return; }
    std::stringstream text; text << in.rdbuf();
    std::istringstream lines(text.str());
    for (std::string line; std::getline(lines, line);) {
        g_loadedLines.push_back(line);
        if (std::sscanf(line.c_str(), "at=%lf,%lf", &g_requestX, &g_requestY) == 2) g_requestAt = true;
    }
    {
        std::lock_guard record(vehicle_registry::Lock());
        auto& records = vehicle_registry::Records();
        const int cars = records.Load(g_loadedLines, GetTickCount64());
        logger::Write("OBS system=record event=loaded vehicles=%d taken=%zu garage=%zu left=%zu traffic=%zu", cars, records.With(vehicle_registry::Took).size(),
            records.With(vehicle_registry::Garage).size(), records.With(vehicle_registry::Empty).size(), records.With(vehicle_registry::Traffic).size());
    }
    flightsavelogic::Record r;
    if (!flightsavelogic::Parse(text.str(), r)) { logger::Write("Saved hover: load '%s' (key %s): record unreadable; ignored", raw, key.c_str()); return; }
    g_request = r; g_pending = true;
    logger::Write("Saved hover: load '%s' (key %s): vehicle %08X was hovering at z %.1f, gear %d; waiting for you at its wheel",
        raw, key.c_str(), r.vehicle, double(r.z), r.gear);
}

void Track(std::uint32_t vehicle, double x, double y) {
    std::lock_guard record(vehicle_registry::Lock());
    auto& car = vehicle_registry::Records().At(vehicle);
    const auto ms = GetTickCount64();
    if (car.seenAt && ms - car.seenAt < 500) return;
    const double v = car.seenAt && ms - car.seenAt < 2000 ? std::hypot(x - car.seenX, y - car.seenY) * 1000.0 / double(ms - car.seenAt) : car.resume ? car.speed : 0.0;
    car.seenX = x; car.seenY = y; car.seenAt = ms; car.speed = v <= 150.0 ? v : 0.0;
}

bool SavedSpeed(std::uint32_t vehicle, double& speed) {
    std::lock_guard record(vehicle_registry::Lock());
    auto* car = vehicle_registry::Records().Find(vehicle);
    if (!car || !car->resume) return false;
    speed = car->speed; car->resume = false;
    return true;
}

void SetPlace(std::uint32_t vehicle, double x, double y, double z, double heading) {
    if (!vehicle) return;
    std::lock_guard record(vehicle_registry::Lock());
    auto& car = vehicle_registry::Records().At(vehicle);
    car.place[0] = x; car.place[1] = y; car.place[2] = z; car.place[3] = heading; car.marks |= vehicle_registry::Placed;
}
bool Place(std::uint32_t vehicle, double (&out)[4]) {
    std::lock_guard record(vehicle_registry::Lock());
    const auto* car = vehicle_registry::Records().Find(vehicle);
    if (!car || !car->Is(vehicle_registry::Placed)) return false;
    for (int i = 0; i < 4; ++i) out[i] = car->place[i];
    return true;
}
bool KnownVehicle(std::uint32_t vehicle) {
    std::lock_guard record(vehicle_registry::Lock());
    const auto* car = vehicle_registry::Records().Find(vehicle);
    return car && (car->loaded || car->Is(vehicle_registry::Placed));
}

bool TakeRestore(std::uint32_t driven, double z, int& gear) {
    std::lock_guard lk(g_lock);
    if (!g_pending) return false;
    const unsigned long long now = GetTickCount64();
    if (!g_firstAsk) g_firstAsk = now;
    // The game can bring the car back under a new id (2026-12-26 04:31: FF01961E -> FF019A16, same height): same spot = same car.
    if (driven && driven != g_request.vehicle && g_requestAt && std::hypot(g_nowX - g_requestX, g_nowY - g_requestY) < 5.0 &&
        std::fabs(z - g_request.z) <= flightsavelogic::kMaxMove) g_request.vehicle = driven;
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
