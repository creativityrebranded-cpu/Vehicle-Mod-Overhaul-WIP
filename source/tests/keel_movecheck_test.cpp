#include "motion_health_check.h"
#include <cstdio>
#include <functional>
#include <vector>
using namespace motion_health_check;
static int bad = 0, all = 0;
static void Test(bool ok, const char* what) { ++all; if (!ok) { ++bad; std::printf("FAIL %s\n", what); } }
// Ten seconds of a car at 60 updates a second; `change` sets each sample. Returns every event told.
static std::vector<Event> Run(Check& c, const std::function<void(Sample&, double)>& change, double seconds = 10, std::uint64_t from = 1000000) {
	std::vector<Event> told;
	for (double t = 0; t < seconds; t += 1.0 / 60) {
		Sample s; s.ms = from + std::uint64_t(t * 1000); s.asked = 10; s.why = "track"; s.body = true; s.sentAt = s.stepAt = s.ms; s.sent = 1; change(s, t);
		const auto e = c.Look(7, s); if (e.tell) told.push_back(e);
	}
	return told;
}
static std::string Cause(const std::function<void(Sample&, double)>& change) { Check c; const auto e = Run(c, change); return e.size() == 1 && !e[0].ended && e[0].state == State::Stuck ? e[0].cause : "?" + std::to_string(e.size()); }
int main() {
	{ Check c; Test(Run(c, [](Sample& s, double t) { s.x = t * 10; }).empty() && c.Take(1010000).seconds.empty(), "a moving car says nothing"); }
	{ Check c; Test(Run(c, [](Sample& s, double t) { s.x = t * 0.3; s.asked = 0.6; }).empty(), "a crawl is moving"); }
	{ Check c; Test(Run(c, [](Sample& s, double t) { s.x = t < 2 ? 0 : (t - 2) * 5; }).empty(), "pulling away from rest is not stuck"); }
	Test(Cause([](Sample&, double) {}) == "pushed_but_does_not_move", "pushed and standing");
	Test(Cause([](Sample& s, double) { s.sentAt = 0; }) == "no_command_reached_it" && Cause([](Sample& s, double) { s.sentAt = 1000000 > s.ms - 700 ? s.ms - 700 : 1000000; }) == "no_command_reached_it", "nothing sent, or long ago");
	Test(Cause([](Sample& s, double) { s.sent = 0; }) == "command_sent_without_a_push", "sent, but no push in it");
	Test(Cause([](Sample& s, double) { s.sent = -4; s.asked = -2; }) == "pushed_but_does_not_move", "backing up counts the same");
	Test(Cause([](Sample& s, double) { s.stepAt = 1; }) == "body_not_simulated", "the body is asleep");
	Test(Cause([](Sample& s, double) { s.body = false; s.sentAt = 0; }) == "no_physics_body", "no body comes before no command");
	Test(Cause([](Sample& s, double) { s.farSide = true; s.body = false; }) == "far_mover_does_not_move_it", "a far car needs no body");
	Test(Cause([](Sample& s, double) { s.placement = true; s.sent = 0; }) == "waiting_to_be_placed", "held for placement");
	Test(Cause([](Sample& s, double) { s.tipped = true; }) == "tipped_over", "tipped");
	Test(Cause([](Sample& s, double t) { s.contact = int(t * 60) % 30 == 0; }) == "pushing_against_something", "a touch every half second is one cause, no flicker");
	{ Check c; const auto e = Run(c, [](Sample& s, double) { s.asked = 0; s.hold = "route hold: stop line"; });
	  Test(e.size() == 1 && e[0].state == State::Stopped && e[0].cause == "route hold: stop line", "told to stop: the order's reason"); }
	{ Check c; const auto e = Run(c, [](Sample& s, double) { s.asked = 0; s.why = nullptr; }); Test(e.size() == 1 && e[0].cause == "no_reason_given", "a stop nobody explains is named as that"); }
	{ Check c; Test(Run(c, [](Sample& s, double) { s.asked = 0; s.arrived = true; }).empty(), "arrived is not a stop"); }
	{ Check c; Test(Run(c, [](Sample& s, double) { s.playing = false; }).empty() && c.Take(1010000).watched == 0, "a menu counts nothing");
	  Test(Run(c, [](Sample& s, double t) { s.playing = t > 1; }, 3.5, 1020000).empty(), "and the clock starts after it"); }
	{ Check c; const auto e = Run(c, [](Sample& s, double t) { s.x = t < 6 ? 0 : (t - 6) * 5; });
	  Test(e.size() == 2 && e[1].ended && e[1].cause == "pushed_but_does_not_move" && std::fabs(e[1].seconds - 3.1) < 0.2, "it says when it is over and how long it was");
	  const auto t = c.Take(1010000); Test(std::fabs(t.watched - 10) < 0.1 && t.seconds.size() == 1 && std::fabs(t.seconds.begin()->second - 3.1) < 0.2 && c.Take(1010000).watched == 0, "the summary's seconds, once"); }
	{ Check c; const auto e = Run(c, [](Sample& s, double t) { if (t > 5) s.stepAt = 1; }); Test(e.size() == 2 && !e[1].ended && e[1].cause == "body_not_simulated", "a new cause is told"); }
	{ Check c; Sample s; s.ms = 5000; c.Look(1, s); s.ms = 20000; c.Look(2, s); c.Take(20000); Test(c.cars.size() == 1 && c.cars.count(2), "a car that left is forgotten"); }
	std::printf("keel_movecheck_test: %d checks, %d failed\n", all, bad);
	return bad != 0;
}
