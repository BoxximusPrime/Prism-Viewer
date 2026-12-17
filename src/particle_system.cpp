#include "particle_system.h"
#include "packet_reader.h"
#include <algorithm>

namespace prism::world {
namespace {
using Reader=session::PacketReader;

// LLDataPacker::unpackFixed: unsigned (int_bits.frac_bits) or, with a sign bit, offset by 2^int_bits.
float fixed(Reader& r,bool is_signed,unsigned int_bits,unsigned frac_bits) {
    const unsigned total=int_bits+frac_bits+(is_signed ? 1u : 0u);
    float value=total<=8 ? float(r.u8()) : float(r.u16());
    value/=float(1u<<frac_bits);
    if(is_signed)value-=float(1u<<int_bits);
    return value;
}
std::array<float,4> color(Reader& r) {
    std::array<float,4> c{};for(auto& v:c)v=float(r.u8())/255.f;return c;
}
void read_system(Reader& r,ParticleSystem& p) {
    p.crc=r.u32();p.flags=r.u32();p.pattern=r.u8();
    p.max_age=fixed(r,false,8,8);p.start_age=fixed(r,false,8,8);
    p.inner_angle=fixed(r,false,3,5);p.outer_angle=fixed(r,false,3,5);
    p.burst_rate=std::max(.01f,fixed(r,false,8,8));
    p.burst_radius=fixed(r,false,8,8);p.burst_speed_min=fixed(r,false,8,8);p.burst_speed_max=fixed(r,false,8,8);
    p.burst_count=r.u8();
    for(auto& v:p.angular_velocity)v=fixed(r,true,8,7);
    for(auto& v:p.acceleration)v=fixed(r,true,8,7);
    p.texture=r.uuid();p.target=r.uuid();
}
// LLPartData::unpackLegacy. Glow and blending take their defaults.
void legacy_part(Reader& r,ParticleSystem& p) {
    p.part_flags=r.u32();p.part_max_age=fixed(r,false,8,8);
    p.start_color=color(r);p.end_color=color(r);
    p.start_scale[0]=fixed(r,false,3,5);p.start_scale[1]=fixed(r,false,3,5);
    p.end_scale[0]=fixed(r,false,3,5);p.end_scale[1]=fixed(r,false,3,5);
    p.start_glow=p.end_glow=0;
    p.blend_source=ParticleSystem::source_alpha;p.blend_dest=ParticleSystem::one_minus_source_alpha;
}
bool known_blend(std::uint8_t value) {return value<=9 && value!=6 && value!=8;}
}

std::optional<ParticleSystem> decode_particle_legacy(std::span<const std::uint8_t> bytes) {
    if(bytes.size()!=particle_legacy_bytes)return std::nullopt;
    Reader r(bytes);ParticleSystem p;read_system(r,p);legacy_part(r,p);
    if(!r.done())return std::nullopt;
    return p;
}

std::optional<ParticleSystem> decode_particle_sized(std::span<const std::uint8_t> system_bytes,std::span<const std::uint8_t> part_bytes) {
    // A system block of another size is a newer layout this viewer does not read: no source, as the reference viewer.
    if(system_bytes.size()!=particle_system_bytes || part_bytes.size()<particle_legacy_part_bytes)return std::nullopt;
    ParticleSystem p;
    Reader s(system_bytes);read_system(s,p);
    if(!s.done())return std::nullopt;
    Reader r(part_bytes);legacy_part(r,p);
    if(p.part_flags & ParticleSystem::data_glow) {
        p.start_glow=float(r.u8())/255.f;p.end_glow=float(r.u8())/255.f;
    }
    if(p.part_flags & ParticleSystem::data_blend) {
        p.blend_source=r.u8();p.blend_dest=r.u8();
        if(!known_blend(p.blend_source) || !known_blend(p.blend_dest))return std::nullopt;
    }
    // Bytes left over are parameters this viewer does not know; the reference viewer shows nothing rather than
    // a system that would not look as intended.
    if(!r.done())return std::nullopt;
    return p;
}

// LLPartSysData::isNullPS: only an ObjectUpdate's block is asked this. A compressed update says by its flags
// whether it carries a system, and the reference viewer reads that one whatever its CRC.
bool particle_block_null(std::span<const std::uint8_t> bytes) {
    if(bytes.empty() || bytes.size()>particle_max_bytes)return true;
    Reader r(bytes);
    if(bytes.size()>particle_legacy_bytes && r.u32()>particle_system_bytes)return true;
    const auto crc=r.u32();
    return !r.ok() || !crc;
}

std::optional<ParticleSystem> decode_particle_block(std::span<const std::uint8_t> bytes) {
    if(particle_block_null(bytes))return std::nullopt;
    if(bytes.size()==particle_legacy_bytes)return decode_particle_legacy(bytes);
    Reader r(bytes);
    const auto system_bytes=r.variable4();
    const auto part_bytes=r.variable4();
    if(!r.done())return std::nullopt;
    return decode_particle_sized(system_bytes,part_bytes);
}

}
