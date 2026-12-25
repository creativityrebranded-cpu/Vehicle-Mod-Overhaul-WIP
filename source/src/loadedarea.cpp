#include "loadedarea.h"
#include "wallpass.h"
#include "flightsave.h"
#include "cartrack.h"
#include "vehiclekeep.h"
#include "cellwatch.h"
#include "fvolimits.h"

#include "features.h"
#include "addresses.h"
#include "game.h"
#include "hook.h"
#include "log.h"
#include "mapguard.h"
#include "probeguard.h"
#include "npcvehicles.h"
#include "trafficpool.h"
#include "pairlease.h"
#include "pairpass.h"
#include "playclock.h"
#include <memory>
#include "vehiclediag.h"
#include "vehicleflight.h"
#include "vehicleworld.h"
#include "bodyowner.h"
#include "cellfit.h"
#include "lifecycle.h"
#include "cellgrid.h"
#include "crash.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <mutex>
#include <vector>
#include <cstdio>
#include <cstring>

namespace loadedarea
{
	namespace
	{
		using uptr = std::uintptr_t;
		using Update_t = void (*)(uptr bound, uptr cell, uptr arg);
		using MoveBack_t = std::uint64_t (*)(uptr bound, uptr world, std::uint32_t body, uptr list);
		using FindRef_t = uptr (*)(uptr object3D, bool searchParents);
		using FilterPairs_t = std::uint32_t (*)(uptr filter, uptr world, std::uint32_t* pairs, std::uint32_t count);
		using SetDelete_t = void (*)(uptr form, bool deleted);
		using Lookup_t = uptr (*)(std::uint32_t formId);
		using Persist_t = std::uint64_t (*)(uptr ref, char persistent, char arg);

		constexpr uptr kUpdate = 0x00D50650;      // LoadedAreaBound update
		constexpr uptr kUpdateCall = 0x00578544;  // its only call (FUN_140578350)
		constexpr uptr kOwnerCall = 0x00D52F63, kNativeOwner = 0x02389B40;
		constexpr uptr kMoveBack = 0x00D500B0;    // move a body back inside the box
		constexpr uptr kMoveBackCalls[] = { 0x00D5114C, 0x00D51841, 0x00D52F7F };  // touches, broad-phase set, after rebuild
		constexpr uptr kFindRef = 0x00B3CF40;     // reference owning a 3D object
		constexpr uptr kFilterSlot = 0x04D64960;  // bhkCollisionFilter vtable 0x144D64948, slot 3
		constexpr uptr kFilterPairs = 0x02399100; // its body-pair filter
		constexpr uptr kLookup = 0x005DE3B0;      // form by id
		constexpr unsigned kSetDeleteSlot = 0x33; // TESForm::SetDelete(bool)
		constexpr uptr kPersist = 0x00B36C40;     // (ref, persistent, ...): sets/clears form flag 0x400, moves the ref to/from the persistent cell
		constexpr std::uint8_t kPersistPrologue[19] = { 0x40, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xEC, 0x80, 0x01, 0x00, 0x00 };
		constexpr std::uint32_t kPersistentFlag = 0x400;
		constexpr uptr kSetRefPosition = 0x00B4E410;  // TESObjectREFR position setter (ref, float pos[3])

		// LoadedAreaBound layout
		constexpr uptr kWalls = 0x10;        // 6 wall objects; 0/1 floor and ceiling, 2..5 the sides
		constexpr uptr kTouchCount = 0x68;   // int
		constexpr uptr kTouches = 0x70;      // pairs { moving body id, wall body id }
		constexpr uptr kWorld = 0xC0;        // hknpWorld*
		// hknpWorld bodies: array +0x38, count +0x40, 0xB0 each: position +0x30, id +0x50, user object +0x98
		constexpr uptr kBodies = 0x38, kBodyCount = 0x40, kBodySize = 0xB0, kBodyPos = 0x30, kBodyId = 0x50, kBodyUser = 0x98;
		constexpr uptr kRefFormId = 0x28;
		constexpr std::uint32_t kNoBody = 0xFFFFFFFF;

		// One vehicle and one driver per pilot, plus your own vehicle; ~20 bodies each (a driver brings ~18 skeleton bodies). Was 16 ids
		// (7 flown vehicles): with more traffic than that, the rest still hit the wall (2026-10-29 audit, the user: "match all sizes").
		constexpr int kMaxIds = 2 * fvolimits::kVehicles + 1, kMaxBodies = 20 * (fvolimits::kVehicles + 1);
		std::atomic<std::uint32_t> g_ids[kMaxIds];
		std::atomic<int> g_idCount{ 0 };
		std::atomic<std::uint32_t> g_bodies[kMaxBodies];
		std::atomic<int> g_bodyCount{ 0 };
		std::atomic<std::uint32_t> g_walls[6];
		std::atomic<uptr> g_world{ 0 }, g_bound{ 0 };
		std::atomic<unsigned> g_persistBlocked{ 0 }, g_persistRestored{ 0 }, g_synced{ 0 };
		std::atomic<unsigned> g_touches{ 0 }, g_moveBacks{ 0 }, g_pairs{ 0 }, g_rebuilds{ 0 };
		std::atomic<unsigned> g_badOwners{0};
		std::atomic<std::uint32_t> g_lastId{ 0 };

		Update_t g_update = nullptr;
		MoveBack_t g_moveBack = nullptr;
		FindRef_t g_findRef = nullptr;
		FilterPairs_t g_filterPairs = nullptr;
		SetDelete_t g_setDelete = nullptr;
		Lookup_t g_lookup = nullptr;
		Persist_t g_persist = nullptr;

		template <class T> T At(uptr p, uptr off) { return *reinterpret_cast<T*>(p + off); }

		bool Listed(std::uint32_t id)
		{
			const int n = g_idCount.load(std::memory_order_acquire);
			for (int i = 0; i < n; ++i) if (g_ids[i].load(std::memory_order_relaxed) == id) return true;
			return false;
		}
		bool InBodySet(std::uint32_t body)
		{
			const int n = g_bodyCount.load(std::memory_order_acquire);
			for (int i = 0; i < n; ++i) if (g_bodies[i].load(std::memory_order_relaxed) == body) return true;
			return false;
		}
		bool IsSide(std::uint32_t body)
		{
			if (body == kNoBody) return false;
			for (int i = 2; i < 6; ++i) if (g_walls[i].load(std::memory_order_relaxed) == body) return true;
			return false;
		}

		uptr BodyAt(uptr world, std::uint32_t body)
		{
			const std::uint32_t index = body & 0xFFFFFF;
			if (!world || index == 0xFFFFFF || index >= At<std::uint32_t>(world, kBodyCount)) return 0;
			const uptr b = At<uptr>(world, kBodies) + uptr(index) * kBodySize;
			return At<std::uint32_t>(b, kBodyId) == body ? b : 0;
		}

		// The form id of the reference owning a body, 0 when none. Main thread (the game's own LoadedAreaBound code uses
		// the same walk there). Caller guards faults.
		// Inside Starfield.exe's image (2026-10-29 log: 3 faults executing 0x10080 here; a body's user was not an object with
		// a game vtable, so its "slot 0x138" was garbage). Never call through a pointer that is not the game's own code.
		bool InGame(uptr p)
		{
			static const uptr lo = game::Base();
			static const uptr hi = [] {
				const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(game::Base());
				const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(game::Base() + dos->e_lfanew);
				return game::Base() + nt->OptionalHeader.SizeOfImage;
			}();
			return p >= lo && p < hi;
		}
		uptr OwnerObject(uptr world, std::uint32_t body)
		{
			__try {
			const uptr b = BodyAt(world, body);
			const uptr user = b ? At<uptr>(b, kBodyUser) : 0;
			if (!user) return 0;
			const auto result=bodyowner::Lookup(user,[](uptr p){return At<uptr>(p,0);},&InGame,[](uptr fn,uptr object){
				const auto collision=reinterpret_cast<uptr(*)(uptr)>(fn)(object);
				return collision?At<uptr>(collision,0x10):uptr(0);
			});
			if(result.invalid)g_badOwners.fetch_add(1,std::memory_order_relaxed);
			return result.object;
			} __except(EXCEPTION_EXECUTE_HANDLER){g_badOwners.fetch_add(1,std::memory_order_relaxed);return 0;}
		}
		std::uint32_t OwnerOf(uptr world,std::uint32_t body)
		{
			const uptr object3D=OwnerObject(world,body);
			if(!object3D)return 0;
			const uptr ref = g_findRef(object3D, true);
			return ref ? At<std::uint32_t>(ref, kRefFormId) : 0;
		}

		bool Passes(uptr world, std::uint32_t body)
		{
			if (InBodySet(body)) return true;
			const std::uint32_t owner = OwnerOf(world, body);
			if (!owner) return false;
			wallpass::Facts f{};
			f.hasOwner = true;
			f.listed = Listed(owner);
			f.ownRover = (owner == vehicleflight::OwnRoverId());
			if (!f.listed && !f.ownRover) {
				f.madeVehicle = trafficpool::MadeVehicle(owner);
				f.emptyHeld = vehicleflight::EmptyHeld(owner);
				f.savedVehicle = flightsave::KnownVehicle(owner);
				f.knownVehicle = vehiclediag::ComponentOf(owner) != 0 || vehiclediag::Built(owner);
			}
			if (!wallpass::Allow(f)) return false;
			g_lastId.store(owner, std::memory_order_relaxed);
			return true;
		}

		std::uint32_t WallBody(uptr wall)
		{
			const uptr system = wall ? At<uptr>(wall, 0x20) : 0;
			if (!system) return kNoBody;
			const std::uint32_t index = At<std::uint32_t>(wall, 0x28);
			const uptr data = At<uptr>(system, 0x20);
			if (!data || index >= At<std::uint32_t>(data, 0x38)) return kNoBody;
			return At<std::uint32_t>(At<uptr>(data, 0x30), uptr(index) * 4);
		}

		void PublishWalls(uptr bound)
		{
			bool changed = false;
			for (int i = 0; i < 6; ++i) {
				std::uint32_t id = kNoBody;
				__try { id = WallBody(At<uptr>(bound, kWalls + uptr(i) * 8)); } __except (EXCEPTION_EXECUTE_HANDLER) { id = kNoBody; }
				if (g_walls[i].exchange(id, std::memory_order_relaxed) != id) changed = true;
			}
			if (changed) g_rebuilds.fetch_add(1, std::memory_order_relaxed);
			__try { g_world.store(At<uptr>(bound, kWorld), std::memory_order_relaxed); } __except (EXCEPTION_EXECUTE_HANDLER) {}
			g_bound.store(bound, std::memory_order_relaxed);
		}

		void FilterTouches(uptr bound)
		{
			const int count = At<int>(bound, kTouchCount);
			auto* pairs = At<std::uint32_t*>(bound, kTouches);
			const uptr world = At<uptr>(bound, kWorld);
			if (count <= 0 || !pairs || !world) return;
			int kept = 0;
			for (int i = 0; i < count; ++i) {
				const std::uint32_t mover = pairs[i * 2], wall = pairs[i * 2 + 1];
				if (IsSide(wall) && Passes(world, mover)) { g_touches.fetch_add(1, std::memory_order_relaxed); continue; }
				pairs[kept * 2] = mover; pairs[kept * 2 + 1] = wall; ++kept;
			}
			if (kept != count) *reinterpret_cast<int*>(bound + kTouchCount) = kept;
		}

		void Update(uptr bound, uptr cell, uptr arg)
		{
			const bool on = bound && features::On(features::Id::WallPass);
			if (on) {
				PublishWalls(bound);  // the walls the touches were recorded against
				__try { FilterTouches(bound); } __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
			g_update(bound, cell, arg);
			if (on) PublishWalls(bound);  // a rebuild inside the update made new walls: the pair filter needs them before the next step
		}

		bool BodyPlace(uptr world, std::uint32_t body, float out[3])
		{
			__try {
				const uptr b = BodyAt(world, body); if (!b) return false;
				std::memcpy(out, reinterpret_cast<const void*>(b + kBodyPos), sizeof(float) * 3); return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}

		std::uint64_t MoveBack(uptr bound, uptr world, std::uint32_t body, uptr list)
		{
			if (features::On(features::Id::WallPass)) {
				bool pass = false;
				__try { pass = Passes(world, body); } __except (EXCEPTION_EXECUTE_HANDLER) { pass = false; }
				if (pass) { g_moveBacks.fetch_add(1, std::memory_order_relaxed); return 0; }
			}
			// Who puts a far car's body somewhere else (2026-12-24: bodies 900 m from their cars at load): every big move is named.
			float from[3]{}, to[3]{};
			const bool had = BodyPlace(world, body, from);
			const auto done = g_moveBack(bound, world, body, list);
			if (had && BodyPlace(world, body, to) && std::hypot(to[0] - from[0], to[1] - from[1]) > 50.0f) {
				std::uint32_t owner = 0; __try { owner = OwnerOf(world, body); } __except (EXCEPTION_EXECUTE_HANDLER) {}
				cartrack::Moved(owner, "game_move_back");
				logger::Write("OBS system=stream.body event=moved_by_game_moveback vehicle=%08X body=%08X from=%.1f,%.1f,%.1f to=%.1f,%.1f,%.1f",
					owner, body, from[0], from[1], from[2], to[0], to[1], to[2]);
			}
			return done;
		}

		// Physics threads: id comparisons only.
		std::uint32_t FilterPairs(uptr filter, uptr world, std::uint32_t* pairs, std::uint32_t count)
		{
			const std::uint32_t n = g_filterPairs(filter, world, pairs, count);
			if (!n || !pairs || !g_bodyCount.load(std::memory_order_acquire) || !features::On(features::Id::WallPass)) return n;
			std::uint32_t kept = 0;
			for (std::uint32_t i = 0; i < n; ++i) {
				const std::uint32_t a = pairs[i * 2], b = pairs[i * 2 + 1];
				if ((IsSide(a) && InBodySet(b)) || (IsSide(b) && InBodySet(a))) { g_pairs.fetch_add(1, std::memory_order_relaxed); continue; }
				pairs[kept * 2] = a; pairs[kept * 2 + 1] = b; ++kept;
			}
			return kept;
		}

		// --- body set (main thread) ---
		void RefreshBodies()
		{
			const uptr world = g_world.load(std::memory_order_relaxed);
			static std::uint32_t found[kMaxBodies];  // (static: ~20 KB)
			int n = 0;
			auto add = [&](std::uint32_t body) {
				if (body == kNoBody || !body) return;
				for (int i = 0; i < n; ++i) if (found[i] == body) return;
				if (n < kMaxBodies) found[n++] = body;
			};
			const int ids = g_idCount.load(std::memory_order_acquire);
			float centres[kMaxIds][3]; int nc = 0;
			for (int i = 0; i < ids; ++i) {
				const std::uint32_t id = g_ids[i].load(std::memory_order_relaxed);
				const uptr component = vehiclediag::ComponentOf(id);
				if (!component) continue;  // a driver, or a vehicle without a component
				__try {
					const uptr instance = At<uptr>(component, 0x10);
					const std::uint32_t chassis = instance ? At<std::uint32_t>(instance, 0x20) : kNoBody;
					const uptr b = BodyAt(world, chassis);
					if (!b) continue;
					add(chassis);
					const float* p = reinterpret_cast<const float*>(b + kBodyPos);
					if (nc < kMaxIds && std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2])) {
						centres[nc][0] = p[0]; centres[nc][1] = p[1]; centres[nc][2] = p[2]; ++nc;
					}
				} __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
			if (world && nc) {
				__try {
					const std::uint32_t count = At<std::uint32_t>(world, kBodyCount);
					const uptr array = At<uptr>(world, kBodies);
					for (std::uint32_t i = 0; i < count && n < kMaxBodies; ++i) {
						const uptr b = array + uptr(i) * kBodySize;
						const std::uint32_t id = At<std::uint32_t>(b, kBodyId);
						if ((id & 0xFFFFFF) != i || !At<uptr>(b, kBodyUser)) continue;
						const float* p = reinterpret_cast<const float*>(b + kBodyPos);
						bool close = false;
						for (int c = 0; c < nc && !close; ++c) {
							const float dx = p[0] - centres[c][0], dy = p[1] - centres[c][1], dz = p[2] - centres[c][2];
							close = dx * dx + dy * dy + dz * dz < 144.0f;
						}
						if (!close) continue;
						std::uint32_t owner = 0;
						__try { owner = OwnerOf(world, id); } __except (EXCEPTION_EXECUTE_HANDLER) { owner = 0; }
						if (owner && Listed(owner)) add(id);
					}
				} __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
			// Also publish chassis bodies of known non-player vehicles (parked, saved, or driverless traffic cars)
			// so FilterPairs on physics threads drops side-wall collisions for them too.
			const std::uint32_t ownRover = vehicleflight::OwnRoverId();
			std::uint32_t known[kMaxIds];
			const int nKnown = vehiclediag::KnownVehicles(known, kMaxIds);
			for (int i = 0; i < nKnown; ++i) {
				const std::uint32_t id = known[i];
				if (!id || id == ownRover || Listed(id)) continue;
				const uptr component = vehiclediag::ComponentOf(id);
				if (!component) continue;
				__try {
					const uptr instance = At<uptr>(component, 0x10);
					const std::uint32_t chassis = instance ? At<std::uint32_t>(instance, 0x20) : kNoBody;
					if (BodyAt(world, chassis)) add(chassis);
				} __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
			for (int i = 0; i < n; ++i) g_bodies[i].store(found[i], std::memory_order_relaxed);
			g_bodyCount.store(n, std::memory_order_release);
		}

		// --- driver-loss trace ---
		struct Watched { float pos[3]{}; std::uint32_t flags = 0; std::uint8_t cellState = 0; ULONGLONG seen = 0; bool alive = false; };
		std::unordered_map<std::uint32_t, Watched> g_watch;   // main thread
		std::atomic<std::uint32_t> g_watchIds[kMaxIds];       // read by the SetDelete hook
		std::atomic<int> g_watchCount{ 0 };
		bool g_deleteHooked = false;

		void SetDelete(uptr form, bool deleted)
		{
			if (deleted) {
				__try {
					const std::uint32_t id = At<std::uint32_t>(form, kRefFormId);
					const int n = g_watchCount.load(std::memory_order_acquire);
					for (int i = 0; i < n; ++i) if (g_watchIds[i].load(std::memory_order_relaxed) == id) {
						void* frames[8] = {};
						const USHORT got = RtlCaptureStackBackTrace(1, 8, frames, nullptr);
						char text[200] = {}; int at = 0;
						for (USHORT f = 0; f < got && at < 180; ++f) {
							const uptr a = reinterpret_cast<uptr>(frames[f]);
							at += std::snprintf(text + at, sizeof(text) - at, " %llX", static_cast<unsigned long long>(a >= game::Base() ? a - game::Base() + 0x140000000ull : a));
						}
						logger::Write("Loaded-area watch: driver %08X SetDelete(true) on thread %lu; callers%s", id, GetCurrentThreadId(), text);
						break;
					}
				} __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
			g_setDelete(form, deleted);
		}

		void HookSetDelete(uptr actor)
		{
			if (g_deleteHooked || !actor) return;
			g_deleteHooked = true;  // one try
			__try {
				auto** slot = reinterpret_cast<void**>(At<uptr>(actor, 0)) + kSetDeleteSlot;
				DWORD old = 0;
				if (!VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) return;
				g_setDelete = reinterpret_cast<SetDelete_t>(*slot);
				*slot = reinterpret_cast<void*>(&SetDelete);
				VirtualProtect(slot, sizeof(void*), old, &old);
				logger::Write("Loaded-area watch: SetDelete traced on the NPC vtable (slot 0x33 was %llX)",
					static_cast<unsigned long long>(reinterpret_cast<uptr>(g_setDelete) - game::Base() + 0x140000000ull));
			} __except (EXCEPTION_EXECUTE_HANDLER) { logger::Write("Loaded-area watch: SetDelete trace failed"); }
		}

		void WatchDrivers(const std::uint32_t* drivers, int count, ULONGLONG now)
		{
			for (int i = 0; i < count; ++i) if (drivers[i]) g_watch[drivers[i]].seen = now;
			int published = 0;
			for (auto it = g_watch.begin(); it != g_watch.end();) {
				const std::uint32_t id = it->first;
				Watched& w = it->second;
				uptr actor = 0;
				__try { actor = g_lookup(id); if (actor && At<std::uint32_t>(actor, kRefFormId) != id) actor = 0; } __except (EXCEPTION_EXECUTE_HANDLER) { actor = 0; }
				if (actor) {
					__try {
						const float* p = reinterpret_cast<const float*>(actor + off::kRefPosition);
						w.pos[0] = p[0]; w.pos[1] = p[1]; w.pos[2] = p[2];
						w.flags = At<std::uint32_t>(actor, 0x20);  // TESForm flags
						const uptr cell = At<uptr>(actor, off::kRefParentCell);
						w.cellState = cell ? At<std::uint8_t>(cell, off::kCellState) : 0xFF;
					} __except (EXCEPTION_EXECUTE_HANDLER) {}
					w.alive = true;
					HookSetDelete(actor);
				} else if (w.alive) {
					w.alive = false;
					logger::Write("Loaded-area watch: driver %08X no longer resolves (last at %.0f, %.0f, %.0f; form flags %08X; parent cell state %u; side walls %08X %08X %08X %08X; %u box rebuild(s) so far)",
						id, w.pos[0], w.pos[1], w.pos[2], w.flags, w.cellState, g_walls[2].load(), g_walls[3].load(), g_walls[4].load(), g_walls[5].load(), g_rebuilds.load());
				}
				if (now - w.seen > 60000 && !w.alive) { it = g_watch.erase(it); continue; }
				if (published < kMaxIds) g_watchIds[published++].store(id, std::memory_order_relaxed);
				++it;
			}
			g_watchCount.store(published, std::memory_order_release);
		}

		bool Watched(std::uint32_t id)
		{
			const int n = g_watchCount.load(std::memory_order_acquire);
			for (int i = 0; i < n; ++i) if (g_watchIds[i].load(std::memory_order_relaxed) == id) return true;
			return false;
		}

		void Callers(char* text, std::size_t size)
		{
			void* frames[8] = {};
			const USHORT got = RtlCaptureStackBackTrace(2, 8, frames, nullptr);
			int at = 0;
			for (USHORT f = 0; f < got && at + 20 < int(size); ++f) {
				const uptr a = reinterpret_cast<uptr>(frames[f]);
				at += std::snprintf(text + at, size - at, " %llX", static_cast<unsigned long long>(a >= game::Base() ? a - game::Base() + 0x140000000ull : a));
			}
		}

		// The game un-persisting a flown vehicle or its driver (20:40 run: the drivers' flag 0x400 was gone, and they were
		// unloaded with the unloaded cell they flew into). Blocked for FVO's refs; the caller is logged so a run names it.
		std::uint64_t Persist(uptr ref, char persistent, char arg)
		{
			// REV-8 wheel dust made persistent: counted, never refused. (2026-10-29 17:13-17:38 it was refused: all 22 368 refusals came
			// from the save load (callers 14181684B / 14181C552, the load-game routine) restoring old puffs half-filed; the cleanup pass
			// deleted them and the game crashed in its allocator 33 s later, Starfield.exe+0x22D25A8.) The cleanup pass removes them after
			// the load as before; the first few made persistent during play are logged with their callers.
			if (persistent && ref) {
				uptr base = 0;
				__try { base = At<uptr>(ref, 0x98); } __except (EXCEPTION_EXECUTE_HANDLER) { base = 0; }
				if (base && mapguard::IsDustBase(base) && mapguard::NoteDustPersist()) {
					char text[200] = {};
					Callers(text, sizeof(text));
					logger::Write("Map guard: wheel dust made persistent during play (allowed; the cleanup pass removes it); callers%s", text);
				}
			}
			if (!persistent && ref && features::On(features::Id::WallPass)) {
				std::uint32_t id = 0;
				__try { id = At<std::uint32_t>(ref, kRefFormId); } __except (EXCEPTION_EXECUTE_HANDLER) { id = 0; }
				if (id && (Listed(id) || Watched(id))) {
					if (g_persistBlocked.fetch_add(1, std::memory_order_relaxed) < 40) {
						char text[200] = {};
						Callers(text, sizeof(text));
						logger::Write("Loaded-area watch: kept %08X persistent: the game tried to clear it (thread %lu); callers%s", id, GetCurrentThreadId(), text);
					}
					return 0;
				}
			}
			return g_persist(ref, persistent, arg);
		}

		// Readings for flown vehicles every 5 s: where the physics body is against the reference, how fast the body really
		// moves, and the box.
		struct Track { float pos[3]{}; ULONGLONG at = 0; };
		std::unordered_map<std::uint32_t, Track> g_track;

		void LogBody(std::uint32_t id, uptr world, const float* box, ULONGLONG now)
		{
			const uptr component = vehiclediag::ComponentOf(id);
			if (!component) return;
			__try {
				const uptr instance = At<uptr>(component, 0x10);
				const std::uint32_t chassis = instance ? At<std::uint32_t>(instance, 0x20) : kNoBody;
				const uptr b = BodyAt(world, chassis);
				uptr ref = g_lookup(id);
				if (ref && At<std::uint32_t>(ref, kRefFormId) != id) ref = 0;
				const float* rp = ref ? reinterpret_cast<const float*>(ref + off::kRefPosition) : nullptr;
				const uptr cell = ref ? At<uptr>(ref, off::kRefParentCell) : 0;
				const std::uint32_t refFlags = ref ? At<std::uint32_t>(ref, 0x20) : 0u;
				const int cellState = cell ? int(At<std::uint8_t>(cell, off::kCellState)) : -1;
				if (!b) {
					logger::Write("Loaded-area body: %08X chassis %08X not in the physics world (ref at %.0f, %.0f, %.0f; ref flags %08X; parent cell state %d)", id, chassis,
						rp ? rp[0] : 0.f, rp ? rp[1] : 0.f, rp ? rp[2] : 0.f, refFlags, cellState);
					return;
				}
				const float* p = reinterpret_cast<const float*>(b + kBodyPos);
				float node[3] = { 0, 0, 0 };
				if (ref) if (const uptr loaded = At<uptr>(ref, off::kRefLoadedData)) if (const uptr root = At<uptr>(loaded, off::kLoadedData3D)) {
					const float* w = reinterpret_cast<const float*>(root + off::kNodeWorldT); node[0] = w[0]; node[1] = w[1]; node[2] = w[2]; }
				Track& t = g_track[id];
				double speed = -1;
				if (t.at && now > t.at) {
					const double dx = p[0] - t.pos[0], dy = p[1] - t.pos[1], dz = p[2] - t.pos[2];
					speed = std::sqrt(dx * dx + dy * dy + dz * dz) / ((now - t.at) / 1000.0);
				}
				t.pos[0] = p[0]; t.pos[1] = p[1]; t.pos[2] = p[2]; t.at = now;
				const bool inside = p[0] >= box[0] && p[0] <= box[3] && p[1] >= box[1] && p[1] <= box[4];
				if (logger::Verbose()) logger::Write("Loaded-area body: %08X chassis %08X at (%.1f, %.1f, %.1f) moving %.1f m/s, body flags %02X, %s the box (%.0f..%.0f, %.0f..%.0f, z %.0f..%.0f); ref at (%.1f, %.1f, %.1f) flags %08X, parent cell state %d; model at (%.1f, %.1f, %.1f)",
					id, chassis, p[0], p[1], p[2], speed, unsigned(At<std::uint8_t>(b, 0x54)), inside ? "inside" : "OUTSIDE", box[0], box[3], box[1], box[4], box[2], box[5],
					rp ? rp[0] : 0.f, rp ? rp[1] : 0.f, rp ? rp[2] : 0.f, refFlags, cellState, node[0], node[1], node[2]);
			} __except (EXCEPTION_EXECUTE_HANDLER) {}
		}

		void LogBodies(ULONGLONG now)
		{
			const uptr world = g_world.load(std::memory_order_relaxed), bound = g_bound.load(std::memory_order_relaxed);
			float box[6] = {};
			__try { if (bound) for (int i = 0; i < 3; ++i) { box[i] = At<float>(bound, 0x40 + i * 4); box[3 + i] = At<float>(bound, 0x50 + i * 4); } }
			__except (EXCEPTION_EXECUTE_HANDLER) {}
			const int ids = g_idCount.load(std::memory_order_acquire);
			for (int i = 0; i < ids; ++i) LogBody(g_ids[i].load(std::memory_order_relaxed), world, box, now);
		}

		// A flown vehicle or driver found without the persistent flag gets it back (the same call the pool makes at creation).
		std::uint32_t FlagsOf(std::uint32_t id, uptr& ref)
		{
			ref = 0;
			__try {
				ref = g_lookup(id);
				if (ref && At<std::uint32_t>(ref, kRefFormId) != id) ref = 0;
				return ref ? At<std::uint32_t>(ref, 0x20) : 0;
			} __except (EXCEPTION_EXECUTE_HANDLER) { ref = 0; return 0; }
		}
		bool SetPersistent(uptr ref)
		{
			__try { g_persist(ref, 1, 0); return (At<std::uint32_t>(ref, 0x20) & kPersistentFlag) != 0; }
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		std::unordered_map<std::uint32_t, ULONGLONG> g_lastFix;
		void KeepPersistent(ULONGLONG now)
		{
			const int ids = g_idCount.load(std::memory_order_acquire);
			for (int i = 0; i < ids; ++i) {
				const std::uint32_t id = g_ids[i].load(std::memory_order_relaxed);
				uptr ref = 0;
				const std::uint32_t flags = FlagsOf(id, ref);
				if (!ref || (flags & kPersistentFlag)) continue;
				ULONGLONG& at = g_lastFix[id];
				if (now - at < 2000) continue;
				at = now;
				const bool ok = SetPersistent(ref);
				g_persistRestored.fetch_add(1, std::memory_order_relaxed);
				logger::Write("Loaded-area watch: %08X had lost its persistent flag (flags %08X); %s", id, flags, ok ? "set again" : "could NOT set it again");
			}
		}

		// Past the loaded cells the game stops copying a vehicle's physics body to its reference and model (21:06 run: bodies
		// flew on at 10-15 m/s while the references stayed on y = 1400.x, the last spot inside; FVO's pilot then read "stuck").
		// For flown vehicles whose reference trails the body by over 1 m, FVO writes the body position to the reference (the
		// game's own setter) and shifts the model's root node by the same amount. Inside the loaded area the game keeps them
		// within 0.2 m, so this does nothing there. Rotation is left to the game.
		std::unordered_map<std::uint32_t, ULONGLONG> g_syncLogged;
		std::atomic<unsigned> g_driverSynced{0};
		// The driver gets the same pass (2026-10-30, the user: "FVO has a pass but those NPCs don't"). Past the loaded cells the game
		// does not move a seated driver with its vehicle either: drivers stayed on the spot where their vehicle left the loaded area
		// (06:42 run: one driver held (-759, 1454, -109) for a minute while its vehicle flew on) and floated there. A driver seated in
		// the vehicle is shifted by the same amount as the vehicle, reference and model, so it keeps its place in the seat.
		// Cell membership (cellfit.h, the 16:07 hang). FUN_140B52E30's own test: parent cell exterior (+0x48 bit 0 clear) with a
		// worldspace; the world's persistent cell (+0x1D8, else its parent world's, as mapguard reads it) has no place on the grid.
		constexpr uptr kCellAt = 0x00595DF0;  // (unused, float x, float y, worldspace, char create): the cell at a position
		constexpr uptr kRefile = 0x00B48CA0;  // (ref, 0, worldspace, 0, 1, 1, 1): how FUN_140B52E30 moves a ref into that cell
		std::atomic<unsigned> g_crossHeld{0}, g_crossMoved{0}, g_crossNoCell{0}, g_driverKeptInCell{0}, g_outOfCell{0}, g_syncRefused{0};
		constexpr float kMaxSyncStep = 500.0f;  // m; the sync runs each frame (a few metres a step); 500 allows a vehicle that joined the list late to catch up
		std::unordered_map<std::uint32_t, ULONGLONG> g_syncRefusedLogged;
		bool PersistentCellOf(uptr ws, uptr cell)
		{
			for (int k = 0; ws && k < 4; ++k) {
				if (const uptr c = At<uptr>(ws, 0x1D8)) return c == cell;
				if (!At<uptr>(ws, 0x1F0) || !((At<std::uint8_t>(ws, 0xF2) >> 6) & 1)) return false;
				ws = At<uptr>(ws, 0x1F0);
			}
			return false;
		}
		// The exterior grid cell a reference is listed in; false for interiors, the persistent cell and cells without a grid.
		bool ListedGrid(uptr ref, int& cx, int& cy, uptr& ws)
		{
			const uptr cell = At<uptr>(ref, off::kRefParentCell);
			if (!cell || (At<std::uint8_t>(cell, off::kCellFlags) & 1)) return false;
			ws = At<uptr>(cell, off::kCellWorldspace);
			const uptr ext = At<uptr>(cell, off::kCellExterior);
			if (!ws || !ext || PersistentCellOf(ws, cell)) return false;
			cx = At<int>(ext, 0); cy = At<int>(ext, 4);
			return true;
		}
		// True when moving the reference to (x, y) would take it out of the grid cell it is listed in.
		bool WouldLeaveCell(uptr ref, float x, float y)
		{
			int cx = 0, cy = 0; uptr ws = 0;
			return ListedGrid(ref, cx, cy, ws) && !cellfit::Inside(cx, cy, x, y);
		}
		void CarryDriver(uptr vehicle, std::uint32_t driverId, float mx, float my, float mz)
		{
			if (!driverId) return;
			const uptr d = g_lookup(driverId);
			if (!d || At<std::uint32_t>(d, kRefFormId) != driverId || npcvehicles::VehicleOf(d) != vehicle) return;
            const auto id=At<unsigned>(vehicle,kRefFormId);
            // Managed drivers have exactly one correction path, TaskTick/HoldInSeat.
            if(pairlease::Recovering(id)||vehiclekeep::RoadPair(id,driverId))return;
			const float* dp = reinterpret_cast<const float*>(d + off::kRefPosition);
			const float* vp = reinterpret_cast<const float*>(vehicle + off::kRefPosition);
			float target[3] = { dp[0] + mx, dp[1] + my, dp[2] + mz };
			if (!std::isfinite(target[0]) || !std::isfinite(target[1]) || !std::isfinite(target[2])) return;
			// Prevent cumulative drift from leaving a seated driver > 4 m behind its own vehicle across cell shifts
			// (which causes Starfield to forcibly unseat the actor and leave a frozen ghost NPC behind).
			if (std::isfinite(vp[0]) && std::isfinite(vp[1]) && std::isfinite(vp[2])) {
				const float drift = std::sqrt((target[0] - vp[0]) * (target[0] - vp[0]) +
				                              (target[1] - vp[1]) * (target[1] - vp[1]) +
				                              (target[2] - vp[2]) * (target[2] - vp[2]));
				if (drift > 4.0f) {
					target[0] = vp[0]; target[1] = vp[1]; target[2] = vp[2];
				}
			}
			const float stepX = target[0] - dp[0], stepY = target[1] - dp[1], stepZ = target[2] - dp[2];
			// Direct write (2026-10-30 07:49 run: the game's position setter takes a seated actor out of its seat). Also past the
			// driver's own grid cell: holding the reference in its cell (16:24 build) left it hundreds of metres behind its seat, the
			// game unseated the driver and its model snapped back to the stale reference (16:55 run, FF10E553: 455 m). Drivers are
			// actors, which the 16:07 deadlock path skips (FUN_140B0F7D0); a crossing is only counted.
			if (WouldLeaveCell(d, target[0], target[1])) g_driverKeptInCell.fetch_add(1, std::memory_order_relaxed);
			float* dpw = reinterpret_cast<float*>(d + off::kRefPosition); dpw[0] = target[0]; dpw[1] = target[1]; dpw[2] = target[2];
			if (const uptr loaded = At<uptr>(d, off::kRefLoadedData)) if (const uptr root = At<uptr>(loaded, off::kLoadedData3D)) {
				float* w = reinterpret_cast<float*>(root + off::kNodeWorldT);
				float* l = reinterpret_cast<float*>(root + off::kNodeLocalT);
				w[0] += stepX; w[1] += stepY; w[2] += stepZ;
				l[0] += stepX; l[1] += stepY; l[2] += stepZ;
			}
			g_driverSynced.fetch_add(1, std::memory_order_relaxed);
		}
		// Pre-render ghost-NPC shield: uses Starfield's proven NiAVObject::kAppCulled flag
		// (off::kNodeFlags = 0x118, bit 0) on BOTH dRoot AND its child body-part nodes
		// (kNodeChildren[0..kNodeChildCount-1], matching shipmodel.cpp:457-465 — setting bit 0 on
		// dRoot alone does NOT hide an Actor's skinned body parts in Starfield 1.16.244).
		std::unordered_map<std::uint32_t, std::vector<uptr>> g_culledDrivers;
		std::unordered_map<std::uint32_t, ULONGLONG> g_driverStableSince;
		std::unordered_map<std::uint32_t, uptr> g_driverRoot;  // the model the stability was judged on
		constexpr ULONGLONG kUncullStableMs = 500;
		// The renderer keeps its own record of each node and only rebuilds it when the node is marked changed (engine
		// FUN_142BD4620: sets bit 0x20000000 on the node and its parents; SetAppCulled does the same). Writing the hide
		// flag alone left stale records: heads and bodies stayed hidden while the hair, recorded later, showed.
		void MarkRedraw(uptr root)
		{
			static const unsigned char kPrologue[] = { 0x48,0x81,0x89,0x18,0x01,0x00,0x00,0x00,0x00,0x00,0x20,0x48,0x8B,0x41,0x38,0x48 };
			const uptr fn = game::Base() + off::kMarkRenderDirty;
			static const bool ok = std::memcmp(reinterpret_cast<const void*>(game::Base() + off::kMarkRenderDirty), kPrologue, sizeof kPrologue) == 0;
			if (ok && root) reinterpret_cast<void(*)(uptr)>(fn)(root);
		}
		void CullActorParts(std::uint32_t driverId, uptr root)
		{
			if (!root) return;
			auto& saved = g_culledDrivers[driverId];
			bool changed = false;
			auto hideNode = [&](uptr node) {
				if (!node) return;
				auto* flags = reinterpret_cast<std::uint64_t*>(node + off::kNodeFlags);
				if ((*flags & 1ull) == 0) {
					*flags |= 1ull; changed = true;
					if (std::find(saved.begin(), saved.end(), node) == saved.end()) saved.push_back(node);
				}
			};
			// Match shipmodel.cpp:457-465: leave root un-culled so Starfield keeps updating dRoot's world
			// transform (dw) every frame, and cull visual body-part children (depth 1 + depth 2 sub-nodes).
			const auto n = At<std::uint16_t>(root, off::kNodeChildCount);
			const auto kids = At<uptr*>(root, off::kNodeChildren);
			const unsigned lim = n < 256u ? unsigned(n) : 256u;
			for (unsigned i = 0; kids && i < lim; ++i) {
				const uptr ch = kids[i];
				if (!ch) continue;
				hideNode(ch);
				const auto vt = At<uptr*>(ch, 0);
				if (vt && reinterpret_cast<uptr(*)(uptr)>(vt[off::kVtblIsNode])(ch)) {
					const auto cn = At<std::uint16_t>(ch, off::kNodeChildCount);
					const auto ckids = At<uptr*>(ch, off::kNodeChildren);
					const unsigned clim = cn < 128u ? unsigned(cn) : 128u;
					for (unsigned j = 0; ckids && j < clim; ++j) hideNode(ckids[j]);
				}
			}
			if (changed) MarkRedraw(root);
		}
		void UncullActorParts(std::uint32_t driverId, uptr root)
		{
			const auto it = g_culledDrivers.find(driverId);
			if (it == g_culledDrivers.end()) return;
			// Restore only nodes that still belong to the live root/children (safe if 3D reloaded).
			if (root) {
				bool changed = false;
				auto unhideNode = [&](uptr node) {
					if (node && std::find(it->second.begin(), it->second.end(), node) != it->second.end()) {
						*reinterpret_cast<std::uint64_t*>(node + off::kNodeFlags) &= ~1ull; changed = true;
					}
				};
				unhideNode(root);
				const auto n = At<std::uint16_t>(root, off::kNodeChildCount);
				const auto kids = At<uptr*>(root, off::kNodeChildren);
				const unsigned lim = n < 256u ? unsigned(n) : 256u;
				for (unsigned i = 0; kids && i < lim; ++i) {
					const uptr ch = kids[i];
					if (!ch) continue;
					unhideNode(ch);
					const auto vt = At<uptr*>(ch, 0);
					if (vt && reinterpret_cast<uptr(*)(uptr)>(vt[off::kVtblIsNode])(ch)) {
						const auto cn = At<std::uint16_t>(ch, off::kNodeChildCount);
						const auto ckids = At<uptr*>(ch, off::kNodeChildren);
						const unsigned clim = cn < 128u ? unsigned(cn) : 128u;
						for (unsigned j = 0; ckids && j < clim; ++j) unhideNode(ckids[j]);
					}
				}
				if (changed) MarkRedraw(root);
			}
			g_culledDrivers.erase(it);
		}
		bool ReadPlayerLivePos(float out[3])
		{
			const uptr pl = g_lookup ? g_lookup(0x14u) : 0;
			if (!pl) return false;
			const uptr pLoaded = At<uptr>(pl, off::kRefLoadedData);
			const uptr pRoot = pLoaded ? At<uptr>(pLoaded, off::kLoadedData3D) : 0;
			if (pRoot) {
				const float* pw = reinterpret_cast<const float*>(pRoot + off::kNodeWorldT);
				if (std::isfinite(pw[0]) && std::isfinite(pw[1]) && std::isfinite(pw[2])) {
					out[0] = pw[0]; out[1] = pw[1]; out[2] = pw[2];
					return true;
				}
			}
			const float* pr = reinterpret_cast<const float*>(pl + off::kRefPosition);
			if (std::isfinite(pr[0]) && std::isfinite(pr[1]) && std::isfinite(pr[2])) {
				out[0] = pr[0]; out[1] = pr[1]; out[2] = pr[2];
				return true;
			}
			return false;
		}
		void HideDetachedGhostDriver(uptr vehicle, std::uint32_t driverId)
		{
			if (!driverId || driverId == 0x14u) return;
			const uptr d = g_lookup(driverId);
			if (!d || At<std::uint32_t>(d, kRefFormId) != driverId) return;
			const uptr dLoaded = At<uptr>(d, off::kRefLoadedData);
			const uptr dRoot = dLoaded ? At<uptr>(dLoaded, off::kLoadedData3D) : 0;
			if (!dRoot){g_driverStableSince.erase(driverId);g_culledDrivers.erase(driverId);g_driverRoot.erase(driverId);return;}
			// A model replaced between two frames proves itself again before it is drawn.
			if (auto& seen = g_driverRoot[driverId]; seen != dRoot) {
				if (seen) { g_driverStableSince[driverId] = 0; g_culledDrivers.erase(driverId); }
				seen = dRoot;
			}
            auto cullDriver = [&]() {
				g_driverStableSince[driverId] = 0;
				CullActorParts(driverId, dRoot);
			};
			auto uncullDriver = [&](bool requireStable) {
				if (requireStable) {
					const ULONGLONG nowMs = GetTickCount64();
					auto& since = g_driverStableSince[driverId];
					if (!since) { since = nowMs; CullActorParts(driverId, dRoot); return; }
					if (nowMs - since < kUncullStableMs) { CullActorParts(driverId, dRoot); return; }
				}
				UncullActorParts(driverId, dRoot);
			};
			// Traffic = cold-start job, FVO-made, or a run-time driver seen seat-linked to a run-time traffic vehicle (2026-11-25:
			// scripted/supply/patrol pilots and legacy save drivers fell through to the non-traffic branches and were un-culled
			// the same frame). A driver seated in a traffic vehicle right now is registered here, without waiting for the cell scan.
			bool isTraffic = (vehicle&&vehiclekeep::RoadPair(At<unsigned>(vehicle,kRefFormId),driverId))||npcvehicles::IsTrafficDriver(driverId) || trafficpool::IsMadeDriver(driverId) || trafficpool::IsLinkedTrafficDriver(driverId);
			if (!isTraffic && (driverId >> 24) == 0xFF) {
				if (const uptr sv = npcvehicles::VehicleOf(d)) {
					const std::uint32_t svId = At<std::uint32_t>(sv, kRefFormId);
					if (trafficpool::TrafficVehicle(svId)) { trafficpool::NoteLinkedTrafficDriver(driverId, svId); isTraffic = true; }
				}
			}
			if (!vehicle) { if (isTraffic) cullDriver(); return; }
			const std::uint32_t vehId = At<std::uint32_t>(vehicle, kRefFormId);
			const std::uint32_t vFlags = At<std::uint32_t>(vehicle, 0x20);
			const uptr vLoaded = At<uptr>(vehicle, off::kRefLoadedData);
			const uptr vRoot = vLoaded ? At<uptr>(vLoaded, off::kLoadedData3D) : 0;
			const uptr seatedIn = npcvehicles::VehicleOf(d);
			// Case 1: Vehicle is disabled/deleted or has no 3D loaded — never render a floating sitting driver.
			if ((vFlags & 0x820u) != 0 || !vRoot) {
				if (isTraffic || seatedIn == vehicle || seatedIn == 0) cullDriver();
				return;
			}
			// Case 2: Driver is seated in this vehicle.
			if (seatedIn == vehicle) {
				const float* vw = reinterpret_cast<const float*>(vRoot + off::kNodeWorldT);
				const float* dw = reinterpret_cast<const float*>(dRoot + off::kNodeWorldT);
				bool separated = false;
				if (std::isfinite(vw[0]) && std::isfinite(dw[0])) {
					const float dx = vw[0] - dw[0], dy = vw[1] - dw[1], dz = vw[2] - dw[2];
					// Judge seated visual separation strictly by live 3D node distance (|vw - dw| > 8 m: a SebPod seat is 7.9 m from the centre).
					if (dx * dx + dy * dy + dz * dz > 64.f) {
						separated = true;
					}
				}
				const int sit = npcvehicles::SitState(d);
				if (!isTraffic) uncullDriver(false);
				else if (sit == 3 && !separated) uncullDriver(true);
				else cullDriver();
				return;
			}
			// Case 3: Driver is unseated (VehicleOf == 0).
			// Traffic drivers NEVER walk on foot to board a vehicle: cull them at ANY separation.
			if (seatedIn != 0) { if (isTraffic) cullDriver(); return; }
			if (isTraffic) {
				cullDriver();
				return;
			}
			const float* vp = reinterpret_cast<const float*>(vehicle + off::kRefPosition);
			const float* dp = reinterpret_cast<const float*>(d + off::kRefPosition);
			if (!std::isfinite(vp[0]) || !std::isfinite(dp[0])) return;
			const float apart = std::sqrt((dp[0] - vp[0]) * (dp[0] - vp[0]) +
			                              (dp[1] - vp[1]) * (dp[1] - vp[1]) +
			                              (dp[2] - vp[2]) * (dp[2] - vp[2]));
			if (apart <= 15.0f) { uncullDriver(false); return; }
			cullDriver();
		}
		struct Crossing { std::uint32_t id, driverId; float to[3]; std::uint64_t poseGeneration; bool always = false; std::uint32_t serial = 0; ULONGLONG issued=0; bool model=false; std::uint64_t revision=pairpass::Revision(id); };
        bool HasStepRoot(uptr ref){
            __try {
                const auto loaded=At<uptr>(ref,off::kRefLoadedData);
                return loaded&&At<uptr>(loaded,off::kLoadedData3D);
            } __except(EXCEPTION_EXECUTE_HANDLER){return false;}
        }
		stepreceipt::Table g_stepReceipts;  // feedback batch 1 R: one receipt per StepReference move (serial 0 = a SyncOne crossing, no receipt)
		constexpr int kMaxCrossings = 64;
		Crossing g_crossings[kMaxCrossings];
		int g_crossingCount = 0;
		void SyncOne(std::uint32_t id, std::uint32_t driverId, uptr world, ULONGLONG now)
		{
			// Pre-render ghost-NPC shield runs BEFORE FleetRailActive and physics-body
			// checks so detached/unseated traffic drivers are NEVER drawn floating.
			uptr ref = 0;
			__try {
				ref = id ? g_lookup(id) : 0;
				if (!ref || At<std::uint32_t>(ref, kRefFormId) != id) ref = 0;
				HideDetachedGhostDriver(ref, driverId);
			} __except (EXCEPTION_EXECUTE_HANDLER) { ref = 0; }
			// Single Pose Writer: FleetRail owns both body and ref (Mode::Rail via FleetRailSyncPose,
			// Mode::Reference via StepReference), so SyncOne never fights a FleetRail-owned vehicle.
			if (pairlease::Recovering(id)||vehicleflight::FleetRailActive(id)) return;
			const auto generation=npcvehicles::PoseGeneration(id);
			if(!generation)return;
			const uptr component = vehiclediag::ComponentOf(id);
			if (!component) {logger::Observe("stream.sync",id,0,"driver=%08X reason=no_component",driverId);return;}
			__try {
				const uptr instance = At<uptr>(component, 0x10);
				const uptr b = BodyAt(world, instance ? At<std::uint32_t>(instance, 0x20) : kNoBody);
				if (!b) {logger::Observe("stream.sync",id,1,"driver=%08X reason=no_body instance=%p",driverId,reinterpret_cast<void*>(instance));return;}
				if (!ref) return;
				// The last component can belong to a detached/replaced scene. Do not
				// drag the live reference/model to an old falling physics body.
				const auto bodyOwner=OwnerOf(world,At<std::uint32_t>(b,kBodyId));
				if(bodyOwner!=id){logger::Observe("stream.sync",id,2,"driver=%08X reason=body_owner_mismatch owner=%08X",driverId,bodyOwner);return;}
				std::uint32_t owned[16]{};const auto count=world::SceneBodies(ref,owned);
				bool matches=false;for(unsigned i=0;i<count;++i)if(owned[i]==At<std::uint32_t>(b,kBodyId))matches=true;
				if(!matches){logger::Observe("stream.sync",id,3,"driver=%08X reason=body_not_in_live_scene body=%08X scene_count=%u",driverId,At<std::uint32_t>(b,kBodyId),count);return;}
				const float* p = reinterpret_cast<const float*>(b + kBodyPos);
				float* rp = reinterpret_cast<float*>(ref + off::kRefPosition);
				if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return;
				const float dx = p[0] - rp[0], dy = p[1] - rp[1], dz = p[2] - rp[2];
				if (dx * dx + dy * dy + dz * dz < 1.0f) return;
				// Never follow an impossible jump (16:55 run: FF10E519's body was thrown about 1,000 km and the sync moved the reference
				// 1,919 m in one step after it). The sync runs every frame, so a body more than kMaxSyncStep ahead was not flown there.
				if (dx * dx + dy * dy + dz * dz > kMaxSyncStep * kMaxSyncStep) {
					g_syncRefused.fetch_add(1, std::memory_order_relaxed);
					ULONGLONG& told = g_syncRefusedLogged[id];
					if (now - told > 10000) {
						told = now;
						logger::Write("Loaded-area sync: %08X body is %.0f m from its reference, at (%.0f, %.0f, %.0f): not followed (more than %.0f m in one step)",
							id, std::sqrt(dx * dx + dy * dy + dz * dz), p[0], p[1], p[2], kMaxSyncStep);
						// The body is the wrong one, not the car: move the car onto its own spot, which takes its body with it.
						cartrack::Moved(id, "body_back");
						const bool sent = trafficpool::MoveVehicle(id, rp[0], rp[1], rp[2], reinterpret_cast<const float*>(ref + off::kRefRotation)[2]);
						logger::Write("OBS system=stream.body event=body_back vehicle=%08X sent=%d car=%.1f,%.1f,%.1f body_was=%.1f,%.1f,%.1f", id, int(sent), rp[0], rp[1], rp[2], p[0], p[1], p[2]);
					}
					return;
				}
				float target[3] = { p[0], p[1], p[2] };
				// Past its grid cell the position-only setter would leave it listed in the old cell (the 16:07 hang). The service moves
				// it into the new cell instead (QueueCrossings); nothing is written here.
				if (WouldLeaveCell(ref, target[0], target[1])) {
					if (g_crossingCount < kMaxCrossings) g_crossings[g_crossingCount++] = { id, driverId, { target[0], target[1], target[2] }, generation };
					g_crossHeld.fetch_add(1, std::memory_order_relaxed);
					return;
				}
				const float syncDist = std::sqrt(dx * dx + dy * dy + dz * dz);
				if (syncDist > 5.0f) {
					struct SnapTrack { std::uint32_t id = 0; ULONGLONG firstAt = 0, pauseUntil = 0; int count = 0; };
					static SnapTrack g_snapTrack[32]{};
					SnapTrack* tr = nullptr;
					for (auto& e : g_snapTrack) { if (e.id == id) { tr = &e; break; } if (!tr && !e.id) tr = &e; }
					if (!tr) tr = &g_snapTrack[id % 32];
					if (tr->id != id) *tr = SnapTrack{ id, 0, 0, 0 };
					if (now < tr->pauseUntil) return;
					if (!tr->firstAt || now - tr->firstAt > 30000) { tr->firstAt = now; tr->count = 0; }
					if (++tr->count >= 3) {
						tr->pauseUntil = now + 10000;
						logger::Observe("stream.sync", id, 0x20u, "event=rubber_band snaps=%d dist=%.1f reason=repeated_large_sync_snap_paused", tr->count, syncDist);
						tr->count = 0; tr->firstAt = 0;
						return;
					}
				}
				cartrack::Trace(id, "SyncOne_writes_position");
				reinterpret_cast<void (*)(uptr, float*)>(game::Base() + kSetRefPosition)(ref, target);
				CarryDriver(ref, driverId, dx, dy, dz);
				if (const uptr loaded = At<uptr>(ref, off::kRefLoadedData)) if (const uptr root = At<uptr>(loaded, off::kLoadedData3D)) {
					float* w = reinterpret_cast<float*>(root + off::kNodeWorldT);
					float* l = reinterpret_cast<float*>(root + off::kNodeLocalT);
					const float mx = p[0] - w[0], my = p[1] - w[1], mz = p[2] - w[2];
					l[0] += mx; l[1] += my; l[2] += mz;
					w[0] = p[0]; w[1] = p[1]; w[2] = p[2];
				}
				g_synced.fetch_add(1, std::memory_order_relaxed);
				ULONGLONG& at = g_syncLogged[id];
				if (now - at > 10000) {
					at = now;
					logger::Write("Loaded-area sync: %08X reference was %.1f m behind its physics body; moved to (%.1f, %.1f, %.1f)", id, std::sqrt(dx * dx + dy * dy + dz * dz), p[0], p[1], p[2]);
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {}
		}
		// In the service: the engine's own sequence from FUN_140B52E30. Set the position; if the cell at it exists and is not the listed
		// one, refile the reference there with FUN_140B48CA0(ref, 0, ws, 0, 1, 1, 1). No cell there: nothing changes. The model and a
		// seated driver follow by the same amount, as SyncOne does.
		std::uint64_t Refile(uptr ref, std::uint32_t id, std::uint32_t driverId, float x, float y, float z, bool always = false)
		{
		cartrack::Trace(id, __func__);
			__try {
				if (At<std::uint32_t>(ref, kRefFormId) != id) return 0;
				int cx = 0, cy = 0; uptr ws = 0;
				const bool grid = ListedGrid(ref, cx, cy, ws);
				if (!always && (!grid || cellfit::Inside(cx, cy, x, y))) return 0;  // moved already, or off the grid now
				const uptr cell = grid ? reinterpret_cast<uptr (*)(uptr, float, float, uptr, char)>(game::Base() + kCellAt)(0, x, y, ws, 0) : 0;
				// Persistent-cell refs (grid == false) do not use kRefile: kSetRefPosition (0x140b4e410)
				// natively removes and re-inserts them in the worldspace persistent spatial index (FUN_140bbec70 / FUN_140bbea20).
				if (grid && !cell) {
					g_crossNoCell.fetch_add(1, std::memory_order_relaxed);
					logger::Observe("stream.sync", id, 6, "driver=%08X reason=no_cell_position_only pos=%.2f,%.2f,%.2f listed=%d,%d", driverId, x, y, z, cx, cy);
				}
				const float* rp = reinterpret_cast<const float*>(ref + off::kRefPosition);
				const float dx = x - rp[0], dy = y - rp[1], dz = z - rp[2];
				float target[3] = { x, y, z };
				reinterpret_cast<void (*)(uptr, float*)>(game::Base() + kSetRefPosition)(ref, target);
				if (grid && cell && cell != At<uptr>(ref, off::kRefParentCell))
					reinterpret_cast<void (*)(uptr, uptr, uptr, uptr, char, char, char)>(game::Base() + kRefile)(ref, 0, ws, 0, 1, 1, 1);
				CarryDriver(ref, driverId, dx, dy, dz);
				if (const uptr loaded = At<uptr>(ref, off::kRefLoadedData)) if (const uptr root = At<uptr>(loaded, off::kLoadedData3D)) {
					float* w = reinterpret_cast<float*>(root + off::kNodeWorldT);
					float* l = reinterpret_cast<float*>(root + off::kNodeLocalT);
					const float mx = x - w[0], my = y - w[1], mz = z - w[2];
					l[0] += mx; l[1] += my; l[2] += mz;
					w[0] = x; w[1] = y; w[2] = z;
				}
				if (cell) g_crossMoved.fetch_add(1, std::memory_order_relaxed);
				return 1;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}
		void QueueCrossings()
		{
			const int count = g_crossingCount; g_crossingCount = 0;
			for (int i = 0; i < count; ++i) {
				const Crossing c = g_crossings[i];
				// Feedback batch 1 R: every StepReference move ends in exactly one receipt; the guard drops it if the job dies unrun.
				const auto drop = [&](const char* why) {
					if (!c.serial) return;
					g_stepReceipts.Resolve(c.id, c.serial, false);
					logger::Observe("stream.step_receipt", c.id, 0, "serial=%u outcome=dropped reason=%s", c.serial, why);
				};
				if (lifecycle::Pending(c.id, "cellmove")) { drop("cellmove_pending"); continue; }  // one at a time per reference; the next sync asks again
				const uptr ref = g_lookup ? g_lookup(c.id) : 0;
				if (!ref) { drop("no_reference"); continue; }
				using Guard = stepreceipt::Guard;
				const auto guard = c.serial ? std::make_shared<Guard>(g_stepReceipts,c.id,c.serial) : std::shared_ptr<Guard>{};
				char key[48]; sprintf_s(key, "cellmove:%08X", c.id);
				const bool posted = lifecycle::Post(key, c.id, [=]() -> lifecycle::Work {
					const auto owned = lifecycle::Keep(ref, c.id);
					if (!owned) return {};
					return [=]() -> std::uint64_t {
						(void)guard;
						if (!lifecycle::InService()) return 0;
						if (probeguard::ProcgenHold(GetTickCount64(), mapguard::LastProcgen())) return 0;
						if ((c.poseGeneration&&c.revision!=pairpass::Revision(c.id))||pairlease::Recovering(c.id)||(c.poseGeneration && c.poseGeneration != npcvehicles::PoseGeneration(c.id))) {
							logger::Observe("stream.sync", c.id, 7, "driver=%08X reason=relocation_revoked_refile", c.driverId);
							return 0;
						}
						// If this is an unseated actor re-sync (poseGeneration == 0), re-verify the actor is still unseated
						// inside the service before calling kSetRefPosition/kRefile so we never pull a seated driver out.
						const uptr ownedRef = reinterpret_cast<uptr>(owned.get());
						if (!c.poseGeneration && npcvehicles::LooksLikeActor(ownedRef) && npcvehicles::VehicleOf(ownedRef) != 0) return 0;
						if(c.serial){
                            if(!g_stepReceipts.Current(c.id,c.serial)||!pairlease::MayMove(c.id).allow||
                               !railguard::TicketCurrent(c.issued,GetTickCount64(),c.model,HasStepRoot(ownedRef))||
                               vehicleflight::OwnRoverId()==c.id||
                               !vehiclekeep::Matches(c.id,c.driverId))return 0;
                            const auto pos=At<game::Vec3>(ownedRef,off::kRefPosition);
                            const auto view=vehiclekeep::RailView();
                            if(!view.Outside(pos.x,pos.y,c.to[0],c.to[1],GetTickCount64())){
                                logger::Observe("stream.step_receipt",c.id,8,"serial=%u outcome=dropped reason=near_view",c.serial);
                                return 0;
                            }
                        }
                        const auto done = Refile(ownedRef, c.id, c.driverId, c.to[0], c.to[1], c.to[2], c.always);
						if (done) cartrack::Moved(c.id, c.serial ? "rail_step" : "cell_refile");
						if (c.serial) g_stepReceipts.Resolve(c.id, c.serial, done != 0);  // landed only when the reference was written
						return done;
					};
				});
				if (!posted) drop("post_failed");
			}
		}
		void SyncHeld(const std::uint32_t* vehicles, const std::uint32_t* drivers, int jobs, ULONGLONG now)
		{
			const uptr world = g_world.load(std::memory_order_relaxed);
			if (!world) return;
			for (int i = 0; i < jobs; ++i) SyncOne(vehicles[i], drivers[i], world, now);
			// The player's own vehicle while FVO flies it (no FVO driver: the player rides it).
			if (const std::uint32_t own = vehicleflight::OwnRoverId(); own && vehicleflight::PilotActive(0)) SyncOne(own, 0, world, now);
			QueueCrossings();
		}
		// The detector (16:07 hang): every FVO-flown vehicle, its driver, and your own vehicle while FVO flies it, listed in one grid
		// cell but standing in another. Logged once per reference and cell pair; counted in the summary.
		struct Misfiled { std::uint32_t id; int cx, cy, px, py; float pos[3]; };
		bool ReadMisfiled(std::uint32_t id, Misfiled& m)
		{
			__try {
				const uptr ref = g_lookup ? g_lookup(id) : 0;
				uptr ws = 0;
				if (!ref || At<std::uint32_t>(ref, kRefFormId) != id || !ListedGrid(ref, m.cx, m.cy, ws)) return false;
				const float* rp = reinterpret_cast<const float*>(ref + off::kRefPosition);
				m.pos[0] = rp[0]; m.pos[1] = rp[1]; m.pos[2] = rp[2];
				m.px = cellfit::Grid(rp[0]); m.py = cellfit::Grid(rp[1]);
				return m.px != m.cx || m.py != m.cy;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		void CheckCells()
		{
			struct CrossingWatch { unsigned long long key=0; ULONGLONG retryAt=0; bool reported=false; };
			static std::unordered_map<std::uint32_t, CrossingWatch> watched;
			const auto now=GetTickCount64();
			const int n = g_idCount.load(std::memory_order_acquire);
			for (int i = 0; i < n && i < kMaxIds; ++i) {
				const std::uint32_t id = g_ids[i].load(std::memory_order_relaxed);
				Misfiled m{ id, 0, 0, 0, 0, {} };
				if (!ReadMisfiled(id, m)) continue;
				g_outOfCell.fetch_add(1, std::memory_order_relaxed);
				const unsigned long long key = (unsigned long long)(unsigned(m.cx) & 0xFFFF) << 48 | (unsigned long long)(unsigned(m.cy) & 0xFFFF) << 32 |
					(unsigned long long)(unsigned(m.px) & 0xFFFF) << 16 | (unsigned long long)(unsigned(m.py) & 0xFFFF);
				auto& watch=watched[id];
				if(watch.key!=key)watch=CrossingWatch{key};
				if(now<watch.retryAt)continue;
				// Non-actors always refile (16:07 deadlock); unseated actors also refile so any legitimately dismounted
				// far-dispatched driver snaps its Havok character controller into its current cell instead of becoming a ghost.
				const uptr ref = g_lookup ? g_lookup(id) : 0;
				const bool actor = ref && npcvehicles::LooksLikeActor(ref);
				const bool unseatedActor = actor && npcvehicles::VehicleOf(ref) == 0;
				const auto generation = npcvehicles::PoseGeneration(id);
				const bool alreadyQueued = std::any_of(g_crossings, g_crossings + g_crossingCount, [=](const Crossing& c) { return c.id == id; });
				const bool queued = ref && (( !actor && generation ) || unseatedActor) && !alreadyQueued && g_crossingCount < kMaxCrossings;
				if (queued) {
					g_crossings[g_crossingCount++] = { id, 0, { m.pos[0], m.pos[1], m.pos[2] }, unseatedActor ? 0 : generation, unseatedActor };
					watch.retryAt = now + 1000;
				}
				if(watch.reported)continue;
				watch.reported=true;
				logger::Write("Cell check: %08X is listed in grid cell (%d, %d) but stands in (%d, %d) at (%.0f, %.0f, %.0f); a cell job loading it would deadlock (16:07 hang); actor %d, refile queued %d",
					id, m.cx, m.cy, m.px, m.py, m.pos[0], m.pos[1], m.pos[2], actor, queued);
			}
		}
	}

	std::uintptr_t BodyPositionAddress(std::uint32_t id)
	{
		const uptr world = g_world.load(std::memory_order_relaxed);
		const uptr component = world ? vehiclediag::ComponentOf(id) : 0;
		if (!component) return 0;
		__try {
			const uptr instance = At<uptr>(component, 0x10);
			const uptr b = BodyAt(world, instance ? At<std::uint32_t>(instance, 0x20) : kNoBody);
			return b && OwnerOf(world, At<std::uint32_t>(b, kBodyId)) == id ? b + kBodyPos : 0;
		} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
	}
	std::uintptr_t BodyAddress(std::uint32_t bodyId)
	{
		const uptr world = g_world.load(std::memory_order_relaxed);
		if (!world || bodyId == kNoBody) return 0;
		__try { const uptr b = BodyAt(world, bodyId); return b ? b + kBodyPos : 0; }
		__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
	}
	bool BodyPosition(std::uint32_t id, float out[3])
	{
		const uptr at = BodyPositionAddress(id);
		if (!at) return false;
		__try {
			std::memcpy(out, reinterpret_cast<const void*>(at), sizeof(float) * 3);
			return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
		} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}

	bool CarryDriverOf(std::uint32_t vehicleId, float dx, float dy, float dz)
	{
		if(!npcvehicles::PoseGeneration(vehicleId))return false;
		std::uint32_t vehicles[kMaxIds], drivers[kMaxIds];
		const int jobs = npcvehicles::FlownVehicles(vehicles, drivers, (kMaxIds - 1) / 2);
		std::uint32_t driverId = 0;
		for (int i = 0; i < jobs; ++i) if (vehicles[i] == vehicleId) { driverId = drivers[i]; break; }
		if (!driverId || !g_lookup) return false;
		const unsigned before = g_driverSynced.load(std::memory_order_relaxed);
		__try {
			const uptr ref = g_lookup(vehicleId);
			if (!ref || At<std::uint32_t>(ref, kRefFormId) != vehicleId) return false;
			CarryDriver(ref, driverId, dx, dy, dz);
		} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		return g_driverSynced.load(std::memory_order_relaxed) != before;
	}

	// Cross-cell relocation helpers (see loadedarea.h). POD frames only: __try cannot share a frame with objects that have destructors.
	namespace {
		bool ReadRelocationCell(std::uint32_t id, float x, float y, RelocationCell& out)
		{
			__try {
				const uptr ref = g_lookup ? g_lookup(id) : 0;
				int cx = 0, cy = 0; uptr ws = 0;
				if (!ref || At<std::uint32_t>(ref, kRefFormId) != id || !ListedGrid(ref, cx, cy, ws)) return false;
				out.known = true; out.fromX = cx; out.fromY = cy; out.toX = cellfit::Grid(x); out.toY = cellfit::Grid(y);
				out.crossCell = !cellfit::Inside(cx, cy, x, y);
                const auto cell = reinterpret_cast<uptr (*)(uptr, float, float, uptr, char)>(game::Base() + kCellAt)(0, x, y, ws, 0);
                out.cellLoaded = cell != 0;
                const auto state = cell ? At<std::uint8_t>(cell, off::kCellState) : 0;
                out.cellAttached = state == 9 || state == 10;
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		bool ReadRelocationSettle(std::uint32_t id, float x, float y, float z, RelocationSettle& out)
		{
			__try {
				const uptr ref = g_lookup ? g_lookup(id) : 0;
				if (!ref || At<std::uint32_t>(ref, kRefFormId) != id) return false;
				out.refKnown = true;
				const float* rp = reinterpret_cast<const float*>(ref + off::kRefPosition);
				const float dx = rp[0] - x, dy = rp[1] - y, dz = rp[2] - z;
				out.gap = std::sqrt(dx * dx + dy * dy + dz * dz);
				out.atTarget = std::isfinite(out.gap) && out.gap <= 2.0f;
				int cx = 0, cy = 0; uptr ws = 0;
				out.listedGrid = ListedGrid(ref, cx, cy, ws);
				out.inDestinationCell = !out.listedGrid || cellfit::Inside(cx, cy, x, y);   // an unlisted (persistent-cell) reference has no grid cell to be wrong in
				return true;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
	}
	bool RelocationDestination(std::uint32_t vehicleId, float x, float y, RelocationCell& out)
	{
		out = RelocationCell{};
		return std::isfinite(x) && std::isfinite(y) && ReadRelocationCell(vehicleId, x, y, out);
	}
    uptr CellAt(float x,float y,uptr ws,CellAtHow* how)
    {
        CellAtHow local{};
        auto& h=how?*how:local;
        h={};
        if(!ws||!cellgrid::Valid(x,y))return 0;
        h.gx=cellgrid::Of(x);h.gy=cellgrid::Of(y);
        uptr cell=0;
        const auto started=lifecycle::SteadyMs();
#ifndef FVO_RELEASE
        const bool watched=lifecycle::InCover();
        if(watched)cellwatch::pending.store(cellwatch::Pack(cellwatch::Stage::Final,h.gx,h.gy,GetTickCount64()));
#endif
        crash::Crumb("cell lookup",int((unsigned(h.gx)<<16)|(unsigned(h.gy)&65535)));
        __try {
            h.world=At<unsigned>(ws,off::kFormId);
            cell=reinterpret_cast<uptr(*)(uptr,float,float,uptr,char)>(game::Base()+kCellAt)(0,x,y,ws,0);
            h.how=cell?CellHow::Found:CellHow::Missing;
        } __except(EXCEPTION_EXECUTE_HANDLER){cell=0;h.how=CellHow::Failed;}
#ifndef FVO_RELEASE
        if(watched)cellwatch::pending.store(0);
#endif
        crash::Crumb("cell lookup end",int(h.how));
        const auto elapsed=lifecycle::SteadyMs()-started;
        if(elapsed>=16)logger::Write("OBS system=world.cell event=slow_lookup grid=%d,%d ms=%llu in_cover=%d",h.gx,h.gy,elapsed,lifecycle::InCover());
        return cell;
    }
	bool RefileRelocated(std::uint32_t vehicleId, std::uint32_t driverId, float x, float y, float z)
	{
		const auto generation = npcvehicles::PoseGeneration(vehicleId);
		if (!generation || !g_lookup || !std::isfinite(x + y + z)) return false;   // zero: the relocation doer still owns this pose
		if (std::any_of(g_crossings, g_crossings + g_crossingCount, [=](const Crossing& c) { return c.id == vehicleId; })) return false;
		if (g_crossingCount >= kMaxCrossings) return false;
		g_crossings[g_crossingCount++] = { vehicleId, driverId, { x, y, z }, generation };
		g_crossHeld.fetch_add(1, std::memory_order_relaxed);
		return true;   // QueueCrossings (the next SyncHeld) posts it to the service; Refile is the same call SyncOne's crossing uses
	}
	std::uint32_t StepReference(std::uint32_t vehicleId, std::uint32_t driverId, float x, float y, float z)
	{
		cartrack::Trace(vehicleId, __func__);
		if (probeguard::ProcgenHold(GetTickCount64(), mapguard::LastProcgen())) return 0;
		const auto generation = npcvehicles::PoseGeneration(vehicleId);
		if (!generation || !g_lookup || !std::isfinite(x + y + z)) return 0;
		if (std::any_of(g_crossings, g_crossings + g_crossingCount, [=](const Crossing& c) { return c.id == vehicleId; })) return 0;
		if (g_crossingCount >= kMaxCrossings) return 0;
		const auto ref=g_lookup(vehicleId);
        if(!ref)return 0;
        const auto now=GetTickCount64();
        const auto serial = g_stepReceipts.Issue(vehicleId, now);
		g_crossings[g_crossingCount++] = { vehicleId, driverId, { x, y, z }, generation, true, serial, now, HasStepRoot(ref) };
		return serial;
	}
	static bool ReadRefPosSafe(uptr ref, float out[3]);
	// True when the driver is listed in another cell than the one (in memory) at its vehicle. SEH only: no objects to unwind here.
	static bool SeatedDriverMoveDue(std::uint32_t vehicleId, std::uint32_t driverId, uptr& vehicle, uptr& driver)
	{
		__try {
			vehicle = g_lookup(vehicleId); driver = g_lookup(driverId);
			if (!vehicle || !driver || At<std::uint32_t>(driver, kRefFormId) != driverId) return false;
			float to[3]{}; int cx = 0, cy = 0; uptr ws = 0;
			if (!ReadRefPosSafe(vehicle, to)) return false;
			if (!ListedGrid(driver, cx, cy, ws)) {
				logger::Observe("driver.far", vehicleId, 1, "driver=%08X event=not_gridded", driverId);
				return false;
			}
			const uptr cell = reinterpret_cast<uptr (*)(uptr, float, float, uptr, char)>(game::Base() + kCellAt)(0, to[0], to[1], ws, 0);
			return cell && cell != At<uptr>(driver, off::kRefParentCell);  // not in memory yet, or already there
		} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}
	bool FollowSeatedDriver(std::uint32_t vehicleId, std::uint32_t driverId)
	{
		if (!vehicleId || !driverId || driverId == 0x14u || !g_lookup) return false;
		const ULONGLONG now = GetTickCount64();
		if (probeguard::ProcgenHold(now, mapguard::LastProcgen()) || pairlease::Recovering(vehicleId)) return false;
		static std::unordered_map<std::uint32_t, ULONGLONG> lastAsked;
		auto& at = lastAsked[driverId];
		if (at && now - at < 1000) return false;
		uptr vehicle = 0, driver = 0;
		if (!SeatedDriverMoveDue(vehicleId, driverId, vehicle, driver)) return false;
		at = now;
		char key[48]; sprintf_s(key, "driver-follow:%08X", driverId);
		return lifecycle::Post(key, driverId, [=]() -> lifecycle::Work {
			const auto d = lifecycle::Keep(driver, driverId), v = lifecycle::Keep(vehicle, vehicleId);
			if (!d || !v) return {};
			return [=]() -> std::uint64_t {
				if (!lifecycle::InService() || probeguard::ProcgenHold(GetTickCount64(), mapguard::LastProcgen())) return 0;
				const uptr actor = reinterpret_cast<uptr>(d.get()), car = reinterpret_cast<uptr>(v.get());
				const auto linked = npcvehicles::VehicleOf(actor);
				// A loaded driver is never refiled (a sitting one is unseated by it), nor one now in another vehicle.
				if ((linked && linked != car) || !npcvehicles::IsTrafficDriver(driverId)) return 0;
				float p[3]{};
				if (!ReadRefPosSafe(car, p)) return 0;
				std::uint32_t from = 0, into = 0;
				__try {
					const uptr loaded = At<uptr>(actor, off::kRefLoadedData);
					if (loaded && At<uptr>(loaded, off::kLoadedData3D)) return 0;
					if (const uptr c = At<uptr>(actor, off::kRefParentCell)) from = At<std::uint32_t>(c, off::kFormId);
				} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
				const auto done = Refile(actor, driverId, 0, p[0], p[1], p[2], true);
				__try { if (const uptr c = At<uptr>(actor, off::kRefParentCell)) into = At<std::uint32_t>(c, off::kFormId); }
				__except (EXCEPTION_EXECUTE_HANDLER) {}
				logger::Write("OBS system=driver.far vehicle=%08X driver=%08X event=cell_move from_cell=%08X to_cell=%08X link_before=%d link_after=%d ok=%llu",
					vehicleId, driverId, from, into, int(linked == car), int(npcvehicles::VehicleOf(actor) == car), static_cast<unsigned long long>(done));
				return done;
			};
		});
	}
	stepreceipt::Receipt StepReceipt(std::uint32_t vehicleId, std::uint32_t serial, bool* lost)
	{
		return g_stepReceipts.Of(vehicleId, serial, GetTickCount64(), playclock::Running(), lost);
	}
	void ResetStepReceipts() { g_stepReceipts.Reset(); }
	void PreCullDriver(std::uint32_t driverId)
	{
		if (!driverId || driverId == 0x14u || !g_lookup) return;
		g_driverStableSince[driverId] = 0;
		__try {
			const uptr d = g_lookup(driverId);
			if (!d || At<std::uint32_t>(d, kRefFormId) != driverId) return;
			const uptr dLoaded = At<uptr>(d, off::kRefLoadedData);
			const uptr dRoot = dLoaded ? At<uptr>(dLoaded, off::kLoadedData3D) : 0;
			if (dRoot) CullActorParts(driverId, dRoot);
		} __except (EXCEPTION_EXECUTE_HANDLER) {}
	}
	void ReleaseCulledDriver(std::uint32_t driverId)
	{
		if (!driverId || !g_lookup) return;
		g_driverStableSince.erase(driverId);
		__try {
			const uptr d = g_lookup(driverId);
			const uptr dLoaded = (d && At<std::uint32_t>(d, kRefFormId) == driverId) ? At<uptr>(d, off::kRefLoadedData) : 0;
			const uptr dRoot = dLoaded ? At<uptr>(dLoaded, off::kLoadedData3D) : 0;
			UncullActorParts(driverId, dRoot);  // root 0: forgets the saved nodes without touching memory
		} __except (EXCEPTION_EXECUTE_HANDLER) { g_culledDrivers.erase(driverId); }
	}
	void ShowModel(std::uint32_t id, bool show)
	{
		if (!id || !g_lookup) return;
		__try {
			const uptr ref = g_lookup(id);
			const uptr loaded = (ref && At<std::uint32_t>(ref, kRefFormId) == id) ? At<uptr>(ref, off::kRefLoadedData) : 0;
			const uptr root = loaded ? At<uptr>(loaded, off::kLoadedData3D) : 0;
			if (show) UncullActorParts(id, root);
			else if (root) CullActorParts(id, root);
		} __except (EXCEPTION_EXECUTE_HANDLER) { if (show) g_culledDrivers.erase(id); }
	}
	static bool ReadRefPosSafe(uptr ref, float out[3])
	{
		__try {
			const float* rp = reinterpret_cast<const float*>(ref + off::kRefPosition);
			if (!std::isfinite(rp[0]) || !std::isfinite(rp[1]) || !std::isfinite(rp[2])) return false;
			out[0] = rp[0]; out[1] = rp[1]; out[2] = rp[2];
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
	}
	bool RefileUnseatedActor(std::uint32_t actorId)
	{
		if (!actorId || !g_lookup) return false;
		if (probeguard::ProcgenHold(GetTickCount64(), mapguard::LastProcgen())) return false;
		static std::unordered_map<std::uint32_t, ULONGLONG> lastTried;
		const ULONGLONG now = GetTickCount64();
		auto& at = lastTried[actorId];
		if (at && now - at < 5000) return false;
		const uptr ref = g_lookup(actorId);
		if (!ref || !npcvehicles::LooksLikeActor(ref) || npcvehicles::VehicleOf(ref) != 0) return false;
		Misfiled m{ actorId, 0, 0, 0, 0, {} };
		const bool misfiled = ReadMisfiled(actorId, m);
		if (!misfiled) {
			// Persistent-cell / FarCell unseated actor: ReadMisfiled returns false because it has no grid cell,
			// yet its Havok character controller can still ghost at an old location. Read its current ref position
			// and resync via kSetRefPosition inside the service.
			if (!ReadRefPosSafe(ref, m.pos)) return false;
		}
		at = now;
		char key[48]; sprintf_s(key, "actor-refile:%08X", actorId);
		return lifecycle::Post(key, actorId, [=]() -> lifecycle::Work {
			const auto owned = lifecycle::Keep(ref, actorId);
			if (!owned) return {};
			return [=]() -> std::uint64_t {
				if (!lifecycle::InService()) return 0;
				if (probeguard::ProcgenHold(GetTickCount64(), mapguard::LastProcgen())) return 0;
				const uptr ownedRef = reinterpret_cast<uptr>(owned.get());
				if (!npcvehicles::LooksLikeActor(ownedRef) || npcvehicles::VehicleOf(ownedRef) != 0) return 0;
				const auto ok = Refile(ownedRef, actorId, 0, m.pos[0], m.pos[1], m.pos[2], true);
				logger::Write("OBS system=stream.actor_refile actor=%08X persistent=%d from=%d,%d to=%d,%d pos=%.1f,%.1f,%.1f ok=%llu",
					actorId, misfiled ? 0 : 1, m.cx, m.cy, m.px, m.py, m.pos[0], m.pos[1], m.pos[2], static_cast<unsigned long long>(ok));
				return ok;
			};
		});
	}
	bool RelocationSettled(std::uint32_t vehicleId, float x, float y, float z, RelocationSettle& out)
	{
		out = RelocationSettle{};
		return ReadRelocationSettle(vehicleId, x, y, z, out);
	}

	// Who owns a ray-hit body (trace only; user 2026-11-07: "check the id of anything hit by rays and find out what it belongs to").
	// Ray results carry the hit body id but no owner (prefetch RayHit.formId was never filled). Any thread asks; the main thread
	// resolves with the same OwnerOf walk the wall pass uses (body +0x98 -> game 3D -> FindRef), up to 32 a frame; answers are
	// cached per physics world (body ids are reused when the world changes). 0 = not resolved yet or no reference.
	namespace {
		std::mutex g_hitOwnLock;
		std::unordered_map<std::uint32_t, std::uint32_t> g_hitOwner;  // body -> reference form id (0: none)
		std::unordered_set<std::uint32_t> g_hitAsked; std::vector<std::uint32_t> g_hitQueue;
		uptr g_hitWorld = 0;
		std::uint32_t SafeOwnerOf(uptr world, std::uint32_t body)
		{
			__try { return OwnerOf(world, body); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}
		void ResolveHitOwners()
		{
			const uptr world = g_world.load(std::memory_order_relaxed);
			std::vector<std::uint32_t> todo;
			{
				std::lock_guard<std::mutex> lk(g_hitOwnLock);
				if (world != g_hitWorld) { g_hitWorld = world; g_hitOwner.clear(); g_hitAsked.clear(); g_hitQueue.clear(); }
				const std::size_t n = std::min<std::size_t>(32, g_hitQueue.size());
				todo.assign(g_hitQueue.begin(), g_hitQueue.begin() + n); g_hitQueue.erase(g_hitQueue.begin(), g_hitQueue.begin() + n);
			}
			if (todo.empty() || !world || !g_findRef) return;
			for (const auto body : todo) {
				const std::uint32_t owner = SafeOwnerOf(world, body);
				{ std::lock_guard<std::mutex> lk(g_hitOwnLock); g_hitOwner[body] = owner; }
				logger::Write("OBS system=plan.hitbody body=%08X owner=%08X reason=%s", body, owner, owner ? "resolved_by_owner_walk" : "no_reference_owns_this_body");
			}
		}
	}
	std::uint32_t HitBodyOwner(std::uint32_t body)
	{
		if (!body || body == kNoBody) return 0;
		std::lock_guard<std::mutex> lk(g_hitOwnLock);
		if (const auto it = g_hitOwner.find(body); it != g_hitOwner.end()) return it->second;
		if (g_hitQueue.size() < 512 && g_hitAsked.size() < 8192 && g_hitAsked.insert(body).second) g_hitQueue.push_back(body);
		return 0;
	}

	bool HitBodyOwnerKnown(std::uint32_t body, std::uint32_t& owner)
	{
		owner = 0;
		if (!body || body == kNoBody) return false;
		std::lock_guard<std::mutex> lk(g_hitOwnLock);
		if (const auto it = g_hitOwner.find(body); it != g_hitOwner.end()) { owner = it->second; return true; }
		if (g_hitQueue.size() < 512 && g_hitAsked.size() < 8192 && g_hitAsked.insert(body).second) g_hitQueue.push_back(body);
		return false;
	}

	bool IsWall(std::uint32_t bodyId)
	{
		if (bodyId == kNoBody) return false;
		for (int i = 0; i < 6; ++i) if (g_walls[i].load(std::memory_order_relaxed) == bodyId) return true;
		return false;
	}

	bool Install()
	{
		for (auto& w : g_walls) w.store(kNoBody);
		g_update = reinterpret_cast<Update_t>(game::Base() + kUpdate);
		g_moveBack = reinterpret_cast<MoveBack_t>(game::Base() + kMoveBack);
		g_findRef = reinterpret_cast<FindRef_t>(game::Base() + kFindRef);
		g_lookup = reinterpret_cast<Lookup_t>(game::Base() + kLookup);
		const bool update = hook::RedirectCall(game::Base() + kUpdateCall, reinterpret_cast<void*>(g_update), reinterpret_cast<void*>(&Update));
		// Crash 18:06:24: this exact owner lookup dereferenced a freed object's
		// vtable at +2389B78. Same null-owner contract, with body generation and
		// native vtable validation; do not swallow an entire physics update.
		const bool owner=hook::RedirectCall(game::Base()+kOwnerCall,reinterpret_cast<void*>(game::Base()+kNativeOwner),reinterpret_cast<void*>(&OwnerObject));
		logger::Write("Loaded-area body owner validation %s",owner?"installed":"NOT installed (call differs)");
		int backs = 0;
		for (const uptr site : kMoveBackCalls)
			if (hook::RedirectCall(game::Base() + site, reinterpret_cast<void*>(g_moveBack), reinterpret_cast<void*>(&MoveBack))) ++backs;
		bool filter = false;
		__try {
			auto** slot = reinterpret_cast<void**>(game::Base() + kFilterSlot);
			if (reinterpret_cast<uptr>(*slot) == game::Base() + kFilterPairs) {
				DWORD old = 0;
				if (VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &old)) {
					g_filterPairs = reinterpret_cast<FilterPairs_t>(*slot);
					*slot = reinterpret_cast<void*>(&FilterPairs);
					VirtualProtect(slot, sizeof(void*), old, &old);
					filter = true;
				}
			}
		} __except (EXCEPTION_EXECUTE_HANDLER) { filter = false; }
		void* persistOriginal = nullptr;
		const bool persist = hook::Install(game::Base() + kPersist, kPersistPrologue, sizeof(kPersistPrologue), reinterpret_cast<void*>(&Persist), &persistOriginal);
		g_persist = persist ? reinterpret_cast<Persist_t>(persistOriginal) : reinterpret_cast<Persist_t>(game::Base() + kPersist);
		logger::Write("Loaded-area watch: persistence guard %s", persist ? "on" : "NOT installed (bytes differ)");
		const bool all = update && backs == 3 && filter;
		logger::Write("Loaded-area wall: FVO pass %s (collision filter %s, touch filter %s, move-back %d/3; [physics] fvoWallPass, now %s)",
			all ? "installed" : "PARTLY installed", filter ? "on" : "MISSING (vehicles still hit the walls)", update ? "on" : "MISSING", backs,
			features::On(features::Id::WallPass) ? "on" : "off");
		return all;
	}

	void Tick()
	{
		const ULONGLONG now = GetTickCount64();
		static ULONGLONG ownerReport=0;
		if(now-ownerReport>10000){ownerReport=now;const auto bad=g_badOwners.exchange(0);if(bad)logger::Write("Loaded-area owner guard: %u invalid/detached owner pointer(s) rejected",bad);}
		std::uint32_t vehicles[kMaxIds], drivers[kMaxIds];
		int jobs = npcvehicles::FlownVehicles(vehicles, drivers, (kMaxIds - 1) / 2);
		// Driverless traffic cars with their own pilot (vehicleflight): the same wall pass and reference sync, no driver to carry.
		for (int slot = 1; slot < fvolimits::kVehicles + 1 && jobs < (kMaxIds - 1) / 2; ++slot) {
			const auto car = vehicleflight::VehicleOwnedPilot(slot);
			if (car && std::find(vehicles, vehicles + jobs, car) == vehicles + jobs) { vehicles[jobs] = car; drivers[jobs] = 0; ++jobs; }
		}
		int n = 0;
		for (int i = 0; i < jobs; ++i) {
			g_ids[n++].store(vehicles[i], std::memory_order_relaxed);
			if (drivers[i]) g_ids[n++].store(drivers[i], std::memory_order_relaxed);
		}
		// The player's own vehicle while FVO's autopilot flies it (summons, follow, Auto); never the player.
		if (const std::uint32_t own = vehicleflight::OwnRoverId(); own && vehicleflight::PilotActive(0) && n < kMaxIds)
			g_ids[n++].store(own, std::memory_order_relaxed);
		g_idCount.store(n, std::memory_order_release);

		static ULONGLONG bodiesAt = 0;
		if (now - bodiesAt >= 250) { bodiesAt = now; RefreshBodies(); }
		ResolveHitOwners();  // trace only: ray-hit body -> owning reference
		WatchDrivers(drivers, jobs, now);
		const bool synced = features::On(features::Id::WallPass) && g_world.load(std::memory_order_relaxed) != 0;
		if (features::On(features::Id::WallPass)) KeepPersistent(now);
		if (synced) SyncHeld(vehicles, drivers, jobs, now);
		else {
			// Even when g_world is momentarily null (cell transition/load), still guard every flown driver!
			for (int i = 0; i < jobs; ++i) {
				if (!drivers[i]) continue;
				__try {
					const uptr ref = vehicles[i] ? g_lookup(vehicles[i]) : 0;
					const uptr validRef = (ref && At<std::uint32_t>(ref, kRefFormId) == vehicles[i]) ? ref : 0;
					HideDetachedGhostDriver(validRef, drivers[i]);
				} __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
		}
		// Also guard ALL FVO-made traffic pairs (proving, broken/waiting-unseen, orphaned, world-owned) that do not
		// currently have an active npcvehicles job (deduped against SyncHeld so each driver runs once/frame).
		{
			std::uint32_t madeVeh[kMaxIds], madeDrv[kMaxIds];
			const int madeN = trafficpool::MadeDrivers(madeVeh, madeDrv, kMaxIds);
			for (int i = 0; i < madeN; ++i) {
				bool alreadyHandled = false;
				for (int j = 0; j < jobs; ++j) {
					if (drivers[j] == madeDrv[i]) { alreadyHandled = true; break; }
				}
				if (alreadyHandled) continue;
				__try {
					const uptr ref = madeVeh[i] ? g_lookup(madeVeh[i]) : 0;
					const uptr validRef = (ref && At<std::uint32_t>(ref, kRefFormId) == madeVeh[i]) ? ref : 0;
					HideDetachedGhostDriver(validRef, madeDrv[i]);
				} __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
			// And every seat-linked run-time traffic driver no job and no registry lists (legacy save drivers, adopted-late
			// pairs, scripted pilots): before 2026-11-25 these only got a PreCullDriver every 2 s from WatchDrivers, none
			// under a cover, so a 3D rebuild showed them until the next sweep.
			std::uint32_t linkVeh[kMaxIds], linkDrv[kMaxIds];
			const int linkN = trafficpool::LinkedTrafficDrivers(linkVeh, linkDrv, kMaxIds);
			for (int i = 0; i < linkN; ++i) {
				bool alreadyHandled = false;
				for (int j = 0; j < jobs && !alreadyHandled; ++j) alreadyHandled = drivers[j] == linkDrv[i];
				for (int j = 0; j < madeN && !alreadyHandled; ++j) alreadyHandled = madeDrv[j] == linkDrv[i];
				if (alreadyHandled) continue;
				__try {
					const uptr ref = linkVeh[i] ? g_lookup(linkVeh[i]) : 0;
					const uptr validRef = (ref && At<std::uint32_t>(ref, kRefFormId) == linkVeh[i]) ? ref : 0;
					HideDetachedGhostDriver(validRef, linkDrv[i]);
				} __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
		}
		static ULONGLONG bodyLogAt = 0;
		if (now - bodyLogAt >= 5000) { bodyLogAt = now; LogBodies(now); }
		static ULONGLONG cellsAt = 0;
		if (now - cellsAt >= 1000) { cellsAt = now; CheckCells(); }
		static ULONGLONG crossLogAt = 0;
		static unsigned lastCross = 0;
		const unsigned cross = g_crossHeld.load() + g_crossMoved.load() + g_crossNoCell.load() + g_driverKeptInCell.load() + g_outOfCell.load() + g_syncRefused.load();
		if (cross != lastCross && now - crossLogAt >= 10000) {
			crossLogAt = now; lastCross = cross;
			logger::Write("Cell check (so far): %u sync(s) stopped at a cell edge, %u refiled into the next cell by the service, %u with no cell there; %u driver position write(s) across the driver's cell edge; %u out-of-cell sighting(s); %u impossible sync jump(s) refused",
				g_crossHeld.load(), g_crossMoved.load(), g_crossNoCell.load(), g_driverKeptInCell.load(), g_outOfCell.load(), g_syncRefused.load());
		}

		static ULONGLONG logAt = 0;
		static unsigned lt = 0, lb = 0, lp = 0, lr = 0, lk = 0;
		const unsigned t = g_touches.load(), b = g_moveBacks.load(), p = g_pairs.load(), r = g_rebuilds.load(), k = g_persistBlocked.load() + g_persistRestored.load() + g_synced.load() / 50;
		if ((t != lt || b != lb || p != lp || r != lr || k != lk) && now - logAt >= 5000) {
			logAt = now;
			logger::Write("Loaded-area wall: FVO pass so far: %u wall collision pair(s) dropped, %u side-wall touch(es), %u move-back(s) skipped; %u box rebuild(s); %u un-persist(s) blocked, %u persistent flag(s) restored; %u position sync(s) past the loaded cells (%u seated driver(s) carried along); %d id(s), %d bod(ies) listed",
				p, t, b, r, g_persistBlocked.load(), g_persistRestored.load(), g_synced.load(), g_driverSynced.load(), n, g_bodyCount.load());
			lt = t; lb = b; lp = p; lr = r; lk = k;
		}
	}
}
