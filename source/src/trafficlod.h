#pragma once
// Vehicle decision design 2,3,9. Pure shared Traffic / core reservation policy.
// A band reserves capacity together. Native writes remain individually paced.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>
#include "fvolimits.h"
#include "trafficpair.h"
#include "trafficsight.h"
namespace trafficlod {
constexpr unsigned Capacity = unsigned(fvolimits::kVehicles);
constexpr double Width = 100.; // world cell width, radial so adjacent roads share the boundary
inline double Band(double metres) { return std::floor(metres/Width); }
struct Demand { std::uint32_t id; double metres; bool ready=true; };
inline void Reserve(std::vector<Demand>& rows,unsigned occupied,unsigned cap=Capacity) {
    std::erase_if(rows,[](auto r){return !std::isfinite(r.metres)||r.metres<0;});
    std::sort(rows.begin(),rows.end(),[](auto a,auto b){
        return a.metres!=b.metres?a.metres<b.metres:a.id<b.id;
    });
    auto room=cap>occupied?cap-occupied:0u;
    std::size_t i=0;
    while(i<rows.size()){
        auto end=i; bool blocked=false;
        while(end<rows.size()&&Band(rows[i].metres)==Band(rows[end].metres)){
            blocked|=!rows[end].ready;
            ++end;
        }
        if(end-i>room)break;
        room-=unsigned(end-i);
        i=end;
        // Repair available peers in this band first. An unresolved peer
        // cannot hand its reservation to an isolated, more distant winner.
        if(blocked)break;
    }
    rows.resize(i);
}
inline bool Admitted(const std::vector<Demand>& rows,std::uint32_t id){
    return std::any_of(rows.begin(),rows.end(),[=](auto r){return r.id==id&&r.ready;});
}
inline bool PairAllowed(trafficpair::PairHealth health,bool retiring,bool retained){
    return !retiring && (retained?trafficpair::KeepsDriverPass(health):trafficpair::MayHoldFar(health));
}
inline bool TimeoutSafe(bool managed,bool seen,bool busy,bool own){
    return !managed&&!seen&&!busy&&!own;
}
inline bool FinalSite(double booked,double actual,double edge){
    return std::isfinite(actual)&&actual>=0&&std::isfinite(booked)&&booked>=0&&
        (actual<edge||(booked>=edge&&Band(actual)<=Band(booked)));
}
struct Pressure {
    std::uint64_t until=0;
    // commitMb: what an allocation can still get. The 2026-12-25 16:11 crash had 1197 MB of it; free RAM is normally below 1.5 GB
    // on a 16 GB PC and refused every far car in all runs since (48 of 49 spots filled with 728 MB free RAM on 2026-12-23).
    void Sample(std::uint64_t now,std::uint64_t commitMb,std::uint64_t workMs){
        if(commitMb<fvolimits::kLowCommitPauseMb||workMs>=16)until=now+2000;
    }
    bool Allow(std::uint64_t now,double distance)const{
        return now>=until||distance<=trafficsight::rules::rangeM;
    }
};
inline std::uint64_t Pair(std::uint32_t vehicle,std::uint32_t driver){
    return (std::uint64_t(vehicle)<<32)|driver;
}
}
