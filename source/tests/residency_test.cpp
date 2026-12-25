#include "residency.h"
#include "railguard.h"
#include "stepreceipt.h"
#include <memory>
#include <cstdio>
#include <limits>
#include <cstdlib>
int checks=0;
void Check(bool ok){++checks;if(!ok){std::printf("FAIL check %d\n",checks);std::exit(1);}}
int main(){
    using namespace residency;
    Check(Attached(9)&&Attached(10)&&!Attached(3)&&!Attached(6)&&!Attached(11));
    Check(CanQueue(0x10508,0,0x40)&&CanQueue(0x410508,0,0x40));
    for(unsigned mask:{0x8u,0x400u,0x10000u,0x20u,0x800u})
        Check(!CanQueue(0x10508^mask,0,0x40));
    Check(!CanQueue(0x10508,4,0x40)&&!CanQueue(0x10508,0,0x4b));
    Check(SameBirth(4,4,12,12)&&!SameBirth(0,0,12,12)&&!SameBirth(4,5,12,12)&&!SameBirth(4,4,12,13));
    for(unsigned i=0;i<8192;++i){
        Facts f{bool(i&1),bool(i&2),bool(i&4),bool(i&8),bool(i&16),bool(i&32),
                bool(i&64),bool(i&128),bool(i&256),bool(i&512),bool(i&1024),bool(i&2048),bool(i&4096),340.,190.};
        Check((Decide(f)==State::Enter)==(i==(15+512+2048)));
        f.distance=855;
        Check((Decide(f)==State::Enter)==((i&~2048u)==(15+512)));
    }
    Facts f{true,true,true,true,false,false,false,false,false,true,false,true,false,190.,190.};
    Check(Decide(f)==State::Enter);f.distance=189;Check(Decide(f)==State::Near);
    f.distance=NAN;Check(Decide(f)==State::Near);f.distance=900;
    f.pending=true;Check(Decide(f)==State::Pending);f.member=true;f.pending=false;
    Check(Decide(f)==State::Resident);f.model=true;Check(Decide(f)==State::Root);
    f.liveBody=true;Check(Decide(f)==State::Refused);
    railguard::View v{0,0,20,0,1000};
    Check(!v.Outside(181,0,179,0,1001));
    Check(!v.Outside(201,0,-250,0,1001));
    Check(v.Outside(220,0,190,0,1001));
    Check(!v.Outside(220,0,190,0,1001,true));
    Check(!v.Outside(500,0,490,0,999)&&!v.Outside(500,0,490,0,1201));
    Check(!v.Outside(NAN,0,300,0,1001)&&!v.Outside(300,0,INFINITY,0,1001));
    Check(!railguard::View{}.Outside(410,0,400,0,1001));
    for(int x=-600;x<=600;++x)for(int dx=-25;dx<=25;++dx){
        const auto a=std::min(x,x+dx),b=std::max(x,x+dx);
        Check(v.Outside(x,0,x+dx,0,1001)==(a>180||b< -160));
    }
    using namespace stepreceipt;
    Check(railguard::TicketCurrent(20,270,true,true));
    Check(!railguard::TicketCurrent(20,271,true,true));
    Check(!railguard::TicketCurrent(20,21,true,false));
    Check(!railguard::TicketCurrent(20,21,false,true));
    Check(!railguard::TicketCurrent(20,19,false,false));
    Table t;auto s=t.Issue(7,10);
    auto guard=std::make_shared<Guard>(t,7,s);
    auto job=[guard](){};
    guard.reset();Check(t.Current(7,s));job();
    t.Resolve(7,s,true);Check(t.Of(7,s,12,true)==Receipt::Landed);
    s=t.Issue(7,15);
    {auto abandoned=std::make_shared<Guard>(t,7,s);Check(t.Current(7,s));}
    Check(t.Of(7,s,16,true)==Receipt::Dropped);
    s=t.Issue(7,20);t.Issue(7,21);Check(!t.Current(7,s));
    s=t.Issue(7,22);Check(t.Of(7,s,3000,true)==Receipt::Dropped&&!t.Current(7,s));
    t.Reset();Check(!t.Current(7,s));
    // The covered, off-grid car is entered even with a model and an active parent; nothing else changes.
    Facts o{true,true,true,true,false,false,true,false,false,true,true,true,false,400.,190.};
    Check(Decide(o)==State::Root);o.offGrid=true;Check(Decide(o)==State::Enter);
    o.covered=false;Check(Decide(o)==State::Root);o.covered=true;o.liveBody=true;Check(Decide(o)==State::Refused);
    o.liveBody=false;o.farReady=false;Check(Decide(o)==State::Wait);o.farReady=true;o.member=true;Check(Decide(o)==State::Root);
    Check(!OffGrid(250,0,50,0)&&OffGrid(310,0,50,0)&&OffGrid(0,-310,0,50)&&!OffGrid(299,299,1,1));
    std::printf("PASS residency, rail safety, service receipts %d checks\n",checks);
}
