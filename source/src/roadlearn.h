#pragma once
// Road pieces learned from the game's own data at run time (World, design section 2; user 2026-12-24: the game keeps the list of what
// is placed where, so FVO asks it). Pure part: which pieces are road, which 100 m cells a route needs, a reference's transform, the
// mesh list of a model (.nif) found in the game's archives, and the learned placements in the road-shapes file format (roadshapes.h).
// The same rules as scripts/extract_road_shapes.py. The game side is roadshapes_far.inl; tests tests/roadlearn_test.cpp.
#include "roadshapes.h"
#include <cctype>
#include <cstring>
#include <iomanip>
#include <ostream>
#include <set>
#include <unordered_set>

namespace roadlearn {
using roadshapes::Xf;

// ---------------------------------------------------------------- names (extract_road_shapes.py ROADISH / UNDRAWN / NEVER)
inline std::string Lower(std::string s) { for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c))); return s; }
inline bool Has(const std::string& low, std::initializer_list<const char*> words) {
    for (const char* w : words) if (low.find(w) != std::string::npos) return true;
    return false;
}
inline bool Roadish(const std::string& name) { return Has(Lower(name), { "road", "street", "sidewalk", "tarmac", "bridge", "ramp", "highway", "pavement", "walkway" }); }
inline bool Undrawn(const std::string& name) { return Has(Lower(name), { "fx", "effect", "water", "fog", "smoke", "holo", "decal", "shadow", "beam", "glass" }); }
inline bool Never(const std::string& name) { return Has(Lower(name), { "tree", "shrub", "grass", "trash", "clutter", "sign", "cart", "antenna", "light", "lamp", "rail", "crate", "barrel", "bench", "fence", "display", "vent", "pipe", "cable" }); }
inline bool RoadName(const std::string& name) { return Roadish(name) && !Never(name); }
// The file name without folders and extension, as the name of a piece the game keeps no editor id for.
inline std::string Stem(const std::string& path) {
    const auto slash = path.find_last_of("\\/"); std::string s = slash == std::string::npos ? path : path.substr(slash + 1);
    const auto dot = s.find_last_of('.'); if (dot != std::string::npos) s.resize(dot);
    return s;
}
inline std::string Token(std::string s) { for (char& c : s) if (std::isspace(static_cast<unsigned char>(c))) c = '_'; return s.empty() ? std::string("unnamed") : s; }
inline std::string ModelPath(std::string model) {
    model = Lower(model); for (char& c : model) if (c == '/') c = '\\';
    if (model.rfind("data\\", 0) == 0) model.erase(0, 5);
    return model.rfind("meshes\\", 0) == 0 ? model : "meshes\\" + model;
}

// ---------------------------------------------------------------- cells (100 m) and transforms
inline int CellOf(double v) { return int(std::floor(v * 0.01)); }
inline std::uint64_t CellKey(int x, int y) { return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y); }
struct Cell { int x = 0, y = 0; };
// The cells of one polyline (any point type with .x .y): those the line runs through in `core`, the ring round them in `ring`.
template <class Points> void RouteCells(const Points& points, bool closed, std::vector<Cell>& core, std::vector<Cell>& ring, std::unordered_set<std::uint64_t>& seen) {
    const std::size_t n = points.size(); if (!n) return;
    std::vector<Cell> mine;
    auto add = [&](std::vector<Cell>& out, int x, int y) { if (seen.insert(CellKey(x, y)).second) { out.push_back({ x, y }); return true; } return false; };
    const std::size_t segs = n == 1 ? 1 : (closed ? n : n - 1);
    for (std::size_t i = 0; i < segs; ++i) {
        const auto& a = points[i]; const auto& b = points[(i + 1) % n];
        const double len = std::hypot(double(b.x) - a.x, double(b.y) - a.y);
        if (!std::isfinite(len) || len > 20000) continue;
        const int steps = std::max(1, int(len / 10.0) + 1);
        for (int k = 0; k <= steps; ++k) {
            const double f = double(k) / steps;
            const int x = CellOf(a.x + (double(b.x) - a.x) * f), y = CellOf(a.y + (double(b.y) - a.y) * f);
            if (add(core, x, y)) mine.push_back({ x, y });
        }
    }
    for (const Cell& c : mine) for (int dx = -1; dx <= 1; ++dx) for (int dy = -1; dy <= 1; ++dy) add(ring, c.x + dx, c.y + dy);
}
// A placed reference: world = Rx(-rx) Ry(-ry) Rz(-rz) * scale * local + position (extract_road_shapes.py euler).
inline Xf RefXf(const float* rot, double scale, const float* pos) {
    const double cx = std::cos(-rot[0]), sx = std::sin(-rot[0]), cy = std::cos(-rot[1]), sy = std::sin(-rot[1]), cz = std::cos(-rot[2]), sz = std::sin(-rot[2]);
    const double m[9] = { cy * cz, -cy * sz, sy,
                          sx * sy * cz + cx * sz, -sx * sy * sz + cx * cz, -sx * cy,
                          -cx * sy * cz + sx * sz, cx * sy * sz + sx * cz, cx * cy };
    Xf x; for (int i = 0; i < 9; ++i) x.m[i] = float(m[i] * scale); for (int i = 0; i < 3; ++i) x.t[i] = pos[i];
    return x;
}
inline bool SameSpot(const float* a, const float* b, double tol = 0.2) {
    const double x = double(a[0]) - b[0], y = double(a[1]) - b[1], z = double(a[2]) - b[2];
    return x * x + y * y + z * z <= tol * tol;
}
inline bool SameTurn(const Xf& a, const Xf& b, double tol = 0.02) { for (int i = 0; i < 9; ++i) if (std::fabs(a.m[i] - b.m[i]) > tol) return false; return true; }

// ---------------------------------------------------------------- zlib (archive entries); false: damaged or over `most`
namespace detail {
struct Bits {
    const std::uint8_t* p; std::size_t n, at = 0; std::uint32_t buf = 0; int have = 0; bool bad = false;
    int Get(int count) {
        while (have < count) { if (at >= n) { bad = true; return 0; } buf |= std::uint32_t(p[at++]) << have; have += 8; }
        const int v = int(buf & ((1u << count) - 1)); buf >>= count; have -= count; return v;
    }
};
struct Huff {
    std::uint16_t count[16]{}, symbol[320]{};
    void Make(const std::uint8_t* len, int n) {
        std::memset(count, 0, sizeof count); for (int i = 0; i < n; ++i) ++count[len[i]]; count[0] = 0;
        std::uint16_t offs[16]{}; for (int l = 1; l < 15; ++l) offs[l + 1] = std::uint16_t(offs[l] + count[l]);
        for (int i = 0; i < n; ++i) if (len[i]) symbol[offs[len[i]]++] = std::uint16_t(i);
    }
    int Decode(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l < 16; ++l) {
            code |= b.Get(1); if (b.bad) return -1;
            const int c = count[l];
            if (code - first < c) return symbol[index + code - first];
            index += c; first = (first + c) << 1; code <<= 1;
        }
        return -1;
    }
};
}
inline bool Inflate(const std::uint8_t* data, std::size_t size, std::vector<std::uint8_t>& out, std::size_t most) {
    out.clear();
    if (size < 2 || (data[0] & 0x0f) != 8 || (data[0] * 256 + data[1]) % 31 || (data[1] & 0x20)) return false;
    detail::Bits b{ data + 2, size - 2 };
    static const int lbase[29]{ 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const int lext[29]{ 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const int dbase[30]{ 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const int dext[30]{ 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    for (int last = 0; !last;) {
        last = b.Get(1); const int type = b.Get(2); if (b.bad) return false;
        if (type == 0) {
            b.buf = 0; b.have = 0;
            if (b.at + 4 > b.n) return false;
            const std::size_t len = b.p[b.at] | (std::size_t(b.p[b.at + 1]) << 8), nlen = b.p[b.at + 2] | (std::size_t(b.p[b.at + 3]) << 8); b.at += 4;
            if ((len ^ 0xffff) != nlen || b.at + len > b.n || out.size() + len > most) return false;
            out.insert(out.end(), b.p + b.at, b.p + b.at + len); b.at += len; continue;
        }
        if (type == 3) return false;
        std::uint8_t len[320]{}; detail::Huff lit, dist;
        if (type == 1) {
            for (int i = 0; i < 288; ++i) len[i] = std::uint8_t(i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8);
            lit.Make(len, 288); for (int i = 0; i < 30; ++i) len[i] = 5; dist.Make(len, 30);
        } else {
            const int nl = b.Get(5) + 257, nd = b.Get(5) + 1, nc = b.Get(4) + 4; if (b.bad || nl > 286 || nd > 30) return false;
            static const int order[19]{ 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            std::uint8_t cl[19]{}; for (int i = 0; i < nc; ++i) cl[order[i]] = std::uint8_t(b.Get(3));
            detail::Huff codes; codes.Make(cl, 19);
            for (int i = 0; i < nl + nd;) {
                const int s = codes.Decode(b); if (s < 0) return false;
                if (s < 16) { len[i++] = std::uint8_t(s); continue; }
                int repeat = 0; std::uint8_t v = 0;
                if (s == 16) { if (!i) return false; v = len[i - 1]; repeat = 3 + b.Get(2); }
                else if (s == 17) repeat = 3 + b.Get(3);
                else repeat = 11 + b.Get(7);
                if (b.bad || i + repeat > nl + nd) return false;
                while (repeat--) len[i++] = v;
            }
            lit.Make(len, nl); dist.Make(len + nl, nd);
        }
        for (;;) {
            const int s = lit.Decode(b); if (s < 0 || s > 285) return false;
            if (s == 256) break;
            if (s < 256) { if (out.size() >= most) return false; out.push_back(std::uint8_t(s)); continue; }
            const int length = lbase[s - 257] + b.Get(lext[s - 257]);
            const int d = dist.Decode(b); if (d < 0 || d > 29) return false;
            const std::size_t back = std::size_t(dbase[d]) + std::size_t(b.Get(dext[d]));
            if (b.bad || back > out.size() || out.size() + std::size_t(length) > most) return false;
            for (int i = 0; i < length; ++i) out.push_back(out[out.size() - back]);
        }
    }
    return true;
}

// ---------------------------------------------------------------- the game's archives (BTDX, GNRL)
struct Entry { std::uint32_t file = 0, dir = 0, packed = 0, unpacked = 0; std::uint64_t offset = 0; };
// Every name of `wanted` (lower case, backslashes) this archive holds, into `out` (later archives overwrite earlier ones).
inline bool ScanArchive(std::istream& s, const std::set<std::string>& wanted, std::unordered_map<std::string, Entry>& out) {
    unsigned char h[24];
    if (!s.read(reinterpret_cast<char*>(h), 24) || std::memcmp(h, "BTDX", 4) || std::memcmp(h + 8, "GNRL", 4)) return false;
    std::uint32_t version = 0, count = 0; std::uint64_t namesAt = 0;
    std::memcpy(&version, h + 4, 4); std::memcpy(&count, h + 12, 4); std::memcpy(&namesAt, h + 16, 8);
    if (count > 4000000u) return false;
    const std::size_t tableAt = version >= 2 ? 32 : 24;
    std::vector<std::pair<std::uint32_t, std::string>> hits;
    s.seekg(std::streamoff(namesAt));
    std::string name;
    for (std::uint32_t i = 0; i < count; ++i) {
        unsigned char l[2]; if (!s.read(reinterpret_cast<char*>(l), 2)) return false;
        name.resize(std::size_t(l[0]) | (std::size_t(l[1]) << 8));
        if (!name.empty() && !s.read(&name[0], std::streamsize(name.size()))) return false;
        for (char& c : name) c = c == '/' ? '\\' : char(std::tolower(static_cast<unsigned char>(c)));
        if (wanted.count(name)) hits.emplace_back(i, name);
    }
    for (const auto& [i, n] : hits) {
        unsigned char r[36]; s.seekg(std::streamoff(tableAt + std::size_t(i) * 36)); if (!s.read(reinterpret_cast<char*>(r), 36)) return false;
        Entry e; std::memcpy(&e.file, r, 4); std::memcpy(&e.dir, r + 8, 4); std::memcpy(&e.offset, r + 16, 8); std::memcpy(&e.packed, r + 24, 4); std::memcpy(&e.unpacked, r + 28, 4);
        out[n] = e;
    }
    return true;
}

// ---------------------------------------------------------------- a model: the meshes its BSGeometry nodes draw
struct NifPart { std::string mesh; Xf xf; };
struct Nif { std::vector<NifPart> parts; bool collide = false, ok = false; };
inline Nif ReadNif(const std::vector<std::uint8_t>& d) {
    Nif out;
    const std::size_t size = d.size();
    auto u16 = [&](std::size_t at) { std::uint16_t v = 0; if (at + 2 <= size) std::memcpy(&v, d.data() + at, 2); return v; };
    auto u32 = [&](std::size_t at) { std::uint32_t v = 0; if (at + 4 <= size) std::memcpy(&v, d.data() + at, 4); return v; };
    auto f32 = [&](std::size_t at) { float v = 0; if (at + 4 <= size) std::memcpy(&v, d.data() + at, 4); return v; };
    std::vector<std::string> types; std::size_t j = 0;
    for (std::size_t i = 30; i < 400 && i + 2 <= size && types.empty(); ++i) {
        const unsigned n = u16(i); if (!n || n >= 80) continue;
        std::size_t at = i + 2; std::vector<std::string> got;
        for (unsigned k = 0; k < n; ++k) {
            const std::uint32_t len = u32(at); if (!len || len >= 64 || at + 4 + len > size) break;
            std::string s(reinterpret_cast<const char*>(d.data() + at + 4), len); bool clean = false, bad = false;
            for (const char c : s) { if (c == ':' || c == '_') continue; if (!std::isalnum(static_cast<unsigned char>(c))) bad = true; else clean = true; }
            if (bad || !clean) break;
            got.push_back(s); at += 4 + len;
        }
        if (got.size() == n && (got[0].rfind("Ni", 0) == 0 || got[0].rfind("BS", 0) == 0 || got[0].rfind("bhk", 0) == 0)) { types = got; j = at; }
    }
    if (types.empty()) return out;
    std::size_t line = 0; while (line < size && d[line] != '\n') ++line;
    const std::uint32_t nb = u32(line + 10);
    if (!nb || nb > 100000 || j + std::size_t(nb) * 6 + 8 > size) return out;
    const std::size_t ti = j; j += std::size_t(nb) * 2; const std::size_t sizes = j; j += std::size_t(nb) * 4;
    const std::uint32_t strings = u32(j); j += 8;
    for (std::uint32_t k = 0; k < strings; ++k) { if (j + 4 > size) return out; j += 4 + std::size_t(u32(j)); }
    j += 4 + 4 * std::size_t(u32(j));
    struct Block { const std::string* type; std::size_t at, len; int parent; };
    std::vector<Block> blocks;
    for (std::uint32_t k = 0; k < nb; ++k) {
        const std::size_t t = u16(ti + k * 2) & 0x7fff, len = u32(sizes + k * 4);
        if (t >= types.size() || j + len > size) return out;
        blocks.push_back({ &types[t], j, len, -1 }); j += len;
    }
    for (const auto& b : blocks) if (b.type->rfind("bhk", 0) == 0) out.collide = true;
    // The common head of a scene object: its local transform; returns where its own data starts (0: too short).
    auto av = [&](const Block& b, Xf& x) -> std::size_t {
        const std::size_t ne = u32(b.at + 4); std::size_t at = 8 + 4 * ne + 4;
        if (at + 4 + 12 + 36 + 8 > b.len) return 0;
        at += 4;
        for (int i = 0; i < 3; ++i) x.t[i] = f32(b.at + at + 4 * i); at += 12;
        for (int i = 0; i < 9; ++i) x.m[i] = f32(b.at + at + 4 * i); at += 36;
        const float s = f32(b.at + at); at += 8;
        for (float& v : x.m) v *= s;
        return at;
    };
    for (std::size_t k = 0; k < blocks.size(); ++k) {
        const std::string& t = *blocks[k].type;
        if (t.size() < 4 || t.compare(t.size() - 4, 4, "Node") || t == "BSWeakReferenceNode") continue;
        Xf x; const std::size_t at = av(blocks[k], x); if (!at || at + 4 > blocks[k].len) continue;
        const std::uint32_t n = u32(blocks[k].at + at);
        if (n > nb || at + 4 + 4 * std::size_t(n) > blocks[k].len) continue;
        for (std::uint32_t c = 0; c < n; ++c) { const std::uint32_t child = u32(blocks[k].at + at + 4 + 4 * c); if (child < nb) blocks[child].parent = int(k); }
    }
    for (std::size_t k = 0; k < blocks.size(); ++k) {
        const Block& b = blocks[k]; if (*b.type != "BSGeometry") continue;
        Xf x; std::size_t at = av(b, x); if (!at) continue;
        at += 16 + 24 + 12;
        std::string path;
        for (int lod = 0; lod < 4 && at < b.len; ++lod) {
            const bool has = d[b.at + at] != 0; ++at; if (!has) continue;
            if (at + 16 > b.len) break;
            const std::uint32_t len = u32(b.at + at + 12); at += 16;
            if (len && len < 512 && at + len <= b.len) {
                path = Lower(std::string(reinterpret_cast<const char*>(d.data() + b.at + at), len));
                for (char& c : path) if (c == '/') c = '\\';
                path = "geometries\\" + path + ".mesh";
            }
            break;
        }
        if (path.empty()) continue;
        int c = int(k);
        for (int guard = 0; guard < 32 && blocks[std::size_t(c)].parent >= 0; ++guard) {
            c = blocks[std::size_t(c)].parent; Xf up; if (av(blocks[std::size_t(c)], up)) x = roadshapes::Compose(up, x);
        }
        out.parts.push_back({ path, x });
    }
    out.ok = true;
    return out;
}

// ---------------------------------------------------------------- what was learned (a roadshapes::Data: one "world" frame a world)
inline int MeshIndex(roadshapes::Data& d, std::uint32_t dir, std::uint32_t file, const std::string& path) {
    for (std::size_t i = 0; i < d.meshes.size(); ++i) if (d.meshes[i].dir == dir && d.meshes[i].file == file) return int(i);
    d.meshes.push_back({ dir, file, path }); return int(d.meshes.size()) - 1;
}
inline bool SameParts(const std::vector<roadshapes::Part>& a, const std::vector<roadshapes::Part>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) if (a[i].mesh != b[i].mesh || !SameTurn(a[i].xf, b[i].xf, 1e-3) || !SameSpot(a[i].xf.t, b[i].xf.t, 1e-2)) return false;
    return true;
}
// Base `from` of `src` as a base of `d` (its meshes too); an equal one already there is used.
inline int TakeBase(roadshapes::Data& d, const roadshapes::Data& src, int from) {
    const roadshapes::Base& b = src.bases[std::size_t(from)];
    roadshapes::Base copy; copy.name = b.name;
    for (const auto& p : b.parts) { const auto& m = src.meshes[std::size_t(p.mesh)]; copy.parts.push_back({ MeshIndex(d, m.dir, m.file, m.path), p.xf }); }
    for (std::size_t i = 0; i < d.bases.size(); ++i) if (d.bases[i].name == copy.name && SameParts(d.bases[i].parts, copy.parts)) return int(i);
    d.bases.push_back(std::move(copy)); return int(d.bases.size()) - 1;
}
inline roadshapes::Frame& WorldFrame(roadshapes::Data& d, const std::string& world) {
    for (auto& f : d.frames) if (f.world == world) return f;
    roadshapes::Frame f; f.city = "learned"; f.world = world; d.frames.push_back(std::move(f)); return d.frames.back();
}
struct Change { std::vector<roadshapes::Place> added; int removed = 0; };
// The game's current answer for one cell replaces what was learned there before (replace, not layer).
inline Change ReplaceCell(roadshapes::Frame& f, int cx, int cy, const std::vector<roadshapes::Place>& now) {
    Change change;
    std::vector<roadshapes::Place> keep, old;
    for (const auto& p : f.places) (CellOf(p.xf.t[0]) == cx && CellOf(p.xf.t[1]) == cy ? old : keep).push_back(p);
    auto same = [](const roadshapes::Place& a, const roadshapes::Place& b) { return a.base == b.base && SameSpot(a.xf.t, b.xf.t) && SameTurn(a.xf, b.xf); };
    std::vector<char> found(old.size(), 0);
    for (const auto& p : now) {
        bool had = false;
        for (std::size_t i = 0; i < old.size() && !had; ++i) if (!found[i] && same(old[i], p)) { found[i] = 1; had = true; keep.push_back(old[i]); }
        for (std::size_t i = 0; i < keep.size() && !had; ++i) had = same(keep[i], p);  // one piece once, whichever cell lists it
        if (!had) { keep.push_back(p); change.added.push_back(p); }
    }
    for (const char f1 : found) if (!f1) ++change.removed;
    f.places = std::move(keep);
    return change;
}
inline void Write(std::ostream& s, const roadshapes::Data& d) {
    s << "# FVO road shapes v1: learned from the game at run time (mesh ids and placements only)\n" << std::setprecision(9);
    auto xf = [&](const Xf& x) { for (const float v : x.m) s << ' ' << v; for (const float v : x.t) s << ' ' << v; s << '\n'; };
    for (std::size_t i = 0; i < d.meshes.size(); ++i)
        s << "mesh " << std::dec << i << ' ' << std::hex << d.meshes[i].dir << ' ' << d.meshes[i].file << std::dec << ' ' << d.meshes[i].path << '\n';
    for (std::size_t i = 0; i < d.bases.size(); ++i) {
        s << "base " << i << ' ' << d.bases[i].parts.size() << ' ' << Token(d.bases[i].name) << '\n';
        for (const auto& p : d.bases[i].parts) { s << "part " << p.mesh; xf(p.xf); }
    }
    for (const auto& f : d.frames) {
        s << "frame " << f.city << " world " << f.world << " 0 0 0\n";
        for (const auto& p : f.places) { s << "p " << p.base; xf(p.xf); }
    }
}
}
