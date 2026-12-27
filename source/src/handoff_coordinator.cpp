#include "handoff_coordinator.h"
#include "near_far_handoff.h"

#include "addresses.h"
#include "game.h"
#include "npcvehicles.h"
#include "trafficpool.h"
#include "vehiclekeep.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <set>
#include <unordered_map>

namespace handoff_coordinator {
	near_far_handoff::Engine& TheEngine() { static near_far_handoff::Engine engine; return engine; }
	namespace {
		using uptr = std::uintptr_t;
		constexpr uptr kRefFormId = 0x28;
		using Lookup_t = uptr (*)(std::uint32_t formId);
		constexpr uptr kLookup = 0x005DE3B0;      // form by id
		template <class T> T At(uptr p, uptr off) { return *reinterpret_cast<T*>(p + off); }
		uptr Lookup(std::uint32_t id) { return reinterpret_cast<Lookup_t>(game::Base() + kLookup)(id); }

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
		// The game's own hide/show (NiAVObject vtable +0x1E8, FUN_142BD4F00): sets the flag and walks the subtree. Used for
		// the CAR only: writing its flag alone left it on screen (2026-12-26 '.' test, 451 parts flagged, still visible).
		void SetCulled(uptr node, bool hide)
		{
			const auto vt = At<uptr*>(node, 0);
			if (vt) reinterpret_cast<void (*)(uptr, bool)>(vt[0x1E8 / 8])(node, hide);
		}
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

		// One hide for every model, car or person (2026-12-26, seen working on the car): the engine's own hide on every part below the root.
		void Below(uptr node, int depth, bool hide, std::vector<uptr>& hidden, bool& changed)
		{
			if (!node || depth > 32) return;
			if (depth) {
				const bool set = At<std::uint64_t>(node, off::kNodeFlags) & 1ull;
				const auto found = std::find(hidden.begin(), hidden.end(), node);
				if (hide && !set) { SetCulled(node, true); changed = true; if (found == hidden.end()) hidden.push_back(node); }
				else if (!hide && found != hidden.end()) { SetCulled(node, false); changed = true; }
			}
			const auto vt = At<uptr*>(node, 0);
			if (!vt || !reinterpret_cast<uptr(*)(uptr)>(vt[off::kVtblIsNode])(node)) return;
			const auto n = At<std::uint16_t>(node, off::kNodeChildCount);
			const auto kids = At<uptr*>(node, off::kNodeChildren);
			for (unsigned i = 0; kids && i < n; ++i) Below(kids[i], depth + 1, hide, hidden, changed);
		}
		void MarkAll(uptr node, int depth)
		{
			if (!node || depth > 32) return;
			MarkRedraw(node);
			const auto vt = At<uptr*>(node, 0);
			if (!vt || !reinterpret_cast<uptr(*)(uptr)>(vt[off::kVtblIsNode])(node)) return;
			const auto n = At<std::uint16_t>(node, off::kNodeChildCount);
			const auto kids = At<uptr*>(node, off::kNodeChildren);
			for (unsigned i = 0; kids && i < n; ++i) MarkAll(kids[i], depth + 1);
		}
	}

		void DriverGuard(uptr vehicle, std::uint32_t driverId)
		{
			if (!driverId || driverId == 0x14u) return;
			const uptr d = Lookup(driverId);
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

	namespace { std::mutex g_takenLock; std::set<std::uint32_t> g_taken; }
	void CarTaken(std::uint32_t vehicle) { std::lock_guard lk(g_takenLock); g_taken.insert(vehicle); }
	bool TakeTaken(std::uint32_t vehicle) { std::lock_guard lk(g_takenLock); return g_taken.erase(vehicle) != 0; }

	void DriverMade(std::uint32_t driverId)
	{
		if (!driverId || driverId == 0x14u) return;
		g_driverStableSince[driverId] = 0;
		__try {
			const uptr d = Lookup(driverId);
			if (!d || At<std::uint32_t>(d, kRefFormId) != driverId) return;
			const uptr loaded = At<uptr>(d, off::kRefLoadedData);
			if (const uptr root = loaded ? At<uptr>(loaded, off::kLoadedData3D) : 0) CullActorParts(driverId, root);
		} __except (EXCEPTION_EXECUTE_HANDLER) {}
	}

	void DriverReleased(std::uint32_t driverId)
	{
		if (!driverId) return;
		g_driverStableSince.erase(driverId);
		__try {
			const uptr d = Lookup(driverId);
			const uptr loaded = (d && At<std::uint32_t>(d, kRefFormId) == driverId) ? At<uptr>(d, off::kRefLoadedData) : 0;
			UncullActorParts(driverId, loaded ? At<uptr>(loaded, off::kLoadedData3D) : 0);  // root 0: forgets the saved nodes
		} __except (EXCEPTION_EXECUTE_HANDLER) { g_culledDrivers.erase(driverId); }
	}

	void CarModel(std::uint32_t id, bool ready)
	{
		if (!id) return;
		__try {
			const uptr ref = Lookup(id);
			const uptr loaded = (ref && At<std::uint32_t>(ref, kRefFormId) == id) ? At<uptr>(ref, off::kRefLoadedData) : 0;
			const uptr root = loaded ? At<uptr>(loaded, off::kLoadedData3D) : 0;
			if (ready) UncullActorParts(id, root);
			else if (root) CullActorParts(id, root);
		} __except (EXCEPTION_EXECUTE_HANDLER) { if (ready) g_culledDrivers.erase(id); }
	}

	void Swap(uptr standIn, const Part* parts, int count, bool standInShows, std::vector<uptr>& hidden)
	{
		if (standIn) {
			auto* flags = reinterpret_cast<std::uint64_t*>(standIn + off::kNodeFlags);
			const bool is = !(*flags & 1ull);
			if (is != standInShows) { if (standInShows) *flags &= ~1ull; else *flags |= 1ull; MarkRedraw(standIn); }
		}
		for (int i = 0; i < count; ++i) {
			bool changed = false;
			Below(parts[i].node, 0, standInShows, hidden, changed);
			if (changed) MarkAll(parts[i].node, 0);
		}
		if (!standInShows) hidden.clear();
	}
}
