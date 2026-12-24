#pragma once
// Animation files to upload: BVH motion capture read as the reference viewer reads it, and Second Life's own .anim format,
// which decode() reads and encode() writes. A clip not on the grid yet plays through show_local().
#include "animation_decode.h"
#include "avatar_definition.h"
#include "session_messages.h"
#include <memory>

namespace prism::animation {
inline constexpr float max_duration=60; // seconds; longer is refused by the simulator
struct FileResult {
    Clip clip;
    std::string error;        // for the person; empty when the clip can be uploaded
    unsigned ignored=0;       // joints of the file the avatar does not have
};
// Frame 0 is a reference pose: it is not played, joints that never leave it are left out, and the hips start from it.
FileResult read_bvh(std::string_view text,const avatar::SkeletonDefinition&);
// The asset's bytes, version 1.0.
std::vector<std::uint8_t> encode(const Clip&);
// Sets the clip's priority, moving each joint's by as much.
void set_priority(Clip&,int priority);

// One clip that lives only in this viewer, asked for by its id as any animation is. Replaces the one before; null ends it.
void show_local(const session::Uuid&,std::shared_ptr<const Clip>);
std::shared_ptr<const Clip> local_clip(const session::Uuid&);
}
