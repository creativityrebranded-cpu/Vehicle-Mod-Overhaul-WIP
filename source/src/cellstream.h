#pragma once
#include <array>
#include <cstdint>
namespace cellstream {
struct Key {
    unsigned world=0;
    int x=0,y=0;
    bool operator==(const Key&) const = default;
};
enum class Decision { Observe, Submit, Refuse };
// Main loading step only. A deadline ends interest, never establishes readiness.
class Coordinator {
    struct Entry { Key key{}; std::uint64_t since=0; bool closed=false; bool submitted=false; };
    std::array<Entry,256> seen{};
    unsigned count=0;
    int active=-1;
    bool paused=false;
    unsigned missed=0;
    std::uint64_t epoch=0;
public:
    // A slow submission ends native speculation for this cover. A missing receipt closes only that cell; after
    // kMissedLimit of them the cover stops too (2026-12-23 run: one timeout left 28 of 34 route positions unplaced).
    // This cannot interrupt a wait inside the engine.
    void Submitted(std::uint64_t cost){ if(cost>=16)paused=true; }
    static constexpr unsigned kMissedLimit=3;
    unsigned Missed() const {return missed;}
    bool Paused() const {return paused;}
    void Begin(std::uint64_t generation, std::uint64_t now) {
        if(epoch!=generation){count=0;active=-1;paused=false;missed=0;epoch=generation;}
        if(active>=0 && now-seen[active].since>=1000){if(++missed>=kMissedLimit)paused=true;Finish(seen[active].key);}
    }
    void Finish(Key key) {
        for(unsigned i=0;i<count;++i)if(seen[i].key==key){
            seen[i].closed=true;
            if(active==int(i))active=-1;
            return;
        }
    }
    Decision Miss(Key key, std::uint64_t now, bool native) {
        if(!key.world||key.x < -32768||key.x>32767||key.y < -32768||key.y>32767)return Decision::Refuse;
        for(unsigned i=0;i<count;++i)if(seen[i].key==key){
            const auto& e=seen[i];
            return e.closed||now-e.since>=(e.submitted?1000u:250u)?Decision::Refuse:Decision::Observe;
        }
        if(count==seen.size())return Decision::Refuse;
        native=native&&!paused;
        if(native&&active>=0)return Decision::Observe;
        seen[count]={key,now,false,native};
        if(native)active=int(count);
        ++count;
        return native?Decision::Submit:Decision::Observe;
    }
};
}
