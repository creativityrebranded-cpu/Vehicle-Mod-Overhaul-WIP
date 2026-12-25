#include "renderwatch.h"
#ifndef FVO_RELEASE
#include "passscene.h"
#include "hook.h"
#include "log.h"
#include "runtimeforms.h"
#include "pairlease.h"
#include <atomic>
#include <cstring>
#include <d3d12.h>

namespace renderwatch {
namespace {
using Ptr=std::uintptr_t;
using Tick=std::uint64_t;
using passscene::Read;
constexpr unsigned invalid=0xffffff, maxRows=2048, maxGroups=128, maxGraph=1024;
constexpr Tick ttl=300;
constexpr Ptr recordRva=0x2b81840, readbackRva=0x2b149d0;
constexpr Ptr ordinary=0x4edf578,optional=0x4edf4e8;
struct Part {
    Ptr root{};
    passscene::MeshSample meshes{};
    unsigned verified{},members{},listed{};
};
struct Sample {
    Pair pair{};
    unsigned world{},view{},placement{},epoch{},pass{},groups{},gpu{},checked{};
    Tick issued{},received{},revision{};
    Part car{},driver{};
    bool worker{},depth{},params{},partial{},fault{};
};
enum State:unsigned {Empty,Writing,Published,Reading,Complete};
struct Slot {std::atomic<unsigned> state{};Sample sample{};};
Slot slot;
std::atomic<bool> enabled{};
std::atomic<unsigned> epoch{1},faults{},otherView{},seen{},oversize{},expired{},dropped{},nativeCopies{},pending{},finished{},lostDevice{};
std::atomic<bool> readbackEnabled{};
unsigned lastWorld{},cursor{};
Tick lastLog{};
bool Fresh(Tick now,Tick at){return at&&now>=at&&now-at<=ttl;}
bool Valid(unsigned h){return h>>24&&(h&invalid)!=invalid;}
unsigned Selected(Ptr b){
    const auto manager=Read<Ptr>(b+0x5fb08e8);
    if(!manager||!Read<unsigned char>(manager+0x4e1))return 0;
    const auto alternate=Read<unsigned char>(manager+0x4e0);
    if(alternate>1)return 0;
    auto h=Read<unsigned>(manager+0x3d0+4*alternate);
    auto table=Read<Ptr>(b+0x5975168);
    auto index=h&invalid;
    if(!table||!Valid(h)||index>=64)return 0;
    auto generations=Read<Ptr>(table+0x10);
    return generations&&Read<unsigned char>(generations+index)==(h>>24)?h:0;
}
unsigned MainView(){
    __try{return Selected(game::Base());}
    __except(EXCEPTION_EXECUTE_HANDLER){++faults;return 0;}
}
bool ViewMatches(Ptr b,Ptr ctx,unsigned expected){
    if(!Valid(expected)||(expected&invalid)>=64)return false;
    auto level=Read<unsigned>(ctx+0x140);
    if(level>=6||!expected)return false;
    auto view=Read<Ptr>(ctx+0x108+level*8);
    auto table=Read<Ptr>(b+0x5975168);
    if(!view||!table||Read<unsigned>(view+0x24)!=expected)return false;
    auto index=expected&invalid;
    auto generations=Read<Ptr>(table+8);
    return generations&&index<Read<unsigned>(table+0xdc)&&
        Read<unsigned char>(generations+index)==(expected>>24);
}
// Mirror the two native graph-key searches (142B15480 / 142B15530).
// Keys and resources remain borrowed for this callback only.
bool Bound(Ptr args,unsigned index,bool texture){
    const auto list=Read<Ptr>(args),graph=Read<Ptr>(args+8);
    if(!list||!graph||index>=Read<unsigned>(list))return false;
    const auto data=Read<int>(list+8)<0?list+16:Read<Ptr>(list+16);
    if(!data)return false;
    const auto key=data+index*32;
    const auto map=graph+(texture?8:24);
    const auto count=Read<unsigned>(map);
    auto row=Read<Ptr>(map+8);
    if(!row||count>maxGraph)return false;
    for(unsigned i=0;i<count;++i,row+=texture?0xd8:0x88){
        const auto id=row+(texture?0xb8:0x78);
        if(Read<Ptr>(id)!=Read<Ptr>(key)||Read<unsigned>(id+8)!=Read<unsigned>(key+8))continue;
        const auto item=Read<Ptr>(row+(texture?200:0x48));
        return item&&Read<Ptr>(item+(texture?0x58:0xa0));
    }
    return false;
}
void Verify(Ptr b,Part& part){
    auto table=Read<Ptr>(b+0x5975078);
    if(!table||!part.meshes.count)return;
    auto gen=Read<Ptr>(table+8), column=Read<Ptr>(table+0x150);
    if(!gen||!column)return;
    auto map=Read<Ptr>(column+8);
    if(!map)return;
    auto nodes=Read<Ptr>(map+8);
    if(!nodes)return;
    const auto mask=Read<Ptr>(b+0x5fc3620);
    auto bytes=Read<unsigned>(b+0x5fc3618);
    for(unsigned j=0;j<part.meshes.count;++j){
        auto h=part.meshes.handles[j],idx=h&invalid;
        if(!Valid(h)||idx>=Read<unsigned>(table+0xdc)||idx>=0xcbf00||
           Read<unsigned char>(gen+idx)!=(h>>24)||Read<Ptr>(nodes+idx*8)!=part.meshes.nodes[j])continue;
        part.verified|=1u<<j;
        if(mask&&idx/2<bytes&&(Read<unsigned char>(mask+idx/2)&(15u<<((idx&1)*4))))part.members|=1u<<j;
    }
}
void Match(Part& part,unsigned idx){
    for(unsigned j=0;j<part.meshes.count;++j)
        if((part.verified&(1u<<j))&&(part.meshes.handles[j]&invalid)==idx)part.listed|=1u<<j;
}
// 142B81EB0 selects direct CPU lists or GPU-only work. The CPU record packs
// the slot in the high two bits (142A2C780), unlike GPU SDrawParams.
void Batches(Ptr packet,Sample& s){
    auto n=Read<unsigned>(packet);
    auto groups=Read<Ptr>(packet+8);
    if(n>maxGroups||(!groups&&n)){s.partial=true;return;}
    s.groups=n;
    for(unsigned i=0;i<n;++i){
        auto group=groups+i*64;
        auto mode=Read<unsigned>(group+24);
        if(mode==2){++s.gpu;continue;}
        if(mode>2){s.partial=true;continue;}
        const auto list=Read<Ptr>(group+16);
        if(!list)continue;
        auto begin=Read<Ptr>(list),end=Read<Ptr>(list+8);
        if(end<begin||(end-begin)%24||(!begin&&end)){s.partial=true;continue;}
        for(;begin!=end;begin+=24){
            if(s.checked>=maxRows){s.partial=true;++oversize;return;}
            ++s.checked;
            auto index=Read<unsigned>(begin+8)&0x3fffffff;
            if(index>=0xcbf00)continue;
            Match(s.car,index);Match(s.driver,index);
        }
    }
}
bool Capture(Ptr pass,Ptr ctx,Ptr args,Ptr packet,bool worker,Sample& s){
    __try{
        auto b=game::Base();
        auto vt=Read<Ptr>(pass);
        if(vt!=b+ordinary&&vt!=b+optional)return false;
        auto type=Read<unsigned short>(pass+16);
        if(type!=(vt==b+ordinary?0x98:0x99))return false;
        ++seen;
        if(!Valid(s.view)||Selected(b)!=s.view||!ViewMatches(b,ctx,s.view)){++otherView;return false;}
        s.received=GetTickCount64();s.worker=worker;s.pass=type;
        if(!Fresh(s.received,s.issued)||s.epoch!=epoch.load())return true;
        s.depth=Bound(args,type==0x98?4:6,true);
        s.params=Bound(args,type==0x98?10:11,false);
        Verify(b,s.car);Verify(b,s.driver);
        Batches(packet,s);
        return true;
    }__except(EXCEPTION_EXECUTE_HANDLER){++faults;s.fault=true;return true;}
}
using RecordFn=void(*)(Ptr,Ptr,Ptr,Ptr,Ptr);
template<bool Worker>
void Record(Ptr pass,Ptr ctx,Ptr args,Ptr packet,Ptr extra){
    unsigned state=Published;
    if(enabled.load()&&slot.state.load()==Published&&slot.state.compare_exchange_strong(state,Reading)){
        const bool done=Capture(pass,ctx,args,packet,Worker,slot.sample);
        slot.state.store(done?Complete:Published);
    }
    reinterpret_cast<RecordFn>(game::Base()+recordRva)(pass,ctx,args,packet,extra);
}

// Separately observe the engine's own optional buffer-copy service. Poll the
// previous ticket only during a live callback on the very same controller.
// No engine-owned reference escapes the callback for subsequent dereference.
struct Receipt {Ptr controller{},label{},fence{};Tick target{};};
Receipt prior{};
std::atomic_flag meter=ATOMIC_FLAG_INIT;
enum class Status {Unknown,Pending,Done,Removed};
Status Classify(Receipt a,Receipt b,Tick completed){
    if(!a.target||!a.controller||!a.label||!a.fence||a.controller!=b.controller||
       a.label!=b.label||a.fence!=b.fence||a.target>=b.target)return Status::Unknown;
    if(completed==~Tick{})return Status::Removed;
    return completed>=a.target?Status::Done:Status::Pending;
}
void ObserveCopy(Ptr context,unsigned before){
    __try{
        auto cmd=Read<Ptr>(context+0x138);
        if(!cmd||before>=8||Read<unsigned>(cmd+0x108)!=before+1)return;
        auto renderer=Read<Ptr>(game::Base()+0x61fac30);
        if(!renderer)return;
        auto controller=Read<Ptr>(renderer+0x140);
        auto label=Read<Ptr>(cmd+0xc8+8*before);
        auto goal=Read<Tick>(cmd+0x88+8*before);
        if(!controller||!label||!goal||Read<Ptr>(controller+8)!=label||Read<Tick>(controller+16)!=goal)return;
        auto fence=Read<Ptr>(label+0x18);
        Receipt now{controller,label,fence,goal};
        if(fence&&Classify(prior,now,0)==Status::Pending){
            const auto value=reinterpret_cast<ID3D12Fence*>(fence)->GetCompletedValue();
            switch(Classify(prior,now,value)){
                case Status::Done:++finished;break;
                case Status::Pending:++pending;break;
                case Status::Removed:++lostDevice;readbackEnabled=false;break;
                default:break;
            }
        }
        prior=now;++nativeCopies;
    }__except(EXCEPTION_EXECUTE_HANDLER){++faults;readbackEnabled=false;}
}
unsigned Before(Ptr ctx){
    __try{auto cmd=Read<Ptr>(ctx+0x138);return cmd?Read<unsigned>(cmd+0x108):8;}
    __except(EXCEPTION_EXECUTE_HANDLER){return 8;}
}
using CopyFn=Ptr(*)(Ptr,Ptr,Ptr);
Ptr Copy(Ptr pass,Ptr ctx,Ptr args){
    const auto index=readbackEnabled.load()&&enabled.load()?Before(ctx):8u;
    auto result=reinterpret_cast<CopyFn>(game::Base()+readbackRva)(pass,ctx,args);
    if(index<8&&!meter.test_and_set()){
        ObserveCopy(ctx,index);
        meter.clear();
    }
    return result;
}
bool AttachMeter(Ptr base){
    auto entry=reinterpret_cast<void**>(base+0x4edda58+0x38);
    auto original=reinterpret_cast<void*>(base+readbackRva);
    DWORD old{};
    if(*entry!=original||!VirtualProtect(entry,sizeof(void*),PAGE_READWRITE,&old))return false;
    const bool ok=InterlockedCompareExchangePointer(entry,reinterpret_cast<void*>(&Copy),original)==original;
    DWORD ignored{};
    VirtualProtect(entry,sizeof(void*),old,&ignored);
    return ok;
}
bool Supported(Ptr b){
    __try{
        return Read<Ptr>(b+ordinary+56)==b+0x2b32020&&Read<Ptr>(b+optional+56)==b+0x2ac5d80&&
            !memcmp(reinterpret_cast<void*>(b+recordRva),"\x4c\x89\x44\x24\x18\x48\x89\x4c\x24\x08\x55\x53\x57\x41\x54\x41",16)&&
            !memcmp(reinterpret_cast<void*>(b+0x2b81812),"\xe8\x29\x00\x00\x00\x4c\x8d\x9c\x24\x00\x05\x00\x00",13)&&
            !memcmp(reinterpret_cast<void*>(b+0x2b824ea),"\xe8\x51\xf3\xff\xff\x90\x48\x8d\x4c\x24\x30",11)&&
            !memcmp(reinterpret_cast<void*>(b+readbackRva),"\x48\x89\x5c\x24\x08\x48\x89\x6c\x24\x10\x48\x89\x74\x24\x18\x48",16);
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
bool Stable(const Part& recorded,unsigned id){
    if(!id)return !recorded.root;
    const auto ref=runtimeforms::LookupChecked(id);
    if(recorded.root!=passscene::Root(ref))return false;
    if(!recorded.root)return true;
    passscene::MeshSample current{};
    auto scene=passscene::Inspect(ref,&current);
    if(scene.unknown||scene.root!=recorded.root||current.count!=recorded.meshes.count)return false;
    for(unsigned i=0;i<current.count;++i)
        if(current.handles[i]!=recorded.meshes.handles[i]||current.nodes[i]!=recorded.meshes.nodes[i])return false;
    return true;
}
void Snapshot(unsigned id,Part& p){
    if(!id)return;
    auto scene=passscene::Inspect(runtimeforms::LookupChecked(id),&p.meshes);
    p.root=scene.root;
    if(scene.unknown){p.meshes.count=0;p.meshes.partial=true;}
}
bool Current(const Sample& s,const Roster& roster,unsigned world,unsigned view,Tick now){
    if(s.fault||!s.view||s.view!=view||!world||s.world!=world||s.epoch!=epoch.load()||
       !Fresh(s.received,s.issued)||!Fresh(now,s.received)||!Fresh(now,s.issued)||!s.pass)return false;
    for(unsigned i=0;i<roster.size;++i)if(roster.rows[i]==s.pair){
        return s.placement==pairlease::PlacementGen(s.pair.car)&&
            s.revision==pairpass::Revision(s.pair.car)&&
            Stable(s.car,s.pair.car)&&Stable(s.driver,s.pair.driver);
    }
    return false;
}
void Report(const Sample& s){
    logger::Write("OBS system=traffic.render event=batch vehicle=%08X driver=%08X world=%08X view=%08X pass=%X worker=%d age_ms=%llu depth_bound=%d params_bound=%d groups=%u gpu_groups=%u rows=%u partial=%d car_meshes=%u car_live=%03X car_member=%03X car_list=%03X driver_meshes=%u driver_live=%03X driver_member=%03X driver_list=%03X pixels=unknown",
        s.pair.car,s.pair.driver,s.world,s.view,s.pass,s.worker,s.received-s.issued,s.depth,s.params,s.groups,s.gpu,s.checked,
        s.partial||s.car.meshes.partial||s.driver.meshes.partial,s.car.meshes.count,s.car.verified,s.car.members,s.car.listed,
        s.driver.meshes.count,s.driver.verified,s.driver.members,s.driver.listed);
}
}
void Install(){
    static std::atomic_flag once=ATOMIC_FLAG_INIT;
    if(once.test_and_set())return;
    const auto b=game::Base();
    const bool valid=Supported(b);
    auto original=reinterpret_cast<void*>(b+recordRva);
    const bool direct=valid&&hook::RedirectCall(b+0x2b81812,original,reinterpret_cast<void*>(&Record<false>));
    const bool worker=direct&&hook::RedirectCall(b+0x2b824ea,original,reinterpret_cast<void*>(&Record<true>));
    readbackEnabled=worker&&AttachMeter(b);
    enabled=worker;
    logger::Write("OBS system=traffic.render event=install signatures=%d direct=%d worker=%d native_meter=%d pixels=unknown",valid,direct,worker,readbackEnabled.load());
}
bool Enabled(){return enabled.load();}
void Reset(){++epoch;}
void Frame(unsigned world,const Roster& roster){
    if(!Enabled())return;
    auto now=GetTickCount64();
    if(lastWorld!=world){Reset();lastWorld=world;cursor=0;}
    auto view=world&&roster.size?MainView():0;
    if(!view)Reset();
    unsigned state=Complete;
    if(slot.state.compare_exchange_strong(state,Writing)){
        auto& s=slot.sample;
        if(Current(s,roster,world,view,now))Report(s);else ++expired;
        slot.state.store(Empty);
    }
    state=Published;
    if(slot.state.compare_exchange_strong(state,Writing)){
        if(!Fresh(now,slot.sample.issued)||slot.sample.view!=view||slot.sample.epoch!=epoch.load()){
            ++expired;slot.state.store(Empty);
        }else slot.state.store(Published);
    }
    state=Empty;
    if(view&&roster.size&&slot.state.compare_exchange_strong(state,Writing)){
        auto& s=slot.sample;s={};
        s.issued=now;s.view=view;s.world=world;s.epoch=epoch.load();
        s.pair=roster.rows[cursor++%roster.size];
        s.revision=pairpass::Revision(s.pair.car);
        s.placement=pairlease::PlacementGen(s.pair.car);
        Snapshot(s.pair.car,s.car);Snapshot(s.pair.driver,s.driver);
        slot.state.store(Published);
    }else if(view)++dropped;
    if(now-lastLog>=5000){
        lastLog=now;
        logger::Write("OBS system=traffic.render event=summary roster=%u selected=%08X passes=%u other_view=%u expired=%u busy=%u capped=%u faults=%u native_copies=%u previous_complete=%u pending=%u removed=%u pixels=unknown",
            roster.size,view,seen.exchange(0),otherView.exchange(0),expired.exchange(0),dropped.exchange(0),oversize.exchange(0),
            faults.load(),nativeCopies.exchange(0),finished.exchange(0),pending.exchange(0),lostDevice.load());
        if(faults.load()>=3||lostDevice.load())enabled=false;
    }
}
}
#endif
