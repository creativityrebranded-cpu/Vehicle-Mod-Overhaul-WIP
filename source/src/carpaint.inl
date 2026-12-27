// Per-car paint (2026-12-26). The game keeps vehicle paint with the player, one record per vehicle TYPE, and paints a loaded car
// from it in FUN_14219EAB0(ref) -> FUN_1413115E0(data, type, out). Both calls are redirected: for a car this mod named, the look-up
// answers with a record made for that car instead. Nothing of the player's records is written, so their own paint is untouched.
// Record (40 bytes): 3 zones of float r, g, b (0..1), then a mask of the zones that are set.
namespace carpaint {
struct Record { float zone[3][3]; std::int32_t mask; };
static_assert(sizeof(Record) == 40);
using Paint_t = void (*)(std::uintptr_t);
using Find_t = std::uint64_t (*)(std::uintptr_t, std::int32_t, Record*);
inline Paint_t g_paint = nullptr;
inline Find_t g_find = nullptr;
inline thread_local const Record* g_use = nullptr;

inline void Rgb(float h, float s, float v, float* out) {
    h = std::fmod(h, 360.0f) / 60.0f;
    const float c = v * s, x = c * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f)), m = v - c;
    const int i = int(h);
    const float r = i == 0 || i == 5 ? c : i == 1 || i == 4 ? x : 0, g = i == 1 || i == 2 ? c : i == 0 || i == 3 ? x : 0, b = i == 3 || i == 4 ? c : i == 2 || i == 5 ? x : 0;
    out[0] = r + m; out[1] = g + m; out[2] = b + m;
}
// Colour theory: a mostly muted body, a darker neighbouring hue for the trim, a small bright accent from across the wheel.
inline Record Make(std::uint32_t seed) {
    seed *= 2654435761u; seed ^= seed >> 15; seed *= 2246822519u; seed ^= seed >> 13;
    const float hue = float(seed % 360u);
    const bool bright = (seed >> 9) % 5u == 0;
    const float sat = bright ? 0.75f : 0.15f + float((seed >> 12) % 35u) / 100.0f;
    const float val = bright ? 0.75f : 0.20f + float((seed >> 18) % 55u) / 100.0f;
    Record r{};
    Rgb(hue, sat, val, r.zone[0]);
    Rgb(hue + 30.0f, sat * 0.8f, val * 0.55f, r.zone[1]);
    Rgb(hue + 180.0f, 0.65f, 0.80f, r.zone[2]);
    r.mask = 7;
    return r;
}
}
