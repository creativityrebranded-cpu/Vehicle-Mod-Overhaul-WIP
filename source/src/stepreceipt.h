#pragma once
// Feedback batch 1 R (2026-12-19, notes/FEEDBACK_BATCH1_PLAN_20261219.md): one receipt per queued reference move. The rail commits its
// progress only when the move it issued has landed, so a dropped or still-queued move can never let the journey run ahead of the car.
// Decision design §9 (Controller/Ledger). Pure: no engine calls; the caller passes the clock and whether play time runs.
#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace stepreceipt {
enum class Receipt : std::uint8_t { None, Pending, Landed, Dropped };
inline constexpr std::uint64_t kLostMs = 2000;  // play time a move may stay queued before it counts as lost (the old job may still land)

class Table {
public:
    // A new serial (never 0) for this vehicle's newest move; any older record of the vehicle is replaced.
    std::uint32_t Issue(std::uint32_t id, std::uint64_t now) {
        std::lock_guard lk(lock_);
        std::uint32_t serial = ++next_;
        if (!serial) serial = ++next_;
        rows_[id] = { serial, Receipt::Pending, 0, now };
        return serial;
    }
    // Only the move that owns the record, and only while it is pending: a stale result cannot finish a newer move.
    void Resolve(std::uint32_t id, std::uint32_t serial, bool landed) {
        if (!serial) return;
        std::lock_guard lk(lock_);
        const auto it = rows_.find(id);
        if (it == rows_.end() || it->second.serial != serial || it->second.state != Receipt::Pending) return;
        it->second.state = landed ? Receipt::Landed : Receipt::Dropped;
    }
    // None: no record for this serial (reset, or replaced by a newer move). Pending ages only while play runs.
    Receipt Of(std::uint32_t id, std::uint32_t serial, std::uint64_t now, bool running, bool* lost = nullptr) {
        if (lost) *lost = false;
        std::lock_guard lk(lock_);
        const auto it = rows_.find(id);
        if (!serial || it == rows_.end() || it->second.serial != serial) return Receipt::None;
        auto& r = it->second;
        if (r.state == Receipt::Pending) {
            if (running && now > r.seenAt) r.playedMs += now - r.seenAt;
            r.seenAt = now;
            if (r.playedMs >= kLostMs) { r.state = Receipt::Dropped; if (lost) *lost = true; }
        }
        return r.state;
    }
    bool Current(std::uint32_t id,std::uint32_t serial) {
        std::lock_guard lk(lock_);
        const auto it=rows_.find(id);
        return serial&&it!=rows_.end()&&it->second.serial==serial&&it->second.state==Receipt::Pending;
    }
    void Reset() { std::lock_guard lk(lock_); rows_.clear(); }
private:
    struct Row { std::uint32_t serial = 0; Receipt state = Receipt::None; std::uint64_t playedMs = 0, seenAt = 0; };
    std::mutex lock_;
    std::unordered_map<std::uint32_t, Row> rows_;
    std::uint32_t next_ = 0;
};
}

namespace stepreceipt {
// Construct in place. A temporary with a destructor would drop a move on submission.
struct Guard {
    Table& table; std::uint32_t id,serial;
    Guard(Table& t,std::uint32_t i,std::uint32_t n):table(t),id(i),serial(n){}
    Guard(const Guard&)=delete;
    ~Guard(){table.Resolve(id,serial,false);}
};
}
