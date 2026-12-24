#pragma once

#include "renderer.h"
#include "asset_streamer.h"
#include "scene_streaming.h"
#include "material_assets.h"
#include "surface_material.h"
#include "legacy_assets.h"
#include "world_worker.h"
#include "manipulator.h"
#include "area_search.h"
#include <algorithm>
#include <chrono>
#include <list>
#include <iosfwd>
#include <map>
#include <set>
#include <unordered_map>
#include <string_view>
#include <tuple>

namespace prism::avatar {struct AvatarRenderFrame;}
namespace prism::world {

// Main-thread bridge. GPU admission and retirement are retried on later frames;
// changing a transform never rebuilds or uploads a mesh.
class WorldScene {
public:
    struct TextureCounts {
        std::size_t total=0, pending=0, ready=0, failed=0, queued=0, downloading=0, uploading=0, deferred_objects=0, deferred_projectors=0, visible_pending=0, evicted=0;
        std::size_t representations=0, representation_pending=0, representation_ready=0, representation_failed=0;
        std::uint64_t evictions=0, step_downs=0;
        std::uint64_t ready_us=0,max_ready_us=0;
        bool limit=false;
    };
    struct MaterialCounts { std::size_t total=0, ready=0, pending=0, failed=0, deferred_objects=0, faces=0, unresolved_faces=0,
        glow_faces=0, unsupported_texgen_faces=0, lights=0, projectors=0; bool limit=false; };
    struct SculptCounts { std::size_t ready=0, pending=0, failed=0, deferred=0; };
    struct LegacyCounts { std::size_t total=0,ready=0,pending=0,failed=0,deferred_objects=0,faces=0,unresolved_faces=0; bool limit=false; };
    struct LightCounts { std::size_t total=0, projectors=0, deferred=0; std::uint64_t overflow=0; };
    // How many textures, PBR materials and legacy materials a scene keeps a record of: a bound on a scene gone
    // wrong, not a budget. A record is a few hundred bytes. The image behind it is the texture budget's to bound
    // (press_textures: stepped down to its floor) and the objects that ask for it are the simulator's.
    // These were shares of the world RAM pool (its limit / 4096, and / 2048 for materials), and that pool follows
    // free commit. With the page file unable to grow it came to 42 MB, 10,400 textures, in a scene that held
    // 14,300: every texture that arrived from then on was refused a record, and its faces drew untextured for
    // good with nothing queued anywhere to show for it. Avatars arrive last, so it was theirs (2026-12-13).
    static constexpr std::size_t record_ceiling=std::size_t(1)<<18;
    explicit WorldScene(std::size_t texture_limit = 0) : texture_limit_(texture_limit ? texture_limit : record_ceiling) {}
    void adaptive_streaming(bool enabled) {
        if (adaptive_!=enabled) {adaptive_=enabled; next_visibility_={}; visibility_scanning_=false;}
    }
    void object_detail(float value) {object_detail_=value;}
    // Objects joining and leaving the scene are taken together, at most once in each interval. A
    // frame that has any pays for the changed list once (the renderer's copy of the scene, list
    // positions in the object table), however many there are. Zero takes each as it comes. Avatars,
    // HUDs, terrain, what this agent just made and anything within `near_metres` of the camera
    // are never held, nor is anything while more than `membership_backlog` changes wait.
    void membership_cadence(std::chrono::milliseconds interval,float near_metres=24) {membership_interval_=interval;membership_near_=near_metres;}
    // Arrivals and departures held back by the last update.
    unsigned membership_held() const {return membership_held_;}
    double texture_visibility_ms() const {return texture_visibility_ms_;}
    double apply_ms() const {return apply_ms_;}
    unsigned texture_visibility_objects() const {return texture_visibility_objects_;}
    unsigned texture_visibility_textures() const {return texture_visibility_textures_;}
    unsigned texture_visibility_lights() const {return texture_visibility_lights_;}
    void update(WorldWorker& worker, Renderer& renderer, Camera& camera, const streaming::AssetClient& assets = {});
    // Hands the renderer the meshes and textures the scene no longer uses, and evicts textures under
    // pressure if the last update could not. update() does both itself; beside a draw the renderer
    // refuses removals (a frame in flight may read them), and this is then called between draws.
    void retire(Renderer& renderer);
    // Content updates reuse scenery material/texture ownership. Pose-only updates
    // do not revisit asset discovery or rebuild face records.
    bool install_avatar(const SceneChange&,Renderer&,const streaming::AssetClient& = {});
    bool pose_avatar(std::uint64_t epoch,SceneId id,std::uint64_t lifetime,std::string_view geometry_key,const Pose&,std::shared_ptr<const SkinPose>);
    void publish_avatars(const avatar::AvatarRenderFrame&,Renderer&,const streaming::AssetClient& = {});
    // Publishes only what needs neither the renderer nor asset requests: poses and skins of
    // components already installed. Returns false if anything was left for publish_avatars
    // (new, changed or departed components, abandoned uploads); call it with the same frame.
    // Safe on another thread while the renderer draws from a SceneSnapshot, provided nothing
    // else uses this scene meanwhile.
    bool publish_avatar_poses(const avatar::AvatarRenderFrame&);
    std::optional<session::Touch> hud_touch(SceneId,std::optional<unsigned> face,const avatar::hud::View&,float x,float y) const;
    std::optional<std::pair<SceneId,session::Touch>> pick_hud_touch(const avatar::hud::View&,float x,float y) const;
    std::optional<session::AttachmentItem> attachment_detach_item(SceneId,const session::Uuid& self) const;
    // The selection of the attachment `self` wears from an inventory item, for editing it from the inventory.
    // None for one that is not drawn, or is on the HUD.
    SelectionKey worn_selection(const session::Uuid& item,const session::Uuid& self) const;
    // The selection of the attachment whose root is `scene` on `avatar` (any avatar), for outlining it. None when it is not drawn.
    SelectionKey attachment_selection(const session::Uuid& avatar,std::uint64_t scene) const;
    std::optional<session::Touch> world_touch(SceneId,std::uint64_t render_identity,const session::TouchSurface&) const;
    std::optional<DirectX::XMFLOAT3> camera_anchor(CameraAnchor) const;
    // Where each floating text stands this frame (replacing `out`): above its prim as drawn, world
    // prims by their own id and worn prims by the attachment drawing them. Text on a prim that is
    // not drawn now, or from another epoch, is left out.
    void place_hover_texts(const HoverTexts&,std::vector<HoverTextPlacement>& out) const;
    // Eases world prims that were moved by an update (a script's llSetPos, llSetLinkPrimitiveParams) toward
    // their new pose, as the reference viewer does; then moves world prims between updates to where they are
    // predicted to be (world::predict): llTargetOmega
    // turns at `spin_seconds`, dead-reckoned travel at `linear_seconds`, both on the world worker's input
    // clock (the avatar system's pose and root-motion targets). Every prim of a linkset whose root is in
    // `linksets` (the avatar frame's, AvatarFrame::linksets) is placed from that root's entry, whatever changes
    // for it are still on their way, so a vehicle and whoever rides it move as one. Call each frame after
    // update(); parts being edited are left to apply_edit.
    void predict_motion(double spin_seconds,double linear_seconds,std::shared_ptr<const LinksetMotions> linksets={});
    // Bends every flexible prim, world and worn, to where its simulation has it now (flexible.h), from the pose
    // its instance stands at. Call each frame after the avatars are published and predict_motion, before the
    // frame's snapshot. HUD prims stay straight. Those worn by an avatar drawn as an impostor (`impostors`,
    // the renderer's list) keep the bend they have: the avatar is a picture until its pose is published
    // again, and a new skin every frame had the renderer work out most impostors' bounds again each frame
    // (53 of 62 against 14, 2026-11-14).
    void step_flexible(std::span<const SceneId> impostors={},bool paused=false);
    std::size_t flexible_prims() const {return flexing_.size();}
    // What stands in the water's surface near `eye` (renderer space) this frame and where it stood a frame ago
    // (replacing `out`), for the wakes it raises (water_wake.hlsl): avatars, and world prims that are moving
    // (predicted, or eased to where a script put them). A thing seen for the first time counts as having stood
    // where it stands, so the list holds only what moved, entered the water or left it; the nearest
    // water_wake_limit at most. Call each frame after the avatars are published and predict_motion.
    void water_wakes(const DirectX::XMFLOAT3& eye,std::vector<WaterWake>& out);
    // Where each particle source stands this frame (replacing `out`), as floating text is placed (particle_scene.cpp).
    // Sources on HUDs are left out, as the reference viewer leaves them by default; targets that are avatars
    // are found among `avatars`' nameplates. A source whose prim is not drawn stands where the worker last saw
    // the prim, or, worn, where its avatar puts it (`avatars`' emitters).
    // `counts`, when given, says what became of the sources (for the readout).
    void place_particle_sources(const ParticleSources&,const avatar::AvatarRenderFrame* avatars,std::vector<ParticleSourcePlacement>& out,
                                ParticlePlacementCounts* counts=nullptr) const;
    struct CommerceSelection {
        session::CommerceTarget target;
        SelectionKey selection;
        bool operator==(const CommerceSelection&) const = default;
    };
    std::optional<CommerceSelection> object_commerce(SceneId,std::uint64_t render_identity=0) const;
    // Area Search: the linkset roots in the world within `radius` metres of `center` (scene coordinates), in no order.
    std::vector<area_search::Object> area_objects(const DirectX::XMFLOAT3& center,float radius) const;
    // The object (not worn, not a HUD) one of whose prims has this id, when it is in the scene.
    std::optional<SelectionKey> object_selection(const session::Uuid&) const;
    // The world linksets (not worn, not HUDs) with a prim of these local ids in this region, each once: what ForceObjectSelect names.
    std::vector<SelectionKey> local_selections(std::uint64_t region,std::span<const std::uint32_t> locals) const;
    // The ids of the prims of the world linkset a prim belongs to (a seat's, for the scripted camera).
    std::vector<session::Uuid> linkset_prims(SceneId prim) const;
    // Whether a prim with this id, worn or in the world, is in the scene. Walks the scene, unless index_prims was called.
    bool has_prim(const session::Uuid&) const;
    // From now until the scene is cleared a prim is found by its id without a walk. linkset_root, prim_place and prim_frame
    // see to it themselves; they are RLV's, so who has it off never pays for the index.
    void index_prims() const;
    // The root's id of the world linkset (not worn, not a HUD) this prim is part of; null when it is not in the scene.
    session::Uuid linkset_root(const session::Uuid&) const;
    // A prim by its id, worn and on HUDs too, as RLV asks about it (rlv_world.h): its linkset's root, who wears it (null in
    // the world), and its place in Second Life's axes (scene coordinates, z up; a skinned one's is its wearer's).
    struct PrimPlace {session::Uuid root{},wearer{};bool hud=false;Vec3 position{};session::CommerceObject part;};
    std::optional<PrimPlace> prim_place(const session::Uuid&) const;
    session::CommerceObject prim_object(SceneId) const; // what a drawn prim is on the grid; empty for none
    // Where a ray (renderer axes, unit length) first meets the box around a prim, in Second Life's axes.
    std::optional<Vec3> prim_hit(SceneId,const DirectX::XMFLOAT3& origin,const DirectX::XMFLOAT3& direction) const;
    // A linkset in the world as the camera frames it: a sphere around all its prims (scene coordinates), and its root
    // as the anchor the camera follows.
    struct ObjectFrame {DirectX::XMFLOAT3 center{};float radius=0;CameraAnchor anchor{};DirectX::XMFLOAT3 origin{};};
    std::optional<ObjectFrame> object_frame(const SelectionKey&) const;
    // One prim in the world by its id, in the same way: its middle, the length of its size as the radius, itself as anchor.
    std::optional<ObjectFrame> prim_frame(const session::Uuid&) const;
    // Build mode (world_edit.cpp). Placements are in Second Life world coordinates.
    // The linkset roots land impact is asked for: the selected objects' in `region`, each once, worn ones left out; none
    // when one is in another region. `signature` changes with any of their prims (added, removed, resized, reshaped, flags).
    struct CostRoots {std::vector<session::Uuid> roots;std::uint64_t signature=0;};
    CostRoots cost_roots(std::span<const SelectionKey> keys,std::uint64_t region) const;
    struct EditTarget {
        SelectionKey key;
        session::CommerceObject root;
        std::uint32_t flags=0;      // the simulator's UpdateFlags for the root
        Vec3 region_origin{};       // world position of the root's region corner
        build::Placement placement; // the root prim
        build::Target target;       // what the handles act on: the linkset's box, centred, in the root's frame
        unsigned parts=0;
        bool attachment=false;
        bool self_attachment=false;  // worn by this agent: it can be edited, placed relative to its attachment point
        bool rigged=false;           // worn, and its root is rigged: it has no place of its own to move
        bool hud=false;              // on the HUD: placements are in HUD space (see avatar::hud::View)
        SceneId part=0;              // the one prim edited (Edit linked parts), or 0 for the whole linkset
        bool child=false;            // that prim is not the linkset's root
        // The frame placements are sent in: none for a linkset in the world (region coordinates), the root's placement
        // for a child prim, the attachment point for a worn root.
        std::optional<build::Placement> parent;
        std::uint8_t click_action=0; // the root's
        // Every prim of the linkset with its own flags (physics, phantom and temporary are set prim by prim) and faces.
        // `faces` are the faces picked with Select face (empty: every face); `face_count` how many faces it draws, its
        // size (Second Life axes), its PBR materials by face and its placement in the world (the Texture tab's).
        struct Member {session::CommerceObject object;std::uint32_t flags=0;std::optional<TextureEntry> appearance;SceneId scene=0;std::vector<std::uint32_t> faces;
                       build::Vec3 scale{1,1,1};unsigned face_count=0;std::vector<PbrFace> pbr;build::Placement placement;};
        std::vector<Member> members;
        // The root's shape and what is attached to it.
        Shape shape;
        std::uint8_t material=0;
        session::Uuid asset_id{};
        std::optional<FlexibleParams> flexible;
        std::optional<Light> light;
        std::optional<Projector> projector;
        std::optional<ReflectionProbe> probe;
    };
    // `part` narrows it to one prim of the linkset; `faces` (prim, face) narrows its members to the picked faces.
    std::optional<EditTarget> edit_target(const SelectionKey&,SceneId part=0,std::span<const std::pair<SceneId,std::uint32_t>> faces={}) const;
    // A legacy (normal and specular) material by the id a face carries, once it has arrived; none while it is still
    // coming (`pending` then says so) or when it failed.
    std::shared_ptr<const legacy::Material> legacy_material(const session::Uuid&,bool* pending=nullptr) const;
    // Planar alignment: a prim face's normal and binormal (of its default mapping) at its first vertex, in the prim's
    // unit space (Second Life axes); none for meshes, sculpts and flexible prims, or a face it does not have.
    std::optional<std::array<build::Vec3,2>> face_frame(SceneId,std::uint32_t face) const;
    // The selection a prim belongs to (world or worn, not HUD), for a pick that names the prim.
    std::optional<SelectionKey> selection_of(SceneId) const;
    // The texture picker. The texture on one face as picked (none for avatars, attachments and HUDs), and the
    // textures on faces of world objects within `radius` of `center` (scene coordinates), the selected linkset's
    // marked. Which of these the agent may use is the picker's rule, not the scene's.
    std::optional<session::Uuid> face_texture(SceneId,std::uint64_t render_identity,std::int32_t face) const;
    struct FaceTexture {session::Uuid texture{};bool selected=false;};
    std::vector<FaceTexture> nearby_textures(const SelectionKey& selected,const DirectX::XMFLOAT3& center,float radius,std::size_t limit=8192) const;
    // Images from this computer's files, shown for faces whose texture is the file's id instead of anything fetched.
    // A new revision replaces the picture wherever it is shown; a file no longer listed keeps its last picture.
    struct LocalImage {session::Uuid id{};std::shared_ptr<const texture::Image> image;std::uint64_t revision=0;};
    void set_local_textures(std::span<const LocalImage>);
    // A local image (set_local_textures) shown here alone on the faces chosen: those listed, else every face of the prim
    // `part`, else of the whole selected linkset. A zero image or no selection ends it. Safe to call every frame.
    void set_face_preview(const session::Uuid& image,const SelectionKey&,SceneId part,std::span<const std::pair<SceneId,std::uint32_t>> faces);
    // One avatar's unbaked previews (layer_composites.h): for each bake slot, a local image (set_local_textures)
    // drawn instead of the server's bake wherever that avatar uses the bake, system body and bakes-on-mesh alike;
    // a zero id shows the bake. A slot switches only once what replaces it is resident (or ten seconds passed),
    // so neither showing nor dropping a preview blanks the avatar.
    void set_bake_previews(const session::Uuid& avatar,const std::array<session::Uuid,11>& images);
    // Shows a drag on the linkset locally. Simulator updates for its parts are held off until the
    // drag is cancelled, or after hold_edit until the root arrives where it was sent (or a timeout).
    // `others` (selection, prim or 0 for all of it) are moved by the same drag.
    void begin_edit(const SelectionKey&,const build::Target& start,SceneId part=0,std::span<const std::pair<SelectionKey,SceneId>> others={});
    void preview_edit(const build::Transform&);
    void hold_edit(const build::Placement& root);
    void cancel_edit();
    // While an edit is shown: each prim it moves, with its selection and its size as the drag began.
    struct EditStart {SceneId id=0;SelectionKey key;build::Vec3 scale{1,1,1};};
    std::vector<EditStart> edit_starts() const;
    // A linkset's prims in link order as far as this viewer knows it: the root, then its children in the order they
    // arrived (the reference viewer's order, which the simulator's own need not match).
    std::vector<SceneId> link_order(const SelectionKey&) const;
    bool editing() const {return edit_.has_value();}
    // Build mode's vertex snap. The corners of a world prim's geometry, in world coordinates (Second Life axes): its prim
    // shape's vertices, or for a mesh, sculpt or flexible prim (whose geometry is not kept here) its box's eight corners.
    void prim_vertices(SceneId,std::vector<build::Vec3>& out) const;
    // World prims (no avatars, attachments or HUD) whose bounds pass within `slack` metres per metre of distance of a ray,
    // nearest first, at most `limit`, leaving out `skip` (sorted).
    std::vector<SceneId> prims_along(const build::Vec3& origin,const build::Vec3& direction,float slack,std::span<const SceneId> skip,std::size_t limit) const;
    // Linksets made by this agent that arrived to be shown selected, since the last call.
    std::vector<SelectionKey> take_created() {return std::exchange(created_,{});}
    // The simulator's reference for a world part as picked (render id and lifetime), or none for
    // terrain, avatars and their attachments.
    std::optional<session::CommerceObject> world_part(SceneId,std::uint64_t lifetime) const;
    // Re-places the parts; call each frame after update() and publish_avatars().
    void apply_edit();
    bool active() const { return active_; }
    std::size_t object_count() const { return objects_.size(); }
    std::size_t terrain_count() const { return terrain_.size(); }
    std::size_t resource_count() const { return resources_.size(); }
    std::uint64_t resource_bytes() const { return resource_bytes_; }
    std::size_t ready_mesh_instances(const Renderer& renderer) const;
    bool failed() const { return failed_; }
    bool needs_frame() const { return !pending_.empty() || !held_removals_.empty() || !retiring_.empty() || !retiring_textures_.empty() || !texture_work_.empty() ||
        !texture_downloads_.empty() || !texture_uploads_.empty() ||
        !material_work_.empty() || !legacy_work_.empty() || !sculpt_waiting_objects_.empty() || !texture_waiting_objects_.empty() ||
        !material_waiting_objects_.empty() || !legacy_waiting_objects_.empty() || !projector_waiting_.empty() || std::any_of(land_.begin(),land_.end(),[](const auto& item){return item.second.pending;}) || visibility_scanning_; }
    TextureCounts texture_counts(const Renderer& renderer) const;
    void write_texture_issues(std::ostream&,const Renderer&) const;
    MaterialCounts material_counts(bool include_faces=true) const;
    SculptCounts sculpt_counts(const Renderer& renderer,bool include_instances=true) const;
    LegacyCounts legacy_counts(bool include_faces=true) const;
    LightCounts light_counts() const;
    // Every face in the scene (not only those in view) counted by how its alpha is drawn and
    // why, keyed "avatar.<reason>" or "world.<reason>"; and, keyed "instances.<owner>.<rigged|rigid>"
    // with an optional ".nothing_drawn", every instance and those whose faces are all hidden
    // or invisible. For capture manifests.
    std::map<std::string,std::uint64_t> alpha_report() const;
    // Visible textures by the resolution wanted, requested and held, for performance captures.
    std::map<std::string,std::uint64_t> texture_report(const Renderer&) const;
    std::vector<Instance> instances() const;
    // Valid until the next world mutation or call; snapshots use instances().
    std::span<const Instance* const> instance_refs();
    std::vector<SceneLight> lights() const;
    std::vector<SceneProbe> probes() const;
    std::uint64_t epoch() const {return epoch_;}
    std::optional<float> water_height() const {return water_height_;}
    std::uint64_t static_scene_revision() const {return static_scene_revision_;}
private:
    bool publish_avatar_frame(const avatar::AvatarRenderFrame&,Renderer*,const streaming::AssetClient*);
    std::optional<float> water_height_;
    std::map<session::Uuid,LocalImage> local_images_;
    struct Edit {
        SelectionKey key;
        build::Target start;
        build::Transform transform;
        // `drawn`: a worn part where its avatar's frame puts it, which the edit shown in its place hides.
        struct Part {std::uint64_t lifetime=0;build::Placement start;std::optional<build::Placement> simulator,drawn;SelectionKey key;};
        std::map<SceneId,Part> parts;
        std::optional<build::Placement> expected;
        std::chrono::steady_clock::time_point held{};
        SceneId anchor=0;    // the prim whose arrival ends the hold: the edited prim, or the root
        bool arrived=false;  // a worn prim was drawn where it was sent (the avatar's frame places worn prims)
    };
    // A worn prim the avatar's frame has just placed: an edit in progress keeps it where the edit puts it.
    void follow_edit(SceneId,std::uint64_t lifetime,const Pose& drawn);
    std::optional<Edit> edit_;
    // prim_vertices: each prim shape's distinct vertices at unit size, by its geometry key.
    mutable std::unordered_map<std::string,std::vector<build::Vec3>> vertex_cache_;
    std::vector<SelectionKey> created_;
    // Places a part, with the light and reflection probe it carries.
    void place_part(SceneId,Instance&,const build::Placement&);
    void end_edit(bool taken=false);
    struct AvatarContent {
        std::shared_ptr<const SceneChange> content;std::uint64_t seen=0;
        Instance* instance=nullptr;std::uint64_t topology=0,identity=0;
    };
    std::unordered_map<SceneId,AvatarContent> avatar_content_;
    // Worn prims are drawn as avatar components that name the object they show: for each such object,
    // the components that show it (floating text and particle sources are placed by one of them).
    // Kept as avatar components are applied and removed. An index built from every component took
    // about a millisecond with twenty avatars in view, and with a crowd it was rebuilt on most frames
    // the camera moved, because some avatar's content had changed.
    std::unordered_map<SceneId,std::vector<SceneId>> worn_components_;
    void worn_note(SceneId component,SceneId object);
    void worn_forget(SceneId component,SceneId object);
    // The component that stands for a worn object: one that is not rigged if there is one (a flexible prim's
    // skin is its own, not a skeleton's).
    const Instance* worn_instance(SceneId object) const;
    struct AvatarPublication {
        // changes: how often one of its components was replaced or removed in the scene (avatar_changed);
        // topology: `changes` when it was last published. While they agree the places its components were
        // found at still hold. This was the scene's one count of every object replaced or removed, so a
        // world prim changing its level of detail had every avatar's components looked up again: 20,000 in a
        // crowd, 4 to 5 ms on a fifth of the frames of a camera flying through it (2026-11-23).
        std::uint64_t revision=0,seen=0,topology=0,changes=1;
        bool retained=false;
        std::vector<SceneId> members;
        WaterOutline wake;std::uint64_t wake_frame=0; // water_wakes: where it stood in the surface, and when
    };
    std::unordered_map<SceneId,AvatarPublication> avatar_groups_;
    void avatar_changed(SceneId component) {
        if(!avatar_scene_id(component))return;
        if(const auto group=avatar_groups_.find(component&0xffffffff00000000ull);group!=avatar_groups_.end())++group->second.changes;
    }
    std::uint64_t avatar_publication_=0;
    std::uint64_t object_topology_=1;
    std::map<SceneId,SceneProbe> probes_;
    std::set<std::string> avatar_pending_resources_;
    struct Resource {
        std::uint64_t handle = 0; std::size_t references = 0, sections = 0;
        std::uint64_t bytes = 0; bool skinned=false;
        std::optional<std::list<std::string>::iterator> cached;
        std::uint64_t avatar_seen=0;
    };
    enum class TextureRole : std::uint8_t { color, data, sculpt };
    struct TextureKey {
        session::Uuid id{}; TextureRole role=TextureRole::color;
        session::Uuid avatar{};
        std::optional<avatar::BakeSlot> bake;
        bool operator==(const TextureKey&) const = default;
        auto operator<=>(const TextureKey& other) const {
            return std::tie(id,avatar,bake,role)<=>std::tie(other.id,other.avatar,other.bake,other.role);
        }
    };
    static TextureRole texture_role(std::size_t slot);
    struct Entry {
        std::uint64_t lifetime = 0; std::string key; Instance instance; bool streamed_mesh = false, sculpt = false;
        std::uint64_t region = 0; // handle of the region the object is in
        session::Uuid touch_object{};
        session::CommerceTarget commerce;
        std::uint32_t edit_flags=0,own_flags=0;
        Vec3 region_origin{};
        // A linkset root's shape and attachments, as the simulator last described them.
        Shape shape;
        std::uint8_t material=0;
        session::Uuid asset_id{};
        std::optional<FlexibleParams> flexible;
        std::optional<ReflectionProbe> probe;
        std::optional<TextureEntry> appearance; std::vector<session::Uuid> face_textures, surface_textures;
        std::vector<TextureKey> textures;
        struct TextureUse {TextureKey key; float repeat=0; bool surface=false;};
        std::vector<TextureUse> texture_uses;
        std::shared_ptr<const std::vector<streaming::SceneStreaming::Use>> streaming_uses;
        std::vector<PbrFace> pbr_faces; std::vector<session::Uuid> materials;
        std::vector<session::Uuid> legacy_materials, face_legacy_materials;
        std::vector<material::FaceOverride> overrides;
        std::vector<material::Surface> surfaces;
        std::optional<Light> light; std::optional<Projector> projector;
        std::optional<MotionPrediction> motion;
        std::optional<TextureAnimation> texture_animation; float animation_began=0;
        // World prims: the sent pose, relative to `parent` (world for a root), and in the world.
        SceneId parent=0; Pose local_target,world_target; bool placed=false;
        std::optional<Pose> attachment_offset; // a worn root's, from its attachment point
        session::Uuid avatar_id{};
        std::shared_ptr<const avatar::Appearance> avatar_appearance;
        std::uint32_t skin_layers=0; // faces painted over the head's skin (SceneChange::skin_layers)
        bool hair_part=false; // worn on the head: alpha textured faces are hair (SceneChange::hair_part)
        WaterOutline wake;std::uint64_t wake_frame=0; // water_wakes: where it stood in the surface, and when
    };
    std::optional<TextureKey> texture_key(const Entry&,const session::Uuid&,TextureRole) const;
    session::Uuid bake_preview_avatar_{};
    // Shown now, and asked for; `held` keeps the texture a slot is switching to loading until it is bound.
    std::array<session::Uuid,11> bake_previews_{},bake_previews_wanted_{};
    std::array<std::optional<TextureKey>,11> bake_preview_held_{};
    std::array<std::chrono::steady_clock::time_point,11> bake_preview_since_{};
    void advance_bake_previews(const streaming::AssetClient&);
    struct FacePreview {session::Uuid image{};SelectionKey selection;SceneId part=0;std::vector<std::pair<SceneId,std::uint32_t>> faces;bool operator==(const FacePreview&) const=default;};
    FacePreview face_preview_,face_preview_wanted_;
    bool face_previewed(const Entry&,SceneId,std::uint32_t face) const;
    void advance_face_preview(const streaming::AssetClient&);
    // Puts the entry's texture animation on the faces it names; true when any face changed.
    static bool animate_faces(Entry&);
    // World prims with a motion prediction (some may since have gone; predict_motion drops them).
    std::set<SceneId> moving_;
    // The moving linkset roots last given to predict_motion, and each linkset root's child prims in the scene (Entry::parent).
    std::shared_ptr<const LinksetMotions> linksets_;
    std::unordered_map<SceneId,std::vector<SceneId>> linkset_members_;
    bool linkset_moving(SceneId id,SceneId parent) const {return linksets_ && linksets_->find(parent ? parent : id);}
    void forget_member(SceneId id,SceneId parent);
    // World prims easing to a new sent pose, as LLDrawable::updateXform damps a moved object: `shown` is
    // relative to the parent (world for a root), `world` is where the prim is drawn.
    struct Damping {std::uint64_t lifetime=0;Pose shown,world;};
    std::unordered_map<SceneId,Damping> damping_;
    std::chrono::steady_clock::time_point damping_clock_{};
    DirectX::XMFLOAT3 damping_eye_{};
    void damp_motion();
    void show_pose(SceneId,Entry&,const Pose&);
    // Flexible prims, world and worn, and their simulations (step_flexible).
    struct Flexing {std::uint64_t lifetime=0;FlexiblePrim prim;std::size_t faces=0;FlexibleBody body;std::shared_ptr<const SkinPose> bent;};
    std::vector<SceneId> flexible_impostors_;
    std::uint64_t wake_frame_=0;
    std::vector<std::pair<float,WaterWake>> wake_found_; // water_wakes: by squared distance from the eye
    std::unordered_map<SceneId,Flexing> flexing_;
    std::chrono::steady_clock::time_point flexible_clock_{};
    using TextureQueue=std::list<TextureKey>;
    // One record for each texture the scene shows, with two numbers that say where it stands: `held`, the largest
    // side of the image on the GPU, and `wanted`, what the scan asks of it by its size on screen. What it should
    // hold now is `wanted` less the levels pressure takes off (texture_goal). Below that, it asks for a larger
    // image, the first image before anything else; a level or more above it under pressure, it is stepped down in
    // place. It is never dropped while something in view uses it. The old viewer's texture: a current and a
    // desired discard level, and one bias.
    // Until 2026-12-19 a record kept which request it held, which size it had asked for, which was resident and
    // which was uploading, each with its own flags (refining, preview, stepped, evicted, residency_full and a
    // first-paint request beside the real one), and the scan made requests of its own beside the scene's.
    struct TextureResource {
        std::uint64_t serial=0;
        std::set<SceneId> dependents, sculpt_dependents, projector_dependents;
        // What is shown, and the copy on its way to replace it: an image uploading, or a step down (`stepping`).
        std::uint64_t handle=no_texture, pending_handle=no_texture;
        // Largest side of each, and of the encoded images they were decoded from (0 when not known): held whole,
        // there is nothing larger to ask for. Whether each is a download's own preview, shown before the rest.
        unsigned held=0,pending=0,source=0,pending_source=0;
        bool held_preview=false,pending_preview=false,stepping=false;
        // The sampling its images are prepared for (a sculpt map's are exact).
        unsigned variant=0;
        // From the scan: the size wanted of it, how much it matters, whether it is in view and when it last was
        // (in scans). `self`: used by the player's own avatar or HUD, which pressure takes nothing from.
        unsigned wanted=2048;
        int priority=0;
        bool visible=true, self=false;
        std::uint64_t last_visible=0;
        // The one request out, for `asked` pixels (0: none), and what it reserves of the texture budget until its
        // image is uploaded or it is let go (forget_request). `status` is the last request's.
        texture::Assets::Handle request;
        unsigned asked=0;
        std::uint64_t reserved=0;
        streaming::Status status;
        std::chrono::steady_clock::time_point retry{};
        std::chrono::steady_clock::time_point requested_at{};
        // No more than `limit` is asked for until `limit_until`: the next size up had no memory or no room.
        unsigned limit=0;
        std::chrono::steady_clock::time_point limit_until{};
        TextureQueue::iterator work;
        // Queued for service_texture, or parked until a streamer completion hint (download) or copy fence (upload).
        bool queued=false, downloading=false, uploading=false;
        bool opaque=true;
        // The resident image has alpha that can be drawn as a cutout (texture::Image::alpha_mask).
        bool mask=false;
        // Not opaque, and what it shows runs across it rather than down it (texture::strands_across): hair's strands.
        bool strands_across=false;
        // Wants a larger image and there is no room for one: it presses (press_textures) and does not ask.
        bool starved=false;
        // Given up whole, out of view, at the last resort (press_textures); back in view or with room to spare.
        bool evicted=false;
        // What is held is out of date (a local file saved again): uploaded again at the same size.
        bool stale=false;
        // The player's own, kept resident with nothing using it until `linger_until` (linger_texture).
        bool lingering=false;
        std::chrono::steady_clock::time_point linger_until{};
    };
    // The player's own textures and meshes outlive the objects that use them for a minute: a region crossing
    // replaces every attachment and a teleport the whole scene, and the same ones are back moments later.
    // Let go, each came back as if new: requested, decoded or taken from the cache, and uploaded again.
    static constexpr std::chrono::seconds self_linger{60};
    std::set<TextureKey> lingering_textures_;
    std::chrono::steady_clock::time_point linger_sweep_{};
    void linger_texture(const TextureKey&,TextureResource&,std::chrono::steady_clock::time_point until);
    void sweep_lingering(std::chrono::steady_clock::time_point now);
    // A mesh the player's avatar shows that the same avatar would ask for by the same key again.
    static bool lingering_mesh(const Entry& entry) {return entry.instance.avatar_self && entry.key.starts_with("avatar-mesh:");}
    using MaterialQueue=std::list<session::Uuid>;
    struct MaterialResource {
        std::set<SceneId> dependents;
        material::Asset asset;
        material::Assets::Handle request;
        std::shared_ptr<streaming::SceneStreaming::Dependency> dependencies;
        std::chrono::steady_clock::time_point retry{};
        MaterialQueue::iterator work;
        bool queued=false;
    };
    struct SculptWait {
        std::uint64_t epoch=0, lifetime=0;
        session::Uuid asset{}; std::uint8_t type=0;
        bool attached=false, submitted=false, failed=false;
    };
    struct LightEntry {
        std::uint64_t lifetime=0; Pose pose; Vec3 scale{1,1,1};
        Light light; std::optional<Projector> projector;
        bool projector_attached=false;
    };
    struct LegacyResource {
        std::set<SceneId> dependents; legacy::Asset asset; legacy::Assets::Handle request;
        std::uint64_t region=0; // the region the request names: that of the object that asked
        std::shared_ptr<streaming::SceneStreaming::Dependency> dependencies;
        std::chrono::steady_clock::time_point retry{};
        MaterialQueue::iterator work; bool queued=false;
    };
    bool apply(const SceneChange& change, Renderer& renderer, Camera& camera, const streaming::AssetClient& assets);
    void release(const std::string& key,bool retain_lod=false);
    void uncache(Resource&);
    void trim_mesh_cache(Renderer&,bool all=false);
    void release_textures(const Entry& entry, std::span<const TextureKey> keep = {});
    void release_materials(const Entry& entry, std::span<const session::Uuid> keep = {});
    void release_legacy(const Entry& entry,std::span<const session::Uuid> keep = {});
    void clear(Camera& camera);
    void schedule_texture(const TextureKey& key);
    void park_texture(const TextureKey& key,bool upload);
    void poll_texture_completions(const streaming::AssetClient& assets,Renderer& renderer);
    bool attach_texture(const TextureKey& key, SceneId object_id);
    bool attach_sculpt(SceneId object_id);
    void drop_sculpt(SceneId object_id,bool erase=true);
    bool attach_projector(SceneId object_id);
    void drop_projector(SceneId object_id);
    bool sculpt_work(const TextureResource& resource) const;
    void discard_texture_if_unused(const TextureKey& key,bool linger=true);
    void bind_texture_to(SceneId object_id, const TextureKey& key, const TextureResource& texture);
    void bind_texture(const TextureKey& key, const TextureResource& texture);
    void update_texture_visibility(Renderer& renderer, const Camera& camera, std::chrono::steady_clock::time_point now);
    void forget_request(TextureResource& resource);
    int texture_priority(const TextureResource& resource) const;
    unsigned texture_goal(const TextureResource& resource,std::chrono::steady_clock::time_point now) const;
    unsigned texture_aim(const TextureResource& resource,std::chrono::steady_clock::time_point now) const;
    bool wake_texture(TextureResource& resource,std::chrono::steady_clock::time_point now,bool room,bool spare);
    void service_texture(const TextureKey& key,TextureResource& resource,WorldWorker& worker,Renderer& renderer,
                         const streaming::AssetClient& assets,std::chrono::steady_clock::time_point now);
    void press_textures(Renderer& renderer, std::chrono::steady_clock::time_point now);
    bool attach_material(const session::Uuid& id,SceneId object_id);
    void schedule_material(const session::Uuid& id);
    bool attach_legacy(const session::Uuid& id,SceneId object_id);
    void schedule_legacy(const session::Uuid& id);
    void refresh_textures(SceneId object_id,const streaming::AssetClient& assets);
    void refresh_surfaces(SceneId object_id);
    void bind_surfaces(SceneId object_id);
    void set_terrain(std::uint64_t,const session::TerrainSettings&);
    void update_terrain(Renderer&,const streaming::AssetClient&);
    void bind_terrain(std::uint64_t);
    struct TerrainTexture {
        texture::Assets::Handle request;
        std::uint64_t handle=no_texture;
        bool ready=false, failed=false, residency_full=false;
    };
    struct TerrainAsset { material::Assets::Handle request; material::Asset material; };
    struct TerrainRegion {
        std::array<session::Uuid,4> ids{};
        std::map<session::Uuid,TerrainAsset> assets;
        std::map<TextureKey,TerrainTexture> textures;
        std::shared_ptr<const material::BoundSurface> surface;
        std::shared_ptr<const material::BoundTerrain> material;
        material::TerrainOverrides overrides;
        std::optional<float> water_height;
        bool pbr=false, pending=false;
    };
    std::map<std::uint64_t,TerrainRegion> land_;
    std::uint64_t primary_region_=0;
    std::map<SceneId,Entry> objects_, terrain_;
    // The prims in objects_ by id (Entry::commerce.part): made when index_prims first asks, kept with objects_ from then on.
    mutable std::optional<std::set<std::pair<session::Uuid,SceneId>>> prim_ids_;
    void name_prim(SceneId,const session::Uuid& was,const session::Uuid& now);
    std::map<SceneId,std::uint64_t> terrain_regions_;
    std::vector<const Instance*> instance_refs_;
    std::uint64_t instance_refs_topology_=0;
    std::unordered_map<std::string,Resource> resources_;
    std::list<std::string> mesh_cache_;
    std::uint64_t mesh_cache_bytes_=0;
    std::deque<std::uint64_t> retiring_;
    std::map<TextureKey,TextureResource> textures_;
    TextureQueue texture_work_;
    // Pending downloads are not polled every frame: a completion hint (or a slow
    // fallback sweep) moves them back to texture_work_. Uploads poll their fence.
    std::set<TextureKey> texture_downloads_,texture_uploads_;
    std::optional<TextureKey> texture_download_cursor_;
    std::shared_ptr<streaming::MeshWatch> texture_watch_;
    streaming::AssetClient texture_watch_client_;
    std::set<SceneId> texture_waiting_objects_;
    std::map<SceneId,SculptWait> sculpt_waits_;
    std::set<SceneId> sculpt_waiting_objects_;
    std::map<SceneId,LightEntry> lights_;
    std::set<SceneId> projector_waiting_;
    std::deque<std::uint64_t> retiring_textures_;
    std::map<session::Uuid,MaterialResource> materials_;
    MaterialQueue material_work_;
    std::set<SceneId> material_waiting_objects_;
    std::map<session::Uuid,LegacyResource> legacy_materials_;
    MaterialQueue legacy_work_;
    std::set<SceneId> legacy_waiting_objects_;
    using PendingKey=std::pair<bool,SceneId>;
    using PendingChanges=std::map<PendingKey,SceneChange>;
    PendingChanges pending_;
    std::unordered_map<std::string,std::size_t> pending_keys_;
    PendingKey pending_cursor_{};
    void queue_change(SceneChange);
    void erase_pending(PendingChanges::iterator);
    std::uint64_t resource_bytes_ = 0;
    std::uint64_t epoch_ = 0;
    std::uint64_t static_scene_revision_=0;
    memory::Account metadata_memory_{memory::Pool::world};
    std::size_t texture_limit_ = record_ceiling;
    SceneId texture_retry_cursor_ = 0;
    SceneId sculpt_retry_cursor_ = 0;
    SceneId projector_retry_cursor_ = 0;
    SceneId material_retry_cursor_ = 0;
    SceneId legacy_retry_cursor_ = 0;
    std::chrono::steady_clock::time_point next_visibility_{};
    bool visibility_scanning_=false;
    // The scan's input while it is put together over several frames (update_texture_visibility), and the last
    // object taken into it.
    streaming::SceneStreaming::Input visibility_input_;
    std::optional<SceneId> visibility_cursor_;
    bool visibility_building_=false;
    // Its textures while they are being listed, before the objects; and a scan's result while it is taken in,
    // also over several frames, with its demands by texture serial.
    bool visibility_listing_=false;
    std::optional<TextureKey> visibility_list_cursor_,visibility_adopt_cursor_;
    std::optional<streaming::SceneStreaming::Output> visibility_result_;
    std::unordered_map<std::uint64_t,streaming::SceneStreaming::Demand*> visibility_demands_;
    double texture_visibility_ms_=0;
    double apply_ms_=0; // the last update's taking of changes, with diagnostics on
    unsigned texture_visibility_objects_=0;
    unsigned texture_visibility_textures_=0,texture_visibility_lights_=0;
    std::uint64_t visibility_clock_ = 0, texture_evictions_ = 0, texture_step_downs_ = 0;
    std::vector<SceneId> visibility_occluded_; // Renderer::occluded_objects as the scan being listed began
    // How short of room textures are, in levels taken off what the scan wants (press_textures, texture_goal): 0 to
    // max_texture_pressure. When it was last worked out, last rose, and how long it then holds before it may fall;
    // whether it has fallen since it last rose (a rise after that doubles the hold).
    float texture_pressure_=0;
    std::chrono::steady_clock::time_point texture_pressure_at_{},texture_pressure_rose_{};
    std::chrono::seconds texture_pressure_hold_{10};
    bool texture_pressure_fell_=false;
    // When a texture in view, and when one of the player's own, last wanted a larger image with no room for it.
    std::chrono::steady_clock::time_point texture_starved_{},texture_self_starved_{};
    // What the requests now out will need of the texture budget when they arrive (TextureResource::reserved).
    std::uint64_t texture_inflight_=0;
    // press_textures: the last texture it looked at for a level to give up, and when its last resort next looks
    // for something out of view to give up whole.
    std::optional<TextureKey> texture_step_cursor_;
    std::chrono::steady_clock::time_point next_texture_trim_{};
    std::uint64_t texture_ready_us_=0,max_texture_ready_us_=0;
    std::uint64_t light_overflow_=0;
    Camera offline_camera_;
    bool active_ = false, failed_ = false;
    bool adaptive_=false;
    float object_detail_=1;
    static constexpr std::size_t membership_backlog=256;
    std::chrono::milliseconds membership_interval_{0};
    float membership_near_=24;
    std::chrono::steady_clock::time_point membership_opened_{};
    std::vector<SceneChange> held_removals_;
    unsigned membership_held_=0;
    bool membership_draining_=false; // the last batch ran out of time; the next update goes on with it
    streaming::AssetClient streaming_assets_;
    std::uint64_t texture_serial_=0;
    std::uint64_t asset_context_revision_=0;
    streaming::SceneStreaming streaming_;
};

}
