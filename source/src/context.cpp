#include "context.h"
#include "fvolimits.h"
#include "runtimeforms.h"
#include "environment.h"
#include "passenger.h"
#include "features.h"
#include "addresses.h"
#include "controlmap.h"
#include "crash.h"
#include "game.h"
#include "log.h"
#include "modscene.h"
#include "npcvehicles.h"
#include "realvehicles.h"
#include "vcontract.h"
#include "vehicleflight.h"
#include "vehicleworld.h"
#include "traffic.h"
#include "mappoints.h"
#include "trafficpool.h"
#include "fvo_addon_api.h"

#include <Windows.h>
#include <ShlObj.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace context
{
	namespace
	{
		using uptr = std::uintptr_t;
		constexpr ULONGLONG kTickMs = 500, kScanMs = 1000, kRetryMs = 5000, kCalmMs = 60000;
		constexpr ULONGLONG kFailRetryMs = 30000;  // after its vehicle job ends, an NPC waits this long so the others get a turn
		constexpr double kBoardRange = 40.0;   // m: a free vehicle this close to the NPC
		constexpr double kSettlementWalk = 400.0;  // m: inside a settlement, trips shorter than this are walked
		constexpr double kActorRange = 250.0;  // m: NPCs further from the player are left alone (2026-10-21, the user: 80 m left enemies standing by vehicles)
		constexpr float kStillSpeed = 2.0f;    // m/s: below this the vehicle counts as parked
		constexpr int kMaxAttemptsPerScan = 2;
		constexpr int kMaxEnemyVehicles = 4;  // non-allied NPCs boarding or driving at once (2026-10-21, the user: 3-4; the other job slots stay for followers)
		constexpr unsigned kActorLimit = 8000;  // the old force key searched 8000; 2000 cut off NPCs far down the cell list (13:41 fight never seen)

		ULONGLONG g_tickAt = 0, g_scanAt = 0, g_iniAt = 0;
		bool g_enabled = true;
		std::unordered_map<std::uint32_t, bool> g_pursuit;           // npc form id -> chosen profile (true = pursuit)
		std::unordered_map<std::uint32_t, ULONGLONG> g_triedAt;      // npc form id -> last board attempt
		std::unordered_map<std::uint32_t, ULONGLONG> g_jobSeen;      // npc form id -> last seen in a vehicle job (its job ending = a turn used)
		std::unordered_map<std::uint32_t, ULONGLONG> g_calmSince;    // vehicle form id -> calm and still since
		world::Snapshot g_snap;

		uptr Player() { return *reinterpret_cast<uptr*>(game::Base() + addr::kPlayerCharacterPtr); }
		game::Vec3 PosOf(uptr ref) { return *reinterpret_cast<game::Vec3*>(ref + off::kRefPosition); }
		// Everyday traffic only takes a vehicle with its 3D loaded, and never a runtime-spawned (FF) vehicle of a base from a full
		// plugin other than Starfield.esm (vanilla and Vehicles.esm bases are 00 / FE); see the traffic block (2026-10-28 crashes).
		// More than 4 m over the ground under it (a downward ray; while the answer is pending it counts as high).
		bool HighOverGround(std::uint32_t id, uptr ref)
		{
			const auto p = PosOf(ref);
			environment::Ground g;
			if (!environment::GroundAt(id, p.x, p.y, p.z + 2.0, p.z - 60.0, g)) return true;
			return !g.hit || p.z - g.z > 4.0;
		}
		// Any vehicle, whatever mod or source it comes from (2026-10-29, the user: "every vehicle no matter the source or mod gets added
		// to traffic"), as long as its 3D is loaded and it has a physics body FVO found (bodyId). The 2026-10-28 crashes were a modded
		// vehicle with no physics; that, not where it came from, is what keeps a vehicle out.
		bool TrafficSafe(uptr ref, std::uint32_t bodyId)
		{
			if (!bodyId) return false;
			__try {
				const uptr loaded = *reinterpret_cast<uptr*>(ref + off::kRefLoadedData);
				return loaded && *reinterpret_cast<uptr*>(loaded + 0x08);
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}
		double Dist(const game::Vec3& a, const game::Vec3& b) { return std::hypot(double(a.x) - b.x, double(a.y) - b.y); }

		void ReadSwitch(ULONGLONG now)
		{
			if (g_iniAt && now - g_iniAt < 5000) return;
			g_iniAt = now;
			const bool on = features::On(features::Id::NpcVehicles);  // [context] enabled, also the settings menu
			if (on != g_enabled) logger::Write("Context: %s", on ? "enabled" : "disabled (NPCs use vehicles off)");
			g_enabled = on;
		}

		// Fetch (2026-10-20, the user: enemy behaviours by context): in a fight with vehicles in it (an NPC driver fighting), with the player in a
		// vehicle, or with the player kFetchFar or more away (2026-10-21), an enemy with no free vehicle within kBoardRange runs to one within kFetchRange.
		constexpr double kFetchRange = 150.0, kFetchFar = 60.0;

		// A vehicle nobody drives and no job uses, nearest to `p` within `range` (one whose autopilot the hit counter switched off is left alone).
		const world::VehicleInfo* FreeVehicleNear(const game::Vec3& p, double range = kBoardRange, uptr enemy = 0)
		{
			const world::VehicleInfo* best = nullptr;
			double bestD = range;
			for (std::uint32_t i = 0; i < g_snap.count && i < world::kMaxVehicles; ++i) {
				const auto& v = g_snap.v[i];
				if (!v.ref || v.who == world::VehicleInfo::Who::Player || v.who == world::VehicleInfo::Who::Npc) continue;
				if (v.formId == vehicleflight::OwnRoverId()) continue;  // your own vehicle: the flight code never lets an NPC fly it
				if (npcvehicles::UsesVehicle(v.formId) || npcvehicles::HasDriver(v.formId) || vehicleflight::AutopilotDisabled(v.formId)) continue;
				const double d = std::hypot(double(v.pos[0]) - p.x, double(v.pos[1]) - p.y);
				if (d >= bestD) continue;
				if (enemy && !npcvehicles::FighterMayTake(enemy, v.ref)) continue;  // their faction's own, unowned in their own camp, or unowned in the open
				bestD = d; best = &v;
			}
			return best;
		}

		// A vehicle an NPC drives (not the player's), nearest to `p` within kBoardRange: a passenger seat may be free.
		const world::VehicleInfo* DrivenVehicleNear(const game::Vec3& p)
		{
			const world::VehicleInfo* best = nullptr;
			double bestD = kBoardRange;
			for (std::uint32_t i = 0; i < g_snap.count && i < world::kMaxVehicles; ++i) {
				const auto& v = g_snap.v[i];
				if (!v.ref || v.who != world::VehicleInfo::Who::Npc || v.formId == vehicleflight::OwnRoverId()) continue;
				const double d = std::hypot(double(v.pos[0]) - p.x, double(v.pos[1]) - p.y);
				if (d < bestD) { bestD = d; best = &v; }
			}
			return best;
		}

		// ---- Civil rules (2026-10-20, the user: everyday traffic), only when nobody near fights and NPC vehicles are free for it (at most kCivilMax
		// civil jobs, so fights keep the other slots):
		//  - Transit: an NPC (not a follower, calm, within kCivilRange of the player) whose walk goal is over kTransitMin away, with a vehicle it may
		//    use within kTransitNear -> drives there, parks in a clear spot, gets out and walks on.
		//  - Patrol: an owned, parked vehicle within kCivilRange, its owner (or a member of the owning faction) within kPatrolNear and calm -> two laps
		//    round its place, home, park. Each vehicle at most once per kPatrolEveryMs.
		constexpr int kCivilMax = 4;  // 2026-10-27: everyday traffic (trafficpick.h) shares this cap; fights keep the other pilot slots
		constexpr ULONGLONG kTrafficEveryMs = 15000;
		ULONGLONG g_trafficAt = 0;
		FvoTick_t g_addonTick = nullptr;            // an addon's main-thread tick (route markers)
		const std::vector<std::uintptr_t>* g_everydayActors = nullptr;  // this civil scan's calm actors, while the addon picks
		constexpr double kShareNear = 15.0, kShareGoal = 100.0;
		// Supply run: an owner by its parked vehicle, a settlement or outpost (the planet's map points) kSupplyMin..kSupplyMax away -> out, wait, back.
		constexpr double kSupplyMin = 200.0, kSupplyMax = 1000.0;
		constexpr int kSupplyChance = 3;  // of 10 patrol chances become supply runs (when a place is in reach)
		constexpr double kCivilRange = 200.0, kTransitMin = 300.0, kTransitNear = 30.0, kPatrolNear = 30.0;
		constexpr ULONGLONG kCivilScanMs = 2000, kCivilRetryMs = 60000, kPatrolEveryMs = 240000;
		ULONGLONG g_civilAt = 0;
		std::unordered_map<std::uint32_t, ULONGLONG> g_civilTried, g_patrolledAt;
		// Shift change (2026-10-20): each calm actor's current AI package (npcvehicles::CurrentPackage); a change = its schedule moved it on, and a far new
		// goal then starts the transit at once (no retry wait).
		std::unordered_map<std::uint32_t, std::uintptr_t> g_lastPackage;
		// Enemy patrol convoys: a hostile owner's patrol takes a second hostile vehicle within kConvoyNear along.
		constexpr double kConvoyNear = 60.0;

		bool VehicleFight(uptr player);

		// Time-sliced actor scan (2026-11-04 stutter fix): the whole 8000-reference walk took ~30 ms in one frame every 2 s.
		// One quarter of the attached cells per tick; only form ids are kept between ticks, and each is looked up again
		// (the engine's own id lookup, already used by this mod) and re-checked before a rule acts on it.
		struct CivilScan { bool active = false, combat = false; std::uint32_t next = 0, cells = 0; unsigned seen = 0; std::vector<std::uint32_t> ids; ULONGLONG startedAt = 0; };
		CivilScan g_civilScan;
		constexpr std::uint32_t kCivilSlices = 4;  // ticks are 500 ms: a full scan still completes every ~2 s
		uptr RefById(std::uint32_t id) { return id ? reinterpret_cast<uptr (*)(std::uint32_t)>(game::Base() + addr::kLookupFormById)(id) : 0; }

		void CivilRules(uptr player, ULONGLONG now)
		{
			const auto pp = PosOf(player);
			if (!g_civilScan.active) {
				if (now - g_civilAt < kCivilScanMs) return;
				g_civilAt = now;
				if (npcvehicles::IsInCombat(player) || VehicleFight(player) || npcvehicles::CivilJobs() >= kCivilMax) return;
				g_civilScan = {};g_civilScan.active = true;g_civilScan.cells = modscene::GridCells();g_civilScan.startedAt = now;
			}
			{
				auto& sc = g_civilScan;
				const std::uint32_t slice = std::max<std::uint32_t>(1, (sc.cells + kCivilSlices - 1) / kCivilSlices);
				std::vector<uptr> refs;
				if (sc.seen < kActorLimit) modscene::ScanCellRange(sc.next, slice, refs, kActorLimit - sc.seen);
				sc.next += slice;sc.seen += unsigned(refs.size());
				for (const uptr r : refs) {
					if (r == player || !npcvehicles::LooksLikeActor(r) || npcvehicles::IsDead(r)) continue;
					if (Dist(PosOf(r), pp) > kCivilRange) continue;
					if (npcvehicles::IsInCombat(r)) { sc.combat = true; break; }  // somebody fights here: no civil traffic now
					sc.ids.push_back(*reinterpret_cast<std::uint32_t*>(r + off::kFormId));
				}
				if (!sc.combat && sc.next < sc.cells && sc.seen < kActorLimit) return;  // the rest next tick
				sc.active = false;
				if (sc.combat) return;
				if (logger::Verbose()) logger::Write("OBS system=context.civil event=scan_done refs=%u actors=%zu ms=%llu", sc.seen, sc.ids.size(), now - sc.startedAt);
			}
			if (npcvehicles::IsInCombat(player) || VehicleFight(player) || npcvehicles::CivilJobs() >= kCivilMax) return;
			std::vector<uptr> actors;
			for (const std::uint32_t id : g_civilScan.ids) {
				const uptr r = RefById(id);
				if (!r || r == player || !npcvehicles::LooksLikeActor(r) || npcvehicles::IsDead(r) || Dist(PosOf(r), pp) > kCivilRange) continue;
				actors.push_back(r);
			}
			// Transit (a shift change first: the package just changed).
			if (g_lastPackage.size() > 2048) g_lastPackage.clear();
			for (const uptr r : actors) {
				const std::uint32_t id = *reinterpret_cast<std::uint32_t*>(r + off::kFormId);
				const std::uintptr_t pkg = npcvehicles::CurrentPackage(r);
				const auto lp = g_lastPackage.find(id);
				const bool shift = lp != g_lastPackage.end() && lp->second && pkg && lp->second != pkg;
				g_lastPackage[id] = pkg;
				if (shift) {
					g_civilTried.erase(id);
					if (logger::Verbose()) logger::Write("Context: shift change: NPC %08X switched package", id);  // (packages change often: verbose only)
				}
				const auto t = g_civilTried.find(id);
				if (t != g_civilTried.end() && now - t->second < kCivilRetryMs) continue;
				if (!npcvehicles::ActorFree(r)) continue;
				traffic::Destination d;
				if (!traffic::DestinationOf(r, d) || !d.vehicleSuitable) continue;
				const auto np = PosOf(r);
				if (std::hypot(d.x - np.x, d.y - np.y) < kTransitMin) continue;
				// In a settlement people walk (2026-10-21, the user): a trip that stays within one does not take a vehicle.
				if (realvehicles::PlaceOwner(r) && std::hypot(d.x - np.x, d.y - np.y) < kSettlementWalk) continue;
				g_civilTried[id] = now;
				const auto* v = FreeVehicleNear(np, kTransitNear);
				if (!v || !npcvehicles::MayUse(r, v->ref)) continue;
				const bool ok = npcvehicles::StartTransit(r, v->ref, d.x, d.y);
				logger::Write("Context: transit: NPC %08X walks %.0f m; vehicle %08X -> %s", id, std::hypot(d.x - np.x, d.y - np.y), v->formId, ok ? "taking it" : "refused");
				if (ok) {
					// Shared ride: one more NPC within kShareNear of the driver whose own goal lies within kShareGoal of this one rides along.
					for (const uptr r2 : actors) {
						if (r2 == r || !npcvehicles::ActorFree(r2)) continue;
						const auto p2 = PosOf(r2);
						if (std::hypot(p2.x - np.x, p2.y - np.y) > kShareNear) continue;
						traffic::Destination d2;
						if (!traffic::DestinationOf(r2, d2) || !d2.vehicleSuitable || std::hypot(d2.x - d.x, d2.y - d.y) > kShareGoal) continue;
						const bool rideOk = npcvehicles::BoardNpc(r2, v->ref, false);
						logger::Write("Context: shared ride: NPC %08X goes the same way -> %s", *reinterpret_cast<std::uint32_t*>(r2 + off::kFormId), rideOk ? "boarding as a passenger" : "refused");
						break;
					}
					return;
				}
			}

			// Everyday traffic (2026-10-27; moved into FVO_Traffic.dll 2026-10-29, stage 2 of notes/TRAFFIC_ADDON_PROPOSAL_20261029.md):
			// on the same cadence and behind the same gates, an add-on that fills the everyday hook picks a free parked vehicle and a
			// calm person near it from the candidates core reports (EverydayVehicles / EverydayPeople) and starts the trip. The current
			// add-on leaves that hook null (traffic/everyday.cpp was removed 2026-11-21); older add-ons (0.3, 0.3.1) still use it.
			if (features::On(features::Id::Traffic) && now - g_trafficAt >= kTrafficEveryMs) {
				g_trafficAt = now;
				g_everydayActors = &actors;
				const int started = trafficpool::Everyday();
				g_everydayActors = nullptr;
				if (started) return;
			}

			// Patrol.
			for (std::uint32_t i = 0; i < g_snap.count && i < world::kMaxVehicles; ++i) {
				const auto& v = g_snap.v[i];
				if (!v.ref || v.who == world::VehicleInfo::Who::Player || v.who == world::VehicleInfo::Who::Npc) continue;
				if (v.formId == vehicleflight::OwnRoverId() || npcvehicles::UsesVehicle(v.formId) || npcvehicles::HasDriver(v.formId) || vehicleflight::AutopilotDisabled(v.formId) ||
					trafficpool::PlayersCar(v.formId) || trafficpool::ParkedOnPurpose(v.formId)) continue;
				if (std::hypot(double(v.pos[0]) - pp.x, double(v.pos[1]) - pp.y) > kCivilRange) continue;
				const auto pt = g_patrolledAt.find(v.formId);
				if (pt != g_patrolledAt.end() && now - pt->second < kPatrolEveryMs) continue;
				for (const uptr r : actors) {
					const auto np = PosOf(r);
					if (std::hypot(double(v.pos[0]) - np.x, double(v.pos[1]) - np.y) > kPatrolNear) continue;
					if (!npcvehicles::ActorFree(r) || !npcvehicles::MayUse(r, v.ref)) continue;
					traffic::Destination scheduled;
					if(!traffic::DestinationOf(r,scheduled)||!scheduled.vehicleSuitable)continue;
					g_patrolledAt[v.formId] = now;
					// Some of these become supply runs to the nearest settlement / outpost in reach.
					if (int(now / 1000 % 10) < kSupplyChance) {
						std::vector<mappoints::Point> pts;
						const float p3[3] = { v.pos[0], v.pos[1], v.pos[2] };
						const mappoints::Point* best = nullptr;
						double bestD = kSupplyMax;
						if (mappoints::WorldPoints(p3, pts)) {
							for (const auto& q : pts) {
								const double dq = std::hypot(double(q.x) - v.pos[0], double(q.y) - v.pos[1]);
								if (dq >= kSupplyMin && dq < bestD) { bestD = dq; best = &q; }
							}
						}
						if (best) {
							const bool ok = npcvehicles::StartSupply(r, v.ref, best->x, best->y);
							logger::Write("Context: supply run: NPC %08X, vehicle %08X, %.0f m to %s -> %s", *reinterpret_cast<std::uint32_t*>(r + off::kFormId), v.formId, bestD,
								best->outpost ? "an outpost" : "a map point", ok ? "driving" : "refused");
							if (ok) return;
						}
					}
					const bool ok = npcvehicles::StartPatrol(r, v.ref);
					logger::Write("Context: patrol: NPC %08X by its vehicle %08X -> %s", *reinterpret_cast<std::uint32_t*>(r + off::kFormId), v.formId, ok ? "patrolling" : "refused");
					if (ok && npcvehicles::HostileToPlayer(r)) {
						// An enemy patrol: a second hostile vehicle close by with a hostile owner near it follows in convoy.
						for (std::uint32_t k = 0; k < g_snap.count && k < world::kMaxVehicles; ++k) {
							const auto& v2 = g_snap.v[k];
							if (!v2.ref || v2.formId == v.formId || v2.who == world::VehicleInfo::Who::Player || v2.who == world::VehicleInfo::Who::Npc) continue;
							if (npcvehicles::UsesVehicle(v2.formId) || npcvehicles::HasDriver(v2.formId) || vehicleflight::AutopilotDisabled(v2.formId)) continue;
							if (std::hypot(double(v2.pos[0]) - v.pos[0], double(v2.pos[1]) - v.pos[1]) > kConvoyNear) continue;
							bool sent = false;
							for (const uptr r2 : actors) {
								if (r2 == r || !npcvehicles::ActorFree(r2) || !npcvehicles::HostileToPlayer(r2) || !npcvehicles::MayUse(r2, v2.ref)) continue;
								const auto p2 = PosOf(r2);
								if (std::hypot(double(v2.pos[0]) - p2.x, double(v2.pos[1]) - p2.y) > kPatrolNear) continue;
								sent = npcvehicles::StartConvoy(r2, v2.ref, v.formId);
								logger::Write("Context: enemy convoy: NPC %08X takes vehicle %08X behind %08X -> %s", *reinterpret_cast<std::uint32_t*>(r2 + off::kFormId), v2.formId, v.formId,
									sent ? "following" : "refused");
								break;
							}
							if (sent) break;
						}
					}
					if (ok) return;
				}
				g_patrolledAt[v.formId] = now - kPatrolEveryMs / 2;  // nobody suitable: look again in a while
			}
		}

		// Occupancy alone is not combat. Civil traffic yields only to a native fight.
		bool VehicleFight(uptr player)
		{
			for (std::uint32_t i = 0; i < g_snap.count && i < world::kMaxVehicles; ++i) {
				const auto driver=g_snap.v[i].driverId?reinterpret_cast<uptr(*)(std::uint32_t)>(game::Base()+0x005DE3B0)(g_snap.v[i].driverId):0;
				if(driver && npcvehicles::IsInCombat(driver))return true;
			}
			(void)player;
			return false;
		}

		// Rule 1: fight -> fighters take free vehicles.
		void BoardFighters(uptr player, ULONGLONG now)
		{
			if (now - g_scanAt < kScanMs) return;
			g_scanAt = now;
			const auto pp = PosOf(player);
			const bool playerDriving = reinterpret_cast<uptr (*)(uptr)>(game::Base() + addr::kPlayerVehicle)(player) != 0;
			int attempts = 0;
			crash::Crumb("context actor scan", 0);
			unsigned actors = 0, fighters = 0, inRange = 0, noVehicle = 0, cooling = 0, shown = 0;
			static ULONGLONG lastDiag = 0;
			const bool diagnose = now - lastDiag >= 15000 && logger::Verbose();
			if (diagnose) lastDiag = now;
			// Candidates first, then the ones waiting longest go first (2026-10-21, the user: the cap is how many at a time; when one fails,
			// the others get their turn). An NPC already in a vehicle job is skipped, and one whose job just ended (it failed to get in,
			// or got out) waits kFailRetryMs, so the same few never hold every turn.
			struct Candidate { uptr r; std::uint32_t id; game::Vec3 np; ULONGLONG last; };
			std::vector<Candidate> candidates;
			for (const uptr r : modscene::LoadedRefs(kActorLimit)) {
				if (r == player || !npcvehicles::LooksLikeActor(r) || npcvehicles::IsDead(r)) continue;
				++actors;
				const auto cs = npcvehicles::CombatOf(r);
				if (diagnose && shown < 6) {  // what the game says about the nearest few actors (the combat flag and the combat target)
					++shown;
					const auto dp = PosOf(r);
					logger::Write("Context:   actor %08X %.0f m: in combat %d, combat target %08X%s", *reinterpret_cast<std::uint32_t*>(r + off::kFormId), Dist(dp, pp), cs.inCombat ? 1 : 0, cs.target,
						cs.hasTarget ? " (set)" : "");
				}
				if (!cs.fighting) continue;
				++fighters;
				const auto np = PosOf(r);
				if (Dist(np, pp) > kActorRange) continue;
				++inRange;
				const std::uint32_t id = *reinterpret_cast<std::uint32_t*>(r + off::kFormId);
				if (npcvehicles::UsesVehicle(id)) { g_jobSeen[id] = now; continue; }  // boarding or aboard already
				if (const auto seen = g_jobSeen.find(id); seen != g_jobSeen.end() && now - seen->second < kFailRetryMs) { ++cooling; continue; }
				const auto it = g_triedAt.find(id);
				if (it != g_triedAt.end() && now - it->second < kRetryMs) { ++cooling; continue; }
				candidates.push_back({ r, id, np, it != g_triedAt.end() ? it->second : 0 });
			}
			std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) { return a.last < b.last; });
			for (const auto& c : candidates) {
				if (attempts >= kMaxAttemptsPerScan) break;
				const uptr r = c.r;
				const std::uint32_t id = c.id;
				const auto np = c.np;
				const uptr enemy = npcvehicles::IsAlly(r) ? 0 : r;  // the player's followers keep using any free vehicle
				if (enemy && npcvehicles::EnemyJobs() >= kMaxEnemyVehicles) { ++cooling; continue; }
				const auto* v = FreeVehicleNear(np, kBoardRange, enemy);
				if (!v && enemy && (playerDriving || Dist(np, pp) >= kFetchFar || VehicleFight(player))) {
					v = FreeVehicleNear(np, kFetchRange, enemy);
					if (v) logger::Write("Context: fetch: enemy %08X runs to vehicle %08X %.0f m away", id, v->formId,
						Dist(np, game::Vec3{ v->pos[0], v->pos[1], v->pos[2] }));
				}
				if (!v) {
					++noVehicle;
					if (!npcvehicles::IsAlly(r)) continue;
					const auto* dv = DrivenVehicleNear(np);
					if (!dv) continue;
					g_triedAt[id] = now;
					++attempts;
					const bool ok = npcvehicles::BoardNpc(r, dv->ref, false);
					logger::Write("Context: fight: ally %08X -> vehicle %08X as passenger -> %s", id, dv->formId, ok ? "boarding" : "refused (no free seat)");
					continue;
				}
				g_triedAt[id] = now;
				++attempts;
				const bool pursuit = !npcvehicles::IsAlly(r); // offensive native fighter, not an instruction to attack the player
				const bool ok = npcvehicles::BoardNpc(r, v->ref, true);
				logger::Write("Context: fight: NPC %08X -> vehicle %08X (%.0f m), %s -> %s", id, v->formId, Dist(np, game::Vec3{ v->pos[0], v->pos[1], v->pos[2] }),
					pursuit ? "pursuit" : "escort", ok ? "boarding" : "refused");
				if (ok) { g_pursuit[id] = pursuit; g_jobSeen[id] = now; }
			}
			static ULONGLONG lastSummary = 0;
			if (diagnose) {  // proof the scan sees actors at all
				logger::Write("Context: alive: %u actors scanned, %u in combat, %u vehicles known", actors, fighters, g_snap.count);
			}
			if (fighters && now - lastSummary >= 5000 && logger::Verbose()) {
				lastSummary = now;
				logger::Write("Context: scan: %u actors, %u in combat (%u within %.0f m of you), %u with no free vehicle within %.0f m, %u waiting to retry, %u vehicles known; you %s in combat",
					actors, fighters, inRange, kActorRange, noVehicle, kBoardRange, cooling, g_snap.count, npcvehicles::IsInCombat(player) ? "are" : "are not");
			}
		}

		// Rules 2 and 3 for every NPC vehicle job.
		void JobRules(uptr player, ULONGLONG now)
		{
			npcvehicles::JobInfo jobs[fvolimits::kVehicles];
			const int n = npcvehicles::Jobs(jobs, fvolimits::kVehicles);
			const bool playerFight = npcvehicles::IsInCombat(player);
			for (int i = 0; i < n; ++i) {
				const auto& j = jobs[i];
				if (!j.following) continue;
				const auto want = g_pursuit.find(j.npc);
				if (want != g_pursuit.end() && want->second != j.pursuit && npcvehicles::SetVehicleProfile(j.vehicle, want->second))
					logger::Write("Context: vehicle %08X -> %s", j.vehicle, want->second ? "pursuit" : "escort");
				const world::VehicleInfo* vi = nullptr;
				for (std::uint32_t k = 0; k < g_snap.count && k < world::kMaxVehicles; ++k) {
					if (g_snap.v[k].formId == j.vehicle) vi = &g_snap.v[k];
				}
				const float speed = vi ? std::hypot(vi->vel[0], vi->vel[1]) : 99.0f;
				// 2026-10-28 (03:25 run: "calm and parked" ordered the player and driver out 310 m up): never the vehicle the player
				// rides as a passenger (they get out with their own key) and never one hovering well over the ground.
				const bool riddenOrHigh = passenger::RidingVehicle() == j.vehicle || (vi && vi->ref && HighOverGround(j.vehicle, vi->ref));
				// 2026-10-29 (the user, from a tester's 0.60 report: a follower "exited the REV-8 without an intentional exit command";
				// that exit started the stuck sitting pose and the crash after it): the player's followers stay aboard while parked; they
				// get out when the player tells them, or when the vehicle is wrecked.
				const std::uintptr_t npcRef = runtimeforms::Lookup(j.npc);
				const bool follower = npcRef && npcvehicles::IsAlly(npcRef);
				const bool calm = !follower && !playerFight && !npcvehicles::IsInCombat(j.npc) && speed < kStillSpeed && !riddenOrHigh;
				if (!calm) { g_calmSince.erase(j.vehicle); continue; }
				auto& since = g_calmSince[j.vehicle];
				if (!since) since = now;
				if (now - since < kCalmMs) continue;
				g_calmSince.erase(j.vehicle);
				// Return home (2026-10-20): a non-follower's vehicle is flown back to where it was taken and parked there before they get out.
				if (npcvehicles::SendHome(j.vehicle)) {
					g_pursuit.erase(j.npc);
					logger::Write("Context: vehicle %08X calm for 60 s -> flying home before getting out", j.vehicle);
					continue;
				}
				const int out = vi && vi->ref ? npcvehicles::UnloadVehicle(vi->ref, vcontract::ExitRequest{}, true) : 0;
				g_pursuit.erase(j.npc);
				logger::Write("Context: vehicle %08X calm and parked for 60 s -> %d get out", j.vehicle, out);
			}
		}
	}

	void Tick()
	{
		if (g_addonTick) g_addonTick();
		const ULONGLONG now = GetTickCount64();
		ReadSwitch(now);
		static ULONGLONG firstAt = now;
		static bool tableLogged = false;
		if (!tableLogged && now - firstAt > 20000) {  // every module has chosen its keys by now
			tableLogged = true;
			controlmap::LogTable();
		}
		if (!g_enabled || now - g_tickAt < kTickMs) return;
		g_tickAt = now;
		const uptr player = Player();
		if (!player || !world::Vehicles(g_snap)) return;
		BoardFighters(player, now);
		CivilRules(player, now);
		JobRules(player, now);
	}

	void Reset()
	{
		g_pursuit.clear();
		g_triedAt.clear();
		g_jobSeen.clear();
		g_calmSince.clear();
		g_tickAt = g_scanAt = g_civilAt = g_trafficAt = 0; g_civilTried.clear();g_patrolledAt.clear();g_lastPackage.clear();
	}

	// Everyday traffic's candidates for FVO_Traffic.dll (the filters core used before the move, unchanged).
	int EverydayVehicles(FvoTrafficVehicle* out, int max)
	{
		int n = 0;
		for (std::uint32_t i = 0; i < g_snap.count && i < world::kMaxVehicles && n < max; ++i) {
			const auto& v = g_snap.v[i];
			if (!v.ref || v.who == world::VehicleInfo::Who::Player || v.who == world::VehicleInfo::Who::Npc) continue;
			if (v.formId == vehicleflight::OwnRoverId() || npcvehicles::UsesVehicle(v.formId) || npcvehicles::HasDriver(v.formId) ||
				vehicleflight::AutopilotDisabled(v.formId) || trafficpool::PlayersCar(v.formId) || trafficpool::ParkedOnPurpose(v.formId)) continue;
			// 2026-10-28 crashes (01:16, 01:44, both at Starfield.exe+0x1817391 in the game's AI): each time a runtime-spawned
			// modded vehicle with no physics (a Star Wars pack balutar, base 0800080F) was nearby, and at 01:44 traffic had just sent
			// an NPC to board it. Traffic takes any vehicle with its 3D loaded and a physics body (TrafficSafe).
			if (!TrafficSafe(v.ref, v.bodyId)) continue;
			out[n++] = { v.formId, v.baseId, kFvoWhoParked, double(v.pos[0]), double(v.pos[1]), double(v.pos[2]), 1 };
		}
		return n;
	}
	int EverydayPeople(FvoTrafficPerson* out, int max)
	{
		if (!g_everydayActors) return 0;  // only during core's civil scan
		int n = 0;
		for (const uptr r : *g_everydayActors) {
			if (n >= max) break;
			if (!npcvehicles::ActorFree(r) || npcvehicles::HostileToPlayer(r)) continue;
			const auto q = PosOf(r);
			out[n++] = { *reinterpret_cast<std::uint32_t*>(r + off::kFormId), q.x, q.y };
		}
		return n;
	}
}
extern "C" __declspec(dllexport) void FVO_Log(const char* line)
{
	if (line) logger::Write("%s", line);
}
extern "C" __declspec(dllexport) int FVO_WorldName(char* out, int size)
{
	if (!out || size <= 1) return 0;
	out[0] = 0;
	__try {
		const auto player = *reinterpret_cast<const std::uintptr_t*>(game::Base() + addr::kPlayerCharacterPtr);
		const std::uintptr_t cell = player ? *reinterpret_cast<const std::uintptr_t*>(player + off::kRefParentCell) : 0;
		const std::uintptr_t ws = cell ? *reinterpret_cast<const std::uintptr_t*>(cell + off::kCellWorldspace) : 0;
		if (!ws) return 0;
		auto** table = *reinterpret_cast<void***>(ws);
		const char* name = reinterpret_cast<const char* (*)(std::uintptr_t)>(table[0x4D])(ws);  // as air traffic reads it
		int i = 0;
		for (; name && name[i] && i < size - 1; ++i) out[i] = name[i];
		out[i] = 0;
		return i > 0;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return 0; }
}
extern "C" __declspec(dllexport) unsigned FVO_BaseOf(unsigned refId)
{
	__try {
		const std::uintptr_t ref = runtimeforms::Lookup(refId);
		const std::uintptr_t base = ref ? *reinterpret_cast<const std::uintptr_t*>(ref + 0x98) : 0;
		return base ? *reinterpret_cast<const std::uint32_t*>(base + off::kFormId) : 0;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// A reference's heading (rotation z: atan2(x, y), + turns right), 2026-11-05: Cruise picks the lane that runs the way the car faces.
extern "C" __declspec(dllexport) int FVO_RefHeading(unsigned refId, double* heading)
{
	if (!heading) return 0;
	__try {
		const std::uintptr_t ref = runtimeforms::Lookup(refId);
		if (!ref) return 0;
		const float h = reinterpret_cast<const float*>(ref + off::kRefRotation)[2];
		if (!std::isfinite(h)) return 0;
		*heading = h; return 1;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
// A reference's position, when it is loaded in the player's worldspace (the traffic addon's city anchors, 2026-10-28).
extern "C" __declspec(dllexport) int FVO_RefPos(unsigned refId, double* xyz)
{
	if (!xyz) return 0;
	__try {
		const std::uintptr_t ref = runtimeforms::Lookup(refId);
		const auto player = *reinterpret_cast<const std::uintptr_t*>(game::Base() + addr::kPlayerCharacterPtr);
		if (!ref || !player) return 0;
		const std::uintptr_t cell = *reinterpret_cast<const std::uintptr_t*>(ref + off::kRefParentCell);
		const std::uintptr_t pcell = *reinterpret_cast<const std::uintptr_t*>(player + off::kRefParentCell);
		const std::uintptr_t ws = cell ? *reinterpret_cast<const std::uintptr_t*>(cell + off::kCellWorldspace) : 0;
		if (!ws || !pcell || ws != *reinterpret_cast<const std::uintptr_t*>(pcell + off::kCellWorldspace)) return 0;
		const float* p = reinterpret_cast<const float*>(ref + off::kRefPosition);
		xyz[0] = p[0]; xyz[1] = p[1]; xyz[2] = p[2];
		return 1;
	}
	__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
extern "C" __declspec(dllexport) int FVO_RegisterTick(FvoTick_t tick)
{
	context::g_addonTick = tick;
	logger::Write("Context: addon tick %s", tick ? "registered" : "removed");
	return 1;
}
