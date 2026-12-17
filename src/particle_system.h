#pragma once

#include "session_messages.h"
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace prism::world {

// A script's particle system (llParticleSystem, llLinkParticleSystem and the deprecated llMakeFire family)
// as the simulator sends it: the reference viewer's LLPartSysData and LLPartData (llpartdata.cpp), with
// the same fixed-point quantization undone. Vectors are in Second Life's axes (x east, y north, z up).
struct ParticleSystem {
    // LLPartData flags.
    static constexpr std::uint32_t interp_color=0x01,interp_scale=0x02,bounce=0x04,wind=0x08,follow_source=0x10,
        follow_velocity=0x20,target_position=0x40,target_linear=0x80,emissive=0x100,beam=0x200,ribbon=0x400,
        data_glow=0x10000,data_blend=0x20000;
    // LLPartSysData flags.
    static constexpr std::uint32_t source_object_relative=0x01,use_new_angle=0x02;
    // Source patterns.
    static constexpr std::uint8_t drop=0x01,explode=0x02,angle=0x04,angle_cone=0x08,angle_cone_empty=0x10;
    // Blend factors (PSYS_PART_BF_*): the values the simulator sends.
    enum Blend : std::uint8_t {one=0,zero=1,dest_color=2,source_color=3,one_minus_dest_color=4,one_minus_source_color=5,
        source_alpha=7,one_minus_source_alpha=9};

    // The system.
    std::uint32_t crc=0,flags=0;
    std::uint8_t pattern=0;
    float max_age=0,start_age=0,inner_angle=0,outer_angle=0;
    float burst_rate=.01f,burst_radius=0,burst_speed_min=0,burst_speed_max=0;
    std::uint8_t burst_count=0;
    std::array<float,3> angular_velocity{},acceleration{};
    session::Uuid texture{},target{};
    // Each particle.
    std::uint32_t part_flags=0;
    float part_max_age=0;
    std::array<float,4> start_color{1,1,1,1},end_color{1,1,1,1}; // 0 to 1, as sent (sRGB)
    std::array<float,2> start_scale{1,1},end_scale{1,1};
    float start_glow=0,end_glow=0;
    std::uint8_t blend_source=source_alpha,blend_dest=one_minus_source_alpha;
    bool operator==(const ParticleSystem&) const = default;
};

// The sizes the reference viewer knows (PS_SYS_DATA_BLOCK_SIZE and friends).
inline constexpr std::size_t particle_system_bytes=68,particle_legacy_part_bytes=18,
    particle_legacy_bytes=particle_system_bytes+particle_legacy_part_bytes,
    particle_max_bytes=particle_system_bytes+particle_legacy_part_bytes+2+2+8;

// One ObjectUpdate PSBlock. Nothing (no value) where the block is empty, names no system (a zero CRC),
// is larger or of a newer layout than the reference viewer reads, or would not display properly: in every
// such case the object has no particle source, as in the reference viewer.
std::optional<ParticleSystem> decode_particle_block(std::span<const std::uint8_t> bytes);
// Whether such a block names no system at all (empty, too large, a newer system layout or a zero CRC), as
// against naming one this viewer cannot read.
bool particle_block_null(std::span<const std::uint8_t> bytes);
// ObjectUpdateCompressed's two forms: the legacy fixed 86 bytes (flag 0x08), and the sized form (flag 0x400)
// that is two blocks, each preceded by its size as a little-endian S32. The update's flags say a system is
// there, so its CRC is not asked: the reference viewer reads these whatever the CRC.
std::optional<ParticleSystem> decode_particle_legacy(std::span<const std::uint8_t> bytes);
std::optional<ParticleSystem> decode_particle_sized(std::span<const std::uint8_t> system,std::span<const std::uint8_t> part);

}
