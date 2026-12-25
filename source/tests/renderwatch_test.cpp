// Exercise the production reader, including SEH boundaries and handoff, without a game process.
#include "../src/renderwatch.cpp"
#include <cstdio>
#include <thread>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <vector>
#define CHECK(expr) do{if(!(expr)){std::printf("failure %d %s\n",__LINE__,#expr);return 1;}}while(false)
namespace {
using P=std::uintptr_t;
P base{},forms[3]{};
struct Block {
    alignas(16) unsigned char bytes[2048]{};
    P addr(){return reinterpret_cast<P>(bytes);}
    template<class T>void put(unsigned i,T v){if(i+sizeof v>sizeof bytes)std::abort();std::memcpy(bytes+i,&v,sizeof v);}
};
unsigned batches{},forwarded{};
void FakeRecord(P a,P b,P c,P d,P e){if(a==10&&b==11&&c==12&&d==13&&e==14)++forwarded;}
P FakeCopy(P a,P b,P c){return a+b+c;}
}
namespace game {std::uintptr_t Base(){return base;}}
namespace runtimeforms {std::uintptr_t LookupChecked(std::uint32_t id){return id<3?forms[id]:0;}}
namespace logger {void Write(const char* msg,...){if(std::strstr(msg,"event=batch"))++batches;}}
namespace hook {bool RedirectCall(std::uintptr_t,void*,void*){return false;}}
int main(){
    using namespace renderwatch;
    base=reinterpret_cast<P>(VirtualAlloc(nullptr,0x6200000,MEM_RESERVE|MEM_COMMIT,PAGE_READWRITE));
    CHECK(base&&!Supported(base));
    auto set=[&](P offset,auto value){std::memcpy(reinterpret_cast<void*>(base+offset),&value,sizeof value);};
    Block mgr,table,gen,ctx,view,renderGen,geometry,geoGen,col,map,nodes,mask;
    Block ref,loaded,root,vt,parent,actor,pass,args,keys,graph,textures,buffers,tex,buf,packet,groups,list,rows;
    constexpr unsigned cam=0x05000003,mesh=0x07000005;
    set(0x5fb08e8,mgr.addr());set(0x5975168,table.addr());set(0x5975078,geometry.addr());
    mgr.put(0x4e1,1u);mgr.put(0x3d0,cam);mgr.put(0x3d4,cam+1);
    table.put(16,gen.addr());table.put(8,renderGen.addr());table.put(0xdc,64u);
    gen.put(3,0x505u);renderGen.put(3,5u);ctx.put(0x108,view.addr());view.put(0x24,cam);
    CHECK(MainView()==cam&&ViewMatches(base,ctx.addr(),cam));
    mgr.put(0x4e0,(unsigned char)1);CHECK(MainView()==cam+1);
    mgr.put(0x4e0,(unsigned char)0);gen.put(3,4u);CHECK(!MainView());gen.put(3,5u);
    renderGen.put(3,1u);CHECK(!ViewMatches(base,ctx.addr(),cam));renderGen.put(3,5u);
    ctx.put(0x140,6u);CHECK(!ViewMatches(base,ctx.addr(),cam));ctx.put(0x140,0u);
    geometry.put(8,geoGen.addr());geometry.put(0xdc,64u);geometry.put(0x150,col.addr());
    col.put(8,map.addr());map.put(8,nodes.addr());nodes.put(40,root.addr());geoGen.put(5,7u);
    set(0x5fc3618,4u);set(0x5fc3620,mask.addr());mask.put(2,0x40u);
    forms[1]=ref.addr();forms[2]=actor.addr();ref.put(off::kRefLoadedData,loaded.addr());
    loaded.put(off::kLoadedData3D,root.addr());root.put(0x38,parent.addr());root.put(0,vt.addr());
    set(0x3373a0,0xc3c18b48u);vt.put(0x48,base+0x3373a0);vt.put(0x50,base+0x3373a0);
    vt.put(0x10,base+0x2bd5580);root.put(0x1f0,mesh);
    pass.put(0,base+ordinary);pass.put(16,0x98u);
    args.put(0,keys.addr());args.put(8,graph.addr());keys.put(0,12u);keys.put(8,-1);
    keys.put(16+32*4,P(44));keys.put(16+32*10,P(45));
    graph.put(8,1u);graph.put(16,textures.addr());graph.put(24,1u);graph.put(32,buffers.addr());
    textures.put(0xb8,P(44));textures.put(200,tex.addr());tex.put(0x58,P(123));
    buffers.put(0x78,P(45));buffers.put(0x48,buf.addr());buf.put(0xa0,P(234));
    CHECK(Bound(args.addr(),4,true)&&Bound(args.addr(),10,false));
    graph.put(8,maxGraph+1);CHECK(!Bound(args.addr(),4,true));graph.put(8,1u);
    packet.put(0,2u);packet.put(8,groups.addr());groups.put(16,list.addr());groups.put(64+24,2u);
    list.put(0,rows.addr());list.put(8,rows.addr()+24);rows.put(8,0xc0000005u);
    enabled=true;
    Roster roster{};roster.rows[0]={1,2};roster.size=1;
    Frame(1,roster);CHECK(slot.state==Published);
    auto capture=[&](Sample& s){return Capture(pass.addr(),ctx.addr(),args.addr(),packet.addr(),true,s);};
    auto s=slot.sample;
    CHECK(capture(s)&&s.worker&&!s.fault&&s.depth&&s.params&&s.gpu==1&&s.checked==1);
    CHECK(s.car.verified==1&&s.car.listed==1&&s.car.members==1&&!s.driver.listed);
    CHECK(Current(s,roster,1,cam,GetTickCount64()));
    CHECK(!Current(s,roster,2,cam,s.received)&&!Current(s,roster,1,cam+1,s.received));
    CHECK(!Current(s,roster,1,cam,s.issued+ttl+1));
    root.put(0x1f0,mesh+1);CHECK(!Current(s,roster,1,cam,s.received));root.put(0x1f0,mesh);
    auto stale=slot.sample;geoGen.put(5,8u);CHECK(capture(stale)&&!stale.car.verified&&!stale.car.listed);geoGen.put(5,7u);
    stale=slot.sample;nodes.put(40,actor.addr());CHECK(capture(stale)&&!stale.car.listed);nodes.put(40,root.addr());
    stale=slot.sample;pass.put(0,base+optional);pass.put(16,0x99u);CHECK(capture(stale)&&!stale.depth&&!stale.params);
    pass.put(0,base+ordinary);pass.put(16,0x98u);view.put(0x24,cam+1);CHECK(!capture(stale));view.put(0x24,cam);
    CHECK(Capture(1,ctx.addr(),args.addr(),packet.addr(),true,stale)&&stale.fault);
    slot.sample=s;slot.state=Complete;Frame(1,roster);CHECK(batches==1&&slot.state==Published);
    pairpass::Revoke(1);CHECK(!Current(slot.sample,roster,1,cam,GetTickCount64()));
    Reset();CHECK(!Current(s,roster,1,cam,s.received));
    std::vector<unsigned> many((maxRows+1)*6);
    list.put(0,reinterpret_cast<P>(many.data()));list.put(8,reinterpret_cast<P>(many.data()+many.size()));
    Sample large{};Batches(packet.addr(),large);CHECK(large.partial&&large.checked==maxRows);
    list.put(8,P(1));Sample broken{};Batches(packet.addr(),broken);CHECK(broken.partial);
    Receipt a{1,2,3,10},b{1,2,3,11};
    CHECK(Classify(a,b,9)==Status::Pending&&Classify(a,b,10)==Status::Done);
    CHECK(Classify(a,b,~Tick{})==Status::Removed&&Classify(b,a,20)==Status::Unknown);
    ++b.fence;CHECK(Classify(a,b,11)==Status::Unknown);
    CHECK(!Fresh(3,4)&&Fresh(99,99)&&!Fresh(1,0));
    std::atomic<unsigned> winners{};
    auto claim=[&]{unsigned state=Published;if(slot.state.compare_exchange_strong(state,Reading))++winners;};
    std::thread t1(claim),t2(claim),t3(claim);t1.join();t2.join();t3.join();
    CHECK(winners==1);
    Frame(1,roster);CHECK(slot.state==Reading);
    slot.state=Complete;Frame(0,{});CHECK(batches==1&&slot.state==Empty);
    // Real D3D12 software fence. Only the fixture owns and signals it.
    using Microsoft::WRL::ComPtr;
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12Fence> fence;
    CHECK(SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))));
    CHECK(SUCCEEDED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))));
    CHECK(SUCCEEDED(D3D12CreateDevice(adapter.Get(),D3D_FEATURE_LEVEL_11_0,IID_PPV_ARGS(&device))));
    CHECK(SUCCEEDED(device->CreateFence(0,D3D12_FENCE_FLAG_NONE,IID_PPV_ARGS(&fence))));
    Block renderer,cmd,control,label;
    set(0x61fac30,renderer.addr());renderer.put(0x140,control.addr());
    label.put(24,reinterpret_cast<P>(fence.Get()));control.put(8,label.addr());
    ctx.put(0x138,cmd.addr());cmd.put(0x108,1u);cmd.put(0xc8,label.addr());
    auto sampleTicket=[&](Tick k){cmd.put(0x88,k);control.put(16,k);ObserveCopy(ctx.addr(),0);};
    sampleTicket(1);sampleTicket(2);CHECK(nativeCopies==2&&pending==1&&finished==0);
    CHECK(SUCCEEDED(fence->Signal(2)));
    sampleTicket(3);CHECK(finished==1&&nativeCopies==3);
    cmd.put(0x108,9u);ObserveCopy(ctx.addr(),8);CHECK(nativeCopies==3);
    puts("PASS D3D12 WARP native fence outstanding, signaled and oversized slot rejection");
    VirtualFree(reinterpret_cast<void*>(base),0,MEM_RELEASE);
    base=reinterpret_cast<P>(&FakeRecord)-recordRva;
    enabled=false;Record<true>(10,11,12,13,14);Record<false>(10,11,12,13,14);
    CHECK(forwarded==2);
    base=reinterpret_cast<P>(&FakeCopy)-readbackRva;
    CHECK(Copy(11,22,33)==66);

    puts("PASS render observer D3D12 WARP, callback forwarding, view generations, depth and draw keys, pair/mesh reuse, worker contention, bounds, lifecycle, fault isolation and fence status");
}


