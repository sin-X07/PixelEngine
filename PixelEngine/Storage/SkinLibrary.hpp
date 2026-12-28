#pragma once
#include "../CS2D/Weapons/Skin.hpp"
#include "../Core/PathUtils.hpp"
#include <filesystem>
#include <fstream>
#include <chrono>
namespace Skin {
namespace fs=std::filesystem;
struct Entry { std::string name; Ref art; };
inline bool validName(const std::string& s) {
    if(s.empty() || s.size()>48)return false;
    for(size_t i=0;i<s.size();){
        unsigned c=Byte(s[i++]);
        if(c<32 || c==127 || c=='#')return false;
        if(c<128)continue;
        if(c<194 || c>244)return false;
        int n=c<224?1:c<240?2:3;
        unsigned cp=c & (0x7f>>(n+1));
        for(int j=0;j<n;j++){
            if(i==s.size() || (s[i]&0xc0)!=0x80)return false;
            cp=(cp<<6)|(s[i++]&63);
        }
        if((n==2 && cp<2048) || (n==3 && cp<65536) || cp>0x10ffff ||
           (cp>=0xd800 && cp<=0xdfff) || (cp>=0x202a && cp<=0x202e))return false;
    }
    return true;
}
inline fs::path location(const std::string& rel) {
    return PathUtils::ToFsPath(PathUtils::ResolveWritablePath("studio/"+rel));
}
inline Entry read(const fs::path& p) {
    std::error_code ec;
    constexpr size_t maxFile=5+48+MaxDesignBytes;
    if(!fs::is_regular_file(fs::symlink_status(p,ec)) || fs::file_size(p,ec)>maxFile) return {};
    std::ifstream in(p,std::ios::binary);
    char raw[maxFile+1];
    in.read(raw,sizeof(raw));
    const auto n=in.gcount();
    if(n<16 || n>std::streamsize(maxFile) || std::memcmp(raw,"PXS1",4) || raw[4]<1 || raw[4]>48 || n<5+raw[4]+10) return {};
    std::string name(raw+5,raw+5+raw[4]);
    if(!validName(name))return {};
    const auto b=reinterpret_cast<const Byte*>(raw);
    return {name,decode({b+5+raw[4],b+n})};
}
inline bool write(const std::string& rel,const Entry& entry) {
    if(!entry.art || !validName(entry.name)) return false;
    auto out=location(rel), tmp=out;
    tmp+=".tmp";
    std::error_code ec;
    if(fs::is_symlink(tmp,ec)) return false;
    std::ofstream f(tmp,std::ios::binary|std::ios::trunc);
    f.write("PXS1",4).put(char(entry.name.size()));
    f<<entry.name;
    auto b=entry.art->encode();
    f.write(reinterpret_cast<const char*>(b.data()),b.size());
    f.close();
    auto check=read(tmp);
    if(!f || !check.art || check.art->version!=entry.art->version) return false;
    fs::rename(tmp,out,ec);
    return !ec;
}
inline std::vector<Entry> list(bool imports=false) {
    std::vector<fs::path> paths;
    auto dir=location(imports?"exchange/.index":"library/.index").parent_path();
    std::error_code ec;
    for(fs::directory_iterator i(dir,ec);!ec && i!=fs::directory_iterator();i.increment(ec))
        if(i->path().extension()==".pxs") paths.push_back(i->path());
    std::sort(paths.rbegin(),paths.rend());
    if(imports && paths.size()>512)paths.resize(512);
    std::vector<Entry> entries;
    for(auto& p:paths) {auto e=read(p);if(e.art)entries.push_back(e);}
    return entries;
}
inline bool save(const Entry& e,bool share=false) {
    return write(std::string(share?"exchange/":"library/")+
        std::to_string(std::chrono::system_clock::now().time_since_epoch().count())+".pxs",e);
}
inline std::string slotPath(bool t,WeaponId w,int knife){
    return std::string("active/")+(t?"t_":"ct_")+std::to_string(int(w))+"_"+Knives::Get(knife).key+".pxs";
}
inline Outfit load(const WeaponDB::MatchLoadouts& loadouts){
    Outfit out{};
    for(int t=0;t<2;t++)for(int i=1;i<=int(WeaponId::Negev);i++){
        const auto w=WeaponId(i);
        int k=w==WeaponId::Knife?Knives::Validated((t?loadouts.t:loadouts.ct).knife):0;
        if(w==WeaponId::Knife && !k)continue;
        auto art=read(location(slotPath(t,w,k))).art;
        if(art && art->weapon==w && art->knife==k)out[t][i]=art;
        else if(k){Design d;d.knife=k;out[t][i]=decode(d.encode());}
    }
    return out;
}
}
