#include "shipmodel.h"
#include "vehicle_registry.h"
#include "handoff_coordinator.h"
#include <string>

#include "addresses.h"
#include "game.h"
#include "camtune.h"
#include "log.h"
#include "telemetry.h"

#if defined(SP_FEATURE_VEHICLE) && !defined(FVO_RELEASE)
#include "farmover.h"
#include "far_driver_proxy.h"
#include "trafficprofile.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <unordered_map>
#include "notify.h"
#include "fvopaths.h"
#include "playclock.h"
#include "runtimeforms.h"
#include "vehicleflight.h"
#include "virtualphysics.h"
#include "virtualworld.h"
#include "near_far_handoff.h"
#include "vehiclekeep.h"
#include <unordered_set>
#endif

#include <Windows.h>

#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <set>
#include <vector>

namespace shipmodel
{
	namespace
	{
		// NiAVObject / NiNode layout (1.16.244; see the engine reference).
		constexpr std::uint32_t kName = 0x10;          // BSFixedString
		constexpr std::uint32_t kParent = 0x38;
		constexpr std::uint32_t kLocal = 0x40;         // rotation 3x4 floats, translate +0x30, scale +0x3C
		constexpr std::uint32_t kWorldRotate = 0x80;     // 3x4 floats
		constexpr std::uint32_t kWorldTranslate = 0xB0;
		constexpr float kCaptureDistance = 400.0f;      // the hull is loaded within this distance of the player
		constexpr float kShipRadius = 60.0f;            // ship parts in a shared cell: within this of the ship
		constexpr float kStandingEye = 1.65f;           // first-person camera height above the player's feet
		constexpr float kSeatedEye = 1.15f;             // eye height above a seat point
		constexpr std::uint32_t kBound = 0x100;        // centre xyz, radius +0x0C
		constexpr std::uint32_t kCollision = 0x110;    // collision object (its +0x10 points back to the node)
		constexpr std::uint32_t kFlags = 0x118;        // bit 0: hidden
		constexpr std::uint32_t kChildren = 0x138;
		constexpr std::uint32_t kChildCount = 0x142;
		// vtable slots
		constexpr std::uint32_t kVIsNode = 0x20;
		constexpr std::uint32_t kVCreateClone = 0x148;
		constexpr std::uint32_t kVProcessClone = 0x178;
		constexpr std::uint32_t kVUpdateDownward = 0x248;
		constexpr std::uint32_t kVAttachChild = 0x2A0;
		constexpr std::uint32_t kVDetachChild = 0x2B8;

		std::mutex g_lock;
		struct Shared
		{
			bool want = false;
			std::uintptr_t vehicleTarget = 0;
			bool capture = false;
			bool capturePilot = false;
			bool pilotReady = false;
			float pitch = 0;
			float roll = 0;
			float heading = 0;
			bool haveHeading = false;
			bool reset = false;
			bool ready = false;
			bool unavailable = false;
			float cockpit[3] = {};
		} g_shared;

		// Owned by the player-update thread.
		struct Local
		{
			std::uintptr_t clone = 0;       // our reference held (never released: no destructor risk)
			std::uintptr_t ship = 0;        // ship it was cloned from
			std::uintptr_t attachedTo = 0;  // player root it is attached to
			std::uintptr_t vehicle = 0;   // vehicle ref whose visual children were hidden
			std::vector<std::uintptr_t> hidden;
			float cockpit[3] = {};
			float containerRot[12] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0 };
			std::uintptr_t pilot = 0;  // seated snapshot of the player (our reference held)
			ULONGLONG lastPlaceLog = 0;
			double placeMsMax = 0;
			ULONGLONG lastMissLog = 0, lastAutoCapture = 0;
		} g;

		template <class T>
		T& At(std::uintptr_t p, std::uint32_t o) { return *reinterpret_cast<T*>(p + o); }
		template <class Fn>
		Fn VFn(std::uintptr_t obj, std::uint32_t slot) { return reinterpret_cast<Fn>((*reinterpret_cast<void***>(obj))[slot / 8]); }

		template <class Fn>
		Fn EngineFn(std::uint32_t rva) { return reinterpret_cast<Fn>(game::Base() + rva); }

		std::uintptr_t AsNode(std::uintptr_t obj) { return obj ? VFn<std::uintptr_t (*)(std::uintptr_t)>(obj, kVIsNode)(obj) : 0; }
		void AddRef(std::uintptr_t obj) { InterlockedIncrement(reinterpret_cast<volatile LONG*>(obj + 8)); }

		// Reads a node name; tolerant of the string layout (direct chars or a pool entry with a 0x18 header).
		bool ReadName(std::uintptr_t obj, char* out, size_t cap)
		{
			out[0] = 0;
			__try {
				const auto p = *reinterpret_cast<const char* const*>(obj + kName);
				if (!p) {
					return false;
				}
				for (const char* s : { p, p + 0x18 }) {
					size_t n = 0;
					while (n + 1 < cap && s[n] >= 0x20 && s[n] < 0x7F) {
						++n;
					}
					if (n >= 2 && s[n] == 0) {
						std::memcpy(out, s, n);
						out[n] = 0;
						return true;
					}
				}
			}
			__except (EXCEPTION_EXECUTE_HANDLER) {
			}
			out[0] = 0;
			return false;
		}

		bool Contains(const char* s, const char* sub)
		{
			for (; *s; ++s) {
				size_t i = 0;
				while (sub[i] && std::tolower(static_cast<unsigned char>(s[i])) == sub[i]) {
					++i;
				}
				if (!sub[i]) {
					return true;
				}
			}
			return false;
		}

		template <class F>
		void Walk(std::uintptr_t obj, int depth, int maxDepth, F&& f)
		{
			if (!obj) {
				return;
			}
			f(obj, depth);
			if (depth >= maxDepth) {
				return;
			}
			if (const auto node = AsNode(obj)) {
				const auto n = At<std::uint16_t>(node, kChildCount);
				const auto kids = At<std::uintptr_t*>(node, kChildren);
				for (unsigned i = 0; kids && i < n; ++i) {
					Walk(kids[i], depth + 1, maxDepth, f);
				}
			}
		}

		// Only visual: drop collision objects (a node with one takes its world transform from physics).
		int StripCollision(std::uintptr_t root)
		{
			int stripped = 0;
			Walk(root, 0, 64, [&](std::uintptr_t o, int) {
				const auto c = At<std::uintptr_t>(o, kCollision);
				if (c && At<std::uintptr_t>(c, 0x10) == o) {
					At<std::uintptr_t>(o, kCollision) = 0;  // the cloned collision object is leaked, never added to a world
					++stripped;
				}
			});
			return stripped;
		}

		std::uintptr_t HomeShip(std::uintptr_t player)
		{
			std::uintptr_t ship = 0;
			reinterpret_cast<void (*)(std::uintptr_t, std::uintptr_t*)>(game::Base() + addr::kGetPlayerHomeShip)(player, &ship);
			if (ship) {
				reinterpret_cast<void (*)(std::uintptr_t)>(game::Base() + addr::kRefRelease)(ship);  // ships persist; we keep the pointer only for comparison
			}
			return ship;
		}

		std::uintptr_t Root3D(std::uintptr_t ref)
		{
			const auto data = At<std::uintptr_t>(ref, off::kRefLoadedData);
			return data ? At<std::uintptr_t>(data, off::kLoadedData3D) : 0;
		}

		// Engine clone of one 3D tree (NiCloningProcess as the clone pools build it, FUN_140659c00); collision removed.
		std::uintptr_t CloneTree(std::uintptr_t root, int* stripped, bool makeVisible = true)
		{
			alignas(16) std::uint8_t cp[0x80] = {};
			const auto cpp = reinterpret_cast<std::uintptr_t>(cp);
			At<std::uint32_t>(cpp, 0x20) = *reinterpret_cast<std::uint32_t*>(game::Base() + addr::kCloneCopyType);
			At<std::uint16_t>(cpp, 0x24) = 0x2400;
			At<std::uint8_t>(cpp, 0x26) = 1;
			const float one = *reinterpret_cast<float*>(game::Base() + addr::kCloneScale);
			for (int i = 0; i < 3; ++i) {
				At<float>(cpp, 0x28 + i * 4) = one;
			}
			const auto clone = VFn<std::uintptr_t (*)(std::uintptr_t, void*)>(root, kVCreateClone)(root, cp);
			if (!clone) {
				return 0;
			}
			VFn<void (*)(std::uintptr_t, void*)>(root, kVProcessClone)(root, cp);  // (cloning-process map memory is leaked)
			AddRef(clone);
			if (stripped) {
				*stripped += StripCollision(clone);
			}
			if (makeVisible) At<std::uint64_t>(clone, kFlags) &= ~1ull;
			return clone;
		}

		struct CollectRefs
		{
			void* const* vtbl;
			std::vector<std::uintptr_t>* out;
			static void Noop(CollectRefs*) {}
			static int Invoke(CollectRefs* self, std::uintptr_t* refPtr)
			{
				if (refPtr && *refPtr) {
					self->out->push_back(*refPtr);
				}
				return 1;
			}
			inline static void* const kVtbl[4] = { reinterpret_cast<void*>(&Noop), reinterpret_cast<void*>(&Noop), reinterpret_cast<void*>(&Invoke),
				reinterpret_cast<void*>(&Noop) };
		};

		// The ship's look: its hull is the module references in its exterior ship cell (the ship's own parent cell);
		// the ship reference's own 3D is only a placeholder. Each module's 3D is copied under one container at its
		// place relative to the ship (world axes); the container undoes the ship's rotation (transpose of the ship
		// root's engine-made world rotation), so under the player's root the nose points where the player faces.
		// Only possible while the hull is loaded (the player outside near the ship).
		bool Clone(std::uintptr_t player, bool vehicleMode)
		{
			const auto ship = HomeShip(player);
			if (!ship) {
				return false;
			}
			const auto pc = At<std::uintptr_t>(player, off::kRefParentCell);
			if (!pc || !At<std::uintptr_t>(pc, off::kCellWorldspace)) {
				return false;  // inside (the ship interior): the hull is not loaded
			}
			const auto sp = At<game::Vec3>(ship, off::kRefPosition);
			const auto pp = At<game::Vec3>(player, off::kRefPosition);
			if (std::hypot(sp.x - pp.x, sp.y - pp.y) > kCaptureDistance) {
				return false;
			}
			const auto shipRoot = AsNode(Root3D(ship));
			const auto cell = At<std::uintptr_t>(ship, off::kRefParentCell);
			if (!shipRoot || !cell) {
				return false;
			}
			const bool sharedCell = At<std::uintptr_t>(cell, off::kCellWorldspace) != 0;  // an exterior ship cell has none
			const ULONGLONG cloneStart = GetTickCount64();
			std::vector<std::uintptr_t> refs;
			CollectRefs cb{ CollectRefs::kVtbl, &refs };
			EngineFn<int (*)(std::uintptr_t, CollectRefs*, char)>(addr::kForEachRefInCell)(cell, &cb, 0);

			int stripped = 0;
			const auto container = CloneTree(shipRoot, &stripped);  // the placeholder root: an empty node to hold the hull
			if (!container) {
				logger::Write("Ship model: container clone failed");
				return false;
			}
			const auto shipT = At<game::Vec3>(shipRoot, kWorldTranslate);
			const float yaw = At<game::Vec3>(ship, off::kRefRotation).z;
			const auto toShip = [&](const game::Vec3& w, float o[3]) {
				const float dx = w.x - shipT.x, dy = w.y - shipT.y;
				o[0] = dx * std::cos(yaw) - dy * std::sin(yaw);  // right = (cos, -sin)
				o[1] = dx * std::sin(yaw) + dy * std::cos(yaw);  // forward = (sin, cos)
				o[2] = w.z - shipT.z;
			};
			int modules = 0;
			int engineNodesLogged = 0;
			bool cockpit = false;
			float forwardMost = -1e30f;
			char name[96];
			for (const auto r : refs) {
				if (r == ship) {
					continue;
				}
				const auto root = Root3D(r);
				if (!root) {
					continue;
				}
			if (vehicleMode) {
				// Exterior modules only. The old player clone copied thousands of cell objects at a spaceport.
				char moduleName[96];
				ReadName(root, moduleName, sizeof(moduleName));
				if (!Contains(moduleName, "smod_")) {
					continue;
				}
			}
				if (sharedCell) {
					// The ship stands in a shared world cell (e.g. a spaceport): only ship parts near this ship.
					const auto rp = At<game::Vec3>(r, off::kRefPosition);
					if (std::hypot(rp.x - sp.x, rp.y - sp.y) > kShipRadius) {
						continue;
					}
					char nm[96];
					ReadName(root, nm, sizeof(nm));
					if (!(Contains(nm, "smod_") || Contains(nm, "ship"))) {
						continue;
					}
				}
				const auto copy = CloneTree(root, &stripped);
				if (!copy) {
					continue;
				}
				// Local = the module's world transform, translation relative to the ship (world axes).
				float* m = reinterpret_cast<float*>(copy + kLocal);
				std::memcpy(m, reinterpret_cast<const float*>(root + kWorldRotate), 12 * sizeof(float));
				const auto wt = At<game::Vec3>(root, kWorldTranslate);
				m[12] = wt.x - shipT.x;
				m[13] = wt.y - shipT.y;
				m[14] = wt.z - shipT.z;
				m[15] = At<float>(root, kWorldTranslate + 0xC);  // scale
				VFn<void (*)(std::uintptr_t, std::uintptr_t, char)>(container, kVAttachChild)(container, copy, 0);
				++modules;
				float s[3];
				toShip(wt, s);
				ReadName(root, name, sizeof(name));
				if (vehicleMode && Contains(name, "engine") && engineNodesLogged < 48) {
					// Report candidate exhaust sockets without assuming their name, type or that a copied emitter runs.
					char childName[96];
					Walk(root, 0, 12, [&](std::uintptr_t o, int depth) {
						if (engineNodesLogged >= 48 || depth == 0 || !ReadName(o, childName, sizeof(childName))) return;
						if (!Contains(childName, "fx") && !Contains(childName, "exhaust") && !Contains(childName, "thrust") &&
							!Contains(childName, "flame") && !Contains(childName, "boost") && !Contains(childName, "nozzle")) return;
						float q[3];
						toShip(At<game::Vec3>(o, kWorldTranslate), q);
						if (logger::Verbose()) logger::Write("Ship vehicle: engine node %s/%s at (%.2f, %.2f, %.2f)", name, childName, q[0], q[1], q[2]);
						++engineNodesLogged;
					});
				}
				if (!cockpit && name[0] && Contains(name, "cockpit")) {
					std::memcpy(g.cockpit, s, sizeof(s));
					cockpit = true;
					logger::Write("Ship model: cockpit module '%s' at (%.1f, %.1f, %.1f)", name, s[0], s[1], s[2]);
					// The pilot's eye inside the cockpit (the space flight first-person view): a camera node, else the
					// pilot seat. Logged so the choice can be checked.
					int listed = 0;
					bool haveCam = false, haveSeat = false;
					float cam[3] = {}, seat[3] = {};
					char sub[96];
					Walk(root, 0, 12, [&](std::uintptr_t o, int depth) {
						if (depth == 0 || !ReadName(o, sub, sizeof(sub))) {
							return;
						}
						const bool isCam = Contains(sub, "camera") || Contains(sub, "cam_") || Contains(sub, "eye");
						const bool isSeat = Contains(sub, "seat") || Contains(sub, "pilot") || Contains(sub, "chair") || Contains(sub, "furniture");
						if (!isCam && !isSeat) {
							return;
						}
						float q[3];
						toShip(At<game::Vec3>(o, kWorldTranslate), q);
						if (listed++ < 30) {
							logger::Write("Ship model:   cockpit node %s at (%.2f, %.2f, %.2f)", sub, q[0], q[1], q[2]);
						}
						if (isCam && !haveCam) {
							std::memcpy(cam, q, sizeof(q));
							haveCam = true;
						}
						else if (isSeat && !haveSeat) {
							std::memcpy(seat, q, sizeof(q));
							haveSeat = true;
						}
					});
					// g.cockpit = the ship point that goes at the player's feet, so the pilot's eye is at the camera.
					if (haveCam) {
						g.cockpit[0] = cam[0];
						g.cockpit[1] = cam[1];
						g.cockpit[2] = cam[2] - kStandingEye;
						logger::Write("Ship model: first-person eye = cockpit camera node");
					}
					else if (haveSeat) {
						g.cockpit[0] = seat[0];
						g.cockpit[1] = seat[1];
						g.cockpit[2] = seat[2] + kSeatedEye - kStandingEye;
						logger::Write("Ship model: first-person eye = pilot seat + %.2f m", kSeatedEye);
					}
					else {
						g.cockpit[2] += kSeatedEye - kStandingEye;
						logger::Write("Ship model: no seat or camera node in the cockpit; eye = module origin + %.2f m", kSeatedEye);
					}
				}
				else if (!cockpit && s[1] > forwardMost) {
					forwardMost = s[1];
					std::memcpy(g.cockpit, s, sizeof(s));
				}
				if (modules <= 40) {
					if (logger::Verbose()) logger::Write("Ship model: module %s at (%.1f, %.1f, %.1f)", name[0] ? name : "?", s[0], s[1], s[2]);
				}
			}
			if (modules == 0) {
				logger::Write("Ship model: no loaded hull modules in the ship's cell (%zu refs)", refs.size());
				return false;
			}
			if (!cockpit) {
				logger::Write("Ship model: no cockpit module, using the front-most module (%.1f, %.1f, %.1f)", g.cockpit[0], g.cockpit[1], g.cockpit[2]);
			}
			// Container rotation = transpose of the ship's world rotation (undo the ship's facing).
			const float* sr = reinterpret_cast<const float*>(shipRoot + kWorldRotate);
			for (int row = 0; row < 3; ++row) {
				for (int col = 0; col < 3; ++col) {
					g.containerRot[row * 4 + col] = sr[col * 4 + row];
				}
				g.containerRot[row * 4 + 3] = 0.0f;
			}
			g.clone = container;
			g.ship = ship;
			logger::Write("Ship model: copied the hull (%d modules, %d collision objects removed) in %.0f ms", modules, stripped,
				double(GetTickCount64() - cloneStart));
			telemetry::Record("ship_model_clone", "\"modules\":%d,\"stripped\":%d,\"cockpit\":[%.1f,%.1f,%.1f]", modules, stripped, g.cockpit[0], g.cockpit[1],
				g.cockpit[2]);
			std::lock_guard lk(g_lock);
			g_shared.ready = true;
			g_shared.unavailable = false;
			std::memcpy(g_shared.cockpit, g.cockpit, sizeof(g.cockpit));
			return true;
		}

		void RestoreBody()
		{
			for (const auto o : g.hidden) {
				At<std::uint64_t>(o, kFlags) &= ~1ull;
			}
			g.hidden.clear();
		}

		void Detach()
		{
			if (!g.attachedTo) {
				return;
			}
			if (g.pilot && At<std::uintptr_t>(g.pilot, kParent) == g.attachedTo) {
				VFn<void (*)(std::uintptr_t, std::uintptr_t)>(g.attachedTo, kVDetachChild)(g.attachedTo, g.pilot);
			}
			if (At<std::uintptr_t>(g.clone, kParent) == g.attachedTo) {
				VFn<void (*)(std::uintptr_t, std::uintptr_t)>(g.attachedTo, kVDetachChild)(g.attachedTo, g.clone);
				RestoreBody();
			}
			g.hidden.clear();
			g.attachedTo = 0;
			g.vehicle = 0;
			logger::Write("Ship model: hidden");
		}

		void Attach(std::uintptr_t root, std::uintptr_t vehicle)
		{
			// The player's own body is hidden while flying (third person shows the ship only; no pilot).
			{
				const auto n = At<std::uint16_t>(root, kChildCount);
				const auto kids = At<std::uintptr_t*>(root, kChildren);
				for (unsigned i = 0; kids && i < n; ++i) {
					if (kids[i] && kids[i] != g.clone && kids[i] != g.pilot && !(At<std::uint64_t>(kids[i], kFlags) & 1)) {
						At<std::uint64_t>(kids[i], kFlags) |= 1;
						g.hidden.push_back(kids[i]);
					}
				}
			}
			VFn<void (*)(std::uintptr_t, std::uintptr_t, char)>(root, kVAttachChild)(root, g.clone, 0);
			g.attachedTo = root;
			g.vehicle = vehicle;
			logger::Write("Ship model: shown on the player (root flags 0x%llX, %zu body parts hidden)", At<std::uint64_t>(root, kFlags), g.hidden.size());
		}

		// Clone placement under the player root: the cockpit on the player, nose pitched with the view.
		void Place(float pitch, float roll, float yawDelta)
		{
			float* m = reinterpret_cast<float*>(g.clone + kLocal);
			// The cockpit on the player: offsets in the ship's frame (x right, y forward), as the player root's axes.
#if defined(SP_FEATURE_VEHICLE)
			const float t[3] = { -g.cockpit[0], -g.cockpit[1], -g.cockpit[2] };  // unused by vehicle placement
#else
			const auto eye = camtune::EyeOffset();  // in-game tuning (camtune.h)
			const float t[3] = { -(g.cockpit[0] + eye.right), -(g.cockpit[1] + eye.forward), -(g.cockpit[2] + eye.up) };
#endif
			// Attitude about the cockpit: A = Rz(heading - player heading) * Rx(pitch) * Ry(roll); local = A * containerRot,
			// translation = A * t. (Rz: positive turns the nose right, as the game's yaw.)
			const float cp = std::cos(pitch), sp = std::sin(pitch), cr = std::cos(roll), sr = std::sin(roll);
			const float B[3][3] = { { cr, 0.0f, sr }, { sp * sr, cp, -sp * cr }, { -cp * sr, sp, cp * cr } };
			const float cy = std::cos(yawDelta), sy = std::sin(yawDelta);
			const float Z[3][3] = { { cy, sy, 0.0f }, { -sy, cy, 0.0f }, { 0.0f, 0.0f, 1.0f } };
			float A[3][3];
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					A[r][c] = Z[r][0] * B[0][c] + Z[r][1] * B[1][c] + Z[r][2] * B[2][c];
				}
			}
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					m[r * 4 + c] = A[r][0] * g.containerRot[c] + A[r][1] * g.containerRot[4 + c] + A[r][2] * g.containerRot[8 + c];
				}
				m[r * 4 + 3] = 0.0f;
				m[12 + r] = A[r][0] * t[0] + A[r][1] * t[1] + A[r][2] * t[2];
			}
			m[15] = 1.0f;  // scale
			alignas(16) std::uint8_t data[0x80] = {};  // NiUpdateData: no controllers, no physics
			LARGE_INTEGER t0, t1, f;
			QueryPerformanceCounter(&t0);
			VFn<void (*)(std::uintptr_t, void*)>(g.clone, kVUpdateDownward)(g.clone, data);
			QueryPerformanceCounter(&t1);
			QueryPerformanceFrequency(&f);
			const double ms = double(t1.QuadPart - t0.QuadPart) * 1000.0 / double(f.QuadPart);
			g.placeMsMax = std::max(g.placeMsMax, ms);
			const ULONGLONG nowMs = GetTickCount64();
			if (nowMs - g.lastPlaceLog > 10000) {
				g.lastPlaceLog = nowMs;
				logger::Write("Ship model: per-frame update %.2f ms (worst %.2f ms in 10 s)", ms, g.placeMsMax);
				telemetry::Record("ship_model_update", "\"ms\":%.2f,\"worst_ms\":%.2f", ms, g.placeMsMax);
				g.placeMsMax = 0;
			}
		}

		void PlaceOnVehicle()
		{
			// Module transforms were copied in world axes relative to the landed ship. Undo the source ship's
			// world rotation; the vehicle root then supplies the moving chassis pose, including bank and pitch.
			float* m = reinterpret_cast<float*>(g.clone + kLocal);
			std::memcpy(m, g.containerRot, sizeof(g.containerRot));
			m[12] = m[13] = m[14] = 0.0f;
			m[15] = 1.0f;
			alignas(16) std::uint8_t data[0x80] = {};
			VFn<void (*)(std::uintptr_t, void*)>(g.clone, kVUpdateDownward)(g.clone, data);
		}

#if defined(SP_FEATURE_VEHICLE) && !defined(FVO_RELEASE)
		struct FarProbe {
			std::uintptr_t clone = 0, parent = 0, world = 0;
			unsigned donor = 0, run = 0, frames = 0, samples = 0;
			bool keyDown = false, attempted = false, ready = false, active = false, faulted = false;
			float scale = 1;
			game::Vec3 origin{};
			double heading = 0, distance = 0, elapsed = 0, totalMs = 0, worstMs = 0, maxError = 0;
			ULONGLONG last = 0, reported = 0;
		} g_far;
		std::atomic_flag g_farUpdating = ATOMIC_FLAG_INIT;
		std::atomic<bool> g_farReset{false};

		bool CaptureFarProbe()
		{
			if (g_far.attempted) return g_far.ready;
			const unsigned id = vehicleflight::OwnRoverId();
			const auto donorRef = id ? runtimeforms::LookupChecked(id) : 0;
			const auto donor = donorRef ? Root3D(donorRef) : 0;
			if (!donor) {
				logger::Write("OBS system=far.mover event=start_refused reason=player_rover_model_unloaded donor=%08X", id);
				return false;
			}
			g_far.attempted = true;
			g_far.donor = id;
			g_far.scale = At<float>(donor, kWorldTranslate + 12);
			std::unordered_set<std::uintptr_t> original;
			bool incomplete = false;
			Walk(donor, 0, 64, [&](std::uintptr_t node, int depth) {
				original.insert(node);
				incomplete |= depth == 64;
			});
			if (incomplete) {
				logger::Write("OBS system=far.mover event=clone_refused donor=%08X reason=donor_tree_depth", id);
				return false;
			}
			g_far.clone = CloneTree(donor, nullptr, false);
			if (!g_far.clone) {
				logger::Write("OBS system=far.mover event=clone_refused donor=%08X reason=clone_failed", id);
				return false;
			}
			bool shared = false;
			Walk(g_far.clone, 0, 64, [&](std::uintptr_t node, int depth) {
				shared |= original.contains(node);
				incomplete |= depth == 64;
			});
			if (shared || incomplete || At<std::uintptr_t>(g_far.clone, kParent)) {
				logger::Write("OBS system=far.mover event=clone_refused donor=%08X reason=clone_not_independent", id);
				return false;
			}
			const int stripped = StripCollision(g_far.clone);
			int remaining = 0;
			Walk(g_far.clone, 0, 64, [&](std::uintptr_t node, int) { remaining += At<std::uintptr_t>(node, kCollision) != 0; });
			g_far.ready = remaining == 0 && std::isfinite(g_far.scale) && g_far.scale > .01f;
			logger::Write("OBS system=far.mover event=clone donor=%08X ready=%d stripped=%d colliders=%d scale=%.3f",
				id, int(g_far.ready), stripped, remaining, double(g_far.scale));
			return g_far.ready;
		}

		void StopFarProbe(std::uintptr_t liveRoot, const char* why)
		{
			if (!g_far.active) return;
			g_far.active = false;
			At<std::uint64_t>(g_far.clone, kFlags) |= 1;
			const bool detach = liveRoot && liveRoot == g_far.parent && At<std::uintptr_t>(g_far.clone, kParent) == liveRoot;
			if (detach) VFn<void (*)(std::uintptr_t, std::uintptr_t)>(liveRoot, kVDetachChild)(liveRoot, g_far.clone);
			g_far.parent = 0;
			logger::Write("OBS system=far.mover event=stop run=%u reason=%s elapsed=%.2f frames=%u samples=%u mean_update_ms=%.4f worst_update_ms=%.4f max_pose_error_m=%.3f detached=%d",
				g_far.run, why, g_far.elapsed, g_far.frames, g_far.samples, g_far.frames ? g_far.totalMs / g_far.frames : 0,
				g_far.worstMs, g_far.maxError, int(detach));
		}

		bool StartFarProbe(std::uintptr_t player, std::uintptr_t root, std::uintptr_t world, ULONGLONG now)
		{
			float camera[3]{}, forward[3]{};
			if (!root || !vehiclekeep::ReadCameraPose(camera, forward) || std::hypot(forward[0], forward[1]) < .2f) {
				logger::Write("OBS system=far.mover event=start_refused reason=no_horizontal_camera_or_player_model");
				return false;
			}
			if (!CaptureFarProbe()) return false;
			if (At<std::uintptr_t>(g_far.clone, kParent)) {
				logger::Write("OBS system=far.mover event=start_refused reason=previous_parent_still_attached");
				return false;
			}
			g_far.origin = At<game::Vec3>(player, off::kRefPosition);
			g_far.heading = std::atan2(forward[0], forward[1]);
			const int requested = int(GetPrivateProfileIntW(L"diagnostics", L"farMoverDistance", farmover::rules::defaultDistance, fvopaths::Settings().c_str()));
			g_far.distance = std::clamp(requested, farmover::rules::minDistance, farmover::rules::maxDistance);
			const auto start = farmover::FlightArc(g_far.origin.x, g_far.origin.y, g_far.origin.z, g_far.heading, g_far.distance, 0);
			float local[16]{};
			if (!farmover::LocalTransform(reinterpret_cast<const float*>(root + kWorldRotate), start, g_far.scale, local)) {
				logger::Write("OBS system=far.mover event=start_refused reason=invalid_parent_transform");
				return false;
			}
			std::memcpy(reinterpret_cast<void*>(g_far.clone + kLocal), local, sizeof(local));
			VFn<void (*)(std::uintptr_t, std::uintptr_t, char)>(root, kVAttachChild)(root, g_far.clone, 0);
			if (At<std::uintptr_t>(g_far.clone, kParent) != root) {
				logger::Write("OBS system=far.mover event=start_refused reason=attachment_failed");
				return false;
			}
			g_far.parent = root;
			g_far.world = world;
			g_far.active = true;
			g_far.elapsed = g_far.totalMs = g_far.worstMs = g_far.maxError = 0;
			g_far.frames = g_far.samples = 0;
			g_far.last = now;
			g_far.reported = 0;
			++g_far.run;
			At<std::uint64_t>(g_far.clone, kFlags) &= ~1ull;
			logger::Write("OBS system=far.mover event=start run=%u donor=%08X origin=%.2f,%.2f,%.2f target=%.2f,%.2f,%.2f distance_m=%.0f speed_mps=%.1f climb_mps=%.2f duration_s=%.1f scene_only=1 driver=0 chassis=0 thread=%lu",
				g_far.run, g_far.donor, double(g_far.origin.x), double(g_far.origin.y), double(g_far.origin.z),
				start.x, start.y, start.z, g_far.distance, farmover::rules::speed, farmover::rules::climb, farmover::rules::duration, GetCurrentThreadId());
			return true;
		}

		void TickFarProbe(std::uintptr_t player, bool resetting)
		{
			if (g_far.faulted) return;
			DWORD pid = 0;
			GetWindowThreadProcessId(GetForegroundWindow(), &pid);
			const bool down = pid == GetCurrentProcessId() && (GetAsyncKeyState(VK_CONTROL) & 0x8000) &&
				(GetAsyncKeyState(VK_SHIFT) & 0x8000) && (GetAsyncKeyState(VK_F11) & 0x8000);
			const bool pressed = down && !g_far.keyDown;
			g_far.keyDown = down;
			if (!pressed && !g_far.active) return;
			const auto root = player ? AsNode(Root3D(player)) : 0;
			const auto cell = player ? At<std::uintptr_t>(player, off::kRefParentCell) : 0;
			const auto world = cell && !(At<std::uint8_t>(cell, off::kCellFlags) & 1) ? At<std::uintptr_t>(cell, off::kCellWorldspace) : 0;
			if (resetting || !world || (g_far.active && (root != g_far.parent || world != g_far.world))) {
				const char* reason = resetting ? "save_reset" : !world ? "left_exterior" : world != g_far.world ? "world_changed" : "parent_changed";
				StopFarProbe(root, reason);
				if (pressed) logger::Write("OBS system=far.mover event=start_refused reason=need_stable_exterior");
				return;
			}
			const auto now = GetTickCount64();
			const bool playing = playclock::Running();
			if (pressed) {
				if (g_far.active) { StopFarProbe(root, "toggle"); return; }
				if (!playing) { logger::Write("OBS system=far.mover event=start_refused reason=play_paused"); return; }
				if (!StartFarProbe(player, root, world, now)) return;
			}
			const double seconds = double(now - g_far.last) / 1000.0;
			g_far.last = now;
			if (!playing) return;
			g_far.elapsed = farmover::Advance(g_far.elapsed, seconds, true);
			const auto pose = farmover::FlightArc(g_far.origin.x, g_far.origin.y, g_far.origin.z, g_far.heading, g_far.distance, g_far.elapsed);
			float local[16]{};
			if (At<std::uintptr_t>(g_far.clone, kParent) != root ||
				!farmover::LocalTransform(reinterpret_cast<const float*>(root + kWorldRotate), pose, g_far.scale, local)) {
				StopFarProbe(root, "lost_attachment_or_transform");
				return;
			}
			LARGE_INTEGER began{}, ended{};
			QueryPerformanceCounter(&began);
			std::memcpy(reinterpret_cast<void*>(g_far.clone + kLocal), local, sizeof(local));
			alignas(16) std::uint8_t data[0x80] = {};  // same visual-only scene update as PlaceOnVehicle
			VFn<void (*)(std::uintptr_t, void*)>(g_far.clone, kVUpdateDownward)(g_far.clone, data);
			QueryPerformanceCounter(&ended);
			static const double ticksPerMs = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return double(f.QuadPart) / 1000.0; }();
			const double ms = (ended.QuadPart - began.QuadPart) / ticksPerMs;
			const auto actual = At<game::Vec3>(g_far.clone, kWorldTranslate);
			const double error = std::hypot(actual.x - pose.x, actual.y - pose.y, actual.z - pose.z);
			if (!std::isfinite(error)) { StopFarProbe(root, "invalid_scene_pose"); return; }
			++g_far.frames;
			g_far.totalMs += ms;
			g_far.worstMs = std::max(g_far.worstMs, ms);
			g_far.maxError = std::max(g_far.maxError, error);
			if (!g_far.reported || now - g_far.reported >= 1000 || g_far.elapsed >= farmover::rules::duration) {
				g_far.reported = now;
				++g_far.samples;
				const auto pp = At<game::Vec3>(player, off::kRefPosition);
				float eye[3]{}, forward[3]{};
				const bool camera = vehiclekeep::ReadCameraPose(eye, forward);
				const double dx = actual.x - eye[0], dy = actual.y - eye[1], dz = actual.z - eye[2], dist = std::hypot(dx, dy, dz);
				const double angle = camera && dist > .01 ? std::acos(std::clamp((dx * forward[0] + dy * forward[1] + dz * forward[2]) / dist, -1.0, 1.0)) * 57.2957795 : -1.0;
				logger::Write("OBS system=far.mover event=sample run=%u t=%.2f player_cell=%08X distance_m=%.1f target=%.2f,%.2f,%.2f scene=%.2f,%.2f,%.2f pose_error_m=%.3f yaw=%.2f pitch=%.3f camera_read=%d angle_deg=%.1f root_hidden=%d model_hidden=%d bound_radius_m=%.2f update_ms=%.4f thread=%lu",
					g_far.run, g_far.elapsed, At<unsigned>(cell, off::kFormId), std::hypot(double(actual.x - pp.x), double(actual.y - pp.y)),
					pose.x, pose.y, pose.z, double(actual.x), double(actual.y), double(actual.z), error, pose.heading, pose.pitch,
					int(camera), angle, int(At<std::uint64_t>(root, kFlags) & 1), int(At<std::uint64_t>(g_far.clone, kFlags) & 1),
					double(At<float>(g_far.clone, kBound + 12)), ms, GetCurrentThreadId());
			}
			if (g_far.elapsed >= farmover::rules::duration) StopFarProbe(root, "complete");
		}

		void GuardFarProbe(std::uintptr_t player, bool resetting)
		{
			__try { TickFarProbe(player, resetting); }
			__except (EXCEPTION_EXECUTE_HANDLER) {
				g_far.faulted = true;
				logger::Write("OBS system=far.mover event=fault run=%u code=%08X", g_far.run, unsigned(GetExceptionCode()));
				__try { StopFarProbe(0, "fault"); } __except (EXCEPTION_EXECUTE_HANDLER) {}
			}
		}

		void UpdateFarProbe(std::uintptr_t player)
		{
			// Standalone and core both call from existing game updates. An overlapping update skips without waiting.
			if (g_farUpdating.test_and_set(std::memory_order_acquire)) return;
			GuardFarProbe(player, g_farReset.exchange(false, std::memory_order_acq_rel));
			g_farUpdating.clear(std::memory_order_release);
		}
#endif
	}

	void Show(bool show)
	{
		std::lock_guard lk(g_lock);
		g_shared.want = show;
	}

	void ShowOnVehicle(std::uintptr_t vehicle)
	{
		std::lock_guard lk(g_lock);
		g_shared.vehicleTarget = vehicle;
		g_shared.want = vehicle != 0;
	}

	void SetPitch(float radians)
	{
		std::lock_guard lk(g_lock);
		g_shared.pitch = radians;
	}

	void SetAttitude(float pitch, float roll)
	{
		std::lock_guard lk(g_lock);
		g_shared.pitch = pitch;
		g_shared.roll = roll;
	}

	void SetHeading(float yaw)
	{
		std::lock_guard lk(g_lock);
		g_shared.heading = yaw;
		g_shared.haveHeading = true;
	}

	void Capture()
	{
		std::lock_guard lk(g_lock);
		g_shared.capture = true;
	}

	void CapturePilot()
	{
		std::lock_guard lk(g_lock);
		g_shared.capturePilot = true;
	}

	bool PilotReady()
	{
		std::lock_guard lk(g_lock);
		return g_shared.pilotReady;
	}

	bool CockpitOffset(float out[3])
	{
		std::lock_guard lk(g_lock);
		if (!g_shared.ready) {
			return false;
		}
		std::memcpy(out, g_shared.cockpit, sizeof(g_shared.cockpit));
		return true;
	}

	bool Ready()
	{
		std::lock_guard lk(g_lock);
		return g_shared.ready;
	}

	bool Unavailable()
	{
		std::lock_guard lk(g_lock);
		return g_shared.unavailable;
	}

	void Reset()
	{
#if defined(SP_FEATURE_VEHICLE) && !defined(FVO_RELEASE)
		g_farReset.store(true, std::memory_order_release);
#endif
		std::lock_guard lk(g_lock);
		g_shared = Shared{};
		g_shared.reset = true;
	}

#ifndef FVO_RELEASE
	namespace
	{
		// Drawn drivers (notes/VIRTUAL_DRIVER_DESIGN_20261226.md). A template is a detached copy of a seated traffic driver; each
		// car gets one copy of a template, kept and re-attached (the engine clone leaks, and a held node survives a model reload).
		struct Template { std::uintptr_t clone = 0; std::uint32_t base = 0; };
		struct DrawnCar
		{
			struct { bool copyUp = false; } sw;  // the copy is attached (hidden unless shown)
			bool shown = false;
			std::uintptr_t clone = 0, root = 0;
			std::uintptr_t anchor = 0;       // the node that holds the hull: the copy hangs from it and moves as it moves
			std::uintptr_t own = 0;          // a clone of this car's own seated driver: the copy wears what they wear
			std::uint32_t ownDriver = 0;
			bool rail = false;               // a rail moves the car now
			const char* broken = nullptr;    // the standing rule it breaks now (watch only)
			float seatAt[16] = {};           // the seat in the car's model when the copy went on (reports)
			float anchorAt[3] = {};          // where that node sat in the car when the copy went on
			std::uintptr_t seatKeyword = 0;
			std::uint32_t base = 0, seated = 0, dead = 0, outside = 0, hiddenDriver = 0;
			std::vector<std::uintptr_t> hidden;  // the real driver's parts hidden by the test key
			ULONGLONG seatedSince = 0, seenAt = 0, retryAt = 0;
			bool forced = false, listed = false;
		};
		std::mutex g_drawLock;
		std::vector<DriverCar> g_drawList;   // newest facts from npcvehicles
		bool g_drawFresh = false;
		struct DrawAsk { std::uint32_t vehicle; std::string step; };  // a report asked for by the swap test
		std::vector<DrawAsk> g_drawKeys;
		std::unordered_map<std::uint32_t, DrawnCar> g_drawn;
		std::unordered_map<std::uint32_t, bool> g_wantCopy;          // the engine's order (g_drawLock)
		std::unordered_map<std::uint32_t, DriverView> g_driverViews;  // what is really there (g_drawLock)
		std::vector<Template> g_templates;
		std::wstring g_neverFile;
		ULONGLONG g_drawStep = 0, g_drawSummary = 0;
		constexpr std::size_t kMaxTemplates = 8, kMaxDrawn = 96;
		constexpr ULONGLONG kTemplateSitMs = 2000;

		// The engine's form lookup (as npcvehicles.cpp RefById); a reused or gone id answers 0.
		std::uintptr_t CopyRef(std::uint32_t id)
		{
			if (!id) return 0;
			__try {
				const auto r = reinterpret_cast<std::uintptr_t (*)(std::uint32_t)>(game::Base() + addr::kLookupFormById)(id);
				return r && *reinterpret_cast<std::uint32_t*>(r + off::kFormId) == id ? r : 0;
			}
			__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}

		void CopyCensus(const char* stage, std::uintptr_t tree)
		{
			int nodes = 0, hidden = 0, named = 0;
			char names[600]{};
			Walk(tree, 0, 32, [&](std::uintptr_t o, int depth) {
				++nodes;
				if (At<std::uint64_t>(o, kFlags) & 1) ++hidden;
				char n[64];
				if (depth <= 2 && named < 24 && ReadName(o, n, sizeof(n))) {
					strncat_s(names, n, _TRUNCATE);
					strncat_s(names, (At<std::uint64_t>(o, kFlags) & 1) ? "(hidden)," : ",", _TRUNCATE);
					++named;
				}
			});
			logger::Write("OBS system=drivercopy event=census stage=%s nodes=%d hidden=%d names=%s", stage, nodes, hidden, names);
		}

		std::uintptr_t CallSeatNode(std::uintptr_t fn, std::uintptr_t ref, std::uintptr_t keyword)
		{
			__try { return reinterpret_cast<std::uintptr_t (*)(std::uintptr_t, std::uintptr_t)>(fn)(ref, keyword); }
			__except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
		}

		// Where the game would seat a driver in this vehicle, relative to its model: the game's own seat marker, any vehicle.
		bool SeatLocal(std::uintptr_t ref, std::uintptr_t root, std::uintptr_t keyword, float local[16])
		{
			static const unsigned char kHead[] = { 0x48,0x89,0x54,0x24,0x10,0x53,0x56,0x57,0x48,0x83,0xEC,0x40 };
			const auto fn = game::Base() + addr::kSeatMarkerNode;
			static const bool ok = std::memcmp(reinterpret_cast<const void*>(game::Base() + addr::kSeatMarkerNode), kHead, sizeof kHead) == 0;
			const auto id = At<std::uint32_t>(ref, off::kFormId);
			if (!ok || !keyword) {
				logger::Write("OBS system=drivercopy event=seat_refused vehicle=%08X reason=%s", id, ok ? "no_driver_seat" : "game_code_differs");
				return false;
			}
			logger::Write("OBS system=drivercopy event=seat_call vehicle=%08X keyword=%llX", id, static_cast<unsigned long long>(keyword));
			const auto node = CallSeatNode(fn, ref, keyword);
			logger::Write("OBS system=drivercopy event=seat_done vehicle=%08X node=%llX", id, static_cast<unsigned long long>(node));
			if (!node) return false;
			char name[96]{};
			ReadName(node, name, sizeof(name));
			const bool made = far_driver_proxy::Relative(reinterpret_cast<const float*>(root + kWorldRotate), reinterpret_cast<const float*>(node + kWorldRotate), local);
			logger::Write("OBS system=drivercopy event=seat_node vehicle=%08X name=%s ok=%d offset=%.2f,%.2f,%.2f facing=%.3f,%.3f parent_is_root=%d",
				id, name, int(made), made ? local[12] : 0, made ? local[13] : 0, made ? local[14] : 0, made ? local[0] : 0, made ? local[1] : 0,
				int(At<std::uintptr_t>(node, kParent) == root));
			return made;
		}

		void Redraw(std::uintptr_t node)
		{
			static const unsigned char kDirty[] = { 0x48,0x81,0x89,0x18,0x01,0x00,0x00,0x00,0x00,0x00,0x20,0x48,0x8B,0x41,0x38,0x48 };
			if (std::memcmp(reinterpret_cast<const void*>(game::Base() + off::kMarkRenderDirty), kDirty, sizeof kDirty) == 0)
				reinterpret_cast<void (*)(std::uintptr_t)>(game::Base() + off::kMarkRenderDirty)(node);
		}

		std::uint32_t BaseId(std::uintptr_t ref)
		{
			const auto base = At<std::uintptr_t>(ref, 0x98);
			return base ? At<std::uint32_t>(base, off::kFormId) : 0;
		}

		// Nobody is drawn in this car again: its driver died, or you took it. On the vehicle's record.
		void MarkDead(std::uint32_t vehicle, std::uint32_t base)
		{
			std::lock_guard record(vehicle_registry::Lock());
			auto& car = vehicle_registry::Records().At(vehicle);
			if (!car.base) car.base = base;
			if (car.base == base) car.marks |= vehicle_registry::DriverDied;
		}
		bool NobodyDrawn(std::uint32_t vehicle, std::uint32_t base)
		{
			std::lock_guard record(vehicle_registry::Lock());
			const auto* car = vehicle_registry::Records().Find(vehicle);
			return car && car->Is(vehicle_registry::DriverDied) && car->base == base;
		}

		// Saves from before the vehicle record listed the cars whose driver died in the traffic folder: read, never written again.
		void ReadOldDead()
		{
			const auto dir = trafficprofile::Routes();
			if (dir.empty()) return;
			const auto file = dir + L"\\virtualdrivers.txt";
			if (file == g_neverFile) return;
			g_neverFile = file;
			std::ifstream in{ std::filesystem::path(file) };
			std::uint32_t vehicle = 0, base = 0; int read = 0;
			std::lock_guard record(vehicle_registry::Lock());
			while (in >> std::hex >> vehicle >> base) { MarkDead(vehicle, base); ++read; }
			if (read) logger::Write("OBS system=drivercopy event=old_record_read dead=%d", read);
		}

		// The copy moves with the hull, whatever moves the hull (physics, far movement, damage): it hangs from the node that holds
		// the car's largest drawn mesh. (2026-12-26: hung from the model's base node, a wrecked car came away from it.)
		std::uintptr_t HullNode(std::uintptr_t root, float& radius)
		{
			std::uintptr_t anchor = root;
			radius = 0;
			Walk(root, 0, 16, [&](std::uintptr_t o, int depth) {
				if (depth == 0 || AsNode(o) || (At<std::uint64_t>(o, kFlags) & 1)) return;
				const float r = At<float>(o, kBound + 0xC);
				const auto parent = At<std::uintptr_t>(o, kParent);
				if (std::isfinite(r) && r > radius && r < 100.0f && parent) { radius = r; anchor = parent; }
			});
			return anchor;
		}

		bool InTree(std::uintptr_t root, std::uintptr_t node)
		{
			for (int i = 0; node && i < 32; ++i) {
				if (node == root) return true;
				node = At<std::uintptr_t>(node, kParent);
			}
			return false;
		}

		// Still on the same car model, on a hull node that is still part of it. The anchor is only read after the model matches.
		bool Holds(const DrawnCar& car, std::uintptr_t root)
		{
			return root && root == car.root && InTree(root, car.anchor) && At<std::uintptr_t>(car.clone, kParent) == car.anchor;
		}

		// The seated real driver, for the engine to swap against the stand-in.
		handoff_coordinator::Part RealDriver(DrawnCar& car, bool hide)
		{
			const auto driver = CopyRef(hide ? car.seated : car.hiddenDriver);
			const auto root = driver ? Root3D(driver) : 0;
			return { root ? AsNode(root) : 0 };
		}

		void HideReal(DrawnCar& car, bool hide)
		{
			const auto part = RealDriver(car, hide);
			handoff_coordinator::Swap(0, &part, 1, hide, car.hidden);
			car.hiddenDriver = hide && part.node ? car.seated : 0;
		}

		void Detach(std::uint32_t vehicle, DrawnCar& car, const char* why)
		{
			if (!car.sw.copyUp) return;
			HideReal(car, false);  // the same step: the real driver shows and the copy goes
			const auto ref = CopyRef(vehicle);
			const auto root = ref ? Root3D(ref) : 0;
			if (Holds(car, root)) {
				At<std::uint64_t>(car.clone, kFlags) |= 1;  // hidden first: nothing of it stays drawn
				Redraw(car.clone);
				VFn<void (*)(std::uintptr_t, std::uintptr_t)>(car.anchor, kVDetachChild)(car.anchor, car.clone);
				Redraw(car.anchor);
				Redraw(root);
				logger::Write("OBS system=drivercopy event=removed vehicle=%08X still_attached=%d", vehicle, int(At<std::uintptr_t>(car.clone, kParent) != 0));
			}
			car.sw.copyUp = car.shown = false;
			logger::Write("OBS system=drivercopy event=copy_removed vehicle=%08X why=%s", vehicle, why);
		}

		void Attach(std::uint32_t vehicle, DrawnCar& car, std::uintptr_t ref, std::uintptr_t root, ULONGLONG now, int& budget)
		{
			if (now < car.retryAt || budget <= 0) return;
			if (!car.clone) {
				std::uintptr_t source = car.own;
				if (!source) {
					if (car.seated) return;  // a driver is there: wait for their own look, never another's
					for (const auto& t : g_templates) if (t.base == car.base) { source = t.clone; break; }
					if (!source && !g_templates.empty()) source = g_templates[vehicle % g_templates.size()].clone;
					if (!source) return;  // no real driver has been seen seated yet
				}
				int stripped = 0;
				car.clone = CloneTree(source, &stripped);
				if (!car.clone) { car.retryAt = now + 10000; logger::Write("OBS system=drivercopy event=clone_failed vehicle=%08X", vehicle); return; }
			}
			--budget;
			float seat[16]{};
			if (!SeatLocal(ref, root, car.seatKeyword, seat)) { car.retryAt = now + 10000; return; }
			float radius = 0;
			const auto anchor = HullNode(root, radius);
			const auto rootWorld = reinterpret_cast<const float*>(root + kWorldRotate);
			const auto anchorWorld = reinterpret_cast<const float*>(anchor + kWorldRotate);
			float seatWorld[16]{}, local[16]{};
			far_driver_proxy::Compose(rootWorld, seat, seatWorld);
			if (!far_driver_proxy::Relative(anchorWorld, seatWorld, local)) { car.retryAt = now + 10000; logger::Write("OBS system=drivercopy event=attach_failed vehicle=%08X reason=bad_hull_transform", vehicle); return; }
			std::memcpy(reinterpret_cast<void*>(car.clone + kLocal), local, sizeof(local));
			At<std::uint64_t>(car.clone, kFlags) &= ~1ull;
			VFn<void (*)(std::uintptr_t, std::uintptr_t, char)>(anchor, kVAttachChild)(anchor, car.clone, 0);
			if (At<std::uintptr_t>(car.clone, kParent) != anchor) { car.retryAt = now + 10000; logger::Write("OBS system=drivercopy event=attach_failed vehicle=%08X", vehicle); return; }
			alignas(16) std::uint8_t data[0x80] = {};
			VFn<void (*)(std::uintptr_t, void*)>(car.clone, kVUpdateDownward)(car.clone, data);
			Redraw(car.clone);
			car.root = root;
			car.anchor = anchor;
			std::memcpy(car.seatAt, seat, sizeof(car.seatAt));
			for (int i = 0; i < 3; ++i) car.anchorAt[i] = anchorWorld[12 + i] - rootWorld[12 + i];
			char name[96]{};
			ReadName(anchor, name, sizeof(name));
			logger::Write("OBS system=drivercopy event=anchor vehicle=%08X name=%s is_base=%d collision=%d mesh_radius=%.2f off_base=%.2f,%.2f,%.2f",
				vehicle, name, int(anchor == root), int(At<std::uintptr_t>(anchor, kCollision) != 0), radius, car.anchorAt[0], car.anchorAt[1], car.anchorAt[2]);
			car.sw.copyUp = true; car.shown = false;
			At<std::uint64_t>(car.clone, kFlags) |= 1; Redraw(car.clone);  // prepared hidden
			logger::Write("OBS system=drivercopy event=copy_prepared vehicle=%08X base=%08X own_look=%d", vehicle, car.base, int(car.own != 0));
		}

		void Report(std::uint32_t vehicle, DrawnCar& car, const char* step)
		{
			const auto ref = CopyRef(vehicle);
			const auto root = ref ? Root3D(ref) : 0;
			const bool up = car.sw.copyUp && Holds(car, root);
			float copyOff = -1, driverOff = -1, at[3]{};
			if (root) {
				const auto w = reinterpret_cast<const float*>(root + kWorldRotate);
				for (int i = 0; i < 3; ++i) at[i] = w[12 + i];
				if (up) {
					float seat[16]{};
					far_driver_proxy::Compose(w, car.seatAt, seat);
					const auto k = reinterpret_cast<const float*>(car.clone + kWorldRotate);
					copyOff = std::hypot(k[12] - seat[12], k[13] - seat[13], k[14] - seat[14]);
					const auto driver = car.seated ? CopyRef(car.seated) : 0;
					if (const auto body = driver ? Root3D(driver) : 0) {
						const auto d = reinterpret_cast<const float*>(body + kWorldRotate);
						driverOff = std::hypot(d[12] - seat[12], d[13] - seat[13], d[14] - seat[14]);
					}
				}
			}
			logger::Write("OBS system=drivercopy event=cycle_look vehicle=%08X step=%s rail=%d copy_up=%d real_hidden=%d seated=%08X car=%.2f,%.2f,%.2f copy_off_seat=%.2f driver_off_seat=%.2f",
				vehicle, step, int(vehicleflight::relocate::OnRail(vehicle)), int(up && car.shown), int(!car.hidden.empty()), car.seated, at[0], at[1], at[2], copyOff, driverOff);
		}

		// One swap, in one step: exactly one of the two shows.
		void Show(std::uint32_t vehicle, DrawnCar& car, bool copy)
		{
			if (copy == car.shown || (copy && !car.sw.copyUp)) { if (car.shown && car.seated) HideReal(car, true); return; }
			const auto part = RealDriver(car, copy);
			handoff_coordinator::Swap(car.clone, &part, 1, copy, car.hidden);  // one step, the engine's
			car.hiddenDriver = copy && part.node ? car.seated : 0;
			car.shown = copy;
			Redraw(car.anchor);
			logger::Write("OBS system=drivercopy event=switch vehicle=%08X to=%s", vehicle, copy ? "copy" : "real");
		}

		// The seated driver's model is there to be seen (being seated alone draws nothing).
		bool SeatedModel(const DrawnCar& car)
		{
			const auto driver = car.seated ? CopyRef(car.seated) : decltype(CopyRef(car.seated)){};
			return driver && Root3D(driver) != 0;
		}

		// The standing rule, checked against what is really there.
		void Watch(std::uint32_t vehicle, DrawnCar& car)
		{
			const bool copy = car.sw.copyUp && !(At<std::uint64_t>(car.clone, kFlags) & 1);
			const bool modelled = SeatedModel(car);
			const bool real = modelled && car.hidden.empty();
			const char* broken = near_far_handoff::Broken(false, true, real, copy, modelled);
			if (broken != car.broken) {
				car.broken = broken;
				logger::Write("OBS system=handoff event=%s vehicle=%08X rule=%s real=%d copy=%d", broken ? "broken" : "mended", vehicle, broken ? broken : "-", int(real), int(copy));
			}
		}


		void DrawTick(std::uintptr_t player)
		{
			const auto now = GetTickCount64();
			if (now - g_drawStep < 100) return;
			g_drawStep = now;
			std::vector<DrawAsk> keys;
			{
				std::lock_guard lk(g_drawLock);
				keys.swap(g_drawKeys);
				if (g_drawFresh) {
					g_drawFresh = false;
					for (auto& [id, car] : g_drawn) car.listed = false;
					for (const auto& f : g_drawList) {
						auto& car = g_drawn[f.vehicle];
						car.listed = true;
						car.seenAt = now;
						car.seatKeyword = f.seatKeyword;
						if (car.seated != f.seated) car.seatedSince = now;
						car.seated = f.seated;
						car.dead = f.dead;
						car.outside = f.outside;
					}
				}
			}
			static ULONGLONG synced = 0;
			if (now - synced >= 2000) { synced = now; ReadOldDead(); }
			for (const auto& ask : keys) Report(ask.vehicle, g_drawn[ask.vehicle], ask.step.c_str());
			int budget = 2, drawn = 0, real = 0;
			for (auto it = g_drawn.begin(); it != g_drawn.end();) {
				const auto vehicle = it->first;
				auto& car = it->second;
				if (!car.listed && now - car.seenAt > 600) {
					Detach(vehicle, car, "no_longer_traffic");
					{ std::lock_guard lk(g_drawLock); g_driverViews.erase(vehicle); g_wantCopy.erase(vehicle); }
					it = g_drawn.erase(it);
					continue;
				}
				++it;
				const auto ref = CopyRef(vehicle);
				const auto root = ref ? Root3D(ref) : 0;
				if (car.sw.copyUp && !Holds(car, root)) {
					HideReal(car, false);
					car.sw.copyUp = car.shown = false;
					logger::Write("OBS system=drivercopy event=lost vehicle=%08X reason=%s", vehicle, !root ? "vehicle_model_gone" : "vehicle_model_rebuilt");
				}
				if (!ref || !root || !AsNode(root)) continue;
				car.base = BaseId(ref);
				if (car.sw.copyUp) {  // evidence for the separation: did the hull node leave the model's base?
					const auto a = reinterpret_cast<const float*>(car.anchor + kWorldRotate), r = reinterpret_cast<const float*>(root + kWorldRotate);
					const float moved = std::hypot(a[12] - r[12] - car.anchorAt[0], a[13] - r[13] - car.anchorAt[1], a[14] - r[14] - car.anchorAt[2]);
					if (moved > 0.5f) {
						logger::Write("OBS system=drivercopy event=hull_left_base vehicle=%08X metres=%.2f", vehicle, moved);
						for (int i = 0; i < 3; ++i) car.anchorAt[i] = a[12 + i] - r[12 + i];
					}
				}
				if (car.dead && !NobodyDrawn(vehicle, car.base)) {
					MarkDead(vehicle, car.base);
					logger::Write("OBS system=drivercopy event=record_dead vehicle=%08X driver=%08X", vehicle, car.dead);
				}
				// 2026-12-26 (the user: a drawn driver filled the seat of a car just taken): a car you take stays empty. Same record as a dead driver.
				bool taken = vehicleflight::PlayerDriving(vehicle);
				taken = handoff_coordinator::TakeTaken(vehicle) || taken;
				if (taken && !NobodyDrawn(vehicle, car.base)) {
					MarkDead(vehicle, car.base);
					logger::Write("OBS system=drivercopy event=record_taken vehicle=%08X", vehicle);
				}
				const bool never = NobodyDrawn(vehicle, car.base);
				if (car.seated && now - car.seatedSince >= kTemplateSitMs && g_templates.size() < kMaxTemplates && budget > 0 &&
					std::none_of(g_templates.begin(), g_templates.end(), [&](const Template& t) { return t.base == car.base; })) {
					const auto driver = CopyRef(car.seated);
					const auto body = driver ? Root3D(driver) : 0;
					if (body && !car.shown) {
						int stripped = 0;
						--budget;
						const auto copy = CloneTree(body, &stripped);
						if (copy) g_templates.push_back({ copy, car.base });
						logger::Write("OBS system=drivercopy event=template vehicle=%08X base=%08X driver=%08X ok=%d templates=%zu", vehicle, car.base, car.seated, int(copy != 0), g_templates.size());
					}
				}
				if (car.seated && car.seated != car.ownDriver && !car.shown && now - car.seatedSince >= kTemplateSitMs && budget > 0) {
					const auto driver = CopyRef(car.seated);
					const auto body = driver ? Root3D(driver) : 0;
					if (body) {
						int stripped = 0;
						--budget;
						Detach(vehicle, car, "new_driver");  // any copy made before wears someone else's look
						car.own = CloneTree(body, &stripped);
						car.ownDriver = car.seated;
						car.clone = 0;
						logger::Write("OBS system=drivercopy event=own_look vehicle=%08X driver=%08X ok=%d", vehicle, car.seated, int(car.own != 0));
					}
				}
				bool wanted = false;
				{ std::lock_guard lk(g_drawLock); const auto w = g_wantCopy.find(vehicle); wanted = w != g_wantCopy.end() && w->second; }
				const bool realThere = car.seated != 0 || car.outside != 0;
				if (never) Detach(vehicle, car, "no_driver_for_car");
				else if (!car.sw.copyUp && std::size_t(drawn) < kMaxDrawn) Attach(vehicle, car, ref, root, now, budget);
				Show(vehicle, car, near_far_handoff::StandInShows(never, wanted, realThere));
				Watch(vehicle, car);
				{
					std::lock_guard lk(g_drawLock);
					const bool modelled = SeatedModel(car);
					g_driverViews[vehicle] = { car.sw.copyUp, car.shown, modelled && car.hidden.empty(), modelled, never };
				}
				drawn += int(car.sw.copyUp);
				real += int(car.seated != 0 && !car.shown);
			}
			if (now - g_drawSummary >= 5000) {
				g_drawSummary = now;
				const auto p = At<game::Vec3>(player, off::kRefPosition);
				double nearest = 1e9, farthest = 0;
				for (const auto& [id, car] : g_drawn) {
					if (!car.sw.copyUp) continue;
					const auto v = At<game::Vec3>(car.root, kWorldTranslate);
					const double d = std::hypot(p.x - v.x, p.y - v.y);
					nearest = (std::min)(nearest, d);
					farthest = (std::max)(farthest, d);
				}
				logger::Write("OBS system=drivercopy event=summary cars=%zu copies=%d real=%d templates=%zu dead=%zu nearest_copy_m=%.0f farthest_copy_m=%.0f",
					g_drawn.size(), drawn, real, g_templates.size(), vehicle_registry::With(vehicle_registry::DriverDied).size(), drawn ? nearest : 0.0, farthest);
			}
		}

		// A save load: the vehicle models are gone and ids can be reused. Templates are detached trees and stay good.
		void DrawReset()
		{
			// A car model can live through a load: take our copies off it and give the real drivers back before forgetting them.
			// A whole-drawn car's real pair shows again; the copy hung from the player, whose model the load replaced.
			int cleared = 0;
			for (auto& [id, car] : g_drawn) if (car.sw.copyUp) { Detach(id, car, "load"); ++cleared; }
			logger::Write("OBS system=drivercopy event=load_cleanup copies=%d", cleared);
			std::lock_guard lk(g_drawLock);
			g_drawn.clear(); g_wantCopy.clear(); g_driverViews.clear(); g_drawList.clear(); g_drawKeys.clear(); g_drawFresh = false; g_neverFile.clear();
		}
	}
#endif

	void DriverCars(std::vector<DriverCar> cars)
	{
#ifndef FVO_RELEASE
		std::lock_guard lk(g_drawLock);
		g_drawList.swap(cars);
		g_drawFresh = true;
#else
		(void)cars;
#endif
	}

	void DriverShow(std::uint32_t vehicleId, bool copy)
	{
#ifndef FVO_RELEASE
		std::lock_guard lk(g_drawLock);
		g_wantCopy[vehicleId] = copy;
#else
		(void)vehicleId; (void)copy;
#endif
	}

	bool DriverViewOf(std::uint32_t vehicleId, DriverView& out)
	{
#ifndef FVO_RELEASE
		std::lock_guard lk(g_drawLock);
		const auto it = g_driverViews.find(vehicleId);
		if (it == g_driverViews.end()) return false;
		out = it->second;
		return true;
#else
		(void)vehicleId; (void)out;
		return false;
#endif
	}

	void DriverCopyWhere(std::uint32_t vehicleId, const char* step)
	{
#ifndef FVO_RELEASE
		std::lock_guard lk(g_drawLock);
		g_drawKeys.push_back({ vehicleId, step });
#else
		(void)vehicleId; (void)step;
#endif
	}

	void OnPlayerUpdate(std::uintptr_t player)
	{
		Shared s;
		{
			std::lock_guard lk(g_lock);
			s = g_shared;
			g_shared.capture = false;
			g_shared.capturePilot = false;
			g_shared.reset = false;
		}
		if (s.reset) {
			// The player's 3D (and the body parts we hid) are gone with the load; keep nothing.
			g = Local{};
#ifndef FVO_RELEASE
			DrawReset();
#endif
		}
#ifndef FVO_RELEASE
		DrawTick(player);
#endif
#if defined(SP_FEATURE_VEHICLE) && !defined(FVO_RELEASE)
		UpdateFarProbe(player);
#endif
		const auto root = AsNode(Root3D(s.vehicleTarget ? s.vehicleTarget : player));
		if (s.capturePilot && root) {
			// The player as posed right now (seated): a frozen copy flown as the pilot.
			int stripped = 0;
			const auto copy = CloneTree(root, &stripped);
			if (copy) {
				g.pilot = copy;
				std::lock_guard lk(g_lock);
				g_shared.pilotReady = true;
			}
			logger::Write("Ship model: pilot snapshot %s (%d collision objects removed)", copy ? "taken" : "failed", stripped);
		}

		if (!s.want) {
			if (g.attachedTo) {
				if (g.attachedTo == root || (g.vehicle && Root3D(g.vehicle) == g.attachedTo)) {
					Detach();
				}
				else {
					At<std::uintptr_t>(g.clone, kParent) = 0;  // the old player 3D is gone
					g.hidden.clear();
					g.attachedTo = 0;
					g.vehicle = 0;
				}
			}
		}
		const ULONGLONG nowMs = GetTickCount64();
		// The vehicle-mode ship visual must be prepared while the landed exterior's module 3D is loaded.
		// Once the player enters the interior, Clone() correctly refuses to read unloaded exterior modules.
		// Limit attempts to one every five seconds and retain the first successful assembly across cell changes.
#if defined(SP_FEATURE_VEHICLE)
		const bool autoCapture = !g.clone && nowMs - g.lastAutoCapture >= 5000;
#else
		const bool autoCapture = false;  // ship flight removed: no background hull copies
#endif
		if (autoCapture) {
			g.lastAutoCapture = nowMs;
		}
		if ((s.want || s.capture || autoCapture) && (!g.clone || (!g.attachedTo && HomeShip(player) != g.ship))) {
			if (!Clone(player,
#if defined(SP_FEATURE_VEHICLE)
				true
#else
				s.vehicleTarget != 0
#endif
			)) {
				const ULONGLONG ms = GetTickCount64();
				if (!autoCapture && ms - g.lastMissLog > 5000) {
					g.lastMissLog = ms;
					logger::Write("Ship model: the home ship's 3D is not loaded here, nothing to copy yet");
				}
				if (s.want && !g.clone) {
					std::lock_guard lk(g_lock);
					g_shared.unavailable = true;
				}
			}
		}
		if (!s.want || !g.clone || !root) {
			return;
		}
		if (g.attachedTo != root || At<std::uintptr_t>(g.clone, kParent) != root) {
			if (g.attachedTo && g.attachedTo != root) {
				// A different vehicle may still be loaded. Restore it before moving the hull.
				if (g.vehicle && Root3D(g.vehicle) == g.attachedTo) {
					Detach();
				}
				else {
					At<std::uintptr_t>(g.clone, kParent) = 0;
				}
			}
			g.hidden.clear();
			Attach(root, s.vehicleTarget);
		}
		if (s.vehicleTarget) {
			PlaceOnVehicle();
		}
		else {
			const float playerYaw = At<game::Vec3>(player, off::kRefRotation).z;
			Place(s.pitch, s.roll, s.haveHeading ? s.heading - playerYaw : 0.0f);
		}
	}
}
