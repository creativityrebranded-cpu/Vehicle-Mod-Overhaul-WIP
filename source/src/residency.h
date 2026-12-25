#pragma once
#include <cstdint>
#include <cmath>
namespace residency {
enum class State { Refused, Near, Root, Pending, Resident, Wait, Enter };
struct Facts {
    bool held=false, current=false, sameWorld=false, compatible=false, liveBody=false, rail=false;
    bool model=false, pending=false, member=false, farReady=false, parentActive=false;
    bool covered=false, pressure=false;
    double distance=0,edge=0;
    bool offGrid=false;  // outside the attached cells: the game will drop it
};
// Exterior cells are 100 m and uGridsToLoad is 5: cells more than two away from the player's are not kept attached.
inline bool OffGrid(double x,double y,double px,double py){
    return std::fabs(std::floor(x/100.0)-std::floor(px/100.0))>2||std::fabs(std::floor(y/100.0)-std::floor(py/100.0))>2;
}
inline State Decide(const Facts& f){
    if(!f.held||!f.current||!f.sameWorld||!f.compatible||f.liveBody||f.rail)return State::Refused;
    // Behind a cover, a car outside the attached cells goes to its lasting home now, model or not: left where it is,
    // the game drops its model just after the cover closes and it pops back when the far cell takes it (2026-12-24).
    if(f.covered&&f.offGrid&&!f.member&&!f.pending)return f.farReady&&!f.pressure?State::Enter:State::Wait;
    if(f.model)return State::Root;
    if(f.pending)return State::Pending;
    if(f.member)return State::Resident;
    if(!std::isfinite(f.distance)||!std::isfinite(f.edge)||f.edge<120||
       f.distance<f.edge||(!f.covered&&f.distance<=350.))return State::Near;
    if(f.parentActive||!f.farReady||f.pressure)return State::Wait;
    return State::Enter;
}
inline bool CanQueue(unsigned flags,unsigned extra,unsigned kind){
    return (flags&0x10408u)==0x10408u&&!(flags&0x820u)&&!(extra&4)&&kind!=0x4b;
}
inline bool Attached(unsigned state){return state==9||state==10;}
inline bool SameBirth(std::uint64_t ticket,std::uint64_t live,unsigned expected,unsigned actual){
    return ticket&&ticket==live&&expected&&actual==expected;
}
}
