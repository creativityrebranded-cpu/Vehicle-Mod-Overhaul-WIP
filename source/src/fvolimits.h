#pragma once
// One size and one set of shared checkers for FVO and FVO Traffic (2026-10-29 & 2026-12-25, the user:
// "match all sizes; doesn't make sense to have them disjoint params" and "make them based on specific checkers
// that give them all shared values so anyone that wants to ask or make changes is unified").
// Everything that counts vehicles or checks shared deck/steering/passing/solver limits derives from here.
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace fvolimits
{
	// --- Vehicle & slot capacities ---
	inline constexpr int kVehicles = 256;
	inline constexpr int kPilotSlots = kVehicles + 1;           // slot 0 (player) + kVehicles NPCs
	inline constexpr int kLoadingChecksPerTick = kVehicles;     // clear all orphans behind loading screen in one pass
	inline constexpr std::uint64_t kLowCommitPauseMb = 1536;    // no far cars beyond 350 m below this much commit (RAM + page file) left

	// --- Shared deck / floor alignment checker ---
	inline constexpr double kDeckBaseTolM = 4.0;
	inline constexpr double kDeckMaxGrade = 0.45;
	inline bool SameDeck(double z, double carBase, double distM = 0.0) noexcept {
		return std::isfinite(z) && std::isfinite(carBase) &&
			std::fabs(z - carBase) <= kDeckBaseTolM + kDeckMaxGrade * std::max(0.0, distM);
	}

	// --- Shared road / steering / solver checkers ---
	inline constexpr double kAckermannMaxCurvature = 0.22;      // tan(31.5 deg) / 2.8 m wheelbase
	inline constexpr double kMaxYawRate = 1.6;                  // rad/s
	inline double MaxWheeledYawRate(double speedMps) noexcept {
		return std::min(kMaxYawRate, std::fabs(std::isfinite(speedMps) ? speedMps : 0.0) * kAckermannMaxCurvature);
	}

	inline constexpr double kWellMaxLengthM = 40.0;             // keeps L^4 well-conditioned in IEEE-754 double
	inline constexpr double kWellMaxStiffness = 1e8;
}
