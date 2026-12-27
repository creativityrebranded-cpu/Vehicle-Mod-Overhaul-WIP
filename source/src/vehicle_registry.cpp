#include "vehicle_registry.h"

namespace vehicle_registry {
std::recursive_mutex& Lock() { static std::recursive_mutex m; return m; }
Table& Records() { static Table t; return t; }
bool Has(std::uint32_t id, std::uint32_t mark) { std::lock_guard l(Lock()); return Records().Has(id, mark); }
bool Set(std::uint32_t id, std::uint32_t mark) { std::lock_guard l(Lock()); return Records().Set(id, mark); }
bool Unset(std::uint32_t id, std::uint32_t mark) { std::lock_guard l(Lock()); return Records().Unset(id, mark); }
std::vector<std::uint32_t> With(std::uint32_t mark) { std::lock_guard l(Lock()); return Records().With(mark); }
#define LOCKED std::lock_guard l(Lock()); auto& t = Records()
void Remember(std::uint32_t id, std::uint32_t base, bool actor) { LOCKED; auto& n = t.names[id]; n.base = base; n.actor = actor; }
bool NameOf(std::uint32_t id, Name& out) { LOCKED; const auto it = t.names.find(id); if (it == t.names.end()) return false; out = it->second; return true; }
bool TellReused(std::uint32_t id) { LOCKED; auto& n = t.names[id]; const bool first = !n.told; n.told = true; return first; }
void MadeDriver(std::uint32_t driver, std::uint32_t vehicle, bool adopted) { LOCKED; t.Made(driver, vehicle, adopted); }
bool PersonOf(std::uint32_t driver, Person& out) { LOCKED; const auto it = t.people.find(driver); if (it == t.people.end()) return false; out = it->second; return true; }
Pairs MadeDrivers() { LOCKED; Pairs o; for (const auto& [id, p] : t.people) if (p.made) o[id] = p.vehicle; return o; }
Pairs LinkedDrivers() { LOCKED; Pairs o; for (const auto& [id, p] : t.people) if (p.linked) o[id] = p.seatedIn; return o; }
std::uint32_t DriverFor(std::uint32_t vehicle) { LOCKED; return t.DriverFor(vehicle); }
bool Link(std::uint32_t driver, std::uint32_t vehicle) { LOCKED; return t.Link(driver, vehicle); }
void Unlink(std::uint32_t driver) { LOCKED; t.Unlink(driver); }
void ForgetDriver(std::uint32_t driver) { LOCKED; t.people.erase(driver); }
void MadeVehicle(std::uint32_t id) { LOCKED; auto& v = t.At(id).live; v.made = true; v.uncollected = false; }
bool IsMadeVehicle(std::uint32_t id) { LOCKED; const auto* c = t.Find(id); return c && c->live.made; }
std::vector<std::uint32_t> MadeVehicles() { LOCKED; std::vector<std::uint32_t> o; for (const auto& [id, c] : t.cars) if (c.live.made) o.push_back(id); return o; }
void Uncollected(std::uint32_t id, bool on) { LOCKED; if (on) t.At(id).live.uncollected = true; else if (auto* c = t.Find(id)) c->live.uncollected = false; }
bool IsUncollected(std::uint32_t id) { LOCKED; const auto* c = t.Find(id); return c && c->live.uncollected; }
void ClearLive() { LOCKED; t.ClearLive(); }
#undef LOCKED
}
