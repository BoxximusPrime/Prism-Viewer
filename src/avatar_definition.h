#pragma once

#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <limits>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace prism::avatar {

inline constexpr std::uint16_t no_joint = std::numeric_limits<std::uint16_t>::max();
inline constexpr unsigned definition_joint_limit = 512, definition_parameter_limit = 2048;

// Content and evaluation stay in SL coordinates until palette publication.
struct LocalTransform {
    DirectX::XMFLOAT3 position{}, scale{1,1,1};
    DirectX::XMFLOAT4 rotation{0,0,0,1};
};
struct JointDefinition {
    std::string name;
    std::uint16_t parent = no_joint;
    LocalTransform rest;
    DirectX::XMFLOAT3 pivot{}, end{};
    bool volume = false, extended = false, synthetic = false;
};
struct SkeletonDefinition {
    std::vector<JointDefinition> joints;
    std::map<std::string,std::uint16_t,std::less<>> names;
    std::uint16_t find(std::string_view name) const;
};
struct JointDelta {
    std::uint16_t joint = no_joint;
    DirectX::XMFLOAT3 scale{}, offset{};
};
struct DrivenParameter {
    unsigned target = 0;
    float min1=0, max1=1, max2=1, min2=1;
};
struct VisualParameter {
    unsigned id = 0, group = 0, master = 0;
    std::string name;
    float minimum = 0, maximum = 1, initial = 0;
    unsigned sex = 3; // Female 1, male 2, both 3.
    int mesh = -1;
    bool morph = false;
    int mask_slot = -1; // Baked texture slot, independent of the image's alpha channel.
    bool mask_invert = false;
    std::vector<JointDelta> deltas;
    std::vector<DrivenParameter> driven;
    // Appearance editor: the panel it is listed on (edit_group, such as "shape_head"), its place there,
    // its labels, and where the reference viewer's min/max preview camera looks from (metres from the
    // panel's joint, degrees around the avatar from its front, metres up). Empty labels fall back to name.
    std::string edit_group,label,label_min,label_max;
    // The wearable that holds it ("shape", "physics", ...; empty for none), as avatar_lad.xml names it.
    std::string wearable;
    float edit_order=0,camera_distance=.5f,camera_angle=0,camera_elevation=0;
};
struct SystemMeshDefinition {
    std::string type, file, reference;
    unsigned lod = 0;
    float minimum_pixel_area = 0;
};
struct AttachmentDefinition {
    unsigned id = 0;
    std::string name;
    std::uint16_t joint = no_joint;
    LocalTransform transform;
    bool hud = false, first_person = false;
};
// Baked texture layers (avatar_lad.xml layer_set and global_color): what the texture compositor
// (texture_compositor.h) draws for each bake slot. `parameter` indexes AvatarDefinition::parameters.
struct LayerColor {
    unsigned parameter=0;
    enum class Operation : unsigned { add, multiply, blend } operation=Operation::add;
    std::vector<std::array<float,4>> colors; // 0..1, spread evenly over the parameter's 0..1 weight
};
struct LayerAlpha {
    unsigned parameter=0;
    std::string file;      // a one-channel image the weight thresholds (domain 0) or ramps; empty: the weight itself
    float domain=0;
    bool multiply=false, skip_if_zero=false;
};
struct LayerDefinition {
    std::string name,file,global_color;
    int texture_entry=-1;  // the wearable texture it draws (TextureEntry index), -1 none
    int wearable=-1;       // the wearable type that texture belongs to: drawn once per worn wearable of it
    bool file_is_mask=false, alpha_only=false, visibility_mask=false, write_all_channels=false, bump=false;
    std::array<float,4> fixed_color{};
    std::vector<LayerColor> colors;
    std::vector<LayerAlpha> alphas;
};
struct LayerSetDefinition {
    unsigned slot=0,width=0,height=0; // slot: avatar::BakeSlot order
    bool clear_alpha=true;
    std::vector<LayerDefinition> layers;
};
struct GlobalColorDefinition { std::string name; std::vector<LayerColor> colors; };
struct AvatarDefinition {
    SkeletonDefinition skeleton;
    std::vector<VisualParameter> parameters;
    std::map<unsigned,unsigned> parameter_ids;
    std::vector<unsigned> transmitted, driver_order;
    std::vector<SystemMeshDefinition> meshes;
    std::vector<AttachmentDefinition> attachments;
    std::vector<LayerSetDefinition> layer_sets;
    std::vector<GlobalColorDefinition> global_colors;
};
struct AvatarShape {
    std::vector<LocalTransform> joints;
    std::vector<float> weights;
    bool male = false;
};

// Bounded XML input; invalid definitions throw std::runtime_error before publication.
SkeletonDefinition decode_skeleton(std::string_view xml);
AvatarDefinition decode_definition(std::string_view skeleton_xml,std::string_view appearance_xml);
AvatarShape evaluate_shape(const AvatarDefinition& definition,std::span<const std::uint8_t> visual_parameters);
// The weight a driver parameter at `value` gives a parameter it drives (LLDriverParam::getDrivenWeight).
float driven_weight(float value,const VisualParameter& source,const VisualParameter& target,const DrivenParameter&);

}
