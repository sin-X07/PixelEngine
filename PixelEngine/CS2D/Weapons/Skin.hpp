#pragma once
#include "WeaponDef.hpp"
#include <array>
#include <memory>
#include <vector>
#include <cstdint>
#include <cstring>

namespace Skin {
using Byte = std::uint8_t;
using Bytes = std::vector<Byte>;
// Persisted tool numbers. The original nine retain their PXS1 meanings.
enum Tool : Byte {
    Brush, Erase, Fill, Gradient, Stripes, Camo,
    Star, Diamond, Ring, Bolt, Crescent, Spark, Heart, Crown, Hexagon, Cross,
    Chevron, Wings, Target, Sun, Flower, Paw, Snowflake, Mountain, Arrow, Shield,
    Drop, Orbit, Claw, Eclipse, Region
};
inline bool isDecal(Byte tool) { return tool>=Star && tool<Region; }
struct Mark {
    Byte tool, layer, x, y, endX, endY, size, r, g, b;
};
static_assert(sizeof(Mark)==10);
constexpr size_t MaxMarks=4096;
constexpr size_t MaxDesignBytes=10+sizeof(Mark)*MaxMarks;
// Bound full canvas traversals when replaying imported artwork.
constexpr size_t MaxRegions=256;
struct Design {
    WeaponId weapon=WeaponId::Knife;
    int knife=1;
    Byte finish=0;
    Byte opacity[3]={220,240,255};
    Byte secondary[3]={232,164,77};
    std::vector<Mark> marks;
    std::uint64_t version=0;
    Bytes encode() const {
        Bytes out{1,Byte(weapon),Byte(knife),finish,opacity[0],opacity[1],opacity[2],
                  secondary[0],secondary[1],secondary[2]};
        for (auto& m:marks) {
            auto p=reinterpret_cast<const Byte*>(&m);
            out.insert(out.end(),p,p+sizeof(m));
        }
        return out;
    }
    const char* name() const {return knife?Knives::Get(knife).name:WeaponDB::Get(weapon).name;}
    std::string path(bool held) const {
        if(knife) return held?Knives::Get(knife).Held():Knives::Get(knife).Icon();
        auto& w=WeaponDB::Get(weapon);
        return held?w.spritePath:w.iconPath;
    }
};
using Ref=std::shared_ptr<const Design>;
inline Ref decode(const Bytes& bytes) {
    if(bytes.size()<10 || bytes.size()>MaxDesignBytes || bytes.size()%10 || bytes[0]!=1 ||
       bytes[1]<1 || bytes[1]>int(WeaponId::Negev) || bytes[2]>=Knives::count ||
       (bytes[1]==int(WeaponId::Knife))!=(bytes[2]!=0) || bytes[3]>2) return {};
    auto d=std::make_shared<Design>();
    d->weapon=WeaponId(bytes[1]); d->knife=bytes[2]; d->finish=bytes[3];
    const auto& def=WeaponDB::Get(d->weapon);
    if(!def.iconPath || !def.spritePath) return {};
    std::memcpy(d->opacity,&bytes[4],3); std::memcpy(d->secondary,&bytes[7],3);
    d->marks.resize(bytes.size()/10-1);
    if(!d->marks.empty()) std::memcpy(d->marks.data(),bytes.data()+10,bytes.size()-10);
    size_t regions=0;
    for(auto& m:d->marks) {
        if(m.tool>Region || m.layer>2 || !m.size || m.size>128) return {};
        if(m.tool==Region && (++regions>MaxRegions || m.endX>1 || m.endY>=128)) return {};
    }
    // Content identifier only. Incoming files are always validated independently.
    d->version=14695981039346656037ull;
    for(Byte b:bytes) d->version=(d->version^b)*1099511628211ull;
    return d;
}
using Outfit=std::array<std::array<Ref,int(WeaponId::Count)>,2>;
inline Ref get(const Outfit& o, bool terrorist, WeaponId w){
    return int(w)>0 && w<WeaponId::Count?o[terrorist][int(w)]:Ref{};
}
}
