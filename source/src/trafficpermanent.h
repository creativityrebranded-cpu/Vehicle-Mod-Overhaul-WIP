#pragma once
#include "trafficprofilestore.h"
#include <map>
#include <set>
#include <fstream>
#include <sstream>
#include <iomanip>
// Shared authoring entries are an explicit overlay on a branched working copy.
// Immutable game-save snapshots and vehicle/journey records are never edited.
namespace trafficpermanent {
namespace fs=std::filesystem;
inline constexpr const char* signature="; FVO permanent traffic v1\n";
inline bool Name(const fs::path& path){return trafficprofilestore::Lower(path.filename().string()).starts_with("permanent_")&&trafficprofilestore::Lower(path.extension().string())==".ini";}
inline std::string FileName(const std::string& world){std::uint64_t hash=1469598103934665603ull;for(unsigned char c:trafficprofilestore::Lower(world))hash=(hash^c)*1099511628211ull;std::ostringstream out;out<<"Permanent_"<<std::hex<<hash<<".ini";return out.str();}
inline std::string Read(const fs::path& path){std::ifstream in(path,std::ios::binary);if(!in)throw std::runtime_error("Could not read permanent traffic entry");return {std::istreambuf_iterator<char>(in),{}};}
// A copy whose line endings were converted to CRLF outside FVO (OneDrive, an editor) is still ours.
inline bool Owned(const std::string& text){return text.starts_with(signature)||text.starts_with("; FVO permanent traffic v1\r\n");}
// A file switched off by hand ([file] enabled = 0) is not read back, and writing it would switch it on again. New shared routes go beside it.
inline bool Disabled(const std::string& text){return text.find("\nenabled = 0")!=std::string::npos;}
inline std::string Live(const std::string& name){const auto dot=name.rfind('.');return dot==std::string::npos?name+"_live":name.substr(0,dot)+"_live"+name.substr(dot);}
// Permanent Save also replaces older save-local copies of that route (2026-12-25, the user: "even for prior saves make them use
// this route"). Each publish leaves "<route> <token>" beside the shared files. A working copy that has not seen that token loses
// its own [route.<id>] once; the token is then kept in the working copy, travels into its saves, and later local edits stand.
// Stored save snapshots are never edited.
inline constexpr const char* kReplaceList="replace-older.txt";
inline constexpr const char* kReplacedList="replaced.txt";
inline std::map<std::string,std::string> Tokens(const fs::path& path){std::map<std::string,std::string> out;std::ifstream in(path);std::string id,token;while(in>>id>>token)out[id]=token;return out;}
inline void PutTokens(const fs::path& path,const std::map<std::string,std::string>& tokens){std::ofstream out(path,std::ios::binary|std::ios::trunc);for(const auto& [id,token]:tokens)out<<id<<' '<<token<<'\n';if(!out.flush())throw std::runtime_error("Could not record the replaced route");}
inline void MarkReplace(const fs::path& shared,const std::string& id,std::uint64_t token){auto all=Tokens(shared/kReplaceList);all[id]=std::to_string(token);PutTokens(shared/kReplaceList,all);}
inline std::set<std::string> Sections(const std::string& text){std::set<std::string> out;std::istringstream in(text);for(std::string line;std::getline(in,line);){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.size()>2&&line.front()=='['&&line.back()==']')out.insert(line.substr(1,line.size()-2));}return out;}
inline std::string Without(const std::string& text,const std::set<std::string>& drop){std::string out;bool skip=false;for(std::size_t at=0;at<text.size();){auto end=text.find('\n',at);end=end==std::string::npos?text.size():end+1;std::string line=text.substr(at,end-at);at=end;std::string head=line;while(!head.empty()&&(head.back()=='\n'||head.back()=='\r'||head.back()==' '))head.pop_back();if(head.size()>2&&head.front()=='['&&head.back()==']')skip=drop.count(head.substr(1,head.size()-2))!=0;if(!skip)out+=line;}return out;}
inline void Replace(const fs::path& shared,const fs::path& working){
    const auto wanted=Tokens(shared/kReplaceList);if(wanted.empty())return;
    std::set<std::string> published;for(const auto& f:fs::directory_iterator(shared))if(f.is_regular_file()&&Name(f.path())){const auto text=Read(f.path());if(Disabled(text))continue;const auto found=Sections(text);published.insert(found.begin(),found.end());}
    auto seen=Tokens(working/kReplacedList);std::set<std::string> drop;bool changed=false;
    for(const auto& [id,token]:wanted){if(!published.count("route."+id)||seen[id]==token)continue;seen[id]=token;changed=true;drop.insert("route."+id);}
    if(!changed)return;
    for(const auto& section:published)if(section.starts_with("link."))drop.insert(section);  // the shared copy carries these links
    for(const auto& f:fs::directory_iterator(working)){const auto name=trafficprofilestore::Lower(f.path().filename().string());if(!f.is_regular_file()||!name.starts_with("editor_")||!name.ends_with(".ini"))continue;
        const auto old=Read(f.path());const auto next=Without(old,drop);if(next==old)continue;
        fs::copy_file(f.path(),fs::path(f.path().wstring()+L".replaced.bak"),fs::copy_options::overwrite_existing);
        std::ofstream out(f.path(),std::ios::binary|std::ios::trunc);out<<next;if(!out.flush())throw std::runtime_error("Could not replace the older route copy");}
    std::erase_if(seen,[](const auto& entry){return entry.second.empty();});
    PutTokens(working/kReplacedList,seen);
}
// Writer atomically replaces one managed file and retains its previous contents.
template<class Writer> inline void Sync(const fs::path& shared,const fs::path& working,Writer&& write){std::map<std::string,std::pair<fs::path,std::string>> current;if(fs::exists(shared)){for(const auto& f:fs::directory_iterator(shared)){if(!f.is_regular_file()||!Name(f.path()))continue;auto text=Read(f.path());if(!Owned(text))throw std::runtime_error("Unrecognized permanent traffic file; preserved without importing");current.emplace(trafficprofilestore::Lower(f.path().filename().string()),std::make_pair(f.path(),std::move(text)));}}
    for(const auto& f:fs::directory_iterator(working)){if(!f.is_regular_file()||!Name(f.path()))continue;const auto key=trafficprofilestore::Lower(f.path().filename().string());const auto text=Read(f.path());if(!Owned(text))throw std::runtime_error("Permanent cache name is occupied by an unowned file");if(!current.count(key)){fs::copy_file(f.path(),fs::path(f.path().wstring()+L".removed.bak"),fs::copy_options::overwrite_existing);fs::remove(f.path());}}
    for(const auto& [name,value]:current){const auto target=working/value.first.filename();if(fs::exists(target)){const auto old=Read(target);if(!Owned(old))throw std::runtime_error("Permanent cache would overwrite an unowned file");if(old==value.second)continue;}write(target,value.second);}
}
}
