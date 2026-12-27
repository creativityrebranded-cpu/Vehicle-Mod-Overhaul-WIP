#pragma once
// Abandoned vehicles (2026-12-26, the user: "intentional and unintentional ... different responses"; "unless it's my
// vehicle after some time in game it will and should get cleared"). Intentional: the player left it, or a driver parked
// it. Unintentional: the driver died or the car was wrecked. Both are cleared after a while; the player's own never.
namespace abandoned_vehicle_rules {
enum Kind : int { kIntentional = 0, kUnintentional = 1 };
constexpr int kDefaultHours = 24;  // in-game hours; settings.ini [Vehicles] clearAbandonedHours, 0 = never clear
constexpr Kind KindWhenLeft(bool playerLeft, bool driverDead, bool wrecked) {
    return !playerLeft && (driverDead || wrecked) ? kUnintentional : kIntentional;
}
constexpr bool Due(double nowDays, double sinceDays, int hours) {
    return hours > 0 && sinceDays >= 0 && (nowDays - sinceDays) * 24.0 >= double(hours);
}
// A car the player takes joins the garage list (2026-12-26, the user: "you can keep a garage list") and never expires.
// Each entry gets one of these names once; the save keeps it.
constexpr const char* kKeyNames[] = {
    "Nightjar", "Halcyon", "Vesper", "Kestrel", "Juniper", "Marlin", "Aurora", "Drifter", "Ember", "Peregrine", "Solstice",
    "Wayfarer", "Meridian", "Osprey", "Zephyr", "Larkspur", "Cinder", "Harrier", "Tundra", "Lodestar", "Sable", "Foxglove",
    "Corsair", "Mistral", "Heron", "Obsidian", "Saffron", "Skylark", "Bramble", "Tempest", "Quill", "Nimbus" };
constexpr int kKeyNameCount = int(sizeof(kKeyNames) / sizeof(kKeyNames[0]));
static_assert(KindWhenLeft(true, true, true) == kIntentional);
static_assert(KindWhenLeft(false, true, false) == kUnintentional && KindWhenLeft(false, false, false) == kIntentional);
static_assert(Due(2.0, 1.0, 24) && !Due(1.9, 1.0, 24) && !Due(100.0, 1.0, 0) && !Due(0.5, 1.0, 24));
}
