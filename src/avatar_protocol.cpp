#include "avatar_protocol.h"
#include "packet_reader.h"
#include <cmath>
#include <set>

namespace prism::avatar {
namespace {
bool nonzero(const session::Uuid& id) {
    return std::any_of(id.begin(),id.end(),[](auto b) { return b!=0; });
}
}
bool valid(const Appearance& value) {
    if (!nonzero(value.id) || value.parameters.size()>255 || (value.textures && value.textures->faces.size()>45) ||
        (value.attachments && value.attachments->size()>255)) return false;
    if (value.textures) {
        const auto valid_face=[](const world::TextureFace& face) {
            return std::isfinite(face.scale_s) && std::isfinite(face.scale_t) &&
                std::abs(face.scale_s)<=65536.f && std::abs(face.scale_t)<=65536.f;
        };
        if (!valid_face(value.textures->base) || !std::all_of(value.textures->faces.begin(),value.textures->faces.end(),valid_face)) return false;
    }
    if (value.hover && !std::all_of(value.hover->begin(),value.hover->end(),[](float x) {
        return std::isfinite(x) && std::abs(x)<=65536.f;
    })) return false;
    if (value.attachments) {
        std::set<session::Uuid> seen;
        for (const auto& attachment:*value.attachments)
            if (nonzero(attachment.id) && !seen.insert(attachment.id).second) return false;
    }
    return true;
}
bool valid(const Animations& value) {
    if (!nonzero(value.id) || value.playing.size()>255 || value.sources.size()>255 || value.unsupported_physical_events>255) return false;
    std::set<session::Uuid> seen;
    for (const auto& animation:value.playing)
        if (!nonzero(animation.id) || animation.expression>=expressions.size() || !seen.insert(animation.id).second) return false;
    return true;
}
bool valid(const LookAt& value) {
    return nonzero(value.id) && value.type<=10 && std::isfinite(value.duration) && value.duration>=0 &&
        std::all_of(value.position.begin(),value.position.end(),[](double x){return std::isfinite(x) && std::abs(x)<=4294967296.;});
}
std::optional<std::vector<LookAt>> decode_look_at(const session::Packet& packet) {
    if(packet.message!=session::MessageId{session::Frequency::medium,17} || packet.payload.size()>65535)return {};
    session::PacketReader reader(packet.payload);reader.take(32);const auto count=reader.u8();std::vector<LookAt> result;
    for(unsigned i=0;i<count;++i) {
        reader.take(32);const auto effect=reader.u8();const auto duration=reader.f32();reader.take(4);const auto data=reader.variable1();
        if(effect!=14)continue;
        if(data.size()!=57)return {};
        session::PacketReader payload(data);LookAt look;look.sequence=packet.sequence;look.id=payload.uuid();look.target=payload.uuid();look.duration=duration;
        for(auto& value:look.position)value=std::bit_cast<double>(payload.u64());look.type=payload.u8();
        if(!payload.done() || !valid(look))return {};
        const auto previous=std::find_if(result.begin(),result.end(),[&](const auto& value){return value.id==look.id;});
        if(previous==result.end())result.push_back(look);else *previous=look;
    }
    if(!reader.done())return {};return result;
}

std::optional<Appearance> decode_appearance(const session::Packet& packet) {
    if (packet.message!=session::MessageId{session::Frequency::low,158} || packet.payload.size()>65535) return {};
    session::PacketReader r(packet.payload);
    Appearance value; value.sequence=packet.sequence; value.id=r.uuid();
    if (r.u8()>1) return {}; // IsTrial does not affect rendering.
    const auto texture=r.variable2();
    if (!texture.empty()) {
        value.textures=world::decode_texture_entry(texture);
        if (!value.textures) return {};
    }
    const auto parameters=r.variable1(); value.parameters.assign(parameters.begin(),parameters.end());
    // Later template blocks may be absent in older simulator messages.
    if (!r.done()) {
        const auto count=r.u8(); if (count>1) return {};
        if (count) value.version=AppearanceVersion{r.u8(),std::bit_cast<std::int32_t>(r.u32()),r.u32()};
    }
    if (!r.done()) {
        const auto count=r.u8(); if (count>1) return {};
        if (count) value.hover=r.vec3();
    }
    if (!r.done()) {
        const auto count=r.u8(); value.attachments.emplace(); value.attachments->reserve(count);
        for (unsigned i=0;i<count && r.ok();++i) value.attachments->push_back({r.uuid(),r.u8()});
    }
    if (!r.done() || !valid(value)) return {};
    return value;
}

std::uint8_t body_role(const session::Uuid& id) {
    static const auto roles=[] {
        std::vector<std::pair<session::Uuid,std::uint8_t>> result;
        for(const auto& [text,role]:std::initializer_list<std::pair<const char*,std::uint8_t>>{
            {"6ed24bd8-91aa-4b12-ccc7-c97c857ab4e0",body_walk},{"aec4610c-757f-bc4e-c092-c6e9caf18daf",body_fly},
            {"2b5a38b2-5e00-3a97-a495-4c826bc443e6",body_fly},{"4ae8016b-31b9-03bb-c401-b1ea941db41d",body_fly},
            {"20f063ea-8306-2562-0b07-5c853b37b31e",body_fly},{"62c5de58-cb33-5743-3d07-9e4cd4352864",body_fly},
            {"1c7600d6-661f-b87b-efe2-d7421eb93c86",body_hold},{"1a2bd58e-87ff-0df8-0b4c-53e047b0bb6e",body_hold},
            {"3da1d753-028a-5446-24f3-9c9b856d9422",body_hold}})result.push_back({*session::parse_uuid(text),role});
        return result;
    }();
    for(const auto& [known,role]:roles)if(known==id)return role;
    return 0;
}
std::optional<Animations> decode_animations(const session::Packet& packet) {
    if (packet.message!=session::MessageId{session::Frequency::high,20} || packet.payload.size()>65535) return {};
    session::PacketReader r(packet.payload);
    Animations value; value.sequence=packet.sequence; value.id=r.uuid();
    const auto count=r.u8(); value.playing.reserve(count);
    for (unsigned i=0;i<count && r.ok();++i) {
        Animation motion{r.uuid(),r.u32()};motion.ground_sit=is_ground_sit(motion.id);motion.body=body_role(motion.id);
        motion.expression=std::uint8_t(expression_id(motion.id));value.playing.push_back(motion);
    }
    const auto sources=r.u8(); value.sources.reserve(sources);
    for (unsigned i=0;i<sources && r.ok();++i) value.sources.push_back(r.uuid());
    if (!r.done()) {
        value.unsupported_physical_events=r.u8();
        for (unsigned i=0;i<value.unsupported_physical_events && r.ok();++i) r.variable1();
    }
    if (!r.done() || !valid(value)) return {};
    return value;
}
std::optional<Animations> decode_object_animations(const session::Packet& packet) {
    if (packet.message!=session::MessageId{session::Frequency::high,30} || packet.payload.size()>65535) return {};
    session::PacketReader r(packet.payload);
    Animations value; value.sequence=packet.sequence; value.id=r.uuid(); value.object=true;
    const auto count=r.u8(); value.playing.reserve(count);
    for (unsigned i=0;i<count && r.ok();++i) {
        // AnimSequenceID is an S32 on the wire; only its identity matters for restarts.
        Animation motion{r.uuid(),r.u32()};motion.expression=std::uint8_t(expression_id(motion.id));value.playing.push_back(motion);
    }
    if (!r.done() || !valid(value)) return {};
    return value;
}
}
