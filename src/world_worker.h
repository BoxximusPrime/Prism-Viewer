#pragma once

#include "prim_geometry.h"
#include "flexible.h"
#include "asset_streamer.h"
#include "session.h"
#include "world.h"
#include "terrain_geometry.h"
#include "hover_text.h"
#include "particle_source.h"
#include "asset_bundle.h"
#include "avatar_assets.h"
#include "avatar_snapshot.h"
#include <condition_variable>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <thread>

namespace prism::world {

struct WorldStats {
    std::size_t prims = 0, meshes = 0, sculpts = 0, avatars = 0, attachments = 0, unsupported = 0, terrain = 0;
    std::size_t input_queued = 0, output_queued = 0;
    // The worker's last finished pass: its duration (inputs, avatar frame, scene objects) and the objects it re-examined.
    double iteration_ms = 0; std::size_t dirty = 0;
    std::size_t mesh_ready = 0, mesh_pending = 0, mesh_failed = 0, output_bytes = 0;
    std::uint64_t invalid_appearance_updates = 0;
    std::uint64_t capture_post_events = 0;
    mesh::Stats assets;
    avatar::ContentStats avatar_content;
    bool failed = false;
    bool capture_done = false, capture_match = false, capture_failed = false;
};
struct SceneChange {
    enum class Type { clear, camera, object, terrain, remove, terrain_remove, primary_region, light, sculpt_request, sculpt_failed, sculpt_cancel, terrain_settings, terrain_overrides } type = Type::clear;
    std::uint64_t epoch = 0, lifetime = 0;
    SceneId id = 0;
    std::uint64_t region = 0;
    SelectionKey selection;
    SceneId selection_object=0;
    // A worn linkset root: where it sits relative to its attachment point (what MultipleObjectUpdate sends for it).
    std::optional<Pose> attachment_offset;
    session::Uuid touch_object{};
    session::CommerceTarget commerce;
    // Build mode: the linkset root's UpdateFlags for this agent, and the world position of the
    // corner of the root's region (world positions less this are region coordinates).
    std::uint32_t edit_flags=0;
    std::uint32_t own_flags=0; // this prim's own UpdateFlags (physics, phantom and temporary are per prim)
    // The linkset root's shape and what is attached to it, for the Build window.
    Shape shape;
    std::uint8_t material=0;
    session::Uuid asset_id{};
    std::optional<FlexibleParams> flexible;
    Vec3 region_origin{};
    Pose pose;
    // World prims: the linkset parent (0 for a root) and the pose relative to it (WorldScene eases both).
    SceneId parent=0; Pose local;
    Vec3 scale{1,1,1};
    Vec3 direction{1,0,0};
    std::string key;
    std::shared_ptr<const MeshData> mesh;
    std::shared_ptr<const std::vector<mesh::Influence>> influences;
    // Metres to one unit of a skinned mesh by its bind matrices (avatar::SkinGeometry::unit);
    // used when `skin` cannot say.
    float mesh_unit=1;
    std::shared_ptr<const SkinPose> skin;
    // A flexible prim (flexible.h): its mesh is skinned to its rings and `skin` is the straight pose; the scene
    // bends it each frame (WorldScene::step_flexible). It is drawn at unit scale, its size being in the mesh.
    std::optional<FlexiblePrim> flexible_prim;
    // Avatar skin: openness measured against the whole outfit (Instance::skin_open), and a bit per
    // face painted over the head's skin, which is shaded as skin (avatar::OutfitDepth::layers).
    std::shared_ptr<const SkinOpenness> skin_open;
    std::uint32_t skin_layers=0;
    session::Uuid avatar_id{};
    // Worn Animesh, drawn on its own skeleton (avatar_id is the Animesh's): the avatar wearing it.
    session::Uuid wearer{};
    std::shared_ptr<const avatar::Appearance> avatar_appearance;
    std::optional<TextureEntry> appearance;
    std::vector<PbrFace> pbr_faces;
    std::vector<material::FaceOverride> overrides;
    std::optional<Light> light;
    std::optional<Projector> projector;
    std::optional<ReflectionProbe> probe;
    // World prims only: how the prim moves until its next update (WorldScene::predict_motion).
    std::optional<MotionPrediction> motion;
    std::optional<TextureAnimation> texture_animation;
    session::Uuid sculpt_asset{};
    std::uint8_t sculpt_type=0;
    bool streamed_mesh = false;
    bool sculpt = false;
    bool hud = false;
    // Component of the player's own avatar (HUDs are always the player's).
    bool avatar_self = false;
    // Component of a hidden copy of the player's avatar that is only pictured (Instance::avatar_preview).
    bool preview = false;
    // Instance::shadow_only and shadow_proxied: a worn rigged mesh's lower level of detail for shadow maps, and the part it casts for.
    bool shadow_only = false, shadow_proxied = false;
    // Instance::avatar_head: part of the player's own head, left out of the view in mouselook.
    bool avatar_head = false;
    // Worn on any avatar's head: rigged mostly to it, or hung from one of its points. Its alpha textured faces are
    // shaded as hair (WorldScene::bind_surfaces).
    bool hair_part = false;
    std::uint32_t hud_local_id=0;
    session::Uuid hud_object{};
    session::Uuid attachment_item{};
    std::shared_ptr<const session::TerrainSettings> terrain_settings;
    std::optional<float> water_height;
    std::shared_ptr<const material::TerrainOverrides> terrain_overrides;
};

// One worker owns world state; a bounded pool generates geometry. Both handoffs are
// bounded; false from submit means the world must not be presented as complete.
class WorldWorker {
public:
    explicit WorldWorker(std::filesystem::path capture_path = {}, std::chrono::milliseconds capture_duration = std::chrono::seconds(15),
                         std::shared_ptr<capture::BundleWriter> bundle = {},bool reference_avatars=true);
    ~WorldWorker();
    WorldWorker(const WorldWorker&) = delete;
    WorldWorker& operator=(const WorldWorker&) = delete;
    void configure_assets(streaming::AssetClient assets);
    void set_view(std::array<float,3> position,float object_detail=1);
    void set_test_output_budget(std::size_t bytes) {std::lock_guard lock(mutex_);test_output_budget_=bytes;}
    bool submit(const session::Event& event);
    std::size_t input_available() const;
    bool finish_capture();
    bool submit_sculpt(std::uint64_t epoch,SceneId id,std::uint64_t lifetime,const session::Uuid& asset,
                       std::uint8_t type,std::shared_ptr<const texture::Image> image);
    std::optional<SceneChange> pop();
    bool current(std::uint64_t epoch) const;
    WorldStats stats(bool include_assets=true) const;
    avatar::AvatarChanges take_avatars() {return avatar_exchange_.take();}
    // The time (seconds, input clock) avatar roots were last evaluated at for drawing; any thread.
    void set_avatars_shown(double seconds) {avatar_exchange_.set_shown(seconds);}
    void set_self_facing(std::optional<float> yaw) {avatar_exchange_.set_self_facing(yaw);}
    std::shared_ptr<const avatar::AvatarFrame> latest_avatars() const {return avatar_exchange_.latest();}
    // Every prim's floating text; replaced as a whole whenever any of it changes.
    std::shared_ptr<const HoverTexts> hover_texts() const {std::lock_guard lock(mutex_);return hover_texts_;}
    // Every prim's particle system; replaced as a whole whenever any of them changes.
    std::shared_ptr<const ParticleSources> particle_sources() const {std::lock_guard lock(mutex_);return particle_sources_;}
    // A region's ground as last received, for finding the ground under the pointer and drawing on it; null when none.
    std::shared_ptr<const Terrain> terrain(std::uint64_t region) const {
        std::lock_guard lock(mutex_);const auto found=terrain_snapshots_.find(region);return found==terrain_snapshots_.end() ? nullptr : found->second;
    }
    // Sounds from Session::poll_sounds; placed and classified on the worker, then taken by the audio.
    void submit_sounds(std::deque<Sound> sounds);
    std::vector<SoundPlay> take_sounds() {std::lock_guard lock(mutex_);return std::exchange(sound_output_,{});}
    std::shared_ptr<const SoundPositions> sound_positions() const {std::lock_guard lock(mutex_);return sound_positions_;}
private:
    // carry: a teleport or a new login in the same run, not a logout: the player's avatar is carried into the new world.
    struct Clear {bool carry=false;};
    struct FinishCapture {};
    struct SculptReady { SceneId id=0; std::uint64_t lifetime=0; session::Uuid asset{}; std::uint8_t type=0; std::shared_ptr<const texture::Image> image; };
    using Payload = std::variant<Clear,FinishCapture,session::Region,session::Movement,TerrainPatch,session::RemovedObject,FullObject,Motion,material::OverrideUpdate,material::TerrainOverrides,avatar::Appearance,avatar::Animations,avatar::LookAt,session::SimulatorLeft,SculptReady>;
    struct Input { std::uint64_t epoch = 0, generation = 0; std::uint32_t sequence = 0; Payload payload; std::optional<std::uint64_t> time_us; std::chrono::steady_clock::time_point observed{}; std::optional<std::uint64_t> region; };
    void run(std::stop_token stop);
    bool emit(SceneChange change, std::stop_token stop);
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<Input> input_;
    struct OutputKey {
        unsigned domain=0;
        SceneId id=0;
        std::uint64_t lifetime=0;
        session::Uuid asset{};
        std::uint8_t sculpt_type=0;
        auto operator<=>(const OutputKey&) const = default;
    };
    static OutputKey output_key(const SceneChange&);
    std::list<SceneChange> output_;
    std::map<OutputKey,std::list<SceneChange>::iterator> output_index_;
    bool output_failed_=false;
    std::size_t output_bytes_ = 0;
    std::size_t sculpt_input_bytes_ = 0;
    memory::Account output_memory_{memory::Pool::world};
    std::optional<std::size_t> test_output_budget_;
    std::size_t output_budget() const {return test_output_budget_.value_or(output_memory_.limit());}
    std::uint64_t generation_ = 0, epoch_ = 0;
    std::uint64_t capture_late_inputs_ = 0;
    bool terminal_ = true, capture_requested_ = false;
    WorldStats stats_;
    std::filesystem::path capture_path_;
    std::chrono::milliseconds capture_duration_;
    std::shared_ptr<capture::BundleWriter> bundle_;
    const bool reference_avatars_;
    streaming::AssetClient assets_;
    std::shared_ptr<streaming::MeshWatch> asset_watch_;
    struct Wake {std::mutex mutex; WorldWorker* owner=nullptr;};
    std::shared_ptr<Wake> wake_=std::make_shared<Wake>();
    bool assets_changed_ = false;
    std::optional<std::array<float,3>> view_;
    float object_detail_=1;
    bool view_changed_=false;
    std::shared_ptr<const HoverTexts> hover_texts_=std::make_shared<HoverTexts>();
    std::map<std::uint64_t,std::shared_ptr<const Terrain>> terrain_snapshots_;
    std::shared_ptr<const ParticleSources> particle_sources_=std::make_shared<ParticleSources>();
    std::deque<Sound> sound_input_;
    std::vector<SoundPlay> sound_output_;
    std::shared_ptr<const SoundPositions> sound_positions_=std::make_shared<SoundPositions>();
    avatar::AvatarExchange avatar_exchange_;
    std::jthread thread_;
};

}
