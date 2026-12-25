#pragma once
// Road shapes (World, design section 2; user 2026-12-24): the surface of every road piece's own mesh, placed where the piece stands,
// so a height is known with no collision and no rays. Pure part: the shipped data file (mesh ids and placements, written by
// scripts/extract_road_shapes.py; pieces learned from the game at run time use the same format, roadlearn.h), the per-mesh triangle tree, the 16 m instance grid, the height question and the per-mesh trust
// tally. The game side (loading the meshes through the game) is roadshapes.cpp; offline report tools/road_coverage.cpp; tests
// tests/roadshapes_test.cpp.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <istream>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace roadshapes {
struct Xf { float m[9]{ 1, 0, 0, 0, 1, 0, 0, 0, 1 }; float t[3]{}; };  // out = m * in + t (m carries the scale)
inline Xf Compose(const Xf& a, const Xf& b) {                          // a after b
    Xf r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) r.m[i * 3 + j] = a.m[i * 3] * b.m[j] + a.m[i * 3 + 1] * b.m[3 + j] + a.m[i * 3 + 2] * b.m[6 + j];
        r.t[i] = a.m[i * 3] * b.t[0] + a.m[i * 3 + 1] * b.t[1] + a.m[i * 3 + 2] * b.t[2] + a.t[i];
    }
    return r;
}
inline void Apply(const Xf& x, const float* v, double* out) {
    for (int i = 0; i < 3; ++i) out[i] = double(x.m[i * 3]) * v[0] + double(x.m[i * 3 + 1]) * v[1] + double(x.m[i * 3 + 2]) * v[2] + x.t[i];
}
inline bool Invert(const Xf& x, float* inv) {
    const double a = x.m[0], b = x.m[1], c = x.m[2], d = x.m[3], e = x.m[4], f = x.m[5], g = x.m[6], h = x.m[7], i = x.m[8];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (!(std::fabs(det) > 1e-12)) return false;
    const double r[9] = { (e * i - f * h), (c * h - b * i), (b * f - c * e), (f * g - d * i), (a * i - c * g), (c * d - a * f), (d * h - e * g), (b * g - a * h), (a * e - b * d) };
    for (int k = 0; k < 9; ++k) inv[k] = float(r[k] / det);
    return true;
}

// ---------------------------------------------------------------- one mesh: triangles in its own frame, with a small box tree
class Mesh {
public:
    // points: xyz triples (m); indices: three per triangle. False: a bad index or nothing to keep.
    bool Build(const float* points, std::size_t nPoints, const std::uint16_t* indices, std::size_t nIndices) {
        tris_.clear(); nodes_.clear();
        if (!nPoints || nIndices < 3 || nIndices % 3) return false;
        for (std::size_t k = 0; k < nIndices; ++k) if (indices[k] >= nPoints) return false;
        tris_.resize(nIndices / 3);
        for (std::size_t n = 0; n < tris_.size(); ++n)
            for (int c = 0; c < 3; ++c) for (int q = 0; q < 3; ++q) tris_[n].v[c][q] = points[std::size_t(indices[n * 3 + c]) * 3 + q];
        for (const auto& t : tris_) for (int c = 0; c < 3; ++c) for (int q = 0; q < 3; ++q) if (!std::isfinite(t.v[c][q])) { tris_.clear(); return false; }
        Split(0, std::uint32_t(tris_.size()));
        return true;
    }
    bool Empty() const { return nodes_.empty(); }
    std::size_t Triangles() const { return tris_.size(); }
    void Bounds(float* lo, float* hi) const { for (int q = 0; q < 3; ++q) { lo[q] = nodes_[0].lo[q]; hi[q] = nodes_[0].hi[q]; } }

    // Every triangle the line o + s * d (0 <= s <= reach) crosses: fn(s, the triangle's three corners).
    template <class Fn> void Cross(const float* o, const float* d, double reach, Fn&& fn) const {
        if (nodes_.empty()) return;
        std::uint32_t stack[64]; int n = 0; stack[n++] = 0;
        while (n) {
            const std::uint32_t at = stack[--n]; const Node& node = nodes_[at];
            double s0 = 0, s1 = reach; bool miss = false;
            for (int q = 0; q < 3 && !miss; ++q) {
                if (std::fabs(d[q]) < 1e-9f) miss = o[q] < node.lo[q] - 1e-4f || o[q] > node.hi[q] + 1e-4f;
                else { double a = (node.lo[q] - 1e-4 - o[q]) / d[q], b = (node.hi[q] + 1e-4 - o[q]) / d[q]; if (a > b) std::swap(a, b);
                    s0 = std::max(s0, a); s1 = std::min(s1, b); miss = s0 > s1; }
            }
            if (miss) continue;
            if (!node.count) { if (n + 2 <= 64) { stack[n++] = at + 1; stack[n++] = node.first; } continue; }
            for (std::uint32_t k = node.first; k < node.first + node.count; ++k) {
                const Tri& t = tris_[k];
                double e1[3], e2[3], r[3];
                for (int q = 0; q < 3; ++q) { e1[q] = double(t.v[1][q]) - t.v[0][q]; e2[q] = double(t.v[2][q]) - t.v[0][q]; r[q] = double(o[q]) - t.v[0][q]; }
                const double p[3] = { d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2], d[0] * e2[1] - d[1] * e2[0] };
                const double det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2]; if (std::fabs(det) < 1e-10) continue;
                const double u = (r[0] * p[0] + r[1] * p[1] + r[2] * p[2]) / det; if (u < -1e-5 || u > 1 + 1e-5) continue;
                const double c[3] = { r[1] * e1[2] - r[2] * e1[1], r[2] * e1[0] - r[0] * e1[2], r[0] * e1[1] - r[1] * e1[0] };
                const double v = (d[0] * c[0] + d[1] * c[1] + d[2] * c[2]) / det; if (v < -1e-5 || u + v > 1 + 1e-5) continue;
                const double s = (e2[0] * c[0] + e2[1] * c[1] + e2[2] * c[2]) / det; if (s < 0 || s > reach) continue;
                fn(s, t.v);
            }
        }
    }

private:
    struct Tri { float v[3][3]; };
    struct Node { float lo[3], hi[3]; std::uint32_t first = 0, count = 0; };  // leaf: count triangles; else children at+1 and `first`
    std::vector<Tri> tris_;
    std::vector<Node> nodes_;
    void Split(std::uint32_t first, std::uint32_t count) {
        const std::size_t at = nodes_.size(); nodes_.emplace_back();
        Node node; for (int q = 0; q < 3; ++q) { node.lo[q] = 1e30f; node.hi[q] = -1e30f; }
        for (std::uint32_t k = first; k < first + count; ++k) for (int c = 0; c < 3; ++c) for (int q = 0; q < 3; ++q) { node.lo[q] = std::min(node.lo[q], tris_[k].v[c][q]); node.hi[q] = std::max(node.hi[q], tris_[k].v[c][q]); }
        if (count <= 8) { node.first = first; node.count = count; nodes_[at] = node; return; }
        int axis = 0; for (int q = 1; q < 3; ++q) if (node.hi[q] - node.lo[q] > node.hi[axis] - node.lo[axis]) axis = q;
        const std::uint32_t half = count / 2;
        std::nth_element(tris_.begin() + first, tris_.begin() + first + half, tris_.begin() + first + count,
            [axis](const Tri& a, const Tri& b) { return a.v[0][axis] + a.v[1][axis] + a.v[2][axis] < b.v[0][axis] + b.v[1][axis] + b.v[2][axis]; });
        Split(first, half);
        node.first = std::uint32_t(nodes_.size()); Split(first + half, count - half);
        nodes_[at] = node;
    }
};

// ---------------------------------------------------------------- the data file
struct MeshRef { std::uint32_t dir = 0, file = 0; std::string path; };
struct Part { int mesh = 0; Xf xf; };
struct Base { std::string name; std::vector<Part> parts; };
struct Anchor { std::uint32_t id = 0; float at[3]{}; };
struct Place { int base = 0; Xf xf; };
struct Frame {
    std::string city, world;   // world: the planet world this city is fixed on (empty: found by its anchors)
    float shift[3]{};
    std::vector<Anchor> anchors;
    std::vector<Place> places;  // the city's own coordinates
};
struct Data { std::vector<MeshRef> meshes; std::vector<Base> bases; std::vector<Frame> frames; };

inline bool ReadXf(std::istream& s, Xf& x) {
    for (float& v : x.m) if (!(s >> v) || !std::isfinite(v)) return false;
    for (float& v : x.t) if (!(s >> v) || !std::isfinite(v)) return false;
    return true;
}
// False (with the line in `why`): not this format or a damaged line; nothing of a damaged file is used.
inline bool Parse(std::istream& in, Data& d, std::string& why) {
    std::string line; int number = 0;
    auto bad = [&] { why = "line " + std::to_string(number); d = Data{}; return false; };
    d = Data{};
    if (!std::getline(in, line) || line.rfind("# FVO road shapes v1", 0) != 0) { number = 1; return bad(); }
    ++number;
    int partsLeft = 0;
    while (std::getline(in, line)) {
        ++number;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        std::istringstream s(line); std::string kind; s >> kind;
        if (kind == "mesh") {
            int i = -1; MeshRef m; if (!(s >> i >> std::hex >> m.dir >> m.file >> std::dec) || i != int(d.meshes.size())) return bad();
            s >> m.path; d.meshes.push_back(m);
        } else if (kind == "base") {
            int i = -1; Base b; if (partsLeft || !(s >> i >> partsLeft) || i != int(d.bases.size()) || partsLeft < 0) return bad();
            s >> b.name; d.bases.push_back(b);
        } else if (kind == "part") {
            Part p; if (partsLeft <= 0 || !(s >> p.mesh) || p.mesh < 0 || p.mesh >= int(d.meshes.size()) || !ReadXf(s, p.xf)) return bad();
            d.bases.back().parts.push_back(p); --partsLeft;
        } else if (kind == "frame") {
            Frame f; std::string how; if (!(s >> f.city >> how)) return bad();
            if (how == "world") { if (!(s >> f.world >> f.shift[0] >> f.shift[1] >> f.shift[2])) return bad(); }
            else if (how == "anchor") {
                std::string id;
                while (s >> id) { Anchor a; a.id = std::uint32_t(std::strtoul(id.c_str(), nullptr, 16)); if (!a.id || !(s >> a.at[0] >> a.at[1] >> a.at[2])) return bad(); f.anchors.push_back(a); }
                if (f.anchors.empty()) return bad();
            } else return bad();
            d.frames.push_back(std::move(f));
        } else if (kind == "p") {
            Place p; if (d.frames.empty() || !(s >> p.base) || p.base < 0 || p.base >= int(d.bases.size()) || !ReadXf(s, p.xf)) return bad();
            d.frames.back().places.push_back(p);
        } else return bad();
    }
    if (partsLeft) return bad();
    return true;
}

// ---------------------------------------------------------------- the placed shapes of one world
constexpr double kGrid = 16.0;     // m
constexpr double kUp = 0.6;        // a surface faces up at least this much (about 53 degrees)
constexpr double kAgree = 0.15, kThrough = 0.3, kNear = 1.5;  // m: a ray hit against the shape: agrees / went through it / same level
constexpr int kDoubtFrom = 40;     // rays that went through a mesh before it is judged

struct Hit { double z = 0; float n[3]{ 0, 0, 1 }; int mesh = -1; };

class World {
public:
    void Clear() { insts_.clear(); grid_.clear(); meshes_.clear(); agreed_.clear(); through_.clear(); }
    void Reset(std::size_t meshCount) { Clear(); meshes_.resize(meshCount); agreed_.assign(meshCount, 0); through_.assign(meshCount, 0); }
    // More meshes were learned: room for them, everything placed stays.
    void Grow(std::size_t meshCount) { if (meshCount > meshes_.size()) { meshes_.resize(meshCount); agreed_.resize(meshCount, 0); through_.resize(meshCount, 0); } }
    // A loaded mesh and every place a frame puts it (frame coordinates + shift).
    void Add(int mesh, std::shared_ptr<const Mesh> shape, const Data& d, const std::vector<std::pair<const Frame*, const float*>>& frames) {
        if (mesh < 0 || mesh >= int(meshes_.size()) || !shape || shape->Empty()) return;
        meshes_[std::size_t(mesh)] = shape;
        float lo[3], hi[3]; shape->Bounds(lo, hi);
        for (const auto& [frame, shift] : frames) for (const Place& place : frame->places) for (const Part& part : d.bases[std::size_t(place.base)].parts) {
            if (part.mesh != mesh) continue;
            Inst in; in.xf = Compose(place.xf, part.xf); for (int q = 0; q < 3; ++q) in.xf.t[q] += shift[q];
            in.mesh = mesh;
            if (!Invert(in.xf, in.inv)) continue;
            double mn[3] = { 1e30, 1e30, 1e30 }, mx[3] = { -1e30, -1e30, -1e30 };
            for (int c = 0; c < 8; ++c) { const float v[3] = { c & 1 ? hi[0] : lo[0], c & 2 ? hi[1] : lo[1], c & 4 ? hi[2] : lo[2] }; double w[3]; Apply(in.xf, v, w);
                for (int q = 0; q < 3; ++q) { mn[q] = std::min(mn[q], w[q]); mx[q] = std::max(mx[q], w[q]); } }
            if (mx[0] - mn[0] > 2000 || mx[1] - mn[1] > 2000) continue;
            for (int q = 0; q < 3; ++q) { in.lo[q] = float(mn[q] - 1e-3); in.hi[q] = float(mx[q] + 1e-3); }
            const auto index = std::uint32_t(insts_.size()); insts_.push_back(in);
            for (int gx = int(std::floor(mn[0] / kGrid)); gx <= int(std::floor(mx[0] / kGrid)); ++gx)
                for (int gy = int(std::floor(mn[1] / kGrid)); gy <= int(std::floor(mx[1] / kGrid)); ++gy) grid_[Key(gx, gy)].push_back(index);
        }
    }
    std::size_t Instances() const { return insts_.size(); }
    // The up-facing surface at (x, y) nearest zRef, within `window`. Distrusted meshes do not answer.
    bool Height(double x, double y, double zRef, double window, Hit& out) const {
        bool found = false; double best = window + 1e-9;
        Each(x, y, zRef, window, [&](double z, const double* n, int mesh) {
            if (Doubted(mesh) || std::fabs(z - zRef) > best || (found && std::fabs(z - zRef) >= best)) return;
            best = std::fabs(z - zRef); found = true; out.z = z; out.mesh = mesh; for (int q = 0; q < 3; ++q) out.n[q] = float(n[q]);
        });
        return found;
    }
    // A measured ground hit (a down ray): does the shape at this spot agree, or did the ray go through it? Returns the mesh that
    // has just become distrusted, else -1.
    int Note(double x, double y, double z) {
        bool have = false; double at = 0, best = kNear; int mesh = -1;
        Each(x, y, z, kNear, [&](double h, const double*, int m) { if (std::fabs(h - z) < best) { best = std::fabs(h - z); at = h; mesh = m; have = true; } });
        if (!have) return -1;
        const bool before = Doubted(mesh);
        if (std::fabs(at - z) <= kAgree) ++agreed_[std::size_t(mesh)];
        else if (at - z > kThrough) ++through_[std::size_t(mesh)];
        return !before && Doubted(mesh) ? mesh : -1;
    }
    bool Doubted(int mesh) const { return through_[std::size_t(mesh)] >= kDoubtFrom && through_[std::size_t(mesh)] * 3 > agreed_[std::size_t(mesh)]; }
    int Agreed(int mesh) const { return agreed_[std::size_t(mesh)]; }
    int Through(int mesh) const { return through_[std::size_t(mesh)]; }

private:
    struct Inst { Xf xf; float inv[9]; float lo[3], hi[3]; int mesh; };
    static std::uint64_t Key(int x, int y) { return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint32_t(y); }
    std::vector<Inst> insts_;
    std::unordered_map<std::uint64_t, std::vector<std::uint32_t>> grid_;
    std::vector<std::shared_ptr<const Mesh>> meshes_;
    std::vector<int> agreed_, through_;

    // fn(height, world normal, mesh) for every up-facing triangle over (x, y) within zRef +- window.
    template <class Fn> void Each(double x, double y, double zRef, double window, Fn&& fn) const {
        const auto it = grid_.find(Key(int(std::floor(x / kGrid)), int(std::floor(y / kGrid)))); if (it == grid_.end()) return;
        for (const std::uint32_t index : it->second) {
            const Inst& in = insts_[index];
            if (x < in.lo[0] || x > in.hi[0] || y < in.lo[1] || y > in.hi[1] || zRef - window > in.hi[2] || zRef + window < in.lo[2]) continue;
            const double top = zRef + window, r[3] = { x - in.xf.t[0], y - in.xf.t[1], top - in.xf.t[2] };
            float o[3], dir[3];
            for (int q = 0; q < 3; ++q) { o[q] = float(in.inv[q * 3] * r[0] + in.inv[q * 3 + 1] * r[1] + in.inv[q * 3 + 2] * r[2]); dir[q] = -in.inv[q * 3 + 2]; }
            meshes_[std::size_t(in.mesh)]->Cross(o, dir, window * 2, [&](double s, const float (&v)[3][3]) {
                double a[3], b[3], c[3]; Apply(in.xf, v[0], a); Apply(in.xf, v[1], b); Apply(in.xf, v[2], c);
                double n[3] = { (b[1] - a[1]) * (c[2] - a[2]) - (b[2] - a[2]) * (c[1] - a[1]), (b[2] - a[2]) * (c[0] - a[0]) - (b[0] - a[0]) * (c[2] - a[2]), (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]) };
                const double len = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]); if (len < 1e-9 || n[2] < kUp * len) return;
                for (double& q : n) q /= len;
                fn(top - s, n, in.mesh);
            });
        }
    }
};
}
