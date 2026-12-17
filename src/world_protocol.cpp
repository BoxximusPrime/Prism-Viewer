#include "world_protocol.h"
#include "packet_reader.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace prism::world {
namespace {
constexpr std::uint32_t handles_touch_flag = 1u << 7;
constexpr std::uint32_t takes_money_flag = 1u << 9;
using Reader = session::PacketReader;

std::optional<AvatarNameValues> avatar_name_values(std::span<const std::uint8_t> bytes) {
    std::string_view text=bytes.empty()?std::string_view{}:std::string_view(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    if (!text.empty() && text.back()=='\0') text.remove_suffix(1);
    AvatarNameValues out;
    while (!text.empty()) {
        const auto end=text.find('\n'); auto line=text.substr(0,end);
        text=end==text.npos ? std::string_view{} : text.substr(end+1);
        const auto token=[&]() {
            const auto first=line.find_first_not_of(" \t\r"); if (first==line.npos) {line={};return std::string_view{};}
            line.remove_prefix(first); const auto split=line.find_first_of(" \t\r");
            auto value=line.substr(0,split);line=split==line.npos?std::string_view{}:line.substr(split);return value;
        };
        const auto key=token(); if (key!="FirstName" && key!="LastName" && key!="Title") continue;
        if (token()!="STRING") continue;
        const auto access=token(),scope=token(); if (access.empty() || scope.empty()) continue;
        const auto start=line.find_first_not_of(" \t\r");
        auto value=start==line.npos ? std::string_view{} : line.substr(start);
        while (!value.empty() && (value.back()=='\r' || value.back()==' ')) value.remove_suffix(1);
        if (value.size()>256 || std::any_of(value.begin(),value.end(),[](unsigned char c){return c<32 || c==127;})) continue;
        auto* target=key=="FirstName"?&out.first:key=="LastName"?&out.last:&out.title;
        *target=std::string(value);
    }
    return out;
}

std::optional<session::Uuid> attachment_item(std::span<const std::uint8_t> bytes) {
    if (bytes.empty()) return {};
    std::string_view text(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    if (!text.empty() && text.back()=='\0') text.remove_suffix(1);
    std::optional<session::Uuid> result;
    while (!text.empty()) {
        const auto end=text.find('\n'); auto line=text.substr(0,end);
        text=end==text.npos ? std::string_view{} : text.substr(end+1);
        const auto token=[&]() {
            const auto first=line.find_first_not_of(" \t\r");
            if (first==line.npos) {line={};return std::string_view{};}
            line.remove_prefix(first);const auto split=line.find_first_of(" \t\r");
            const auto value=line.substr(0,split);line=split==line.npos ? std::string_view{} : line.substr(split);return value;
        };
        if (token()!="AttachItemID") continue;
        if (result || token()!="STRING") return {};
        auto value=token();
        if (value=="R" || value=="RW" || value=="READ_ONLY" || value=="READ_WRITE") value=token();
        if (value=="S" || value=="DS" || value=="SV" || value=="DSV" || value=="SIM" || value=="SIM_SPACE" || value=="SIM_VIEWER" || value=="SIM_SPACE_VIEWER") value=token();
        result=session::parse_uuid(value);if (!result || !token().empty()) return {};
    }
    return result;
}

// The colour's alpha is sent inverted so that opaque text zero-encodes well.
void hover_text(std::span<const std::uint8_t> text,std::span<const std::uint8_t> color,FullObject& o) {
    while (!text.empty() && text.back()==0) text=text.first(text.size()-1);
    o.text.assign(reinterpret_cast<const char*>(text.data()),text.size());
    if (color.size()==4) o.text_color={color[0],color[1],color[2],std::uint8_t(255-color[3])};
}

// The 16-byte TextureAnim block. Full updates keep the reference viewer's rule that a grid is at
// least 1x1 unless the animation is smooth; compressed updates take the sizes as sent.
std::optional<TextureAnimation> texture_animation(std::span<const std::uint8_t> bytes,bool full) {
    if (bytes.size()!=16) return std::nullopt;
    Reader r(bytes); TextureAnimation value;
    value.mode=r.u8(); value.face=std::bit_cast<std::int8_t>(r.u8()); value.size_x=r.u8(); value.size_y=r.u8();
    value.start=r.f32(); value.length=r.f32(); value.rate=r.f32();
    if (full && !(value.mode & 0x10)) { value.size_x=std::max<std::uint8_t>(1,value.size_x); value.size_y=std::max<std::uint8_t>(1,value.size_y); }
    if (!(value.mode & 1) || !std::isfinite(value.start) || !std::isfinite(value.length) || !std::isfinite(value.rate)) return std::nullopt;
    return value;
}

bool finite(const Vec3& v) { return std::all_of(v.begin(), v.end(), [](float x) { return std::isfinite(x); }); }
bool position_valid(const Vec3& v) {
    return finite(v) && std::all_of(v.begin(),v.end(),[](float x) { return std::abs(x) <= 65536.f; });
}
bool rotation_xyz(const Vec3& v, Rotation& q) {
    if (!finite(v)) return false;
    const float xyz = v[0]*v[0] + v[1]*v[1] + v[2]*v[2];
    if (!std::isfinite(xyz) || xyz > 1.001f) return false;
    q = {v[0], v[1], v[2], std::sqrt(std::max(0.f, 1.f-xyz))};
    const float norm = std::sqrt(xyz + q[3]*q[3]);
    if (norm == 0.f) return false;
    for (auto& x : q) x /= norm;
    return true;
}
bool rotation4(Rotation& q) {
    float n = 0.f;
    for (const auto x : q) { if (!std::isfinite(x)) return false; n += x*x; }
    if (!std::isfinite(n) || n < 0.01f || n > 1.1f) return false;
    n = std::sqrt(n); for (auto& x : q) x /= n; return true;
}
bool valid_transform(const FullObject& o) {
    return o.local_id && position_valid(o.position) && finite(o.scale) &&
           std::any_of(o.global_id.begin(), o.global_id.end(), [](auto b) { return b != 0; }) &&
           std::all_of(o.scale.begin(), o.scale.end(), [](float x) { return x >= .001f && x <= 4096.f; });
}
void path(Reader& r, Shape& s, bool full) {
    s.path = r.u8(); if (full) s.profile = r.u8();
    s.path_begin = r.u16(); s.path_end = r.u16();
    s.scale_x = r.u8(); s.scale_y = r.u8();
    s.shear_x = std::bit_cast<std::int8_t>(r.u8()); s.shear_y = std::bit_cast<std::int8_t>(r.u8());
    s.twist = std::bit_cast<std::int8_t>(r.u8()); s.twist_begin = std::bit_cast<std::int8_t>(r.u8());
    s.radius = std::bit_cast<std::int8_t>(r.u8()); s.taper_x = std::bit_cast<std::int8_t>(r.u8());
    s.taper_y = std::bit_cast<std::int8_t>(r.u8()); s.revolutions = r.u8(); s.skew = std::bit_cast<std::int8_t>(r.u8());
    if (!full) s.profile = r.u8();
    s.profile_begin = r.u16(); s.profile_end = r.u16(); s.hollow = r.u16();
}
void extras(Reader& r, FullObject& object) {
    auto& shape=object.shape;
    const auto count = r.u8(); bool pbr_seen=false, light_seen=false, projector_seen=false, probe_seen=false;
    for (unsigned i = 0; i < count && r.ok(); ++i) {
        const auto type = r.u16(); const auto data = r.variable4();
        if (type == 0x10) {
            shape.flexible = true;
            // The script's force is optional (LLFlexibleObjectData::unpack reads it only when it is there).
            if (data.size() == 16 || data.size() == 4) {
                Reader item(data); FlexibleParams flex;
                flex.tension=item.u8(); flex.drag=item.u8(); flex.gravity=item.u8(); flex.wind=item.u8();
                if (data.size() == 16) flex.force=item.vec3();
                if (item.done() && position_valid(flex.force)) object.flexible_params=flex;
            }
        }
        // ExtendedMesh: a little-endian U32 of flags; bit 0 enables Animesh.
        if (type == 0x70 && data.size() == 4) { Reader item(data); shape.animated = (item.u32() & 1u) != 0; }
        // Both sculpt and mesh parameter records carry the same asset/type payload.
        if (type == 0x30 || type == 0x60) {
            shape.sculpt = true;
            if (data.size() < 17) { r.take(std::size_t(-1)); return; }
            shape.sculpt_type = data[16];
            std::copy_n(data.begin(),16,object.asset_id.begin());
        }
        if (type == 0x80) {
            const auto faces=decode_pbr_faces(data);
            if (pbr_seen || !faces) { r.take(std::size_t(-1)); return; }
            pbr_seen=true; object.pbr_faces=*faces;
        }
        if (type == 0x20) {
            if (light_seen || data.size()!=16) { r.take(std::size_t(-1)); return; }
            light_seen=true; Reader item(data); Light light;
            for (auto& value:light.color) value=item.u8();
            light.radius=item.f32(); light.cutoff=item.f32(); light.falloff=item.f32();
            if (!item.done() || !std::isfinite(light.radius) || light.radius<0 || light.radius>65536 ||
                !std::isfinite(light.cutoff) || std::abs(light.cutoff)>65536 ||
                !std::isfinite(light.falloff) || std::abs(light.falloff)>65536) { r.take(std::size_t(-1)); return; }
            object.light=light;
        }
        if (type == 0x90) {
            if (probe_seen || data.size()!=9) {r.take(std::size_t(-1)); return;}
            probe_seen=true; Reader item(data); ReflectionProbe probe{item.f32(),item.f32(),item.u8()};
            if (!item.done() || !valid_probe(probe)) {r.take(std::size_t(-1)); return;}
            object.probe=probe;
        }
        if (type == 0x40) {
            if (projector_seen || data.size()!=28) { r.take(std::size_t(-1)); return; }
            projector_seen=true; Reader item(data); Projector projector;
            const auto texture=item.take(16); std::copy(texture.begin(),texture.end(),projector.texture.begin());
            projector.params=item.vec3();
            if (!item.done() || !std::all_of(projector.params.begin(),projector.params.end(),[](float v){return std::isfinite(v) && std::abs(v)<=65536;})) {
                r.take(std::size_t(-1)); return;
            }
            object.projector=projector;
        }
    }
}
bool full_motion(std::span<const std::uint8_t> bytes, FullObject& o) {
    const bool plane = bytes.size() == 76 || bytes.size() == 140;
    if (bytes.size() != 60 && bytes.size() != 124 && !plane) return false;
    Reader r(bytes); if (plane) o.kinematics.collision_plane=r.vec4();
    o.position=r.vec3(); o.kinematics.velocity=r.vec3(); o.kinematics.acceleration=r.vec3();
    const auto rotation=r.vec3(); o.kinematics.angular_velocity=r.vec3();
    if (bytes.size()==124 || bytes.size()==140) r.take(64);
    return r.done() && finite(o.position) && valid_kinematics(o.kinematics) && rotation_xyz(rotation,o.rotation);
}
bool full_block(Reader& r, FullObject& o) {
    o.local_id = r.u32(); o.state=r.u8();
    const auto id = r.take(16); if (id.size() == 16) std::copy(id.begin(), id.end(), o.global_id.begin());
    r.u32(); o.pcode = r.u8(); o.material = r.u8(); o.click_action=r.u8(); o.scale = r.vec3();
    const auto motion = r.variable1();
    o.parent_id = r.u32();
    const auto update_flags=r.u32();
    o.handles_touch=(update_flags & handles_touch_flag)!=0;
    o.takes_money=(update_flags & takes_money_flag)!=0;
    o.update_flags=update_flags;
    path(r, o.shape, true);
    const auto texture = r.variable2();
    if (!texture.empty()) { o.appearance=decode_texture_entry(texture); o.appearance_invalid=!o.appearance; }
    o.texture_animation=texture_animation(r.variable1(),true); const auto names=r.variable2(); o.attachment_item=attachment_item(names);
    if (o.pcode==0x2f && !names.empty()) o.avatar_name=avatar_name_values(names);
    r.variable2(); const auto text=r.variable1(); const auto text_color=r.take(4); hover_text(text,text_color,o);
    r.variable1(); const auto system=r.variable1(); o.particles=decode_particle_block(system); // media URL, PSBlock
    o.particles_rejected=!o.particles && !particle_block_null(system);
    const auto extra_data = r.variable1(); Reader extra(extra_data);
    if (!extra_data.empty()) extras(extra, o);
    r.take(16+16+4+1+4+1+12+12);
    return r.ok() && extra.done() && full_motion(motion, o) && valid_transform(o);
}
bool compressed_block(std::span<const std::uint8_t> bytes, FullObject& o) {
    Reader r(bytes); const auto id = r.take(16);
    if (id.size() == 16) std::copy(id.begin(), id.end(), o.global_id.begin());
    o.local_id = r.u32(); o.pcode = r.u8(); o.state=r.u8(); r.u32(); o.material = r.u8(); o.click_action=r.u8();
    o.scale = r.vec3(); o.position = r.vec3(); const auto xyz = r.vec3();
    const auto flags = r.u32(); r.take(16);
    o.kinematics.angular_velocity=flags & 0x80 ? r.vec3() : Vec3{};
    if (flags & 0x20) o.parent_id = r.u32();
    if (flags & 0x02) r.take(1);
    else if (flags & 0x01) { const auto size = r.u32(); const auto data = r.variable4(); if (data.size() > size) return false; }
    if (flags & 0x04) { const auto text=r.zstring(); const auto color=r.take(4); hover_text(text,color,o); }
    if (flags & 0x200) r.string();
    if (flags & 0x08) { o.particles=decode_particle_legacy(r.take(particle_legacy_bytes)); o.particles_rejected=!o.particles; }
    extras(r, o);
    if (flags & 0x10) r.take(25);
    if (flags & 0x100) {
        std::vector<std::uint8_t> names;
        while (r.ok()) {const auto value=r.u8();if (!value) break;names.push_back(value);}
        o.attachment_item=attachment_item(names);
        if (o.pcode==0x2f) o.avatar_name=avatar_name_values(names);
    }
    path(r, o.shape, false);
    const auto texture=r.variable4();
    if (!texture.empty()) { o.appearance=decode_texture_entry(texture); o.appearance_invalid=!o.appearance; }
    if (flags & 0x40) o.texture_animation=texture_animation(r.variable4(),false);
    if (flags & 0x400) { // sized system and particle blocks; they replace a legacy block, as in the reference viewer
        const auto system=r.variable4(); const auto part=r.variable4();
        if (r.ok()) { o.particles=decode_particle_sized(system,part); o.particles_rejected=!o.particles; }
    }
    return r.done() && valid_kinematics(o.kinematics) && rotation_xyz(xyz, o.rotation) && valid_transform(o);
}
bool terse_block(std::span<const std::uint8_t> bytes, Motion& o) {
    Reader r(bytes); o.local_id = r.u32(); o.state=r.u8(); o.avatar = r.u8() != 0;
    if (o.avatar) o.kinematics.collision_plane=r.vec4();
    o.position = r.vec3();
    const auto quantized=[&](float range) {
        Vec3 result{};
        for (auto& x:result) { x=float(r.u16())*(2.f*range/65535.f)-range; if (std::abs(x)<2.f*range/65535.f) x=0.f; }
        return result;
    };
    o.kinematics.velocity=quantized(128.f); o.kinematics.acceleration=quantized(64.f);
    for (auto& q : o.rotation) {
        q = float(r.u16()) * (2.f/65535.f) - 1.f;
        if (std::abs(q) < 2.f/65535.f) q = 0.f;
    }
    o.kinematics.angular_velocity=quantized(64.f);
    return r.done() && o.local_id && position_valid(o.position) && valid_kinematics(o.kinematics) && rotation4(o.rotation);
}
}

std::optional<std::vector<PbrFace>> decode_pbr_faces(std::span<const std::uint8_t> bytes) {
    Reader r(bytes); const auto count=r.u8();
    if (count>45 || bytes.size()!=1+std::size_t(count)*17) return std::nullopt;
    std::array<bool,45> seen{}; std::vector<PbrFace> result; result.reserve(count);
    for (unsigned i=0;i<count;++i) {
        PbrFace entry; entry.face=r.u8(); const auto id=r.take(16);
        if (!r.ok() || entry.face>=seen.size() || seen[entry.face]) return std::nullopt;
        seen[entry.face]=true; std::copy(id.begin(),id.end(),entry.material.begin()); result.push_back(entry);
    }
    std::sort(result.begin(),result.end(),[](const auto& a,const auto& b) { return a.face<b.face; });
    return r.done() ? std::optional(std::move(result)) : std::nullopt;
}

bool valid_kinematics(const Kinematics& value) {
    const auto finite_bounded=[](const auto& v) { return std::all_of(v.begin(),v.end(),[](float x) { return std::isfinite(x) && std::abs(x)<=65536.f; }); };
    return (!value.velocity || finite_bounded(*value.velocity)) && (!value.acceleration || finite_bounded(*value.acceleration)) &&
           (!value.angular_velocity || finite_bounded(*value.angular_velocity)) && (!value.collision_plane || finite_bounded(*value.collision_plane)) &&
           (!value.dilation || (*value.dilation>=0.f && *value.dilation<=1.f));
}

bool valid_probe(const ReflectionProbe& value) {
    return std::isfinite(value.ambiance) && value.ambiance>=0 && value.ambiance<=100 &&
           std::isfinite(value.near_clip) && value.near_clip>=0 && value.near_clip<=1024;
}
std::optional<Sound> decode_sound(const session::Packet& packet) {
    using session::Frequency;using session::MessageId;
    Reader r(packet.payload);Sound value;
    if (packet.message==MessageId{Frequency::high,29}) {
        value.kind=Sound::Kind::trigger;value.sound=r.uuid();value.owner=r.uuid();value.object=r.uuid();value.parent=r.uuid();
        value.region=r.u64();value.position=r.vec3();value.gain=r.f32();
    } else if (packet.message==MessageId{Frequency::medium,13}) {
        value.kind=Sound::Kind::attached;value.sound=r.uuid();value.object=r.uuid();value.owner=r.uuid();value.gain=r.f32();value.flags=r.u8();
    } else if (packet.message==MessageId{Frequency::medium,14}) {
        value.kind=Sound::Kind::gain;value.object=r.uuid();value.gain=r.f32();
    } else return {};
    if (!r.done() || !std::isfinite(value.gain) || std::any_of(value.position.begin(),value.position.end(),[](float v){return !std::isfinite(v) || std::abs(v)>4096.f;}))
        return {};
    value.gain=std::clamp(value.gain,0.f,1.f);
    return value;
}

bool valid_full(const FullObject& object) {
    auto rotation = object.rotation;
    bool pbr_valid=object.pbr_faces.size()<=45;
    for (std::size_t i=0;i<object.pbr_faces.size();++i)
        if (object.pbr_faces[i].face>=45 || (i && object.pbr_faces[i-1].face>=object.pbr_faces[i].face)) pbr_valid=false;
    const bool light_valid=!object.light || (std::isfinite(object.light->radius) && object.light->radius>=0 && object.light->radius<=65536 &&
        std::isfinite(object.light->cutoff) && std::abs(object.light->cutoff)<=65536 &&
        std::isfinite(object.light->falloff) && std::abs(object.light->falloff)<=65536);
    const bool projector_valid=!object.projector || std::all_of(object.projector->params.begin(),object.projector->params.end(),
        [](float v){return std::isfinite(v) && std::abs(v)<=65536;});
    return (!object.probe || valid_probe(*object.probe)) && pbr_valid && light_valid && projector_valid && valid_kinematics(object.kinematics) && valid_transform(object) && rotation4(rotation) &&
           std::abs(rotation[0]-object.rotation[0]) < .001f && std::abs(rotation[1]-object.rotation[1]) < .001f &&
           std::abs(rotation[2]-object.rotation[2]) < .001f && std::abs(rotation[3]-object.rotation[3]) < .001f;
}
bool valid_motion(const Motion& motion) {
    auto rotation = motion.rotation;
    return motion.local_id && valid_kinematics(motion.kinematics) && position_valid(motion.position) && rotation4(rotation) &&
           std::abs(rotation[0]-motion.rotation[0]) < .001f && std::abs(rotation[1]-motion.rotation[1]) < .001f &&
           std::abs(rotation[2]-motion.rotation[2]) < .001f && std::abs(rotation[3]-motion.rotation[3]) < .001f;
}

std::optional<std::vector<ObjectEvent>> decode_objects(const session::Packet& packet,std::vector<CachedBlock>* cacheable) {
    if (packet.payload.size() > 65535 || packet.message.frequency != session::Frequency::high ||
        packet.message.number < 12 || packet.message.number > 15)
        return std::nullopt;
    Reader r(packet.payload); const auto region = r.u64(); const float dilation=float(r.u16())/65535.f; const auto count = r.u8();
    std::vector<ObjectEvent> result; result.reserve(count);
    for (unsigned i = 0; i < count && r.ok(); ++i) {
        if (packet.message.number == 12) {
            FullObject o; o.region = region; o.sequence = packet.sequence;
            if (!full_block(r, o)) return std::nullopt;
            o.kinematics.dilation=dilation;
            result.emplace_back(std::move(o));
        } else if (packet.message.number == 13) {
            const auto update_flags=r.u32(); const auto data = r.variable2();
            FullObject o; o.region = region; o.sequence = packet.sequence;
            o.handles_touch=(update_flags & handles_touch_flag)!=0;
            o.takes_money=(update_flags & takes_money_flag)!=0;
            o.update_flags=update_flags;
            if (!r.ok() || !compressed_block(data, o)) return std::nullopt;
            o.kinematics.dilation=dilation;
            // Blocks carry their CRC right after local ID, PCode and state. PBR objects
            // are never cached: the simulator sends their GLTF material overrides only
            // with a full update, so a cache hit would show the base material instead.
            if (cacheable && data.size()>=26 && data.size()<=4096 && o.pbr_faces.empty())
                cacheable->push_back({o.local_id,std::uint32_t(data[22]|(data[23]<<8)|(data[24]<<16)|(std::uint32_t(data[25])<<24)),update_flags,{data.begin(),data.end()}});
            result.emplace_back(std::move(o));
        } else if (packet.message.number == 14) {
            CacheProbe o; o.region = region; o.sequence = packet.sequence;
            o.local_id = r.u32(); o.crc = r.u32(); o.update_flags = r.u32();
            if (!o.local_id) return std::nullopt;
            result.emplace_back(o);
        } else {
            const auto data = r.variable1(); const auto texture = r.variable2();
            Motion o; o.region = region; o.sequence = packet.sequence;
            if (!r.ok() || !terse_block(data, o)) return std::nullopt;
            o.kinematics.dilation=dilation;
            if (!texture.empty()) {
                Reader entry(texture); const auto packed=entry.variable4();
                if (!entry.done()) o.appearance_invalid=true;
                else if (!packed.empty()) { o.appearance=decode_texture_entry(packed); o.appearance_invalid=!o.appearance; }
            }
            result.emplace_back(o);
        }
    }
    if (!r.done()) return std::nullopt;
    return result;
}

std::optional<FullObject> decode_cached(std::uint64_t region,std::uint32_t sequence,const CachedBlock& block) {
    FullObject o; o.region=region; o.sequence=sequence;
    o.handles_touch=(block.update_flags & handles_touch_flag)!=0;
    o.takes_money=(block.update_flags & takes_money_flag)!=0;
    o.update_flags=block.update_flags;
    if (!compressed_block(block.data,o) || o.local_id!=block.local_id || !valid_full(o)) return std::nullopt;
    return o;
}
session::Packet request_objects(const session::CircuitIdentity& identity, std::span<const std::uint32_t> ids) {
    session::Packet packet; packet.message = {session::Frequency::medium, 3}; packet.reliable = true;
    if (ids.empty() || ids.size() > 255) return packet;
    auto& p = packet.payload;
    p.insert(p.end(), identity.agent.begin(), identity.agent.end());
    p.insert(p.end(), identity.session.begin(), identity.session.end());
    p.push_back(std::uint8_t(ids.size()));
    for (const auto id : ids) {
        p.push_back(0);
        for (unsigned shift = 0; shift < 32; shift += 8) p.push_back(std::uint8_t(id >> shift));
    }
    return packet;
}
}
