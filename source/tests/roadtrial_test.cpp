#include "roadtrial.h"
#include "lifecycle_cover.h"
#include <cstdio>
#include <limits>
#define CHECK(x) do {if(!(x)){std::printf("failed line %d\n",__LINE__);return 1;}}while(false)
using namespace roadtrial;
int main(){
    for(unsigned m=0;m<8192;m++){
        Physics p{17,23,4,4,1000,1,true,true};
        if(m&Binding)p.body++;
        if(m&Action)p.registered=false;
        if(m&Stale)p.step=799;
        if(m&Motion)p.dynamic=false;
        if(m&Wheels)p.touching=2;
        CHECK(Missing(p,17,23,1000,{!(m&Hooks),!(m&Model),!(m&Seat),!(m&Road),!(m&Ahead),!(m&Lease),bool(m&Lost),!(m&Pose)})==m);
    }
    Physics reused{3,5};
    CHECK(!reused.Same(4,5)&&!reused.Same(3,0x1000005)&&reused.Same(3,5));
    Point a{1,1,1};
    CHECK(Recent(1,1,400,100,a,{9,1,1})&&!Recent(1,2,400,100,a,a));
    CHECK(!Recent(1,1,401,100,a,a)&&!Recent(1,1,99,100,a,a)&&!Recent(1,1,200,100,a,{1,1,4}));
    CHECK(Shared(a,{1.5,1,1})&&!Shared(a,{1,1,2}));
    CHECK(Surface(a,a,1,1,2,3)&&!Surface(a,a,1,3,2,3)&&!Surface(a,a,.4,1,2,3));
    CHECK(!Surface(a,{1,1,-2},1,1,2,3));
    for(unsigned n=1;n<=512;++n){
        bool seen[512]{};
        for(unsigned c=0;c<n;c+=2){
            unsigned count=0;
            for(unsigned i=0;i<n;++i)if(Selected(i,n,c)){seen[i]=true;++count;}
            CHECK(count==(n==1?1:2));
        }
        for(unsigned i=0;i<n;++i)CHECK(seen[i]);
    }
    Streak t;
    for(unsigned i=100;i<=600;i+=100)CHECK(t.Update(i,1,2,3,0)==(i==600));
    CHECK(!t.Update(650,1,2,4,0)&&!t.Update(850,1,2,4,Action)&&!t.start);
    CHECK(!t.Update(900,1,2,4,0)&&!t.Update(1410,1,2,4,0)&&!t.Update(1510,1,3,4,0));
    float x,y;
    CHECK(Approach(0,-1,0,x,y)&&y==34&&!Approach(10,10,0,x,y));
    CHECK(!Approach(0,0,std::numeric_limits<double>::infinity(),x,y));
    using namespace lifecycle;
    CoverList list;
    auto issue=[](Work work){
        auto t=std::make_shared<Request>();t->epoch=std::make_shared<Epoch>();t->generation=1;
        t->deferred=true;t->work=work;t->state=Request::Queued;return t;
    };
    unsigned calls=0;bool retry=false;double longest=0;
    auto child=issue([&](){++calls;retry=true;return 0;});
    list.Add(issue([&](){list.Add(child);return 1;}));
    auto drain=[&](){return list.Run(5,[]{return 0.;},longest,&retry);};
    CHECK(drain()==1&&!calls&&list.Size()==1);
    CHECK(drain()==1&&calls==1&&list.Size()==1);
    list.TakeAll().front()->Run();
    CHECK(calls==1&&child->state==Request::Done);
    auto stale=issue([&](){++calls;return 1;});++stale->epoch->value;list.Add(stale);
    CHECK(drain()==1&&calls==1);
    std::puts("PASS 8192 masks, 512 fleet sizes, identity, coverage, continuity and interrupted cover");
}
