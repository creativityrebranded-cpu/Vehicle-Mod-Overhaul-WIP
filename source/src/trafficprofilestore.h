#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>

// A save holds a 24-bit immutable snapshot identity. Edits use a separate working copy.
// Reserve identities with an exclusive directory create; never recycle an old profile.
namespace trafficprofilestore {
namespace fs = std::filesystem;
inline constexpr std::uint32_t kMaxId = 0xFFFFFF;
inline std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c){return char(std::tolower(c));});
    return s;
}
inline fs::path Folder(const fs::path& root, std::uint32_t id) {
    if (!id || id > kMaxId) throw std::runtime_error("Invalid traffic profile identity");
    return root / std::to_string(id);
}
inline fs::path Open(const fs::path& root, std::uint32_t id) {
    const auto folder = Folder(root, id);
    if (!fs::is_regular_file(folder / "ready") || !fs::is_directory(folder / "routes"))
        throw std::runtime_error("This save's traffic profile is missing or incomplete");
    return folder / "routes";
}
inline void Write(const fs::path& path, const std::string& text) {
    std::ofstream stream(path, std::ios::binary | std::ios::trunc);
    stream << text;
    stream.close();
    if (!stream) throw std::runtime_error("Could not write traffic profile");
}
struct Created { std::uint32_t id; fs::path routes; bool imported; };
inline std::pair<std::uint32_t, fs::path> Reserve(const fs::path& root, std::uint32_t seed) {
    fs::create_directories(root);
    auto id = seed % kMaxId + 1;
    for (std::uint32_t count = 0; count < kMaxId; ++count) {
        const auto folder = Folder(root, id);
        if (fs::create_directory(folder)) return {id, folder};
        id = id == kMaxId ? 1 : id + 1;
    }
    throw std::runtime_error("No unused traffic profile identity");
}
// Used both to branch a loaded snapshot into a working copy and to freeze a game save.
// Never writes to the source. An interrupted copy has no ready marker and is not published.
inline Created Clone(const fs::path& root, const fs::path& sourceRoutes, std::uint32_t seed) {
    const auto source = sourceRoutes.parent_path();
    if (!fs::is_regular_file(source / "ready") || !fs::is_directory(sourceRoutes))
        throw std::runtime_error("Traffic snapshot source is missing or incomplete");
    const auto [id, folder] = Reserve(root, seed);
    const auto routes = folder / "routes";
    fs::create_directory(routes);
    for (const auto& file : fs::directory_iterator(sourceRoutes)) {
        if (file.is_regular_file()) fs::copy_file(file.path(), routes / file.path().filename());
    }
    for (const auto* name : {"trafficpool.ini", "ringroad.ini"})
        if (fs::is_regular_file(source / name)) fs::copy_file(source / name, folder / name);
    Write(folder / "ready", "Traffic profile snapshot v2\n");
    return {id, routes, false};
}
inline std::string SaveName(std::string name) {
    name.erase(0, name.find_last_of("/\\") + 1);
    name = Lower(name);
    if (name.ends_with(".sfs")) name.resize(name.size() - 4);
    if (name.find_first_of("\r\n") != std::string::npos) return {};
    return name;
}
inline Created Create(const fs::path& root, const fs::path& defaults, const fs::path& legacy,
                      bool established, std::uint32_t seed, const std::string& loadedName = {}) {
    if (!fs::is_directory(defaults)) throw std::runtime_error("Traffic Addon defaults are missing");
    const auto [id, folder] = Reserve(root, seed);
    const bool imported = established && fs::create_directory(root / "legacy-imported");
    try {
        const auto routes = folder / "routes";
        fs::create_directory(routes);
        for (const auto& file : fs::directory_iterator(defaults)) {
            if (!file.is_regular_file()) continue;
            const auto name = Lower(file.path().filename().string());
            const auto extension = Lower(file.path().extension().string());
            if (extension != ".ini" && extension != ".txt") continue;
            if (!imported && (name.starts_with("editor_") || name == "vehiclegroups.ini")) continue;
            fs::copy_file(file.path(), routes / file.path().filename());
        }
        if (imported) {
            for (const auto* name : {"trafficpool.ini", "ringroad.ini"})
                if (fs::is_regular_file(legacy / name)) fs::copy_file(legacy / name, folder / name);
        }
        Write(folder / "ready", "Traffic profile v1\n");
        if (imported) {
            const auto claim = root / "legacy-imported";
            if (!loadedName.empty()) Write(folder / "legacy-source.txt", loadedName + "\n");
            Write(claim / "owner.pending", std::to_string(id));
            fs::rename(claim / "owner.pending", claim / "owner.txt");
        }
        return {id, routes, imported};
    } catch (...) {
        // Leave an incomplete profile reserved; never attach a save to partial files.
        if (imported) {
            const auto claim = root / "legacy-imported";
            std::error_code ec;
            fs::remove(claim / "owner.pending", ec);
            if (fs::is_empty(claim, ec)) fs::remove(claim, ec);
        }
        throw;
    }
}
// Retry the same pre-profile save after leaving without saving. The owner is
// immutable. Routes() always clones it before exposing anything to the editor.
inline Created ForUnidentifiedSave(const fs::path& root, const fs::path& defaults,
                                   const fs::path& legacy, bool established,
                                   std::uint32_t seed, const std::string& name) {
    const auto claim = root / "legacy-imported";
    if (established && !name.empty() && fs::is_regular_file(claim / "owner.txt")) {
        std::uint32_t owner = 0;
        std::ifstream input(claim / "owner.txt");
        if (!(input >> owner) || !owner || owner > kMaxId || !(input >> std::ws).eof())
            throw std::runtime_error("Invalid legacy traffic profile owner");
        auto source = Folder(root, owner) / "legacy-source.txt";
        // Old installations have no recorded save name. Only an explicit
        // filename in the claim directory can associate that old baseline.
        if (!fs::exists(source)) source = claim / "retry-save.txt";
        if (fs::is_regular_file(source)) {
            std::string previous;
            std::ifstream receipt(source);
            if (!std::getline(receipt, previous) || previous.empty())
                throw std::runtime_error("Unreadable legacy traffic source");
            if (SaveName(previous) == name) return {owner, Open(root, owner), true};
        }
    }
    return Create(root, defaults, legacy, established, seed, name);
}
}
