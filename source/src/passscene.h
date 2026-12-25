#pragma once
#include "pairpass.h"
#include "addresses.h"
#include "game.h"
#include <Windows.h>
namespace passscene {
using pairpass::Ptr;
template<class T> inline T Read(Ptr addr){return *reinterpret_cast<const T*>(addr);}
inline Ptr Root(Ptr ref){
    if(!ref)return 0;
    __try{
        auto loaded=Read<Ptr>(ref+off::kRefLoadedData);
        return loaded?Read<Ptr>(loaded+off::kLoadedData3D):0;
    }__except(EXCEPTION_EXECUTE_HANDLER){return 0;}
}
inline bool Coherent(Ptr ref,Ptr root,double limit){
    if(!ref||!root)return false;
    __try{
        auto a=Read<game::Vec3>(ref+off::kRefPosition),b=Read<game::Vec3>(root+off::kNodeWorldT);
        return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z)<=limit;
    }__except(EXCEPTION_EXECUTE_HANDLER){return false;}
}
// Main-frame snapshot only. The two self-returning geometry slots and node slot were
// verified against the 1.16.244 vtables. Node addresses are opaque identity tokens only.
struct MeshSample {
    static constexpr unsigned limit=12;
    unsigned handles[limit]{};Ptr nodes[limit]{};unsigned count{};bool partial{};
};
inline pairpass::Scene Inspect(Ptr ref,MeshSample* sample=nullptr){
    pairpass::Scene s{};
    s.root=Root(ref);if(!s.root)return s;
    __try{
        const Ptr base=game::Base(),self=base+0x3373a0;
        if(Read<unsigned>(self)!=0xc3c18b48u){s.unknown=true;return s;}
        auto a=Read<game::Vec3>(ref+off::kRefPosition),b=Read<game::Vec3>(s.root+off::kNodeWorldT);
        s.drift=std::hypot(a.x-b.x,a.y-b.y,a.z-b.z);
        s.parent=Read<Ptr>(s.root+0x38);
        bool hidden=false;Ptr parent=s.parent;
        for(unsigned i=0;parent&&i<16;++i){
            hidden|=bool(Read<unsigned>(parent+off::kNodeFlags)&1);
            parent=Read<Ptr>(parent+0x38);
        }
        if(parent)s.unknown=true;
        struct Item{Ptr node;bool hidden;};
        Item todo[128];todo[0]={s.root,hidden};
        unsigned end=1;
        for(unsigned i=0;i<end;++i){
            auto node=todo[i].node;
            const bool culled=todo[i].hidden||bool(Read<unsigned>(node+off::kNodeFlags)&1);
            const auto vt=Read<Ptr>(node);
            if(!vt){s.unknown=true;break;}
            if(Read<Ptr>(vt+0x48)==self&&Read<Ptr>(vt+0x50)==self&&Read<Ptr>(vt+0x10)==base+0x2bd5580){
                ++s.geometry;
                if(culled)++s.culled;
                if((Read<unsigned>(node+0x1f0)&0xffffff)!=0xffffff){
                    ++s.registered;if(!culled)++s.eligible;
                    if(sample&&!culled){
                        if(sample->count<MeshSample::limit){
                            sample->handles[sample->count]=Read<unsigned>(node+0x1f0);
                            sample->nodes[sample->count++]=node;
                        }else sample->partial=true;
                    }
                }
            }else if(Read<Ptr>(vt+0x20)==self){
                auto count=Read<unsigned short>(node+off::kNodeChildCount);
                auto list=Read<Ptr>(node+off::kNodeChildren);
                if(count&&(!list||count>512)){s.unknown=true;break;}
                for(unsigned j=0;j<count&&end<128;++j){
                    const Ptr child=Read<Ptr>(list+j*sizeof(Ptr));
                    if(child)todo[end++]={child,culled};
                }
            }
            if(sample&&end==128)sample->partial=true;
            if(!sample&&s.eligible)break;
            if(sample&&sample->count==MeshSample::limit){sample->partial=true;break;}
        }
        if(Root(ref)!=s.root||Read<Ptr>(s.root+0x38)!=s.parent)s.unknown=true;
    }__except(EXCEPTION_EXECUTE_HANDLER){s.unknown=true;}
    return s;
}
}
