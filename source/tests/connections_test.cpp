#include "runtimeforms.h"
#include "pilotlayout.h"
#include "vehiclelinks.h"
#include <cstdio>
#include <string_view>

namespace {
bool Scan(vehiclelinks::Visitor visit,void* context,framework::ScanCursor& cursor){if(visit)visit(42,context);cursor={};return true;}
std::uint32_t Owned(){return 7;}
std::uint32_t Driver(std::uint32_t){return 8;}
bool Used(std::uint32_t){return true;}
void Note(std::uintptr_t id,void* context){*static_cast<std::uintptr_t*>(context)=id;}
}
int main(){
    int checks=0,failed=0;auto check=[&](bool ok,const char* name){++checks;if(!ok){++failed;std::printf("FAIL: %s\n",name);}};
    runtimeforms::Range range{"OtherPlugin.esm",0x900,3};
    check(bool(range.At(0))&&range.At(0).local==0x900&&range.At(2).local==0x902,"resource ranges work independently of the shipped plugin name");
    check(!range.At(3)&&!runtimeforms::Range{"Other.esm",0xFFFFFF,2}.At(0),"range boundaries and overflow cannot create unrelated identities");
    check(!runtimeforms::Key{nullptr,1}&&!runtimeforms::Key{"",1}&&!runtimeforms::Key{"Other.esm",0}&&!runtimeforms::Key{"Other.esm",0x1000000},"malformed stable keys fail empty");
    vehiclelinks::Services services{Scan,Owned,Driver,Used};
    check(bool(services)&&!vehiclelinks::Services{}&&!vehiclelinks::Services{Scan,Owned,Driver},"a complete connection is required before snapshot publication");
    framework::ScanCursor cursor;std::uintptr_t observed=0;
    check(services.scan(Note,&observed,cursor)&&observed==42&&services.owned()==7&&services.driver(42)==8&&services.inUse(42),"the same consumer contract accepts independent discovery, flight and seat providers");
    std::printf("connections: %d checks, %d failures\n",checks,failed);return failed?1:0;
}
