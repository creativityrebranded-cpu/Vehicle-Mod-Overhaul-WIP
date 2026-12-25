#pragma once
// Pair lifecycle Phase A (2026-12-19): the core's one answer to "may this car be moved by a controller?" (code plan A1)
// and the placement generation that ties evidence to the pose it measured (A6).
// Simple traffic step 1 (2026-12-19): far staging and dispatch are gone, so the lease is the birth hold alone (released only by Handoff).
// Never call MayMove from the physics thread: it reads the birth-hold table. The physics step reads the pilot's published placementHeld flag.
#include "pairlease_policy.h"
#include "vehiclediag.h"

#include <cstdint>
#include <mutex>
#include <atomic>
#include <unordered_map>

namespace pairlease {
// The native service serializes cell work. Reserve only the current missing pair.
inline std::atomic<unsigned> recovering{};
inline bool Recovering(unsigned id){return id&&recovering.load()==id;}
struct RecoveryScope {
    unsigned held{};
    explicit RecoveryScope(unsigned id){
        unsigned empty=0;
        if(id&&recovering.compare_exchange_strong(empty,id))held=id;
    }
    RecoveryScope(const RecoveryScope&)=delete;
    ~RecoveryScope(){if(held)recovering.store(0);}
};
inline Answer MayMove(std::uint32_t vehicle) {
    if (!vehicle) return {};
    if(Recovering(vehicle))return {false,Why::Recovery};
    return Decide(vehiclediag::BirthHeld(vehicle));
}

inline std::mutex g_genLock;
inline std::unordered_map<std::uint32_t, std::uint32_t> g_gen;
inline std::uint32_t PlacementGen(std::uint32_t vehicle) {
    std::lock_guard lk(g_genLock);
    const auto it = g_gen.find(vehicle);
    return it == g_gen.end() ? 0u : it->second;
}
inline std::uint32_t BumpPlacement(std::uint32_t vehicle) {
    if (!vehicle) return 0;
    std::lock_guard lk(g_genLock);
    return ++g_gen[vehicle];
}
inline void Reset() { std::lock_guard lk(g_genLock); g_gen.clear(); }  // LoadReset: ids are reused across saves
}
