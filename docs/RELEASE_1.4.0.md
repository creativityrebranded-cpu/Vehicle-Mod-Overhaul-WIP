# Flying Vehicle Overhaul 1.4.0 (with Traffic Addon 0.4.3)

## Highlights
- **Unified `VirtualWorld` + `VirtualPhysics` Architecture:** Far vehicles (ground rail, air/flight rail, and unloaded reference mode) now subscribe to one mirrored rigid-body physics model over `VirtualWorld`'s road floor with per-axis hysteresis, finite 3D momentum, planet gravity, critically-damped virtual suspension, and a seamless `140–160 m` Havok handoff.
- **Bulletproof Ground-Route Snapping:** `Drive`-only routes snap downward onto measured road surfaces (`Ray → Shape → Saved` priority with live `ClearAir` cache self-healing and overpass spike rejection) while `Mixed` and `Air` routes preserve their authored elevation. Clicking **Drive** in the route editor snaps immediately with full Ctrl+Z undo.
- **Unified Airborne Thruster Burn VFX:** Airborne rail and `140–160 m` blend-zone vehicles now keep vertical and forward booster flames active through `BoostDetour`, matching main hover visually across all flight modes.
- **Traffic & Driving Stability:**
  - Fixed loaded-area wall displacement (`body_apart=0` verified in-game).
  - Raised Full-LOD vehicle caps to `256` and removed the 3 s model-hide pop-in for grounded/railed cars.
  - Stopped ground cars from hopping into hover (`FleetPilotTick` checks `worldroad` and defaults ground routes to `Drive`).
  - Added stopped/`Mode::Auto` headway on `FleetRail`, sideways (`> 65°`) and curb-wedge handoff to `planenergy` for reverse / 3-point turns, tightened `singularWell` blow-up rejection, narrow-deck lateral queuing, and out-of-view rescue for cars knocked `> 4 m` below an elevated viaduct.
  - Eliminated `0.75 s` sliding-window `entry_blend` stutter and tightened `roadshapes` frame budgeting (`0.75 ms` / `2` meshes per frame).
- **Lite Edition & Simplified 3-Page FOMOD Installer:**
  - Added **Lite Edition (Player Flight Only)** as a Page 1 option inside the FOMOD installer and as a standalone `FlyingVehicleOverhaul-1.4.0-Lite.zip` download: player hover flight only, no ESM plugin, no NPC drivers, no city traffic, and no extra keybind swaps.
  - Streamlined the FOMOD installer from 6 pages down to **3 pages** (`Edition` → `Optional addons` → `City traffic routes`), removing the redundant Feature Setup and Route Beacons pages (gameplay switches are managed cleanly in-game under `Settings > Gameplay Options > Flying Vehicle Overhaul`).
- **Compatibility, Controller & UI Fixes:**
  - Chained `InstallSaveHook()` over existing plugin detours so other SFSE plugins never pause FVO traffic.
  - Added an **Xbox/XInput idle hover-rumble filter** that suppresses continuous low-level hover vibration while preserving strong weapon, impact, and crash haptics.
  - Fixed `'G'` key inside the Scanner so Starfield's native Local Map works again (auto-migrates unmodified `bindings.ini` entries; preserves custom rebinds).
  - Fixed Gameplay Options keybind capture freezes (`ESC` cancels immediately, already-held/phantom keys no longer lock the UI, `8 s` capture timeout).
  - Cleaned up menus: hid developer `ShipPreview` (`F10`) in player builds, hid unused `TakeWheel` from Controls, and reordered Gameplay Options switches (`Physical flight → Free roll → Flight assist → NPCs use vehicles → Everyday traffic`).
  - Removed persistent world-ref `RouteMarkers` from Gameplay Options and disabled spawning new persistent stop-light references in player release builds (automatic hide/cleanup retained for older saves).
  - Added a visible on-screen prompt when Auto Taxi is enabled without a custom map marker.
  - 100% backwards compatible with existing `1.3.x` saves, routes, Traffic profiles, and `FVO_Traffic` API 13.

## Verification Status
- **Live-tested in-game (diagnostic builds):** loaded-area wall pass (`body_apart=0`), downward route snapping & `worldroad` accuracy, and `VirtualWorld` + `VirtualPhysics` virtual-floor motion.
- **Offline-verified (not yet live-tested as a combined `FVO_RELEASE=ON` player build):** `virtualphysics_test`, `continuousrail_test`, `trafficground_test` (13/13), `wallpass_test`, `hook_call_test` (13/13), and `verify_release_bundle`.
