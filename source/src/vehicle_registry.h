#pragma once
// The vehicle record (2026-12-26, DESIGN.md): the one place that says what is true about a vehicle, and the one thing saved about it.
// Whose it is, its type, its driver, its damage, where it belongs, its speed and its traffic spot. Systems keep no list of their own
// for any of these. One "car=" line per vehicle in the save's record; the ten older formats are read once (Import).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "trafficpair.h"

namespace vehicle_registry {
enum Mark : std::uint32_t {
	Took = 1,        // the player's now: stolen, given or taken over
	Own = 2,         // the player's own, or a follower's: never expires
	Garage = 4,      // kept in the garage, under `name`
	Picked = 8,      // the garage car a summon brings
	Empty = 16,      // left standing: leftKind, leftAt
	Placed = 32,     // place says where it belongs
	DriverDied = 64, // its driver died: nobody is drawn in it again
	Traffic = 128,   // a traffic car: spot, driver
};
struct Hurt {        // damage; only `amount` is saved
	std::uint32_t lastDriver = 0, lastShooter = 0; float amount = 0, wreckZ = 0;
	std::uint64_t lastHit = 0, lastHeal = 0, quietSince = 0, wreckRenew = 0, wreckAt = 0;
	unsigned hits = 0, fallSamples = 0; bool wrecked = false; int lastSide = 0;
};
struct Live {        // true only while this game runs, never saved
	bool made = false, uncollected = false;  // traffic made or reused it since the load; made but not yet handed to its slot
	trafficpair::PairHealth health = trafficpair::PairHealth::Unproven; std::uint64_t notSeatedSince = 0, lastObservation = 0; std::uint32_t healthDriver = 0;
	bool Any() const { return made || uncollected; }
};
struct Person {      // a traffic driver, while this game runs
	std::uint32_t vehicle = 0, seatedIn = 0;           // the car it was made for; the car it was last seen sitting in
	bool made = false, linked = false, adopted = false;  // ours; seen in a traffic car, whoever made it; lent to a car that is not ours
};
struct Name { std::uint32_t base = 0; bool actor = false, told = false; };  // what an id named when it was made or adopted: the game reuses ids
struct Car {
	std::uint32_t id = 0, base = 0, driver = 0, driverBase = 0, marks = 0;
	Hurt hurt; Live live;
	std::string name, spot;
	std::uint32_t orderNpc = 0; int order = 0;   // the follower driving it on your order
	double orderX = 0, orderY = 0;               // where that order sends it (guard spot); 0,0 = none saved
	std::string ride;                           // you ride in it as a passenger: driver, control, travel, gear
	int leftKind = 0; double leftAt = 0;
	double place[4] = {};                       // x, y, z, heading
	double at[3] = {}; bool haveAt = false;     // where it stood when last seen: finds it again if the game renumbers it on load
	double speed = 0;                           // m/s, measured while it drives
	std::uint32_t lastRider = 0;                // who last drove it (not saved)
	double seenX = 0, seenY = 0; std::uint64_t seenAt = 0;  // the measurement behind speed (not saved)
	bool resume = false, loaded = false;        // resume: speed came with the save and is still to be used once; loaded: named by the save
	bool Is(std::uint32_t mark) const { return (marks & mark) != 0; }
};

inline bool Worth(const Car& c, std::uint64_t now) {
	return c.marks || c.hurt.amount > 0 || c.order || !c.ride.empty() || (c.speed >= 0.5 && (c.resume || now - c.seenAt < 5000));
}
inline std::string Clean(const std::string& s) { std::string o; for (const char ch : s) if (ch != ';' && ch != '\n' && ch != '\r') o += ch; return o; }
inline std::string Format(const Car& c, std::uint64_t now) {
	char b[96]; std::string o;
	const auto add = [&](const char* f, auto... v) { std::snprintf(b, sizeof b, f, v...); o += b; };
	add("car=%08X;base=%08X;marks=%X", unsigned(c.id), unsigned(c.base), unsigned(c.marks));
	if (c.driver) add(";driver=%08X,%08X", unsigned(c.driver), unsigned(c.driverBase));
	if (c.hurt.amount > 0) add(";damage=%.1f", double(c.hurt.amount));
	if (c.Is(Empty)) add(";left=%d,%.5f", c.leftKind, c.leftAt);
	if (c.Is(Placed)) add(";place=%.2f,%.2f,%.2f,%.3f", c.place[0], c.place[1], c.place[2], c.place[3]);
	if (c.speed >= 0.5 && (c.resume || now - c.seenAt < 5000)) add(";speed=%.2f", c.speed);
	if (c.haveAt) add(";at=%.2f,%.2f,%.2f", c.at[0], c.at[1], c.at[2]);  // optional: older builds skip it
	if (c.order) add(";order=%08X,%d", unsigned(c.orderNpc), c.order);
	if (c.order && (c.orderX != 0 || c.orderY != 0)) add(";ordat=%.1f,%.1f", c.orderX, c.orderY);  // optional: older builds skip it
	if (!c.ride.empty()) o += ";ride=" + Clean(c.ride);
	if (!c.spot.empty()) o += ";spot=" + Clean(c.spot);
	if (!c.name.empty()) o += ";name=" + Clean(c.name);
	return o + "\n";
}
inline bool Parse(const std::string& line, Car& c) {
	if (line.rfind("car=", 0) != 0) return false;
	c = {}; c.loaded = true;
	for (std::size_t at = 0; at < line.size();) {
		auto end = line.find(';', at); if (end == std::string::npos) end = line.size();
		const std::string part = line.substr(at, end - at); at = end + 1;
		const auto eq = part.find('='); if (eq == std::string::npos) continue;
		const std::string key = part.substr(0, eq); std::string v = part.substr(eq + 1);
		while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
		unsigned a = 0, d = 0; int k = 0; double x[4] = {};
		if (key == "car") c.id = unsigned(std::strtoul(v.c_str(), nullptr, 16));
		else if (key == "base") c.base = unsigned(std::strtoul(v.c_str(), nullptr, 16));
		else if (key == "marks") c.marks = unsigned(std::strtoul(v.c_str(), nullptr, 16));
		else if (key == "driver") { if (std::sscanf(v.c_str(), "%x,%x", &a, &d) >= 1) { c.driver = a; c.driverBase = d; } }
		else if (key == "damage") { const float f = std::strtof(v.c_str(), nullptr); if (std::isfinite(f) && f > 0) c.hurt.amount = f; }
		else if (key == "left") { if (std::sscanf(v.c_str(), "%d,%lf", &k, &x[0]) == 2) { c.leftKind = k; c.leftAt = x[0]; } }
		else if (key == "place") { if (std::sscanf(v.c_str(), "%lf,%lf,%lf,%lf", &x[0], &x[1], &x[2], &x[3]) == 4 && std::isfinite(x[0] + x[1] + x[2] + x[3])) for (int i = 0; i < 4; ++i) c.place[i] = x[i]; else c.marks &= ~std::uint32_t(Placed); }
		else if (key == "speed") { const double f = std::strtod(v.c_str(), nullptr); if (std::isfinite(f) && f > 0 && f <= 150) { c.speed = f; c.resume = true; } }
		else if (key == "at") { double p[3]; if (std::sscanf(v.c_str(), "%lf,%lf,%lf", &p[0], &p[1], &p[2]) == 3 && std::isfinite(p[0] + p[1] + p[2])) { c.at[0] = p[0]; c.at[1] = p[1]; c.at[2] = p[2]; c.haveAt = true; } }
		else if (key == "ordat") { double x = 0, y = 0; if (std::sscanf(v.c_str(), "%lf,%lf", &x, &y) == 2) { c.orderX = x; c.orderY = y; } }
		else if (key == "order") { if (std::sscanf(v.c_str(), "%x,%d", &a, &k) == 2 && a && k >= 1 && k <= 6) { c.orderNpc = a; c.order = k; } }
		else if (key == "ride") c.ride = v;
		else if (key == "spot") c.spot = v;
		else if (key == "name") c.name = v;
	}
	return c.id != 0;
}

class Table {
public:
	struct Order { std::uint32_t vehicle, npc; int order; double x = 0, y = 0; };
	std::map<std::uint32_t, Car> cars;
	std::map<std::uint32_t, Person> people;  // by driver
	std::map<std::uint32_t, Name> names;
	Car* Find(std::uint32_t id) { const auto it = cars.find(id); return it == cars.end() ? nullptr : &it->second; }
	Car& At(std::uint32_t id) { auto& c = cars[id]; c.id = id; return c; }
	bool Has(std::uint32_t id, std::uint32_t mark) const { const auto it = cars.find(id); return it != cars.end() && it->second.Is(mark); }
	bool Set(std::uint32_t id, std::uint32_t mark) { if (!id) return false; auto& c = At(id); const bool fresh = !c.Is(mark); c.marks |= mark; return fresh; }
	bool Unset(std::uint32_t id, std::uint32_t mark) { auto* c = Find(id); if (!c || !c->Is(mark)) return false; c->marks &= ~mark; return true; }
	std::vector<std::uint32_t> With(std::uint32_t mark) const { std::vector<std::uint32_t> o; for (const auto& [id, c] : cars) if (c.Is(mark)) o.push_back(id); return o; }
	void UnsetAll(std::uint32_t mark) { for (auto& [id, c] : cars) c.marks &= ~mark; }
	std::uint32_t Picked_() const { for (const auto& [id, c] : cars) if (c.Is(Picked)) return id; return 0; }
	void Pick(std::uint32_t id) { UnsetAll(Picked); if (id) Set(id, Picked); }
	// The same car under a new id (the game lost it and it was made again): everything true about it goes along.
	void Rename(std::uint32_t from, std::uint32_t to) {
		const auto it = cars.find(from); if (it == cars.end() || !to || from == to) return;
		Car c = it->second; cars.erase(it); c.id = to; c.live = cars[to].live; cars[to] = c;
	}
	// 2026-12-27 (the user's save came back with the car under a new number, FF103708 -> FF01A485): a recorded car whose number no
	// longer holds that model is the car of that model standing where it was (3 m), or, for the ride, the one you are sitting in.
	struct Seen { std::uint32_t id, base; double x, y, z; bool player; };
	std::uint32_t Match(std::uint32_t old, const std::vector<Seen>& seen) const {
		const auto it = cars.find(old); if (it == cars.end() || !it->second.base) return 0;
		const Car& c = it->second;
		for (const auto& s : seen) if (s.id == old && s.base == c.base) return 0;  // still there under its own number
		std::uint32_t best = 0; double bestD = 3.0;
		for (const auto& s : seen) {
			if (s.base != c.base || s.id == old) continue;
			const auto other = cars.find(s.id);
			if (other != cars.end() && other->second.loaded) continue;  // that number is another saved car
			if (s.player && !c.ride.empty()) return s.id;
			if (!c.haveAt) continue;
			const double d = std::sqrt((s.x - c.at[0]) * (s.x - c.at[0]) + (s.y - c.at[1]) * (s.y - c.at[1]) + (s.z - c.at[2]) * (s.z - c.at[2]));
			if (d < bestD) { bestD = d; best = s.id; }
		}
		return best;
	}
	void Erase(std::uint32_t id) { auto* c = Find(id); if (!c) return; if (!c->live.Any()) { cars.erase(id); return; } const Live live = c->live; *c = {}; c->id = id; c->live = live; }
	void ClearLive() { people.clear(); for (auto& [id, c] : cars) c.live = {}; }  // a save was loaded
	// Drivers. A driver is ours (made) or only seen in a traffic car (linked); one entry says both.
	void Made(std::uint32_t driver, std::uint32_t vehicle, bool adopted = false) { auto& p = people[driver]; p.vehicle = vehicle; p.made = true; p.adopted = p.adopted || adopted; }
	bool Link(std::uint32_t driver, std::uint32_t vehicle) { auto& p = people[driver]; const bool first = !p.linked; p.linked = true; p.seatedIn = vehicle; return first; }
	void Unlink(std::uint32_t driver) { const auto it = people.find(driver); if (it == people.end()) return; it->second.linked = false; it->second.seatedIn = 0; if (!it->second.made) people.erase(it); }
	std::uint32_t DriverFor(std::uint32_t vehicle) const { for (const auto& [id, p] : people) if (p.made && p.vehicle == vehicle) return id; return 0; }
	void Orders(const std::vector<Order>& now) { for (auto& [id, c] : cars) { c.order = 0; c.orderNpc = 0; c.orderX = c.orderY = 0; } for (const auto& o : now) if (o.vehicle) { auto& c = At(o.vehicle); c.orderNpc = o.npc; c.order = o.order; c.orderX = o.x; c.orderY = o.y; } }
	std::vector<Order> Orders() const { std::vector<Order> o; for (const auto& [id, c] : cars) if (c.order) o.push_back({ id, c.orderNpc, c.order, c.orderX, c.orderY }); return o; }
	void Ride(std::uint32_t vehicle, const std::string& how) { for (auto& [id, c] : cars) if (id != vehicle) c.ride.clear(); if (vehicle) At(vehicle).ride = how; }
	std::uint32_t Ridden(std::string& how) const { for (const auto& [id, c] : cars) if (!c.ride.empty()) { how = c.ride; return id; } return 0; }
	// Traffic: one car per spot. spot = "world|key|bits" (1 being placed, 2 surplus). vehicle 0 empties the spot.
	static std::string SpotName(const std::string& world, const std::string& key) { return Clean(world) + "|" + Clean(key) + "|"; }
	void SaveSpot(const std::string& world, const std::string& key, std::uint32_t vehicle, std::uint32_t driver, std::uint32_t base, int bits) {
		const auto name = SpotName(world, key);
		for (auto& [id, c] : cars) if (id != vehicle && c.Is(Traffic) && c.spot.rfind(name, 0) == 0) { c.marks &= ~std::uint32_t(Traffic); c.spot.clear(); c.driver = 0; }
		if (!vehicle) return;
		auto& c = At(vehicle);
		if (c.base && base && c.base != base) { const Live live = c.live; c = {}; c.id = vehicle; c.live = live; }  // the game reused the id: the old car's record is not this one's
		if (base) c.base = base;
		c.driver = driver; c.spot = name + std::to_string(bits); c.marks |= Traffic;
	}
	struct SpotRow { std::string key; std::uint32_t vehicle, driver, base; int bits; };
	std::vector<SpotRow> Spots(const std::string& world) const {
		std::vector<SpotRow> rows; const auto head = Clean(world) + "|";
		for (const auto& [id, c] : cars) {
			const auto bar = c.spot.rfind('|');
			if (!c.Is(Traffic) || c.spot.rfind(head, 0) != 0 || bar == std::string::npos || bar < head.size()) continue;
			rows.push_back({ c.spot.substr(head.size(), bar - head.size()), id, c.driver, c.base, std::atoi(c.spot.c_str() + bar + 1) });
		}
		return rows;
	}
	std::string Save(std::uint64_t now) const { std::string o; for (const auto& [id, c] : cars) if (id && Worth(c, now)) o += Format(c, now); return o; }
	// A whole save record. One written by this version has only car= lines; older ones have a line per system.
	int Load(const std::vector<std::string>& lines, std::uint64_t now) {
		cars.clear(); bool modern = false;
		for (const auto& l : lines) { Car c; if (Parse(l, c)) { modern = true; cars[c.id] = c; } }
		if (!modern) for (const auto& l : lines) Import(l);
		for (auto& [id, c] : cars) { c.loaded = true; if (c.hurt.amount > 0) c.hurt.lastHit = c.hurt.lastHeal = c.hurt.quietSince = now; }
		return int(cars.size());
	}
	void Import(const std::string& line) {
		unsigned id = 0, base = 0; int kind = 0; double v[4] = {}; char name[48] = {};
		if (std::sscanf(line.c_str(), "dmg=%x,%lf", &id, &v[0]) == 2) { if (id && std::isfinite(v[0]) && v[0] > 0) At(id).hurt.amount = float(v[0]); }
		else if (std::sscanf(line.c_str(), "job=%x,%x,%d", &id, &base, &kind) == 3) { if (id && base && kind >= 1 && kind <= 6) { auto& c = At(id); c.orderNpc = base; c.order = kind; } }
		else if (std::sscanf(line.c_str(), "ride=%x,%47[^\r\n]", &id, name) == 2) { if (id) At(id).ride = name; }
		else if (std::sscanf(line.c_str(), "took=%x", &id) == 1) Set(id, Took);
		else if (std::sscanf(line.c_str(), "own=%x", &id) == 1) Set(id, Own);
		else if (std::sscanf(line.c_str(), "garagepick=%x", &id) == 1) { if (id) Pick(id); }
		else if (std::sscanf(line.c_str(), "garage=%x,%x,%47[^\r\n]", &id, &base, name) == 3) { if (id) { auto& c = At(id); c.base = base; c.name = name; c.marks |= Garage | Took; } }
		else if (std::sscanf(line.c_str(), "empty=%x,%x,%d,%lf", &id, &base, &kind, &v[0]) == 4) { if (id) { auto& c = At(id); if (base) c.base = base; c.leftKind = kind; c.leftAt = v[0]; c.marks |= Empty; } }
		else if (std::sscanf(line.c_str(), "place=%x,%lf,%lf,%lf,%lf", &id, &v[0], &v[1], &v[2], &v[3]) == 5) { if (id && std::isfinite(v[0] + v[1] + v[2] + v[3])) { auto& c = At(id); for (int i = 0; i < 4; ++i) c.place[i] = v[i]; c.marks |= Placed; } }
		else if (std::sscanf(line.c_str(), "speed=%x,%lf", &id, &v[0]) == 2) { if (id && std::isfinite(v[0]) && v[0] > 0 && v[0] <= 150) { auto& c = At(id); c.speed = v[0]; c.resume = true; } }
	}
};

// The one table. Take Lock() to use Records(); it may be taken again by the same thread, and nothing is called out to while it is held.
std::recursive_mutex& Lock();
Table& Records();
bool Has(std::uint32_t id, std::uint32_t mark);
bool Set(std::uint32_t id, std::uint32_t mark);    // true: it was not set before
bool Unset(std::uint32_t id, std::uint32_t mark);  // true: it was set
std::vector<std::uint32_t> With(std::uint32_t mark);
// What is known about ids while the game runs.
using Pairs = std::map<std::uint32_t, std::uint32_t>;             // driver -> vehicle
void Remember(std::uint32_t id, std::uint32_t base, bool actor);
bool NameOf(std::uint32_t id, Name& out);
bool TellReused(std::uint32_t id);                                // true once per id
void MadeDriver(std::uint32_t driver, std::uint32_t vehicle, bool adopted = false);
bool PersonOf(std::uint32_t driver, Person& out);
Pairs MadeDrivers();
Pairs LinkedDrivers();
std::uint32_t DriverFor(std::uint32_t vehicle);
bool Link(std::uint32_t driver, std::uint32_t vehicle);           // true: first seen
void Unlink(std::uint32_t driver);
void ForgetDriver(std::uint32_t driver);
void MadeVehicle(std::uint32_t id);
bool IsMadeVehicle(std::uint32_t id);
std::vector<std::uint32_t> MadeVehicles();
void Uncollected(std::uint32_t id, bool on);
bool IsUncollected(std::uint32_t id);
void ClearLive();
}
