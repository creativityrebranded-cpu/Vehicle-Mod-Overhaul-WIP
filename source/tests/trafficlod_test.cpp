#include "trafficlod.h"
#include <cstdio>
#include <random>
#include <cstdlib>
#include <limits>
using namespace trafficlod;
int checks=0;
void Check(bool yes){++checks;if(!yes){std::printf("FAIL %d\n",checks);std::exit(1);}}
int main(){
    using H=trafficpair::PairHealth;
    for(auto h:{H::Unproven,H::Healthy,H::Recovering,H::Broken}){
        Check(!PairAllowed(h,true,true));Check(!PairAllowed(h,true,false));
        Check(PairAllowed(h,false,true)==(h!=H::Broken));
        Check(PairAllowed(h,false,false)==(h==H::Healthy||h==H::Unproven));
    }
    Check(Pair(1,2)!=Pair(2,1)&&Pair(1,3)!=Pair(1,2));
    for(int i=0;i<16;i++)Check(TimeoutSafe(i&1,i&2,i&4,i&8)==!i);
    Check(FinalSite(392,399,190));Check(!FinalSite(392,400,190));
    Check(!FinalSite(180,191,190));Check(FinalSite(420,198,190));
    Check(!FinalSite(210,NAN,190));Check(!FinalSite(INFINITY,0,190));
    Pressure pressure;pressure.Sample(50,1024,0);
    Check(!pressure.Allow(2049,351));Check(pressure.Allow(2050,351));Check(pressure.Allow(51,300));
    pressure.Sample(2050,2048,16);Check(!pressure.Allow(2051,500));Check(pressure.Allow(4050,500));
    // From the logs: the crash (1197 MB of commit) still refuses far cars; the drive with 1025 MB free RAM had about 20 GB of commit.
    Pressure crash,drive;crash.Sample(100,1197,0);drive.Sample(100,20195,0);
    Check(!crash.Allow(101,600));Check(drive.Allow(101,600));
    std::vector<Demand> wait{{3,500},{2,220,false},{1,250},{4,NAN}};
    Reserve(wait,0);Check(wait.size()==2&&Admitted(wait,1)&&!Admitted(wait,2)&&!Admitted(wait,3));
    Reserve(wait,Capacity-1);Check(wait.empty());
    std::mt19937 random(29784);
    for(unsigned n=0;n<500;++n){
        std::vector<Demand> pool;
        for(unsigned i=0;i<130;++i)pool.push_back({i,190.+double(random()%1200)});
        const auto used=random()%110;auto out=pool;
        Reserve(out,used);
        Check(out.size()<=Capacity-std::min<unsigned>(used,Capacity));
        std::shuffle(pool.begin(),pool.end(),random);
        auto again=pool;Reserve(again,used);
        Check(out.size()==again.size());
        for(unsigned i=0;i<out.size();++i){
            Check(out[i].id==again[i].id);
            if(i)Check(out[i-1].metres<=out[i].metres);
        }
        for(auto& x:pool)Check(Admitted(out,x.id)==(!out.empty()&&Band(x.metres)<=Band(out.back().metres)));
    }
    std::printf("PASS unified LOD %d checks\n",checks);
}
