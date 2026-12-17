#pragma once
#include "avatar_definition.h"

namespace prism::avatar {
struct BodyDimensions {float pelvis_to_foot=0,height=0;};
BodyDimensions body_dimensions(const SkeletonDefinition&,std::span<const LocalTransform>);
float shape_hover(const AvatarDefinition&,const AvatarShape&);
enum class Posture { standing, sitting_ground, seated_parent };
// All values remain in SL coordinates. Physics origin is the simulator object center.
LocalTransform place_avatar(const LocalTransform& physics,const BodyDimensions&,float shape_hover,
                            DirectX::XMFLOAT3 appearance_hover,float pelvis_fixup,Posture);
}
