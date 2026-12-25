#include "cellgrid.h"
#include "cellwatch.h"
#include "cellstream.h"
#include <limits>
#include <cstdio>

int main() {
    int checks = 0, failed = 0;
    auto check = [&](bool ok, const char* label) { ++checks; if (!ok) { ++failed; std::printf("FAIL %s\n", label); } };
    check(cellgrid::Of(0.0f) == 0 && cellgrid::Of(50.0f) == 0 && cellgrid::Of(99.9f) == 0, "the first 100 m are cell 0");
    check(cellgrid::Of(100.0f) == 1 && cellgrid::Of(1568.5f) == 15, "positive positions truncate to their 100 m cell");
    check(cellgrid::Of(-0.5f) == -1 && cellgrid::Of(-50.0f) == -1 && cellgrid::Of(-99.9f) == -1, "just below zero is cell -1, not 0");
    check(cellgrid::Of(-100.0f) == -1 && cellgrid::Of(-100.5f) == -2, "an exact negative boundary stays in its cell (FUN_140595DF0 keeps t when the fraction is 0)");
    check(cellgrid::Of(-420.7f) == -5 && cellgrid::Of(-1107.1f) == -12, "run positions map to the engine's cells");
    const auto inf=std::numeric_limits<float>::infinity();
    check(!cellgrid::Valid(inf,0)&&!cellgrid::Valid(0,-inf)&&!cellgrid::Valid(std::numeric_limits<float>::quiet_NaN(),1),"nonfinite");
    check(cellgrid::Valid(-3276800,3276799)&&!cellgrid::Valid(3276800,0)&&!cellgrid::Valid(0,-3276900),"grid bounds");
    using namespace cellstream;
    Coordinator c;
    constexpr Key a{42,-4,3}, b{42,-4,4}, other{43,-4,3};
    c.Begin(1,10);
    check(c.Miss({},10,true)==Decision::Refuse&&c.Miss({4,40000,0},10,true)==Decision::Refuse,"invalid key");
    check(c.Miss(a,10,true)==Decision::Submit,"first");
    check(c.Miss(a,11,true)==Decision::Observe&&c.Miss(b,11,true)==Decision::Observe,"dedup and pressure");
    c.Finish(b);
    check(c.Miss(other,12,true)==Decision::Observe,"other completion cannot release active request");
    c.Finish(a);
    check(c.Miss(a,13,true)==Decision::Refuse&&c.Miss(other,13,true)==Decision::Submit,"one submit per key, separate worlds");
    c.Begin(1,1012);
    check(c.Miss(b,1012,true)==Decision::Observe,"before deadline");
    c.Begin(1,1013);
    check(c.Miss(other,1013,true)==Decision::Refuse&&c.Missed()==1&&!c.Paused(),"one timeout closes only that cell");
    check(c.Miss(b,1013,true)==Decision::Submit,"the next cell is still requested");
    c.Begin(1,2013);
    check(c.Missed()==2&&!c.Paused(),"two timeouts, still loading");
    constexpr Key third{42,-4,5},fourth{42,-4,6};
    check(c.Miss(third,2013,true)==Decision::Submit,"third request");
    c.Begin(1,3013);
    check(c.Paused()&&c.Miss(fourth,3013,true)==Decision::Observe,"three timeouts stop further native submits");
    c.Begin(2,1014);
    check(c.Miss(a,1014,false)==Decision::Observe&&c.Miss(b,1014,false)==Decision::Observe,"passive only");
    check(c.Miss(a,1263,false)==Decision::Observe&&c.Miss(a,1264,false)==Decision::Refuse,"passive deadline");
    c.Begin(3,2000);
    for(int i=0;i<256;++i) {
        Key k{7,i,-i};
        check(c.Miss(k,2000,true)==Decision::Submit,"distinct coordinate");
        c.Finish(k);
    }
    check(c.Miss(a,2000,true)==Decision::Refuse,"bounded table");
    c.Begin(4,2001);
    check(c.Miss(a,2001,true)==Decision::Submit,"new generation drops old interest");
    c.Submitted(15);
    check(!c.Paused(),"below budget");
    c.Submitted(16);c.Finish(a);
    check(c.Paused()&&c.Miss(b,2001,true)==Decision::Observe&&c.Miss(b,2251,true)==Decision::Refuse,"budget exhausted, observe only");
    c.Begin(5,2252);
    check(!c.Paused()&&c.Miss(a,2252,true)==Decision::Submit,"new cover resumes");
    const auto stamp=cellwatch::Pack(cellwatch::Stage::Final,-32768,32767,cellwatch::mask-100);
    check(cellwatch::Axis(stamp>>16)==-32768&&cellwatch::Axis(stamp)==32767,"watch signed grids");
    check(cellwatch::Age(stamp,2899)==3000&&cellwatch::Age(stamp,2898)==2999,"watch wrap and threshold");
    check(cellwatch::Name(stamp)[0]=='s'&&cellwatch::Name(0)[0]=='i',"watch stage");
    std::printf("cellgrid: %d checks, %d failures\n", checks, failed);
    return failed ? 1 : 0;
}
