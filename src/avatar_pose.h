#pragma once
#include "avatar_animation.h"
#include "avatar_hand.h"
#include "avatar_face.h"
#include "avatar_system.h"
#include "avatar_constraints.h"
#include "avatar_placement.h"
#include "avatar_look.h"
#include "avatar_physics.h"
#include "skin_joint_bounds.h"
#include <stop_token>

namespace prism::avatar {
// Static influence bounds are prepared once per geometry/shape revision.
struct SkinGeometry {
    std::shared_ptr<const MeshData> mesh;
    std::shared_ptr<const std::vector<mesh::Influence>> influences;
    // Metres to one unit of the mesh once it is bound, as far as its bind matrices say; the
    // joints' own scale is not in it (skin_palette_scale of a pose's palette has both).
    float unit=1;
    std::vector<SkinBounds> bounds;
    std::vector<std::vector<SkinBounds>> section_bounds;
    // The same extents in each joint's own space, present when a binding was supplied.
    // They bound a pose from the avatar's joints alone, without this mesh's palette.
    JointBoxSet joint_boxes;
};
// With a binding, also prepares joint-space extents for palette-free bounds.
SkinGeometry prepare_skin_geometry(std::shared_ptr<const MeshData>,std::shared_ptr<const std::vector<mesh::Influence>>,unsigned joints,
                                   const ResolvedSkin* binding=nullptr);
struct PoseBinding {
    std::shared_ptr<const ResolvedSkin> skin;
    std::shared_ptr<const SystemPart> system;
    std::uint32_t rank=0;
    const ResolvedSkin& resolved() const {return system ? system->skin.binding : *skin;}
};
struct PoseGeometry {
    std::shared_ptr<const SkinGeometry> geometry;
    unsigned binding=0;
};
struct PoseRig {
    std::shared_ptr<const AvatarDefinition> definition;
    std::vector<LocalTransform> locals;
    ShapeOverrides overrides;
    std::vector<PoseBinding> bindings;
    std::vector<PoseGeometry> geometry;
    std::vector<std::shared_ptr<const SkinBinding>> palette_bindings;
    // Per binding: static factor checks for its bind matrices, and whether any geometry
    // using it lacks joint-space extents and so still needs the palette formed on the CPU.
    std::vector<std::vector<SkinFactorCheck>> bind_checks;
    std::vector<unsigned char> palette_required;
    // Attachment points skins are rigged to. Their matrices follow the skeleton's in the joint set, before rigid joints.
    std::vector<std::uint16_t> attachment_joints;
    std::vector<unsigned> rigid_joints;
    bool has_morphs=false;
    float standing_eye=0;
    // Head height above the root in the standing pose, so a nameplate keeps still while the avatar dances.
    float standing_head=0;
    std::array<std::uint16_t,4> eyes{no_joint,no_joint,no_joint,no_joint};
    LookRig look;
    PhysicsRig physics; // body physics from the shape's Physics wearable values
};
// Call on content/shape changes, not on every pose. Bindings are unique within this rig.
PoseRig prepare_pose_rig(std::shared_ptr<const AvatarDefinition>,const AvatarShape&,
                         std::vector<PoseBinding>,std::vector<PoseGeometry>,const PoseRig* previous=nullptr);
// Pose studio (pose_studio.h): the joints the player's avatar is held in instead of what its animations, head aiming
// and authored IK make of them. Used only with the definition it was taken from.
struct PoseHold {
    std::shared_ptr<const AvatarDefinition> definition;
    std::vector<LocalTransform> locals;
};
struct PoseTimings {
    double animation_ms=0,hierarchy_ms=0,palette_ms=0,bounds_ms=0,attachment_ms=0;
    double procedural_ms=0; // Local head/eye aiming, authored IK constraints and body physics.
};
struct PoseEnvironment {
    ConstraintEnvironment constraints;
    BodyDimensions dimensions;
    float shape_hover=0;
    DirectX::XMFLOAT3 appearance_hover{};
    bool seated=false;
    std::optional<DirectX::XMFLOAT3> look_target;
    // Photo mode's Eye contact: the eyes turned to this point (same space as look_target) after everything else.
    std::optional<DirectX::XMFLOAT3> eye_target;
    // The idle eye motion (saccades and blinks). Off for Animesh, which runs no default motions.
    bool idle_eyes=true;
    // Off by default: a rest pose or a test pose stays still. On, PoseScratch::physics carries the
    // masses from one evaluation of this avatar to the next.
    PhysicsControl physics;
    // True forms every mesh palette on the CPU (the reference path). False leaves palette
    // contents unformed wherever joint-space extents exist: bounds and validation then come
    // from the joints, and the published SkinPose is marked palette_deferred.
    bool cpu_palettes=true;
    std::shared_ptr<const PoseHold> hold;
};
struct EvaluatedPose {
    std::shared_ptr<const PoseRig> rig;
    double target=0;
    bool complete=false;
    float head_drop=0;
    LocalTransform root;
    AnimationStats animation;
    PoseTimings timings;
    std::vector<std::shared_ptr<std::vector<DirectX::XMFLOAT4X4>>> palettes;
    std::vector<std::shared_ptr<SkinPose>> skins;
    std::shared_ptr<SkinJoints> joints;
    // SL-space transforms indexed by definition.attachments, including HUD metadata in the definition.
    std::vector<DirectX::XMFLOAT4X4> attachments;
};
struct PoseScratch {
    AnimationScratch animation;
    HandPoseTimeline hands;
    FaceTimeline face;
    ConstraintScratch constraints;
    LookScratch look;
    std::vector<LocalTransform> locals;
    SkeletonPose skeleton;
    std::vector<SkinPaletteValidation> palette_checks;
    std::vector<JointBoxTransform> joint_boxes;
    std::vector<SkinFactorCheck> joint_checks;
    std::vector<unsigned char> deferred;
    PhysicsState physics;
};
// One owner per scratch/output. Shared published palettes/skins are never mutated.
// No geometry vertices are visited during pose evaluation.
bool evaluate_pose(std::shared_ptr<const PoseRig>,std::span<const MotionInstance>,double target,
                   PoseScratch&,EvaluatedPose&,std::stop_token={},std::uint32_t procedural_seed=0,const PoseEnvironment& = {});
}
