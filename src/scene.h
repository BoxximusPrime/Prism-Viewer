#pragma once

#include "finite.h"
#include <DirectXMath.h>
#include "surface_material.h"
#include "skin_data.h"
#include "skin_palette.h"
#include "morph_data.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <array>
#include <atomic>
#include <filesystem>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace prism {

// Region slots use the high bit. Generated avatar components start above the local ID range.
using SceneId = std::uint64_t;
inline bool avatar_scene_id(SceneId id) {return id>UINT32_MAX && !(id>>63);}

inline constexpr std::uint64_t max_mesh_geometry_bytes = 16ull * 1024 * 1024;

struct Vertex {
    DirectX::XMFLOAT3 position;
    DirectX::XMFLOAT3 normal;
    DirectX::XMFLOAT2 texcoord{};
};

struct MeshSection {
    std::uint32_t first_vertex = 0, vertex_count = 0, first_index = 0, index_count = 0;
};
struct MeshData {
    std::string name;
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices;
    // Sections retain the asset's face order, including empty LOD faces.
    std::vector<MeshSection> sections;
    // Bit per mesh face whose invalid UV domain required finite fallback.
    std::uint32_t uv_fallback_mask = 0;
    std::shared_ptr<const MorphData> morphs;
};

// Per vertex of a skinned mesh, how open the far side of each thin part is, measured against the
// whole outfit it is worn with (avatar_outfit_depth.h): one byte per vertex, 255 open, padded to
// whole words.
using SkinOpenness=std::vector<std::uint8_t>;

inline constexpr std::uint64_t no_texture = std::numeric_limits<std::uint64_t>::max();
static_assert(no_texture==material::unbound_texture);
// Texture animation on a face (llSetTextureAnim), run in the shader (animate_uv in scene.hlsl) from these
// values and the frame's animation_clock(). Mode bits and fields as world::TextureAnimation; mode 0 is none.
// `began`: animation_clock() when it was set.
struct FaceAnimation {
    std::uint8_t mode=0,size_x=1,size_y=1;
    float start=0,length=0,rate=0,began=0;
    bool operator==(const FaceAnimation&) const = default;
};
// Seconds since the process first asked; the clock texture animations, water and the stars run on. The photo tools'
// world freeze holds it (`held`, while not negative), and it carries on from there afterwards (`paused`, every second held).
namespace world_clock {
inline std::atomic<double> held{-1},paused{0};
inline double raw() {
    static const auto origin=std::chrono::steady_clock::now();
    return std::chrono::duration<double>(std::chrono::steady_clock::now()-origin).count();
}
}
inline float animation_clock() {
    const double held=world_clock::held.load();
    return float(held>=0 ? held : world_clock::raw()-world_clock::paused.load());
}
inline void freeze_animation_clock(bool frozen) {
    using namespace world_clock;
    if(frozen && held.load()<0)held.store(raw()-paused.load());
    else if(!frozen && held.load()>=0) {paused.store(raw()-held.load());held.store(-1);}
}
struct FaceMaterial {
    std::uint64_t texture = no_texture;
    DirectX::XMFLOAT4 color{1,1,1,1};
    DirectX::XMFLOAT2 scale{1,1}, offset{};
    float rotation = 0, alpha_cutoff = .5f;
    bool fullbright = false, alpha_blend = false, alpha_mask = false;
    std::shared_ptr<const material::BoundSurface> surface;
    std::shared_ptr<const material::BoundTerrain> terrain;
    bool hidden=false;
    // Too faint to show (material::clear_alpha): draws nothing in any pass. It still takes a click or hover when its object
    // answers one (Instance::touchable, commerce_click); otherwise pointer picks pass through it.
    bool invisible=false;
    bool impostor=false; // Linear, premultiplied avatar capture; never relight or decode sRGB.
    // What makes a blended face blended, for the diagnostic that leaves classes of them out (TransparencySettings::
    // skip_classes): 1 see-through as a whole, 2 glowing, 4 worn or on an avatar, 8 no soft base map, 16 PBR.
    std::uint8_t blend_class=0;
    FaceAnimation animation;
};

// Immutable evaluated skin in mesh-local Prism coordinates; instance placement
// is applied afterward. Bounds and section centers correspond to this pose.
struct SkinPose {
    std::shared_ptr<const std::vector<DirectX::XMFLOAT4X4>> palette;
    std::shared_ptr<const SkinJoints> joints;
    std::shared_ptr<const SkinBinding> binding;
    DirectX::XMFLOAT3 bounds_center{};
    float bounds_radius=0;
    // Whether the bounds and every section centre are finite, as the pose's maker found them (check_bounds):
    // 1 they are, 2 they are not, 0 not checked. The draw checks a pose that says 0 itself, reading every centre.
    std::uint8_t bounds_checked=0;
    std::vector<DirectX::XMFLOAT3> section_centers;
    MorphWeights morph_weights{};
    // Nonzero revisions identify immutable publications, including reused backing vectors.
    std::uint64_t palette_revision=0;
    SkinPaletteValidation palette_validation;
    // The palette vector carries identity and size only; its contents were never formed.
    // Entry i is binding->joints[i].left * joints->world[joint] * basis (expand_skin_palette).
    bool palette_deferred=false;
};

inline bool finite_skin_bounds(const SkinPose& skin) {
    const auto finite=[](const DirectX::XMFLOAT3& p) {return is_finite(p.x) && is_finite(p.y) && is_finite(p.z);};
    return is_finite(skin.bounds_radius) && skin.bounds_radius>=0 && finite(skin.bounds_center) &&
        std::all_of(skin.section_centers.begin(),skin.section_centers.end(),finite);
}
// For whoever makes a pose, once its bounds and section centres are final.
inline void check_bounds(SkinPose& skin) {skin.bounds_checked=finite_skin_bounds(skin) ? 1 : 2;}

struct SelectionKey {
    SceneId root=0;
    std::uint64_t lifetime=0,epoch=0;
    bool operator==(const SelectionKey&) const = default;
};

struct Instance {
    SceneId id = 0;
    std::uint64_t mesh = 0;
    DirectX::XMFLOAT3 position{};
    DirectX::XMFLOAT3 scale{1.f, 1.f, 1.f};
    DirectX::XMFLOAT3 color{1.f, 1.f, 1.f};
    float yaw = 0.f;
    bool animated = false;
    DirectX::XMFLOAT4 rotation{0.f,0.f,0.f,1.f};
    bool use_rotation = false;
    std::vector<FaceMaterial> faces;
    std::shared_ptr<const SkinPose> skin;
    // Replaces the openness stored with the mesh's thickness while SkinSettings::outfit is on;
    // used only when it has a value for every vertex.
    std::shared_ptr<const SkinOpenness> skin_open;
    bool hud=false;
    // Nonzero identity/revision certify content changes at publication; poses are independent.
    // Callers without this contract use the renderer's checked compatibility path.
    std::uint64_t render_identity=0,content_revision=0;
    SelectionKey selection;
    SceneId selection_object=0;
    bool touchable=false;
    bool commerce_click=false;
    bool probe=false; // a reflection probe's prim: seen, and picked, only while Build > Show Transparent is on
    bool sit_click=false; // the root's click action is Sit: hovering shows the sit cursor (sitting still takes the menu)
    bool click_ignore=false; // CLICK_ACTION_IGNORE: clicks and hovers pass through it as if it were not there
    SceneId avatar=0;
    bool avatar_self=false,impostor=false;
    // For what RLV hides, blackens and blanks (VisionFrame): the agent's own, which is its avatar and the Animesh it wears;
    // and an Animesh object that nobody wears, a thing of the world though it is posed and drawn as an avatar is.
    bool avatar_own=false,animesh_object=false;
    // Part of a hidden copy of the player's avatar that exists only to be pictured (Renderer::capture_avatar_pictures).
    bool avatar_preview=false;
    // A flexible prim (world/flexible.h): its skin bends it along its own length, not an avatar's skeleton, so it
    // stands at its own position even when worn.
    bool flexible=false;
    // Shadow level of detail (ShadowSettings::avatar_lod): a worn rigged mesh at a lower level of detail, posed by
    // the same skin, drawn only into shadow maps (`shadow_only`), in place of the part it stands for, which is then
    // drawn into none (`shadow_proxied`).
    bool shadow_only=false,shadow_proxied=false;
    // The player's own head as the previous viewer hid it in mouselook (Renderer::set_first_person): the system head,
    // eyelashes, hair and eyes, and what is worn on the head's points (avatar_lad's visible_in_first_person false).
    // It still casts shadows.
    bool avatar_head=false;
    DirectX::XMFLOAT3 avatar_root{};
    DirectX::XMFLOAT4 avatar_rotation{0,0,0,1};
    // The avatar's head as hair shading rounds hair about it (avatar::AvatarDraw::head): the middle of the skull, and down.
    DirectX::XMFLOAT3 skull_middle{},skull_down{0,-1,0};
    // A face of it is shaded as hair (material::BoundSurface::hair): what hair_depth looks for.
    bool hair=false;
    std::uint64_t focus_lifetime=0;
};

// Renderer-facing light data contains no asset identity. Projector images use
// the same generation-checked handles and retirement rules as surface maps.
struct SceneLight {
    SceneId id=0;
    DirectX::XMFLOAT3 position{},scale{1,1,1};
    DirectX::XMFLOAT4 rotation{0,0,0,1};
    DirectX::XMFLOAT3 color{};
    float radius=0,cutoff=0,falloff=0;
    bool projector=false;
    DirectX::XMFLOAT3 projector_params{};
    std::uint64_t projector_texture=no_texture;
};

struct SceneProbe {
    SceneId id=0;
    std::uint64_t lifetime=0;
    DirectX::XMFLOAT3 position{},scale{1,1,1};
    DirectX::XMFLOAT4 rotation{0,0,0,1};
    float ambiance=0,near_clip=0;
    std::uint8_t flags=0;
};

// What a list of instances kept from frame to frame (SceneSnapshot) knows about its last update, for a reader
// that keeps its own state by place and would otherwise read every instance to find what changed.
struct SceneLayout {
    // `serial` advances when an instance arrives, leaves or changes place; `update` with every update.
    std::uint64_t serial=0,update=0;
    // By place, since the update before: 1 its content (identity, content revision, mesh, or it has none to
    // tell by), 2 its pose or where it stands (skin, position, scale, rotation, its avatar's root).
    std::vector<std::uint8_t> changed;
};

// Borrow either fixture storage or world-owned instances for one render call.
class InstanceView {
public:
    InstanceView() = default;
    InstanceView(std::span<const Instance> instances) : instances_(instances) {}
    InstanceView(const std::vector<Instance>& instances) : instances_(instances) {}
    template<std::size_t N> InstanceView(const std::array<Instance,N>& instances) : instances_(instances) {}
    template<std::size_t N> InstanceView(std::span<Instance,N> instances) : instances_(instances) {}
    InstanceView(std::span<const Instance* const> refs) : refs_(refs) {}
    std::size_t size() const { return refs_.empty() ? instances_.size() : refs_.size(); }
    const Instance& operator[](std::size_t i) const { return refs_.empty() ? instances_[i] : *refs_[i]; }
    // Null for a list nobody keeps track of.
    const SceneLayout* layout() const { return layout_; }
    InstanceView with_layout(const SceneLayout* layout) const { auto view=*this; view.layout_=layout; return view; }
private:
    std::span<const Instance> instances_;
    std::span<const Instance* const> refs_;
    const SceneLayout* layout_=nullptr;
};

struct Scene {
    std::vector<MeshData> meshes;
    std::vector<Instance> instances;
};

}
