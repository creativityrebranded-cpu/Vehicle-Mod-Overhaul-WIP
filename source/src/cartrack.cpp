// The car path recorder's game side: reads each car, writes Logs\FlyingVehicleOverhaul\cartrack.log. See cartrack.h.
#include "cartrack.h"
#include <Windows.h>
#include <cstdio>
#include <mutex>
#include <algorithm>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "addresses.h"
#include "cellbake.h"
#include "fvopaths.h"
#include "game.h"
#include "loadedarea.h"
#include "memwatch.h"
#include "navmap.h"
#include "npcvehicles.h"
#include "vehicleflight.h"

namespace cartrack
{
#ifdef FVO_RELEASE
	void Moved(unsigned, const char*) {}
	void Born(unsigned, unsigned) {}
	void Trace(unsigned, const char*) {}
	void TraceRef(unsigned long long, const char*) {}
	void Tick(const unsigned*, int) {}
#else
	namespace {
		struct Track {
			Point at, written; bool seen = false; unsigned flags = 0;
			ULONGLONG seenAt = 0, stillAt = 0, writtenAt = 0, flagsAt = 0, groundAt = 0, moverAt = 0, checkAt = 0;
			double ground = 0; bool hasGround = false, terrainOnly = false;
			const char* mover = nullptr; const char* checking = nullptr;
		};
		std::mutex g_lock;
		std::unordered_map<unsigned, Track> g_tracks;
		FILE* g_file = nullptr;
		ULONGLONG g_start = 0, g_summaryAt = 0;

		bool ReadCar(unsigned id, Point& p) {  // plain data only (__try)
			__try {
				const auto ref = reinterpret_cast<std::uintptr_t (*)(std::uint32_t)>(game::Base() + addr::kLookupFormById)(id);
				if (!ref || *reinterpret_cast<const std::uint32_t*>(ref + off::kFormId) != id) return false;
				const float* v = reinterpret_cast<const float*>(ref + off::kRefPosition);
				p = { v[0], v[1], v[2] };
				return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
			} __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		void Line(ULONGLONG now, unsigned id, const char* event, const Look& l, unsigned flags, const char* extra) {
			char ground[24] = "unknown", body[64] = "none", route[64] = "none";
			if (l.hasGround) std::snprintf(ground, sizeof ground, "%.1f", l.ground);
			if (l.hasBody) std::snprintf(body, sizeof body, "%.1f,%.1f,%.1f", l.body.x, l.body.y, l.body.z);
			if (l.hasRoute) std::snprintf(route, sizeof route, "%.1f,%.1f,%.1f", l.route.x, l.route.y, l.route.z);
			std::fprintf(g_file, "%8.2f %08X %-8s pos=%.1f,%.1f,%.1f body=%s ground=%s route=%s driver=%08X state=%s%s\n",
				(now - g_start) / 1000.0, id, event, l.car.x, l.car.y, l.car.z, body, ground, route,
				npcvehicles::VehicleDriverId(id), Names(flags).c_str(), extra);
		}
		void Open(ULONGLONG now) {
			const auto path = fvopaths::File(L"cartrack.log");
			if (path.empty()) return;
			MoveFileExW(path.c_str(), fvopaths::File(L"cartrack.previous.log").c_str(), MOVEFILE_REPLACE_EXISTING);
			g_file = _wfsopen(path.c_str(), L"w", _SH_DENYNO);
			g_start = g_summaryAt = now;
		}
	}

	namespace {
		struct Call { ULONGLONG at = 0; unsigned skipped = 0; };
		std::unordered_map<unsigned long long, Call> g_calls;
		std::size_t Where(char* out, std::size_t room, void* address) {
			HMODULE module = nullptr, self = nullptr;
			const DWORD how = GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT;
			if (!GetModuleHandleExW(how, static_cast<LPCWSTR>(address), &module)) return std::snprintf(out, room, "?");
			GetModuleHandleExW(how, reinterpret_cast<LPCWSTR>(&Where), &self);
			const char* name = module == self ? "FVO" : module == GetModuleHandleW(nullptr) ? "game" : "other";
			return std::snprintf(out, room, "%s+%llX", name, static_cast<unsigned long long>(reinterpret_cast<char*>(address) - reinterpret_cast<char*>(module)));
		}
		unsigned CarId(unsigned long long ref) {  // plain data only (__try)
			__try { return ref ? *reinterpret_cast<const std::uint32_t*>(ref + off::kFormId) : 0; }
			__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}
	}

	void Trace(unsigned vehicle, const char* function) {
		void* frames[5]{};
		const unsigned depth = CaptureStackBackTrace(1, 5, frames, nullptr);
		unsigned long long key = (static_cast<unsigned long long>(vehicle) << 32) ^ reinterpret_cast<std::uintptr_t>(function);
		for (unsigned i = 0; i < depth; ++i) key = key * 1099511628211ull ^ reinterpret_cast<std::uintptr_t>(frames[i]);
		const ULONGLONG now = GetTickCount64();
		std::lock_guard lk(g_lock);
		auto& call = g_calls[key];
		if (call.at && now - call.at < 1000) { ++call.skipped; return; }
		if (!g_file) Open(now);
		if (!g_file) return;
		char via[160] = ""; std::size_t used = 0;
		for (unsigned i = 0; i < depth && used + 32 < sizeof via; ++i) {
			if (i) via[used++] = '<';
			used += Where(via + used, sizeof via - used, frames[i]);
		}
		std::fprintf(g_file, "%8.2f %08X call     %s thread=%lu again=%u via=%s\n", (now - g_start) / 1000.0, vehicle, function,
			GetCurrentThreadId(), call.skipped, via);
		call = { now, 0 };
	}
	void TraceRef(unsigned long long ref, const char* function) { Trace(CarId(ref), function); }

	namespace {
		// ---- the memory watch: two cars at a time (position and body), every car in turn, problem cars first
		constexpr ULONGLONG kTurnMs = 3000;
		constexpr int kCars = memwatch::kSlots / 2;
		struct Watching { unsigned car = 0; ULONGLONG since = 0; std::uintptr_t at = 0, body = 0; };
		Watching g_watching[kCars];
		std::unordered_map<unsigned, ULONGLONG> g_turn;  // when each car last had the watch
		struct Writes { ULONGLONG at = 0; unsigned skipped = 0; };
		std::unordered_map<unsigned long long, Writes> g_writes;
		std::unordered_set<std::uint64_t> g_writers;  // every instruction seen writing a car: the list to hook

		std::uintptr_t CarAddress(unsigned id) {  // plain data only (__try)
			__try {
				const auto ref = reinterpret_cast<std::uintptr_t (*)(std::uint32_t)>(game::Base() + addr::kLookupFormById)(id);
				return ref && *reinterpret_cast<const std::uint32_t*>(ref + off::kFormId) == id ? ref + off::kRefPosition : 0;
			} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}
		constexpr ULONGLONG kBornMs = 8000;
		struct Birth { unsigned car = 0, body = 0; ULONGLONG since = 0; std::uintptr_t at = 0; double away = 0; };
		Birth g_births[memwatch::kSlots];

		void WatchBirths(ULONGLONG now) {
			std::uintptr_t want[memwatch::kSlots]{};
			for (int i = 0; i < memwatch::kSlots; ++i) {
				auto& b = g_births[i];
				if (b.car && now - b.since >= kBornMs) b = {};
				if (b.car && !b.at) b.at = loadedarea::BodyAddress(b.body);  // not in the world yet when it was built
				want[i] = b.at;
			}
			memwatch::Watch(want);
		}
		bool Births() { for (const auto& b : g_births) if (b.car) return true; return false; }
		bool ReadAt(std::uintptr_t at, float (&out)[3]) {  // plain data only (__try)
			__try { std::memcpy(out, reinterpret_cast<const void*>(at), sizeof out); return true; }
			__except (EXCEPTION_EXECUTE_HANDLER) { return false; }
		}
		double FarFromPlayer(const Point& car) {
			__try {
				const auto player = *reinterpret_cast<const std::uintptr_t*>(game::Base() + addr::kPlayerCharacterPtr);
				if (!player) return 0;
				const float* p = reinterpret_cast<const float*>(player + off::kRefPosition);
				return std::hypot(car.x - p[0], car.y - p[1]);
			} __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}
		void Drain(ULONGLONG now) {
			memwatch::Hit h;
			for (int n = 0; n < 2000 && memwatch::Pop(h); ++n) {
				const Watching* w = nullptr; const char* what = nullptr;
				for (const auto& x : g_watching) {
					if (x.at && h.address == x.at) { w = &x; what = "position"; }
					if (x.body && h.address == x.body) { w = &x; what = "body"; }
				}
				Watching born;
				if (!w) for (const auto& b : g_births) if (b.at && h.address == b.at) { born = { b.car, b.since, 0, b.at }; w = &born; what = "body"; }
				if (!w) continue;
				unsigned long long key = (static_cast<unsigned long long>(w->car) << 32) ^ (what[0] == 'b');
				for (const auto f : h.frames) key = key * 1099511628211ull ^ f;
				auto& seen = g_writes[key];
				if (seen.at && now - seen.at < 1000) { ++seen.skipped; continue; }
				char via[256] = ""; std::size_t used = 0;
				for (int i = 0; i < memwatch::kFrames && h.frames[i] && used + 32 < sizeof via; ++i) {
					if (i) via[used++] = '<';
					used += Where(via + used, sizeof via - used, reinterpret_cast<void*>(h.frames[i]));
				}
				float x; std::memcpy(&x, &h.value, 4);
				float whole[3]{};
				if (ReadAt(h.address, whole)) std::fprintf(g_file, "%8.2f %08X now      %s=%.1f,%.1f,%.1f\n", (now - g_start) / 1000.0, w->car, what, whole[0], whole[1], whole[2]);
				std::fprintf(g_file, "%8.2f %08X write    %s x=%.1f thread=%u again=%u by=%s\n", (now - g_start) / 1000.0, w->car, what, x,
					h.thread, seen.skipped, via);
				seen = { now, 0 };
				if (h.frames[0] && g_writers.insert(h.frames[0]).second) {
					char one[64] = ""; Where(one, sizeof one, reinterpret_cast<void*>(h.frames[0]));
					std::fprintf(g_file, "%8.2f writer   #%zu %s writes a car's %s\n", (now - g_start) / 1000.0, g_writers.size(), one, what);
				}
			}
		}
		void Aim(const unsigned* vehicles, int count, ULONGLONG now) {
			if (!memwatch::Start()) return;
			Drain(now);
			if (Births()) { WatchBirths(now); if (Births()) { for (auto& w : g_watching) w = {}; return; } }
			std::uintptr_t want[memwatch::kSlots]{};
			for (int s = 0; s < kCars; ++s) {
				auto& w = g_watching[s];
				if (w.car && now - w.since < kTurnMs && CarAddress(w.car) == w.at) {
					w.body = loadedarea::BodyPositionAddress(w.car);
				} else {
					// The car that has waited longest; one with something wrong counts as having waited 30 s longer.
					unsigned next = 0; long long best = -1;
					for (int i = 0; i < count; ++i) {
						const unsigned id = vehicles[i];
						bool taken = false; for (const auto& o : g_watching) taken = taken || (&o != &w && o.car == id);
						if (taken || !CarAddress(id)) continue;
						const auto last = g_turn.find(id);
						long long waited = last == g_turn.end() ? static_cast<long long>(now) : static_cast<long long>(now - last->second);
						const auto t = g_tracks.find(id);
						if (t != g_tracks.end() && t->second.flags) waited += 30000;
						if (waited > best) { best = waited; next = id; }
					}
					w = {};
					if (next) {
						w = { next, now, CarAddress(next), loadedarea::BodyPositionAddress(next) };
						g_turn[next] = now;
						std::fprintf(g_file, "%8.2f %08X watch    slot=%d body=%d\n", (now - g_start) / 1000.0, next, s, w.body != 0);
					}
				}
				want[s * 2] = w.at; want[s * 2 + 1] = w.body;
			}
			memwatch::Watch(want);
		}
	}

	void Moved(unsigned vehicle, const char* who) {
		std::lock_guard lk(g_lock);
		auto& t = g_tracks[vehicle];
		t.mover = who; t.moverAt = GetTickCount64();
	}

	void Born(unsigned vehicle, unsigned bodyId) {
		const ULONGLONG now = GetTickCount64();
		std::lock_guard lk(g_lock);
		if (!g_file) Open(now);
		if (!g_file || !memwatch::Start()) return;
		Point car;
		if (!ReadCar(vehicle, car)) return;
		const std::uintptr_t at = loadedarea::BodyAddress(bodyId);
		float b[3]{};
		char body[64] = "unknown";
		if (at && ReadAt(at, b)) std::snprintf(body, sizeof body, "%.1f,%.1f,%.1f", b[0], b[1], b[2]);
		const double away = FarFromPlayer(car);
		int slot = -1;  // a free spot, else the new body nearest the player, when this one is farther
		for (int i = 0; i < memwatch::kSlots; ++i) {
			if (!g_births[i].car || g_births[i].car == vehicle || now - g_births[i].since >= kBornMs) { slot = i; break; }
			if (g_births[i].away < away && (slot < 0 || g_births[i].away < g_births[slot].away)) slot = i;
		}
		std::fprintf(g_file, "%8.2f %08X born     car=%.1f,%.1f,%.1f body=%s far=%.0f watched=%d\n", (now - g_start) / 1000.0, vehicle,
			car.x, car.y, car.z, body, away, slot >= 0);
		std::fflush(g_file);
		if (slot < 0) return;
		g_births[slot] = { vehicle, bodyId, now, at, away };
		WatchBirths(now);
	}

	void Tick(const unsigned* vehicles, int count) {
		const ULONGLONG now = GetTickCount64();
		std::lock_guard lk(g_lock);
		if (!g_file) Open(now);
		if (!g_file) return;
		Aim(vehicles, count, now);
		bool wrote = false;
		for (int i = 0; i < count; ++i) {
			const unsigned id = vehicles[i];
			Point car;
			if (!ReadCar(id, car)) continue;
			auto& t = g_tracks[id];
			const double seconds = t.seen ? (now - t.seenAt) / 1000.0 : 0.0;
			const double moved = t.seen ? std::hypot(std::hypot(car.x - t.at.x, car.y - t.at.y), car.z - t.at.z) : 0.0;
			const bool first = !t.seen, jumped = !first && Jumped(moved, seconds);
			const Point from = t.at;
			if (first || moved > seconds * kStillM) t.stillAt = now;
			t.at = car; t.seenAt = now; t.seen = true;
			Look l; l.car = car;
			float b[3], r[3];
			if (loadedarea::BodyPosition(id, b)) { l.hasBody = true; l.body = { b[0], b[1], b[2] }; }
			if (vehicleflight::FleetRailPoint(id, r)) { l.hasRoute = true; l.route = { r[0], r[1], r[2] }; }
			if (first || jumped || now - t.groundAt >= 250) {  // the floor at the car's own height, else the terrain
				t.groundAt = now;
				const auto floor = navmap::At(car.x, car.y, car.z + 2.0);
				t.hasGround = floor.haveGround && std::isfinite(floor.ground);
				t.terrainOnly = !t.hasGround;
				if (t.hasGround) t.ground = floor.ground;
				else t.hasGround = cellbake::Ground(car.x, car.y, t.ground);
			}
			l.hasGround = t.hasGround; l.ground = t.ground; l.terrainOnly = t.terrainOnly;
			const unsigned flags = Flags(l, (now - t.stillAt) / 1000.0);
			char extra[160] = "";
			if (jumped) {
				const bool named = t.mover && now - t.moverAt < 1500;
				std::snprintf(extra, sizeof extra, " from=%.1f,%.1f,%.1f moved=%.0f by=%s", from.x, from.y, from.z, moved, named ? t.mover : "cause_unknown");
				Line(now, id, "jump", l, flags, extra); wrote = true;
			}
			// A named move is judged a moment later: did it leave the car on the ground with its body?
			if (t.mover && t.moverAt != t.checkAt && now - t.moverAt >= 1500) {
				t.checkAt = t.moverAt;
				const bool bad = (flags & (kUnderGround | kInAir | kBodyApart)) != 0;
				std::snprintf(extra, sizeof extra, " after=%s result=%s", t.mover, bad ? "failed" : "worked");
				if (std::strcmp(t.mover, "rail_step") != 0 || bad) { Line(now, id, "fix", l, flags, extra); wrote = true; }
			}
			if (first || (flags != t.flags && now - t.flagsAt >= 500)) {
				std::snprintf(extra, sizeof extra, " was=%s", first ? "new" : Names(t.flags).c_str());
				Line(now, id, "state", l, flags, extra); wrote = true;
				t.flags = flags; t.flagsAt = now;
			}
			const double since = std::hypot(std::hypot(car.x - t.written.x, car.y - t.written.y), car.z - t.written.z);
			if (first || since >= kPathM || (since > 1.0 && (now - t.writtenAt) / 1000.0 >= kPathS)) {
				Line(now, id, "path", l, flags, ""); wrote = true;
				t.written = car; t.writtenAt = now;
			}
		}
		if (now - g_summaryAt >= 15000) {  // the cars with something wrong, so the end of the file says what is still broken
			g_summaryAt = now;
			int bad = 0;
			for (const auto& [id, t] : g_tracks) if (t.seen && t.flags && now - t.seenAt < 5000) {
				++bad;
				std::fprintf(g_file, "%8.2f %08X wrong    pos=%.1f,%.1f,%.1f state=%s\n", (now - g_start) / 1000.0, id, t.at.x, t.at.y, t.at.z, Names(t.flags).c_str());
			}
			std::fprintf(g_file, "%8.2f summary  cars=%zu wrong=%d watched=%zu writers=%zu lost_writes=%llu\n", (now - g_start) / 1000.0, g_tracks.size(), bad,
				g_turn.size(), g_writers.size(), static_cast<unsigned long long>(memwatch::Dropped()));
			wrote = true;
		}
		if (wrote) std::fflush(g_file);
	}
#endif
}
