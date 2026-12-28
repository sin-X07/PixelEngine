#pragma once
#include "Protocol.hpp"
#include <unordered_map>

namespace PixelNet::Looks {
using namespace Protocol;
using Skin::Bytes;
using Skin::Byte;
constexpr Byte Definition=Byte(MsgType::SkinDefinition), Snapshot=Byte(MsgType::DressedSnapshot);
inline Bytes define(Byte index,const Skin::Design& d) {
    auto b=d.encode();
    b.insert(b.begin(),{Definition,index});
    return b;
}
// Reliable, ordered delivery. Short designs use the original single message.
// A fragment starts with 2 instead of the legacy design header byte 1.
constexpr size_t HeaderBytes=7, ChunkBytes=kMaxPacketBytes-HeaderBytes;
static_assert(Skin::MaxDesignBytes<=65535);
template<class Send>
bool sendDesign(Byte index,const Skin::Design& d,Send send){
    if(d.marks.size()>Skin::MaxMarks)return false;
    const auto data=define(index,d);
    if(data.size()<=kMaxPacketBytes)return send(data);
    const size_t length=data.size()-2;
    for(size_t offset=0;offset<length;offset+=ChunkBytes){
        Bytes part{Definition,index,2,Byte(length),Byte(length>>8),Byte(offset),Byte(offset>>8)};
        auto first=data.begin()+2+offset;
        part.insert(part.end(),first,first+std::min(ChunkBytes,length-offset));
        if(!send(part))return false;
    }
    return true;
}
struct Assembly {
    Bytes buffer;
    Byte index=0;
    size_t expected=0;
    Skin::Ref accept(const Bytes& packet) {
        if(packet.size()<HeaderBytes || packet.size()>kMaxPacketBytes || packet[0]!=Definition)return {};
        if(packet[2]==1){
            buffer.clear();expected=0;
            return Skin::decode({packet.begin()+2,packet.end()});
        }
        if(packet[2]!=2)return {};
        const size_t total=packet[3]+256u*packet[4], pos=packet[5]+256u*packet[6];
        if(total+2<=kMaxPacketBytes || total>Skin::MaxDesignBytes || total%10 || pos>=total ||
           pos%ChunkBytes || packet.size()!=HeaderBytes+std::min(ChunkBytes,total-pos))return {};
        if(pos==0){buffer.clear();index=packet[1];expected=total;}
        if(index!=packet[1] || expected!=total || buffer.size()!=pos)return {};
        buffer.insert(buffer.end(),packet.begin()+HeaderBytes,packet.end());
        if(buffer.size()!=total)return {};
        auto result=Skin::decode(buffer);
        buffer.clear();expected=0;
        return result;
    }
};
// Per connection. Only transmit definitions referenced by the visibility-filtered frame.
struct Sender {
    bool enabled=false;
    bool acceptsUniforms=false;
    std::array<Byte,2> uniforms{};
    bool setUniforms(const Bytes& bytes) {
        if(!enabled || acceptsUniforms || bytes.size()!=4 || bytes[0]!=Definition || bytes[1]!=3 ||
           !Operators::Style::valid(bytes[2]) || !Operators::Style::valid(bytes[3]))return false;
        uniforms={bytes[2],bytes[3]};
        acceptsUniforms=true;
        return true;
    }
    unsigned uploads=0;
    Assembly incoming;
    mutable std::unordered_map<std::uint64_t,Byte> handles;
    template<class Send>
    Bytes wrap(const WorldSnapshot& world, const Bytes& base, Send send) const {
        if(!enabled || base.empty() || base.size()>kMaxWorldSnapshotBytes) return base;
        Bytes out{Snapshot,Byte(base.size()),Byte(base.size()>>8)};
        out.insert(out.end(),base.begin(),base.end());
        auto handle=[&](Skin::Ref d)->Byte{
            if(!d) return 0;
            auto it=handles.find(d->version);
            if(it!=handles.end()) return it->second;
            if(handles.size()>=255) return 0;
            Byte index=Byte(handles.size()+1);
            if(!sendDesign(index,*d,send)) return 0;
            handles.emplace(d->version,index);
            return index;
        };
        for(const auto& actor:world.actors)
            for(auto& d:actor.skins) out.push_back(actor.visible?handle(d):0);
        for(size_t i=0;i<world.drops.size() && i<16;i++) out.push_back(handle(world.drops[i].skin));
        // Only negotiated clients receive the optional suffix. Keep weapon skins if space is tight.
        if(acceptsUniforms && out.size()+1+world.actors.size()<=kMaxPacketBytes &&
           std::any_of(world.actors.begin(),world.actors.end(),[](const auto& a){
               return a.active && a.visible && a.uniform;
           })){
            out.push_back(0xA1);
            for(const auto& a:world.actors)
                out.push_back(a.active && a.visible && Operators::Style::valid(a.uniform)?a.uniform:0);
        }
        if(std::none_of(out.begin()+3+base.size(),out.end(),[](Byte v){return v!=0;}))return base;
        return out.size()<=kMaxPacketBytes?out:base;
    }
};
struct Receiver {
    Assembly incoming;
    std::array<Skin::Ref,256> refs{};
    void receive(const Bytes& msg){
        if(msg.size()<HeaderBytes || msg[0]!=Definition || !msg[1] || refs[msg[1]]) return;
        refs[msg[1]]=incoming.accept(msg);
    }
    bool read(const Bytes& packet, WorldSnapshot& world) const {
        if(packet.empty() || packet[0]!=Snapshot) return DecodeWorldSnapshot(packet,world);
        if(packet.size()<4 || packet.size()>kMaxPacketBytes) return false;
        size_t pos=3+packet[1]+256u*packet[2];
        if(pos>packet.size() || pos>3+kMaxWorldSnapshotBytes ||
           !DecodeWorldSnapshot({packet.begin()+3,packet.begin()+pos},world)) return false;
        if(pos+world.actors.size()*3+world.drops.size()>packet.size())return false;
        auto lookup=[&](WeaponId w)->Skin::Ref{
            const auto& d=refs[packet[pos++]];
            return d && d->weapon==w?d:nullptr;
        };
        for(auto& actor:world.actors)
            for(int i=0;i<3;i++) actor.skins[i]=lookup(actor.weapons[i]);
        for(auto& drop:world.drops) drop.skin=lookup(drop.weapon);
        if(pos<packet.size()){
            if(packet[pos++]!=0xA1 || packet.size()-pos!=world.actors.size())return false;
            for(auto& a:world.actors){
                const Byte code=packet[pos++];
                a.uniform=a.active && a.visible?Operators::Style::unpack(code).code():0;
            }
        }
        return true;
    }
};
}
