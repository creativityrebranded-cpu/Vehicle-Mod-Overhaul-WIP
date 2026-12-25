// worldclass.h: class and context of a ray hit (world truth, Build A). Cases from the 11:38 run.
#include "worldclass.h"
#include <cstdio>
using namespace worldclass;
static int failed = 0;
static void Check(bool ok, const char* what) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", what); if (!ok) ++failed; }
int main() {
    Hit ground; ground.layer = 17; ground.owner = 0; ground.haveNormal = true; ground.up = 0; ground.z = 101.23; ground.haveFloor = true; ground.floor = 100.5;
    Check(Classify(ground) == Class::Terrain, "layer 17 with no owner is terrain");
    Hit block; block.layer = 1; block.owner = 0x09006083; block.base = 0x001FA9EE; block.size = 20; block.roadBase = true;
    block.haveNormal = true; block.up = .95; block.z = 100.52; block.haveFloor = true; block.floor = 100.4;
    Check(Classify(block) == Class::Road, "a learned road base is road");
    Hit rock; rock.layer = 1; rock.owner = 0xFF01CEAD; rock.size = 4; rock.haveNormal = true; rock.up = .1; rock.z = 101.4; rock.haveFloor = true; rock.floor = 100;
    Check(Classify(rock) == Class::Loose, "a runtime (FF) owner is a loose object");
    Hit building; building.layer = 1; building.owner = 0x09010947; building.size = 90; building.haveNormal = true; building.up = 0; building.z = 101.3; building.haveFloor = true; building.floor = 100;
    Check(Classify(building) == Class::Structure, "a 90 m static owner is a structure");
    building.knownSolid = true;
    Hit post; post.layer = 1; post.owner = 0x09001234; post.size = 1.5; Check(Classify(post) == Class::Loose, "a small static (1.5 m) is a loose object");
    Hit tree; tree.layer = 9; Check(Classify(tree) == Class::Plant, "layer 9 is a plant");
    Hit wall; wall.layer = 27; Check(Classify(wall) == Class::Barrier, "layer 27 is a barrier");
    Hit odd; odd.layer = -1; odd.owner = 0; Check(Classify(odd) == Class::Unknown, "no layer and no owner is unknown");
    RoadSet<> rs; rs.NoteFloor(0x001FA9EE); rs.NoteFloor(0x001FA9EE); Check(!rs.Has(0x001FA9EE), "road set: two floor hits are not enough");
    rs.NoteFloor(0x001FA9EE); Check(rs.Has(0x001FA9EE), "road set: three floor hits make it road");
    {   // RT-1 (2026-11-18, 11:57 ramp): deck strips (base learned as road) vs wall strips (another base) vs an owner not answered yet.
        Hit deck; deck.layer = 1; deck.owner = 0x06002BA9; deck.base = 0x1FA9EE; deck.size = 20; deck.roadBase = true; deck.haveNormal = true; deck.up = .39;
        deck.haveFloor = true; deck.floor = -140.3; deck.z = -139.27;   // 1.03 m over the measured floor, as at the stall
        Hit wall = deck; wall.owner = 0x06007FFD; wall.base = 0x1FA9EF; wall.roadBase = false; wall.up = 0;
        Hit pending; pending.layer = -1; pending.owner = 0; pending.haveFloor = true; pending.floor = 0; pending.z = 1;
        RoadSet<> rs; for (int i = 0; i < rules::roadLearn; ++i) rs.NoteFloor(0x1FA9EE);
        Check(rs.Has(0x1FA9EE) && !rs.Has(0x1FA9EF), "RT-1: riding on a base learns it as road; the wall's base is not");
    }
    std::printf("worldclass_test: %s\n", failed ? "FAILED" : "ALL PASS");
    return failed ? 1 : 0;
}
