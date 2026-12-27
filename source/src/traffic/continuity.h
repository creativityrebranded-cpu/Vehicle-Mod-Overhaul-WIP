#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace trafficcontinuity {
    // Siting works on the existing field, never on a ray or a different road deck.
    constexpr double stationStep=4.0, maxStationShift=12.0;
    template<class Point>
    double SiteCost(const Point& rear,const Point& at,const Point& front,double shift) {
        const double ax=at.x-rear.x, ay=at.y-rear.y, bx=front.x-at.x, by=front.y-at.y;
        const double a=std::hypot(ax,ay), b=std::hypot(bx,by);
        if(!(a>0.5 && b>0.5))return 1e6;
        const double grade=std::max(std::fabs(at.z-rear.z)/a,std::fabs(front.z-at.z)/b);
        const double bend=1-std::clamp((ax*bx+ay*by)/(a*b),-1.0,1.0);
        return std::max(0.0,grade-0.18)*10 + bend*4 + std::fabs(shift)*0.04;
    }

    // A newly created reference cannot be the previous occupant of this FormID.
    // Only forget the obsolete working record, never edit a saved snapshot.
    template<class Records>
    bool FreshBirth(Records& records,unsigned vehicle) {
        return vehicle && records.erase(vehicle)!=0;
    }

    // Close the lateral gap over several samples of the same lane. Do not
    // steer perpendicular to the lane, especially on the inside of a ramp.
    template<class Point>
    Point MergePoint(Point ahead,const Point& foot,const Point& car,double along){
        const double span=std::clamp(1.6*std::hypot(car.x-foot.x,car.y-foot.y),8.0,20.0);
        const double left=std::clamp(1.0-along/span,0.0,1.0);
        ahead.x+=(car.x-foot.x)*left;
        ahead.y+=(car.y-foot.y)*left;
        ahead.z+=(car.z-foot.z)*left;
        return ahead;
    }

    struct Progress {
        double x=0,y=0,z=0;
        std::uint64_t since=0,last=0;
        // A waiting follower asks the leader to refresh sooner. No follower
        // gets permission to pass a stationary physical obstacle.
        std::uint64_t queuedUntil=0;
        bool Stalled(std::uint64_t now,double px,double py,double pz,bool commanded) {
            if (!commanded || !std::isfinite(px+py+pz)) { since=last=0; return false; }
            if (!since || now<last || now-last>3000 || std::hypot(px-x,py-y,pz-z)>3.0) {
                since=now; x=px;y=py;z=pz;
            }
            last=now;
            return now-since>=(now<queuedUntil?6000:18000);
        }
    };

    // Do not carry an offset sampled far ahead back across a bridge or a ramp.
    inline double DeckGap(double last,double line,double surface,bool measured,double span) {
        if(!measured || !std::isfinite(surface))return last;
        const double candidate=std::max(0.0,line-surface);
        const double limit=std::max(1.0,span*0.5);
        if(candidate-last>std::max(4.5,2*limit))return last; // repeated lower deck samples must never ratchet down
        return last+std::clamp(candidate-last,-limit,limit);
    }
}
