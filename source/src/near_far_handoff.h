#pragma once
// The one near/far handoff (2026-12-26). It decides WHEN; each system subscribes and knows HOW.
// One ledger per car. Prepare hidden -> checks -> switch in order -> verify what really happened. A failure keeps the old side.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <mutex>

namespace near_far_handoff {
enum class SimTier : int { Near, Far };
enum class Subsystem : int { Route, Movement, Driver, Controls, Count };
enum class Answer : int { NotYet, Ready, Failed };
enum class Step : int { Old, Preparing, Switching, Done };
inline const char* Name(Subsystem s) { static const char* n[] = { "route", "movement", "driver", "controls" }; return int(s) < int(Subsystem::Count) ? n[int(s)] : "?"; }
inline constexpr int kSystems = int(Subsystem::Count);
inline constexpr std::uint64_t kDwellMs = 2000, kTimeoutMs = 10000, kRetryMs = 3000;

// Going far the car moves to the rail before the driver becomes a copy; coming near the driver is real before physics takes over.
inline constexpr Subsystem kOrder[2][kSystems] = {
    { Subsystem::Driver, Subsystem::Controls, Subsystem::Route, Subsystem::Movement },   // to near
    { Subsystem::Route, Subsystem::Movement, Subsystem::Driver, Subsystem::Controls } };  // to far

// ---- Near or far: the one choice (Engine::Decide). Movement, the driver and the checks all follow it; none of them measures a distance of its own.
constexpr double kNearM = 140.0, kFarM = 160.0;   // game physics has all of a car inside the first, virtual physics beyond the second, both between
constexpr double kSlackM = 2.5;                   // the distance only moves the choice after the car has moved past this
constexpr double kShareRate = 1.0;                // per second: the fastest the share changes
constexpr std::uint64_t kLoadHoldMs = 3000, kLoadRampMs = 3000;  // after a loading screen virtual physics holds every car, then hands over
inline double ShareAt(double metres) { return std::isfinite(metres) ? std::clamp((kFarM - metres) / (kFarM - kNearM), 0.0, 1.0) : 1.0; }
inline double ShareToward(double share, double want, double seconds) { const double step = kShareRate * std::max(0.0, seconds); return std::clamp(want, share - step, share + step); }
inline double ShareAfterLoad(std::uint64_t loadedAt, std::uint64_t now) {
    if (!loadedAt || now >= loadedAt + kLoadHoldMs + kLoadRampMs) return 1.0;
    return now <= loadedAt + kLoadHoldMs ? 0.0 : double(now - loadedAt - kLoadHoldMs) / double(kLoadRampMs);
}
inline double Slacked(double held, double metres) { return !std::isfinite(metres) ? held : held < 0.0 ? metres : std::clamp(held, metres - kSlackM, metres + kSlackM); }
inline bool TooNearForFar(double metres) { return metres <= kNearM - kSlackM; }  // virtual physics never writes a car this close
struct Facts {
    double metres = 0;           // from you or your camera, whichever is nearer
    double fromPlayer = 0, colliderMetres = 160;
    bool body = false;           // it has a physics body that is being stepped
    bool farNow = false;         // virtual physics has it
    bool nearOnly = false;       // taken by you, held by another system: game physics, whatever the distance
    std::uint64_t loadedAt = 0;  // the last loading screen
};
struct Choice { double share = 1.0, loadShare = 1.0, metres = -1.0; std::uint64_t at = 0; SimTier side = SimTier::Near; };  // share: game physics' part

// ---- The continuity check: is what is about to be shown the same car and person the record knows, whole and in place? null: yes.
struct HandoffState { std::uint32_t baseRecord = 0, baseNow = 0, driverRecord = 0, driverNow = 0; bool seated = false; double driverApart = 0; };
inline const char* Discontinuity(const HandoffState& t) {
    if (t.baseRecord && t.baseNow && t.baseRecord != t.baseNow) return "another_car";
    if (t.driverRecord && t.driverNow && t.driverRecord != t.driverNow) return "another_driver";
    if (!t.seated) return "driver_not_seated";
    if (!std::isfinite(t.driverApart) || t.driverApart > 4.0) return "driver_away_from_car";
    return nullptr;
}

struct System {  // every call carries the handoff's number: an older number is a stale command
    std::function<void(std::uint32_t, SimTier, std::uint32_t)> prepare;
    std::function<Answer(std::uint32_t, SimTier, std::uint32_t)> check;
    std::function<void(std::uint32_t, SimTier, std::uint32_t)> change;
    std::function<Answer(std::uint32_t, SimTier, std::uint32_t)> settled;  // a switch that takes time (a blend) says when it has finished
    std::function<bool(std::uint32_t, SimTier)> verify;  // what really happened, not what was asked
    std::function<void(std::uint32_t, SimTier, std::uint32_t)> undo;
};

struct Ledger {
    std::uint32_t identity = 0, number = 0;
    SimTier side = SimTier::Near, target = SimTier::Near;
    Step step[kSystems]{};
    bool busy = false, emergency = false;
    std::uint64_t sideSince = 0, started = 0, retryAt = 0;
    const char* why = "";
    const char* system = "";  // the system the latest line is about
};

struct Counts { unsigned done = 0, rolledBack = 0, timedOut = 0, emergencies = 0, stale = 0; };

class Engine {
public:
    System systems[kSystems];
    std::function<void(std::uint32_t, const Ledger&, const char*)> log;

    // A car seen for the first time, or a reused id (another identity): the ledger starts from what the car is doing now.
    Ledger& See(std::uint32_t id, std::uint32_t identity, SimTier observed, std::uint64_t now) {
        auto it = cars.find(id);
        if (it != cars.end() && it->second.identity == identity) return it->second;
        if (it != cars.end()) { ++counts.stale; Say(id, it->second, "identity_changed"); }
        Ledger l; l.identity = identity; l.side = l.target = observed; l.sideSince = now;
        return cars[id] = l;
    }
    void Drop(std::uint32_t id) { cars.erase(id); }
    void Clear() { cars.clear(); std::lock_guard l(choiceLock); choices.clear(); }

    // The one place near or far is chosen. Called by whoever measures the car; the answer is kept for everyone else (Chosen).
    Choice Decide(std::uint32_t id, const Facts& f, std::uint64_t now) {
        std::lock_guard l(choiceLock);
        auto& c = choices[id];
        if (f.nearOnly) { c = {}; c.at = now; return c; }
        c.metres = Slacked(c.metres, f.metres);
        double want = ShareAt(c.metres);
        if (!f.body && want < 1.0) want = 0.0;  // no body out here: virtual physics. Near you it stays game physics' car
        if (f.farNow && c.share <= 0.0 && f.fromPlayer > f.colliderMetres) want = 0.0;  // a camera near a car 1100 m away: no road is loaded there
        c.loadShare = f.body ? ShareAfterLoad(f.loadedAt, now) : 1.0;
        want = std::min(want, c.loadShare);
        const double was = f.farNow ? c.share : 1.0, seconds = c.at ? std::min(0.5, double(now - c.at) / 1000.0) : 1.0;
        c.share = c.loadShare <= 0.0 || (!f.body && want <= 0.0) ? 0.0 : ShareToward(was, want, seconds);  // nothing to blend with: all of it at once
        c.at = now; c.side = c.share >= 1.0 ? SimTier::Near : SimTier::Far;
        return c;
    }
    SimTier Chosen(std::uint32_t id) const { std::lock_guard l(choiceLock); const auto it = choices.find(id); return it == choices.end() ? SimTier::Near : it->second.side; }
    void Forget(std::uint32_t id) { std::lock_guard l(choiceLock); choices.erase(id); }
    const Ledger* Find(std::uint32_t id) const { auto it = cars.find(id); return it == cars.end() ? nullptr : &it->second; }
    const Counts& Totals() const { return counts; }

    void Want(std::uint32_t id, SimTier target, std::uint64_t now) {
        auto it = cars.find(id); if (it == cars.end()) return;
        auto& l = it->second;
        if (l.emergency) return;
        if (l.busy) { if (target != l.target) Back(id, l, now, "turned_back"); return; }
        if (target == l.side || now < l.retryAt || now - l.sideSince < kDwellMs) return;
        Begin(id, l, target, now);
    }
    // Wrecked, taken, boarded: near at once, no wait and no blend.
    void Emergency(std::uint32_t id, std::uint64_t now) {
        auto it = cars.find(id); if (it == cars.end()) return;
        auto& l = it->second;
        if (l.busy && l.target == SimTier::Far) Back(id, l, now, "emergency");
        if (l.side == SimTier::Near || (l.busy && l.emergency)) return;
        ++counts.emergencies; l.emergency = true; l.retryAt = 0;
        Begin(id, l, SimTier::Near, now);
    }

    void Tick(std::uint64_t now, int budget) {
        for (auto& [id, l] : cars) {
            if (!l.busy) continue;
            if (budget-- <= 0) break;
            Advance(id, l, now);
        }
    }

private:
    mutable std::mutex choiceLock; std::map<std::uint32_t, Choice> choices;  // read by the driving code too
    std::map<std::uint32_t, Ledger> cars;
    Counts counts;
    std::uint32_t numbers = 0;

    void Say(std::uint32_t id, const Ledger& l, const char* what) { if (log) log(id, l, what); }
    void Begin(std::uint32_t id, Ledger& l, SimTier target, std::uint64_t now) {
        l.target = target; l.busy = true; l.started = now; l.number = ++numbers; l.why = "";
        for (auto& s : l.step) s = Step::Preparing;
        Say(id, l, "started");
        for (auto s : kOrder[int(target)]) if (systems[int(s)].prepare) systems[int(s)].prepare(id, target, l.number);
    }
    // Switched systems return to the old side, last first; the old side was never stopped for the rest.
    void Back(std::uint32_t id, Ledger& l, std::uint64_t now, const char* why) {
        for (int i = kSystems - 1; i >= 0; --i) {
            const int s = int(kOrder[int(l.target)][i]);
            if ((l.step[s] == Step::Switching || l.step[s] == Step::Done) && systems[s].undo) systems[s].undo(id, l.side, l.number);
            l.step[s] = Step::Old;
        }
        l.busy = false; l.emergency = false; l.target = l.side; l.why = why; l.retryAt = now + kRetryMs; l.number = ++numbers;
        ++counts.rolledBack; Say(id, l, why);
    }
    void Advance(std::uint32_t id, Ledger& l, std::uint64_t now) {
        if (now - l.started > kTimeoutMs && !l.emergency) { ++counts.timedOut; Back(id, l, now, "timed_out"); return; }
        for (auto s : kOrder[int(l.target)]) {
            auto& step = l.step[int(s)];
            auto& sys = systems[int(s)];
            if (step == Step::Done) continue;
            l.system = Name(s);
            if (step != Step::Switching) {
                const Answer a = sys.check ? sys.check(id, l.target, l.number) : Answer::Ready;
                if (a == Answer::Failed && !l.emergency) { Back(id, l, now, "check_failed"); return; }
                if (a != Answer::Ready && !l.emergency) { l.why = "not_ready"; return; }  // later systems wait for this one
                step = Step::Switching;
                if (sys.change) sys.change(id, l.target, l.number);
                Say(id, l, "switching");
            }
            const Answer done = sys.settled ? sys.settled(id, l.target, l.number) : Answer::Ready;
            if (done == Answer::Failed && !l.emergency) { Back(id, l, now, "switch_failed"); return; }
            if (done != Answer::Ready && !l.emergency) { l.why = "switching"; return; }
            if (sys.verify && !sys.verify(id, l.target) && !l.emergency) { Back(id, l, now, "verify_failed"); return; }
            step = Step::Done;
            Say(id, l, "switched");
        }
        l.busy = false; l.emergency = false; l.side = l.target; l.sideSince = now; l.why = "";
        ++counts.done; Say(id, l, "complete");
    }
};

// Which of the two shows. A car that may never have a stand-in shows none; otherwise the stand-in shows when ordered, or when
// there is no real one there at all.
inline bool StandInShows(bool never, bool ordered, bool realThere) { return !never && (ordered || !realThere); }

// Rules that must hold whenever no handoff is under way. Returns the broken rule, or null.
inline const char* Broken(bool railMoves, bool physicsMoves, bool realShows, bool copyShows, bool someoneSeated) {
    if (railMoves && physicsMoves) return "two_movers";
    if (realShows && copyShows) return "two_drivers";
    if (someoneSeated && !realShows && !copyShows) return "no_driver_shown";
    return nullptr;
}
}
