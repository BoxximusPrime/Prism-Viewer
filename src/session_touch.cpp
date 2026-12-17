#include "session_touch.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace prism::session {
namespace {
struct Writer {
    std::vector<std::uint8_t> bytes;
    void u32(std::uint32_t v) {for(unsigned i=0;i<4;++i)bytes.push_back(std::uint8_t(v>>(8*i)));}
    void vec(const Vec3& v) {for(const auto x:v)u32(std::bit_cast<std::uint32_t>(x));}
    void uuid(const Uuid& id) {bytes.insert(bytes.end(),id.begin(),id.end());}
};
bool finite(const Vec3& v,float bound) {return std::all_of(v.begin(),v.end(),[&](float x){return std::isfinite(x) && std::abs(x)<=bound;});}
}
bool valid(const Touch& touch) {
    return touch.local_id && touch.object!=Uuid{} && unsigned(touch.phase)<=unsigned(Touch::Phase::end) && touch.elapsed_ms<=10000 &&
        touch.surface.face>=-1 && touch.surface.face<=255 && finite(touch.grab_offset,65536) && finite(touch.grab_position,65536) &&
        finite(touch.surface.uv,65536) && finite(touch.surface.st,65536) && finite(touch.surface.position,65536) &&
        finite(touch.surface.normal,1.001f) && finite(touch.surface.binormal,1.001f);
}
std::optional<Packet> object_touch(const CircuitIdentity& identity,const Touch& touch) {
    if(!valid(touch) || identity.agent==Uuid{} || identity.session==Uuid{})return {};
    Writer writer;writer.uuid(identity.agent);writer.uuid(identity.session);
    if(touch.phase==Touch::Phase::update) {
        writer.uuid(touch.object);writer.vec(touch.grab_offset);writer.vec(touch.grab_position);writer.u32(touch.elapsed_ms);
    } else {
        writer.u32(touch.local_id);
        if(touch.phase==Touch::Phase::begin)writer.vec(touch.grab_offset);
    }
    writer.bytes.push_back(1);writer.vec(touch.surface.uv);writer.vec(touch.surface.st);writer.u32(std::bit_cast<std::uint32_t>(touch.surface.face));
    writer.vec(touch.surface.position);writer.vec(touch.surface.normal);writer.vec(touch.surface.binormal);
    Packet packet;packet.message={Frequency::low,std::uint16_t(117+unsigned(touch.phase))};packet.reliable=true;packet.payload=std::move(writer.bytes);return packet;
}
}
