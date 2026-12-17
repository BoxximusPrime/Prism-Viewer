#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// How avatar body physics are shown (avatar_physics.h). Each avatar's Physics wearable sets how its
// breasts, belly and butt move; these scale that for every avatar this viewer draws.
// `strength` multiplies how far a part moves for a given body movement, before the part's own Max
// Effect limit; `reach` multiplies that limit. Both 1 show the wearable as its owner set it.
struct AvatarPhysicsSettings {
    bool enabled=true;
    bool others=true;       // also move other people's avatars, not only the player's
    float strength=1.5f;    // 0 (still) to 2
    float reach=1.0f;       // 0 (still) to 1.5
    bool operator==(const AvatarPhysicsSettings&) const = default;
};
struct AvatarPhysicsControl {
    const char* id; const char* key; float AvatarPhysicsSettings::*member; float fallback,minimum,maximum;
};
inline constexpr AvatarPhysicsControl avatar_physics_controls[]{
    {"avatar-physics-strength","graphics.avatar_physics.strength",&AvatarPhysicsSettings::strength,1.5f,0.0f,2.0f},
    {"avatar-physics-reach","graphics.avatar_physics.reach",&AvatarPhysicsSettings::reach,1.0f,0.0f,1.5f},
};
inline AvatarPhysicsSettings bounded_avatar_physics_settings(AvatarPhysicsSettings value) {
    for(const auto& control:avatar_physics_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
    }
    return value;
}
}
