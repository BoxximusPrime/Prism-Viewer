#pragma once

#include "session_messages.h"
#include "texture_entry.h"
#include "particle_system.h"
#include <span>
#include <variant>
#include <vector>

namespace prism::world {

using Vec3 = std::array<float, 3>;
using Rotation = std::array<float, 4>;

// Wire quantization is retained exactly; geometry interprets the parameters later.
struct Shape {
    std::uint8_t path = 0, profile = 0;
    std::uint16_t path_begin = 0, path_end = 0, profile_begin = 0, profile_end = 0, hollow = 0;
    std::uint8_t scale_x = 100, scale_y = 100;
    std::int8_t shear_x = 0, shear_y = 0, twist = 0, twist_begin = 0;
    std::int8_t radius = 0, taper_x = 0, taper_y = 0, skew = 0;
    std::uint8_t revolutions = 0, sculpt_type = 0;
    bool sculpt = false, flexible = false;
    // ExtendedMesh (0x70) ANIMATED_MESH_ENABLED: on a linkset root, the linkset is Animesh.
    bool animated = false;
    bool operator==(const Shape&) const = default;
};

// A flexible prim's parameters as sent: softness rides in the top bit of tension and of drag.
struct FlexibleParams {
    std::uint8_t tension=0,drag=0,gravity=0,wind=0;
    Vec3 force{};
    bool operator==(const FlexibleParams&) const = default;
};

struct PbrFace {
    std::uint8_t face = 0;
    session::Uuid material{};
    bool operator==(const PbrFace&) const = default;
};
struct Light {
    std::array<std::uint8_t,4> color{};
    float radius=0,cutoff=0,falloff=0;
    bool operator==(const Light&) const = default;
};
struct Projector {
    session::Uuid texture{};
    Vec3 params{};
    bool operator==(const Projector&) const = default;
};

struct ReflectionProbe {
    float ambiance=0,near_clip=0;
    std::uint8_t flags=0; // SL: box=1, include avatars=2, mirror=4.
    bool operator==(const ReflectionProbe&) const = default;
};
bool valid_probe(const ReflectionProbe& value);

// llSetTextureAnim as sent (the TextureAnim block): mode bits ON 1, LOOP 2, REVERSE 4, PING_PONG 8,
// SMOOTH 0x10, ROTATE 0x20, SCALE 0x40; the face it animates, or -1 for all; the frame grid; the first
// frame, frame count (0: the whole grid) and frames per second. Rotation and scale use start/length as values.
struct TextureAnimation {
    std::uint8_t mode=0;
    std::int8_t face=-1;
    std::uint8_t size_x=1,size_y=1;
    float start=0,length=0,rate=0;
    bool operator==(const TextureAnimation&) const = default;
};
struct Kinematics {
    std::optional<Vec3> velocity, acceleration, angular_velocity;
    std::optional<Rotation> collision_plane;
    // The region's time dilation when the update was sent (its packet's header, 0 to 1): how fast the
    // simulator's time ran against real time, and so how far the object travels per second it is predicted.
    std::optional<float> dilation;
    bool operator==(const Kinematics&) const = default;
};
struct AvatarNameValues {
    std::string first, last, title;
    bool operator==(const AvatarNameValues&) const = default;
};
bool valid_kinematics(const Kinematics& value);

struct FullObject {
    std::uint64_t region = 0;
    std::uint32_t sequence = 0, local_id = 0, parent_id = 0;
    session::Uuid global_id{};
    session::Uuid asset_id{};
    std::uint8_t pcode = 0, material = 0;
    Vec3 position{}, scale{};
    Rotation rotation{0, 0, 0, 1};
    Shape shape;
    std::vector<PbrFace> pbr_faces;
    std::optional<Light> light;
    std::optional<Projector> projector;
    std::optional<ReflectionProbe> probe;
    std::optional<FlexibleParams> flexible_params;
    std::optional<TextureEntry> appearance;
    // Present only while switched on.
    std::optional<TextureAnimation> texture_animation;
    bool appearance_invalid = false;
    std::uint8_t state = 0;
    Kinematics kinematics;
    // Replay preserves original UUID ordering without storing the original UUID.
    std::uint32_t asset_order = 0;
    // Session-only inventory identity for restoring the existing outfit; not recorded.
    std::optional<session::Uuid> attachment_item;
    // Session-only simulator name values; intentionally omitted from replays.
    std::optional<AvatarNameValues> avatar_name;
    bool handles_touch = false;
    std::uint8_t click_action = 0;
    bool takes_money = false;
    // The simulator's UpdateFlags for this agent (object_modify, object_move, ...). Session-only.
    std::uint32_t update_flags = 0;
    // Floating text set by a script (llSetText), without its terminating NUL, and its colour as
    // RGBA with alpha already restored (the wire inverts it). Empty text means none. Session-only.
    std::string text;
    std::array<std::uint8_t,4> text_color{};
    // The prim's particle source (PSBlock), none when it has none. Session-only: not recorded in replays.
    std::optional<ParticleSystem> particles;
    // The update named a particle system this viewer could not read, so the prim has none.
    bool particles_rejected=false;
};
inline constexpr std::uint32_t object_modify_flag=0x4,object_copy_flag=0x8,object_any_owner_flag=0x10,object_you_owner_flag=0x20,object_move_flag=0x100,
    object_allow_drop_flag=0x10000,object_inventory_empty_flag=0x800;
inline constexpr std::uint32_t object_include_in_search_flag=0x8000,object_group_owned_flag=0x40000;
inline constexpr std::uint32_t object_scripted_flag=0x40,object_takes_money_flag=0x200;
inline constexpr std::uint32_t object_use_physics_flag=0x1,object_phantom_flag=0x400,object_permanent_flag=0x1000,object_character_flag=0x2000,
    object_volume_detect_flag=0x4000,object_temporary_flag=0x20000000;
struct Motion {
    std::uint64_t region = 0;
    std::uint32_t sequence = 0, local_id = 0;
    bool avatar = false;
    Vec3 position{};
    Rotation rotation{0, 0, 0, 1};
    std::optional<TextureEntry> appearance;
    bool appearance_invalid = false;
    // A pending motion can combine pose and appearance from different packets.
    std::optional<std::uint32_t> appearance_sequence;
    std::uint8_t state = 0;
    Kinematics kinematics;
    bool operator==(const Motion&) const = default;
};
struct CacheProbe {
    std::uint64_t region = 0;
    std::uint32_t sequence = 0, local_id = 0, crc = 0;
    // Current flags: a cache hit takes these, not the ones stored with the block.
    std::uint32_t update_flags = 0;
};
using ObjectEvent = std::variant<FullObject, Motion, CacheProbe>;

// One ObjectUpdateCompressed block, as stored by the persistent object cache.
struct CachedBlock {
    std::uint32_t local_id=0,crc=0,update_flags=0;
    std::vector<std::uint8_t> data;
};
// Parse one complete object update atomically. Avatar name values and floating text are session-only;
// other text, owners and packet bytes are not retained, except that `cacheable`
// (when given) receives the validated compressed blocks for the object cache.
std::optional<std::vector<ObjectEvent>> decode_objects(const session::Packet& packet,std::vector<CachedBlock>* cacheable=nullptr);
// Decodes a cached block exactly as a network ObjectUpdateCompressed block.
std::optional<FullObject> decode_cached(std::uint64_t region,std::uint32_t sequence,const CachedBlock&);
session::Packet request_objects(const session::CircuitIdentity& identity, std::span<const std::uint32_t> local_ids);
bool valid_full(const FullObject& object);
bool valid_motion(const Motion& motion);
std::optional<std::vector<PbrFace>> decode_pbr_faces(std::span<const std::uint8_t> bytes);
// A sound the simulator asks to be played. SoundTrigger (High 29: llTriggerSound, gestures, sounds played from
// inventory) carries its own place and region; AttachedSound (Medium 13: llPlaySound, llLoopSound, llStopSound)
// plays from the object and follows it; AttachedSoundGainChange (Medium 14: llAdjustSoundVolume).
struct Sound {
    enum class Kind : std::uint8_t { trigger, attached, gain };
    // AttachedSound flags, as LLAudioEngine.
    static constexpr std::uint8_t loop=0x01, queue=0x10, stop=0x20;
    Kind kind=Kind::trigger;
    session::Uuid sound{}, owner{}, object{}, parent{};
    std::uint64_t region=0;  // SoundTrigger: the region `position` is in
    Vec3 position{};
    float gain=1;
    std::uint8_t flags=0;
    bool operator==(const Sound&) const = default;
};
std::optional<Sound> decode_sound(const session::Packet& packet);
// A simulator sound (world_protocol.h Sound) as the worker placed and classified it. Sounds from avatars
// (gestures, sounds played from inventory) and from anything they wear are gestures; the rest are effects.
struct SoundPlay {
    enum class Action : std::uint8_t { play, stop, gain, stop_all };
    enum class Channel : std::uint8_t { sfx, gesture };
    Action action=Action::play;
    Channel channel=Channel::sfx;
    session::Uuid sound{}, object{};
    Vec3 position{};       // Second Life's axes, relative to the primary region
    float gain=1;
    bool loop=false;
    bool attached=false;   // plays from `object` and follows it (SoundPositions)
    bool queue=false;      // llSetSoundQueueing: starts when the object's current sound ends, not over it
    std::uint8_t flags=0;  // AttachedSound flags as sent (PRISM_SOUND_LOG)
};
// Where each object playing an attached sound is now; replaced whole when any of them moves.
struct SoundPositions {
    std::uint64_t revision=0;
    std::vector<std::pair<session::Uuid,Vec3>> items;
};

}
