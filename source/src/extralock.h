#pragma once
// Non-blocking guard for Starfield TESObjectREFR ExtraDataList locks.
// 2026-12-25 freeze (PID 29648, last-hang.dmp): SFSE FrameTask (thread 14728) called
// FUN_14219BB40(actor) (kPlayerVehicle) -> kRWLockWriteB (0x022C8D10) on actor+0xC8 +0x20
// while a Starfield AI worker thread (12900, DismountActor 0x01952530) held that actor's
// ExtraDataList write lock and waited on a second lock, deadlocking the frame.
// Layout matches lifecycle_cover.h ServiceLock (word[0] = owner TID, word[1] = state,
// bits 16..30 = exclusive hold level).
#include "addresses.h"
#include "game.h"
#include <atomic>
#include <cstdint>

extern "C" __declspec(dllimport) unsigned long __stdcall GetCurrentThreadId(void);

namespace extralock {

inline bool LockWordBusy(const volatile std::int32_t* lock, std::uint32_t self) noexcept {
    if (!lock) return false;
    const std::int32_t owner = lock[0];
    const std::int32_t state = lock[1];
    return (state & 0x7FFF0000) != 0 && static_cast<std::uint32_t>(owner) != self;
}

inline bool Busy(std::uintptr_t ref) noexcept {
    if (!ref) return false;
    __try {
        const auto extra = *reinterpret_cast<const std::uintptr_t*>(ref + 0xC8);
        if (!extra) return false;
        const auto* lock = reinterpret_cast<const volatile std::int32_t*>(extra + 0x20);
        return LockWordBusy(lock, static_cast<std::uint32_t>(GetCurrentThreadId()));
    } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
        return true;
    }
}

namespace detail {
    constexpr std::size_t kCacheSize = 256; // power of two
    struct Slot {
        std::atomic<std::uintptr_t> actor{ 0 };
        std::atomic<std::uintptr_t> vehicle{ 0 };
    };
    inline Slot g_cache[kCacheSize]{};

    inline std::size_t Hash(std::uintptr_t actor) noexcept {
        return ((actor >> 4) ^ (actor >> 13)) & (kCacheSize - 1);
    }
    inline void Store(std::uintptr_t actor, std::uintptr_t vehicle) noexcept {
        auto& s = g_cache[Hash(actor)];
        s.actor.store(actor, std::memory_order_relaxed);
        s.vehicle.store(vehicle, std::memory_order_relaxed);
    }
    inline std::uintptr_t Load(std::uintptr_t actor) noexcept {
        const auto& s = g_cache[Hash(actor)];
        if (s.actor.load(std::memory_order_relaxed) == actor)
            return s.vehicle.load(std::memory_order_relaxed);
        return 0;
    }
}

// Non-blocking wrapper around Starfield's kPlayerVehicle (FUN_14219BB40).
// If another thread holds the actor's ExtraDataList write lock (e.g. mid-DismountActor),
// returns the last-known cached vehicle instead of blocking and risking a deadlock.
inline std::uintptr_t VehicleOf(std::uintptr_t actor) noexcept {
    if (!actor) return 0;
    if (Busy(actor)) return detail::Load(actor);
    __try {
        const auto v = reinterpret_cast<std::uintptr_t(*)(std::uintptr_t)>(game::Base() + addr::kPlayerVehicle)(actor);
        detail::Store(actor, v);
        return v;
    } __except (1 /* EXCEPTION_EXECUTE_HANDLER */) {
        return 0;
    }
}

inline void ClearCache() noexcept {
    for (auto& s : detail::g_cache) {
        s.actor.store(0, std::memory_order_relaxed);
        s.vehicle.store(0, std::memory_order_relaxed);
    }
}

} // namespace extralock
