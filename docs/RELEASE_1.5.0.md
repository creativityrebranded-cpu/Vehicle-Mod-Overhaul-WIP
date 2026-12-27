# Flying Vehicle Overhaul 1.5.0 + Traffic Addon 1.0.0

## Changelog
- Unified ground and air AI driving under one controller with smooth near and far traffic handoff.
- Added Garage system with a vehicle picker, custom names, paint, and theft bounty rules.
- Added one-button follower vehicle control on Up: tap to get in, hold to get out, double tap on a vehicle to give it to them or take it back.
- Followers now bring their far vehicles out of sight without using your summon.
- Redesigned the F7 Traffic Manager layout with cleaner panels, route snapping, smoothing, and shared default routes.
- Reorganized Gameplay Options into grouped feature switches and key bindings with Garage and Follower toggles.
- Updated the FOMOD installer with Garage and Follower switches, bundled follower script, and in-game-only key rebinding.
- Retired route lights while keeping automatic cleanup for older saves.

## Fixes
- Parked and follower vehicles no longer take off to reach someone standing next to them.
- Fixed Garage panel mouse-wheel scrolling, Summon action, controller navigation, and null-base crash guard.
- Fixed far traffic stalling on 16 GB systems under low free RAM when commit memory is still available.
- Fixed follower stop state across game pauses and saved hover restore when a vehicle ID is renumbered on load.
- Fixed theft tracking and follower state reset across save loads.
