#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

// Per-frame player and render origins. Only values cross into physics.
namespace railguard {
constexpr double nearM=160., entryM=180.;
inline bool TicketCurrent(std::uint64_t issued,std::uint64_t now,bool modelAtIssue,bool modelNow){
    return issued&&now>=issued&&now-issued<=250&&modelAtIssue==modelNow;
}
struct View {
    double px=0,py=0,cx=0,cy=0;
    std::uint64_t observed=0;
    // Metres to the nearer of the player and the camera; 0 (near) when the view is stale or the point is not a number.
    double Distance(double x,double y,std::uint64_t now) const {
        if(!observed||now<observed||now-observed>200||!std::isfinite(x)||!std::isfinite(y)||
           !std::isfinite(px)||!std::isfinite(py)||!std::isfinite(cx)||!std::isfinite(cy))return 0.;
        return std::min(std::hypot(x-px,y-py),std::hypot(x-cx,y-cy));
    }
    bool Outside(double x,double y,double tx,double ty,std::uint64_t now,bool entering=false) const {
        if(!observed||now<observed||now-observed>200||
           !std::isfinite(x)||!std::isfinite(y)||!std::isfinite(tx)||!std::isfinite(ty))return false;
        const double dx=tx-x,dy=ty-y,len=dx*dx+dy*dy;
        if(!std::isfinite(len))return false;
        auto clear=[&](double a,double b){
            if(!std::isfinite(a)||!std::isfinite(b))return false;
            const auto t=len>0?std::clamp(((a-x)*dx+(b-y)*dy)/len,0.,1.):0.;
            return std::hypot(x+t*dx-a,y+t*dy-b)>(entering?entryM:nearM);
        };
        return clear(px,py)&&clear(cx,cy);
    }
};
}
