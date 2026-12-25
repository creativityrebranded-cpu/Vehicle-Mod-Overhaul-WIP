#pragma once
#include <cstdint>
#include <cmath>
#include <atomic>
namespace pairpass {
using Ptr=std::uintptr_t;
using Time=std::uint64_t;
// Native write+0xD8. Starfield 1.16.244 FUN_143084010 reads BOTH optional pointers at native width.
using SetMotion=void (*)(Ptr,std::uint32_t,std::uint32_t,int,int,std::uint32_t*,std::int16_t*);
inline void Convert(Ptr write,unsigned body){
    auto fn=reinterpret_cast<SetMotion>((*reinterpret_cast<void***>(write))[0xd8/8]);
    fn(write,body,2,0,0,nullptr,nullptr);
}
struct Body {Ptr instance{},read{},write{};unsigned id{};
    explicit operator bool()const{return instance&&read&&write&&(id&0xffffff)!=0xffffff;}
    bool operator==(const Body&)const=default;
};
struct Scene {Ptr root{},parent{};unsigned geometry{},registered{},culled{},eligible{};
    bool unknown{};double drift{};
    bool Ready()const{return root&&parent&&eligible&&!unknown&&std::isfinite(drift)&&drift<=4.;}
};
// Hash collisions can only reject a stale command. Never store engine pointers here.
inline std::atomic<Time> revisions[4096]{};
inline Time Revision(unsigned id){return revisions[id%4096].load();}
inline void Revoke(unsigned id){++revisions[id%4096];}
struct SeatKey {
    Ptr actor{},carrier{},component{}; Time generation{};unsigned placement{};Time revision{};Ptr instance{};
    bool operator==(const SeatKey&)const=default;
    bool Current(const SeatKey& b)const{return actor&&carrier&&generation&&*this==b;}
};
// Identity is scoped to a shared pass. No engine pointers are dereferenced here.
struct Recovery {
    std::atomic<bool> current{true};
    std::atomic<unsigned> attempts{};
    unsigned driver{},placement{};Time revision{};
    bool Claim(){
        return current.load()&&attempts.fetch_add(1)<3;
    }
};
inline bool Recoverable(bool born,bool held,bool live,bool moving,bool identified,bool owns,bool player){
    return !live&&!moving&&!player&&identified&&owns&&(born||!held);
}
inline bool Supported(unsigned wheels,unsigned touching,double up){
    return wheels>=3&&touching>=3&&touching<=wheels&&up>.75&&up<=1.01;
}
struct Trial {
    Time started{},until{},cooldown{},progressAt{};
    Ptr instance{};unsigned body{},driver{};double x{},y{};
    bool Update(Time now,bool ready,bool safe,bool rail,Ptr inst,unsigned b,unsigned d,double px,double py){
        if(started){
            if(!safe||inst!=instance||body!=b||driver!=d||now<started||now>until||
                (now-progressAt>=900&&std::hypot(px-x,py-y)<.75)){
                started=0;cooldown=now+5000;return false;
            }
            if(std::hypot(px-x,py-y)>=.75){progressAt=now;x=px;y=py;}
            if(ready)until=now+400;
            return true;
        }
        if(!safe||!ready||!rail||now<cooldown||!inst||!b||!d)return false;
        started=progressAt=now;until=now+400;instance=inst;body=b;driver=d;x=px;y=py;
        return true;
    }
};
}
