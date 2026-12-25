#pragma once
// Persistent Measured Road-Surface Profile (2026-11-24):
// Decouples Mid/FleetRail road height & ramp pitch from Starfield's 160 m Havok cell-loading bubble.
// As physical cars drive over loaded cells, their true measured chassis height z(u) along (world, route, lane)
// is recorded into 2-step bins with outlier rejection and persisted to RoadSurfaceCache.txt.
// FleetRail samples linearly interpolated z(u) + smooth entry blend, eliminating mesh clipping, "compression"
// on ramps, and height snaps at the 160 m cell edge. Pure & unit-testable.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <tuple>
#include <vector>

namespace roadsurface {

constexpr double kBinsPerUnitU = 2.0;      // 0.5 u resolution (~2-4 m per bin along authored splines)
constexpr double kMaxAuthoredDeltaM = 14.0; // reject wild upward outliers (flying/glitched cars never poison deck height)
constexpr double kMaxBelowAuthoredM = 0.75; // reject below-floor sinking samples so falling cars never pull FleetRail underground
constexpr double kMaxInterpSpanBins = 8.0;  // interpolate across small unmeasured gaps (up to 4 u)
constexpr double kMaxPitchRad = 0.35;       // ~20 deg max ramp pitch clamp

struct Sample {
	double z = 0.0;
	std::uint32_t count = 0;
};

struct Key {
	std::string world;
	std::string route;
	int lane = 0;
	bool operator<(const Key& o) const {
		return std::tie(world, route, lane) < std::tie(o.world, o.route, o.lane);
	}
};

struct Profile {
	std::map<Key, std::map<int, Sample>> tables;
	bool dirty = false;
	std::uint64_t totalRecords = 0;

	void Clear() {
		tables.clear();
		dirty = false;
		totalRecords = 0;
	}

	static int BinOf(double u) {
		return int(std::floor(u * kBinsPerUnitU + 0.5));
	}

	// Record a live physical chassis z at (world, route, lane, u).
	// authoredZ guards against wild outliers (e.g. a car temporarily soaring far above a road).
	// `below`: how far under the route line a sample may sit (car samples: the default; measured road: wider).
	bool Record(const std::string& world, const std::string& route, int lane, double u, double measuredZ, double authoredZ, double below = kMaxBelowAuthoredM) {
		if (world.empty() || route.empty() || lane < 0 || !std::isfinite(u) || !std::isfinite(measuredZ)) return false;
		if (std::isfinite(authoredZ)) {
			if (measuredZ < authoredZ - below) return false;
			if (measuredZ - authoredZ > kMaxAuthoredDeltaM) return false;
		}
		const int bin = BinOf(u);
		auto& s = tables[{world, route, lane}][bin];
		if (s.count == 0) {
			s.z = measuredZ;
			s.count = 1;
		} else {
			// Exponential moving average settles quickly while resisting single-frame suspension bumps.
			const double alpha = s.count < 5 ? (1.0 / double(s.count + 1)) : 0.15;
			s.z = s.z * (1.0 - alpha) + measuredZ * alpha;
			if (s.count < 1000000u) ++s.count;
		}
		dirty = true;
		++totalRecords;
		return true;
	}

	// Linearly interpolate measured z at `u` from neighboring bins (within kMaxInterpSpanBins).
	bool SampleZ(const std::string& world, const std::string& route, int lane, double u, double& outZ) const {
		if (world.empty() || route.empty() || lane < 0 || !std::isfinite(u)) return false;
		const auto it = tables.find({world, route, lane});
		if (it == tables.end() || it->second.empty()) return false;
		const auto& bins = it->second;
		const double fBin = u * kBinsPerUnitU;
		const int bLo = int(std::floor(fBin));
		auto upper = bins.lower_bound(bLo);
		if (upper != bins.end() && upper->first == bLo) {
			// Exact or right-neighbor interpolation
			auto next = std::next(upper);
			if (next != bins.end() && double(next->first - upper->first) <= kMaxInterpSpanBins) {
				const double t = std::clamp((fBin - double(upper->first)) / double(next->first - upper->first), 0.0, 1.0);
				outZ = upper->second.z * (1.0 - t) + next->second.z * t;
				return true;
			}
			if (std::fabs(fBin - double(upper->first)) <= 1.5) {
				outZ = upper->second.z;
				return true;
			}
			return false;
		}
		// Bracket between prev (< bLo) and upper (> bLo)
		const bool hasUpper = (upper != bins.end());
		const bool hasLower = (upper != bins.begin());
		if (hasLower && hasUpper) {
			auto lower = std::prev(upper);
			const double span = double(upper->first - lower->first);
			if (span > 0.0 && span <= kMaxInterpSpanBins) {
				const double t = std::clamp((fBin - double(lower->first)) / span, 0.0, 1.0);
				outZ = lower->second.z * (1.0 - t) + upper->second.z * t;
				return true;
			}
		}
		if (hasLower) {
			auto lower = std::prev(upper);
			if (std::fabs(fBin - double(lower->first)) <= 1.5) { outZ = lower->second.z; return true; }
		}
		if (hasUpper && std::fabs(fBin - double(upper->first)) <= 1.5) {
			outZ = upper->second.z;
			return true;
		}
		return false;
	}

	// Blend smoothly from the car's current poseZ to the measured surfaceZ over blendDistM (e.g. 12 m)
	// so entering FleetRail never produces a vertical step.
	static double BlendedZ(double poseZ, double fallbackZ, bool haveSurface, double surfaceZ, double alongM, double blendDistM = 12.0) {
		const double targetZ = haveSurface ? surfaceZ : fallbackZ;
		if (!std::isfinite(poseZ) || !std::isfinite(targetZ)) return fallbackZ;
		const double t = blendDistM > 0.1 ? std::clamp(alongM / blendDistM, 0.0, 1.0) : 1.0;
		// Smoothstep for C1 vertical continuity
		const double s = t * t * (3.0 - 2.0 * t);
		return poseZ + (targetZ - poseZ) * s;
	}

	// Compute clamped ramp pitch (radians, + = nose down in Creation Engine TESObjectREFR Euler X)
	// from two points along the path tangent.
	static double RampPitch(double dx, double dy, double dz) {
		const double horiz = std::hypot(dx, dy);
		if (!(horiz > 0.25) || !std::isfinite(dz)) return 0.0;
		return std::clamp(-std::atan2(dz, horiz), -kMaxPitchRad, kMaxPitchRad);
	}

	std::string Serialize() const {
		std::ostringstream oss;
		oss << "# FVO RoadSurfaceCache v1\n";
		for (const auto& [k, bins] : tables) {
			for (const auto& [bin, s] : bins) {
				if (s.count == 0) continue;
				char line[256];
				std::snprintf(line, sizeof line, "%s|%s|%d|%d|%.3f|%u\n",
					k.world.c_str(), k.route.c_str(), k.lane, bin, s.z, s.count);
				oss << line;
			}
		}
		return oss.str();
	}

	std::size_t Deserialize(const std::string& text) {
		std::istringstream iss(text);
		std::string line;
		std::size_t loaded = 0;
		while (std::getline(iss, line)) {
			if (line.empty() || line[0] == '#') continue;
			std::vector<std::string> parts;
			std::size_t start = 0;
			while (true) {
				const auto sep = line.find('|', start);
				if (sep == std::string::npos) { parts.push_back(line.substr(start)); break; }
				parts.push_back(line.substr(start, sep - start));
				start = sep + 1;
			}
			if (parts.size() < 6) continue;
			const int lane = std::atoi(parts[2].c_str());
			const int bin = std::atoi(parts[3].c_str());
			const double z = std::atof(parts[4].c_str());
			const unsigned cnt = unsigned(std::strtoul(parts[5].c_str(), nullptr, 10));
			if (parts[0].empty() || parts[1].empty() || lane < 0 || !std::isfinite(z) || cnt == 0) continue;
			tables[{parts[0], parts[1], lane}][bin] = {z, cnt};
			++loaded;
		}
		dirty = false;
		return loaded;
	}

	bool SaveToFile(const std::string& path) {
		if (!dirty || path.empty()) return false;
		std::ofstream f(path, std::ios::binary | std::ios::trunc);
		if (!f) return false;
		const auto data = Serialize();
		f.write(data.data(), std::streamsize(data.size()));
		if (!f) return false;
		dirty = false;
		return true;
	}

	std::size_t LoadFromFile(const std::string& path) {
		if (path.empty()) return 0;
		std::ifstream f(path, std::ios::binary);
		if (!f) return 0;
		std::ostringstream oss;
		oss << f.rdbuf();
		return Deserialize(oss.str());
	}
};

}  // namespace roadsurface
