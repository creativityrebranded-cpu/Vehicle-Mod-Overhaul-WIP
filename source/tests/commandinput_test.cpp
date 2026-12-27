#include "commandinput.h"
#include "inputownership.h"
#include <cstdio>
#include <string>

int main(){
    using namespace bindings;using namespace bindlogic;
    int failures=0,checks=0;
    auto check=[&](bool good,const std::string& text){++checks;if(!good){++failures;std::printf("FAIL %s\n",text.c_str());}};
    commandinput::Bindings map;commandinput::Keys keys;commandinput::Pads pads{};
    for(std::size_t i=0;i<commandinput::Count;++i){
        std::string bad;map[i]=Parse(kDefs[i].spec,&bad);keys[i]=kDefs[i].defaultVk;
        check(bad.empty()&&!map[i].empty(),std::string("valid defaults: ")+kDefs[i].what);
    }
    pads[std::size_t(Action::Boost)]=kLS;pads[std::size_t(Action::VerticalBoost)]=kY;
    pads[std::size_t(Action::DriverExit)]=kB;pads[std::size_t(Action::BoardPassenger)]=kA;pads[std::size_t(Action::PullDriver)]=kA;
    // Double N opens the garage (2026-12-26): its first press must never also summon.
    {
        constexpr auto summon=std::size_t(Action::Summon),garage=std::size_t(Action::Garage);
        const auto run=[&](std::initializer_list<std::pair<int,int>> presses,int& summons,int& garages,int& summonedAt){
            commandinput::Frame f;summons=garages=0;summonedAt=-1;
            for(int t=0;t<=2000;t+=10){
                commandinput::Sample s;s.context=kCtxFoot;s.allowed=true;
                for(const auto& p:presses)if(t>=p.first&&t<p.second)s.keys['N']=true;
                f.Update(map,keys,pads,s,std::uint64_t(t)+1000);
                if(f.triggered[summon]){++summons;summonedAt=t;}
                if(f.triggered[garage])++garages;
            }
        };
        int n=0,g=0,at=0;
        run({{100,180},{300,380}},n,g,at);check(n==0&&g==1,"double N opens the garage and never summons");
        run({{100,180},{470,900}},n,g,at);check(n==0&&g==1,"a held second press still only opens the garage");
        run({{100,180}},n,g,at);check(n==1&&g==0&&at>=480,"single N summons only after the double-tap window");
    }
    {
        check(keys[std::size_t(Action::NpcProfile)]==0x6F,"NPC profile default uses Numpad Divide");
        for(int key:keys)check(key!=0x78,"no command takes quickload by default");
        const auto custom=Parse("F9@foot");
        check(custom.size()==1&&custom.front().vk==0x78,"explicit F9 remains available");
        commandinput::PadRelease gate;
        commandinput::Sample s;s.context=kCtxGround;s.driving=true;
        s.pad=kLUp|kLS|kRT;s.axes.ly=1;s.axes.rt=1;
        gate.Filter(s,true);
        check(!s.pad&&!s.axes.ly&&!s.axes.rt,"reload suppresses prior analog and button input");
        commandinput::Frame frame;frame.Update(map,keys,pads,s,0);
        s.pad=kLUp|kLS|kRT;s.axes.ly=1;s.axes.rt=1;s.keys['V']=true;
        gate.Filter(s,false);frame.Update(map,keys,pads,s,20);
        check(frame.triggered[std::size_t(Action::HoverToggle)]&&!s.pad&&!s.axes.ly&&!s.axes.rt,"V works with held pad controls");
        s.pad=kLDown|kB;s.axes.ly=-1;s.keys['V']=false;gate.Filter(s,false);
        check(s.pad==(kLDown|kB)&&s.axes.ly==-1,"fresh pad input and reversed axis accepted");
        s.pad=kLS;gate.Filter(s,false);
        check(s.pad==kLS,"released toggle can be pressed again");
        for(std::size_t i=0;i<commandinput::Count;++i){
            std::string bad;
            const auto lite=Parse(LiteSpec(Action(i)),&bad);
            check(bad.empty(),"Lite binding syntax");
            if(i==std::size_t(Action::HoverToggle))check(lite.size()==1&&lite.front().defaultKeyboard&&InCtx(lite.front(),kCtxGround)&&!InCtx(lite.front(),kCtxFoot),"Lite toggle only in vehicle");
            if(i==std::size_t(Action::Gear))check(lite.size()==1&&!InCtx(lite.front(),kCtxGround)&&InCtx(lite.front(),kCtxHover),"Lite gear only while flying");
            if(i==std::size_t(Action::Summon)||i==std::size_t(Action::NpcProfile)||i==std::size_t(Action::Cruise)||i==std::size_t(Action::HudEdit))check(lite.empty(),"Lite excludes auxiliary controls");
        }
    }
    {
        constexpr auto swap=std::size_t(Action::PassengerExit),gear=std::size_t(Action::Gear);
        auto local=map;
        for(auto context:{kCtxGround,kCtxHover,kCtxVtol}){
            commandinput::Sample s;s.context=context;s.driving=true;s.passengerDriver=true;
            commandinput::Frame f;
            f.Update(local,keys,pads,s,0);
            s.pad=kA;f.Update(local,keys,pads,s,50);s.pad=0;f.Update(local,keys,pads,s,120);
            check(f.triggered[swap]&&!f.triggered[gear],"passenger pad tap returns control without a gear change");
            s.pad=kA;f.Update(local,keys,pads,s,200);f.Update(local,keys,pads,s,800);
            if(context!=kCtxGround)check(f.triggered[std::size_t(Action::LiftDown)],"passenger retains pad hold descent");
            s.pad=0;f.Update(local,keys,pads,s,900);
            check(!f.triggered[swap],"holding descent never returns control");
            s.passengerDriver=false;f.Update(local,keys,pads,s,1000);
            s.pad=kA;f.Update(local,keys,pads,s,1100);s.pad=0;f.Update(local,keys,pads,s,1180);
            check(!f.triggered[swap]&&f.triggered[gear],"ordinary driver keeps pad gear");
        }
        local[swap]=Parse("P:tap@passenger, Pad:RB:tap@passenger");
        for(auto context:{kCtxPassenger,kCtxGround,kCtxHover}){
            commandinput::Sample s;s.context=context;s.driving=s.passengerDriver=context!=kCtxPassenger;
            commandinput::Frame f;f.Update(local,keys,pads,s,0);
            s.keys['G']=true;f.Update(local,keys,pads,s,50);s.keys['G']=false;f.Update(local,keys,pads,s,100);
            check(!f.triggered[swap],"old G is inactive after a rebind");
            s.keys['P']=true;f.Update(local,keys,pads,s,150);s.keys['P']=false;f.Update(local,keys,pads,s,200);
            check(f.triggered[swap],"rebound keyboard toggles both ways");
            s.pad=kRB;f.Update(local,keys,pads,s,300);
            check(!f.triggered[std::size_t(Action::Boost)],"handback takes precedence over same-button boost");
            s.pad=0;f.Update(local,keys,pads,s,380);const bool immediate=f.triggered[swap];
            f.Update(local,keys,pads,s,700);
            check(immediate||f.triggered[swap],"rebound controller toggles both ways");
            s.keys['P']=true;f.Update(local,keys,pads,s,800);
            s.allowed=false;s.keys['P']=false;f.Update(local,keys,pads,s,850);
            s.allowed=true;f.Update(local,keys,pads,s,900);
            check(!f.triggered[swap],"menu transition cancels a pending passenger tap");
        }
        commandinput::ExitWatch watch;
        watch.Refused(1,'E',true,true,10);watch.Refused(1,'E',true,false,20);
        check(!watch.Refused(1,'E',true,false,1519)&&watch.Refused(1,'E',true,false,1520)&&!watch.Refused(1,'E',true,false,4000),"native exit retry fires once after 1500 ms");
        watch.Refused(1,'E',true,true,4010);watch.Refused(1,'E',true,false,4020);
        check(!watch.Refused(2,'E',true,false,6000),"no exit retry across seats");
        watch.Refused(2,'E',true,true,6010);watch.Refused(2,'E',true,false,6020);
        check(!watch.Refused(2,'P',true,false,8000),"exit rebind cancels pending retry");
        watch.Refused(2,'P',true,true,8010);watch.Refused(2,'P',true,false,8020);
        watch.Refused(2,'P',false,false,8100);
        check(!watch.Refused(2,'P',true,false,10000),"no exit retry after menu or focus loss");
    }
    bool clean=true;
    for(std::size_t i=0;i<commandinput::Count;++i)for(std::size_t j=i+1;j<commandinput::Count;++j){
        if(!LayersOverlap(kDefs[i].layer,kDefs[j].layer))continue;
        if((Action(i)==Action::Boost&&Action(j)==Action::ThrottleLock)||(Action(j)==Action::Boost&&Action(i)==Action::ThrottleLock))continue;
        for(bool pad:{false,true})for(const auto& a:map[i])for(const auto& b:map[j])
            if(commandinput::Conflict(a,keys[i],pads[i],b,keys[j],pads[j],pad)){
                clean=false;std::printf("CLASH %s / %s (%s)\n",kDefs[i].what,kDefs[j].what,pad?"pad":"keyboard");
            }
    }
    check(clean,"complete default map has no conflicting commands");
    for(std::size_t i=0;i<commandinput::Count;++i)for(bool controller:{false,true}){
        const auto slots=DeviceSlots(map[i],controller,keys[i],pads[i]);
        // Their keyboard jobs moved to the one follower key (2026-12-26); the follower key has no pad default yet.
        const auto a=Action(i);
        const bool retired=!controller&&(a==Action::Stance||a==Action::RecallEscorts||a==Action::CrewDrive||a==Action::ClearFocus);
        const bool noPad=controller&&(a==Action::Garage||a==Action::FollowerOrder||a==Action::FollowerStance||a==Action::FollowerCome);
        check(!slots.empty()||retired||noPad,std::string("complete device: ")+kDefs[i].what+(controller?" pad":" keyboard"));
        for(const auto& slot:slots){
            const auto& alt=map[i][slot.index];
            for(unsigned c=1;c<=kCtxEditor;c<<=1){
                if(!InCtx(alt,std::uint8_t(c)))continue;
                // Unscoped HUD toggle is tested in real HUD contexts, not every menu.
                if(!alt.ctx&&c!=kCtxFoot&&c!=kCtxEditor)continue;
                commandinput::Sample input;input.context=std::uint8_t(c);input.driving=(c&kCtxVehicle)!=0;
                input.placement=kDefs[i].layer==Layer::Placement;
                if(!input.Available(i))continue;
                commandinput::Frame frame;frame.Update(map,keys,pads,input,0);
                std::array<bool,commandinput::Count> fired{};
                auto step=[&](bool down,std::uint64_t now){
                    input.keys.fill(false);input.pad=0;
                    if(controller){if(down)input.pad=slot.in.pad|slot.in.mod;}
                    else if(down)input.keys[std::size_t(slot.in.vk)]=true;
                    frame.Update(map,keys,pads,input,now);
                    for(std::size_t n=0;n<fired.size();++n)fired[n]=fired[n]||frame.triggered[n];
                };
                step(true,100);
                if(alt.gesture==Gesture::Hold){step(true,700);step(true,800);step(false,900);}
                else if(alt.gesture==Gesture::Double){step(false,160);step(true,220);step(false,270);step(false,650);}
                else {step(false,200);step(false,550);}
                check(fired[i],std::string("reachable ")+kDefs[i].what+(controller?" pad ":" key ")+std::to_string(c));
                for(std::size_t n=0;n<fired.size();++n){
                    if(n==i||!fired[n])continue;
                    const bool boostPair=Action(i)==Action::ThrottleLock&&Action(n)==Action::Boost;
                    check(boostPair,std::string("independent ")+kDefs[i].what+" unexpectedly fired "+kDefs[n].what);
                }
            }
        }
    }
    // Changing a slot preserves its gesture and context and leaves other device slots.
    const auto original=map[std::size_t(Action::Scanner)];
    const auto changed=commandinput::ScopedSlot(original,original,true,0,{0,kX,0},'T',0);
    check(changed[1].ctx==kCtxScanner&&changed[1].gesture==Gesture::Tap,"rebind retains scanner tap semantics");
    check(Spec(DeviceSlots(changed,false,'T',0).empty()?Binding{}:Binding{changed[0]})=="default-key:tap@scanner","controller rebind retains keyboard slot");
    check(!commandinput::Conflict(Parse("Pad:Y:tap@scanner")[0],0,0,Parse("Pad:Y@flying")[0],0,0,true),"scanner Triangle and climb Triangle do not conflict");
    check(!commandinput::Conflict(Parse("Pad:DLeft:tap@scanner")[0],0,0,Parse("Pad:DLeft:hold@scanner")[0],0,0,true),"retry tap and profile hold do not conflict");
    check(commandinput::Conflict(Parse("Pad:Y:tap@scanner")[0],0,0,Parse("Pad:Y:tap@scanner")[0],0,0,true),"real scanner tap collision is detected");
    const auto restored=commandinput::RestoreDevice(Parse("F6:tap@scanner, Pad:X:tap@scanner"),original,true);
    check(Spec(restored)=="F6:tap@scanner, Pad:Y:tap@scanner","controller reset preserves custom keyboard command");
    const auto cleared=SetSlot(original,true,0,{},'T',0);
    check(Spec(cleared)=="default-key:tap@scanner","controller clear preserves keyboard command");
    check(Modifiers({Parse("Pad:LB+B@scanner")},kCtxGround)==0,"inactive chord cannot suppress driving input");
    // A held button cannot become a different command when a scanner, editor or menu closes.
    commandinput::Frame frame;commandinput::Sample sample;sample.context=kCtxScanner;
    frame.Update(map,keys,pads,sample,0);sample.pad=kLS;frame.Update(map,keys,pads,sample,100);
    sample.context=kCtxGround;sample.driving=true;frame.Update(map,keys,pads,sample,200);
    check(!frame.triggered[std::size_t(Action::HoverToggle)],"closing scanner with L3 down cannot toggle hover");
    sample.allowed=false;frame.Update(map,keys,pads,sample,250);sample.allowed=true;frame.Update(map,keys,pads,sample,300);
    check(!frame.triggered[std::size_t(Action::HoverToggle)],"returning from menu with L3 held needs release");
    sample.pad=0;frame.Update(map,keys,pads,sample,350);sample.pad=kLS;frame.Update(map,keys,pads,sample,400);
    check(frame.triggered[std::size_t(Action::HoverToggle)],"fresh L3 after menu works");
    std::uint8_t owner=0;
    check(!inputownership::Own(owner,true,true,false),"native owns original press");
    check(!inputownership::Own(owner,true,false,true),"context cannot steal native held press");
    check(!inputownership::Own(owner,false,false,true),"native receives release despite new mod context");
    check(inputownership::Own(owner,true,true,true),"mod owns new press");
    check(inputownership::Own(owner,false,false,false),"mod-owned release does not leak into native context");
    const std::uint8_t gameplay[]={0,0x49,0x38},menu[]={0,0x49,0x4E};
    check(inputownership::Gameplay(gameplay,3)&&!inputownership::Gameplay(menu,3),"native UI blocker suppresses mod gameplay");
    const std::uint8_t builder[]={0,0x2C,0x2E},surfaceMap[]={0,0x38,0x2B},settings[]={0,0x02},monocle[]={0,0x38},ship[]={0,0x21};
    check(inputownership::ModKeys(gameplay,3)&&inputownership::ModKeys(monocle,2)&&inputownership::ModKeys(ship,2),"mod keys stay on foot, in the scanner, vehicle and ship");
    check(!inputownership::ModKeys(builder,3),"ship builder keeps its own keys (G adds)");
    check(!inputownership::ModKeys(surfaceMap,3),"local map opened over the scanner keeps its keys");
    check(!inputownership::ModKeys(settings,2),"Controls page remap receives every key");
    check(!inputownership::ModKeys(menu,3),"old UI blocker still releases keys");
    const std::uint8_t play[]={0,0x01,0x49},prompts[]={0,0x01,0x06,0x08,0x3A},shipPrompt[]={0,0x01,0x21,0x23},overMenu[]={0,0x01,0x02},starMap[]={0,0x01,0x28,0x4C};
    check(inputownership::ModKeys(play,3),"ConsoleOpening (owner TES, pushed after every load) is play, not a menu (2026-11-17 UNBOUND)");
    check(inputownership::ModKeys(prompts,5)&&inputownership::ModKeys(shipPrompt,4),"HUD prompts (loot, multi-activate, level up, ship loot) keep the mod's keys");
    check(!inputownership::ModKeys(overMenu,3)&&!inputownership::ModKeys(starMap,4),"a real menu over ConsoleOpening still takes the keys back");
    const std::uint8_t scanner[]={0,0x01,0x0E,0x38,0x39},scope[]={0,0x01,0x1B},sitting[]={0,0x01,0x1C};
    check(inputownership::ModKeys(scanner,5),"scanner menu's own list (Cursor_LeftStick, Monocle, MonocleKBMZoom) keeps the mod's keys");
    check(inputownership::ModKeys(scope,3)&&inputownership::ModKeys(sitting,3),"weapon scope and sitting are play");
    const std::uint8_t inventory[]={0,0x01,0x02,0x03,0x0B,0x4C},pickpocket[]={0,0x01,0x06,0x07,0x45},workshop[]={0,0x01,0x16};
    check(!inputownership::ModKeys(inventory,6)&&!inputownership::ModKeys(pickpocket,5)&&!inputownership::ModKeys(workshop,3),"inventory, pickpocket and outpost build keep their keys");
    commandinput::Frame analog;commandinput::Sample axis;axis.context=kCtxGround;axis.driving=true;
    analog.Update(map,keys,pads,axis,0);axis.axes.ly=.62;axis.pad=kLUp;analog.Update(map,keys,pads,axis,10);
    check(std::fabs(analog.Amount(std::size_t(Action::Accelerate),map,keys,pads,axis)-.5)<1e-9,"analog throttle stays analog in native ground bridge");
    std::printf("Command input: %d checks, %d failures\n",checks,failures);return failures?1:0;
}
