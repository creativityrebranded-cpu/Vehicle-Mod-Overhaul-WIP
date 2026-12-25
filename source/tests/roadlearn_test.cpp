// Road pieces learned from the game (roadlearn.h): the naming rule, route cells, a reference's turn, zlib, the archive names, a
// model's mesh list, and the learned file read back by the road-shapes reader.
#include "roadlearn.h"
#include <cstdio>
#include <sstream>

namespace {
int fails = 0, checks = 0;
void Check(bool ok, const char* what) { ++checks; if (!ok) { ++fails; std::printf("FAIL %s\n", what); } }
bool Near(double a, double b, double t = 1e-3) { return std::fabs(a - b) <= t; }
const std::uint8_t kDynamic[] = { 120,218,109,144,89,14,194,48,12,68,255,125,138,28,129,125,57,14,180,149,64,130,86,42,32,249,248,240,6,185,38,21,31,78,236,140,61,51,78,243,26,207,139,229,106,189,217,238,246,135,227,189,123,92,204,159,215,91,55,14,167,214,75,34,205,167,143,240,124,202,204,251,110,232,153,165,131,59,33,16,184,224,4,33,47,58,52,20,225,82,14,97,10,135,171,128,233,168,25,173,46,105,53,145,138,38,65,8,197,83,200,8,215,118,82,10,211,26,12,35,97,129,152,41,205,126,99,218,36,168,19,230,149,22,185,47,161,97,102,164,211,202,245,14,181,233,31,213,88,240,251,23,127,237,88,184,125,3,180,19,150,133 };
const std::string kDynamicText = "curb0123456789mesh\nxtileroadx 0123456789curbcurbx01234567890123456789xneonmeshcurbmesh0123456789neonroadtilemeshroad road xneonneonneonxmesh\ntileroadmeshxcurb neon neon0123456789neon\n0123456789neoncurb\nroad mesh\n0123456789tilecurb  tiletilexxtile\ntileneonmeshroad neonneontileroadroadneon\n0123456789 0123456789curbroad roadtiletile0123456789roadcurbneon  meshroad\n\n\nmeshneonneonx0123456789neon0123456789tile0123456789 neoncurb neon 0123456789 0123456789\nroadneon";
const std::uint8_t kFixed[] = { 120,1,43,202,79,76,81,40,130,17,0,39,89,5,51 };
const std::uint8_t kStored[] = { 120,1,1,6,0,249,255,115,116,111,114,101,100,9,60,2,146 };

struct P { double x, y, z; };
void U16(std::vector<std::uint8_t>& d, unsigned v) { d.push_back(std::uint8_t(v)); d.push_back(std::uint8_t(v >> 8)); }
void U32(std::vector<std::uint8_t>& d, std::uint32_t v) { U16(d, v & 0xffff); U16(d, v >> 16); }
void F32(std::vector<std::uint8_t>& d, float v) { std::uint32_t u; std::memcpy(&u, &v, 4); U32(d, u); }
void Str(std::vector<std::uint8_t>& d, const std::string& s) { U32(d, std::uint32_t(s.size())); d.insert(d.end(), s.begin(), s.end()); }
// The head of a scene object: no name, no extra data, a translation, identity rotation times `scale`.
std::vector<std::uint8_t> Head(float x, float y, float z, float scale) {
    std::vector<std::uint8_t> b; U32(b, 0); U32(b, 0); U32(b, 0xffffffff); U32(b, 14); F32(b, x); F32(b, y); F32(b, z);
    for (int i = 0; i < 9; ++i) F32(b, i % 4 == 0 ? 1.f : 0.f);
    F32(b, scale); U32(b, 0xffffffff); return b;
}
std::vector<std::uint8_t> MakeNif() {
    std::vector<std::uint8_t> node = Head(1, 0, 0, 2); U32(node, 1); U32(node, 1);
    std::vector<std::uint8_t> geo = Head(0, 3, 0, 1); geo.insert(geo.end(), 16 + 24 + 12, 0);
    const std::string mesh = "ABC/def"; geo.push_back(1); U32(geo, 0); U32(geo, 0); U32(geo, 0); Str(geo, mesh);
    std::vector<std::uint8_t> d; const std::string magic = "Gamebryo File Format, Version 20.2.0.7\n"; d.insert(d.end(), magic.begin(), magic.end());
    U32(d, 0x14020007); d.push_back(1); U32(d, 12); U32(d, 2);  // version, endian, user version, blocks
    U32(d, 172); U32(d, 0);
    U16(d, 3); Str(d, "NiNode"); Str(d, "BSGeometry"); Str(d, "bhkNPCollisionObject");
    U16(d, 0); U16(d, 1); U32(d, std::uint32_t(node.size())); U32(d, std::uint32_t(geo.size()));
    U32(d, 0); U32(d, 0); U32(d, 0);  // no strings, no groups
    d.insert(d.end(), node.begin(), node.end()); d.insert(d.end(), geo.begin(), geo.end());
    return d;
}
}

int main() {
    using namespace roadlearn;
    Check(RoadName("CityRoadStraight01") && RoadName("akila_SIDEWALK_A") && !RoadName("RoadSign01") && !RoadName("RockCliff") && Undrawn("RoadDecal"), "naming rule");
    Check(Stem("meshes\\a\\Road01.nif") == "Road01" && ModelPath("Set/Road.NIF") == "meshes\\set\\road.nif" && Token("a b") == "a_b", "model names");
    {
        std::vector<Cell> core, ring; std::unordered_set<std::uint64_t> seen;
        RouteCells(std::vector<P>{ { -50, 50, 0 }, { 250, 50, 0 } }, false, core, ring, seen);
        Check(core.size() == 4 && core.front().x == -1 && core.back().x == 2 && ring.size() == 6 * 3 - 4, "route cells: along the line, then round it");
    }
    {
        const float rot[3] = { 0, 0, 1.5707963f }, pos[3] = { 10, 20, 30 }, v[3] = { 1, 0, 0 }; double w[3];
        roadshapes::Apply(RefXf(rot, 2.0, pos), v, w);
        Check(Near(w[0], 10) && Near(w[1], 18) && Near(w[2], 30), "a turned, scaled reference (heading: +x goes to -y)");
    }
    {
        std::vector<std::uint8_t> out;
        Check(Inflate(kDynamic, sizeof kDynamic, out, 1 << 20) && std::string(out.begin(), out.end()) == kDynamicText, "zlib dynamic block");
        Check(Inflate(kFixed, sizeof kFixed, out, 1 << 20) && std::string(out.begin(), out.end()) == "road road road", "zlib fixed block with a repeat");
        Check(Inflate(kStored, sizeof kStored, out, 1 << 20) && std::string(out.begin(), out.end()) == "stored", "zlib stored block");
        Check(!Inflate(kDynamic, sizeof kDynamic / 2, out, 1 << 20) && !Inflate(kDynamic, sizeof kDynamic, out, 10), "cut short or over the size refused");
    }
    {
        std::vector<std::uint8_t> a = { 'B', 'T', 'D', 'X' }; U32(a, 2); a.insert(a.end(), { 'G', 'N', 'R', 'L' }); U32(a, 2);
        const std::size_t namesAt = 32 + 2 * 36; U32(a, std::uint32_t(namesAt)); U32(a, 0); U32(a, 1); U32(a, 0);
        for (std::uint32_t i = 0; i < 2; ++i) { U32(a, 100 + i); U32(a, 0); U32(a, 200 + i); U32(a, 0); U32(a, 500 + i); U32(a, 0); U32(a, 0); U32(a, 7 + i); U32(a, 0xBAADF00D); }
        for (const std::string n : { "Meshes/One.nif", "geometries\\two.mesh" }) { U16(a, unsigned(n.size())); a.insert(a.end(), n.begin(), n.end()); }
        std::istringstream s(std::string(a.begin(), a.end())); std::unordered_map<std::string, Entry> found;
        Check(ScanArchive(s, { "geometries\\two.mesh", "meshes\\one.nif" }, found) && found.size() == 2, "archive names");
        const Entry e = found["geometries\\two.mesh"];
        Check(e.file == 101 && e.dir == 201 && e.offset == 501 && e.packed == 0 && e.unpacked == 8, "archive entry");
    }
    {
        const Nif n = ReadNif(MakeNif());
        Check(n.ok && n.collide == false && n.parts.size() == 1 && n.parts[0].mesh == "geometries\\abc\\def.mesh", "model mesh list");
        Check(n.parts.size() == 1 && Near(n.parts[0].xf.t[0], 1) && Near(n.parts[0].xf.t[1], 6) && Near(n.parts[0].xf.m[0], 2), "parent node composed");
        Check(!ReadNif(std::vector<std::uint8_t>(500, 7)).ok, "not a model refused");
    }
    {
        roadshapes::Data d, other;
        other.meshes.push_back({ 0xa, 0xb, "geometries\\a.mesh" });
        other.bases.push_back({ "Road A", { { 0, {} } } });
        const int base = TakeBase(d, other, 0);
        Check(base == 0 && TakeBase(d, other, 0) == 0 && d.meshes.size() == 1 && d.bases.size() == 1, "a base is taken once");
        const float rot[3] = { 0, 0, .5f }, p1[3] = { 1010, -2020, 3 }, p2[3] = { 1030, -2020, 3 };
        roadshapes::Place a{ base, RefXf(rot, 1, p1) }, b{ base, RefXf(rot, 1, p2) };
        auto& f = WorldFrame(d, "SomeWorld");
        Change c = ReplaceCell(f, 10, -21, { a, b });
        Check(c.added.size() == 2 && !c.removed && f.places.size() == 2, "a cell learned");
        c = ReplaceCell(f, 10, -21, { a, b });
        Check(c.added.empty() && !c.removed && f.places.size() == 2, "the same answer changes nothing");
        c = ReplaceCell(f, 10, -21, { b });
        Check(c.added.empty() && c.removed == 1 && f.places.size() == 1, "a piece no longer there is dropped");
        c = ReplaceCell(f, 0, 0, { b });
        Check(c.added.empty() && f.places.size() == 1, "one piece once, whichever cell lists it");
        std::stringstream s; Write(s, d); roadshapes::Data back; std::string why;
        Check(roadshapes::Parse(s, back, why), "the learned file reads back");
        Check(back.meshes.size() == 1 && back.meshes[0].dir == 0xa && back.meshes[0].file == 0xb && back.bases.size() == 1 && back.bases[0].name == "Road_A"
            && back.frames.size() == 1 && back.frames[0].world == "SomeWorld" && back.frames[0].places.size() == 1 && SameSpot(back.frames[0].places[0].xf.t, p2, 1e-3), "what was written is what is read");
    }
    {
        roadshapes::World w; w.Reset(1); w.Grow(3);
        Check(!w.Doubted(2) && w.Agreed(2) == 0, "room for learned meshes");
    }
    std::printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
