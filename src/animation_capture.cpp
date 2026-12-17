#include "animation_capture.h"
#include "packet_reader.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <set>
#include <stdexcept>

namespace prism::animation {
namespace {
using Bytes=std::vector<std::uint8_t>;
void u32(Bytes& b,std::uint32_t v) {for (unsigned i=0;i<4;++i) b.push_back(std::uint8_t(v>>(i*8)));}
void f32(Bytes& b,float v) {u32(b,std::bit_cast<std::uint32_t>(v));}
void string(Bytes& b,std::string_view s) {b.push_back(std::uint8_t(s.size())); b.insert(b.end(),s.begin(),s.end());}
std::optional<std::string> string(session::PacketReader& r,unsigned limit) {
    const auto size=r.u8(); if (size>limit) return {}; const auto bytes=r.take(size); if (!r.ok()) return {};
    return std::string(bytes.begin(),bytes.end());
}
}
Bytes capture_clip(const Clip& c) {
    if (!valid_clip(c)) throw std::runtime_error("Invalid animation capture");
    Bytes b{'P','R','A','N','I','M','0','1'};
    for (float v:{c.duration,c.loop_in,c.loop_out,c.ease_in,c.ease_out}) f32(b,v);
    u32(b,std::bit_cast<std::uint32_t>(c.priority)); u32(b,c.hand_pose); b.push_back(c.loop); string(b,c.emote); u32(b,unsigned(c.tracks.size()));
    for (const auto& t:c.tracks) {
        string(b,t.joint); u32(b,std::bit_cast<std::uint32_t>(t.priority)); u32(b,unsigned(t.rotations.size()));
        for (const auto& k:t.rotations) {f32(b,k.time); for (auto v:k.value) f32(b,v);}
        u32(b,unsigned(t.positions.size()));
        for (const auto& k:t.positions) {f32(b,k.time); for (auto v:k.value) f32(b,v);}
    }
    u32(b,unsigned(c.constraints.size()));
    for (const auto& k:c.constraints) {
        b.push_back(k.chain); b.push_back(k.type); string(b,k.source); string(b,k.target);
        for (const auto* v:{&k.source_offset,&k.target_offset,&k.target_direction}) for (auto x:*v) f32(b,x);
        for (auto v:k.ease) f32(b,v);
    }
    if (b.size()>max_encoded_bytes) throw std::runtime_error("Animation capture size limit"); return b;
}
std::optional<Clip> read_captured_clip(std::span<const std::uint8_t> bytes) {
    if (bytes.size()>max_encoded_bytes) return {};
    session::PacketReader r(bytes); const auto magic=r.take(8);
    if (!r.ok() || !std::equal(magic.begin(),magic.end(),"PRANIM01")) return {};
    Clip c; c.duration=r.f32(); c.loop_in=r.f32(); c.loop_out=r.f32(); c.ease_in=r.f32(); c.ease_out=r.f32();
    c.priority=std::bit_cast<std::int32_t>(r.u32()); c.hand_pose=r.u32(); const auto loop=r.u8(); if (loop>1) return {}; c.loop=loop!=0;
    auto emote=string(r,128); if (!emote) return {}; c.emote=std::move(*emote);
    const auto tracks=r.u32(); if (tracks>max_tracks || tracks>r.remaining()/13) return {}; c.tracks.reserve(tracks);
    std::size_t keys=0;
    for (unsigned i=0;i<tracks;++i) {
        Track t; auto joint=string(r,128); if (!joint) return {}; t.joint=std::move(*joint); t.priority=std::bit_cast<std::int32_t>(r.u32());
        const auto rotations=r.u32(); if (rotations>max_keys-keys || rotations>r.remaining()/20) return {}; keys+=rotations;
        t.rotations.resize(rotations); for (auto& k:t.rotations) {k.time=r.f32(); for (auto& v:k.value) v=r.f32();}
        const auto positions=r.u32(); if (positions>max_keys-keys || positions>r.remaining()/16) return {}; keys+=positions;
        t.positions.resize(positions); for (auto& k:t.positions) {k.time=r.f32(); for (auto& v:k.value) v=r.f32();}
        c.tracks.push_back(std::move(t));
    }
    const auto constraints=r.u32(); if (constraints>max_constraints || constraints>r.remaining()/56) return {};
    c.constraints.resize(constraints);
    for (auto& k:c.constraints) {
        k.chain=r.u8(); k.type=r.u8(); auto source=string(r,16),target=string(r,16); if (!source || !target) return {};
        k.source=std::move(*source); k.target=std::move(*target);
        for (auto* v:{&k.source_offset,&k.target_offset,&k.target_direction}) for (auto& x:*v) x=r.f32();
        for (auto& v:k.ease) v=r.f32();
    }
    if (!r.done() || !valid_clip(c)) return {}; return c;
}
}
