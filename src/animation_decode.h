#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <stop_token>
#include <string>
#include <vector>

namespace prism::animation {
inline constexpr std::size_t max_encoded_bytes=8*1024*1024, max_keys=262144;
inline constexpr unsigned max_tracks=512, max_constraints=10;
using Vector=std::array<float,3>;
using Quaternion=std::array<float,4>;
struct PositionKey { float time=0; Vector value{}; };
struct RotationKey { float time=0; Quaternion value{0,0,0,1}; };
struct Track {
    std::string joint;
    std::int32_t priority=-1;
    std::vector<RotationKey> rotations;
    std::vector<PositionKey> positions;
};
struct Constraint {
    std::uint8_t chain=0, type=0;
    std::string source, target;
    Vector source_offset{}, target_offset{}, target_direction{};
    std::array<float,4> ease{};
};
// Immutable once decoded. All vectors/quaternions are in SL local coordinates.
struct Clip {
    float duration=0, loop_in=0, loop_out=0, ease_in=0, ease_out=0;
    std::int32_t priority=0;
    std::uint32_t hand_pose=0;
    bool loop=false;
    std::string emote;
    std::vector<Track> tracks;
    std::vector<Constraint> constraints;
    std::size_t bytes() const;
};
enum class DecodeError { none, invalid, unsupported_version, too_large, cancelled };
struct Result { DecodeError error=DecodeError::invalid; Clip clip; std::string diagnostic; };
bool valid_clip(const Clip&);
Result decode(std::span<const std::uint8_t> bytes,std::stop_token stop={});
}
