// Road shapes (roadshapes.h): the data file, a placed and tilted mesh's height and normal, levels, undersides, and the trust tally.
#include "roadshapes.h"
#include <cstdio>
#include <sstream>

namespace {
int fails = 0, checks = 0;
void Check(bool ok, const char* what) { ++checks; if (!ok) { ++fails; std::printf("FAIL %s\n", what); } }
bool Near(double a, double b, double t = 1e-3) { return std::fabs(a - b) <= t; }
}

int main() {
    using namespace roadshapes;
    // A slab 20 x 4 x 1: top face at +0.5 (faces up), bottom at -0.5 (faces down), each in 16 strips so the box tree splits.
    std::vector<float> p; std::vector<std::uint16_t> idx;
    auto quad = [&](float x0, float x1, float z, bool up) {
        const auto b = std::uint16_t(p.size() / 3);
        for (const float v : { x0, -2.f, z, x1, -2.f, z, x1, 2.f, z, x0, 2.f, z }) p.push_back(v);
        const int a[6] = { 0, 1, 2, 0, 2, 3 }, c[6] = { 0, 2, 1, 0, 3, 2 };
        for (int k = 0; k < 6; ++k) idx.push_back(std::uint16_t(b + (up ? a[k] : c[k])));
    };
    for (int s = 0; s < 16; ++s) { const float x0 = -10 + s * 1.25f; quad(x0, x0 + 1.25f, .5f, true); quad(x0, x0 + 1.25f, -.5f, false); }
    auto mesh = std::make_shared<Mesh>();
    Check(mesh->Build(p.data(), p.size() / 3, idx.data(), idx.size()) && mesh->Triangles() == 64, "mesh built");
    { Mesh bad; const std::uint16_t wrong[3] = { 0, 1, 5000 }; Check(!bad.Build(p.data(), p.size() / 3, wrong, 3), "bad index refused"); }

    const std::string file =
        "# FVO road shapes v1\n"
        "mesh 0 0000000a 0000000b geometries\\a\\b.mesh\n"
        "base 0 1 Slab\n"
        "part 0 1 0 0 0 1 0 0 0 1 0 0 0\n"
        "frame fixed world TestWorld 100 200 -10\n"
        "p 0 1 0 0 0 1 0 0 0 1 0 0 20\n"                                                   // flat at z 20
        "p 0 1 0 0 0 1 0 0 0 1 0 0 30\n"                                                   // a deck 10 m over it
        "p 0 0 -1 0 1 0 0 0 0 1 50 0 20\n"                                                 // turned a quarter
        "p 0 0.980067 0 -0.198669 0 1 0 0.198669 0 0.980067 100 0 20\n"                    // a ramp, rising with x
        "frame other anchor 0001 1 2 3 0002 4 5 6\n";
    Data d; std::string why; std::istringstream in(file);
    Check(Parse(in, d, why), "file parsed");
    Check(d.meshes.size() == 1 && d.meshes[0].dir == 10 && d.meshes[0].file == 11 && d.bases.size() == 1 && d.frames.size() == 2, "contents");
    Check(d.frames[0].world == "TestWorld" && d.frames[0].places.size() == 4 && d.frames[1].anchors.size() == 2, "frames");
    { Data e; std::istringstream damaged(file + "p 9 1 0 0 0 1 0 0 0 1 0 0 0\n"); Check(!Parse(damaged, e, why) && e.meshes.empty(), "damaged file gives nothing"); }
    { Data e; std::istringstream other("something else\n"); Check(!Parse(other, e, why), "other format refused"); }

    World w; w.Reset(d.meshes.size());
    w.Add(0, mesh, d, { { &d.frames[0], d.frames[0].shift } });
    Check(w.Instances() == 4, "four placed");
    Hit h;
    Check(w.Height(105, 201, 10, 4.5, h) && Near(h.z, 10.5) && Near(h.n[2], 1), "flat top, shifted");
    Check(w.Height(105, 201, 21, 4.5, h) && Near(h.z, 20.5), "upper deck chosen by the asked level");
    Check(!w.Height(105, 201, 15.5, 4.0, h), "underside is not a road");
    Check(!w.Height(105, 204, 10, 4.5, h), "beside the slab");
    Check(w.Height(150, 208, 10, 4.5, h) && Near(h.z, 10.5) && !w.Height(158, 200, 10, 4.5, h), "turned slab");
    Check(w.Height(205, 200, 11, 4.5, h) && Near(h.z, 20 + .198669 * 5 / .980067 + .5 / .980067 - 10, .01) && Near(h.n[0], -.198669, .01), "ramp height and tilt");

    // Trust: agreement keeps a mesh; rays going through it beyond a third of the agreements drop it.
    for (int i = 0; i < 200; ++i) w.Note(105, 201, 10.5);
    for (int i = 0; i < 60; ++i) w.Note(105, 201, 9.8);
    Check(!w.Doubted(0) && w.Agreed(0) == 200 && w.Through(0) == 60, "mostly agreed: kept");
    w.Note(105, 201, 11.6);
    Check(w.Through(0) == 60, "a hit above (a car roof) is not against it");
    int told = 0; for (int i = 0; i < 20; ++i) if (w.Note(105, 201, 9.8) == 0) ++told;
    Check(told == 1 && w.Doubted(0) && !w.Height(105, 201, 10, 4.5, h), "rays through it: distrusted once, then silent");

    std::printf("roadshapes_test: %d/%d %s\n", checks - fails, checks, fails ? "FAILED" : "ALL PASS");
    return fails ? 1 : 0;
}
