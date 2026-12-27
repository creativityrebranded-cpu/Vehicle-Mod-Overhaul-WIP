#pragma once
// Where each of the mod's HUD elements goes (2026-12-26): one reserved slot each, used by hoverui.cpp and checked for
// overlaps by tests/hudslots_test.cpp. "Meters" places are in the game's RightMeters_mc (bottom right, tilted); "stage"
// places are screen pixels on the 1920 x 1080 design stage.
#include <algorithm>

namespace hudslots
{
	// One factor for the mod's HUD: key caps, words, bars, icons and the space between them.
	inline constexpr double kBaseScale = 0.75, kUiScale = 1.25, kRowScale = kBaseScale * kUiScale;
	inline constexpr int kPartyMax = 4, kGarageRows = 6;

	// ---- meters ----
	inline constexpr double kBoostTopAuthored = -155.0;  // the game's BOOST label
	// The key row (Summon / Follow, Hover / Gear / Cruise ...): above the BOOST label, higher as the HUD size setting grows.
	inline double RowY(double lineY, double boostTop, double hsize) { return std::min(lineY - 30.0, boostTop - 16.0 - 10.0 * std::max(0.0, hsize - 1.0)); }
	inline double PlanY(double rowY, double hsize) { return rowY - 30.0 - 12.0 * hsize; }  // test builds' plan line
	// Lift over Descend, left of the game's exit button, kept off the bottom edge.
	inline double DescendY(double barTop, double hsize) { return std::min(barTop + 33.0 + 29.0 * kUiScale * hsize, -12.0 * hsize); }
	inline double LiftY(double barTop, double hsize) { return DescendY(barTop, hsize) - 29.0 * kUiScale * std::max(hsize, 0.8); }
	// The "Vehicle NN" words share the HEALTH line: they stop growing before they would touch the bar.
	inline double VehicleWordScale(double hsize) { return kRowScale * 0.89 * std::min(hsize, 1.1); }
	// The highest point of the block above the meters; the scanner's action row stays over it.
	inline double BlockTop(double rowY, double hsize, bool planLine) { return planLine ? PlanY(rowY, hsize) - 10.0 * hsize : rowY - 10.0 * kUiScale * hsize; }

	// ---- stage ----
	inline double ActionRowY(double sh, double blockTopStage) { return std::min(sh - 230.0, blockTopStage - 20.0); }
	// Followers: on the right, stacked upward above the meter block (and the scanner's action row); the first one lowest, with
	// the follower key's labels under it.
	inline constexpr double kPartyRow = 47.0, kPartyKeys = 24.0;
	inline double PartyX(double sw) { return sw - 86.0 - 220.0 * kUiScale; }
	inline double PartyBottom(double sh, double blockTopStage, bool scanner) { return scanner ? ActionRowY(sh, blockTopStage) - 34.0 : blockTopStage - 30.0; }
	inline double PartyY(double sh, double blockTopStage, bool scanner) { return PartyBottom(sh, blockTopStage, scanner) - (kPartyRow * kPartyMax + kPartyKeys) * kUiScale; }
	inline double GarageX(double sw) { return sw - 86.0 - 390.0 * kUiScale; }
	inline double GarageY(double sh) { return sh - 640.0; }
	inline double RouteY(double sh) { return sh * 300.0 / 1080.0; }
	inline constexpr double kCaptionY = 196.0, kCaptionHelpY = 230.0;  // the HUD editor's caption, under the quest text
}
