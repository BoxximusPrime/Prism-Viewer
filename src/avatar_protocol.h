#pragma once

#include "texture_entry.h"
#include "avatar_expression.h"

namespace prism::avatar {
inline constexpr session::Uuid ground_sit_animation{0x1a,0x2b,0xd5,0x8e,0x87,0xff,0x0d,0xf8,0x0b,0x4c,0x53,0xe0,0x47,0xb0,0xbb,0x6e};
// The simulator plays this one (sit_ground) when the avatar sits on the ground by the sit-on-ground control; the constrained one above is the other ground sit.
inline constexpr session::Uuid ground_sit_plain_animation{0x1c,0x76,0x00,0xd6,0x66,0x1f,0xb8,0x7b,0xef,0xe2,0xd7,0x42,0x1e,0xb9,0x3c,0x86};
inline bool is_ground_sit(const session::Uuid& id) {return id==ground_sit_animation || id==ground_sit_plain_animation;}
// Signaled built-in animations that change how the body turns (previous viewer's updateOrientation):
// walk faces backward motion ahead, flying uses the in-air thresholds, ground sit and stand-up hold the body.
enum : std::uint8_t {body_walk=1,body_fly=2,body_hold=4};
std::uint8_t body_role(const session::Uuid&);

struct AppearanceVersion {
    std::uint8_t version = 0;
    std::int32_t cof = -1;
    std::uint32_t flags = 0;
    bool operator==(const AppearanceVersion&) const = default;
};
struct Attachment {
    session::Uuid id{};
    std::uint8_t point = 0;
    bool operator==(const Attachment&) const = default;
};
struct Appearance {
    std::uint64_t region = 0;
    std::uint32_t sequence = 0;
    session::Uuid id{};
    std::optional<world::TextureEntry> textures;
    std::vector<std::uint8_t> parameters;
    std::optional<AppearanceVersion> version;
    std::optional<session::Vec3> hover;
    // Absence is an older packet, while an empty list explicitly has no attachments.
    std::optional<std::vector<Attachment>> attachments;
    bool operator==(const Appearance&) const = default;
};
struct Animation {
    session::Uuid id{};
    std::uint32_t sequence = 0;
    // Protocol behavior is retained separately from pseudonymized replay asset IDs.
    bool ground_sit = false;
    std::uint8_t expression = 0;
    // body_role() of the original ID; replays keep it beside the pseudonymized ID.
    std::uint8_t body = 0;
    bool operator==(const Animation&) const = default;
};
struct Animations {
    std::uint64_t region = 0;
    std::uint32_t sequence = 0;
    session::Uuid id{};
    // Complete signaled list, including sequence restarts; not a delta.
    std::vector<Animation> playing;
    std::vector<session::Uuid> sources;
    std::uint16_t unsupported_physical_events = 0;
    // ObjectAnimation: `id` is an Animesh linkset root object, not an avatar.
    bool object = false;
    bool operator==(const Animations&) const = default;
};
struct LookAt {
    std::uint64_t region=0;
    std::uint32_t sequence=0;
    session::Uuid id{},target{};
    // Region position when target is null; otherwise an unscaled target-local offset.
    std::array<double,3> position{};
    float duration=0;
    std::uint8_t type=0;
    bool operator==(const LookAt&) const = default;
};

bool valid(const Appearance& value);
bool valid(const Animations& value);
bool valid(const LookAt& value);
std::optional<Appearance> decode_appearance(const session::Packet& packet);
std::optional<Animations> decode_animations(const session::Packet& packet);
// ObjectAnimation (High 30): the complete signaled list for one Animesh object.
std::optional<Animations> decode_object_animations(const session::Packet& packet);
// Null-target positions are still global here; the circuit converts them once it knows the region.
std::optional<std::vector<LookAt>> decode_look_at(const session::Packet& packet);
}
