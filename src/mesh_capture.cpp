#include "mesh_capture.h"
#include "packet_reader.h"
#include <stdexcept>

namespace prism::mesh {
namespace {
void u16(std::vector<std::uint8_t>& bytes,std::uint16_t n) {bytes.push_back(std::uint8_t(n)); bytes.push_back(std::uint8_t(n>>8));}
void u32(std::vector<std::uint8_t>& bytes,std::uint32_t n) {for(unsigned i=0;i<4;++i) bytes.push_back(std::uint8_t(n>>(8*i)));}
void f32(std::vector<std::uint8_t>& bytes,float value) {u32(bytes,std::bit_cast<std::uint32_t>(value));}
}
std::vector<std::uint8_t> capture_skin(const Skin& skin,std::span<const Influence> influences) {
    if (!valid_skin(skin) || influences.empty() || influences.size()>max_mesh_geometry_bytes/sizeof(Influence) ||
        !valid_influences(influences,unsigned(skin.joints.size()))) throw std::runtime_error("Invalid captured skin");
    std::vector<std::uint8_t> bytes{'P','R','S','K','I','N','0','1'};
    u32(bytes,unsigned(skin.joints.size())); u32(bytes,unsigned(influences.size()));
    bytes.push_back(!skin.alternate_bind.empty()); bytes.push_back(skin.lock_scale); f32(bytes,skin.pelvis_offset);
    for (const auto& name:skin.joints) {bytes.push_back(std::uint8_t(name.size())); bytes.insert(bytes.end(),name.begin(),name.end());}
    for (auto v:skin.bind_shape) f32(bytes,v);
    for (const auto& matrix:skin.inverse_bind) for (auto v:matrix) f32(bytes,v);
    for (const auto& matrix:skin.alternate_bind) for (auto v:matrix) f32(bytes,v);
    for (const auto& v:influences) {for (auto j:v.joints) u16(bytes,j); for (auto w:v.weights) f32(bytes,w);}
    return bytes;
}
std::optional<CapturedSkin> read_captured_skin(std::span<const std::uint8_t> bytes,std::size_t vertices) {
    if (bytes.size()>17*1024*1024 || !vertices || vertices>max_mesh_geometry_bytes/sizeof(Influence)) return {};
    session::PacketReader reader(bytes); const auto magic=reader.take(8);
    if (!reader.ok() || !std::equal(magic.begin(),magic.end(),"PRSKIN01")) return {};
    const auto joints=reader.u32(),count=reader.u32(); const auto alternate=reader.u8(),lock=reader.u8();
    if (!joints || joints>max_skin_joints || count!=vertices || alternate>1 || lock>1) return {};
    CapturedSkin out; auto& skin=out.skin; skin.lock_scale=lock!=0; skin.pelvis_offset=reader.f32();
    for (unsigned i=0;i<joints;++i) {
        const auto size=reader.u8(); if (!size || size>64) return {}; const auto value=reader.take(size); if (!reader.ok()) return {};
        skin.joints.emplace_back(value.begin(),value.end());
    }
    if (reader.remaining()!=64+std::size_t(joints)*64*(1+alternate)+std::size_t(count)*24) return {};
    for (auto& v:skin.bind_shape) v=reader.f32();
    skin.inverse_bind.resize(joints); for (auto& m:skin.inverse_bind) for (auto& v:m) v=reader.f32();
    if (alternate) {skin.alternate_bind.resize(joints); for (auto& m:skin.alternate_bind) for (auto& v:m) v=reader.f32();}
    if (!valid_skin(skin)) return {};
    out.influences.resize(count);
    for (auto& v:out.influences) {for (auto& j:v.joints) j=reader.u16(); for (auto& w:v.weights) w=reader.f32();}
    if (!reader.done() || !valid_influences(out.influences,joints)) return {}; return out;
}
}
