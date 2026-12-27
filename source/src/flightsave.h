#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Saved hover (2026-11-17): a save made while the player hovers keeps a small record, FlightStates\<save>.txt next to
// FVO's settings, and loading that save turns the hover back on at the same spot instead of letting the vehicle drop.
// Rules: flightsavelogic.h. Saves without a record (older saves, hover off, no Traffic Addon: the SaveGame hook is
// installed only with the addon since 1.2.1) load exactly as before.
namespace flightsave {
// vehicleflight::PlayerTick, main thread: the player's own manual hover now (vehicle 0 = not hovering).
void Publish(std::uint32_t vehicle, float x, float y, float z, int gear);
// Continuity (2026-12-26, the user: "all things that would need saving to ensure continuity"): other modules keep their
// own lines ("tag=...") in the same per-save record. Section: main thread, what is true now ("" = nothing). Loaded: the
// loaded save's lines of that tag, once the load has finished; `generation` tells one load from the next.
void Section(const char* tag, const std::string& lines);
bool Loaded(const char* tag, unsigned& generation, std::vector<std::string>& values);
bool Ready();  // false while a save is loading: the record is the save's then, not yet anybody's to write
void OnLoaded();  // the game's load routine returned
// Back at the main menu: nothing of the world just left is true for the next one. A new game then starts with no record.
void Forget();
// SaveGame hook, before the game writes the save: record (or remove) this save's hover.
void OnSave(const char* saveName);
// LoadGame hook, before the game loads: forget the old world's hover and read this save's record as a request.
void OnLoad(const char* saveName);
// vehicleflight::PlayerTick, main thread, while hover is off: true once = turn the hover on now with this gear.
// driven: the vehicle the player drives (form id, 0 none); z its height.
bool TakeRestore(std::uint32_t driven, double z, int& gear);
// Traffic speeds (2026-12-24): kept in the same per-save record, so a car loads moving. Track: main thread, any traffic car;
// SavedSpeed: true once per car per load.
void Track(std::uint32_t vehicle, double x, double y);
bool SavedSpeed(std::uint32_t vehicle, double& speed);
// Where empty vehicles belong: x, y, z, heading. Written into and read from the same per-save record.
void SetPlace(std::uint32_t vehicle, double x, double y, double z, double heading);
bool Place(std::uint32_t vehicle, double (&out)[4]);
// True when this vehicle appeared in the loaded save's FlightStates record (moving or parked) or had a place recorded.
bool KnownVehicle(std::uint32_t vehicle);
}
