#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>

namespace journeybounds {
inline constexpr std::uintmax_t maxRecords = 4096;
inline constexpr std::uintmax_t maxBytes = 64ull * 1024 * 1024;
inline constexpr std::size_t maxTurnPoints = 4096;
// Version 1 could clear a finished path while leaving its old end cursor in
// the record. Only an empty path has no active progress to preserve.
inline bool NormalizeTurn(std::size_t& cursor, std::size_t points) {
    if (points > maxTurnPoints || cursor > maxTurnPoints || (points && cursor > points)) return false;
    if (!points) cursor = 0;
    return true;
}
inline constexpr bool Fits(std::uintmax_t count, std::uintmax_t bytes) {
    return count <= maxRecords && bytes <= maxBytes;
}
// Stage only. The caller retains the existing atomic publication and lock order.
template<class Emit>
bool Stage(const std::filesystem::path& pending, std::uintmax_t count, Emit emit) {
    if (!Fits(count, 0)) return false;
    std::ofstream out(pending, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    bool complete = false;
    try { complete = emit(out); } catch (...) { complete = false; }
    out.close();
    std::error_code ec;
    if (complete && out && Fits(count, std::filesystem::file_size(pending, ec)) && !ec) return true;
    std::filesystem::remove(pending, ec);
    return false;
}
}
