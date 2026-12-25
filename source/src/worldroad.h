#pragma once
// World's one road surface (2026-12-24, user design). One question, one answer: height, tilt, where it came from. Every reader (the
// rail floor, the plan's floor trim, the far path through FVO_RoadFloorV1) asks here. Sources in order:
//   Ray    measured this session by the route survey (solid ground near the player)
//   Shape  the road piece's own shape file placed where it stands (roadshapes.cpp): any distance, visited or not, no collision or
//          rays needed; immutable static mesh geometry (never polluted by transient objects)
//   Saved  measured earlier: kept per world in the FVO data folder (RoadSurface_<world>.txt); fallback for unbaked terrain/dirt
//          roads, static-layer only, self-healing when a live ray passes through empty air
//   None   nothing known: readers keep their own fallback (the route line); unknown never closes a road
namespace worldroad {
enum class Source : int { None, Ray, Saved, Shape };
struct Road { double z = 0; float n[3] = { 0, 0, 1 }; Source source = Source::None; };
const char* Name(Source s);
bool At(double x, double y, double zRef, double window, Road& out);   // any thread
void Record(double x, double y, double z, double nz);                 // an up-facing static ray hit (any thread)
void ClearAir(double x, double y, double lowZ, double highZ);         // evict stale Saved levels a live ray passed through (any thread)
void Tick(bool loading);                                              // main thread: load and save the file
}
