#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "finite.h"
#include <windows.h>
#include "io_counters.h"
#endif
#include "avatar_frame.h"
#include "asset_priority.h"
#include "avatar_outfit_depth.h"
#include "avatar_pose.h"
#include "avatar_hud.h"
#include "avatar_placement.h"
#include "avatar_schedule.h"
#include "sculpt_geometry.h"
#include "shoe_height.h"
#include <meshoptimizer.h>
#include <limits>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <set>
#include <stdexcept>
#include <thread>
#include <future>

namespace prism::avatar {
namespace {
using namespace DirectX;
using Clock=std::chrono::steady_clock;
double elapsed(Clock::time_point started) {return std::chrono::duration<double,std::milli>(Clock::now()-started).count();}
void require(bool value,const char* why) {if(!value) throw std::runtime_error(why);}
// Worn prims past which an avatar is not drawn at all, only its name: someone else's at 1024, as the reference viewer
// stops drawing avatars past a complexity score. The player's own is always drawn, up to what the grid lets an avatar
// wear (38 attachments of 256 prims each, HUDs among them: only their wearer is sent those). Until 2026-12-17 the
// player's was held to 1024 too, and a heavy avatar lost its body when it put a HUD on.
constexpr std::size_t component_limit=1024,own_component_limit=38*256;
constexpr std::size_t worn_limit(bool player) {return player ? own_component_limit : component_limit;}
std::optional<BakeSlot> body_slot(std::string_view type) {
    if(type=="headMesh" || type=="eyelashMesh") return BakeSlot::head;
    if(type=="upperBodyMesh") return BakeSlot::upper;
    if(type=="lowerBodyMesh") return BakeSlot::lower;
    if(type=="eyeBallLeftMesh" || type=="eyeBallRightMesh") return BakeSlot::eyes;
    if(type=="skirtMesh") return BakeSlot::skirt;
    if(type=="hairMesh") return BakeSlot::hair;
    return {};
}
bool same_geometry(const world::Object& a,const world::Object& b) {
    return a.lifetime==b.lifetime && a.description.local_id==b.description.local_id &&
        a.description.shape==b.description.shape && a.description.pcode==b.description.pcode &&
        a.description.asset_id==b.description.asset_id && a.description.asset_order==b.description.asset_order &&
        // A flexible prim's mesh is built at its size.
        (!world::flexible_shape(a.description.shape) || a.description.scale==b.description.scale);
}
bool same_attachments(const AvatarInput& a,const AvatarInput& b) {
    return a.lifetime==b.lifetime && ((a.attachments_revision && b.attachments_revision) ?
        a.attachments_revision==b.attachments_revision : a.attachments==b.attachments);
}
bool same_outfit(const AvatarInput& a,const AvatarInput& b) {
    if(a.appearance->textures!=b.appearance->textures || a.attachments.size()!=b.attachments.size()) return false;
    if(same_attachments(a,b))return true;
    for(unsigned i=0;i<a.attachments.size();++i) {
        if(a.attachments[i]==b.attachments[i]) continue;
        const auto& x=*a.attachments[i];const auto& y=*b.attachments[i];
        if(!same_geometry(x,y) || x.description.parent_id!=y.description.parent_id || x.parent_lifetime!=y.parent_lifetime ||
           x.state!=y.state || x.description.appearance!=y.description.appearance ||
           x.description.attachment_item!=y.description.attachment_item ||
           x.description.handles_touch!=y.description.handles_touch) return false;
    }
    return true;
}
bool same_material(const world::SceneChange& a,const world::SceneChange& b) {
    if(a.attachment_item!=b.attachment_item || a.touch_object!=b.touch_object)return false;
    return a.selection==b.selection && a.selection_object==b.selection_object && a.key==b.key && a.hud==b.hud && a.avatar_self==b.avatar_self && a.hud_local_id==b.hud_local_id && a.hud_object==b.hud_object && a.scale==b.scale && a.appearance==b.appearance && a.pbr_faces==b.pbr_faces &&
        a.overrides==b.overrides && a.avatar_appearance==b.avatar_appearance && a.light==b.light && a.projector==b.projector && a.skin_open==b.skin_open &&
        a.flexible_prim==b.flexible_prim && a.shadow_only==b.shadow_only && a.shadow_proxied==b.shadow_proxied && a.avatar_head==b.avatar_head &&
        // Build mode finds a worn root's attachment point from where it is drawn less this offset, so a move
        // (which changes nothing else) must replace it, and so must a change of rights.
        a.attachment_offset==b.attachment_offset && a.edit_flags==b.edit_flags && a.own_flags==b.own_flags;
}
bool same_render_content(const AvatarInput& a,const AvatarInput& b) {
    if(a.lifetime!=b.lifetime || a.appearance!=b.appearance || !a.pose || !a.root || !b.root ||
       a.root->description.parent_id!=b.root->description.parent_id || a.root->parent_lifetime!=b.root->parent_lifetime || !same_outfit(a,b)) return false;
    if(same_attachments(a,b))return true;
    for(unsigned i=0;i<a.attachments.size();++i) {
        const auto& x=*a.attachments[i];const auto& y=*b.attachments[i];
        if(x.description.scale!=y.description.scale || x.description.pbr_faces!=y.description.pbr_faces || x.overrides!=y.overrides ||
           x.description.light!=y.description.light || x.description.projector!=y.description.projector) return false;
    }
    return true;
}
XMMATRIX matrix(const world::Pose& pose) {
    return XMMatrixRotationQuaternion(XMVectorSet(pose.rotation[0],pose.rotation[1],pose.rotation[2],pose.rotation[3]))*
        XMMatrixTranslation(pose.position[0],pose.position[1],pose.position[2]);
}
world::Pose pose(FXMMATRIX transform) {
    XMVECTOR scale,rotation,position;require(XMMatrixDecompose(&scale,&rotation,&position,transform),"Invalid attachment transform");
    XMFLOAT3 p;XMFLOAT4 q;XMStoreFloat3(&p,position);XMStoreFloat4(&q,XMQuaternionNormalize(rotation));
    return {{p.x,p.y,p.z},{q.x,q.y,q.z,q.w}};
}
// A rigged mesh's copy for its shadow (ShadowSettings::avatar_lod): each face simplified on its own, as positions
// alone say (welded across seams, within 1% of the face's size, towards a quarter of its triangles), keeping only
// the vertices still used, with their own weights, so the part's pose skins it as it skins the part. The meshes'
// own lower levels will not do: in a club most worn rigged meshes' were placeholders, under a tenth of the
// triangles or with faces left empty (2026-11-29). Null when it would save under a fifth, and for a mesh under
// 8,000 triangles: each copy is another skinned instance for the avatar thread to publish and the draw to prepare
// on every pose, and at Christmas Expo 1,400 copies of every rigged mesh cost 1.4 ms of a CPU-bound frame for
// 0.15 ms of GPU. A few heavy meshes (bodies, hair, dense clothing) hold most of an avatar's triangles.
constexpr std::size_t shadow_copy_minimum_triangles=8000;
std::shared_ptr<const SkinGeometry> make_shadow_geometry(const SkinGeometry& source) {
    const auto& mesh=*source.mesh;const auto& weights=*source.influences;
    if(mesh.morphs || weights.size()!=mesh.vertices.size() || mesh.indices.size()<3*shadow_copy_minimum_triangles)return nullptr;
    auto out=std::make_shared<MeshData>();out->name=mesh.name;out->sections.resize(mesh.sections.size());
    auto influences=std::make_shared<std::vector<mesh::Influence>>();
    out->vertices.reserve(mesh.vertices.size()/2);influences->reserve(mesh.vertices.size()/2);out->indices.reserve(mesh.indices.size()/3);
    std::vector<unsigned> local,welded,simplified,remap;
    for(std::size_t s=0;s<mesh.sections.size();++s) {
        const auto& section=mesh.sections[s];auto& placed=out->sections[s];
        placed.first_vertex=std::uint32_t(out->vertices.size());placed.first_index=std::uint32_t(out->indices.size());
        if(!section.index_count || !section.vertex_count)continue;
        local.resize(section.index_count);
        bool inside=true;
        for(unsigned i=0;i<section.index_count;++i) {
            local[i]=mesh.indices[section.first_index+i]-section.first_vertex;inside&=local[i]<section.vertex_count;
        }
        if(!inside) {
            std::fprintf(stderr,"shadow copy: face %zu of '%s' indexes outside its vertices (%u from %u, %zu vertices)\n",s,mesh.name.c_str(),
                         section.vertex_count,section.first_vertex,mesh.vertices.size());
            return nullptr;
        }
        const float* positions=&mesh.vertices[section.first_vertex].position.x;
        welded.resize(local.size());
        meshopt_generateShadowIndexBuffer(welded.data(),local.data(),local.size(),positions,section.vertex_count,sizeof(float)*3,sizeof(prism::Vertex));
        simplified.resize(local.size());
        std::size_t count=0;
        // The simplifier takes whole triangles only.
        const std::size_t target=std::max<std::size_t>(3,local.size()/4/3*3);
        if(local.size()%3==0)count=meshopt_simplify(simplified.data(),welded.data(),welded.size(),positions,section.vertex_count,sizeof(prism::Vertex),target,.01f,0,nullptr);
        // A face simplified away keeps its own triangles: a shadow must not lose a face.
        if(!count) {simplified=local;count=local.size();}
        remap.assign(section.vertex_count,UINT_MAX);
        for(std::size_t i=0;i<count;++i) {
            const auto v=simplified[i];
            if(remap[v]==UINT_MAX) {
                remap[v]=unsigned(out->vertices.size()-placed.first_vertex);
                out->vertices.push_back(mesh.vertices[section.first_vertex+v]);influences->push_back(weights[section.first_vertex+v]);
            }
            out->indices.push_back(placed.first_vertex+remap[v]);
        }
        placed.vertex_count=std::uint32_t(out->vertices.size()-placed.first_vertex);placed.index_count=std::uint32_t(count);
    }
    if(out->indices.size()*5>mesh.indices.size()*4 || out->indices.empty())return nullptr;
    auto result=std::make_shared<SkinGeometry>();result->mesh=std::move(out);result->influences=std::move(influences);result->unit=source.unit;
    return result;
}
struct PreparedMesh {
    mesh::Asset asset;
    std::string key;
    // The shadow's copy (make_shadow_geometry), made on the shadow queue once the mesh is prepared; readable once
    // `shadow_done`, null when there is none.
    std::shared_ptr<const SkinGeometry> shadow;
    std::atomic<bool> shadow_started{false},shadow_done{false};
    void prepare_shadow() {
        try {if(geometry)shadow=make_shadow_geometry(*geometry);} catch(...) {shadow.reset();}
        shadow_done.store(true,std::memory_order_release);
    }
    std::mutex mutex;
    bool initialized=false;
    std::exception_ptr failure;
    std::shared_ptr<const ResolvedSkin> binding;
    std::shared_ptr<const SkinGeometry> geometry;
    // Rigged mostly (by weight) to mHead and the bones under it: a mesh head, rigged hair, a hat. Mouselook hides it
    // wherever it is worn; rigged clothing worn on a head point stays.
    bool head=false;
    // A quarter of its weight or more on mHead and below: hair, long hair that falls to the back and chest too. Its
    // alpha textured faces are shaded as hair (SceneChange::hair_part). A body's head is a smaller share.
    bool hair=false;
    void prepare(const AvatarDefinition& definition) {
        std::lock_guard lock(mutex);
        if(!initialized) {
            initialized=true;
            try {
                require(bool(asset.mesh),"Missing attachment geometry");
                require(bool(asset.skin)==bool(asset.influences),"Incomplete attachment skin");
                if(asset.skin) {
                    binding=std::make_shared<ResolvedSkin>(resolve_skin(definition.skeleton,definition.attachments,*asset.skin));
                    auto prepared=std::make_shared<SkinGeometry>(prepare_skin_geometry(asset.mesh,asset.influences,unsigned(binding->joints.size()),binding.get()));
                    if(const float scale=skin_palette_scale(binding->bind);scale>0)prepared->unit=scale;
                    geometry=std::move(prepared);
                    const auto& skeleton=definition.skeleton;const auto top=skeleton.find("mHead");
                    std::vector<unsigned char> under(binding->joints.size());
                    for(std::size_t slot=0;slot<under.size() && top!=no_joint;++slot)
                        for(auto joint=binding->joints[slot];joint<skeleton.joints.size();joint=skeleton.joints[joint].parent)
                            if(joint==top) {under[slot]=1;break;}
                    double total=0,on_head=0;
                    for(const auto& influence:*asset.influences)for(unsigned k=0;k<4;++k) {
                        const float weight=influence.weights[k];if(!(weight>0))continue;
                        total+=weight;if(influence.joints[k]<under.size() && under[influence.joints[k]])on_head+=weight;
                    }
                    head=total>0 && on_head>.5*total;
                    hair=total>0 && on_head>=.25*total;
                }
            } catch(...) {failure=std::current_exception();}
        }
        done.store(true,std::memory_order_release);
        if(failure) std::rethrow_exception(failure);
    }
    // Set once prepare has run, whether or not it failed: asked without waiting for one in progress.
    std::atomic<bool> done{false};
};
// How long a rig must have stood before its outfit is measured (Actor::evaluate). A part that is in both rigs
// keeps its values meanwhile; a new one waits this much longer for its first.
constexpr double outfit_settle_ms=500;
// Openness of an avatar's skin against its whole outfit (SkinSettings::outfit), and the layers
// painted over its head's skin, measured in its rest pose on the coordinator's outfit thread, so
// that neither animation nor pose evaluation waits for it (avatar_outfit_depth.h).
struct OutfitJob {
    std::shared_ptr<const PoseRig> rig;
    std::shared_ptr<const AvatarInput> input;
    std::vector<OutfitMesh> meshes;
    // Parallel to meshes: the part each is, and for a rigid one the attachment it hangs from and
    // the attachment point that is worn on.
    std::vector<SceneId> parts;
    std::vector<std::shared_ptr<const world::Object>> objects;
    std::vector<unsigned> points;
    OutfitDepth results;
    bool openness=false; // measures openness; otherwise finds layers (outfit_depth)
    std::string error;
    double ms=0;
    std::atomic<bool> cancelled=false,done=false;
    // A cancelled job stops where it is: in a crowd, rigs change as meshes arrive, and measuring
    // one that is already stale holds up every avatar queued behind it.
    std::stop_source halt;
    void cancel() {cancelled=true;halt.request_stop();}
    void run(std::stop_token);
};
struct OutfitQueue {
    std::mutex mutex;
    std::condition_variable_any wake;
    std::deque<std::shared_ptr<OutfitJob>> jobs;
    void post(std::shared_ptr<OutfitJob> job,bool first) {
        {std::lock_guard lock(mutex);if(first)jobs.push_front(std::move(job));else jobs.push_back(std::move(job));}
        wake.notify_one();
    }
};
struct Actor;
struct MeshRequest {
    streaming::Handle<mesh::Asset> handle;
    streaming::Status status;
    std::shared_ptr<PreparedMesh> ready;
    // Arrived and being prepared for skinning on another thread (State::async_prepare); `ready` once that is done.
    std::shared_ptr<PreparedMesh> preparing;
    std::future<void> prepared;
    unsigned requested_lod=3;
    std::chrono::steady_clock::time_point ask_again{}; // a request that was lost or turned away is not made again before this
    std::chrono::steady_clock::time_point last_demand{};
    // Kept with no users until then: prepared meshes outlive a teleport's new epoch (see the epoch change).
    std::chrono::steady_clock::time_point keep_until{};
    std::map<Actor*,int> users;
    bool priority_dirty=true;
    int priority=0;
    bool shadow_seen=false; // `ready`'s shadow copy was made and its users told
};
struct MeshKey {session::Uuid id{};unsigned lod=3;auto operator<=>(const MeshKey&) const=default;};
struct ClipRequest {
    streaming::Handle<animation::Asset> handle;
    streaming::Status status;
    std::shared_ptr<const ResolvedClip> ready;
};
struct MaskPixels {unsigned width=0,height=0;std::vector<std::uint8_t> pixels;};
struct BakeRequest {
    session::Uuid image{};
    streaming::Handle<texture::Asset> handle;
    streaming::Status status;
    std::shared_ptr<const texture::Image> incoming;
    std::shared_ptr<const MaskPixels> mask;
    bool consumed=false;
};
struct AttachmentInput {
    std::shared_ptr<const world::Object> object;
    std::shared_ptr<PreparedMesh> mesh;
    std::shared_ptr<const texture::Image> sculpt;
    unsigned rank=0;
    bool hud=false;
    const MeshRequest* request=nullptr; // The actor retains demand until its inputs change.
    // The rigged mesh's simplified copy for its shadow (PreparedMesh::shadow), once it is made.
    std::shared_ptr<const SkinGeometry> shadow;
    // Part of an Animesh linkset worn by this avatar: its rigged meshes belong to
    // the linkset's control avatar, not to this skeleton.
    bool animesh=false;
};
struct Part {
    SceneId id=0;
    unsigned system=UINT_MAX,geometry=UINT_MAX;
    std::shared_ptr<const world::Object> object;
    std::shared_ptr<const world::Object> material_object;
    std::shared_ptr<PreparedMesh> mesh;
    std::shared_ptr<const texture::Image> sculpt;
    std::shared_ptr<const SkinGeometry> skin;
    std::shared_ptr<const MeshData> rigid;
    std::shared_ptr<const world::SceneChange> content;
    std::string key;
    // Skin openness against the outfit, and the mesh it was measured for: a part whose mesh has
    // since changed publishes none.
    std::shared_ptr<const SkinOpenness> open;
    const MeshData* open_mesh=nullptr;
    // Faces painted over the head's skin (OutfitDepth::layers), and how many faces the mesh they
    // were found on had: another level of detail of it keeps them until it is measured itself.
    std::uint32_t layers=0;
    std::size_t layers_faces=0;
    float rigid_radius=0;
    bool hud=false;
    // A flexible prim (world/flexible.h): `rigid` is its straight mesh in metres, skinned to its rings by these
    // influences, drawn at unit scale in the straight pose `flex_rest` until the scene bends it. `flex_size` is the
    // prim's size the mesh was built at.
    std::shared_ptr<const std::vector<mesh::Influence>> flex_influences;
    std::shared_ptr<const SkinPose> flex_rest;
    world::Vec3 flex_size{};
    // A rigged mesh's shadow from its simplified copy (PreparedMesh::shadow, ShadowSettings::avatar_lod): its own
    // component, drawn only into shadow maps with this part's pose, while this part casts none. `shadow_draw` is its
    // place in Actor::draws, after the parts'.
    std::shared_ptr<const SkinGeometry> shadow_skin;
    std::shared_ptr<const world::SceneChange> shadow_content;
    std::shared_ptr<const world::Object> shadow_material;
    SceneId shadow_id=0;
    unsigned shadow_draw=UINT_MAX;
};
struct SculptRequest {
    streaming::Handle<texture::Asset> handle;
    streaming::Status status;
    std::shared_ptr<const texture::Image> ready;
};
struct AsyncPose {
    enum Status {pending,running,ready} status=pending; // Coordinator/foreground ownership only.
    std::uint64_t serial=0;
    std::shared_ptr<const AvatarInput> input;
    std::shared_ptr<const PoseRig> rig;
    std::vector<MotionInstance> motions;
    double target=0;
    world::Pose physical;
    PoseEnvironment environment;
    PoseScratch scratch;
    EvaluatedPose output;
    std::string error;
    PoseJob before;
    static void run(void* value,std::stop_token stop) {
        auto& task=*static_cast<AsyncPose*>(value);
        try {
            if(task.before.run)task.before.run(task.before.state,stop);
            evaluate_pose(task.rig,task.motions,task.target,task.scratch,task.output,stop,task.input->root->description.local_id,task.environment);
        } catch(const std::exception& e) {task.error=e.what();task.output.complete=false;}
    }
};
struct Actor {
    std::vector<std::shared_ptr<const world::Object>> hud_sources;
    std::vector<bool> hud_parts;
    // Parallel to hud_parts: the attachment belongs to an Animesh linkset.
    std::vector<bool> animesh_parts;
    std::shared_ptr<const world::Object> hud_root;
    const AvatarContent* content=nullptr;
    std::uint64_t serial=0,epoch=0,lifetime=0;
    unsigned next_part=0,shape_version=0,slot=0;
    std::shared_ptr<const AvatarInput> input;
    std::shared_ptr<const AvatarInput> prepared_input;
    std::vector<AttachmentInput> attachments;
    std::shared_ptr<const AvatarInput> gathered_input;
    std::vector<std::pair<MeshRequest*,bool>> mesh_requests;
    unsigned gathered_detail=0;
    int gathered_priority=0;
    bool gathered_hud=false,assets_dirty=true,inputs_complete=false,assets_checked=false;
    AvatarFrameStats asset_stats;
    std::vector<AttachmentInput> prepared_assets;
    std::array<BakeRequest,11> bakes;
    std::array<bool,11> mask_needed{};
    std::map<session::Uuid,SculptRequest> sculpts;
    MotionTimeline timeline,preview_timeline;
    std::optional<session::Uuid> preview_animation;
    std::uint64_t preview_revision=0;
    std::vector<MotionInstance> motions;
    std::shared_ptr<const Animations> last_animation;
    double target=0,root_target=0,born=0;
    // Frozen (AvatarFrameCoordinator::set_frozen): `target` is the frame's time less `pause`, every second spent frozen,
    // so it stands still while frozen and the animations carry on from there afterwards. Motion commands are stamped on
    // that clock (`stamped`, the last; never earlier than one before). `world_target` is the frame's own time, held
    // while frozen, for attachments that spin.
    double pause=0,stamped=0,world_target=0;
    std::optional<double> frozen_at;
    double pose_target=-1;
    world::Pose pose_physical;
    std::shared_ptr<const AvatarInput> pose_input;
    bool impostor=false;
    // Its rigged parts cast from their shadow copies (ShadowSettings::avatar_lod, and not an impostor), and whether
    // its draws were last made so.
    bool shadow_copies=false,copies_drawn=false;
    bool refresh_pose=true;
    bool async_enabled=false;
    bool cpu_palettes=true;
    PhysicsControl physics;
    std::uint64_t pose_serial=0;
    std::shared_ptr<AsyncPose> async_pose;
    // Outfit depth: where jobs go while skin is shaded (null while off), whether openness is
    // measured too (SkinSettings::outfit), the job in flight, the rigs the parts' layers and
    // openness were last found for, and whether the results have just changed.
    OutfitQueue* outfit=nullptr;
    bool outfit_openness=false;
    std::shared_ptr<OutfitJob> outfit_job;
    std::shared_ptr<const PoseRig> layers_rig,outfit_rig;
    bool outfit_changed=false;
    // When the rig was last replaced: it is measured once it has stood for outfit_settle_ms.
    Clock::time_point rig_since{};
    // nameplate_offset is the standing head above the root, so the nameplate does not follow the animated head.
    std::optional<XMFLOAT3> head_offset,nameplate_offset,look_target;
    // The middle of the skull and down from it, in the frame of the root, as last evaluated (AvatarDraw::head).
    XMFLOAT3 head_middle{},head_down{0,0,-1};
    std::optional<XMFLOAT3> eye_target; // photo mode's Eye contact (set_eye_contact)
    std::optional<SelfHead> self_head; // the player's avatar only
    float pelvis_to_foot=0;            // of the skeleton last posed
    // Pose studio (set_pose_hold), the player's avatar only: the joints it is held in, and its skeleton as last evaluated.
    std::shared_ptr<const PoseHold> pose_hold;
    bool publish_skeleton=false;
    std::shared_ptr<const SelfSkeleton> self_skeleton;
    AvatarShape shape;
    std::vector<std::uint8_t> parameters;
    bool shaped=false,complete=false;
    bool self_hud=false,prepared_self_hud=false;
    // The player's avatar or Animesh the player wears: self streaming tier and full detail.
    bool player=false;
    bool own=false; // the same, but not of a picture's copy (Instance::avatar_own)
    // A hidden copy of the player's avatar for a picture (AvatarInput::preview): where its picture's joint
    // stands in the region and which way the avatar faces, from its last evaluation.
    bool preview=false;
    std::optional<XMFLOAT3> preview_point;
    XMFLOAT4 preview_rotation{0,0,0,1};
    std::optional<float> hover_height;
    float hud_aspect=1;
    // Animesh: shape defaults for a control avatar, its pose when attached (from the
    // wearer's previous frame), and, for a wearer, its worn linkset roots' poses.
    std::vector<std::uint8_t> control_parameters;
    std::optional<world::Pose> control_pose;
    std::map<std::uint32_t,world::Pose> animesh_roots;
    bool quality_initialized=false,visible=true,adaptive=false;
    unsigned mesh_detail=3;
    MeshLodDemand mesh_demand;
    float bound_radius=1.25f;
    std::vector<unsigned> system_parts,prepared_system_parts;
    std::vector<Part> parts;
    // Worn prims that became no part because they have nothing to draw (HUDs left out), by local id, and
    // those of them with a particle system where their attachment points put them (WornEmitter).
    std::vector<std::uint32_t> undrawn;
    std::vector<WornEmitter> emitters;
    std::shared_ptr<const PoseRig> rig;
    PoseScratch scratch;
    std::array<EvaluatedPose,2> evaluated;
    std::vector<AvatarDraw> draws;
    std::vector<AvatarDraw> publication;
    std::shared_ptr<const AvatarInput> draw_input;
    world::Pose draw_root;
    std::uint64_t draw_revision=0;
    std::size_t draw_vertices=0,draw_triangles=0,draw_sections=0;
    AvatarFrameStats stats;
    AvatarFrameStats preparation;
    double estimated_ms=.05;
    std::string error;

    void release_inputs() {
        for(const auto& [request,hud]:mesh_requests) {request->users.erase(this);request->priority_dirty=true;}
        mesh_requests.clear();attachments.clear();gathered_input.reset();
    }
    ~Actor() {release_inputs();if(outfit_job)outfit_job->cancel();}

    SceneId allocate() {
        require(next_part!=UINT32_MAX,"Avatar component identity exhausted");
        return (serial<<32)|++next_part;
    }
    static void run(void* state,std::stop_token stop) {static_cast<Actor*>(state)->evaluate(stop);}
    void evaluate(std::stop_token stop);
    void update_content(Part&,const AvatarInput&,std::shared_ptr<const world::Object>);
    void update_shadow_content(Part&,const AvatarInput&,const std::shared_ptr<const world::Object>&);
    void request_outfit_depth(const AvatarInput&,bool openness);
};
std::shared_ptr<const world::Object> find_attachment(const AvatarInput& input,unsigned id) {
    const auto found=std::lower_bound(input.attachments.begin(),input.attachments.end(),id,
        [](const auto& object,unsigned value){return object->description.local_id<value;});
    return found!=input.attachments.end() && (*found)->description.local_id==id ? *found : nullptr;
}
std::shared_ptr<const world::Object> current_attachment(const AvatarInput& before,const AvatarInput& after,const world::Object& object) {
    auto current=find_attachment(after,object.description.local_id);
    if(!current || !same_geometry(object,*current)) return {};
    const auto* old=&object;const auto* next=current.get();
    for(unsigned depth=0;depth<64;++depth) {
        if(old->lifetime!=next->lifetime || old->description.parent_id!=next->description.parent_id ||
           old->parent_lifetime!=next->parent_lifetime || attachment_selector(old->state)!=attachment_selector(next->state)) return {};
        if(next->description.parent_id==after.root->description.local_id)
            return old->description.parent_id==before.root->description.local_id && next->parent_lifetime==after.lifetime ? current : nullptr;
        const auto old_parent=find_attachment(before,old->description.parent_id),new_parent=find_attachment(after,next->description.parent_id);
        if(!old_parent || !new_parent || old_parent->lifetime!=old->parent_lifetime || new_parent->lifetime!=next->parent_lifetime) return {};
        old=old_parent.get();next=new_parent.get();
    }
    return {};
}
// State/parent changes are motion inputs. Geometry and bindings are independent of them.
const world::Object* attachment_root(const AvatarInput& input,const world::Object& object) {
    const auto* item=&object;
    for(unsigned depth=0;depth<64;++depth) {
        if(item->description.parent_id==input.root->description.local_id)
            return item->parent_lifetime==input.lifetime ? item : nullptr;
        const auto found=std::lower_bound(input.attachments.begin(),input.attachments.end(),item->description.parent_id,
            [](const auto& p,unsigned id){return p->description.local_id<id;});
        if(found==input.attachments.end() || (*found)->description.local_id!=item->description.parent_id || (*found)->lifetime!=item->parent_lifetime) return nullptr;
        item=found->get();
    }
    return nullptr;
}
std::optional<unsigned> attachment_point(const AvatarDefinition& definition,const world::Object& root) {
    const auto selector=attachment_selector(root.state);
    for(unsigned i=0;i<definition.attachments.size();++i) if(definition.attachments[i].id==selector) return i;
    return {};
}
bool hud_attachment(const AvatarDefinition& definition,const AvatarInput& input,const world::Object& object) {
    const auto* root=attachment_root(input,object);const auto point=root ? attachment_point(definition,*root) : std::nullopt;
    return point && definition.attachments[*point].hud;
}
// `time`: when to pose, for llTargetOmega turns (world::spun); negative leaves every prim at its sent rotation.
world::Pose rigid_pose(const AvatarInput& input,const world::Object& object,FXMMATRIX attachment,FXMMATRIX root,double time) {
    const auto local=[time](const world::Object& item){return time<0 ? item.local : world::spun(item,time);};
    auto result=matrix(local(object));const auto* item=&object;
    for(unsigned depth=0;depth<64;++depth) {
        if(item->description.parent_id==input.root->description.local_id) return pose(result*attachment*root);
        const auto found=std::lower_bound(input.attachments.begin(),input.attachments.end(),item->description.parent_id,
            [](const auto& p,unsigned id){return p->description.local_id<id;});
        require(found!=input.attachments.end() && (*found)->description.local_id==item->description.parent_id && (*found)->lifetime==item->parent_lifetime,
                "Attachment parent changed during evaluation");
        item=found->get();result*=matrix(local(*item));
    }
    throw std::runtime_error("Attachment hierarchy limit");
}
void OutfitJob::run(std::stop_token stop) {
    const auto started=Clock::now();
    std::stop_callback forward(stop,[this]{halt.request_stop();});
    try {
        const auto stopping=halt.get_token();
        PoseScratch scratch;EvaluatedPose rest;PoseEnvironment environment;environment.cpu_palettes=true;
        require(evaluate_pose(rig,{},0,scratch,rest,stopping,0,environment) && rest.complete,"Rest pose for outfit depth failed");
        // Rigid meshes hang from attachment points; placed as the scene places them, relative to the root.
        // Layers are only looked for on rigged meshes.
        if(openness)for(std::size_t i=0;i<meshes.size();++i)if(meshes[i].geometry==UINT_MAX) {
            require(points[i]<rest.attachments.size(),"Missing rest attachment point");
            const auto at=rigid_pose(*input,*objects[i],XMLoadFloat4x4(&rest.attachments[points[i]]),XMMatrixIdentity(),-1);
            const auto& p=at.position;const auto& q=at.rotation;const auto& s=objects[i]->description.scale;
            XMStoreFloat4x4(&meshes[i].placement,XMMatrixScaling(s[0],s[2],s[1])*XMMatrixRotationQuaternion(XMVectorSet(q[0],q[2],-q[1],q[3]))*
                XMMatrixTranslation(p[0],p[2],-p[1]));
        }
        results=outfit_depth(rest,meshes,openness,stopping);
    } catch(const std::exception& e) {error=e.what();results={};}
    ms=elapsed(started);done.store(true,std::memory_order_release);
}
void Actor::request_outfit_depth(const AvatarInput& current,bool openness) {
    const auto& definition=*content->definition;
    auto job=std::make_shared<OutfitJob>();job->rig=rig;job->input=input;job->openness=openness;
    const auto* textures=current.appearance->textures ? &*current.appearance->textures : nullptr;
    bool skin=false;
    for(const auto& part:parts) {
        if(part.hud)continue;
        OutfitMesh item;std::shared_ptr<const world::Object> object;unsigned point=0;
        if(part.skin) {item.mesh=part.skin->mesh;item.influences=part.skin->influences;item.geometry=part.geometry;}
        // A flexible prim bends away from where the rest pose would put it; it is left out.
        else if(part.rigid && part.object && !part.flex_influences) {
            const auto* root=attachment_root(current,*part.object);const auto index=root ? attachment_point(definition,*root) : std::nullopt;
            if(!index)continue;
            item.mesh=part.rigid;object=part.object;point=*index;
        } else continue;
        // Skin as the scene decides it (world_scene.cpp): a rigged face showing a bake painted on the body.
        const auto faces=std::max<std::size_t>(1,item.mesh->sections.size());
        item.hidden.resize(faces);item.skin_faces.resize(faces);
        for(std::size_t face=0;face<faces;++face) {
            session::Uuid image{};std::uint8_t alpha=255;
            if(part.system!=UINT_MAX)image=special_textures[unsigned(*body_slot(definition.meshes[part.system].type))];
            else if(part.object && part.object->description.appearance) {
                const auto& entry=part.object->description.appearance->face(face);image=entry.texture;alpha=entry.color[3];
            }
            if(const auto slot=bake_slot(image);slot && skin_bake(*slot) && part.skin) {
                item.skin=true;item.skin_faces[face]=*slot==BakeSlot::head ? 2 : 1;
            }
            item.hidden[face]=alpha==0 || resolve_image(image,textures).kind==ImageKind::invisible;
        }
        skin=skin || item.skin;
        job->meshes.push_back(std::move(item));job->parts.push_back(part.id);job->objects.push_back(std::move(object));job->points.push_back(point);
    }
    if(outfit_job)outfit_job->cancel();
    outfit_job.reset();
    // Nothing to measure: no skin, so nothing for openness to reach and no layers to lie on it.
    if(!skin) {layers_rig=outfit_rig=rig;return;}
    // Layers take a few milliseconds and go ahead of the queue; openness waits its turn, the player's excepted.
    outfit_job=job;outfit->post(std::move(job),player || !openness);
}
void Actor::update_content(Part& part,const AvatarInput& current,std::shared_ptr<const world::Object> object) {
    // A picture's hidden copy is nothing to pick, touch or edit, and stands in for no worn prim.
    const auto* root=object && !preview ? attachment_root(current,*object) : nullptr;
    // HUDs are selected too (build mode edits them in HUD space); world clicks and outlines leave them out.
    const SelectionKey selection=root ? SelectionKey{root->id,root->lifetime,epoch} : SelectionKey{};
    const auto attachment_item=root ? root->description.attachment_item.value_or(session::Uuid{}) : session::Uuid{};
    const auto touch_object=root && (object->description.handles_touch || root->description.handles_touch) ?
        object->description.global_id : session::Uuid{};
    const auto open=part.skin && part.open_mesh==part.skin->mesh.get() ? part.open : nullptr;
    const auto layers=part.skin && part.skin->mesh && part.layers_faces==part.skin->mesh->sections.size() ? part.layers : 0u;
    bool head=false;
    if(self_hud && !part.hud) {
        const auto& definition=*content->definition;
        if(!part.object) {
            const auto& type=definition.meshes[part.system].type;
            head=type=="headMesh" || type=="eyelashMesh" || type=="hairMesh" || type=="eyeBallLeftMesh" || type=="eyeBallRightMesh";
        } else if(part.skin) head=part.mesh && part.mesh->head;
        else if(const auto* worn=object ? attachment_root(current,*object) : nullptr)
            if(const auto point=attachment_point(definition,*worn))head=!definition.attachments[*point].first_person && !definition.attachments[*point].hud;
    }
    // On any avatar, worn on the head: its alpha textured faces are shaded as hair (WorldScene::bind_surfaces).
    bool hair_part=false;
    if(!part.hud) {
        const auto& definition=*content->definition;
        if(!part.object) {if(part.system<definition.meshes.size()) {const auto& type=definition.meshes[part.system].type;hair_part=type=="hairMesh" || type=="eyelashMesh";}}
        else if(part.skin) hair_part=part.mesh && part.mesh->hair;
        else if(const auto* worn=object ? attachment_root(current,*object) : nullptr)
            if(const auto point=attachment_point(definition,*worn))hair_part=!definition.attachments[*point].first_person && !definition.attachments[*point].hud;
    }
    const auto wearer=current.control ? current.wearer : session::Uuid{};
    if(part.content && part.content->avatar_head==head && part.content->hair_part==hair_part && part.content->selection==selection && part.content->attachment_item==attachment_item &&
       part.content->wearer==wearer &&
       part.content->touch_object==touch_object && part.content->key==part.key && part.content->skin_open==open && part.content->skin_layers==layers &&
       part.content->avatar_appearance==current.appearance && part.material_object==object && part.content->avatar_self==self_hud &&
       part.content->shadow_proxied==(part.shadow_skin && shadow_copies)) return;
    world::SceneChange change;change.type=world::SceneChange::Type::object;change.epoch=epoch;change.id=part.id;change.lifetime=lifetime;
    change.shadow_proxied=part.shadow_skin && shadow_copies;
    change.key=part.key;change.avatar_id=current.preview ? current.preview_of : current.id;change.avatar_appearance=current.appearance;
    if(object)change.region=object->description.region;
    change.hud=part.hud;change.avatar_self=self_hud;change.preview=preview;change.avatar_head=head;change.hair_part=hair_part;
    change.attachment_item=attachment_item;change.wearer=wearer;
    change.touch_object=touch_object;
    change.selection=selection;change.selection_object=object && !preview ? object->id : 0;
    change.mesh=part.skin ? part.skin->mesh : part.rigid;
    change.influences=part.skin ? part.skin->influences : part.flex_influences;
    if(part.skin)change.mesh_unit=part.skin->unit;
    change.skin_open=open;change.skin_layers=layers;
    if(object) {
        const auto& description=object->description;
        if(part.hud) {change.hud_local_id=description.local_id;change.hud_object=description.global_id;}
        change.appearance=description.appearance;change.pbr_faces=description.pbr_faces;change.overrides=object->overrides;
        change.texture_animation=description.texture_animation;
        // A picture's hidden copy lights nothing in the world.
        if(!part.hud && !preview) {change.light=description.light;change.projector=description.projector;}
        // What build mode needs to edit a worn prim: which object it is, the linkset's rights, and (for the root) its
        // offset from the attachment point.
        if(root) {
            const auto& r=root->description;
            change.commerce.part={description.region,description.local_id,description.global_id};
            change.commerce.root={r.region,r.local_id,r.global_id};
            change.edit_flags=r.update_flags;change.own_flags=description.update_flags;
            if(object->id==root->id)change.attachment_offset=root->local;
        }
        if(!part.skin && !part.flex_influences) change.scale=description.scale;
        // A flexible prim's size is in its mesh; its settings follow the prim's updates.
        if(part.flex_influences) change.flexible_prim=world::FlexiblePrim{world::flexible_settings(description.flexible_params),part.flex_size};
    } else {
        change.appearance=world::TextureEntry{};
        change.appearance->base.texture=special_textures[unsigned(*body_slot(content->definition->meshes[part.system].type))];
    }
    if(!part.content || !same_material(*part.content,change)) part.content=std::make_shared<world::SceneChange>(std::move(change));
    part.material_object=std::move(object);
}
// The shadow's component: the simplified geometry with the part's own faces (alpha masks shape shadows too),
// and nothing to pick, touch, select or light.
void Actor::update_shadow_content(Part& part,const AvatarInput& current,const std::shared_ptr<const world::Object>& object) {
    const auto key=part.key+":shadow";
    if(part.shadow_content && part.shadow_content->key==key && part.shadow_content->mesh==part.shadow_skin->mesh &&
       part.shadow_content->avatar_appearance==current.appearance && part.shadow_material==object) return;
    world::SceneChange change;change.type=world::SceneChange::Type::object;change.epoch=epoch;change.id=part.shadow_id;change.lifetime=lifetime;
    change.shadow_only=true;change.key=key;change.avatar_id=current.id;change.avatar_appearance=current.appearance;
    change.mesh=part.shadow_skin->mesh;change.influences=part.shadow_skin->influences;change.mesh_unit=part.shadow_skin->unit;
    if(object) {
        const auto& description=object->description;change.region=description.region;
        change.appearance=description.appearance;change.pbr_faces=description.pbr_faces;change.overrides=object->overrides;
        change.texture_animation=description.texture_animation;
    }
    part.shadow_content=std::make_shared<world::SceneChange>(std::move(change));part.shadow_material=object;
}
void Actor::evaluate(std::stop_token stop) {
    complete=false;error.clear();
    auto started=Clock::now();
    try {
        if(stop.stop_requested()) return;
        require(input && input->root && input->appearance && input->pose,"Incomplete avatar frame");
        const auto& definition=*content->definition;
        if(input->control && control_parameters.empty()) {
            // Control avatars use the default shape's weights: each transmitted parameter at its initial weight.
            control_parameters.reserve(definition.transmitted.size());
            for(const auto index:definition.transmitted) {
                const auto& p=definition.parameters[index];
                const auto range=p.maximum-p.minimum;
                control_parameters.push_back(std::uint8_t(std::clamp(std::lround(range>0 ? (p.initial-p.minimum)/range*255.f : 0.f),0l,255l)));
            }
        }
        const auto& visual=input->control && input->appearance->parameters.empty() ? control_parameters : input->appearance->parameters;
        bool shape_changed=!shaped || parameters!=visual;
        if(shape_changed) {
            shape=evaluate_shape(definition,visual);parameters=visual;shaped=true;++shape_version;
            // The reference viewer never applies a control avatar's visual parameters to its skeleton (nothing calls
            // updateVisualParams without an appearance message), so Animesh bones stay at the skeleton file's
            // positions and scales. The default shape's sliders would scale and move the face bones (Big Eyes and
            // Wide Eyes stretch the eyelids) and every other bone a mesh does not lock.
            if(input->control)for(std::size_t j=0;j<shape.joints.size();++j)shape.joints[j]=definition.skeleton.joints[j].rest;
        }
        std::array<bool,11> masks_changed{};
        MorphMasks masks;
        for(unsigned i=0;i<bakes.size();++i) {
            auto& bake=bakes[i];
            if(bake.incoming && !bake.consumed) {
                auto pixels=std::make_shared<MaskPixels>();pixels->width=bake.incoming->width;pixels->height=bake.incoming->height;
                pixels->pixels=bake.incoming->morph_mask;
                require(pixels->pixels.empty() || pixels->pixels.size()==std::size_t(pixels->width)*pixels->height,"Malformed baked morph mask");
                bake.mask=std::move(pixels);bake.consumed=true;masks_changed[i]=true;
            }
            if(bake.mask && !bake.mask->pixels.empty()) masks[i]={bake.mask->width,bake.mask->height,bake.mask->pixels};
        }
        bool rebuild=!rig || shape_changed || self_hud!=prepared_self_hud || system_parts!=prepared_system_parts || !prepared_input || !same_outfit(*input,*prepared_input) || attachments.size()!=prepared_assets.size() ||
            std::any_of(masks_changed.begin(),masks_changed.end(),[](bool changed){return changed;});
        if(!rebuild && assets_checked) for(unsigned i=0;i<attachments.size();++i) {
            const auto& a=attachments[i];const auto& b=prepared_assets[i];
            if(a.mesh!=b.mesh || a.sculpt!=b.sculpt || a.rank!=b.rank || a.shadow!=b.shadow) {rebuild=true;break;}
        }
        const auto initial_stats=stats;
        if(rebuild) {
        std::vector<Part> next;next.reserve(parts.size()+8);
        std::vector<std::uint32_t> next_undrawn;
        std::array<bool,11> hidden{};
        std::vector<PoseBinding> bindings;
        std::vector<PoseGeometry> geometry;
        std::map<const PreparedMesh*,unsigned> binding_indices;
        // Whether the rig is replaced is decided below, from what came of the rebuild, never from having met a worn
        // prim with no part or having made a part again (see there).
        bool changed=shape_changed;
        for(const auto& item:attachments) {
            if(stop.stop_requested()) return;
            const auto& object=*item.object;const auto* root=attachment_root(*input,object);
            const auto point=root ? attachment_point(definition,*root) : std::nullopt;
            if(!point || (definition.attachments[*point].hud && !self_hud)) {++stats.unsupported;continue;}
            auto old=std::find_if(parts.begin(),parts.end(),[&](const auto& part) {
                return part.object && part.object->description.local_id==object.description.local_id && part.object->lifetime==object.lifetime;
            });
            Part part;
            if(old!=parts.end()) part=*old;
            const bool was_hud=part.hud;
            part.hud=definition.attachments[*point].hud;
            const bool fresh=part.hud!=was_hud || !part.object || !same_geometry(*part.object,object) || part.mesh!=item.mesh || part.sculpt!=item.sculpt ||
                (world::flexible_shape(object.description.shape) && part.flex_size!=object.description.scale);
            // Rigged Animesh meshes render on the control avatar only; a control avatar
            // renders nothing else (its unrigged prims are ordinary world/attachment prims).
            const bool rigged=item.mesh && item.mesh->asset.skin;
            if(input->control ? !rigged : item.animesh && rigged) continue;
            if(fresh) {
                part.mesh=item.mesh;part.sculpt=item.sculpt;part.skin.reset();part.rigid.reset();part.key.clear();
                part.flex_influences.reset();part.flex_rest.reset();part.flex_size={};
                if(item.mesh) {
                    item.mesh->prepare(definition);part.skin=part.hud ? nullptr : item.mesh->geometry;part.rigid=item.mesh->asset.mesh;part.key=item.mesh->key;
                    if(part.hud)part.key+=":hud";
                } else if(object.description.shape.sculpt) {
                    if(item.sculpt) {
                        auto generated=world::make_sculpt(*item.sculpt,object.description.shape.sculpt_type);
                        if(generated) part.rigid=std::make_shared<MeshData>(std::move(*generated));
                        else ++stats.failed;
                    }
                } else {
                    auto generated=world::make_geometry(object.description);
                    if(generated.kind==world::GeometryKind::prim) part.rigid=std::make_shared<MeshData>(std::move(generated.mesh));
                    else if(generated.kind==world::GeometryKind::flexible) {
                        // Skinned to its own rings; the scene bends it each frame (WorldScene::step_flexible).
                        const auto& size=object.description.scale;
                        auto mesh=std::make_shared<MeshData>(std::move(generated.mesh));
                        part.flex_influences=world::flexible_influences(*mesh,size[2]);
                        part.flex_rest=world::flexible_rest(size,std::max<std::size_t>(1,mesh->sections.size()));
                        part.flex_size=size;part.rigid=std::move(mesh);
                    }
                    else ++stats.unsupported;
                }
            }
            part.object=item.object;
            if(!part.rigid) {if(!part.hud)next_undrawn.push_back(object.description.local_id);continue;}
            if(fresh && !part.skin) {
                part.rigid_radius=0;
                for(const auto& vertex:part.rigid->vertices)part.rigid_radius=std::max(part.rigid_radius,XMVectorGetX(XMVector3Length(XMLoadFloat3(&vertex.position))));
                // A flexible prim can bend as far again as its length from its centre.
                if(part.flex_influences)part.rigid_radius+=part.flex_size[2];
            }
            if(!part.id) part.id=allocate();
            if(part.key.empty()) part.key="avatar-prim:"+std::to_string(part.id)+":"+std::to_string(++shape_version);
            const auto faces=std::max(std::size_t(1),part.rigid->sections.size());
            if(!part.hud && object.description.appearance) for(unsigned face=0;face<faces;++face)
                if(const auto slot=bake_slot(object.description.appearance->face(face).texture)) hidden[unsigned(*slot)]=true;
            part.geometry=UINT_MAX;
            if(part.skin) {
                auto [at,inserted]=binding_indices.emplace(item.mesh.get(),unsigned(bindings.size()));
                if(inserted) bindings.push_back({item.mesh->binding,{},item.rank});
                part.geometry=unsigned(geometry.size());geometry.push_back({part.skin,at->second});++stats.rigged;
            } else ++stats.rigid;
            // The shadow's copy is posed by this part's skin, so it needs no geometry of the rig's own. Not for the
            // player's avatar, which is always drawn at full detail, nor for a picture's copy, which casts into no map.
            const auto low=part.skin && !part.hud && !player && !preview && item.mesh && item.mesh->geometry==part.skin ? item.shadow : nullptr;
            if(low!=part.shadow_skin) {part.shadow_skin=low;part.shadow_content.reset();}
            if(part.shadow_skin && !part.shadow_id)part.shadow_id=allocate();
            next.push_back(std::move(part));
        }
        mask_needed.fill(false);
        for(const auto i:system_parts) {
            const auto slot=body_slot(definition.meshes[i].type);require(bool(slot),"Unmapped system body part");
            const auto source=baked_image(input->appearance->textures ? &*input->appearance->textures : nullptr,*slot);
            if(hidden[unsigned(*slot)] || source.kind==ImageKind::invisible || source.kind==ImageKind::absent) continue;
            const auto& system=content->parts[i];bool mask_changed=false,pending_mask=false;
            for(const auto& morph:system->morphs) {
                const auto mask=definition.parameters[morph.parameter].mask_slot;
                if(mask<0) continue;
                mask_needed[mask]=true;
                mask_changed|=masks_changed[mask];pending_mask|=masks[mask].pixels.empty();
            }
            if(pending_mask) {++stats.masks_pending;continue;}
            auto old=std::find_if(parts.begin(),parts.end(),[&](const auto& part){return part.system!=UINT_MAX && definition.meshes[part.system].type==definition.meshes[i].type;});
            Part part;
            if(old!=parts.end()) part=*old;
            else {part.id=allocate();part.system=i;}
            if(!part.skin || shape_changed || mask_changed || part.system!=i) {
                part.system=i;
                SystemGeometry deformed;deform_system_part(definition,*system,shape,masks,deformed,true);
                require(!deformed.pending_masks,"System body published without morph masks");
                auto mesh=std::make_shared<MeshData>();mesh->morphs=prepare_avatar_morphs(definition,*system,shape,deformed);
                mesh->name=definition.meshes[i].type;mesh->vertices=std::move(deformed.vertices);mesh->indices=system->mesh->indices;
                auto weights=std::make_shared<const std::vector<mesh::Influence>>(system->skin.influences);
                part.skin=std::make_shared<SkinGeometry>(prepare_skin_geometry(mesh,weights,unsigned(system->skin.binding.joints.size()),&system->skin.binding));
                part.key="avatar-body:"+std::to_string(part.id)+":"+std::to_string(++shape_version);changed=true;
            }
            part.geometry=unsigned(geometry.size());geometry.push_back({part.skin,unsigned(bindings.size())});bindings.push_back({{},system,0});
            next.push_back(std::move(part));++stats.body;
        }
        require(next.size()<=worn_limit(player)+definition.meshes.size(),"Avatar component limit");
        // The rig is replaced when what it is made from differs: the shape, the parts and what each draws, the bindings.
        // A new rig poses the avatar afresh and has its whole outfit measured again (request_outfit_depth), so a rebuild
        // that changes none of those keeps it. Until 2026-12-13 any worn prim with no part (nothing to draw, a mesh that
        // failed, worn Animesh) or any part made again counted as a change, on every rebuild: one avatar of 404 meshes
        // whose attachments were updated three times a second had 87 rigs in 30 s, each with the same parts and
        // meshes as the last, and kept the outfit thread at 0.95 of a core measuring it (128 jobs in those 30 s), with
        // every other avatar long since done.
        if(!rig || next.size()!=parts.size() || bindings.size()!=rig->bindings.size() || geometry.size()!=rig->geometry.size()) changed=true;
        if(!changed) {
            for(unsigned i=0;i<next.size();++i) if(next[i].id!=parts[i].id || next[i].skin!=parts[i].skin || next[i].rigid!=parts[i].rigid ||
                next[i].geometry!=parts[i].geometry || next[i].hud!=parts[i].hud) changed=true;
            for(unsigned i=0;i<bindings.size();++i) if(bindings[i].rank!=rig->bindings[i].rank || bindings[i].skin!=rig->bindings[i].skin ||
                bindings[i].system!=rig->bindings[i].system) changed=true;
            for(unsigned i=0;i<geometry.size();++i) if(geometry[i].geometry!=rig->geometry[i].geometry || geometry[i].binding!=rig->geometry[i].binding) changed=true;
        }
        if(changed) {rig=std::make_shared<PoseRig>(prepare_pose_rig(content->definition,shape,std::move(bindings),std::move(geometry),rig.get()));rig_since=Clock::now();}
        parts=std::move(next);undrawn=std::move(next_undrawn);prepared_input=input;prepared_assets=attachments;prepared_system_parts=system_parts;prepared_self_hud=self_hud;
        preparation={};preparation.rigged=stats.rigged;preparation.body=stats.body;preparation.rigid=stats.rigid;
        preparation.unsupported=stats.unsupported;preparation.masks_pending=stats.masks_pending;preparation.failed=stats.failed-initial_stats.failed;
        } else {
            stats.rigged=preparation.rigged;stats.body=preparation.body;stats.rigid=preparation.rigid;
            stats.unsupported=preparation.unsupported;stats.masks_pending=preparation.masks_pending;stats.failed+=preparation.failed;
            if(!same_attachments(*input,*prepared_input))for(auto& part:parts) if(part.object) {
                const auto found=std::lower_bound(input->attachments.begin(),input->attachments.end(),part.object->description.local_id,
                    [](const auto& p,unsigned id){return p->description.local_id<id;});
                require(found!=input->attachments.end() && (*found)->description.local_id==part.object->description.local_id,"Attachment disappeared from stable outfit");part.object=*found;
            }
            prepared_input=input;
        }
        stats.preparation_ms=elapsed(started);
        // Layers over the skin, then openness against the whole outfit: a measurement finished for
        // this rig reaches its parts, and a rig without one asks for it while skin is shaded, layers
        // first, and openness only while SkinSettings::outfit is on. One that failed is not asked
        // for again until the outfit changes.
        if(outfit_job && outfit_job->done.load(std::memory_order_acquire)) {
            const auto job=std::move(outfit_job);
            if(job->rig==rig) {
                (job->openness ? outfit_rig : layers_rig)=rig;
                for(std::size_t i=0;i<job->meshes.size();++i)
                    for(auto& part:parts)if(part.id==job->parts[i] && part.skin && part.skin->mesh==job->meshes[i].mesh) {
                        if(job->openness) {
                            if(i<job->results.open.size() && job->results.open[i]) {
                                part.open=job->results.open[i];part.open_mesh=part.skin->mesh.get();outfit_changed=true;
                            }
                            continue;
                        }
                        const auto layers=i<job->results.layers.size() ? job->results.layers[i] : 0u;
                        const auto faces=part.skin->mesh->sections.size();
                        if(part.layers!=layers || part.layers_faces!=faces) {part.layers=layers;part.layers_faces=faces;outfit_changed=true;}
                    }
            }
        }
        const bool layers_wanted=rig!=layers_rig,open_wanted=outfit_openness && rig!=outfit_rig;
        // A job for a rig that has been replaced stops at once; the new rig is measured once it has stood for
        // outfit_settle_ms. While an avatar arrives its meshes land a few to a frame, each a new rig: 78 avatars
        // arriving had 4,150 rig changes in 44 s (2026-12-13), 14 ms the median gap, and with the wait 146 jobs,
        // where each rig used to build and post one from here. It also bounds an outfit that really changes without
        // pause: such a rig is never measured.
        if(outfit_job && outfit_job->rig!=rig) {outfit_job->cancel();outfit_job.reset();}
        if(outfit && rig && (layers_wanted || open_wanted) && !outfit_job && elapsed(rig_since)>=outfit_settle_ms)request_outfit_depth(*input,!layers_wanted);
        const auto physical=control_pose ? *control_pose : input->motion.valid ? evaluate_root(input->motion,root_target,world_target) : *input->pose;
        PoseEnvironment environment;auto& physics=environment.constraints.root;
        environment.look_target=look_target;environment.eye_target=eye_target;environment.cpu_palettes=cpu_palettes;environment.physics=this->physics;
        environment.hold=pose_hold;
        environment.idle_eyes=!input->control;
        physics.position={physical.position[0],physical.position[1],physical.position[2]};
        physics.rotation={physical.rotation[0],physical.rotation[1],physical.rotation[2],physical.rotation[3]};
        // A control avatar's root is the Animesh object itself: no foot placement, hover or ground plane.
        if(!input->control) {environment.dimensions=body_dimensions(definition.skeleton,rig->locals);environment.shape_hover=shape_hover(definition,shape);}
        pelvis_to_foot=environment.dimensions.pelvis_to_foot;
        environment.seated=input->root->description.parent_id!=0;
        if(input->appearance->hover) {const auto& h=*input->appearance->hover;environment.appearance_hover={h[0],h[1],h[2]};}
        if(hover_height)environment.appearance_hover={0,0,*hover_height};
        if(!input->control && !environment.seated && input->root->kinematics.collision_plane) {
            const auto& p=*input->root->kinematics.collision_plane;
            // Simulator support planes store dot(normal, position) = distance.
            if(p[2]>.1f)environment.constraints.ground=GroundPlane{{p[0],p[1],p[2]},-p[3]};
        }
        const auto matches=[&](const AvatarInput& source) {
            return input->appearance==source.appearance && input->animations==source.animations &&
                input->root->description.parent_id==source.root->description.parent_id && input->root->parent_lifetime==source.root->parent_lifetime;
        };
        bool fresh=false;
        if(async_pose && async_pose->status==AsyncPose::ready) {
            auto task=std::move(async_pose);
            if(async_enabled && impostor && !self_hud && !rebuild && task->output.complete && task->serial==pose_serial && task->rig==rig && matches(*task->input)) {
                slot^=1;evaluated[slot]=std::move(task->output);scratch=std::move(task->scratch);
                pose_target=task->target;pose_physical=task->physical;pose_input=std::move(task->input);++pose_serial;
                fresh=true;++stats.async_published;
            } else {
                ++stats.async_discarded;
                if(!task->error.empty()) {error=std::move(task->error);++stats.failed;}
            }
        }
        (void)scratch.face.sample(motions,target);
        const bool compatible=impostor && !self_hud && !rebuild && pose_input && evaluated[slot].complete && evaluated[slot].rig==rig && target>=pose_target &&
            input->appearance==pose_input->appearance && input->animations==pose_input->animations &&
            input->root->description.parent_id==pose_input->root->description.parent_id && input->root->parent_lifetime==pose_input->root->parent_lifetime;
        const bool due=refresh_pose && target-pose_target>=.2;
        const bool reuse=compatible && (async_enabled || !due);
        if(reuse && async_enabled && due && !async_pose) {
            auto task=std::make_shared<AsyncPose>();task->serial=pose_serial;task->input=input;task->rig=rig;task->motions=motions;
            task->target=target;task->physical=physical;task->environment=environment;task->scratch=scratch;
            task->output=std::move(evaluated[slot^1]);task->output.complete=false;async_pose=std::move(task);
        }
        if(!reuse) {
            pose_input.reset();++pose_serial;
            slot^=1;
            if(!evaluate_pose(rig,motions,target,scratch,evaluated[slot],stop,input->root->description.local_id,environment)) return;
            pose_target=target;pose_physical=physical;pose_input=input;
            fresh=true;
            const auto& output=evaluated[slot];
            stats.pose=output.timings;stats.tracks_sampled=output.animation.tracks_sampled;
            stats.constraints_applied=output.animation.constraints_applied;stats.constraints_pending=output.animation.constraints_pending;
            stats.constraints_masked=output.animation.constraints_masked;
        } else if(!fresh)++stats.poses_reused;
        const auto& output=evaluated[slot];
        stats.joints=rig->locals.size();stats.bindings=rig->bindings.size();
        started=Clock::now();
        const auto& root=output.root;
        const auto head=rig->look.joints[1];
        if(fresh && head!=no_joint) {
            // The skull's middle is about level with the eyes, eight centimetres up the head from its joint.
            const auto joint=XMLoadFloat4x4(&scratch.skeleton.world[head]);
            XMStoreFloat3(&head_middle,joint.r[3]+joint.r[2]*.08f);XMStoreFloat3(&head_down,-XMVector3Normalize(joint.r[2]));
            const auto point=XMVector3Rotate(XMLoadFloat4x4(&scratch.skeleton.world[head]).r[3],XMLoadFloat4(&root.rotation))+XMLoadFloat3(&root.position);
            const auto& p=pose_physical.position;const auto& q=pose_physical.rotation;
            XMFLOAT3 offset;XMStoreFloat3(&offset,XMVector3InverseRotate(point-XMVectorSet(p[0],p[1],p[2],0),XMVectorSet(q[0],q[1],q[2],q[3])));head_offset=offset;
            const auto standing=XMVector3Rotate(XMVectorSet(0,0,rig->standing_head,0),XMLoadFloat4(&root.rotation))+XMLoadFloat3(&root.position);
            XMStoreFloat3(&offset,XMVector3InverseRotate(standing-XMVectorSet(p[0],p[1],p[2],0),XMVectorSet(q[0],q[1],q[2],q[3])));nameplate_offset=offset;
            if(self_hud) {
                const auto physical_rotation=XMVectorSet(q[0],q[1],q[2],q[3]),root_rotation=XMLoadFloat4(&root.rotation);
                const auto world=[&](std::uint16_t joint){return XMVector3Rotate(XMLoadFloat4x4(&scratch.skeleton.world[joint]).r[3],root_rotation)+XMLoadFloat3(&root.position);};
                const auto left=rig->look.joints[2],right=rig->look.joints[3];
                const auto eyes=left!=no_joint && right!=no_joint ? (world(left)+world(right))*.5f : point;
                XMVECTOR scale,rotation,translation;
                if(!XMMatrixDecompose(&scale,&rotation,&translation,XMLoadFloat4x4(&scratch.skeleton.world[head])))rotation=XMQuaternionIdentity();
                SelfHead found;
                XMStoreFloat3(&found.eyes,XMVector3InverseRotate(eyes-XMVectorSet(p[0],p[1],p[2],0),physical_rotation));
                XMStoreFloat4(&found.rotation,XMQuaternionNormalize(XMQuaternionMultiply(XMQuaternionMultiply(rotation,root_rotation),XMQuaternionConjugate(physical_rotation))));
                self_head=found;
            } else self_head.reset();
        }
        if(fresh && preview) {
            const auto joint=definition.skeleton.find(input->preview_joint);
            const auto local=joint<scratch.skeleton.world.size() ? XMLoadFloat4x4(&scratch.skeleton.world[joint]).r[3] : XMVectorZero();
            XMFLOAT3 point;XMStoreFloat3(&point,XMVector3Rotate(local,XMLoadFloat4(&root.rotation))+XMLoadFloat3(&root.position));
            preview_point=point;preview_rotation=root.rotation;
        }
        world::Pose placed{{root.position.x,root.position.y,root.position.z},{root.rotation.x,root.rotation.y,root.rotation.z,root.rotation.w}};
        // Root motion stays current while the local skeleton and bounds wait for their next update.
        if(physical!=pose_physical)placed=pose(matrix(placed)*XMMatrixInverse(nullptr,matrix(pose_physical))*matrix(physical));
        if(publish_skeleton && (fresh || !self_skeleton) && scratch.locals.size()==definition.skeleton.joints.size()) {
            auto skeleton=std::make_shared<SelfSkeleton>();
            skeleton->definition=rig->definition;skeleton->locals=scratch.locals;skeleton->root=placed;
            skeleton->held=pose_hold && pose_hold->definition==rig->definition && pose_hold->locals.size()==scratch.locals.size();
            self_skeleton=std::move(skeleton);
        }
        // A worn prim turning by llTargetOmega moves every frame.
        const bool spinning=std::any_of(input->attachments.begin(),input->attachments.end(),[](const auto& item) {
            return item && (item->spin!=world::Rotation{0,0,0,1} || (item->kinematics.angular_velocity && *item->kinematics.angular_velocity!=world::Vec3{}));
        });
        if(reuse && !spinning && !fresh && !outfit_changed && copies_drawn==shadow_copies && draw_input && draw_root==placed && same_attachments(*input,*draw_input) && same_render_content(*input,*draw_input)) {
            stats.vertices=draw_vertices;stats.triangles=draw_triangles;stats.sections=draw_sections;
            stats.components=draws.size();stats.render_records_ms=elapsed(started);complete=true;return;
        }
        // Worn Animesh linkset roots: their control avatars follow these next frame.
        animesh_roots.clear();
        for(const auto& item:attachments) if(item.animesh && !item.hud) {
            const auto* attachment=attachment_root(*input,*item.object);
            if(attachment!=item.object.get()) continue;
            if(const auto index=attachment_point(definition,*attachment))
                animesh_roots[item.object->description.local_id]=rigid_pose(*input,*item.object,XMLoadFloat4x4(&output.attachments[*index]),matrix(placed),world_target);
        }
        const auto root_position=XMVectorSet(physical.position[0],physical.position[1],physical.position[2],1);
        const auto placement_offset=XMVectorGetX(XMVector3Length(XMVectorSet(placed.position[0],placed.position[1],placed.position[2],1)-root_position));
        if(adaptive)bound_radius=std::max(.5f,.5f*XMVectorGetX(XMVector3Length(XMVectorSet(input->root->description.scale[0],input->root->description.scale[1],input->root->description.scale[2],0))));
        draws.resize(parts.size());
        XMFLOAT3 head_point,head_below;
        {
            const auto turn=XMVectorSet(placed.rotation[0],placed.rotation[1],placed.rotation[2],placed.rotation[3]);
            XMStoreFloat3(&head_point,XMVector3Rotate(XMLoadFloat3(&head_middle),turn)+XMVectorSet(placed.position[0],placed.position[1],placed.position[2],0));
            XMStoreFloat3(&head_below,XMVector3Rotate(XMLoadFloat3(&head_down),turn));
        }
        for(unsigned part_index=0;part_index<parts.size();++part_index) {
            auto& part=parts[part_index];
            world::Pose location=placed;
            if(part.object && !part.skin) {
                    const auto* attachment=attachment_root(*input,*part.object);require(attachment,"Missing rigid attachment root");
                    const auto index=attachment_point(definition,*attachment);require(bool(index),"Missing rigid attachment point");
                    const auto attachment_matrix=part.hud ? hud::anchor(definition.attachments[*index],hud_aspect) : output.attachments[*index];
                    location=rigid_pose(*input,*part.object,XMLoadFloat4x4(&attachment_matrix),part.hud ? XMMatrixIdentity() : matrix(placed),world_target);
            }
            update_content(part,*input,part.object);
            auto& draw=draws[part_index];
            if(draw.content!=part.content)draw.content=part.content;
            draw.pose=location;draw.skin=part.geometry==UINT_MAX ? part.flex_rest : output.skins[part.geometry];
            draw.root=placed;draw.head=head_point;draw.head_down=head_below;draw.self=self_hud;draw.preview=preview;
            draw.own=own;draw.animesh_object=input->control && input->wearer==session::Uuid{};
            if(adaptive && !part.hud) {
                const auto& skin=draw.skin;
                if(skin && part.geometry!=UINT_MAX)bound_radius=std::max(bound_radius,XMVectorGetX(XMVector3Length(XMLoadFloat3(&skin->bounds_center)))+skin->bounds_radius+placement_offset);
                else {
                    const auto& p=location.position;const auto distance=XMVectorGetX(XMVector3Length(XMVectorSet(p[0],p[1],p[2],1)-root_position));
                    bound_radius=std::max(bound_radius,distance+part.rigid_radius*std::max({std::abs(part.content->scale[0]),std::abs(part.content->scale[1]),std::abs(part.content->scale[2])}));
                }
            }
            const auto& mesh=*part.content->mesh;
            stats.vertices+=mesh.vertices.size();stats.triangles+=mesh.indices.size()/3;
            stats.sections+=std::max(std::size_t(1),mesh.sections.size());
        }
        // Shadows at a lower level of detail follow the parts, each in its part's place with its part's skin.
        for(unsigned part_index=0;part_index<parts.size();++part_index) {
            auto& part=parts[part_index];part.shadow_draw=UINT_MAX;
            if(!part.shadow_skin || !shadow_copies)continue;
            update_shadow_content(part,*input,part.object);
            part.shadow_draw=unsigned(draws.size());auto draw=draws[part_index];draw.content=part.shadow_content;draws.push_back(std::move(draw));
        }
        // A worn prim with nothing to draw still emits its particles, from where its attachment point puts it.
        emitters.clear();
        for(const auto id:undrawn) {
            const auto object=find_attachment(*input,id);
            if(!object || !object->description.particles) continue;
            const auto* attachment=attachment_root(*input,*object);const auto index=attachment ? attachment_point(definition,*attachment) : std::nullopt;
            if(!index) continue;
            emitters.push_back({object->id,object->lifetime,rigid_pose(*input,*object,XMLoadFloat4x4(&output.attachments[*index]),matrix(placed),world_target)});
        }
        draw_input=input;draw_root=placed;++draw_revision;outfit_changed=false;copies_drawn=shadow_copies;
        draw_vertices=stats.vertices;draw_triangles=stats.triangles;draw_sections=stats.sections;
        stats.render_records_ms=elapsed(started);stats.components=draws.size();complete=true;
    } catch(const std::exception& e) {error=e.what();++stats.failed;draws.clear();emitters.clear();}
}
}

struct AvatarFrameCoordinator::State {
    struct Batch {
        std::span<const PoseJob> jobs;
        static void run(void* state,std::stop_token stop) {
            for(const auto& job:static_cast<Batch*>(state)->jobs) {if(stop.stop_requested())break;job.run(job.state,stop);}
        }
    };
    AvatarContent content;
    std::map<MeshKey,MeshRequest> meshes;
    std::map<session::Uuid,std::unique_ptr<Actor>> actors;
    std::vector<HeldAvatar> held;
    std::map<MeshKey,std::weak_ptr<PreparedMesh>> prepared_meshes;
    // A rigged mesh is prepared for skinning once, when an avatar first uses it: tens of milliseconds
    // for a large one, inside that avatar's job, which the frame waits for (24 and 38 ms in a live
    // walk as attachments and their levels of detail arrived). With this set it is prepared on another
    // thread when it arrives and handed to the avatars when that is done.
    bool async_prepare=false;
    std::vector<std::future<void>> shadow_tasks; // PreparedMesh::prepare_shadow in flight
    bool shadow_copies=true; // ShadowSettings::avatar_lod
    unsigned mesh_sweep=0; // frames begun: unused mesh requests are looked for on one in eight
    std::map<session::Uuid,ClipRequest> clips;
    std::shared_ptr<const ResolvedClip> pelvis;
    std::shared_ptr<const AvatarFrame> input;
    AvatarRenderFrame frame;
    AvatarFrameStats stats;
    std::vector<PoseJob> jobs;
    std::vector<PoseJob> ordered_jobs,dispatch;
    std::vector<Batch> batches;
    std::vector<double> costs;
    Schedule schedule;
    unsigned cores=std::thread::hardware_concurrency(),last_workers=0,forced_workers=0,pool_capacity=0;
    bool automatic=false,parallel=false;
    bool cpu_palettes=true;
    AvatarPhysicsSettings physics;
    std::uint64_t serial=0,epoch=0,generation=0;
    double target=0;
    bool running=false;
    std::optional<session::Uuid> preview_animation;
    std::optional<float> preview_hold,preview_resume;
    std::optional<PreviewProgress> preview_progress;
    std::shared_ptr<const animation::Clip> keys_clip;std::shared_ptr<const std::vector<float>> keys;
    session::Uuid hover_avatar{};
    std::optional<float> hover_height;
    std::optional<XMFLOAT3> eye_contact;
    session::Uuid frozen{};
    bool publish_skeleton=false;
    std::shared_ptr<const PoseHold> pose_hold;
    std::vector<session::Uuid> skeleton_resets;
    std::vector<std::shared_ptr<AsyncPose>> background_tasks;
    std::vector<PoseJob> background_jobs;
    PoseJob test_background_job;
    unsigned background_workers=0;
    // Outfit depth (layers over skin, and openness while SkinSettings::outfit is on): jobs wait
    // here for the outfit thread, one at a time.
    OutfitQueue outfit;
    bool outfit_enabled=false,outfit_openness=false;
    // Destroy/join the pool before any referenced actor or job storage.
    std::unique_ptr<Pool> pool;
    std::unique_ptr<Pool> background_pool;
    explicit State(AvatarContent value,unsigned workers):content(std::move(value)) {
        require(content.definition && content.parts.size()==content.definition->meshes.size(),"Incomplete avatar content");
        pelvis=std::make_shared<ResolvedClip>(pelvis_fix_clip(content.definition->skeleton));
        configure_workers(workers);
    }
    void configure_workers(unsigned workers) {
        require(!running,"Cannot change avatar workers during a frame");
        require(workers==automatic_workers || workers<=32,"Invalid avatar worker count");
        const bool next_auto=workers==automatic_workers;
        const auto width=next_auto ? std::min(8u,cores>4 ? cores-4 : 0) : workers;
        if(width>pool_capacity) {pool=std::make_unique<Pool>(width);pool_capacity=width;}
        if(automatic!=next_auto || forced_workers!=width)last_workers=0;
        automatic=next_auto;forced_workers=width;
        if(!width && background_pool)background_pool->cancel();
    }
    void collect_background() {
        if(!background_workers)return;
        const auto completed=background_pool->try_wait();
        if(!completed)return;
        stats.async_worker_ms=completed->worker_ms;
        for(auto& task:background_tasks) {
            if(completed->cancelled)task->output.complete=false;
            task->status=AsyncPose::ready;
        }
        background_workers=0;background_jobs.clear();background_tasks.clear();
    }
    void start_outfit_thread() {
        if(outfit_thread.joinable())return;
        outfit_thread=std::jthread([this](std::stop_token stop) {counters::name_thread("Avatar outfits");
#ifdef _WIN32
            // Outfit depth is background work that fills a core for as long as avatars arrive
            // (91% of one, sampled in a crowd): it gives way to the frame's threads, as decoding does.
            SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
#endif
            for(;;) {
                std::shared_ptr<OutfitJob> job;
                {
                    std::unique_lock lock(outfit.mutex);
                    if(!outfit.wake.wait(lock,stop,[&]{return !outfit.jobs.empty();}))return;
                    job=std::move(outfit.jobs.front());outfit.jobs.pop_front();
                }
                if(!job->cancelled.load())job->run(stop);
                else job->done.store(true,std::memory_order_release);
            }
        });
    }
    void dispatch_background() {
        if(background_workers || !forced_workers)return;
        for(auto& [id,actor]:actors)if(auto& task=actor->async_pose;task && task->status==AsyncPose::pending) {
            if(!actor->impostor || actor->self_hud || task->serial!=actor->pose_serial || task->rig!=actor->rig) {
                task.reset();++stats.async_discarded;continue;
            }
            task->before=test_background_job;task->status=AsyncPose::running;
            background_tasks.push_back(task);background_jobs.push_back({task.get(),AsyncPose::run});
        }
        if(background_jobs.empty())return;
        if(!background_pool)background_pool=std::make_unique<Pool>(2,"Avatar preparation");
        background_workers=std::min(2u,forced_workers);
        require(background_pool->begin(background_jobs,background_workers),"Background avatar dispatch rejected");
        stats.async_jobs=background_jobs.size();
    }
    // Last, so it stops and joins first, before the queue and the actors it serves.
    std::jthread outfit_thread;
};
AvatarFrameCoordinator::AvatarFrameCoordinator(AvatarContent content,unsigned workers):state_(std::make_unique<State>(std::move(content),workers)) {}
void AvatarFrameCoordinator::set_async_mesh_preparation(bool enabled) {state_->async_prepare=enabled;}
void AvatarFrameCoordinator::set_workers(unsigned workers) {state_->configure_workers(workers);}
void AvatarFrameCoordinator::set_cpu_palettes(bool enabled) {
    require(!state_->running,"Cannot change palette publication during a frame");state_->cpu_palettes=enabled;
}
void AvatarFrameCoordinator::set_skin_outfit(bool layers,bool openness) {
    require(!state_->running,"Cannot change outfit depth during a frame");
    state_->outfit_enabled=layers || openness;state_->outfit_openness=openness;
    if(state_->outfit_enabled)state_->start_outfit_thread();
}
void AvatarFrameCoordinator::set_shadow_copies(bool enabled) {
    require(!state_->running,"Cannot change shadow copies during a frame");state_->shadow_copies=enabled;
}
void AvatarFrameCoordinator::set_physics(const AvatarPhysicsSettings& settings) {
    require(!state_->running,"Cannot change avatar physics during a frame");state_->physics=bounded_avatar_physics_settings(settings);
}
void AvatarFrameCoordinator::set_test_background_job(PoseJob job) {
    require(!state_->running,"Cannot change background job during a frame");state_->test_background_job=job;
}
void AvatarFrameCoordinator::set_preview_animation(std::optional<session::Uuid> animation) {
    require(!state_->running,"Cannot change preview during a frame");
    if(state_->preview_animation!=animation)state_->preview_hold=state_->preview_resume=std::nullopt;
    state_->preview_animation=animation;
}
void AvatarFrameCoordinator::set_preview_hold(std::optional<float> phase) {
    require(!state_->running,"Cannot change preview during a frame");
    require(!phase || is_finite(*phase),"Invalid preview hold");
    auto& s=*state_;
    if(s.preview_hold && !phase)s.preview_resume=s.preview_hold;
    if(phase)s.preview_resume.reset();
    s.preview_hold=phase;
}
void AvatarFrameCoordinator::set_hover_height(const session::Uuid& self,std::optional<float> height) {
    require(!state_->running,"Cannot change hover height during a frame");
    require(!height || (is_finite(*height) && *height>=-3.f && *height<=3.f),"Invalid hover height");
    state_->hover_avatar=self;state_->hover_height=height;
}
void AvatarFrameCoordinator::set_eye_contact(std::optional<XMFLOAT3> point) {
    require(!state_->running,"Cannot change eye contact during a frame");
    if(point && (!is_finite(point->x) || !is_finite(point->y) || !is_finite(point->z)))point.reset();
    state_->eye_contact=point;
}
void AvatarFrameCoordinator::set_frozen(const session::Uuid& avatar) {
    require(!state_->running,"Cannot freeze an avatar during a frame");
    state_->frozen=avatar;
}
void AvatarFrameCoordinator::set_pose_hold(bool publish,std::shared_ptr<const PoseHold> hold) {
    require(!state_->running,"Cannot hold a pose during a frame");
    state_->publish_skeleton=publish;state_->pose_hold=std::move(hold);
}
void AvatarFrameCoordinator::reset_skeleton(const session::Uuid& avatar) {
    require(!state_->running,"Cannot reset a skeleton during a frame");
    if(avatar!=session::Uuid{} && state_->skeleton_resets.size()<64)state_->skeleton_resets.push_back(avatar);
}
std::vector<WornAttachment> AvatarFrameCoordinator::worn_attachments(const session::Uuid& avatar) const {
    const auto& s=*state_;require(!s.running,"Cannot list attachments during a frame");
    std::vector<WornAttachment> out;
    const auto found=s.actors.find(avatar);
    if(found==s.actors.end() || !found->second->input || !found->second->input->root || found->second->input->control)return out;
    const auto& input=*found->second->input;const auto& definition=*s.content.definition;
    for(const auto& object:input.attachments) {
        if(!object || object->description.parent_id!=input.root->description.local_id || object->parent_lifetime!=input.lifetime)continue;
        const auto point=attachment_point(definition,*object);
        if(!point || definition.attachments[*point].hud)continue;
        out.push_back({object->description.local_id,object->description.attachment_item.value_or(session::Uuid{}),definition.attachments[*point].name,object->description.global_id,object->description.region,std::uint64_t(object->id)});
    }
    return out;
}
// The reference viewer's shoe height: the attachment is sampled on a private copy of the skeleton in
// its shaped rest pose (joint offsets from rigged meshes included), never on the drawn one.
SoleMeasurement AvatarFrameCoordinator::measure_sole(const session::Uuid& avatar,std::uint32_t attachment) const {
    const auto& s=*state_;require(!s.running,"Cannot measure during a frame");
    using Error=SoleMeasurement::Error;SoleMeasurement out;
    const auto fail=[&](Error error){out.error=error;return out;};
    const auto found=s.actors.find(avatar);
    if(found==s.actors.end())return fail(Error::unavailable);
    const auto& actor=*found->second;
    if(!actor.input || !actor.input->root || !actor.input->pose || !actor.input->appearance || actor.input->control || !actor.rig || !actor.shaped)
        return fail(Error::unavailable);
    const auto& input=*actor.input;const auto& rig=*actor.rig;const auto& definition=*s.content.definition;const auto& body=*input.root;
    if(body.description.parent_id)return fail(Error::seated);
    if(input.motion.valid && input.motion.in_air)return fail(Error::moving);
    if(const auto& v=body.kinematics.velocity;v && (*v)[0]*(*v)[0]+(*v)[1]*(*v)[1]+(*v)[2]*(*v)[2]>.01f)return fail(Error::moving);
    const auto root=find_attachment(input,attachment);
    if(!root || root->description.parent_id!=body.description.local_id || root->parent_lifetime!=input.lifetime)return fail(Error::detached);
    const auto point=attachment_point(definition,*root);
    if(!point || definition.attachments[*point].hud)return fail(Error::detached);
    // The pelvis-fix animation holds the pelvis at the root, as the standing measurement in prepare_pose_rig.
    auto locals=rig.locals;
    if(const auto pelvis=definition.skeleton.find("mPelvis");pelvis!=no_joint)locals[pelvis].position={};
    SkeletonPose skeleton;evaluate_skeleton(definition.skeleton,locals,skeleton);
    const auto at=attachment_transform(definition.attachments[*point],locals,skeleton,rig.overrides.attachment_position(*point));
    const auto* textures=input.appearance->textures ? &*input.appearance->textures : nullptr;
    // Authored visibility only: a face fully transparent or invisible, unless PBR replaces its alpha.
    const auto face_hidden=[&](const world::Object& object,std::size_t face) {
        const auto& d=object.description;
        if(std::any_of(d.pbr_faces.begin(),d.pbr_faces.end(),[&](const auto& pbr){return pbr.face==face && pbr.material!=session::Uuid{};}))return false;
        if(!d.appearance)return false;
        const auto& entry=d.appearance->face(face);
        return entry.color[3]==0 || resolve_image(entry.texture,textures).kind==ImageKind::invisible;
    };
    float lowest=std::numeric_limits<float>::infinity();
    std::vector<unsigned char> hidden;std::vector<XMFLOAT4X4> palette;
    for(const auto& object:input.attachments) {
        if(!object || attachment_root(input,*object)!=root.get())continue;
        bool measured=false;
        for(const auto& part:actor.parts) {
            if(part.hud || !part.object || part.object->description.local_id!=object->description.local_id)continue;
            const auto& mesh=part.skin ? part.skin->mesh : part.rigid;
            if(!mesh)continue;
            hidden.assign(std::max<std::size_t>(1,mesh->sections.size()),0);
            for(std::size_t face=0;face<hidden.size();++face)hidden[face]=face_hidden(*object,face);
            if(part.skin) {
                if(part.geometry>=rig.geometry.size() || rig.geometry[part.geometry].binding>=rig.bindings.size())return fail(Error::not_loaded);
                build_skin_palette(rig.bindings[rig.geometry[part.geometry].binding].resolved(),skeleton,palette);
                if(!lowest_skinned(*mesh,*part.skin->influences,hidden,palette,lowest))return fail(Error::not_loaded);
            } else {
                // Placed as OutfitJob places a rigid mesh, from its attachment point in the rest pose.
                const auto pose=rigid_pose(input,*object,XMLoadFloat4x4(&at),XMMatrixIdentity(),-1);
                const auto& p=pose.position;const auto& q=pose.rotation;
                // A flexible prim's mesh is in metres already (measured straight).
                const auto scale=part.flex_influences ? world::Vec3{1,1,1} : object->description.scale;
                XMFLOAT4X4 placement;
                XMStoreFloat4x4(&placement,XMMatrixScaling(scale[0],scale[2],scale[1])*XMMatrixRotationQuaternion(XMVectorSet(q[0],q[2],-q[1],q[3]))*
                    XMMatrixTranslation(p[0],p[2],-p[1]));
                if(!lowest_rigid(*mesh,hidden,placement,lowest))return fail(Error::not_loaded);
            }
            measured=true;
        }
        // A prim with nothing to show needs no geometry; any other must have arrived.
        if(!measured) {
            bool shown=false;for(std::size_t face=0;face<8 && !shown;++face)shown=!face_hidden(*object,face);
            if(shown)return fail(Error::not_loaded);
        }
    }
    if(!is_finite(lowest))return fail(Error::no_geometry);
    // The root as placed while standing, without any hover height.
    const auto physical=input.motion.valid ? evaluate_root(input.motion,actor.root_target) : *input.pose;
    LocalTransform physics;
    physics.position={physical.position[0],physical.position[1],physical.position[2]};
    physics.rotation={physical.rotation[0],physical.rotation[1],physical.rotation[2],physical.rotation[3]};
    const auto placed=place_avatar(physics,body_dimensions(definition.skeleton,rig.locals),shape_hover(definition,actor.shape),{},
                                   rig.overrides.pelvis_offset,Posture::standing);
    // The simulator's support plane is in region coordinates, as the body's own position.
    const auto& plane=body.kinematics.collision_plane;
    const auto ground=plane ? support_height(*plane,body.local.position[0],body.local.position[1]) : std::nullopt;
    if(!ground)return fail(Error::no_ground);
    out.sole=placed.position.z+lowest;out.ground=*ground;
    return out;
}
AvatarFrameCoordinator::~AvatarFrameCoordinator()=default;
const AvatarFrameStats& AvatarFrameCoordinator::stats() const {return state_->stats;}
const std::vector<HeldAvatar>& AvatarFrameCoordinator::held() const {return state_->held;}

void AvatarFrameCoordinator::begin(AvatarChanges changes,const streaming::AssetClient& assets,double target,std::optional<double> root_target,std::optional<QualityView> view,std::optional<HudContext> hud,std::span<const SceneId> impostors,std::optional<std::span<const SceneId>> refreshes) {
    const auto started=Clock::now();
    auto& s=*state_;require(!s.running,"Avatar frame already evaluating");require(is_finite(target) && target>=0,"Invalid avatar frame clock");
    require(!hud || (is_finite(hud->aspect) && hud->aspect>0),"Invalid HUD aspect");
    if(!changes.frame) changes.frame=std::make_shared<AvatarFrame>();
    require(s.epoch!=changes.frame->epoch || s.generation!=changes.frame->generation || target>=s.target,"Avatar frame clock regressed");
    s.input=std::move(changes.frame);s.stats={};s.stats.adaptive=bool(view);s.stats.automatic=s.automatic;s.jobs.clear();s.target=target;
    s.collect_background();s.preview_progress.reset();
    if(s.epoch!=s.input->epoch || s.generation!=s.input->generation) {
        if(s.background_pool)s.background_pool->cancel();
        s.actors.clear();s.clips.clear();s.epoch=s.input->epoch;s.generation=s.input->generation;s.last_workers=0;
        // A teleport starts a new epoch with the same avatars worn the same way (World::carry_in): a mesh prepared for
        // skinning is kept for half a minute, not prepared again. The requests were the old asset session's.
        const auto keep=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        std::erase_if(s.meshes,[](const auto& e){return !e.second.ready;});
        for(auto& [key,entry]:s.meshes) {entry.users.clear();entry.handle={};entry.priority_dirty=true;entry.keep_until=keep;}
        std::erase_if(s.prepared_meshes,[](const auto& e){return e.second.expired();});
    }
    require(s.input->avatars.size()<=world::World::object_limit,"Avatar frame population limit");
    std::erase_if(s.actors,[&](const auto& entry) {
        const auto* current=s.input->find(entry.first);return s.input->failed || !current || current->lifetime!=entry.second->lifetime;
    });
    // Clip -> strongest demand among the avatars playing it.
    std::map<session::Uuid,int> clip_ids;
    if(!s.input->failed) for(const auto& input:s.input->avatars) {
        ++s.stats.avatars;
        auto& owned=s.actors[input->id];
        if(!owned) {
            require(s.serial<UINT32_MAX,"Avatar lifetime identity exhausted");owned=std::make_unique<Actor>();
            owned->content=&s.content;owned->serial=++s.serial;owned->lifetime=input->lifetime;owned->epoch=s.epoch;owned->born=double(s.input->time_us)*1e-6;
            owned->estimated_ms=.03+.002*input->attachments.size();
        }
        auto& actor=*owned;actor.input=input;actor.root_target=root_target.value_or(target);actor.stats={};
        if(s.frozen!=session::Uuid{} && input->id==s.frozen && !input->preview && !input->control) {
            if(!actor.frozen_at) {actor.frozen_at=std::max(target-actor.pause,actor.stamped);actor.world_target=target;}
            actor.pause=target-*actor.frozen_at;
        } else {actor.frozen_at.reset();actor.world_target=target;}
        actor.target=target-actor.pause;
        const auto motion_time=[&actor](double time){return actor.stamped=std::max(actor.stamped,time-actor.pause);};
        actor.self_hud=hud && hud->self!=session::Uuid{} && hud->self==input->id;actor.hud_aspect=hud ? hud->aspect : 1;
        actor.player=actor.self_hud || (input->control && hud && hud->self!=session::Uuid{} && input->wearer==hud->self);
        // A picture's copy of the player's avatar loads and renders as the player's does.
        actor.own=actor.player;actor.preview=input->preview;actor.player|=actor.preview;
        actor.impostor=std::find(impostors.begin(),impostors.end(),actor.serial<<32)!=impostors.end();
        // An impostor's parts are out of the renderer's list, so its shadow copies would be drawn into nothing.
        actor.shadow_copies=s.shadow_copies && !actor.impostor;
        actor.refresh_pose=!refreshes || std::find(refreshes->begin(),refreshes->end(),actor.serial<<32)!=refreshes->end();
        actor.async_enabled=s.forced_workers!=0;actor.cpu_palettes=s.cpu_palettes;actor.outfit=s.outfit_enabled ? &s.outfit : nullptr;
        actor.outfit_openness=s.outfit_openness;
        // A picture's copy stays still; Animesh has no Physics wearable.
        actor.physics={s.physics.enabled && !input->preview && !input->control && (actor.player || s.physics.others),s.physics.strength,s.physics.reach};
        if(!actor.async_enabled && actor.async_pose && actor.async_pose->status==AsyncPose::pending)actor.async_pose.reset();
        actor.hover_height=input->id==s.hover_avatar?s.hover_height:std::nullopt;
        if(std::erase(s.skeleton_resets,input->id)) {
            // A pose already being worked out from the old joints is let go, and the next one starts from the shape.
            actor.scratch.animation.held_channels.clear();actor.scratch.physics={};
            actor.pose_input.reset();++actor.pose_serial;
        }
        // A picture's copy keeps its own eyes; Animesh runs no eye motion.
        actor.eye_target=input->preview || input->control ? std::nullopt : s.eye_contact;
        const bool posed=actor.self_hud && !input->preview && !input->control;
        actor.pose_hold=posed ? s.pose_hold : nullptr;actor.publish_skeleton=posed && s.publish_skeleton;
        if(!actor.publish_skeleton)actor.self_skeleton.reset();
        actor.look_target.reset();
        if(input->look && input->look->type>0 && input->look->type<10 && target<double(input->look_time_us)*1e-6+input->look->duration) {
            const auto& look=*input->look;auto offset=XMVectorSet(float(look.position[0]),float(look.position[1]),float(look.position[2]),0);
            if(look.target==session::Uuid{}) {XMFLOAT3 p;XMStoreFloat3(&p,offset);actor.look_target=p;}
            else if(input->look_target) {
                auto target_pose=*input->look_target;
                if(input->look_target_avatar)if(const auto* target_input=s.input->find(look.target))
                    if(target_input->motion.valid)target_pose=evaluate_root(target_input->motion,actor.root_target,actor.world_target);
                const auto& q=target_pose.rotation;const auto rotation=XMVectorSet(q[0],q[1],q[2],q[3]);
                auto origin=XMVectorSet(target_pose.position[0],target_pose.position[1],target_pose.position[2],0);
                if(input->look_target_avatar) {
                    // Previous completed head pose is immutable during gather. Never read
                    // another actor's scratch while worker jobs are in flight.
                    const auto found=s.actors.find(look.target);
                    if(found!=s.actors.end() && found->second && found->second->lifetime==input->target_lifetime && found->second->head_offset)
                        origin+=XMVector3Rotate(XMLoadFloat3(&*found->second->head_offset),rotation);
                    if(look.target==input->id && XMVectorGetX(XMVector3LengthSq(offset))<1e-8f)offset=XMVectorSet(5,0,0,0);
                }
                const auto absolute=input->look_target_avatar && (look.type==3 || look.type==9);
                XMFLOAT3 p;XMStoreFloat3(&p,origin+(absolute ? offset : XMVector3Rotate(offset,rotation)));actor.look_target=p;
            }
        }
        if(input->attachments.size()>worn_limit(actor.player) || !input->root || !input->pose || !input->appearance) {actor.release_inputs();++s.stats.pending;continue;}
        actor.control_pose.reset();
        if(input->control && input->wearer!=session::Uuid{}) {
            // Worn Animesh follows its linkset root, placed by the wearer's previous
            // evaluation; until then it waits at the wearer's root.
            actor.control_pose=*input->pose;
            if(const auto wearer=s.actors.find(input->wearer);wearer!=s.actors.end())
                if(const auto root=wearer->second->animesh_roots.find(input->wearer_attachment);root!=wearer->second->animesh_roots.end())
                    actor.control_pose=root->second;
        }
        if(input->control)++s.stats.control_avatars;
        float pixels=65536;actor.visible=true;actor.adaptive=bool(view);
        if(view) {
            const auto physical=actor.control_pose ? *actor.control_pose : input->motion.valid ? evaluate_root(input->motion,actor.root_target,actor.world_target) : *input->pose;
            const auto& p=physical.position;
            const auto& scale=input->root->description.scale;
            // Animated/LOD-dependent attachment bounds must never feed back into LOD selection.
            const auto radius=std::max(1.25f,.5f*std::sqrt(scale[0]*scale[0]+scale[1]*scale[1]+scale[2]*scale[2]));
            pixels=project_avatar(*view,{p[0],p[1],p[2]},radius).pixels;
            actor.visible=project_avatar(*view,{p[0],p[1],p[2]},actor.bound_radius).visible;
            // The player's own avatar always loads and renders at full detail.
            if(actor.player)pixels=65536;
        }
        if(actor.preview)actor.visible=true;
        s.stats.visible+=actor.visible;
        // A lower level of detail spares an impostor nothing (it is drawn into its capture twice a second or
        // so, not into the frame), and taking it costs every attachment's mesh at that level and a rebuild of
        // the avatar that the frame waits for: a camera going round a crowd of 79 for the first time asked
        // for 970 meshes in 11 s and rebuilt avatars on 83% of its frames (2026-11-23). It only goes up.
        const bool hold=view && view->hold_impostors && actor.impostor && !actor.player && actor.mesh_demand.initialized;
        if(hold && mesh_lod(pixels,actor.mesh_demand.lod)<actor.mesh_demand.lod) {actor.mesh_detail=actor.mesh_demand.lod;actor.mesh_demand.downgrade.reset();}
        else actor.mesh_detail=view ? actor.mesh_demand.select(pixels,std::chrono::steady_clock::now()) : 3;
        if(!view)actor.mesh_demand={};
        const auto previous=actor.system_parts;actor.system_parts.clear();
        for(unsigned i=0;i<s.content.definition->meshes.size();++i) {
            const auto& mesh=s.content.definition->meshes[i];if(mesh.lod!=0)continue;
            const auto old=std::find_if(previous.begin(),previous.end(),[&](auto at){return s.content.definition->meshes[at].type==mesh.type;});
            auto chosen=view ? system_lod(*s.content.definition,mesh.type,pixels,old==previous.end() ? std::nullopt : std::optional{*old}) : i;
            if(hold && old!=previous.end() && s.content.definition->meshes[chosen].lod>s.content.definition->meshes[*old].lod)chosen=*old;
            actor.system_parts.push_back(chosen);
        }
        actor.quality_initialized=true;
        // Apply all commands before the final snapshot, preserving intermediate restarts/stops.
        for(const auto& command:changes.commands) if(command.id==input->id && command.lifetime==input->lifetime && command.animations)
            actor.timeline.apply(*command.animations,command.revision,motion_time(double(command.time_us)*1e-6));
        if(input->animations && actor.last_animation!=input->animations) {
            actor.timeline.apply(*input->animations,input->state_revision,motion_time(double(s.input->time_us)*1e-6));actor.last_animation=input->animations;
        }
        if(actor.self_hud && actor.preview_animation!=s.preview_animation) {
            Animations preview;
            if(s.preview_animation) preview.playing.push_back({*s.preview_animation,1});
            actor.preview_timeline.apply(preview,++actor.preview_revision,actor.target);
            actor.preview_animation=s.preview_animation;
        }
        if(actor.self_hud && s.preview_animation) {
            const auto id=*s.preview_animation;
            const auto live=[&](const MotionTimeline& timeline) {
                return std::any_of(timeline.instances().begin(),timeline.instances().end(),[&](const auto& m){return m.id==id && !m.stopped;});
            };
            // Held after it ended: it starts again, to be held anywhere along it.
            if(s.preview_hold && !live(actor.timeline) && !live(actor.preview_timeline)) {
                Animations none,preview;preview.playing.push_back({id,1});
                actor.preview_timeline.apply(none,++actor.preview_revision,actor.target);
                actor.preview_timeline.apply(preview,++actor.preview_revision,actor.target);
            }
            if(s.preview_resume) {
                actor.timeline.retime(id,actor.target-*s.preview_resume);actor.preview_timeline.retime(id,actor.target-*s.preview_resume);
                s.preview_resume.reset();
            }
        }
        require(target+1e-9>=double(s.input->time_us)*1e-6,"Avatar target precedes input");
        // Clips are small and gate the pose; keep them just ahead of the avatar's meshes.
        const auto clip_priority=actor.player ? streaming::self_priority : std::min(100,streaming::projected_priority(pixels,actor.visible)+10);
        const auto want_clip=[&](const session::Uuid& id) {
            auto [at,inserted]=clip_ids.try_emplace(id,clip_priority);if(!inserted)at->second=std::max(at->second,clip_priority);
        };
        for(const auto& motion:actor.timeline.instances())if(!motion.expression)want_clip(motion.id);
        for(const auto& motion:actor.preview_timeline.instances())if(!motion.expression)want_clip(motion.id);
        const bool same_inputs=actor.gathered_input && same_attachments(*actor.gathered_input,*input) &&
            actor.gathered_input->root->description.local_id==input->root->description.local_id;
        if(!same_inputs) {
            actor.hud_root=input->root;actor.hud_sources=input->attachments;actor.hud_parts.clear();actor.animesh_parts.clear();
            for(const auto& object:input->attachments) {
                actor.hud_parts.push_back(hud_attachment(*s.content.definition,*input,*object));
                // Animesh is animated on its own skeleton. Skinning it to the wearer (and
                // applying its joint overrides there) deforms the wearer, so withhold it.
                const auto* root=attachment_root(*input,*object);
                actor.animesh_parts.push_back(root && root->description.shape.animated);
            }
        }
        if(!input->control)s.stats.animesh_excluded+=std::size_t(std::count(actor.animesh_parts.begin(),actor.animesh_parts.end(),true));
        const auto mesh_priority=actor.player ? streaming::self_priority : streaming::projected_priority(pixels,actor.visible);
        if(same_inputs && actor.gathered_detail==actor.mesh_detail && actor.gathered_hud==actor.self_hud) {
            ++s.stats.inputs_reused;
            if(actor.gathered_priority!=mesh_priority)for(const auto& [entry,hud_part]:actor.mesh_requests) {
                entry->users[&actor]=hud_part ? streaming::self_priority : mesh_priority;entry->priority_dirty=true;
            }
            actor.gathered_priority=mesh_priority;
            continue;
        }
        ++s.stats.inputs_rebuilt;
        actor.release_inputs();actor.assets_dirty=true;actor.inputs_complete=false;
        actor.gathered_input=input;actor.gathered_detail=actor.mesh_detail;actor.gathered_hud=actor.self_hud;actor.gathered_priority=mesh_priority;
        for(std::size_t attachment=0;attachment<input->attachments.size();++attachment) {
            const auto& object=input->attachments[attachment];
            const auto hud_part=actor.hud_parts[attachment];if(hud_part && !actor.self_hud)continue;
            actor.attachments.push_back({object,{},{},0,hud_part});actor.attachments.back().animesh=actor.animesh_parts[attachment];
            if(!object->description.shape.sculpt || (object->description.shape.sculpt_type&7)<5)continue;
            const auto priority=hud_part ? streaming::self_priority : mesh_priority;
            const MeshKey key{object->description.asset_id,hud_part ? 3 : actor.mesh_detail};
            auto [at,inserted]=s.meshes.try_emplace(key);auto& entry=at->second;
            actor.attachments.back().request=&entry;
            if(inserted) {entry.requested_lod=key.lod;entry.handle=assets.request_mesh(key.id,{priority,key.lod,true});}
            auto [use,first]=entry.users.try_emplace(&actor,priority);
            if(first)actor.mesh_requests.emplace_back(&entry,hud_part);
            else {
                use->second=std::max(use->second,priority);
                if(hud_part)for(auto& request:actor.mesh_requests)if(request.first==&entry)request.second=true;
            }
            entry.priority_dirty=true;
        }
    }
    const auto demand_time=std::chrono::steady_clock::now();
    // Requests no avatar uses and prepared meshes that have gone are looked for on one frame in eight: each is a
    // walk of every mesh the crowd wears (and, for the prepared ones, of their control blocks), and the two took
    // most of a millisecond of every frame at 73 avatars. What they free waits for half a second anyway.
    const bool sweep=(++s.mesh_sweep&7)==0;
    if(sweep)std::erase_if(s.meshes,[&](const auto& e) {
        if(!e.second.users.empty() || demand_time<e.second.keep_until)return false;
        if(demand_time-e.second.last_demand>std::chrono::milliseconds(500))return true;
        // At most four LOD entries share a UUID. A detached UUID has no demand
        // this frame; an alternate LOD keeps its existing grace period.
        for(auto interest=s.meshes.lower_bound(MeshKey{e.first.id,0});interest!=s.meshes.end() && interest->first.id==e.first.id;++interest)
            if(!interest->second.users.empty())return false;
        return true;
    });
    std::erase_if(s.clips,[&](const auto& e){return !clip_ids.contains(e.first);});
    if(sweep)std::erase_if(s.prepared_meshes,[](const auto& e){return e.second.expired();});
    // Shadow copies (PreparedMesh::prepare_shadow) are made two at a time, the most wanted first: a crowd arriving
    // brings thousands of rigged meshes, each some milliseconds to simplify.
    std::erase_if(s.shadow_tasks,[](auto& task){return task.wait_for(std::chrono::seconds(0))==std::future_status::ready;});
    std::vector<std::pair<int,std::shared_ptr<PreparedMesh>>> shadow_wanted;
    for(auto& [key,entry]:s.meshes) {
        if(entry.users.empty())continue;
        if(entry.priority_dirty) {
            entry.priority=0;
            for(const auto& [actor,priority]:entry.users)entry.priority=std::max(entry.priority,priority);
            entry.handle.set_priority(entry.priority);entry.priority_dirty=false;
        }
        const auto priority=entry.priority;
        entry.last_demand=demand_time;
        if(entry.ready) {
            auto& mesh=*entry.ready;
            if(!entry.shadow_seen && mesh.done.load(std::memory_order_acquire) && mesh.geometry) {
                if(mesh.shadow_done.load(std::memory_order_acquire)) {
                    entry.shadow_seen=true;if(mesh.shadow)for(const auto& [actor,priority]:entry.users)actor->assets_dirty=true;
                } else if(!mesh.shadow_started.load(std::memory_order_relaxed))shadow_wanted.emplace_back(priority,entry.ready);
            }
            continue;
        }
        if(entry.preparing) {
            if(!entry.preparing->done.load(std::memory_order_acquire))continue;
            entry.prepared.get();entry.prepared={};entry.ready=std::move(entry.preparing);entry.preparing.reset();
            for(const auto& [actor,priority]:entry.users)actor->assets_dirty=true;
            continue;
        }
        const auto value=entry.handle.snapshot();entry.status=value.status();
        if(entry.status.final() && value.mesh) {
            require(value.lod<4,"Invalid decoded avatar mesh LOD");
            auto& shared=s.prepared_meshes[{key.id,value.lod}];entry.ready=shared.lock();
            if(!entry.ready) {
                entry.ready=std::make_shared<PreparedMesh>();entry.ready->asset=value;
                // An immutable asset/LOD keeps its GPU identity across demand changes.
                entry.ready->key="avatar-mesh:";
                entry.ready->key.append(reinterpret_cast<const char*>(key.id.data()),key.id.size());
                entry.ready->key.push_back(char(value.lod));shared=entry.ready;
            }
            entry.handle={};
            if(s.async_prepare && !entry.ready->done.load(std::memory_order_acquire)) {
                // A failure is kept in the mesh and thrown again to the avatar that then prepares it, as before.
                entry.preparing=std::move(entry.ready);entry.ready.reset();
                entry.prepared=std::async(std::launch::async,[mesh=entry.preparing,definition=s.content.definition] {
                    try {mesh->prepare(*definition);} catch(...) {}
                });
                continue;
            }
            for(const auto& [actor,priority]:entry.users)actor->assets_dirty=true;
        } else if(entry.status.failure==streaming::Failure::context_reset || (!entry.handle && entry.status.needs_poll())) {
            // The request went, not the mesh: it was the asset service's before a reset, or was turned away (too many
            // interests at once). Ask again for the same LOD. Until 2026-12-09 this was taken for a failed mesh, which
            // moved a lower LOD up one and left LOD 3, where the player's avatar always is, with nothing.
            if(demand_time>=entry.ask_again) {
                entry.handle=assets.request_mesh(key.id,{priority,entry.requested_lod,true});entry.status={};
                entry.ask_again=demand_time+std::chrono::milliseconds(250);
            }
        } else if(!entry.status.needs_poll() && entry.requested_lod<3) {
            entry.handle=assets.request_mesh(key.id,{priority,++entry.requested_lod,true});entry.status={};
        }
    }
    std::stable_sort(shadow_wanted.begin(),shadow_wanted.end(),[](const auto& a,const auto& b){return a.first>b.first;});
    for(auto& [priority,mesh]:shadow_wanted) {
        if(s.shadow_tasks.size()>=2)break;
        if(mesh->shadow_started.exchange(true))continue;
        s.shadow_tasks.push_back(std::async(std::launch::async,[mesh]{mesh->prepare_shadow();}));
    }
    for(const auto& [id,clip_priority]:clip_ids) {
        auto [at,inserted]=s.clips.try_emplace(id);auto& entry=at->second;
        if(inserted) entry.handle=assets.request_animation(id,clip_priority);
        else entry.handle.set_priority(clip_priority);
        if(entry.ready) continue;
        const auto value=entry.handle.snapshot();entry.status=value.status();
        if(entry.status.final() && value.clip) {
            try {entry.ready=std::make_shared<ResolvedClip>(resolve_clip(s.content.definition->skeleton,value.clip));}
            catch(const std::exception&) {entry.status={streaming::Phase::failed,streaming::Failure::invalid};}
            entry.handle={};
        }
    }
    for(auto& [id,owned]:s.actors) {
        auto& actor=*owned;const auto& input=*actor.input;
        actor.complete=false;
        if(input.attachments.size()>worn_limit(actor.player) || !input.root || !input.pose || !input.appearance) continue;
        actor.motions=actor.timeline.instances();
        std::uint64_t server_order=0;
        for(const auto& motion:actor.motions) server_order=std::max(server_order,motion.order);
        for(auto preview:actor.preview_timeline.instances()) {
            if(std::none_of(actor.motions.begin(),actor.motions.end(),[&](const auto& motion){return motion.id==preview.id && !motion.stopped;})) {
                preview.order+=server_order;
                actor.motions.push_back(std::move(preview));
            }
        }
        for(auto& motion:actor.motions) {
            if(motion.expression)continue;
            const auto& clip=s.clips.at(motion.id);
            if(clip.ready) {motion.content=clip.ready;actor.timeline.install(motion.id,clip.ready);actor.preview_timeline.install(motion.id,clip.ready);}
            else if(clip.status.needs_poll()) ++actor.stats.clips_pending;
            else ++actor.stats.clips_failed;
        }
        if(actor.self_hud && s.preview_animation) {
            const auto id=*s.preview_animation;
            if(s.preview_hold)std::erase_if(actor.motions,[&](const auto& m){return m.id==id && m.stopped;});
            for(auto& motion:actor.motions) {
                if(motion.id!=id || motion.stopped || !motion.content)continue;
                const auto& clip=motion.content->clip;
                if(s.preview_hold)motion.held=std::clamp(*s.preview_hold,0.f,clip->duration);
                const float phase=motion.held ? *motion.held : actor.target>=motion.started ? motion_time(*clip,motion.started,{},actor.target).phase : 0.f;
                if(s.keys_clip!=clip) {
                    std::vector<float> keys;
                    for(const auto& track:clip->tracks) {
                        for(const auto& key:track.rotations)keys.push_back(key.time);
                        for(const auto& key:track.positions)keys.push_back(key.time);
                    }
                    std::sort(keys.begin(),keys.end());
                    keys.erase(std::unique(keys.begin(),keys.end(),[](float a,float b){return b-a<1e-3f;}),keys.end());
                    s.keys_clip=clip;s.keys=std::make_shared<const std::vector<float>>(std::move(keys));
                }
                s.preview_progress=PreviewProgress{phase,clip->duration,bool(motion.held),s.keys};
                break;
            }
        }
        // The wire history retains its full bound; the built-in channel gets its own slot.
        actor.motions.push_back({{},0,0,actor.born,{},s.pelvis});
        actor.assets_checked=actor.assets_dirty || !actor.inputs_complete;
        if(actor.assets_checked) {
        auto& input_stats=actor.asset_stats;input_stats={};
        std::set<session::Uuid> sculpt_ids;
        // A mesh's rank orders its skin's overrides among this avatar's own (apply_skin_overrides): its place among
        // the ids this avatar wears. It was its place among every avatar's, so each mesh that arrived or left
        // moved the rank of all after it and every avatar wearing one of those rebuilt its parts: a crowd
        // arriving rebuilt everyone present, over and over (2026-12-06).
        std::vector<session::Uuid> worn_ids;
        for(const auto& worn:actor.attachments)if(worn.request)worn_ids.push_back(worn.object->description.asset_id);
        std::sort(worn_ids.begin(),worn_ids.end());worn_ids.erase(std::unique(worn_ids.begin(),worn_ids.end()),worn_ids.end());
        std::map<std::uint32_t,const Part*> previous_parts;
        bool indexed_parts=false;
        for(auto& item:actor.attachments) {
            const auto& object=item.object;
            const auto detail=item.hud ? 3 : actor.mesh_detail;
            const auto& description=object->description;
            if(description.shape.sculpt) {
                const auto type=description.shape.sculpt_type&7;
                if(type==5 || type==6) {
                    const auto& mesh=*item.request;item.mesh=mesh.ready;
                    // A shadow's copy that is not made yet holds nothing up: the part casts its own until it is.
                    item.shadow=item.mesh && item.mesh->shadow_done.load(std::memory_order_acquire) ? item.mesh->shadow : nullptr;
                    item.rank=description.asset_order ? description.asset_order :
                        unsigned(std::lower_bound(worn_ids.begin(),worn_ids.end(),description.asset_id)-worn_ids.begin())+1;
                    ++input_stats.requested_lods[detail];
                    if(!item.mesh) {
                        if(!indexed_parts) {
                            for(const auto& part:actor.parts)if(part.object)previous_parts.emplace(part.object->description.local_id,&part);
                            indexed_parts=true;
                        }
                        const auto old=previous_parts.find(object->description.local_id);
                        if(old!=previous_parts.end() && same_geometry(*old->second->object,*object))item.mesh=old->second->mesh;
                        ++input_stats.lod_pending;
                    }
                    if(item.mesh) {++input_stats.resident_lods[item.mesh->asset.lod];input_stats.lod_fallbacks+=item.mesh->asset.lod!=detail;}
                    if(!mesh.ready) {if(mesh.status.needs_poll()) ++input_stats.pending;else ++input_stats.failed;}
                } else if(type>=1 && type<=4) {
                    sculpt_ids.insert(description.asset_id);auto [at,inserted]=actor.sculpts.try_emplace(description.asset_id);auto& sculpt=at->second;
                    if(inserted) sculpt.handle=assets.request_texture(description.asset_id,{actor.player ? streaming::self_priority : 70,2048,texture::Sampling::exact});
                    if(!sculpt.ready) {const auto value=sculpt.handle.snapshot();sculpt.status=value.status();if(sculpt.status.final()) sculpt.ready=value.image;}
                    item.sculpt=sculpt.ready;
                    if(!sculpt.ready) {if(sculpt.status.needs_poll()) ++input_stats.pending;else ++input_stats.failed;}
                }
            }
        }
        std::erase_if(actor.sculpts,[&](const auto& e){return !sculpt_ids.contains(e.first);});
        actor.assets_dirty=false;actor.inputs_complete=!input_stats.pending && !input_stats.failed && !input_stats.lod_pending;
        }
        actor.stats.pending+=actor.asset_stats.pending;actor.stats.failed+=actor.asset_stats.failed;
        s.stats.lod_pending+=actor.asset_stats.lod_pending;s.stats.lod_fallbacks+=actor.asset_stats.lod_fallbacks;
        for(unsigned lod=0;lod<4;++lod) {
            s.stats.requested_lods[lod]+=actor.asset_stats.requested_lods[lod];
            s.stats.resident_lods[lod]+=actor.asset_stats.resident_lods[lod];
        }
        for(unsigned slot=0;slot<actor.bakes.size();++slot) {
            auto& bake=actor.bakes[slot];const auto source=baked_image(input.appearance->textures ? &*input.appearance->textures : nullptr,BakeSlot(slot));
            if(bake.image!=source.image) {bake={};bake.image=source.image;}
            if(!actor.mask_needed[slot]) {bake.handle={};bake.incoming.reset();bake.mask.reset();bake.consumed=false;continue;}
            if(source.kind!=ImageKind::baked || bake.consumed) continue;
            if(!bake.handle) bake.handle=assets.request_baked_texture(input.preview ? input.preview_of : input.id,source.image,BakeSlot(slot),{actor.player ? streaming::self_priority : 90,2048,texture::Sampling::exact});
            const auto value=bake.handle.snapshot();bake.status=value.status();
            if(bake.status.final()) bake.incoming=value.image;
        }
        s.jobs.push_back({&actor,Actor::run});
    }
    s.parallel=bool(s.pool) && s.forced_workers && !s.jobs.empty();
    if(s.automatic) {
        s.costs.clear();for(const auto& job:s.jobs)s.costs.push_back(static_cast<Actor*>(job.state)->estimated_ms);
        schedule_avatars(s.costs,s.cores,unsigned(assets.stats().decoding)+s.background_workers,s.last_workers,s.schedule);
        s.stats.estimated_ms=s.schedule.estimated_ms;s.parallel=s.pool && s.schedule.workers;
        if(s.parallel) {
            s.ordered_jobs.clear();for(const auto index:s.schedule.order)s.ordered_jobs.push_back(s.jobs[index]);
            s.batches.clear();s.batches.reserve(s.schedule.offsets.size());s.dispatch.clear();
            for(unsigned i=1;i<s.schedule.offsets.size();++i) {
                const auto first=s.schedule.offsets[i-1],last=s.schedule.offsets[i];
                s.batches.push_back({std::span<const PoseJob>(s.ordered_jobs).subspan(first,last-first)});
                s.dispatch.push_back({&s.batches.back(),State::Batch::run});
            }
        }
    }
    s.running=true;
    s.stats.gather_ms=elapsed(started);
    if(s.parallel) require(s.pool->begin(s.automatic ? std::span<const PoseJob>(s.dispatch) : std::span<const PoseJob>(s.jobs),s.automatic ? s.schedule.workers : s.forced_workers),"Avatar worker dispatch rejected");
    else {
        const auto evaluation=Clock::now();
        for(const auto& job:s.jobs) job.run(job.state,{});
        s.stats.work.jobs=unsigned(s.jobs.size());s.stats.work.coordinator_ms=elapsed(evaluation);
    }
}
const AvatarRenderFrame& AvatarFrameCoordinator::finish(std::shared_ptr<const AvatarFrame> latest) {
    return finish([latest=std::move(latest)]{return latest;});
}
const AvatarRenderFrame& AvatarFrameCoordinator::finish(const std::function<std::shared_ptr<const AvatarFrame>()>& observe,bool retained_groups) {
    auto& s=*state_;require(s.running,"Avatar frame was not dispatched");
    if(s.parallel) {
        const auto latest=observe();
        if(!latest || latest->failed || latest->epoch!=s.epoch || latest->generation!=s.generation) s.pool->cancel();
        s.stats.work=s.pool->wait(true);
    }
    s.last_workers=s.stats.work.workers;
    const auto publication=Clock::now();
    const auto latest=observe();
    s.running=false;s.frame.epoch=s.epoch;s.frame.generation=s.generation;s.frame.target=s.target;s.frame.preview_progress=s.preview_progress;
    s.frame.head_drops.clear();s.frame.finished_animations.clear();s.frame.look_targets.clear();s.frame.nameplates.clear();s.frame.revisions.clear();
    s.frame.groups.clear();s.frame.emitters.clear();s.frame.previews.clear();s.frame.self_head.reset();s.frame.self_pelvis_to_foot.reset();s.frame.self_skeleton.reset();
    std::size_t published=0;
    const auto publish=[&](const AvatarDraw& draw) {
        if(published==s.frame.draws.size())s.frame.draws.emplace_back();
        auto& slot=s.frame.draws[published++];
        if(slot.content!=draw.content)slot.content=draw.content;
        slot.pose=draw.pose;slot.skin=draw.skin;
        slot.root=draw.root;slot.self=draw.self;slot.preview=draw.preview;
    };
    const bool valid=latest && !latest->failed && latest->epoch==s.epoch && latest->generation==s.generation;
    if(!valid && s.background_pool)s.background_pool->cancel();
    s.held.clear();
    for(auto& [id,owned]:s.actors) {
        auto& actor=*owned;
        for(auto& bake:actor.bakes) {bake.incoming.reset();if(bake.consumed) bake.handle={};}
        const auto& a=actor.stats;
        const auto measured=a.preparation_ms+a.render_records_ms+a.pose.animation_ms+a.pose.hierarchy_ms+a.pose.palette_ms+a.pose.bounds_ms+a.pose.attachment_ms+a.pose.procedural_ms;
        if(actor.complete && measured>0)actor.estimated_ms=.75*actor.estimated_ms+.25*measured;
        if(!actor.error.empty() && s.stats.error.empty()) s.stats.error=actor.error;
        s.stats.pending+=a.pending;s.stats.failed+=a.failed;s.stats.clips_pending+=a.clips_pending;s.stats.clips_failed+=a.clips_failed;
        s.stats.components+=a.components;s.stats.rigged+=a.rigged;s.stats.body+=a.body;s.stats.rigid+=a.rigid;
        s.stats.poses_reused+=a.poses_reused;
        s.stats.async_published+=a.async_published;s.stats.async_discarded+=a.async_discarded;
        s.stats.masks_pending+=a.masks_pending;s.stats.unsupported+=a.unsupported;
        s.stats.joints+=a.joints;s.stats.bindings+=a.bindings;s.stats.tracks_sampled+=a.tracks_sampled;
        s.stats.vertices+=a.vertices;s.stats.triangles+=a.triangles;s.stats.sections+=a.sections;
        s.stats.preparation_ms+=a.preparation_ms;s.stats.render_records_ms+=a.render_records_ms;
        s.stats.pose.animation_ms+=a.pose.animation_ms;s.stats.pose.hierarchy_ms+=a.pose.hierarchy_ms;
        s.stats.pose.procedural_ms+=a.pose.procedural_ms;
        s.stats.constraints_applied+=a.constraints_applied;s.stats.constraints_pending+=a.constraints_pending;s.stats.constraints_masked+=a.constraints_masked;
        s.stats.pose.palette_ms+=a.pose.palette_ms;s.stats.pose.bounds_ms+=a.pose.bounds_ms;s.stats.pose.attachment_ms+=a.pose.attachment_ms;
        const auto* current=valid ? latest->find(id) : nullptr;
        if (current && !current->control && !current->preview && current->lifetime==actor.lifetime && current->root && current->pose) {
            const bool evaluated=actor.complete && actor.input && actor.input->root && actor.input->pose &&
                current->root->description.parent_id==actor.input->root->description.parent_id && current->root->parent_lifetime==actor.input->root->parent_lifetime;
            const auto physical=evaluated ? (actor.input->motion.valid ? evaluate_root(actor.input->motion,actor.root_target,actor.world_target) : *actor.input->pose) : *current->pose;
            auto point=XMVectorSet(physical.position[0],physical.position[1],physical.position[2],0);
            if (evaluated && actor.nameplate_offset) point+=XMVector3Rotate(XMLoadFloat3(&*actor.nameplate_offset),XMVectorSet(physical.rotation[0],physical.rotation[1],physical.rotation[2],physical.rotation[3]));
            else point+=XMVectorSet(0,0,std::max(.8f,current->root->description.scale[2]*.5f),0);
            point+=XMVectorSet(0,0,.3f,0);
            NameplateAnchor anchor;anchor.id=id;XMStoreFloat3(&anchor.position,point);
            if (const auto& name=current->root->description.avatar_name) {anchor.first=name->first;anchor.last=name->last;anchor.title=name->title;}
            s.frame.nameplates.push_back(std::move(anchor));
        }
        if(current && !current->control && !current->preview && current->lifetime==actor.lifetime) {
            std::string reason;
            const auto count=[&](std::size_t n,const char* what){if(n)reason+=(reason.empty() ? "" : ", ")+std::to_string(n)+" "+what;};
            if(!current->root || !current->pose) reason="No position: "+(current->unplaced.empty() ? std::string("no root pose") : current->unplaced);
            else if(!current->appearance) reason="Appearance not received";
            else if(current->attachments.size()>worn_limit(actor.player)) reason="Too many attachments ("+std::to_string(current->attachments.size())+")";
            // stats.failed also counts worn meshes and sculpts that failed to load, which leave the rest drawn.
            else if(!actor.error.empty()) reason="Failed: "+actor.error;
            else if(!actor.complete) {
                count(a.pending,"assets pending");count(a.failed,"assets failed");count(a.masks_pending,"masks pending");count(a.clips_pending,"clips pending");
                reason="Not evaluated"+(reason.empty() ? std::string() : " ("+reason+")");
            } else if(!actor.input || !actor.input->root || current->root->description.parent_id!=actor.input->root->description.parent_id ||
                      current->root->parent_lifetime!=actor.input->root->parent_lifetime) reason="Seat changed since its last pose";
            else if(actor.draws.empty()) {count(a.failed,"assets failed");count(a.unsupported,"unsupported attachments");reason="Nothing to draw"+(reason.empty() ? std::string() : " ("+reason+")");}
            if(!reason.empty()) {
                std::string name;
                if(current->root)if(const auto& n=current->root->description.avatar_name)name=n->first+(n->last.empty() || n->last=="Resident" ? "" : " "+n->last);
                s.held.push_back({id,std::move(name),std::move(reason)});
            }
        }
        if(!actor.complete || !current || current->lifetime!=actor.lifetime || !current->root || !current->pose || !current->appearance) {
            actor.timeline.prune(actor.target);++s.stats.rejected;continue;
        }
        // A sit or stand changes the root's parent before the actor is re-posed: keep drawing its last pose so the scene does not
        // retire and reinstall the avatar's meshes, textures and skin for the frames in between.
        const bool seat_stale=current->root->description.parent_id!=actor.input->root->description.parent_id || current->root->parent_lifetime!=actor.input->root->parent_lifetime;
        if(seat_stale && actor.draws.empty()) {actor.timeline.prune(actor.target);++s.stats.rejected;continue;}
        const bool unchanged=seat_stale || current==actor.input.get() || same_render_content(*current,*actor.input);
        const bool settled=unchanged && !seat_stale && !a.pending && !a.failed && !a.masks_pending && !a.clips_pending && !a.clips_failed;
        if(actor.preview) {
            // Only drawn into its picture: no nameplate, particles, look target or finished animations.
            if(actor.preview_point)s.frame.previews.push_back({id,actor.serial<<32,settled,*actor.preview_point,actor.preview_rotation});
            (void)actor.timeline.take_finished(actor.target);
        } else {
        s.frame.head_drops[id]=actor.evaluated[actor.slot].head_drop;
        if(actor.self_hud && actor.self_head)s.frame.self_head=actor.self_head;
        if(actor.self_hud && actor.pelvis_to_foot>0)s.frame.self_pelvis_to_foot=actor.pelvis_to_foot;
        if(actor.self_hud && actor.publish_skeleton)s.frame.self_skeleton=actor.self_skeleton;
        s.frame.emitters.insert(s.frame.emitters.end(),actor.emitters.begin(),actor.emitters.end());
        if(actor.look_target && current->look==actor.input->look)
            s.frame.look_targets.push_back({id,*actor.look_target});
        }
        for(const auto& animation:actor.preview ? std::vector<Animation>{} : actor.timeline.take_finished(actor.target))
            if(current->animations && std::any_of(current->animations->playing.begin(),current->animations->playing.end(),
                [&](const auto& playing){return playing.id==animation.id && playing.sequence==animation.sequence;}))
                s.frame.finished_animations.emplace_back(id,animation);
        // Workers and completion notifications observe history before it retires.
        actor.timeline.prune(actor.target);actor.preview_timeline.prune(actor.target);
        if(settled) ++s.stats.ready;
        if(unchanged) {
            s.frame.revisions[actor.serial<<32]=actor.draw_revision;
            if(retained_groups)s.frame.groups.push_back({actor.serial<<32,actor.draw_revision,actor.draws});
            else for(const auto& draw:actor.draws)publish(draw);
            continue;
        }
        // Arrivals do not remove existing components. Keep each completed geometry/
        // palette pair until its next evaluation, but apply current materials and hides.
        actor.publication.clear();
        std::vector<std::shared_ptr<const world::Object>> objects(actor.parts.size());std::array<bool,11> hidden{};
        for(unsigned i=0;i<actor.parts.size();++i) {
            const auto& part=actor.parts[i];if(!part.object) continue;
            auto& object=objects[i];object=current_attachment(*actor.input,*current,*part.object);
            if(!object || !object->description.appearance || part.hud) continue;
            const auto faces=std::max(std::size_t(1),part.rigid->sections.size());
            for(unsigned face=0;face<faces;++face)
                if(const auto slot=bake_slot(object->description.appearance->face(face).texture)) hidden[unsigned(*slot)]=true;
        }
        for(unsigned i=0;i<actor.parts.size();++i) {
            auto& part=actor.parts[i];
            if(part.object) {if(!objects[i]) continue;}
            else {
                const auto slot=*body_slot(s.content.definition->meshes[part.system].type);
                const auto source=baked_image(current->appearance->textures ? &*current->appearance->textures : nullptr,slot);
                if(hidden[unsigned(slot)] || source.kind==ImageKind::invisible || source.kind==ImageKind::absent) continue;
            }
            actor.update_content(part,*current,objects[i]);
            auto draw=actor.draws[i];draw.content=part.content;
            if(retained_groups)actor.publication.push_back(std::move(draw));else publish(draw);
            if(part.shadow_draw<actor.draws.size() && part.shadow_skin && actor.shadow_copies) {
                actor.update_shadow_content(part,*current,objects[i]);
                auto shadow=actor.draws[part.shadow_draw];shadow.content=part.shadow_content;
                if(retained_groups)actor.publication.push_back(std::move(shadow));else publish(shadow);
            }
        }
        if(retained_groups)s.frame.groups.push_back({actor.serial<<32,0,actor.publication});
    }
    s.frame.draws.resize(published);
    if(valid)s.dispatch_background();
    for(const auto& [id,actor]:s.actors)s.stats.async_pending+=bool(actor->async_pose);
    s.stats.publication_ms=elapsed(publication);
    return s.frame;
}
}
