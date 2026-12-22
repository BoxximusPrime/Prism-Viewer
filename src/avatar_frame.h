#pragma once
#include "avatar_content.h"
#include "avatar_snapshot.h"
#include "avatar.h"
#include "avatar_pose.h"
#include "avatar_quality.h"
#include "avatar_physics_settings.h"
#include "world_worker.h"

namespace prism::avatar {
inline constexpr unsigned automatic_workers=UINT32_MAX;
struct HudContext {session::Uuid self{};float aspect=1;};
struct AvatarDraw {
    std::shared_ptr<const world::SceneChange> content;
    world::Pose pose;
    std::shared_ptr<const SkinPose> skin;
    world::Pose root;
    // The head as hair shading rounds hair about it (Instance::avatar_head), in region coordinates: the middle of the
    // skull, and down from it.
    DirectX::XMFLOAT3 head{},head_down{0,0,-1};
    bool self=false;
    bool preview=false; // AvatarInput::preview: drawn only into its picture
    bool own=false,animesh_object=false; // Instance::avatar_own, animesh_object
};
struct LookTarget {session::Uuid source{};DirectX::XMFLOAT3 position{};}; // Region-space target received from another viewer.
struct NameplateAnchor {session::Uuid id{};DirectX::XMFLOAT3 position{};std::string first,last,title;};
// Auto hover height from shoes (shoe_height.h). One worn attachment: a linkset root on a body point.
struct WornAttachment {
    std::uint32_t local_id=0;
    session::Uuid item{};
    std::string point;
    session::Uuid object{};      // the linkset root's id, and the region it is in, for asking the simulator about it
    std::uint64_t region=0;
    std::uint64_t scene=0;       // the root's id in the scene (what a selection of it names)
    bool operator==(const WornAttachment&) const=default;
};
struct SoleMeasurement {
    enum class Error {none,unavailable,seated,moving,detached,not_loaded,no_geometry,no_ground} error=Error::none;
    // Region heights: the attachment's lowest visible vertex with the avatar in its shaped rest pose
    // and no hover height, and the ground under the avatar.
    float sole=0,ground=0;
    float hover() const {return ground-sole;}
};
// A worn prim with a particle system and nothing drawn (its mesh or sculpt not loaded, or failed), where its
// attachment point puts it. Script particles still come from it (WorldScene::place_particle_sources).
struct WornEmitter {world::ObjectId object=0;std::uint64_t lifetime=0;world::Pose pose;};
// A picture's hidden copy of the player's avatar (AvatarInput::preview) as last evaluated: its draw
// group, whether everything it wears has loaded, and in region coordinates where its picture's joint
// stands and which way the avatar faces.
struct AvatarPreview {
    session::Uuid id{};
    SceneId group=0;
    bool ready=false;
    DirectX::XMFLOAT3 joint{};
    DirectX::XMFLOAT4 rotation{0,0,0,1};
};
// The player's avatar's eyes (midway between them) and head as last evaluated, in the frame of its drawn root (the
// root pose its motion gives): where mouselook looks from.
struct SelfHead {DirectX::XMFLOAT3 eyes{};DirectX::XMFLOAT4 rotation{0,0,0,1};};
// Pose studio (pose_studio.h): the player's avatar as last evaluated, its joints in their parents and where it stands
// (its drawn root), and whether a PoseHold held it.
struct SelfSkeleton {
    std::shared_ptr<const AvatarDefinition> definition;
    std::vector<LocalTransform> locals;
    world::Pose root;
    bool held=false;
};
struct AvatarRenderGroup {
    SceneId id=0;
    std::uint64_t revision=0;
    std::span<const AvatarDraw> draws;
};
// The animation viewer's animation on the player's avatar: where it is (seconds), how long it is, whether it is held, and
// its key times in order (the frames a nudge steps between).
struct PreviewProgress {
    float phase=0,duration=0;bool held=false;
    std::shared_ptr<const std::vector<float>> keys;
};
struct AvatarRenderFrame {
    std::uint64_t epoch=0,generation=0;
    double target=0;
    std::vector<AvatarDraw> draws;
    // Borrowed actor-owned records, valid until the coordinator's next begin().
    std::vector<AvatarRenderGroup> groups;
    std::map<SceneId,std::uint64_t> revisions;
    std::map<session::Uuid,float> head_drops;
    std::vector<std::pair<session::Uuid,Animation>> finished_animations;
    std::vector<LookTarget> look_targets;
    std::vector<NameplateAnchor> nameplates;
    std::vector<WornEmitter> emitters;
    std::vector<AvatarPreview> previews;
    std::optional<PreviewProgress> preview_progress;
    std::optional<SelfHead> self_head;
    std::optional<float> self_pelvis_to_foot; // metres, of the player's own skeleton in its shape
    // Only while asked for (set_pose_hold).
    std::shared_ptr<const SelfSkeleton> self_skeleton;
};
struct AvatarFrameStats {
    std::size_t avatars=0,ready=0,pending=0,failed=0,components=0,rigged=0,body=0,rigid=0;
    std::size_t clips_pending=0,clips_failed=0,masks_pending=0,unsupported=0,rejected=0;
    std::size_t constraints_applied=0,constraints_pending=0,constraints_masked=0;
    std::size_t joints=0,bindings=0,tracks_sampled=0,vertices=0,triangles=0,sections=0;
    std::array<std::size_t,4> requested_lods{},resident_lods{};
    std::size_t visible=0,lod_pending=0,lod_fallbacks=0;
    // Worn Animesh attachments (rigged parts render on their control avatar, not the wearer)
    // and Animesh control avatars in the frame.
    std::size_t animesh_excluded=0,control_avatars=0;
    std::size_t poses_reused=0;
    std::size_t inputs_reused=0,inputs_rebuilt=0;
    std::size_t async_jobs=0,async_pending=0,async_published=0,async_discarded=0;
    double async_worker_ms=0;
    bool adaptive=false;
    bool automatic=false;
    double estimated_ms=0;
    // Gather/publication are coordinator wall time. Actor stages are summed CPU
    // time (not elapsed frame time when workers overlap).
    double gather_ms=0,publication_ms=0,preparation_ms=0,render_records_ms=0;
    PoseTimings pose;
    WorkStats work;
    std::string error;
};
// An avatar (not Animesh) in the last finished frame with nothing drawn, and why.
struct HeldAvatar {session::Uuid id{};std::string name,reason;bool operator==(const HeldAvatar&) const=default;};
// Application owner collects immutable world/assets, dispatches, performs
// independent scenery work, then joins and validates before publication.
class AvatarFrameCoordinator {
public:
    explicit AvatarFrameCoordinator(AvatarContent,unsigned workers=0);
    ~AvatarFrameCoordinator();
    AvatarFrameCoordinator(const AvatarFrameCoordinator&)=delete;
    AvatarFrameCoordinator& operator=(const AvatarFrameCoordinator&)=delete;
    // Between frames only. Retains actor state and parks unused pool threads.
    void set_workers(unsigned);
    // Prepare rigged meshes for skinning on another thread as they arrive, not inside the frame's avatar jobs.
    void set_async_mesh_preparation(bool);
    // Between frames only. True (the default) forms every skin palette on the CPU. False
    // publishes deferred palettes: the consumer expands them from joints and bindings, and
    // bounds come from joint-space extents. See PoseEnvironment::cpu_palettes.
    void set_cpu_palettes(bool);
    // Between frames only. Finds the layers painted over each avatar's head skin (`layers`,
    // OutfitDepth::layers) and measures how open the far sides of its thin skin are against its
    // whole outfit (`openness`, SkinSettings::outfit), on a thread of its own, whenever its outfit
    // changes. Off by default; results already measured stay published while off.
    void set_skin_outfit(bool layers,bool openness);
    // Between frames only. Body physics from each avatar's Physics wearable (avatar_physics.h).
    // Worn rigged meshes cast from simplified copies (ShadowSettings::avatar_lod); off publishes none.
    void set_shadow_copies(bool);
    void set_physics(const AvatarPhysicsSettings&);
    void set_preview_animation(std::optional<session::Uuid>);
    // Between frames only. Holds the preview animation (on the player's avatar, played locally or in world) at `phase`
    // seconds; none plays it on from the phase last held.
    void set_preview_hold(std::optional<float> phase);
    void set_hover_height(const session::Uuid& self,std::optional<float> height);
    // Between frames only. Every avatar's eyes (and only its eyes) turned to that point in the region, over what its
    // animations and its own look do with them: photo mode's Eye contact. None leaves them be.
    void set_eye_contact(std::optional<DirectX::XMFLOAT3> point);
    // Between frames only. Holds one avatar's animations where they are (its pose, head, face, body physics and
    // spinning attachments stop; it still moves and turns as a whole) until another, or none, is named. They go on
    // from where they stopped. For editing something the avatar wears.
    void set_frozen(const session::Uuid& avatar);
    // Between frames only. Pose studio: the player's avatar (the HudContext's self) is held in `hold` instead of its
    // animations, and with `publish` each frame names its joints (AvatarRenderFrame::self_skeleton).
    void set_pose_hold(bool publish,std::shared_ptr<const PoseHold> hold);
    // Between frames only. Reset Skeleton: the avatar's joints forget the positions and rotations animations left on them
    // (deformers), and its body physics settles from rest; the next frame poses it afresh from its shape and what still plays.
    void reset_skeleton(const session::Uuid& avatar);
    // Between frames only, from the avatar as last evaluated: its worn attachments (HUDs left out),
    // and where one of them would stand (SoleMeasurement).
    std::vector<WornAttachment> worn_attachments(const session::Uuid& avatar) const;
    SoleMeasurement measure_sole(const session::Uuid& avatar,std::uint32_t attachment) const;
    void begin(AvatarChanges,const streaming::AssetClient&,double target,std::optional<double> root_target = {},std::optional<QualityView> view = {},std::optional<HudContext> hud = {},std::span<const SceneId> impostors = {},std::optional<std::span<const SceneId>> refreshes = {});
    const AvatarRenderFrame& finish(const std::function<std::shared_ptr<const AvatarFrame>()>& latest,bool retained_groups=false);
    const AvatarRenderFrame& finish(std::shared_ptr<const AvatarFrame> latest);
    const AvatarFrameStats& stats() const;
    // Kept from the last finish() until the next; begin() leaves it alone.
    const std::vector<HeldAvatar>& held() const;
private:
    void set_test_background_job(PoseJob);
    struct State;
    std::unique_ptr<State> state_;
};
}
