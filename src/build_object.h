#pragma once
// The Build window's Object and Features tabs: what they show about the selected linkset's root, and the
// messages that edits turn into. Pure, so the rules and byte layouts are testable; the window displays
// the model and the viewer sends the steps.
#include "build_general.h"
#include "build_shape.h"
#include "legacy_material.h"
#include "manipulator.h"
#include "texture_entry.h"
#include "world_protocol.h"
#include <array>
#include <optional>
#include <string>
#include <vector>

namespace prism::build {

// What the simulator last said about the root, and the agent's rights over it.
struct ObjectState {
    bool present=false;
    std::uint32_t flags=0;                     // the root's UpdateFlags for this agent
    std::uint8_t click_action=0;
    unsigned parts=0;
    world::Shape shape;
    std::uint8_t material=0;
    session::Uuid asset_id{};
    std::optional<world::FlexibleParams> flexible;
    std::optional<world::Light> light;
    std::optional<world::Projector> projector;
    std::optional<world::ReflectionProbe> probe;
    const session::ObjectProperties* properties=nullptr;
    const session::PhysicsParams* physics=nullptr;
    bool self_owned=false;                     // locking needs ownership
    // The texture on the linkset's faces: one shared by every face, or none when they differ.
    std::optional<session::Uuid> diffuse;bool diffuse_known=false;
    // The first face's colour (sRGB bytes, alpha last), and whether other faces differ in colour or in alpha.
    std::array<std::uint8_t,4> face_color{255,255,255,255};bool color_mixed=false,alpha_mixed=false;
    // The first face shown, its index and its prim's size (repeats per metre), and which of its values (face_mixed_*)
    // the other faces do not share.
    world::TextureFace face{};std::uint32_t face_index=0;std::array<float,3> face_scale{1,1,1};std::uint32_t face_mixed=0;
    // That face's legacy material: none without one, or while it is still coming (legacy_pending). legacy_capable: the
    // region takes legacy materials (RenderMaterials).
    std::optional<legacy::Material> legacy;bool legacy_pending=false,legacy_capable=false;
    // Its PBR material (none for none), whether faces differ in it, and whether any face shows media. hide_water: the
    // face hides water (the alpha gradient texture, opaque, no normal or specular map, alpha blending).
    session::Uuid pbr{};bool pbr_mixed=false,media=false,hide_water=false;
    // The region takes PBR materials (ModifyMaterialParams) and media (ObjectMedia); the first media face's home URL and
    // auto-play, once ObjectMedia has said.
    bool pbr_capable=false,media_capable=false;
    std::string media_url;bool media_auto_play=false;
};
// Which values of the first face others do not share (ObjectState::face_mixed).
inline constexpr std::uint32_t face_mixed_glow=1,face_mixed_fullbright=2,face_mixed_bump=4,face_mixed_shiny=8,face_mixed_tex_gen=16,
    face_mixed_scale_u=32,face_mixed_scale_v=64,face_mixed_offset_u=128,face_mixed_offset_v=256,face_mixed_rotation=512,face_mixed_material=1024,
    face_mixed_repeats=2048,face_mixed_hide_water=4096;
std::uint32_t face_differences(const world::TextureFace&,std::uint32_t index,const std::array<float,3>& scale,
                               const world::TextureFace& first,std::uint32_t first_index,const std::array<float,3>& first_scale);
// The Texture tab's map layers: the diffuse texture (in the faces) and a legacy material's normal and specular maps.
enum class MapLayer : std::uint8_t { diffuse, normal, specular };
// One layer's mapping as shown: repeats (planar faces show twice what they hold, as the reference viewer does), offsets,
// rotation in degrees and repeats per metre.
struct MapRows {
    std::string scale_u="1.00000",scale_v="1.00000",offset_u="0.00000",offset_v="0.00000",rotation="0.00",repeats="1.0";
    bool operator==(const MapRows&) const = default;
};

struct ObjectModel {
    using Check=GeneralModel::Check;
    bool present=false;
    Check locked,physical,temporary,phantom;
    // Physics and material.
    bool physics_enabled=false,material_enabled=false;
    std::string physics_shape="prim",material="wood";
    std::string gravity="1.000",friction="0.600",density="1000.0",restitution="0.500";
    // Flexible path.
    Check flexible;bool flexible_values_enabled=false;
    std::string softness="2",flex_tension="1.0",flex_drag="2.0",flex_gravity="0.3",flex_wind="0.0",flex_force_x="0.000",flex_force_y="0.000",flex_force_z="0.000";
    // Light and projector.
    Check light;bool light_values_enabled=false;
    std::string light_color="#ffffff",light_intensity="0.500",light_radius="5.000",light_falloff="1.000";
    std::string projector_texture="None",fov="0.000",focus="0.000",ambiance="0.000";
    // Reflection probe.
    Check probe;bool probe_values_enabled=false,probe_volume_enabled=false;
    std::string probe_volume="sphere",probe_update="static",probe_ambiance="0.000",probe_clip="0.000";
    Check animesh;
    // Shape.
    bool shape_enabled=false,mesh=false;
    std::string base="box";
    ShapeUi shape;
    Check sculpt_mirror,sculpt_invert;
    std::string sculpt_stitch="sphere",sculpt_texture="None";
    // The Texture tab's diffuse texture ("None", "Several", or a UUID) and whether it can be changed.
    std::string diffuse_texture="None";bool texture_enabled=false;
    // The Texture tab's surface: colour as sRGB hex, transparency in percent (empty when faces differ).
    std::string face_color="#ffffff",transparency="0";bool color_mixed=false;
    // The rest of the Texture tab, from the first face (empty or unticked where faces differ). Glow 0..1; bumpiness,
    // shininess and mapping as the selects name them.
    std::string glow="0.00";Check fullbright,hide_water;
    std::string bumpiness="none",shininess="none",mapping="default";
    std::array<MapRows,3> maps;   // by MapLayer
    // What may be changed: faces_enabled the faces' own values (glow, bumpiness, shininess, mapping), maps_enabled each
    // layer's mapping rows (the normal and specular rows need that map). Nothing else while the faces hide water.
    bool faces_enabled=false;std::array<bool,3> maps_enabled{};
    // Legacy material: settable with modify rights where the region takes them. Alpha mode as the select names it; cutoff,
    // glossiness and environment 0..255. Bumpiness and shininess read "texture" while a normal or specular map is set.
    bool materials_enabled=false;
    std::string alpha_mode="blend",alpha_cutoff="0",normal_texture="None",specular_texture="None",glossiness="51",environment="0",specular_color="#ffffff";
    // Which material page fits the face (textures, pbr or media), its PBR material ("None", "Several" or an id) and
    // whether it can be changed.
    std::string material_kind="textures",pbr_material="None";bool pbr_enabled=false;
    bool media=false;  // a face shows media (Remove takes it off)
    // Media's home URL and auto-play, settable where the region takes media.
    std::string media_url;Check media_auto_play;bool media_enabled=false;
    bool planar_align_enabled=false; // the faces are all planar: Align planar faces and Align line them up
    std::string texture_note;        // why much of the tab is off (a PBR material, hidden water), or empty
    bool operator==(const ObjectModel&) const = default;
};

ObjectModel describe_object(const ObjectState&);

// What the Features tab's controls hold, as typed (colours as sRGB). light_paste is the Light section's Paste: the light
// on or off with the values given (whatever the prim had), and with `projector` a projector of that image.
enum class FeatureSection : std::uint8_t { physics, material, flexible, light, probe, animesh, light_paste };
struct FeatureValues {
    std::string physics_shape="prim",material="wood";
    float gravity=1,friction=.6f,density=1000,restitution=.5f;
    bool flexible=false;
    float softness=2,flex_tension=1,flex_drag=2,flex_gravity=.3f,flex_wind=0;
    std::array<float,3> flex_force{};
    bool light=false;
    std::array<float,3> light_color{1,1,1};
    float intensity=.5f,radius=5,falloff=1,fov=.5f,focus=0,ambiance=0;
    bool probe=false;
    std::string probe_volume="sphere",probe_update="static";
    float probe_ambiance=0,probe_clip=0;
    bool animesh=false;
    std::optional<session::Uuid> projector;
};
// The flags of one prim to send: the bits not given keep what that prim has.
struct FlagsChange {
    std::optional<bool> physical,temporary,phantom;
    std::optional<session::PhysicsParams> physics;
};
// One message for the linkset: a property change for the root, a flags change for every prim, or a property
// change repeated for every prim. `uniform_scale` first makes the root's size equal on all three axes.
struct Step {
    std::optional<session::PropertyChange> change;
    std::optional<FlagsChange> flags;
    bool every_prim=false;
    bool uniform_scale=false;
};
std::vector<Step> feature_steps(FeatureSection,const FeatureValues&,const ObjectState&);
// The shape rows as typed, and what they act on.
struct ObjectValues {
    std::string base="box";
    ShapeUi shape;
    bool sculpt_mirror=false,sculpt_invert=false;
    std::string sculpt_stitch="sphere";
    std::optional<session::Uuid> sculpt_map; // paste: the sculpt map copied (none: the prim's own, or the default)
};
// paste gives the prim the whole shape: its type, the rows, and for a sculpt its map and stitching.
enum class ObjectSection : std::uint8_t { shape_type, shape_values, sculpt, paste };
std::vector<Step> object_steps(ObjectSection,const ObjectValues&,const ObjectState&);
enum class ObjectFlag : std::uint8_t { locked, physical, temporary, phantom };
// The Texture tab's surface colour and transparency, for every face the agent may change. While a colour is being
// picked, begin remembers every prim's faces, apply previews, revert puts back exactly what begin remembered (each
// face's own colour), and end forgets it. A typed transparency is a single apply.
struct SurfaceEdit {
    enum class Action : std::uint8_t { begin, apply, revert, end } action=Action::apply;
    std::optional<std::array<float,3>> color;  // sRGB, 0..1
    std::optional<float> transparency;         // percent, 0..100
    // The rest of the faces' own values (ObjectImage): glow 0..1, bump 0..17, shiny 0..3, planar mapping, a texture (Paste).
    std::optional<float> glow;
    std::optional<bool> fullbright,planar,hide_water;
    std::optional<std::uint8_t> bump,shiny;
    std::optional<session::Uuid> texture;
    bool remove_media=false;  // takes media off the faces (only faces whose prim then has none left: no ObjectMedia here)
    // Media for the faces: its home URL and whether it plays by itself (ObjectMedia, with the faces' media bits).
    std::optional<std::string> media_url;bool media_auto_play=false;
    // A PBR material for the faces (ModifyMaterialParams; a zero id takes it off).
    std::optional<session::Uuid> pbr;
    // Align planar faces: after the edit, every planar face lines its diffuse mapping (all layers with `all_layers`) up
    // with the first face shown; `align_others` also lines up the faces of the other objects selected (Align).
    bool align_planar=false,align_others=false;
    // Mapping of `layer` (diffuse in the faces, normal or specular in their materials): repeats as shown, offsets,
    // rotation in degrees, or repeats per metre (each face's repeats from its prim's size along the face). `all_layers`
    // applies it to all three (Lock); `align` gives the normal and specular maps the diffuse texture's mapping.
    MapLayer layer=MapLayer::diffuse;bool all_layers=false,align=false;
    std::optional<float> scale_u,scale_v,offset_u,offset_v,rotation,repeats;
    // Legacy material values: a map (a zero id takes it off), alpha mode 0..3, cutoff, glossiness and environment
    // 0..255, specular colour (sRGB, 0..1).
    std::optional<session::Uuid> normal_map,specular_map;
    std::optional<std::uint8_t> alpha_mode,alpha_cutoff,glossiness,environment;
    std::optional<std::array<float,3>> specular_color;
};
// Whether the edit changes faces' own values (an ObjectImage) or their legacy materials (RenderMaterials), and whether
// what is shown allows it.
bool changes_faces(const SurfaceEdit&);
bool changes_materials(const SurfaceEdit&);
bool surface_allowed(const ObjectModel&,const SurfaceEdit&);
// A prim's faces with the edit's own values set on every face (or only the faces listed); the rest is kept. `faces`
// and `scale` are the prim's face count and size, for repeats per metre.
world::TextureEntry surface_entry(world::TextureEntry,const SurfaceEdit&,std::span<const std::uint32_t> only={},
                                  std::uint32_t faces=0,const std::array<float,3>& scale={1,1,1});
// One face's legacy material after the edit: `current` is its material now (none for none), `face` the face as it is
// after surface_entry (the diffuse mapping Align copies). Returns none when the face is to have no material: no maps
// and alpha blending, as the reference viewer takes a default material off.
std::optional<legacy::Material> material_edit(std::optional<legacy::Material> current,const SurfaceEdit&,const world::TextureFace& face,
                                              std::uint32_t index,const std::array<float,3>& scale);
// Stretch textures, as the reference viewer's adjustTexturesByScale: once a prim's size has gone from `before` to
// `after`, with `stretch` its planar faces take repeats that stretch the texture with the prim (as default faces do by
// themselves); without, its default faces take repeats that keep the texture's size (as planar faces do). Each face
// changed comes back with the factors its S and T repeats took, for its legacy material's maps.
struct StretchedFace {std::uint32_t index=0;float s=1,t=1;};
std::vector<StretchedFace> stretch_entry(world::TextureEntry&,std::uint32_t faces,const Vec3& before,const Vec3& after,bool stretch);
// Whether a face hides water, given its legacy material (none for none).
bool hides_water(const world::TextureFace&,const std::optional<legacy::Material>&);
// The texture axes of a face (which of the prim's size gives its S and T repeats per metre), as the reference viewer's
// LLPrimitive::getTESTAxes.
std::array<unsigned,2> face_axes(std::uint32_t face);
// Planar alignment, as the reference viewer's LLFace::getPlanarProjectedParams and calcAlignedPlanarTE: a face's planar
// projection frame in the world and its scale against default mapping (from its normal and binormal in its prim's unit
// space and the prim's world placement), and the mapping that lines a face up with a reference face. Mappings are as a
// face holds them (repeats unhalved, rotation in radians).
struct PlanarFace {Quat rotation{0,0,0,1};Vec3 position{};float scale=0;};
struct FaceMapping {float scale_s=1,scale_t=1,offset_s=0,offset_t=0,rotation=0;};
PlanarFace planar_face(const Vec3& normal,const Vec3& binormal,const Quat& rotation,const Vec3& position);
std::optional<FaceMapping> aligned_planar(const PlanarFace& reference,const FaceMapping& mapping,const PlanarFace& face);
FaceMapping face_mapping(const world::TextureFace&);
bool planar_mapping(const world::TextureFace&);
// The edit that gives a planar face this mapping (on every layer with `all_layers`).
SurfaceEdit aligned_edit(const FaceMapping&,bool all_layers);
// What the Object, Features and Texture tabs ask for: one edit of one control.
struct ObjectEditRequest {
    enum class Kind : std::uint8_t { flag, feature, shape, surface } kind=Kind::flag;
    ObjectFlag flag=ObjectFlag::locked;bool on=false;
    FeatureSection feature=FeatureSection::physics;FeatureValues features;
    ObjectSection shape=ObjectSection::shape_values;ObjectValues values;
    SurfaceEdit surface;
    std::string field; // the control changed (its id): other objects selected with this one take that value alone
};
// The edit for another object selected with the one shown (Shift+click): that object's own values, with only the
// request's field taken from the request. A request without a field it knows (a paste, a shape type, a flag) is the same
// for every object.
ObjectEditRequest edit_for_other(const ObjectEditRequest&,const ObjectModel& other);

// A flag checkbox: its new state.
std::vector<Step> flag_steps(ObjectFlag,bool on);
// A texture chosen in the texture picker. A sculpt keeps its stitching; a projector keeps its values, or takes the
// defaults when it had none, and goes off when no texture is chosen. Nothing for a prim that is not a sculpt, or
// (for a projector) not a light.
std::vector<Step> sculpt_texture_steps(const session::Uuid&,const ObjectState&);
std::vector<Step> projector_texture_steps(const session::Uuid&,const ObjectState&);
// The prim's shape as the shape message carries it.
session::PrimShape prim_shape(const world::Shape&);

// The extra-parameter blocks, as they go on the wire.
std::vector<std::uint8_t> flexible_block(float softness,float tension,float drag,float gravity,float wind,const std::array<float,3>& force);
std::vector<std::uint8_t> light_block(const std::array<std::uint8_t,4>& rgba,float radius,float cutoff,float falloff);
std::vector<std::uint8_t> projector_block(const session::Uuid& texture,float fov,float focus,float ambiance);
std::vector<std::uint8_t> probe_block(float ambiance,float clip,std::uint8_t flags);
std::vector<std::uint8_t> sculpt_block(const session::Uuid& texture,std::uint8_t type);
std::vector<std::uint8_t> animated_mesh_block(bool on);
// Light colour is stored linear and shown as sRGB.
float srgb_from_linear(float);
float linear_from_srgb(float);
std::string hex_color(const std::array<float,3>& srgb);
std::optional<std::array<float,3>> parse_hex_color(const std::string&);

}
