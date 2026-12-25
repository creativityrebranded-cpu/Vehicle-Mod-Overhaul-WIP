#pragma once
#ifndef FVO_RELEASE
#include <cstdint>
#include <cmath>
#include "cellgrid.h"
#include "pairpass.h"

// Diagnostic only. The unified owner can accept an early physical handoff under FVO_STREAM_TRIAL.
namespace roadtrial {
using Ptr=std::uintptr_t;
using Time=std::uint64_t;
struct Point { double x{},y{},z{}; };
inline bool Valid(Point p){
    return cellgrid::Valid(float(p.x),float(p.y)) && std::isfinite(p.z) && std::abs(p.z)<100000;
}
inline bool Shared(Point p,Point q){
    return Valid(p)&&Valid(q)&&std::hypot(p.x-q.x,p.y-q.y)<=1.0&&std::abs(p.z-q.z)<=.4;
}
inline bool Fresh(Time now,Time at,Time limit){
    return at && now>=at && now-at<=limit;
}
inline bool Surface(Point p,Point hit,double nz,unsigned form,unsigned vehicle,unsigned driver){
    return Valid(hit)&&Valid(p)&&form&&form!=vehicle&&form!=driver&&
        std::hypot(p.x-hit.x,p.y-hit.y)<.3&&std::abs(p.z-hit.z)<=1.6&&nz>.75&&nz<=1.01;
}
inline bool Recent(unsigned expected,unsigned ticket,Time now,Time issued,Point prior,Point current){
    return expected&&expected==ticket&&Fresh(now,issued,300)&&Valid(prior)&&Valid(current)&&
        std::hypot(prior.x-current.x,prior.y-current.y)<=8&&std::abs(prior.z-current.z)<=1.6;
}
inline bool Selected(unsigned index,unsigned count,unsigned cursor){
    return count&&index<count&&(index+count-cursor%count)%count<2;
}
struct Physics {
    Ptr instance{};
    unsigned body{},wheels{},touching{};
    Time step{};
    double up{};
    bool registered{},dynamic{};
    bool Same(Ptr inst,unsigned b)const{return inst&&instance==inst&&body==b&&b&&(b&0xffffff)!=0xffffff;}
};
enum Reason:unsigned { Hooks=1, Binding=2, Action=4, Stale=8, Motion=16, Wheels=32,
    Model=64, Seat=128, Road=256, Ahead=512, Lease=1024, Lost=2048, Pose=4096 };
struct Evidence{
    bool hooks{},vehicleModel{},seat{},road{},ahead{},lease{},lost{},pose{};
};
inline unsigned Missing(const Physics& p,Ptr inst,unsigned body,Time now,Evidence e){
    unsigned mask=0;
    if(!e.hooks)mask|=Hooks;
    if(!p.Same(inst,body))mask|=Binding;
    if(!p.registered)mask|=Action;
    if(!Fresh(now,p.step,200))mask|=Stale;
    if(!p.dynamic)mask|=Motion;
    if(!pairpass::Supported(p.wheels,p.touching,p.up))mask|=Wheels;
    if(!e.vehicleModel)mask|=Model;
    if(!e.seat)mask|=Seat;
    if(!e.road)mask|=Road;
    if(!e.ahead)mask|=Ahead;
    if(!e.lease)mask|=Lease;
    if(e.lost)mask|=Lost;
    if(!e.pose)mask|=Pose;
    return mask;
}
struct Streak {
    Time start{},last{};
    Ptr instance{};
    unsigned body{},driver{};
    bool Update(Time now,Ptr inst,unsigned b,unsigned d,unsigned missing){
        if(missing||!inst||!d||!b){*this={};return false;}
        if(!Fresh(now,last,300)||instance!=inst||body!=b||driver!=d)
            *this={now,now,inst,b,d};
        last=now;
        return now-start>=500;
    }
};
inline bool Approach(float x,float y,double heading,float& ax,float& ay){
    if(!cellgrid::Valid(x,y)||!std::isfinite(heading))return false;
    ax=float(x+35*std::sin(heading)); ay=float(y+35*std::cos(heading));
    return cellgrid::Valid(ax,ay)&&(cellgrid::Of(x)!=cellgrid::Of(ax)||cellgrid::Of(y)!=cellgrid::Of(ay));
}
struct Sample {
    unsigned id{},driver{},body{};
    Ptr instance{};
    Point measured{},ahead{};
    bool pose{},seated{},model{},lease{},rail{},hereCell{},nextCell{};
    unsigned index{};
    double range{};
    pairpass::Scene scene{};
    bool approach{};
    unsigned placement{};
    double cameraRange{-1};bool inView{};
};
void Select(unsigned count);
void Install(bool listener);
void Listener(Ptr caller,unsigned id,bool member);
void BeginBuild(unsigned id);
void EndBuild(unsigned id,Ptr instance);
void NativeStep(Ptr instance,unsigned body,bool removed,bool dynamic,unsigned wheels,unsigned touching,double up);
bool Evaluate(const Sample& s);
bool DynamicStep(Ptr instance,unsigned body,Time now);
void Frame(unsigned world,bool permit);
void Reset();
void Prepare(unsigned world,unsigned id,float x,float y,double heading);
}
#endif
