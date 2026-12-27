#include "vehicle_registry.h"
#include <cstdio>
#include <sstream>
using namespace vehicle_registry;
static int bad = 0, all = 0;
static void Check(bool ok, const char* what) { ++all; if (!ok) { ++bad; std::printf("FAIL %s\n", what); } }
static std::vector<std::string> Lines(const std::string& s) { std::vector<std::string> o; std::istringstream in(s); for (std::string l; std::getline(in, l);) o.push_back(l); return o; }
int main() {
	{ // a car the load renumbered is found again by model and place, and by your seat for the ride
		Table t; auto& c = t.At(0xFF103708); c.base = 0x0600903B; c.marks = Traffic; c.ride = "FF1081F6,0,0,2"; c.at[0] = -1259.76; c.at[1] = 1606.92; c.at[2] = -51.30; c.haveAt = true;
		Table u; u.Load(Lines(t.Save(1)), 2); Check(u.Find(0xFF103708)->haveAt && std::fabs(u.Find(0xFF103708)->at[1] - 1606.92) < 0.01, "the place is saved");
		Check(u.Match(0xFF103708, { { 0xFF103708, 0x0600903B, -1259.76, 1606.92, -51.30, true } }) == 0, "same number: nothing to do");
		Check(u.Match(0xFF103708, { { 0xFF01A485, 0x0600903B, -1259.76, 1606.92, -51.30, false } }) == 0xFF01A485, "found by model and place");
		Check(u.Match(0xFF103708, { { 0xFF01A485, 0x0600903B, -900, 1606.92, -51.30, true } }) == 0xFF01A485, "your ride: the one you sit in");
		Check(u.Match(0xFF103708, { { 0xFF01A485, 0x0500250F, -1259.76, 1606.92, -51.30, true } }) == 0, "never another model");
		Check(u.Match(0xFF103708, { { 0xFF01A485, 0x0600903B, -1250, 1606.92, -51.30, false } }) == 0, "not one standing elsewhere");
		u.Rename(0xFF103708, 0xFF01A485); std::string how; Check(u.Ridden(how) == 0xFF01A485 && !u.Find(0xFF103708), "everything moves to the new number");
	}
	{ // everything true about a car survives a save and a load, on one line
		Table t; auto& c = t.At(0xFF01D314); c.base = 0x0600903B; c.driver = 0xFF01D204; c.driverBase = 0x1591EA; c.marks = Took | Garage | Picked | Empty | Placed | DriverDied | Traffic;
		c.hurt.amount = 87.5f; c.name = "Night Heron; 2"; c.leftKind = 1; c.leftAt = 12.34567; c.place[0] = -451.25; c.place[1] = 1382; c.place[2] = -165.2; c.place[3] = 1.571; c.speed = 9.5; c.seenAt = 1000; c.spot = "lc_ring_road/0/-7";
		const auto text = t.Save(2000); Check(Lines(text).size() == 1, "one line per vehicle");
		Table u; u.Load(Lines(text), 5000); const auto* r = u.Find(0xFF01D314);
		Check(r && r->base == c.base && r->driver == c.driver && r->driverBase == c.driverBase && r->marks == c.marks, "type, driver and whose it is");
		Check(r && r->hurt.amount == 87.5f && r->hurt.quietSince == 5000 && !r->hurt.wrecked, "damage, healing from the moment of loading");
		Check(r && r->name == "Night Heron 2" && r->spot == c.spot && r->leftKind == 1 && std::fabs(r->leftAt - c.leftAt) < 1e-4, "name, spot and when it was left");
		Check(r && std::fabs(r->place[2] + 165.2) < 0.01 && std::fabs(r->speed - 9.5) < 0.01 && r->resume && r->loaded, "place and speed");
		Check(u.Save(6000) == text, "saving again changes nothing");
	}
	{ // the ten older formats
		Table t; t.Load(Lines("vehicle=0\ndmg=FF010001,40.0\ntook=FF010002\nown=0016A35C\ngarage=FF010003,0600903B,Copper Fox\ngaragepick=FF010003\nempty=FF010004,0600903B,0,3.50000\nplace=FF010004,1.00,2.00,3.00,0.500\nspeed=FF010005,12.50\nkeys=4\njob=FF010003,FF0A,2\n"), 1);
		Check(t.Find(0xFF010001)->hurt.amount == 40.0f && t.Has(0xFF010002, Took) && t.Has(0x16A35C, Own), "damage, taken, own");
		Check(t.Has(0xFF010003, Garage) && t.Has(0xFF010003, Took) && t.Find(0xFF010003)->name == "Copper Fox" && t.Picked_() == 0xFF010003, "garage car, its name and the pick");
		Check(t.Has(0xFF010004, Empty) && t.Has(0xFF010004, Placed) && t.Find(0xFF010004)->place[2] == 3.0 && t.Find(0xFF010004)->leftAt == 3.5, "left car and its place are one record");
		Check(t.Find(0xFF010005)->speed == 12.5 && t.cars.size() == 6, "speed, and nothing else taken for a car");
		Table u; u.Load(Lines(t.Save(2)), 3); Check(u.cars.size() == 6 && u.Has(0xFF010003, Picked), "saved again in the new form with nothing lost");
	}
	{ // traffic: one car per spot, and it comes back with the save
		Table t; t.SaveSpot("NewAtlantis", "pair_lc_ring_road/0/-7", 0xFF1, 0xFFA, 0x9, 1); t.SaveSpot("NewAtlantis", "pair_lc_ring_road/0/-8", 0xFF2, 0, 0x9, 0); t.SaveSpot("Akila", "spot1", 0xFF3, 0xFFC, 0x9, 2);
		Table u; u.Load(Lines(t.Save(1)), 2); const auto r = u.Spots("NewAtlantis");
		Check(r.size() == 2 && r[0].key == "pair_lc_ring_road/0/-7" && r[0].vehicle == 0xFF1 && r[0].driver == 0xFFA && r[0].bits == 1 && u.Spots("Akila").size() == 1, "spots by world");
		u.At(0xFF1).hurt.amount = 5; u.SaveSpot("NewAtlantis", "pair_lc_ring_road/0/-7", 0xFF9, 0xFFB, 0x9, 0);
		Check(u.Spots("NewAtlantis").size() == 2 && !u.Has(0xFF1, Traffic) && u.Find(0xFF1)->hurt.amount == 5, "a new car takes the spot; the old one keeps the rest of its record");
		u.SaveSpot("NewAtlantis", "pair_lc_ring_road/0/-7", 0, 0, 0, 0); Check(u.Spots("NewAtlantis").size() == 1, "an emptied spot");
		u.Set(0xFF2, Took); u.SaveSpot("NewAtlantis", "x", 0xFF2, 0, 0x77, 0); Check(!u.Has(0xFF2, Took) && u.Find(0xFF2)->base == 0x77, "a reused id starts a new record"); }
	{ // marks, one pick, a remade car, and what is not worth saving
		Table t; Check(t.Set(5, Took) && !t.Set(5, Took) && t.Unset(5, Took) && !t.Unset(5, Took) && !t.Set(0, Took), "a mark says whether it changed");
		Check(t.Save(1).empty(), "a car with nothing true about it is not saved");
		t.Pick(5); t.Pick(6); Check(t.With(Picked).size() == 1 && t.Picked_() == 6, "one pick");
		t.At(6).hurt.amount = 10; t.Rename(6, 9); Check(!t.Find(6) && t.Find(9)->id == 9 && t.Find(9)->hurt.amount == 10 && t.Has(9, Picked), "a car made again keeps all of it");
		t.At(9).speed = 8; t.At(9).seenAt = 100; Check(t.Save(10000).find("speed") == std::string::npos, "an old speed is not saved");
		Car c; Check(!Parse("carx=1", c) && !Parse("car=;base=1", c) && Parse("car=1;place=nan,0,0,0;marks=20", c), "damaged lines"); }
	{ // what is true while the game runs: kept through a reused id and a cleared record, gone after a load, never saved
		Table t; auto& a = t.At(0xFF000010); a.base = 1; a.live.made = true; a.marks = Took; t.Made(0xFF000011, 0xFF000010); t.SaveSpot("w", "k", 0xFF000010, 0xFF000011, 2, 0);
		Check(t.Find(0xFF000010)->live.made && !t.Has(0xFF000010, Took), "a reused id loses the old car's marks and stays a traffic car");
		Check(t.DriverFor(0xFF000010) == 0xFF000011 && !t.DriverFor(0xFF000099), "the driver made for a car");
		t.Erase(0xFF000010); Check(t.Find(0xFF000010) && t.Find(0xFF000010)->live.made && !t.Find(0xFF000010)->marks, "clearing the record keeps what traffic made");
		Check(t.Save(0).empty(), "nothing of this is saved"); Check(t.Link(5, 7) && !t.Link(5, 8) && t.people[5].seatedIn == 8, "seen seated: first once"); t.Unlink(5); Check(!t.people.count(5), "and gone");
		t.Link(0xFF000011, 9); t.Unlink(0xFF000011); Check(t.DriverFor(0xFF000010) == 0xFF000011, "a driver we made stays ours when it leaves the seat");
		t.ClearLive(); Check(t.people.empty() && !t.Find(0xFF000010)->live.made, "a load clears it"); t.Erase(0xFF000010); Check(!t.Find(0xFF000010), "then the record goes");
	}
	{ // a follower's order and your ride belong to the car
		Table t; t.Load({ "job=FF000001,0001A2B3,4", "ride=FF000002,FF000003,1,2,3" }, 1); std::string how;
		Check(t.Orders().size() == 1 && t.Orders()[0].npc == 0x1A2B3 && t.Orders()[0].order == 4 && t.Ridden(how) == 0xFF000002 && how == "FF000003,1,2,3", "read from an older save");
		Table u; u.Load(Lines(t.Save(1)), 2); how.clear(); Check(u.Orders().size() == 1 && u.Orders()[0].vehicle == 0xFF000001 && u.Ridden(how) == 0xFF000002 && how == "FF000003,1,2,3", "and kept in the new form");
		u.Orders({}); u.Ride(0, ""); Check(u.Save(3).empty(), "an order that ended and a ride that ended leave nothing behind");
	}
	std::printf("keel_record_test: %d checks, %d failed\n", all, bad);
	return bad != 0;
}
