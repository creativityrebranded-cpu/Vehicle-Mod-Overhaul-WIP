#include "near_far_handoff.h"
#include <cstdio>
#include <cstring>
#include <string>
using namespace near_far_handoff;
static int bad = 0, all = 0;
static void Check(bool ok, const char* what) { ++all; if (!ok) { ++bad; std::printf("FAIL %s\n", what); } }
static bool Near(double a, double b) { return std::fabs(a - b) < 1e-6; }
int main() {
	Check(Near(ShareAt(0), 1) && Near(ShareAt(kNearM), 1) && Near(ShareAt(150), 0.5) && Near(ShareAt(kFarM), 0) && Near(ShareAt(900), 0), "the share by distance");
	Check(Near(ShareToward(1, 0, 0.25), 0.75) && Near(ShareToward(0, 1, 5), 1), "it never jumps faster than its rate");
	Check(Near(Slacked(-1, 150), 150) && Near(Slacked(150, 152), 150) && Near(Slacked(150, 155), 152.5) && TooNearForFar(137) && !TooNearForFar(139), "slack, and too near for virtual physics");
	{ // driving up to a car and away again at 20 m/s, 60 frames a second: one change each way, no flicker, no jump
		Engine e; Facts f; f.body = true; bool farNow = true; int changes = 0; double was = 0, jump = 0; std::uint64_t now = 100000; SimTier side = SimTier::Far;
		for (int i = 0; i < 2400; ++i, now += 17) {
			const double x = i < 1200 ? 400.0 - i * 0.33 : 4.0 + (i - 1200) * 0.33;
			f.metres = f.fromPlayer = std::fabs(x) + ((i & 1) ? 1.0 : -1.0); f.farNow = farNow;   // a metre of jitter
			const auto c = e.Decide(1, f, now); farNow = c.share < 1.0;
			if (i) jump = std::max(jump, std::fabs(c.share - was)); was = c.share;
			if (c.side != side) { ++changes; side = c.side; }
			if (i > 5) Check(e.Chosen(1) == c.side, "everyone is given the same answer");
		}
		std::printf("approach and leave: %d changes of side, largest change of share in a frame %.3f\n", changes, jump);
		Check(changes == 2 && side == SimTier::Far && jump < 0.06, "near once, far once, smoothly");
	}
	{ // the cases the driving code used to judge for itself
		Engine e; Facts f; f.metres = f.fromPlayer = 150; f.body = false; f.farNow = true; Check(e.Decide(1, f, 1000).share == 0.0, "no body out there: virtual physics at once");
		f = {}; f.metres = 50; f.fromPlayer = 50; f.body = false; f.farNow = false; Check(e.Decide(2, f, 1000).side == SimTier::Near, "near you it stays game physics' car");
		f = {}; f.metres = 20; f.fromPlayer = 1100; f.body = true; f.farNow = true; for (int i = 0; i < 60; ++i) e.Decide(3, f, 1000 + i * 17);
		Engine g; f.farNow = true; f.metres = 900; g.Decide(3, f, 1000); f.metres = 20; double s = 0; for (int i = 1; i < 60; ++i) s = g.Decide(3, f, 1000 + i * 17).share; Check(s == 0.0, "a camera near a car 1100 m from you does not hand it over");
		f = {}; f.metres = 500; f.nearOnly = true; Check(e.Decide(4, f, 1000).side == SimTier::Near, "a car you took is never far");
		f = {}; f.metres = 10; f.body = true; f.farNow = true; f.loadedAt = 1000; Check(e.Decide(5, f, 2000).share == 0.0, "held after a loading screen"); double r = 0; for (int i = 0; i < 400; ++i) r = e.Decide(5, f, 4000 + i * 17).share; Check(r == 1.0, "then handed over");
	}
	{ // continuity
		HandoffState t{ 9, 9, 5, 5, true, 0.6 }; Check(!Discontinuity(t), "the same car and driver, seated");
		auto x = t; x.baseNow = 8; Check(!std::strcmp(Discontinuity(x), "another_car"), "a reused id"); x = t; x.driverNow = 6; Check(!std::strcmp(Discontinuity(x), "another_driver"), "another person");
		x = t; x.seated = false; Check(!std::strcmp(Discontinuity(x), "driver_not_seated"), "not seated"); x = t; x.driverApart = 70.8; Check(!std::strcmp(Discontinuity(x), "driver_away_from_car"), "left behind");
		x = t; x.driverApart = NAN; Check(Discontinuity(x) != nullptr, "an unreadable driver is not taken for a good one"); x = { 0, 9, 0, 5, true, 1 }; Check(!Discontinuity(x), "nothing on record to contradict");
	}
	{ // a bad swap never shows: the stand-in stays until the check passes, and comes back if it fails afterwards
		Engine e; bool sound = false, shown = false; std::string did; auto& d = e.systems[int(Subsystem::Driver)];
		d.check = [&](std::uint32_t, SimTier to, std::uint32_t) { return to == SimTier::Far || sound ? Answer::Ready : Answer::NotYet; };
		d.change = [&](std::uint32_t, SimTier to, std::uint32_t) { did += to == SimTier::Far ? "F" : "N"; }; d.undo = [&](std::uint32_t, SimTier back, std::uint32_t) { did += back == SimTier::Far ? "f" : "n"; };
		d.verify = [&](std::uint32_t, SimTier to) { return to == SimTier::Far || shown; };
		e.See(1, 7, SimTier::Far, 0); e.Want(1, SimTier::Near, 5000); for (std::uint64_t n = 5000; n < 9000; n += 100) e.Tick(n, 8); Check(did.empty() && e.Find(1)->side == SimTier::Far, "nothing is swapped while the driver is not there");
		sound = true; e.Tick(9100, 8); Check(did == "Nf" && e.Find(1)->side == SimTier::Far, "a swap that did not take is undone");
		shown = true; e.Want(1, SimTier::Near, 20000); e.Tick(20000, 8); Check(did == "NfN" && e.Find(1)->side == SimTier::Near && !e.Find(1)->busy, "then it goes through");
	}
	std::printf("keel_handoff_test: %d checks, %d failed\n", all, bad);
	return bad != 0;
}
