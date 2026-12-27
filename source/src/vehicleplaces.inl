// Where an empty vehicle belongs (2026-12-24, the user: build all five). Included by vehicleflight.cpp.
// 1 Record: loaded, still, on ground that is not water. 2 Lock: the empty hold (vehicleflight). 3 Restore: a held car that is not at
// its place is put back while unseen. 4 The places travel in the per-save record (flightsave). 5 A car in water, sunk or floating with
// no place goes to the nearest ground traffic has been seen driving on, unseen. No vehicle is created or removed.
std::map<long long, game::Vec3> g_drivenSpots;  // 10 m cells traffic drove over on its wheels
bool DrivenSpot(double x, double y, double z, std::uint32_t self, game::Vec3& out) {
	double best = 400.0 * 400.0; bool found = false;
	for (const auto& [key, s] : g_drivenSpots) {
		const double d = (s.x - x) * (s.x - x) + (s.y - y) * (s.y - y) + (s.z - z) * (s.z - z);
		if (d >= best) continue;
		bool taken = false;
		for (std::uint32_t i = 0; i < g_vsnap.count && i < world::kMaxVehicles && !taken; ++i)
			taken = g_vsnap.v[i].formId != self && std::hypot(g_vsnap.v[i].pos[0] - s.x, g_vsnap.v[i].pos[1] - s.y) < 8.0;
		if (!taken) { best = d; out = s; found = true; }
	}
	return found;
}
void KeepPlaces(const game::Vec3& me) {
	static ULONGLONG at = 0;
	const auto ms = GetTickCount64();
	if (ms - at < 1000) return;
	at = ms;
	for (std::uint32_t vi = 0; vi < g_vsnap.count && vi < world::kMaxVehicles; ++vi) {
		const auto& v = g_vsnap.v[vi];
		const std::uint32_t id = v.formId;
		if (!id || v.who == world::VehicleInfo::Who::Player || !std::isfinite(v.pos[0]) || !std::isfinite(v.pos[1]) || !std::isfinite(v.pos[2])) continue;
		const double x = v.pos[0], y = v.pos[1], z = v.pos[2];
		const double speed = std::hypot(v.vel[0], v.vel[1]), away = std::hypot(x - me.x, y - me.y);
		if (v.who == world::VehicleInfo::Who::Npc) {
			environment::Ground g;
			if (speed > 1.0 && away < 180.0 && environment::GroundAt(id, x, y, z + 2.0, z - 4.0, g) && g.hit && !g.water && std::fabs(z - g.z) < 2.5)
				g_drivenSpots[(llround(x / 10.0) << 40) ^ (llround(y / 10.0) << 16) ^ (llround(z / 10.0) & 0xFFFF)] = { float(x), float(y), float(z) };
			continue;
		}
		if (npcvehicles::UsesVehicle(id) || FleetRailListed(id) || trafficpool::PlayersCar(id)) continue;  // the player's car stays where it is left  // a routed car is never parked, restored or moved to a place
		const auto ref = reinterpret_cast<std::uintptr_t (*)(std::uint32_t)>(game::Base() + addr::kLookupFormById)(id);
		if (!ref) continue;
		const bool held = vehiclediag::BirthHeld(id);
		double terrain = 0;
		const bool sunk = cellbake::Ground(x, y, terrain) && terrain - z > 8.0;
		bool wet = false, floating = false, grounded = false;
		if (away < 180.0 && !held) {
			environment::Ground under, over;
			if (!environment::GroundAt(id, x, y, z + 2.0, z - 60.0, under) || !environment::GroundAt(id, x, y, z + 30.0, z + 0.5, over)) continue;  // pending
			wet = (over.hit && over.water) || (under.hit && under.water && under.z > z - 1.5);
			floating = under.hit && z - under.z > 4.0;
			// A car rests with its origin 0.07 to 0.3 m over the ground, whatever its size (fieldgate::kOriginAbove). 2.5 m took a hanging car for a parked one.
			const double up = under.hit ? z - under.z - fieldgate::kOriginAbove : 0.0;
			grounded = under.hit && !under.water && up > -0.8 && up < 0.5;
			static std::map<std::uint32_t, bool> hanging;
			const bool hangs = under.hit && !under.water && speed < 0.5 && up >= 0.5;
			if (hangs && !hanging[id]) logger::Write("OBS system=vehicle.place vehicle=%08X event=hanging above=%.2f z=%.2f ground=%.2f held=%d away=%.0f", id, up, z, under.z, int(held), away);
			hanging[id] = hangs;
		}
		if (grounded && !wet && !sunk && speed < 0.5) {
			flightsave::SetPlace(id, x, y, z, At<game::Vec3>(ref, off::kRefRotation).z);
			continue;
		}
		const bool bad = wet || sunk || floating;
		const bool restore = held && away > 200.0;  // held far: put it where it belongs
		if (!bad && !restore) continue;
		double p[4] = {};
		const char* why = "place";
		if (!flightsave::Place(id, p)) {
			game::Vec3 spot{};
			if (!bad || !DrivenSpot(x, y, z, id, spot)) continue;
			p[0] = spot.x; p[1] = spot.y; p[2] = spot.z; p[3] = At<game::Vec3>(ref, off::kRefRotation).z; why = "road";
		}
		if (std::hypot(std::hypot(x - p[0], y - p[1]), z - p[2]) <= 3.0) continue;
		const bool sent = held ? trafficpool::PutBack(id, p[0], p[1], p[2], vehiclediag::BirthCorrectionGeneration(id))
		                       : trafficpool::MoveVehicle(id, p[0], p[1], p[2], p[3]);  // both move only what is not in view
		if (sent) logger::Write("OBS system=vehicle.place vehicle=%08X event=restored to=%s wet=%d sunk=%d floating=%d from=%.1f,%.1f,%.1f at=%.1f,%.1f,%.1f",
			id, why, int(wet), int(sunk), int(floating), x, y, z, p[0], p[1], p[2]);
	}
}
