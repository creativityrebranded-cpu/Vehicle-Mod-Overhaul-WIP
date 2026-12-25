#include "roadtrial.h"
#ifndef FVO_RELEASE
#include "game.h"
#include "addresses.h"
#include "hook.h"
#include "lifecycle.h"
#include "log.h"
#include "vehicle_probe.h"
#include "runtimeforms.h"
#include <Windows.h>
#include <array>
#include <atomic>
#include <cstring>
#include <algorithm>
#include <string>

namespace roadtrial {
namespace {
enum Kind { Attach,Detach,Begin,Added,Rejected,Built,Removed,RemoveFailed,Invalid };
constexpr const char* labels[]={"attach_query","detach_query","build_start","action_add","add_refused","build_end","action_remove","remove_refused","step_removed"};
struct Event { Kind kind{}; unsigned id{}; Ptr inst{}; unsigned status{}; Time at{}; unsigned generation{}; };
struct Row { unsigned id{}; Ptr inst{}; bool added{},built{}; Streak streak{}; Time lastLog{}; unsigned mask=~0u; bool candidate{},rail{};
    Time registeredAt{}; unsigned here{},ahead{},body{},driver{}; Ptr binding{},root{},parent{},detached{};
    unsigned placement{};pairpass::Trial trial{};double range{};Time seen{};
};
struct Slot { std::atomic_flag lock{}; Physics state{}; unsigned epoch{}; };
std::array<Slot,2048> steps{};
std::array<Row,1024> rows{};
// Ordered MPSC delivery without holding a writer lock during the frame drain.
struct Entry {std::atomic<bool> ready{};Event event{};};
std::array<Entry,2048> queue{};
std::atomic<Time> head{},tail{};
std::array<std::atomic<unsigned>,1024> damaged{};
std::array<std::atomic<unsigned>,2048> damagedInstance{};
unsigned trialId{},focusId{};Time focusUntil{};
Time trialSeen{};
std::atomic<unsigned> lost{},epoch{1};
unsigned seenLoss{},activeEpoch{},activeWorld{};
bool hooked=false,permit=false;
thread_local unsigned building=0;
thread_local unsigned buildEpoch=0;
void Push(Kind k,unsigned id,Ptr inst,unsigned status){
    const Event e{k,id,inst,status,GetTickCount64(),epoch.load()};
    auto pos=tail.load();
    for(unsigned tries=0;tries<8;++tries){
        if(pos-head.load()>=queue.size())break;
        if(tail.compare_exchange_weak(pos,pos+1)){
            auto& dst=queue[pos%queue.size()];
            dst.event=e;dst.ready.store(true,std::memory_order_release);
            return;
        }
    }
    if(id)damaged[id%damaged.size()].store(e.generation);
    if(inst)damagedInstance[(inst>>4)%damagedInstance.size()].store(e.generation);
    ++lost;
}
using Action=unsigned* (*)(Ptr,unsigned*,Ptr);
unsigned* Add(Ptr manager,unsigned* result,Ptr instance){
    auto* value=reinterpret_cast<Action>(game::Base()+0x03087560)(manager,result,instance);
    if(building&&buildEpoch==epoch.load())Push(*result?Rejected:Added,building,instance,*result);
    return value;
}
unsigned* Remove(Ptr manager,unsigned* result,Ptr instance){
    auto* value=reinterpret_cast<Action>(game::Base()+0x03087bc0)(manager,result,instance);
    Push(*result?RemoveFailed:Removed,0,instance,*result);
    return value;
}
bool Expected(Ptr site,const char* bytes,unsigned count){
    __try{return std::memcmp(reinterpret_cast<const void*>(game::Base()+site),bytes,count)==0;}
    __except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
Row* Find(unsigned id){
    if(!id)return nullptr;
    for(auto& r:rows)if(r.id==id)return &r;
    for(auto& r:rows)if(!r.id){r.id=id;return &r;}
    return nullptr;
}
Slot& SampleSlot(Ptr instance){return steps[((instance>>4)*11400714819323198485ull)>>53];}
void Drain(){
    const auto failures=lost.load();
    if(failures!=seenLoss){
        logger::Write("OBS system=traffic.pass event=evidence_lost total=%u",failures);
        for(auto& row:rows)if(row.id){row.streak={};row.candidate=false;row.trial={};}
        trialId=0;
        permit=false;
    }
    const auto end=tail.load();
    while(head.load()!=end){
        auto& src=queue[head.load()%queue.size()];
        if(!src.ready.load(std::memory_order_acquire)){permit=false;break;}
        auto e=src.event;src.ready.store(false,std::memory_order_release);++head;
        if(e.generation!=activeEpoch)continue;
        if(!e.id&&e.inst){
            for(auto& r:rows)if(r.detached==e.inst){e.id=r.id;r.detached=0;break;}
            if(!e.id)for(const auto& r:rows)if(r.inst==e.inst){e.id=r.id;break;}
        }
        auto* row=Find(e.id);
        if(row){
            if(e.kind==Detach){
                const auto old=row->inst;
                *row=Row{e.id};row->detached=old;
            }
            if(e.kind==Begin||e.kind==Rejected||((e.kind==Removed||e.kind==Invalid||e.kind==RemoveFailed)&&row->inst==e.inst)){
                auto previous=row->detached;*row=Row{e.id};row->detached=previous;
            }
            if(e.kind==Added){
                for(auto& r:rows)if(r.id!=e.id&&r.inst==e.inst)r=Row{r.id};
                auto previous=row->detached;*row=Row{e.id};row->detached=previous;row->inst=e.inst;row->added=true;row->registeredAt=e.at;
            }
            if(e.kind==Built)row->built=e.inst&&row->inst==e.inst&&row->added;
        }
        logger::Write("OBS system=traffic.pass event=%s vehicle=%08X instance=%p status=%u observed_ms=%llu",
            labels[e.kind],e.id,reinterpret_cast<void*>(e.inst),e.status,e.at);
    }
    // Invalidate AFTER draining older events, including producers still publishing.
    if(failures!=seenLoss&&head.load()==end){
        for(auto& row:rows)if(row.id&&(damaged[row.id%damaged.size()].load()==activeEpoch||
            (row.inst&&damagedInstance[(row.inst>>4)%damagedInstance.size()].load()==activeEpoch)))row=Row{row.id};
        seenLoss=failures;
    }
}
// Exact queued results only. Each row belongs to this world and this load.
struct Probe {
    Point p{}; Time issued{}; unsigned ticket{},form{},body{},base{},user{};
    bool good{};
};
std::array<Probe,64> probes{};
unsigned nextTicket{},budget{},cursor{},fleet{},ticks{};
struct Counts { unsigned total{},rail{},selected{},pairs{},shared{},ready{},readyRail{},denied[13]{}; };
Counts counts{};
Time lastSummary{};
unsigned RoadBase(unsigned form){
    __try{
        auto ref=runtimeforms::Lookup(form);
        if(!ref||*reinterpret_cast<unsigned*>(ref+off::kFormId)!=form||
           (*reinterpret_cast<unsigned*>(ref+0x20)&0x820)||
           *reinterpret_cast<unsigned char*>(ref+0x2e)!=0x4a)return 0;
        auto base=*reinterpret_cast<Ptr*>(ref+0x98);
        if(!base)return 0;
        const auto kind=*reinterpret_cast<unsigned char*>(base+0x2e);
        return kind==0x29||kind==0x2a?*reinterpret_cast<unsigned*>(base+off::kFormId):0;
    }__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
void Poll(Time now){
    for(unsigned i=0;i<probes.size();++i){
        auto& r=probes[i];
        if(!r.ticket)continue;
        if(!Fresh(now,r.issued,300)){
            if(!r.good)logger::Observe("traffic.road.miss",r.user,1,"event=timeout ticket=%u",r.ticket);
            r={};continue;
        }
        if(r.good)continue;
        prefetch::RayHit h{};unsigned age{};
        if(!vehicle_probe::RoadResult(i,r.ticket,h,age)||age>8)continue;
        if(!h.hit||!h.normalOk||!Surface(r.p,{h.x,h.y,h.z},h.nz,h.formId,0,0)||
           (h.bodyId&0xffffff)==0xffffff){
            logger::Observe("traffic.road.miss",r.user,2,"event=invalid_surface ticket=%u hit=%d normal=%d",r.ticket,h.hit,h.normalOk);
            r={};continue;
        }
        r.base=RoadBase(h.formId);
        if(!r.base){logger::Observe("traffic.road.miss",r.user,3,"event=unsupported_surface ticket=%u",r.ticket);r={};continue;}
        r.good=true;r.form=h.formId;r.body=h.bodyId;
        logger::Observe("traffic.road",r.form,r.body,"event=surface base=%08X body=%08X at=%.1f,%.1f,%.1f nz=%.2f",
            r.base,r.body,h.x,h.y,h.z,h.nz);
    }
}
Probe* Previous(unsigned ticket,Point p,Time now){
    if(permit&&ticket)for(auto& r:probes)
        if(r.good&&Recent(ticket,r.ticket,now,r.issued,r.p,p))return &r;
    return nullptr;
}
unsigned Coverage(Point p,Time now,unsigned id,bool selected){
    if(!permit||!Valid(p))return 0;
    for(auto& r:probes)if(r.ticket&&Fresh(now,r.issued,140)&&Shared(r.p,p)){
        if(r.user!=id)++counts.shared;
        return r.ticket;
    }
    if(!budget||!selected)return 0;
    for(unsigned i=0;i<probes.size();++i){
        auto& r=probes[i];if(r.ticket)continue;
        if(!++nextTicket)++nextTicket;
        r={p,now,nextTicket,0,0,0,id,false};
        float from[]{float(p.x),float(p.y),float(p.z+1.8)};
        float to[]{from[0],from[1],float(p.z-2.0)};
        vehicle_probe::RoadRay(i,r.ticket,from,to);
        --budget;return r.ticket;
    }
    return 0;
}
}
void Install(bool listener){
    const bool queries=listener&&Expected(0x131621d,"\xe8\x1e\xff\xff\xff",5)&&Expected(0x1316453,"\xe8\xe8\xfc\xff\xff",5);
    const bool valid=queries&&Expected(0x131be35,"\xe8\x26\xb7\xd6\x01\x41\x8b\x45\x08",9)&&
        Expected(0x131ac20,"\xe8\x9b\xcf\xd6\x01\x48\x8b\x4e\x10",9)&&
        Expected(0x3087560,"\x48\x89\x54\x24\x10\x55\x53\x57\x41\x54",10)&&
        Expected(0x3087bc0,"\x48\x89\x5c\x24\x08\x48\x89\x74\x24\x10",10);
    const auto b=game::Base();
    const bool add=valid&&hook::RedirectCall(b+0x131be35,reinterpret_cast<void*>(b+0x3087560),reinterpret_cast<void*>(&Add));
    const bool remove=add&&hook::RedirectCall(b+0x131ac20,reinterpret_cast<void*>(b+0x3087bc0),reinterpret_cast<void*>(&Remove));
    hooked=queries&&add&&remove;
    logger::Write("OBS system=traffic.pass event=install queries=%d add=%d remove=%d",queries,add,remove);
}
void Listener(Ptr caller,unsigned id,bool member){
    if(member&&(caller==0x1316222||caller==0x1316458))Push(caller==0x1316222?Attach:Detach,id,0,1);
}
void BeginBuild(unsigned id){building=id;buildEpoch=epoch.load();if(id)Push(Begin,id,0,0);}
void EndBuild(unsigned id,Ptr instance){
    if(id&&id==building&&buildEpoch==epoch.load())Push(Built,id,instance,0);
    building=0;
}
void NativeStep(Ptr inst,unsigned body,bool removed,bool dynamic,unsigned wheels,unsigned touching,double up){
    if(!inst)return;
    if(removed)Push(Invalid,0,inst,body);
    auto& s=SampleSlot(inst);
    if(s.lock.test_and_set(std::memory_order_acquire))return;
    s.epoch=epoch.load();
    s.state=removed?Physics{}:Physics{inst,body,wheels,touching,GetTickCount64(),up,false,dynamic};
    s.lock.clear(std::memory_order_release);
}
bool DynamicStep(Ptr instance,unsigned body,Time now){
    if(!instance)return false;
    auto& slot=SampleSlot(instance);
    if(slot.lock.test_and_set(std::memory_order_acquire))return false;
    const auto p=slot.state;
    const bool ok=slot.epoch==epoch.load()&&p.Same(instance,body)&&p.dynamic&&Fresh(now,p.step,200);
    slot.lock.clear(std::memory_order_release);
    return ok;
}
void Select(unsigned count){
    fleet=count;
    if(count&&permit&&++ticks>=12){ticks=0;cursor=(cursor+2)%count;}
}
void Frame(unsigned world,bool allow){
    const auto generation=epoch.load();
    if(activeEpoch!=generation){rows.fill({});probes.fill({});counts={};activeEpoch=generation;}
    if(activeWorld!=world){
        probes.fill({});if(activeWorld&&world)rows.fill({});
        activeWorld=world;for(auto& r:rows)r.streak={};
    }
    permit=world&&allow;
    if(!permit||!Fresh(GetTickCount64(),trialSeen,300))trialId=0;
    budget=4;
    Drain();
    const auto now=GetTickCount64();
    if(!permit||now>=focusUntil||trialId)focusId=0;
    if(permit){Poll(now);if(trialId||focusId)budget=6;}
    else {probes.fill({});for(auto& r:rows)if(r.id){r.streak={};r.trial={};r.candidate=false;}}
    if(now-lastSummary>=5000&&counts.total){
        auto& c=counts;auto& d=c.denied;
        logger::Write("OBS system=traffic.pass event=summary samples=%u rail=%u selected=%u pairs=%u shared_requests=%u stable=%u stable_rail=%u missing_by_bit=%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u",
            c.total,c.rail,c.selected,c.pairs,c.shared,c.ready,c.readyRail,d[0],d[1],d[2],d[3],d[4],d[5],d[6],d[7],d[8],d[9],d[10],d[11],d[12]);
        counts={};lastSummary=now;
    }
}
bool Evaluate(const Sample& s){
    if(!permit)return false;
    auto* r=Find(s.id);if(!r)return false;
    const auto now=GetTickCount64();
    Physics p{};
    auto& slot=SampleSlot(s.instance);
    if(!slot.lock.test_and_set(std::memory_order_acquire)){
        if(slot.epoch==activeEpoch)p=slot.state;
        slot.lock.clear(std::memory_order_release);
    }
    p.registered=r->built&&r->added&&r->inst==s.instance&&p.step>r->registeredAt;
    const bool identity=r->body==s.body&&r->driver==s.driver&&r->binding==s.instance&&
        r->root==s.scene.root&&r->parent==s.scene.parent&&r->placement==s.placement&&Fresh(now,r->seen,300);
    const bool same=identity&&r->rail==s.rail;
    const bool closing=identity&&s.range>0&&s.range<r->range;
    if(!identity){r->trial={};if(trialId==s.id)trialId=0;}
    r->root=s.scene.root;r->parent=s.scene.parent;r->placement=s.placement;r->range=s.range;r->seen=now;
    if(!same)r->streak={};
    auto* here=same?Previous(r->here,s.measured,now):nullptr;
    auto* next=same?Previous(r->ahead,s.ahead,now):nullptr;
    if(!focusId&&!trialId&&closing&&s.approach&&s.rail&&s.range>=185&&s.range<=285){
        focusId=s.id;focusUntil=now+1200;budget+=2;
    }
    const bool selected=trialId==s.id||focusId==s.id||Selected(s.index,fleet,cursor);
    r->here=Coverage(s.measured,now,s.id,selected);
    r->ahead=Coverage(s.ahead,now,s.id,selected);
    r->body=s.body;r->driver=s.driver;r->binding=s.instance;
    auto ok=[&](Probe* hit){return hit&&hit->form!=s.id&&hit->form!=s.driver&&hit->body!=s.body;};
    const auto missing=Missing(p,s.instance,s.body,now,{hooked,s.model&&s.scene.Ready(),s.seated,ok(here),
        ok(next)&&here&&here!=next&&std::hypot(next->p.x-here->p.x,next->p.y-here->p.y)>3&&std::hypot(s.ahead.x-s.measured.x,s.ahead.y-s.measured.y)>3,s.lease,
        seenLoss!=lost.load()||activeEpoch!=epoch.load(),s.pose});
    const bool candidate=r->streak.Update(now,s.instance,s.body,s.driver,missing);
    const bool wasActive=r->trial.started!=0;
    const bool safe=identity&&s.range>160&&s.range<=260&&(wasActive||s.approach)&&
        (missing&~unsigned(Road|Ahead))==0&&(!trialId||trialId==s.id);
    bool active=false;
#ifdef FVO_STREAM_TRIAL
    active=r->trial.Update(now,wasActive?missing==0:(candidate&&closing&&s.range>=185),safe,s.rail,
        s.instance,s.body,s.driver,s.measured.x,s.measured.y);
#endif
    if(active){trialId=s.id;trialSeen=now;}else if(trialId==s.id)trialId=0;
    if(active!=wasActive)logger::Write("OBS system=traffic.pass event=physical_trial vehicle=%08X active=%d distance=%.1f missing=%03X",s.id,active,s.range,missing);
    ++counts.total;counts.rail+=s.rail;counts.selected+=selected;
    counts.pairs+=!(missing&(Road|Ahead));counts.ready+=candidate;counts.readyRail+=candidate&&s.rail;
    for(unsigned i=0;i<13;i++)counts.denied[i]+=bool(missing&(1u<<i));
    if(r->mask!=missing||r->candidate!=candidate||r->rail!=s.rail||!Fresh(now,r->lastLog,1500)){
        logger::Write("OBS system=traffic.pass event=sample vehicle=%08X driver=%08X rail=%d candidate=%d missing=%03X instance=%p action=%d body=%08X wheels=%u touching=%u age_ms=%llu road=%08X ahead=%08X road_base=%08X ahead_base=%08X selected=%d distance_m=%.1f cells=%d,%d stable_ms=%llu",
            s.id,s.driver,s.rail,candidate,missing,reinterpret_cast<void*>(s.instance),p.registered,s.body,p.wheels,p.touching,p.step&&p.step<=now?now-p.step:~0ull,
            here?here->form:0,next?next->form:0,here?here->base:0,next?next->base:0,selected,s.range,s.hereCell,s.nextCell,r->streak.start?now-r->streak.start:0);
        logger::Write("OBS system=traffic.pass event=geometry vehicle=%08X root=%p parent=%p examined=%u registered=%u culled=%u eligible=%u unknown=%d drift=%.2f local_requested=%d forward_requested=%d camera_xy_m=%.1f view_estimate=%d",
            s.id,reinterpret_cast<void*>(s.scene.root),reinterpret_cast<void*>(s.scene.parent),s.scene.geometry,
            s.scene.registered,s.scene.culled,s.scene.eligible,s.scene.unknown,s.scene.drift,r->here!=0,r->ahead!=0,s.cameraRange,s.inView);
        r->lastLog=now;r->mask=missing;r->candidate=candidate;r->rail=s.rail;
    }
    return active;
}
void Prepare(unsigned world,unsigned id,float x,float y,double heading){
#ifdef FVO_STREAM_TRIAL
    // Optional work has its own cover ticket. A speculative miss never blocks birth.
    if(!world||!id||!lifecycle::CoverOpen())return;
    float ax{},ay{};
    if(!Approach(x,y,heading,ax,ay))return;
    try { lifecycle::PrepareApproach(world,id,ax,ay); } catch(...) { ++lost; }
#endif
}
void Reset(){++epoch;}
}
#endif
