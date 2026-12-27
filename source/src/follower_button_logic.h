#pragma once
// The follower key (2026-12-27, the user's cases; notes/FOLLOWER_SCOPE_20261227.md): tap = get in, hold = get out, double tap = give
// the vehicle you look at (or take it back). Each follower answers from their own state; first case that fits wins.
// Pure: tests/keel_button_test.cpp. npcvehicles.cpp does what it answers.
namespace follower_button_logic
{
    inline constexpr double kNear = 40.0;  // m: a car this close is walked to; your last car farther away is summoned to them

    enum class FollowerAction { Nothing, CallOff, GetOut, Switch, GetInLooked, Refuse, GetInOwn, FetchOwn, GetInSpare, SummonSpare, GetInNear, GetInLast, Summon, NoCar };
    struct FollowerContext
    {
        bool inCar = false;       // this one is seated in a vehicle
        bool walking = false;     // told into a car, not seated yet
        bool waiting = false;     // a car is being summoned to them
        bool lookFree = false;    // you look at a free vehicle that is not the one they are in or going to
        bool lookBad = false;     // you look at another vehicle that is taken or wrecked
        bool own = false;         // a vehicle of theirs (vehicleowners.h) that can be used now
        double ownAway = 1e9;
        bool spare = false;       // another garage vehicle of yours, not the one you use
        double spareAway = 1e9;
        bool lastUsable = false;  // the vehicle you use: there, empty, whole, not given to another this press
        double lastAway = 1e9;    // m from them
        bool canSummon = false;   // outdoors, and no other follower's summon is running
        bool nearFree = false;    // a stranger's free car within kNear of them
    };
    // A follower's car stays on the ground when it is on the ground and so is where it is going. By height, not by the wheels flag:
    // a car just boarded reads "not on wheels" while it stands there (2026-12-27 15:21, it flew to someone 3 m away).
    inline bool GroundOnly(bool follower, bool fighting, bool groundKnown, double carAbove, double goalAbove)
    {
        return follower && !fighting && groundKnown && carAbove < 2.5 && goalAbove < 4.0 && goalAbove > -4.0;
    }
    inline FollowerAction Enter(const FollowerContext& s)  // tap: never gets anyone out
    {
        if (s.waiting || s.walking || s.inCar) return s.lookFree ? FollowerAction::Switch : s.lookBad ? FollowerAction::Refuse : FollowerAction::Nothing;
        if (s.lookFree) return FollowerAction::GetInLooked;
        if (s.lookBad) return FollowerAction::Refuse;
        if (s.own && s.ownAway <= kNear) return FollowerAction::GetInOwn;
        if (s.own && s.canSummon) return FollowerAction::FetchOwn;
        if (s.spare && s.spareAway <= kNear) return FollowerAction::GetInSpare;
        if (s.spare && s.canSummon) return FollowerAction::SummonSpare;
        if (s.nearFree) return FollowerAction::GetInNear;
        if (s.lastUsable && s.lastAway <= kNear) return FollowerAction::GetInLast;
        if (s.lastUsable && s.canSummon) return FollowerAction::Summon;
        return FollowerAction::NoCar;
    }
    inline FollowerAction Leave(const FollowerContext& s)  // hold: never puts anyone in
    {
        return s.waiting || s.walking ? FollowerAction::CallOff : s.inCar ? FollowerAction::GetOut : FollowerAction::Nothing;
    }
}
