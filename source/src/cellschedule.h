#pragma once
#include "cellstream.h"
#include "cellgrid.h"
#include "lifecycle_requests.h"

namespace cellstream {
// Cover-thread only. A positive hint permits a fresh lookup under the normal
// service contract. An engine reference never lives in this structure.
enum class Hint { Wait, Check, Refuse };
enum class Probe { Found, Missing, Fault, Busy };
struct Demand {
    Key key{};
    float x=0,y=0;
    Hint hint=Hint::Wait;
    std::uint64_t due=0;
    std::weak_ptr<lifecycle::Request> owner;
    bool Live() const {
        const auto ticket=owner.lock();
        return ticket&&ticket->Current()&&ticket->state.load()==lifecycle::Request::Queued;
    }
};
class Schedule {
    std::array<Demand,256> rows{};
    unsigned count=0,cursor=0;
    std::uint64_t epoch=0;
    Demand* pending=nullptr;
public:
    void Begin(std::uint64_t generation){
        pending=nullptr;
        if(epoch!=generation){
            for(unsigned i=0;i<count;++i)rows[i]={};
            epoch=generation;count=cursor=0;
        }
        for(unsigned i=0;i<count;++i)rows[i].owner.reset();
    }
    Hint Ask(unsigned world,float x,float y,bool evicted=false){
        pending=nullptr;
        if(!world||!cellgrid::Valid(x,y))return Hint::Refuse;
        const Key k{world,cellgrid::Of(x),cellgrid::Of(y)};
        unsigned i=0;
        while(i<count&&!(rows[i].key==k))++i;
        if(i==count){
            if(count==rows.size())return Hint::Refuse;
            ++count;rows[i].key=k;rows[i].x=x;rows[i].y=y;
        }
        auto& r=rows[i];
        if(evicted&&r.hint==Hint::Check)r.hint=Hint::Wait;
        if(r.hint==Hint::Wait)pending=&r;
        return r.hint;
    }
    void Bind(const lifecycle::Ticket& t){
        if(pending&&!pending->Live())pending->owner=t;
        pending=nullptr;
    }
    template<class Clock,class Open,class Lookup,class Submit>
    unsigned Drain(Coordinator& control,bool trial,Clock clock,Open open,Lookup lookup,Submit submit){
        const auto start=clock();
        unsigned done=0;
        for(unsigned n=0;n<count&&done<8;++n){
            if(!open()||clock()-start>=2)break;
            auto& r=rows[cursor];
            cursor=(cursor+1)%count;
            if(r.hint!=Hint::Wait||!r.Live()||clock()<r.due)continue;
            ++done;
            const auto result=lookup(r);
            if(!open())break;
            if(!r.Live())continue;
            if(result==Probe::Busy)break;
            if(result!=Probe::Missing){
                r.hint=result==Probe::Found?Hint::Check:Hint::Refuse;
                control.Finish(r.key);
                continue;
            }
            if(clock()-start>=2)break;
            r.due=clock()+16;
            const auto action=control.Miss(r.key,clock(),trial);
            if(action==Decision::Refuse)r.hint=Hint::Refuse;
            if(action==Decision::Submit){
                const auto before=clock();
                if(!open()||!r.Live()||!submit(r.key)){
                    control.Finish(r.key);
                    r.hint=Hint::Refuse;
                }
                control.Submitted(clock()-before);
                break;
            }
        }
        return done;
    }
};
}
