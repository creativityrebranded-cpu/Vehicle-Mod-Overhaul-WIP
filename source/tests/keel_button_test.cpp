// The follower button's cases (followerbutton.h).
#include "follower_button_logic.h"
#include "follower_vehicle_owners.h"
#include <cstdio>
using Act = follower_button_logic::FollowerAction;
using Seen = follower_button_logic::FollowerContext;
static int bad = 0, done = 0;
static void Check(const Seen& s, Act want, const char* what) { ++done; if (follower_button_logic::Enter(s) != want) { ++bad; std::printf("FAIL tap: %s\n", what); } }
static void Hold(const Seen& s, Act want, const char* what) { ++done; if (follower_button_logic::Leave(s) != want) { ++bad; std::printf("FAIL hold: %s\n", what); } }
int main()
{
    Seen a; a.lastUsable = true; a.lastAway = 10; a.canSummon = true; a.nearFree = true;
    { Seen s = a; s.walking = true; Hold(s, Act::CallOff, "walking: called off"); Check(s, Act::Nothing, "walking: a tap changes nothing"); }
    { Seen s = a; s.waiting = true; Hold(s, Act::CallOff, "waiting for their car: called off"); }
    { Seen s = a; s.walking = s.lookFree = true; Check(s, Act::Switch, "walking, another looked at: switch"); }
    { Seen s = a; s.inCar = true; Hold(s, Act::GetOut, "seated: out"); Check(s, Act::Nothing, "seated: a tap never gets them out"); }
    { Seen s = a; s.inCar = s.lookFree = true; Check(s, Act::Switch, "seated, another looked at: switch"); }
    { Seen s = a; s.inCar = s.lookBad = true; Check(s, Act::Refuse, "seated, a taken one looked at: stay"); }
    Hold(a, Act::Nothing, "on foot: a hold does nothing");
    { Seen s = a; s.lookFree = s.spare = true; Check(s, Act::GetInLooked, "looked-at vehicle first"); }
    { Seen s = a; s.lookBad = true; Check(s, Act::Refuse, "looked-at vehicle taken: told"); }
    { Seen s = a; s.spare = true; s.spareAway = 20; Check(s, Act::GetInSpare, "spare near: get in"); }
    { Seen s = a; s.spare = true; s.spareAway = 300; Check(s, Act::SummonSpare, "spare far: summoned"); }
    { Seen s = a; s.spare = true; s.spareAway = 300; s.canSummon = false; Check(s, Act::GetInNear, "spare cannot come: nearest"); }
    Check(a, Act::GetInNear, "no spare: a free one nearby");
    { Seen s = a; s.nearFree = false; Check(s, Act::GetInLast, "nothing nearby: yours"); }
    { Seen s = a; s.nearFree = false; s.lastAway = 90; Check(s, Act::Summon, "yours far: summoned"); }
    { Seen s = a; s.nearFree = s.lastUsable = false; Check(s, Act::NoCar, "no vehicle: told"); }
    const auto ground = [](bool want, bool got, const char* what) { ++done; if (want != got) { ++bad; std::printf("FAIL %s\n", what); } };
    ground(true, follower_button_logic::GroundOnly(true, false, true, 0.1, 0.0), "standing car, you beside it: ground");
    ground(false, follower_button_logic::GroundOnly(true, false, true, 20, 0.0), "car already in the air: not forced");
    ground(false, follower_button_logic::GroundOnly(true, false, true, 0.1, 18), "you are in the air: may fly");
    ground(false, follower_button_logic::GroundOnly(true, true, true, 0.1, 0.0), "fighting: may fly");
    ground(false, follower_button_logic::GroundOnly(false, false, true, 0.1, 0.0), "not a follower's car: unchanged");
    { Seen s = a; s.own = s.spare = true; s.ownAway = 20; Check(s, Act::GetInOwn, "their own near: theirs before a spare"); }
    { Seen s = a; s.own = true; s.ownAway = 300; Check(s, Act::FetchOwn, "their own far: brought to them"); }
    { Seen s = a; s.own = true; s.ownAway = 300; s.canSummon = false; Check(s, Act::GetInNear, "their own cannot come: a free one"); }
    { Seen s = a; s.own = s.lookFree = true; Check(s, Act::GetInLooked, "the one you look at, over their own"); }
    follower_vehicle_owners::Owners o;
    o.Give(10, 1); o.Give(11, 1); o.Give(10, 2);
    ground(true, o.Of(10) == 2 && o.Of(11) == 1 && o.Cars(1).size() == 1, "a vehicle has one owner; giving it moves it");
    follower_vehicle_owners::Owners back; back.Load({ "0000000A 00000002", "0000000B 00000001", "bad line" });
    ground(true, back.Of(10) == 2 && back.Of(11) == 1 && back.list.size() == 2, "saved list reads back");
    ground(true, o.Save() == "0000000B 00000001\n0000000A 00000002\n", "saved form");
    o.Rename(10, 20); o.Drop(11); ground(true, o.Of(20) == 2 && !o.Of(10) && !o.Of(11), "renumbered kept, destroyed dropped");
    std::printf("%d checks, %d failed\n", done, bad);
    return bad ? 1 : 0;
}
