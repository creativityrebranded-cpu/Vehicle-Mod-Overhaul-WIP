// Lays out every mod HUD element with hudslots.h in each context that can show together, and fails on any overlap, first
// mod against mod, then mod against the game's HUD. Word widths are estimates (10 px a letter at scale 1, a little wide);
// the game's places are read from its HUD movie and from 2026-12-26 screenshots. Not covered: the Traffic Manager, the map,
// the game's notifications and subtitles, the enemy vehicle bar, and offsets the player sets in the HUD editor.
#include "../src/hudslots.h"
#include <cmath>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

namespace
{
	struct Rect { double x0, y0, x1, y1; };
	struct El { std::string name; Rect r; bool meters; bool mod; };

	constexpr double kTilt = 3.1 * 3.14159265358979 / 180.0;
	double g_ox, g_oy;  // the meters' origin on the stage
	void ToStage(double x, double y, double& sx, double& sy) { sx = g_ox + x * std::cos(kTilt) - y * std::sin(kTilt); sy = g_oy + x * std::sin(kTilt) + y * std::cos(kTilt); }
	void ToMeters(double sx, double sy, double& x, double& y) { const double dx = sx - g_ox, dy = sy - g_oy; x = dx * std::cos(kTilt) + dy * std::sin(kTilt); y = -dx * std::sin(kTilt) + dy * std::cos(kTilt); }
	Rect StageBox(const Rect& r)
	{
		Rect o{ 1e9, 1e9, -1e9, -1e9 };
		for (int i = 0; i < 4; ++i) {
			double x, y;
			ToStage(i & 1 ? r.x1 : r.x0, i & 2 ? r.y1 : r.y0, x, y);
			o = { std::min(o.x0, x), std::min(o.y0, y), std::max(o.x1, x), std::max(o.y1, y) };
		}
		return o;
	}
	bool Overlap(const El& a, const El& b)
	{
		const Rect p = a.meters == b.meters || !a.meters ? a.r : StageBox(a.r), q = a.meters == b.meters || !b.meters ? b.r : StageBox(b.r);
		return p.x0 < q.x1 - 0.5 && q.x0 < p.x1 - 0.5 && p.y0 < q.y1 - 0.5 && q.y0 < p.y1 - 0.5;
	}

	struct Item { const char* key; const char* word; };
	// A key row ending at `right`, centred on y, at scale s.
	Rect Row(std::initializer_list<Item> items, double right, double y, double s)
	{
		double total = 0;
		for (const Item& i : items) {
			const int k = int(std::string(i.key).size()), w = int(std::string(i.word).size());
			const double cap = k ? std::max(18.2, 9.0 * k + 10.0) : 0.0;
			total += cap + (k && w ? 6.0 : 0.0) + 10.0 * w + 22.0;
		}
		return { right - (total - 22.0) * s, y - 9.5 * s, right, y + 9.5 * s };
	}

	enum class State { Foot, NearOccupied, Driving, Flying, Passenger, Wrecked };
	struct Context { State state; bool scanner, followers, garage, plan, editor, vtol; double hsize, sw, sh; };

	std::string Describe(const Context& c)
	{
		const char* names[] = { "foot", "beside an occupied car", "driving", "flying", "passenger", "wrecked" };
		char b[200];
		std::snprintf(b, sizeof b, "%s%s%s%s%s%s%s, HUD size %.2f, %dx%d", names[int(c.state)], c.scanner ? ", scanner" : "", c.followers ? ", 4 followers" : "",
			c.garage ? ", garage" : "", c.plan ? ", plan line" : "", c.editor ? ", HUD editor" : "", c.vtol ? ", VTOL" : "", c.hsize, int(c.sw), int(c.sh));
		return b;
	}

	std::vector<El> Layout(const Context& c)
	{
		using namespace hudslots;
		g_ox = c.sw - 100.0; g_oy = c.sh - 57.0;
		std::vector<El> e;
		const auto mod = [&](const char* n, Rect r, bool meters) { e.push_back({ n, r, meters, true }); };
		const auto native = [&](const char* n, Rect r, bool meters) { e.push_back({ n, r, meters, false }); };
		const bool aboard = c.state == State::Driving || c.state == State::Flying || c.state == State::Passenger || c.state == State::Wrecked;
		const double bx = -303.75, by = -81.5, lineY = -93.2, right = -3.75, hs = c.hsize, s = kRowScale * hs;

		native("game HEALTH word", { -306, -101, -240, -85 }, true);
		native("game health bar", { bx, by, -4, by + 12 }, true);
		native("game BOOST word", { -306, kBoostTopAuthored, -250, -139 }, true);
		native("game boost bar", { -304, -134.5, -4, -122 }, true);
		native("game numbers and vehicle icon", { -300, -62, -4, -2 }, true);
		if (aboard) native("game exit button", { -382, -55, -346, -10 }, true);

		const double rowY = RowY(lineY, kBoostTopAuthored, hs);
		switch (c.state) {
		case State::Foot: case State::NearOccupied: mod("key row", Row({ { "N", "Summoning 1240 m" }, { "U", "Follow 38 m" } }, right, rowY, s), true); break;
		case State::Driving: case State::Flying: mod("key row", Row({ { "V", "Hover" }, { "LALT", "Gear 3" }, { "T", "Auto 1240 m" } }, right, rowY, s), true); break;
		case State::Passenger: mod("key row", Row({ { "G", "Give back control" }, { "E", "Exit" } }, right, rowY, s), true); break;
		case State::Wrecked: mod("key row", Row({ { "", "Wrecked" }, { "E", "Exit" } }, right, rowY, s), true); break;
		}
		if (c.state == State::Flying && !c.scanner) {
			mod("Lift", Row({ { "SPACE", "Lift" } }, bx - 86.0, LiftY(by, hs), s), true);
			mod("Descend", Row({ { "C", "Descend" } }, bx - 86.0, DescendY(by, hs), s), true);
		}
		mod("Vehicle NN", Row({ { "", "Vehicle 100" } }, right, lineY, VehicleWordScale(hs)), true);
		const bool plan = c.plan && aboard;
		if (plan) mod("plan line", Row({ { "", "plan: wheels ok 24 of 24, corner 18 m" } }, right, PlanY(rowY, hs), s * 0.8), true);
		double tx, top;
		ToStage(right, BlockTop(rowY, hs, plan), tx, top);

		if (c.followers && !c.garage) {  // the garage panel takes their place
			const double x = PartyX(c.sw), y = PartyY(c.sh, top, c.scanner);
			mod("follower bars", { x, y - 3, x + 220 * kUiScale, y + (kPartyRow * kPartyMax + kPartyKeys) * kUiScale }, false);
		}
		if (c.garage) {
			const double x = GarageX(c.sw), y = GarageY(c.sh);
			mod("garage panel", { x - 10, y - 18 * kUiScale, x + 390 * kUiScale, y + (40 + 30 * kGarageRows + 12) * kUiScale }, false);
		}
		if (c.scanner) {
			double ax, ay;
			ToMeters(c.sw - 86.0, ActionRowY(c.sh, top), ax, ay);
			mod("scanner actions", Row({ { "T", "Go" }, { "HOLD T", "Guard" }, { "H", "Focus" }, { "2x N", "Garage" } }, ax, ay, kRowScale * 0.85), true);
			const double aim = kRowScale * 0.89;
			mod("target distance", Row({ { "", "Target 1240 m" } }, c.sw / 2 + 65 * aim, c.sh / 2 + 48, aim), false);
			mod("route line", Row({ { "", "New Atlantis Spaceport 1240 m" } }, c.sw - 86, RouteY(c.sh), kRowScale), false);
			mod("escort line", Row({ { "", "Escorts 4 830 m" } }, c.sw - 86, RouteY(c.sh) + 30 * kRowScale, kRowScale), false);
			native("game quest text", { 48, 90, 503, 178 }, false);
			native("game survey panel", { 156, c.sh - 570, 560, c.sh - 370 }, false);
			native("game planet dial", { 80, c.sh - 290, 315, c.sh - 40 }, false);
			native("game scan circle", { c.sw / 2 - 348, c.sh / 2 - 356, c.sw / 2 + 348, c.sh / 2 + 340 }, false);
			native("game scanner action bar", { c.sw / 2 - 385, c.sh - 105, c.sw / 2 + 385, c.sh - 53 }, false);
		}
		else {
			native("game compass and watch", { 60, c.sh - 220, 330, c.sh - 40 }, false);
			if (c.state == State::NearOccupied) {
				native("game vehicle name", { 1290, 255, 1591, 297 }, false);
				mod("Join / Steal", { 1591 - 190, 308, 1591, 362 }, false);
			}
			if (c.vtol && (c.state == State::Flying)) {
				mod("VTOL instrument", { c.sw / 2 + 3 - 135, c.sh / 2 + 415 - 8, c.sw / 2 + 3 + 135, c.sh / 2 + 415 + 8 }, false);
				mod("VTOL numbers", { c.sw / 2 + 3 - 90, c.sh / 2 + 337 - 9, c.sw / 2 + 3 + 90, c.sh / 2 + 337 + 9 }, false);
			}
		}
		if (c.editor) {
			mod("editor caption", { 36, kCaptionY, 36 + 420, kCaptionY + 22 }, false);
			mod("editor help", { 36, kCaptionHelpY, 36 + 560, kCaptionHelpY + 18 }, false);
		}
		return e;
	}
}

int main()
{
	std::set<std::string> seen;
	int contexts = 0, failures = 0;
	const double sizes[][2] = { { 1920, 1080 }, { 1920, 1200 }, { 2560, 1080 }, { 3440, 1440 } };
	for (const auto& size : sizes) for (double hsize : { 0.5, 1.0, 1.5 }) for (int st = 0; st < 6; ++st) for (int bits = 0; bits < 64; ++bits) {
		const Context c{ State(st), (bits & 1) != 0, (bits & 2) != 0, (bits & 4) != 0, (bits & 8) != 0, (bits & 16) != 0, (bits & 32) != 0, hsize, size[0], size[1] };
		if (c.garage && c.state != State::Foot && c.state != State::NearOccupied) continue;  // the garage opens on foot only
		const auto e = Layout(c);
		++contexts;
		for (std::size_t i = 0; i < e.size(); ++i) for (std::size_t j = i + 1; j < e.size(); ++j) {
			if ((!e[i].mod && !e[j].mod) || !Overlap(e[i], e[j])) continue;
			// Meant to lie there: the aim label inside the scan circle.
			const std::string pair = e[i].name + " x " + e[j].name;
			if (pair == "target distance x game scan circle") continue;
			++failures;
			if (seen.insert(pair).second) std::printf("OVERLAP %s  [%s]\n", pair.c_str(), Describe(c).c_str());
		}
	}
	std::printf("hudslots: %d contexts, %d overlap(s), %d pair(s)\n", contexts, failures, int(seen.size()));
	return failures ? 1 : 0;
}
