#include "passscene.h"
#include "residency.h"
#include <cstdio>
#include <array>
#include <cstring>
#define CHECK(x) do{if(!(x)){printf("FAIL line %d\n",__LINE__);return 1;}}while(false)
using namespace pairpass;
static unsigned char self[4]={0x48,0x8b,0xc1,0xc3};
namespace game {std::uintptr_t Base(){return reinterpret_cast<Ptr>(self)-0x3373a0;}}
struct Block {
    std::array<unsigned char,1024> mem{};
    Ptr ptr(){return reinterpret_cast<Ptr>(mem.data());}
    template<class T> void put(unsigned i,T value){std::memcpy(mem.data()+i,&value,sizeof(value));}
};
static unsigned calls{};
static void Set(Ptr,unsigned b,unsigned mode,int a,int c,unsigned* u,short* s){
    if(b==0x1800000&&mode==2&&!a&&!c&&!u&&!s)++calls;
}
int main(){
    SeatKey queued{1,2,3,4,5,Revision(12),9},current=queued;
    CHECK(queued.Current(current));current.instance=11;CHECK(!queued.Current(current));
    Revoke(12);current=queued;current.revision=Revision(12);CHECK(!queued.Current(current));
    Block vt,write;vt.put(0xd8,reinterpret_cast<Ptr>(Set));write.put(0,vt.ptr());
    Convert(write.ptr(),0x1800000);CHECK(calls==1);
    Block ref,loaded,root,parent,mesh,table,list;
    ref.put(off::kRefLoadedData,loaded.ptr());
    CHECK(!passscene::Inspect(ref.ptr()).Ready());
    loaded.put(8,root.ptr());root.put(0,vt.ptr());root.put(0x38,parent.ptr());
    vt.put(0x20,reinterpret_cast<Ptr>(self));
    root.put(off::kNodeChildCount,(unsigned short)1);root.put(off::kNodeChildren,list.ptr());
    list.put(0,mesh.ptr());mesh.put(0,table.ptr());
    table.put(0x48,reinterpret_cast<Ptr>(self));table.put(0x50,reinterpret_cast<Ptr>(self));
    table.put(0x10,game::Base()+0x2bd5580);
    mesh.put(0x1f0,0xffffffu);
    CHECK(!passscene::Inspect(ref.ptr()).Ready());
    mesh.put(0x1f0,8u);
    CHECK(passscene::Inspect(ref.ptr()).Ready());
    for(auto node:{&parent,&root,&mesh}){
        node->put(0x118,1u);auto s=passscene::Inspect(ref.ptr());
        CHECK(s.culled==1&&!s.Ready());node->put(0x118,0u);
    }
    root.put(off::kNodeWorldT,5.f);CHECK(!passscene::Inspect(ref.ptr()).Ready());
    root.put(off::kNodeWorldT,0.f);root.put(0x38,Ptr(0));CHECK(!passscene::Inspect(ref.ptr()).Ready());
    CHECK(!passscene::Inspect(1).Ready());
    SeatKey k{1,2,3,4,5};CHECK(k.Current(k));
    for(auto changed:{SeatKey{0,2,3,4,5},SeatKey{1,3,3,4,5},SeatKey{1,2,4,4,5},SeatKey{1,2,3,5,5},SeatKey{1,2,3,4,6}})CHECK(!k.Current(changed));
    Recovery t;CHECK(t.Claim()&&t.Claim()&&t.Claim()&&!t.Claim());
    Recovery stale;stale.current=false;CHECK(!stale.Claim());
    for(int m=0;m<128;++m){
        const bool want=(m&0x30)==0x30&&!(m&0x4c)&&((m&3)!=2);
        CHECK(Recoverable(m&1,m&2,m&4,m&8,m&16,m&32,m&64)==want);
    }
    Trial trial;
    CHECK(!trial.Update(1,false,true,true,1,2,3,0,0));
    CHECK(trial.Update(50,true,true,true,1,2,3,0,0));
    CHECK(trial.Update(150,false,true,false,1,2,3,1,0));
    CHECK(!trial.Update(250,true,true,false,1,9,3,1,0));
    CHECK(!trial.Update(350,true,true,true,1,2,3,0,0));
    CHECK(trial.Update(6000,true,true,true,1,2,3,0,0));
    for(int i=1;i<=8;++i)CHECK(trial.Update(6000+i*100,true,true,false,1,2,3,0,0));
    CHECK(!trial.Update(6900,true,true,false,1,2,3,0,0));
    CHECK(trial.Update(12000,true,true,true,1,2,3,0,0));
    CHECK(!trial.Update(12401,false,true,false,1,2,3,1,0));
    puts("PASS native pointer ABI, scene graph, stale seat jobs, 128 recovery combinations, trial expiry and stall fallback");
}
