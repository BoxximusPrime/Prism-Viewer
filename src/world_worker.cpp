#include "world_worker.h"
#include "asset_priority.h"
#include "io_counters.h"
#include "terrain_geometry.h"
#include "world.h"
#include "world_replay.h"
#include "sculpt_geometry.h"
#include "geometry_workers.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace prism::world {
namespace {
constexpr std::size_t input_limit = 2048, output_limit = World::object_limit*3+1024;
std::size_t bytes(const SceneChange& c) {
    return sizeof(SceneChange)+c.key.size()+(c.mesh ? c.mesh->vertices.size()*sizeof(Vertex)+c.mesh->indices.size()*sizeof(std::uint32_t)+
                    c.mesh->sections.size()*sizeof(MeshSection)+(c.mesh->morphs ? c.mesh->morphs->bytes() : 0) : 0) +
           (c.appearance ? sizeof(TextureEntry)+c.appearance->faces.size()*sizeof(TextureFace) : 0) +
           c.pbr_faces.size()*sizeof(PbrFace)+c.overrides.size()*sizeof(material::FaceOverride)+
           (c.terrain_settings ? sizeof(session::TerrainSettings) : 0)+(c.terrain_overrides ? sizeof(material::TerrainOverrides) : 0);
}
std::string shape_key(const FullObject& object) {
    // Made for every object a pass looks at. Through a string stream (its locale, its locks) this was a third of the
    // world worker's time while a region loaded; the text is the same.
    const auto& s = object.shape;
    std::string out; out.reserve(96); char text[32];
    const auto add=[&](auto value) {
        std::to_chars_result end{};
        if constexpr (std::is_floating_point_v<decltype(value)>) end=std::to_chars(text,text+sizeof text,value,std::chars_format::general,6);
        else end=std::to_chars(text,text+sizeof text,value);
        if (!out.empty()) out+=',';
        out.append(text,end.ptr);
    };
    for (const int value:{int(object.pcode),int(s.path),int(s.profile),int(s.path_begin),int(s.path_end),int(s.profile_begin),int(s.profile_end),
                          int(s.hollow),int(s.scale_x),int(s.scale_y),int(s.shear_x),int(s.shear_y),int(s.twist),int(s.twist_begin),int(s.radius),
                          int(s.taper_x),int(s.taper_y),int(s.skew),int(s.revolutions),int(s.sculpt),int(s.sculpt_type),int(s.flexible)}) add(value);
    // A flexible prim's mesh is built at its size (prim_geometry.h).
    if (flexible_shape(s)) for (const float value:object.scale) add(value);
    return out;
}
struct Mirror {
    SelectionKey selection;
    std::uint32_t edit_flags=0,own_flags=0;
    std::optional<FlexibleParams> flexible;
    std::uint8_t material=0;
    session::Uuid touch_object{};
    session::CommerceTarget commerce;
    std::uint64_t lifetime = 0;
    Shape shape;
    std::uint8_t pcode = 0;
    std::vector<PbrFace> pbr_faces;
    std::vector<material::FaceOverride> overrides;
    std::optional<Light> light;
    std::optional<Projector> projector;
    std::optional<ReflectionProbe> probe;
    std::optional<MotionPrediction> motion;
    std::optional<TextureAnimation> texture_animation;
    GeometryKind kind = GeometryKind::unsupported;
    // A flexible prim's mesh section count, for its straight skin when an update carries no mesh.
    std::size_t flexible_faces=0;
    session::Uuid asset_id{};
    mesh::State asset_state = mesh::State::unavailable;
    bool asset_registered = false;
    mesh::Assets::Handle request;
    unsigned requested_lod=3;
    bool asset_loading=false;
    // A rigged mesh in an Animesh linkset: drawn by its control avatar, not as a world object.
    bool control_rendered=false;
    std::string key;
    std::optional<TextureEntry> appearance;
    Pose pose;
    Vec3 scale{};
    bool visible = false;
    bool light_visible = false;
    std::uint64_t light_lifetime = 0;
    Pose light_pose;
    Vec3 light_scale{};
    std::optional<Light> emitted_light;
    std::optional<Projector> emitted_projector;
    std::optional<ReflectionProbe> emitted_probe;
    bool sculpt_requested = false, sculpt_failed = false;
};
struct MeshDetail { unsigned lod=3; int priority=50; };
// The level of detail a streamed mesh is asked for: its size against its distance from the view,
// holding the level it has until the ratio is well past the boundary.
MeshDetail mesh_detail(const std::array<float,3>& view,float object_detail,const Pose& pose,const Vec3& scale,unsigned requested) {
    const auto dx=pose.position[0]-view[0],dy=pose.position[1]-view[1],dz=pose.position[2]-view[2];
    const auto extent=std::max({scale[0],scale[1],scale[2]});
    const auto distance=std::sqrt(dx*dx+dy*dy+dz*dz);
    const auto ratio=object_detail*extent/std::max(.1f,distance);
    unsigned lod=ratio<.02f ? 0 : ratio<.06f ? 1 : ratio<.2f ? 2 : 3;
    constexpr float boundaries[]{.02f,.06f,.2f};
    if(lod<requested && ratio>boundaries[requested-1]*.75f) lod=requested;
    return {lod,streaming::mesh_priority(extent,distance-.5f*extent)};
}
SelectionKey selection_key(const World& world,const Object& object,std::uint64_t epoch) {
    const Object* root=&object;
    for(std::size_t depth=0;root && root->description.parent_id && depth<World::object_limit;++depth)
        root=world.find(root->parent);
    if(!root || root->description.parent_id || root->description.pcode==47)return {};
    return {root->id,root->lifetime,epoch};
}
session::Uuid touch_object(const World& world,const Object& object,const SelectionKey& selection) {
    const auto* root=world.find(selection.root);
    if(selection.root && (object.description.handles_touch || (root && root->description.handles_touch)))
        return object.description.global_id;
    return {};
}
std::uint32_t edit_flags(const World& world,const SelectionKey& selection) {
    const auto* root=world.find(selection.root);
    return root && root->lifetime==selection.lifetime ? root->description.update_flags : 0;
}
// The handle of the region `dx` regions east and `dy` north of one: a handle is its corner in metres, x above y.
std::uint64_t region_beside(std::uint64_t handle,int dx,int dy) {
    return (std::uint64_t(std::uint32_t(std::int64_t(handle>>32)+dx*256))<<32) | std::uint32_t(std::int64_t(std::uint32_t(handle))+dy*256);
}
Vec3 region_origin(const World& world,const SelectionKey& selection) {
    const auto* root=world.find(selection.root);
    return root ? world.region_offset(root->description.region) : Vec3{};
}
session::CommerceTarget commerce_target(const World& world,const Object& object,const SelectionKey& selection) {
    const auto* root=world.find(selection.root);
    if(!root || root->description.global_id==session::Uuid{} || object.description.global_id==session::Uuid{})return {};
    const auto ref=[](const Object& value) {
        const auto& d=value.description;
        return session::CommerceObject{d.region,d.local_id,d.global_id};
    };
    const auto click=object.description.click_action ? object.description.click_action : root->description.click_action;
    return {ref(object),ref(*root),click,object.description.click_action,object.description.takes_money || root->description.takes_money};
}
}

WorldWorker::WorldWorker(std::filesystem::path capture_path, std::chrono::milliseconds capture_duration,std::shared_ptr<capture::BundleWriter> bundle,bool reference_avatars)
    : capture_path_(std::move(capture_path)), capture_duration_(capture_duration), bundle_(std::move(bundle)), reference_avatars_(reference_avatars), thread_([this](std::stop_token stop) {counters::name_thread("World");
    try { run(stop); }
    catch (...) { std::lock_guard lock(mutex_); stats_.failed = true; changed_.notify_all(); }
}) {}
WorldWorker::~WorldWorker() {
    {std::lock_guard lock(wake_->mutex); wake_->owner=nullptr;}
    thread_.request_stop(); changed_.notify_all(); thread_.join(); asset_watch_.reset(); assets_={};
}

void WorldWorker::configure_assets(streaming::AssetClient assets) {
    std::lock_guard wake_lock(wake_->mutex);
    std::lock_guard lock(mutex_);
    if (assets_ || generation_ != 0) throw std::logic_error("asset client must be configured before the session");
    assets_ = std::move(assets);wake_->owner=this;
    const std::weak_ptr<Wake> weak=wake_;
    asset_watch_=assets_.watch_meshes([weak] {
        if(auto wake=weak.lock()) {std::lock_guard guard(wake->mutex);
            if(auto* owner=wake->owner) {std::lock_guard lock(owner->mutex_);owner->assets_changed_=true;owner->changed_.notify_all();}}
    });
}

void WorldWorker::set_view(std::array<float,3> position,float object_detail) {
    if(!std::all_of(position.begin(),position.end(),[](float x){return std::isfinite(x);})) return;
    std::lock_guard lock(mutex_);
    object_detail=std::isfinite(object_detail) ? std::clamp(object_detail,.5f,4.f) : 1.f;
    if(view_==position && object_detail_==object_detail) return;
    view_=position;object_detail_=object_detail;view_changed_=true;changed_.notify_all();
}

void WorldWorker::submit_sounds(std::deque<Sound> sounds) {
    if (sounds.empty()) return;
    std::unique_lock lock(mutex_);
    if (terminal_) return;
    for (auto& sound:sounds) { if (sound_input_.size()>=256) sound_input_.pop_front(); sound_input_.push_back(std::move(sound)); }
    lock.unlock(); changed_.notify_all();
}

std::size_t WorldWorker::input_available() const {
    std::lock_guard lock(mutex_);
    // Two passes' worth, not all the queue holds. Events are taken in order, so whatever waits here is ahead of the
    // next avatar movement: filled to its limit of 2048 while a region loaded, movement drew seconds late. What
    // does not fit waits in the session, where cache hits are held back for it (CircuitCallbacks::world_room).
    constexpr std::size_t ahead=256;
    return ahead-std::min(ahead,input_.size());
}
bool WorldWorker::submit(const session::Event& event) {
    if (event.teleport_error) return true;
    std::unique_lock lock(mutex_);
    if (event.generation < generation_) return true;
    const bool new_generation = event.generation > generation_;
    const bool terminal = !event.world && !event.counters && !event.capability_update &&
                          (event.state == session::State::offline || event.state == session::State::failed);
    if (new_generation || (terminal && !terminal_)) {
        generation_ = event.generation; ++epoch_; input_.clear(); output_.clear(); output_index_.clear();output_failed_=false;output_bytes_ = 0; sculpt_input_bytes_=0; stats_ = {};
        avatar_exchange_.invalidate(epoch_,generation_);
        capture_requested_=false; capture_late_inputs_=0;
        assets_changed_ = false;
        input_.push_back({epoch_,generation_,event.sequence,Clear{new_generation && !terminal}});
        terminal_ = terminal;
    }
    if (!event.world || terminal || terminal_) { lock.unlock(); changed_.notify_all(); return true; }
    std::optional<Payload> payload;
    std::visit([&](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        payload = value;
    },*event.world);
    if (!payload) return true;
    if (input_.size() >= input_limit) { stats_.failed = true; return false; }
    if (capture_requested_) ++capture_late_inputs_;
    input_.push_back({epoch_,generation_,event.sequence,std::move(*payload),event.time_us,event.observed==std::chrono::steady_clock::time_point{} ? std::chrono::steady_clock::now() : event.observed,event.region});
    lock.unlock(); changed_.notify_all(); return true;
}
bool WorldWorker::finish_capture() {
    std::unique_lock lock(mutex_);
    if (terminal_ || capture_path_.empty()) return false;
    if (capture_requested_ || stats_.capture_done) return true;
    if (input_.size()>=input_limit) return false;
    capture_requested_=true; input_.push_back({epoch_,generation_,0,FinishCapture{}});
    lock.unlock(); changed_.notify_all(); return true;
}
bool WorldWorker::submit_sculpt(std::uint64_t epoch,SceneId id,std::uint64_t lifetime,const session::Uuid& asset,
                                std::uint8_t type,std::shared_ptr<const texture::Image> image) {
    if (!image || image->rgba.size()>16*1024*1024) return false;
    std::unique_lock lock(mutex_);
    const auto limit=output_budget();
    if (epoch!=epoch_ || terminal_ || input_.size()>=input_limit || sculpt_input_bytes_>limit || texture::image_bytes(*image)>limit-sculpt_input_bytes_) return false;
    sculpt_input_bytes_+=texture::image_bytes(*image);
    input_.push_back({epoch_,generation_,0,SculptReady{id,lifetime,asset,type,std::move(image)}});
    lock.unlock(); changed_.notify_all(); return true;
}
std::optional<SceneChange> WorldWorker::pop() {
    std::lock_guard lock(mutex_);
    if (output_.empty()) return std::nullopt;
    output_index_.erase(output_key(output_.front()));
    auto item = std::move(output_.front()); output_.pop_front(); output_bytes_ -= bytes(item);
    changed_.notify_all(); return item;
}
bool WorldWorker::current(std::uint64_t epoch) const { std::lock_guard lock(mutex_); return epoch == epoch_; }
WorldStats WorldWorker::stats(bool include_assets) const {
    std::lock_guard lock(mutex_); auto result = stats_;
    if (capture_requested_) result.capture_post_events=capture_late_inputs_;
    result.input_queued = input_.size(); result.output_queued = output_.size(); result.output_bytes = output_bytes_;
    if (include_assets && assets_) result.assets = assets_.mesh_stats(); return result;
}
bool WorldWorker::emit(SceneChange change, std::stop_token stop) {
    std::lock_guard lock(mutex_);
    if (change.epoch != epoch_ || stop.stop_requested()) return false;
    if(output_failed_) return true;
    if (change.type==SceneChange::Type::terrain_remove) for (auto it=output_.begin();it!=output_.end();) {
        if (it->region==change.region && (it->type==SceneChange::Type::terrain || it->type==SceneChange::Type::terrain_settings || it->type==SceneChange::Type::terrain_overrides)) {
            output_bytes_-=bytes(*it); output_index_.erase(output_key(*it)); it=output_.erase(it);
        } else ++it;
    }
    const auto key=output_key(change);const auto found=output_index_.find(key);
    std::size_t previous_bytes=0;
    if(found!=output_index_.end()) {
        const auto& previous=*found->second;previous_bytes=bytes(previous);
        // A flexible prim's skin weights travel with its mesh: borrowing one without the other makes a skinned prim rigid.
        if(change.type==SceneChange::Type::object && previous.type==change.type && change.key==previous.key && !change.mesh) {
            change.mesh=previous.mesh;if(!change.influences)change.influences=previous.influences;
        }
    }
    const auto amount=bytes(change);
    // Existing publications must drain after a budget shrink. The soft geometry
    // watermark pauses new construction while preserving lifecycle updates.
    const auto limit=test_output_budget_.value_or(std::max(output_budget(),output_bytes_+amount));
    if((found==output_index_.end() && output_.size()>=output_limit) || output_bytes_-previous_bytes>limit || amount>limit-(output_bytes_-previous_bytes)) {
        // A stalled renderer must never stall lifecycle/animation processing. An exhausted
        // mailbox explicitly invalidates its scene until the next epoch instead of losing a deletion.
        output_.clear();output_index_.clear();output_failed_=true;stats_.failed=true;
        output_.push_back(SceneChange{SceneChange::Type::clear,epoch_});output_bytes_=bytes(output_.front());
        output_index_[output_key(output_.front())]=output_.begin();return true;
    }
    output_bytes_=output_bytes_-previous_bytes+amount;
    if(found!=output_index_.end()) *found->second=std::move(change);
    else {output_.push_back(std::move(change));output_index_.emplace(key,std::prev(output_.end()));}
    return true;
}
WorldWorker::OutputKey WorldWorker::output_key(const SceneChange& change) {
    switch(change.type) {
    case SceneChange::Type::clear:return {0};
    case SceneChange::Type::camera:return {1};
    case SceneChange::Type::terrain:return {2,change.id};
    case SceneChange::Type::object:
    case SceneChange::Type::remove:return {3,change.id,change.lifetime};
    case SceneChange::Type::light:return {4,change.id,change.lifetime};
    case SceneChange::Type::terrain_settings:return {6,change.region};
    case SceneChange::Type::terrain_overrides:return {7,change.region};
    case SceneChange::Type::terrain_remove:return {8,change.region};
    case SceneChange::Type::primary_region:return {9};
    default:return {5,change.id,change.lifetime,change.sculpt_asset,change.sculpt_type};
    }
}

void WorldWorker::run(std::stop_token stop) {
    World world; GeometryWorkers geometry_workers;
    struct Land {Terrain terrain;std::optional<std::uint32_t> sequence;bool pending=false,publish=false;};
    std::map<std::uint64_t,Land> land;
    avatar::AssetInterests avatar_assets;bool avatar_dirty=true;
    auto avatar_clock=std::chrono::steady_clock::now();std::uint64_t avatar_time=0;auto avatar_observed=avatar_clock;
    std::map<SceneId,Mirror> mirrors;
    std::unordered_set<SceneId> deferred_scene;
    std::map<session::Uuid,std::set<SceneId>> asset_dependents;
    std::set<SceneId> deferred_assets;
    struct CacheEntry { std::shared_ptr<const MeshData> mesh; std::size_t bytes; std::uint64_t used; };
    std::unordered_map<std::string,CacheEntry> cached;
    std::size_t cached_bytes = 0; std::uint64_t cache_clock = 0;
    memory::Account geometry_memory(memory::Pool::world);
    const auto trim_geometry=[&](std::size_t amount) {
        const auto limit=geometry_memory.limit();
        while(!cached.empty() && (amount>limit || cached_bytes>limit-amount || cached.size()>=limit/4096)) {
            const auto victim=std::min_element(cached.begin(),cached.end(),[](const auto& a,const auto& b){return a.second.used<b.second.used;});
            cached_bytes-=victim->second.bytes;cached.erase(victim);
        }
        geometry_memory.usage(cached_bytes);
    };
    const auto cache_geometry=[&](const std::string& key,const std::shared_ptr<const MeshData>& geometry) {
        const auto amount=geometry->vertices.size()*sizeof(Vertex)+geometry->indices.size()*sizeof(std::uint32_t);
        trim_geometry(amount);
        if(amount<=geometry_memory.limit()){cached.emplace(key,CacheEntry{geometry,amount,++cache_clock});cached_bytes+=amount;}
        geometry_memory.usage(cached_bytes);
    };
    std::vector<Input> before_region;
    bool have_region = false, terrain_pending = false;
    std::uint64_t active_epoch = 0, serial = 0, active_region = 0;
    std::uint64_t capture_region=0;
    session::Uuid self{};
    // The player's avatar carried over a teleport until the new world has a region to put it in, and how long
    // carried and adopted objects may wait to be sent again (World::carry_in, World::adopted).
    std::optional<World::Carried> carry_pending;
    std::uint64_t carry_seen=0; std::chrono::steady_clock::time_point carry_deadline{};
    // Floating text by object, republished whole when any of it changes.
    std::map<ObjectId,HoverText> texts; bool texts_changed=false; std::uint64_t text_revision=0;
    // Particle sources by object, republished the same way.
    std::map<ObjectId,ParticleSource> sources; bool sources_changed=false; std::uint64_t source_revision=0;
    // Linkset roots that move between updates, republished whole with the next avatar frame when any changes.
    LinksetMotions linksets; bool linksets_changed=false;
    auto linksets_published=std::make_shared<const LinksetMotions>();
    // A world prim's prediction as the scene is sent it: a prim of a moving linkset (its root in `linksets`) carries
    // only its own part, so neither its root's updates nor the pose they give it are a change.
    const auto scene_motion=[&](const Object& object,SceneId id,bool& linked) {
        auto motion=predicted_motion(world,object);
        const auto root=object.description.parent_id ? object.parent : id;
        linked=motion && linksets.roots.contains(root);
        if(linked) motion=linked_part(*motion);
        return motion;
    };
    // Objects playing attached sounds, and until when a sound that does not loop is followed.
    std::map<session::Uuid,std::optional<std::chrono::steady_clock::time_point>> sounding; bool sounds_cleared=false;
    std::uint64_t sound_revision=0;
    // Prims whose particle system could not be read: counted for the readout, as they have no source.
    std::unordered_set<ObjectId> unreadable_sources;
    WorldStats summary;
    std::optional<ReplayRecorder> recorder;
    bool capture_started = false, capture_finished = false;
    std::chrono::steady_clock::time_point capture_deadline{};
    const auto capture_status = [&](bool matched) {
        capture_finished = true;
        summary.capture_done = true; summary.capture_match = matched; summary.capture_failed = !matched;
        if (!capture_path_.empty()) {
            auto status_path = capture_path_; status_path += L".status.json";
            std::error_code ec;
            if (!std::filesystem::exists(status_path,ec) && !ec) {
                std::ofstream status(status_path,std::ios::binary);
                status << "{\"complete\":" << (matched ? "true" : "false") << ",\"final_state_matches\":"
                       << (matched ? "true" : "false") << ",\"records\":" << (recorder ? recorder->records() : 0) << "}\n";
                if (!status) { summary.capture_match = false; summary.capture_failed = true; }
            } else { summary.capture_match = false; summary.capture_failed = true; }
        }
    };
    const auto finish_recording = [&] {
        if (!recorder || capture_finished) return;
        bool world_failed;
        { std::lock_guard lock(mutex_); world_failed=stats_.failed || active_epoch!=epoch_; }
        bool matched=!summary.capture_failed && !world_failed && recorder->finish(world,land.at(capture_region).terrain);
        { std::lock_guard lock(mutex_); matched=matched && !stats_.failed && active_epoch==epoch_; }
        capture_status(matched); recorder.reset();
    };
    auto fail = [&] { std::lock_guard lock(mutex_); if (active_epoch == epoch_) stats_.failed = true; };
    const auto unbind = [&](SceneId id, Mirror& item) {
        deferred_assets.erase(id);
        if (!item.asset_registered) return;
        auto found = asset_dependents.find(item.asset_id);
        if (found != asset_dependents.end()) {
            found->second.erase(id);
            if (found->second.empty()) asset_dependents.erase(found);
        }
        item.request={}; item.asset_registered = false;
    };
    const auto input_time = [&](const Input& input) {
        return input.time_us.value_or(std::uint64_t(std::max<std::int64_t>(0,std::chrono::duration_cast<std::chrono::microseconds>(input.observed-avatar_clock).count())));
    };
    const auto apply = [&](const Input& input) {
        if (const auto* value=std::get_if<avatar::Appearance>(&input.payload)) return world.avatar_appearance(input.generation,*value);
        if (const auto* value=std::get_if<avatar::Animations>(&input.payload)) return world.avatar_animations(input.generation,*value);
        if (const auto* value=std::get_if<avatar::LookAt>(&input.payload)) return world.avatar_look(input.generation,*value,input_time(input));
        if (const auto* object = std::get_if<FullObject>(&input.payload)) return world.full(input.generation,*object,input_time(input));
        if (const auto* motion = std::get_if<Motion>(&input.payload)) return world.motion(input.generation,*motion,input_time(input));
        if (const auto* update=std::get_if<material::OverrideUpdate>(&input.payload)) return world.material_override(input.generation,*update);
        if (const auto* removed = std::get_if<session::RemovedObject>(&input.payload)) return world.remove(input.generation,input.sequence,input.region.value_or(active_region),removed->local_id);
        const auto handle=input.region.value_or(active_region);
        if (const auto* value=std::get_if<material::TerrainOverrides>(&input.payload)) {
            if (!material::valid_terrain_overrides(*value)) return Apply::overflow;
            SceneChange change; change.type=SceneChange::Type::terrain_overrides; change.epoch=active_epoch;
            change.region=handle;
            change.terrain_overrides=std::make_shared<const material::TerrainOverrides>(*value);
            return emit(std::move(change),stop) ? Apply::changed : Apply::overflow;
        }
        if (const auto* region=std::get_if<session::Region>(&input.payload)) {
            if (!session::valid_terrain(region->terrain) || !std::isfinite(region->water_height) || std::abs(region->water_height)>65536.f) return Apply::overflow;
            auto& state=land[handle];
            if (state.sequence && !newer(input.sequence,*state.sequence)) return Apply::ignored;
            state.sequence=input.sequence;
            if (state.terrain.configure(region->terrain)) state.pending=terrain_pending=true;
            SceneChange change; change.type=SceneChange::Type::terrain_settings; change.epoch=active_epoch;
            change.region=handle;
            change.terrain_settings=std::make_shared<const session::TerrainSettings>(region->terrain);
            if(region->water_height_known)change.water_height=region->water_height;
            return emit(std::move(change),stop) ? Apply::changed : Apply::overflow;
        }
        if (const auto* patch = std::get_if<TerrainPatch>(&input.payload)) {
            if (patch->id >= 1024 || !std::all_of(patch->heights.begin(),patch->heights.end(),
                [](float h) { return std::isfinite(h) && std::abs(h) <= 65536.f; })) return Apply::overflow;
            auto& state=land[handle];
            if (state.terrain.update(*patch,input.sequence)) {
                state.pending=terrain_pending=state.publish=true;
                // A region's edge vertices take their heights from the regions beside it (Terrain::mesh), so
                // a patch on an edge has the patches facing it there meshed again.
                const int px=patch->id>>5,py=patch->id&31;
                for (int dx=-1;dx<=1;++dx) for (int dy=-1;dy<=1;++dy) {
                    if ((!dx && !dy) || (dx<0 && px!=0) || (dx>0 && px!=15) || (dy<0 && py!=0) || (dy>0 && py!=15)) continue;
                    const auto beside=land.find(region_beside(handle,dx,dy));
                    if (beside==land.end()) continue;
                    const int x=dx<0 ? 15 : dx>0 ? 0 : px,y=dy<0 ? 15 : dy>0 ? 0 : py;
                    if (beside->second.terrain.touch(dx ? x : x-1,dy ? y : y-1,dx ? x : x+1,dy ? y : y+1)) beside->second.pending=terrain_pending=true;
                }
            }
            return Apply::changed;
        }
        return Apply::ignored;
    };
    while (!stop.stop_requested()) {
        trim_geometry(0);
        std::vector<Input> batch;
        bool asset_changes = false, view_changes=false;
        float object_detail=1;
        std::optional<std::array<float,3>> view;
        {
            std::unique_lock lock(mutex_);
            const auto wake=[&] {return !input_.empty() || !sound_input_.empty() || terrain_pending || assets_changed_ || view_changed_ ||
                (!deferred_scene.empty() && output_bytes_<=output_budget()/2);};
            if (recorder && !capture_finished)
                changed_.wait_until(lock,stop,deferred_assets.empty() && !summary.avatar_content.needs_poll ? capture_deadline : std::min(capture_deadline,std::chrono::steady_clock::now()+std::chrono::milliseconds(250)),wake);
            else if(!deferred_assets.empty() || summary.avatar_content.needs_poll) changed_.wait_for(lock,stop,std::chrono::milliseconds(250),wake);
            else changed_.wait_for(lock,stop,std::chrono::seconds(1),wake);
            if (stop.stop_requested()) break;
            asset_changes = assets_changed_; assets_changed_ = false;
            view_changes=view_changed_; view_changed_=false; view=view_;object_detail=object_detail_;
            const auto count = std::min<std::size_t>(128,input_.size()); batch.reserve(count);
            for (std::size_t i = 0; i < count; ++i) {
                if (const auto* sculpt=std::get_if<SculptReady>(&input_.front().payload)) sculpt_input_bytes_-=texture::image_bytes(*sculpt->image);
                batch.push_back(std::move(input_.front())); input_.pop_front();
            }
        }
        const auto iteration_started=std::chrono::steady_clock::now();
        std::unordered_set<SceneId> dirty;
        dirty.insert(deferred_scene.begin(),deferred_scene.end());
        // A moved view matters only to a mesh whose level of detail it changes. Marking every mesh made each
        // pass of this loop cost a full walk of the scene while the camera moved, and avatar motion waits on a pass.
        // A mesh that is not shown or still loading takes the full path, as it did before.
        if(view_changes) for(const auto& [id,item]:mirrors) if(item.asset_registered &&
            (!view || !item.visible || item.asset_loading || mesh_detail(*view,object_detail,item.pose,item.scale,item.requested_lod).lod!=item.requested_lod)) dirty.insert(id);
        if(asset_changes && asset_watch_) {
            const auto changes=asset_watch_->poll();
            for(const auto& asset:changes.ids) if(auto found=asset_dependents.find(asset);found!=asset_dependents.end())
                dirty.insert(found->second.begin(),found->second.end());
            if(changes.overflow) for(const auto& [id,item]:mirrors) if(item.asset_registered) dirty.insert(id);
        }
        dirty.insert(deferred_assets.begin(),deferred_assets.end());
        const auto mark = [&](SceneId id) { for (const auto child : world.affected(id)) dirty.insert(child); };
        const auto process = [&](const Input& input) {
            if (std::holds_alternative<session::SimulatorLeft>(input.payload)) {
                if (!input.region) return;
                if (recorder && !capture_finished && *input.region==capture_region) finish_recording();
                for (const auto id:world.remove_region(*input.region,self)) dirty.insert(id);
                if (auto old=land.find(*input.region);old!=land.end()) {
                    SceneChange change; change.type=SceneChange::Type::terrain_remove; change.epoch=active_epoch; change.region=*input.region;
                    if (!emit(std::move(change),stop)) fail();
                    land.erase(old);
                    std::lock_guard lock(mutex_);terrain_snapshots_.erase(*input.region);
                }
                avatar_dirty=true;
                return;
            }
            if (input.region && !world.add_region(*input.region)) {fail();return;}
            // The object the input names before it applies (none when it is new), and the object with its UUID (one in
            // another region moves here, World::full); `landed`, the input's object after it applies.
            std::optional<SceneId> id, old_global;
            const auto named=[&]() -> std::optional<SceneId> {
                ObjectId found=0;
                if (const auto* object = std::get_if<FullObject>(&input.payload)) found=world.object_id(object->region,object->local_id);
                else if (const auto* motion = std::get_if<Motion>(&input.payload)) found=world.object_id(motion->region,motion->local_id);
                else if (const auto* update=std::get_if<material::OverrideUpdate>(&input.payload)) found=world.object_id(update->region,update->local_id);
                else if (const auto* removed = std::get_if<session::RemovedObject>(&input.payload)) found=world.object_id(input.region.value_or(active_region),removed->local_id);
                return found ? std::optional(found) : std::nullopt;
            };
            id=named();
            if (const auto* object = std::get_if<FullObject>(&input.payload)) {
                old_global = world.find_global(object->global_id);
                if (object->region==active_region && object->appearance_invalid) ++summary.invalid_appearance_updates;
            } else if (const auto* motion = std::get_if<Motion>(&input.payload)) {
                if (motion->region==active_region && motion->appearance_invalid) ++summary.invalid_appearance_updates;
            }
            std::vector<SceneId> old_affected;
            if (id) old_affected = world.affected(*id);
            if (old_global && old_global != id) {
                auto extra = world.affected(*old_global);
                old_affected.insert(old_affected.end(),extra.begin(),extra.end());
            }
            // A linkset root's new motion: where it is drawn when the update takes over (as root_sample takes up an
            // avatar's sample: at its arrival, or later if frames were already drawn past it), and whether it moved.
            const auto settles=[&](const Object* object) {return object && !object->description.parent_id && object->description.pcode!=0x2f;};
            std::optional<Pose> drawn; bool was_moving=false; double from=0; std::uint32_t motion_before=0; std::uint64_t lifetime_before=0;
            const auto subject=id ? id : old_global; // a root crossing in keeps its id, and its step eases out too
            if (subject && (std::holds_alternative<FullObject>(input.payload) || std::holds_alternative<Motion>(input.payload)))
                if (const auto* object=world.find(*subject); settles(object)) {
                    const double t=double(input_time(input))*1e-6,shown=avatar_exchange_.shown();
                    from=shown>t ? std::min(shown,t+2.) : t; motion_before=object->motion_sequence; lifetime_before=object->lifetime;
                    const auto motion=predicted_motion(world,*object); was_moving=motion.has_value();
                    drawn=motion ? std::optional{predict(*motion,from,from)} : world.pose(*subject);
                }
            const auto result = apply(input);
            if (result == Apply::overflow) fail();
            const auto landed=named();
            // The step from there to the new path eases out (MotionPrediction::offset); four metres or more is a jump.
            if (drawn && result==Apply::changed && landed==subject)
                if (const auto* object=world.find(*subject); settles(object) && object->lifetime==lifetime_before && object->motion_sequence!=motion_before) {
                    world.settle(*subject,{},{0,0,0,1},0);
                    const auto motion=predicted_motion(world,*object);
                    const auto to=motion ? std::optional{predict(*motion,from,from)} : world.pose(*subject);
                    if ((was_moving || motion) && to) {
                        const auto& a=drawn->position;const auto& b=to->position;const auto& q=to->rotation;
                        const Vec3 offset{a[0]-b[0],a[1]-b[1],a[2]-b[2]};
                        const auto turn=multiply(drawn->rotation,{-q[0],-q[1],-q[2],q[3]});
                        const float distance2=offset[0]*offset[0]+offset[1]*offset[1]+offset[2]*offset[2];
                        const float turned2=turn[0]*turn[0]+turn[1]*turn[1]+turn[2]*turn[2];
                        if (distance2<16.f && (distance2>1e-8f || turned2>1e-10f)) world.settle(*subject,offset,turn,from);
                    }
                }
            if (recorder && !capture_finished) {
                std::visit([&](const auto& value) {
                    using T = std::decay_t<decltype(value)>;
                    if constexpr (std::is_same_v<T,FullObject> || std::is_same_v<T,Motion> || std::is_same_v<T,material::OverrideUpdate> || std::is_same_v<T,avatar::Appearance> || std::is_same_v<T,avatar::Animations> || std::is_same_v<T,avatar::LookAt>) {
                        if (value.region == capture_region && !recorder->append(session::WorldEvent{value},input.sequence,input.time_us)) summary.capture_failed = true;
                    } else if constexpr (std::is_same_v<T,TerrainPatch> || std::is_same_v<T,session::RemovedObject> || std::is_same_v<T,session::Region> || std::is_same_v<T,material::TerrainOverrides>) {
                        if (input.region.value_or(active_region)==capture_region && !recorder->append(session::WorldEvent{value},input.sequence,input.time_us)) summary.capture_failed = true;
                    }
                },input.payload);
            }
            if (result == Apply::changed) {
                if(!std::holds_alternative<TerrainPatch>(input.payload)) avatar_dirty=true;
                const auto time=input_time(input);
                if(time>=avatar_time) {avatar_time=time;avatar_observed=input.observed;}
                if(const auto* appearance=std::get_if<avatar::Appearance>(&input.payload))avatar_exchange_.appearance(world,appearance->id,time);
                if(const auto* animations=std::get_if<avatar::Animations>(&input.payload))avatar_exchange_.animations(world,animations->id,time);
                if (capture_finished) ++summary.capture_post_events;
                dirty.insert(old_affected.begin(),old_affected.end());
                if (id) mark(*id);
                if (old_global && old_global != id) mark(*old_global);
                if (landed && landed != id && landed != old_global) mark(*landed);
            }
        };
        for(std::size_t batch_at=0;batch_at<batch.size();batch_at+=4) {
            const auto batch_end=std::min(batch_at+4,batch.size());
            std::map<std::string,std::shared_ptr<const MeshData>> sculpt_results;
            std::vector<std::function<void()>> sculpt_jobs;
            for(auto i=batch_at;i<batch_end;++i) if(const auto* ready=std::get_if<SculptReady>(&batch[i].payload)) {
                std::string key("sculpt:");key.append(reinterpret_cast<const char*>(ready->asset.data()),ready->asset.size());key.push_back(char(ready->type));
                if(sculpt_results.contains(key)) continue;
                if(auto found=cached.find(key);found!=cached.end()) {sculpt_results[key]=found->second.mesh;continue;}
                auto* output=&sculpt_results[key];
                sculpt_jobs.push_back([ready,output] {if(auto mesh=make_sculpt(*ready->image,ready->type)) *output=std::make_shared<MeshData>(std::move(*mesh));});
            }
            geometry_workers.run(std::move(sculpt_jobs),stop);
            for(auto batch_i=batch_at;batch_i<batch_end;++batch_i) {
            const auto& input=batch[batch_i];
            if (!current(input.epoch)) break;
            if (const auto* clear=std::get_if<Clear>(&input.payload)) {
                if (recorder && !capture_finished) { capture_status(false); recorder.reset(); }
                carry_pending.reset();
                if (clear->carry && self!=session::Uuid{}) carry_pending=world.carry_out(self);
                active_epoch = input.epoch; world.reset(input.generation); land.clear(); {std::lock_guard lock(mutex_);terrain_snapshots_.clear();} self={}; mirrors.clear(); cached.clear(); cached_bytes = 0;geometry_memory.usage(0);
                avatar_assets.reset();avatar_dirty=true;
                avatar_clock=std::chrono::steady_clock::now();avatar_time=0;avatar_observed=avatar_clock;avatar_exchange_.reset(input.epoch,input.generation);
                asset_dependents.clear(); deferred_assets.clear();deferred_scene.clear(); texts.clear(); texts_changed=true; sources.clear(); unreadable_sources.clear(); sources_changed=true; sounding.clear(); sounds_cleared=true;
                linksets.roots.clear(); linksets_changed=true;
                before_region.clear(); have_region = false; terrain_pending = false; serial = 0;
                const bool captured = summary.capture_done, matched = summary.capture_match, capture_failed = summary.capture_failed;
                summary = {}; summary.capture_done = captured; summary.capture_match = matched; summary.capture_failed = capture_failed; dirty.clear();
                if (!emit(SceneChange{SceneChange::Type::clear,active_epoch},stop)) break;
            } else if (std::holds_alternative<FinishCapture>(input.payload)) {
                finish_recording();
            } else if (const auto* ready=std::get_if<SculptReady>(&input.payload)) {
                const auto* object=world.find(ready->id); const auto previous=mirrors.find(ready->id);
                const auto pose=world.pose(ready->id);
                const bool matches=have_region && object && previous!=mirrors.end() && previous->second.sculpt_requested &&
                    object->lifetime==ready->lifetime && object->description.asset_id==ready->asset &&
                    object->description.shape.sculpt_type==ready->type && previous->second.kind==GeometryKind::sculpt &&
                    pose && !world.avatar_ancestor(ready->id);
                if (!matches) {
                    SceneChange change; change.type=SceneChange::Type::sculpt_cancel; change.epoch=active_epoch;
                    change.id=ready->id; change.lifetime=ready->lifetime; change.sculpt_asset=ready->asset; change.sculpt_type=ready->type;
                    if (!emit(std::move(change),stop)) break;
                    if (previous!=mirrors.end() && previous->second.lifetime==ready->lifetime &&
                        previous->second.asset_id==ready->asset && previous->second.shape.sculpt_type==ready->type)
                        previous->second.sculpt_requested=false;
                    continue;
                }
                std::string key("sculpt:"); key.append(reinterpret_cast<const char*>(ready->asset.data()),ready->asset.size());
                key.push_back(char(ready->type)); std::shared_ptr<const MeshData> geometry;
                if (const auto found=cached.find(key);found!=cached.end()) { geometry=found->second.mesh; found->second.used=++cache_clock; }
                else if (auto found=sculpt_results.find(key);found!=sculpt_results.end() && found->second) {
                    geometry=found->second;
                    cache_geometry(key,geometry);
                }
                auto& mirror=previous->second; mirror.sculpt_requested=false;
                SceneChange change; change.epoch=active_epoch; change.id=ready->id; change.lifetime=ready->lifetime;
                change.sculpt_asset=ready->asset; change.sculpt_type=ready->type;
                if (!geometry) { change.type=SceneChange::Type::sculpt_failed; mirror.sculpt_failed=true; }
                else {
                    change.type=SceneChange::Type::object; change.pose=*pose; change.scale=object->description.scale;
                    change.region=object->description.region;
                    change.selection=selection_key(world,*object,active_epoch);mirror.selection=change.selection;
                    change.touch_object=touch_object(world,*object,change.selection);mirror.touch_object=change.touch_object;
                    change.commerce=commerce_target(world,*object,change.selection);mirror.commerce=change.commerce;
                    change.edit_flags=edit_flags(world,change.selection);mirror.edit_flags=change.edit_flags;
                    change.own_flags=object->description.update_flags;mirror.own_flags=change.own_flags;
                    change.shape=object->description.shape;change.material=object->description.material;
                    change.asset_id=object->description.asset_id;change.flexible=object->description.flexible_params;
                    change.region_origin=region_origin(world,change.selection);
                    change.key=key; change.mesh=std::move(geometry); change.appearance=object->description.appearance;
                    change.pbr_faces=object->description.pbr_faces; change.overrides=object->overrides;
                    change.light=object->description.light; change.projector=object->description.projector; change.probe=object->description.probe; change.sculpt=true;
                    bool linked=false;
                    change.motion=scene_motion(*object,ready->id,linked); change.texture_animation=object->description.texture_animation;
                    mirror.motion=change.motion; mirror.texture_animation=change.texture_animation;
                    mirror.visible=true; mirror.key=key; mirror.pose=*pose; mirror.scale=object->description.scale;
                    mirror.appearance=object->description.appearance; mirror.pbr_faces=object->description.pbr_faces;
                    mirror.overrides=object->overrides; mirror.light=object->description.light; mirror.projector=object->description.projector; mirror.probe=object->description.probe;
                }
                if (!emit(std::move(change),stop)) break;
            } else if (const auto* movement = std::get_if<session::Movement>(&input.payload)) {
                if (!have_region && !world.set_region(movement->region_handle)) { fail(); continue; }
                if (movement->crossing) {
                    if (!world.add_region(movement->region_handle)) {fail();continue;}
                    if (recorder && !capture_finished) finish_recording();
                    active_region=movement->region_handle;
                    SceneChange primary; primary.type=SceneChange::Type::primary_region; primary.epoch=active_epoch; primary.region=active_region;
                    if (!emit(std::move(primary),stop)) break;
                    continue;
                }
                if (active_region!=movement->region_handle && have_region) {fail();continue;}
                // A carried avatar (World::carry_in) is not the region's object: its local id is the last region's.
                if (have_region) if (const auto id=world.find_global(movement->agent);id && world.find(*id)->description.region==movement->region_handle) {
                    const auto* object=world.find(*id);
                    Motion motion; motion.region=movement->region_handle; motion.local_id=object->description.local_id; motion.sequence=input.sequence;
                    motion.avatar=true; motion.position=movement->position; motion.rotation=object->local.rotation;
                    motion.kinematics.velocity=motion.kinematics.acceleration=motion.kinematics.angular_velocity=Vec3{};
                    process(Input{input.epoch,input.generation,input.sequence,std::move(motion),input.time_us,input.observed});
                }
                SceneChange camera; camera.type = SceneChange::Type::camera; camera.epoch = active_epoch; camera.region=movement->region_handle;
                camera.pose.position = movement->position;
                const auto offset=world.region_offset(movement->region_handle);
                camera.pose.position[0]+=offset[0]; camera.pose.position[1]+=offset[1];
                camera.direction = movement->look_at;
                if (!emit(std::move(camera),stop)) break;
                if (!have_region) {
                    have_region = true; active_region = movement->region_handle; self=movement->agent; avatar_exchange_.set_self(self);
                    world.set_self(self);
                    if (carry_pending && !carry_pending->objects.empty() && carry_pending->objects.front().description.global_id==self)
                        for (const auto id:world.carry_in(std::move(*carry_pending),movement->position)) {dirty.insert(id);avatar_dirty=true;}
                    carry_pending.reset();
                    land.try_emplace(active_region);
                    if (!capture_path_.empty() && !capture_started) {
                        capture_started = true; capture_region=active_region; recorder.emplace(capture_path_,bundle_);
                        capture_deadline = std::chrono::steady_clock::now()+capture_duration_;
                        // Region/object packets may precede AgentMovementComplete.
                        // Their buffered timestamps must not predate the recording origin.
                        auto origin=input.time_us;
                        if(origin) for(const auto& held:before_region) if(held.time_us) origin=std::min(*origin,*held.time_us);
                        if (!recorder->good() || !recorder->camera(*movement,input.sequence,origin)) {
                            capture_status(false); recorder.reset();
                        }
                    }
                    for (const auto& held : before_region) process(held);
                    before_region.clear();
                }
            } else if (!have_region) {
                if (before_region.size() >= input_limit) fail(); else before_region.push_back(input);
            } else {
                process(input);
            }
        }
        }
        // Carried and adopted worn objects wait half a minute for the simulator to send them again; what it has not
        // sent by then was taken off on the way.
        if (world.carry_serial()!=carry_seen) {carry_seen=world.carry_serial();carry_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);}
        if (world.carrying() && std::chrono::steady_clock::now()>=carry_deadline) {
            for (const auto id:world.drop_carried()) dirty.insert(id);
            avatar_dirty=true;
        }
        if (!current(active_epoch)) continue;
        // A root's step to its last update has eased out a second after it (2^-16 left): drop it. One that came to
        // rest then stops moving, and its prims are sent where they stand.
        for(const auto& [id,motion]:linksets.roots) {
            if((motion.offset==Vec3{} && motion.turn==Rotation{0,0,0,1}) || double(avatar_time)*1e-6<motion.settle+1.) continue;
            world.settle(id,{},{0,0,0,1},0);
            const auto* object=world.find(id);
            if(object && predicted_motion(world,*object)) dirty.insert(id); else mark(id);
            avatar_dirty=true;
        }
        for(const auto id:dirty) {
            const auto* object=world.find(id);
            const auto motion=object && !object->description.parent_id && object->description.pcode!=0x2f ? predicted_motion(world,*object) : std::nullopt;
            if(!motion) {if(linksets.roots.erase(id))linksets_changed=true;continue;}
            if(auto& slot=linksets.roots[id];slot!=*motion) {slot=*motion;linksets_changed=true;}
        }
        if(linksets_changed) {linksets_published=std::make_shared<const LinksetMotions>(linksets);linksets_changed=false;avatar_dirty=true;}
        for(const auto id:dirty) {
            const auto* object=world.find(id);
            if(!object || object->description.text.empty() || object->description.pcode==0x2f) {if(texts.erase(id))texts_changed=true;continue;}
            HoverText item{id,object->lifetime,object->description.text,object->description.text_color,object->description.scale,world.avatar_ancestor(id),object->description.global_id};
            if(auto& slot=texts[id];slot!=item) {slot=std::move(item);texts_changed=true;}
        }
        if(texts_changed) {
            auto published=std::make_shared<HoverTexts>();published->epoch=active_epoch;published->revision=++text_revision;
            published->items.reserve(texts.size());for(const auto& [id,item]:texts)published->items.push_back(item);
            std::lock_guard lock(mutex_);if(active_epoch==epoch_)hover_texts_=std::move(published);texts_changed=false;
        }
        for(const auto id:dirty) {
            const auto* object=world.find(id);
            const bool unreadable=object && object->description.particles_rejected;
            if(unreadable ? unreadable_sources.insert(id).second : unreadable_sources.erase(id)>0)sources_changed=true;
            if(!object || !object->description.particles || object->description.pcode==0x2f) {if(sources.erase(id))sources_changed=true;continue;}
            auto& slot=sources[id];
            const bool attached=world.avatar_ancestor(id);
            ParticleSource item{id,object->lifetime,*object->description.particles,object->description_sequence,attached,
                slot.target,slot.target_lifetime,slot.target_attached,attached ? std::nullopt : world.pose(id)};
            if(slot!=item) {slot=std::move(item);sources_changed=true;}
        }
        // A target prim may arrive after its source, or go: look again whenever anything changed.
        if(!dirty.empty()) for(auto& [id,item]:sources) {
            ObjectId target=0;std::uint64_t lifetime=0;bool attached=false;
            if(item.system.target!=session::Uuid{}) if(const auto found=world.find_global(item.system.target))
                if(const auto* object=world.find(*found);object && object->description.pcode!=0x2f) {target=*found;lifetime=object->lifetime;attached=world.avatar_ancestor(*found);}
            if(item.target!=target || item.target_lifetime!=lifetime || item.target_attached!=attached) {
                item.target=target;item.target_lifetime=lifetime;item.target_attached=attached;sources_changed=true;
            }
        }
        if(sources_changed) {
            auto published=std::make_shared<ParticleSources>();published->epoch=active_epoch;published->revision=++source_revision;
            published->items.reserve(sources.size());for(const auto& [id,item]:sources)published->items.push_back(item);
            published->unreadable=unreadable_sources.size();
            std::lock_guard lock(mutex_);if(active_epoch==epoch_)particle_sources_=std::move(published);sources_changed=false;
        }
        {
            std::deque<Sound> sounds;
            { std::lock_guard lock(mutex_); sounds.swap(sound_input_); }
            std::vector<SoundPlay> plays;
            if (std::exchange(sounds_cleared,false)) plays.push_back({SoundPlay::Action::stop_all});
            const auto worn=[&](const session::Uuid& id) {
                if (id==session::Uuid{}) return false;
                const auto found=world.find_global(id); const auto* object=found ? world.find(*found) : nullptr;
                return object && (object->description.pcode==0x2f || world.avatar_ancestor(*found));
            };
            const auto now=std::chrono::steady_clock::now();
            if (have_region) for (const auto& sound:sounds) {
                SoundPlay play; play.object=sound.object; play.sound=sound.sound; play.gain=sound.gain; play.flags=sound.flags;
                if (sound.kind==Sound::Kind::trigger) {
                    if (sound.sound==session::Uuid{}) continue;
                    const auto offset=world.region_offset(sound.region ? sound.region : active_region);
                    play.position={sound.position[0]+offset[0],sound.position[1]+offset[1],sound.position[2]};
                    play.channel=(sound.object==sound.owner && sound.owner!=session::Uuid{}) || worn(sound.object) || worn(sound.parent) ?
                        SoundPlay::Channel::gesture : SoundPlay::Channel::sfx;
                } else if (sound.kind==Sound::Kind::gain) {
                    play.action=SoundPlay::Action::gain;
                } else if ((sound.flags&Sound::stop) || sound.sound==session::Uuid{}) {
                    play.action=SoundPlay::Action::stop; sounding.erase(sound.object);
                } else {
                    const auto found=world.find_global(sound.object); const auto pose=found ? world.pose(*found) : std::nullopt;
                    if (!pose) continue;
                    play.position=pose->position; play.loop=(sound.flags&Sound::loop)!=0; play.attached=true; play.queue=(sound.flags&Sound::queue)!=0;
                    play.channel=worn(sound.object) ? SoundPlay::Channel::gesture : SoundPlay::Channel::sfx;
                    if (sounding.size()>=128 && !sounding.contains(sound.object)) continue;
                    sounding[sound.object]=play.loop ? std::nullopt : std::optional(now+std::chrono::seconds(play.queue ? 70 : 35));
                }
                plays.push_back(play);
            }
            if (!sounding.empty() && (!batch.empty() || !sounds.empty() || !dirty.empty())) {
                auto positions=std::make_shared<SoundPositions>();
                for (auto it=sounding.begin();it!=sounding.end();) {
                    const auto found=world.find_global(it->first); const auto pose=found ? world.pose(*found) : std::nullopt;
                    if (!pose || (it->second && now>=*it->second)) {
                        if (!pose) plays.push_back({SoundPlay::Action::stop,SoundPlay::Channel::sfx,{},it->first});
                        it=sounding.erase(it); continue;
                    }
                    positions->items.emplace_back(it->first,pose->position); ++it;
                }
                std::lock_guard lock(mutex_);
                if (active_epoch==epoch_ && positions->items!=sound_positions_->items) {positions->revision=++sound_revision;sound_positions_=std::move(positions);}
            }
            if (!plays.empty()) {
                std::lock_guard lock(mutex_);
                if (active_epoch==epoch_) for (auto& play:plays) if (sound_output_.size()<512) sound_output_.push_back(play);
            }
        }
        if(have_region && avatar_dirty) {
            avatar_exchange_.publish(world,avatar_time,avatar_observed,linksets_published);
            if(const auto frame=avatar_exchange_.latest();frame && frame->epoch==active_epoch && frame->failed)fail();
        }
        if(reference_avatars_ && have_region && assets_ && (avatar_dirty || summary.avatar_content.needs_poll)) {
            summary.avatar_content=avatar_assets.refresh(world,assets_);avatar_dirty=false;
        }
        if(have_region)avatar_dirty=false;
        if (recorder && !capture_finished && std::chrono::steady_clock::now() >= capture_deadline) finish_recording();
        if (!dirty.empty()) {
            std::vector<SceneId> ids(dirty.begin(),dirty.end());
            std::sort(ids.begin(),ids.end());
            const auto count = [&](GeometryKind kind, bool add) {
                std::size_t* field = kind == GeometryKind::prim || kind == GeometryKind::flexible ? &summary.prims : kind == GeometryKind::mesh ? &summary.meshes :
                    kind == GeometryKind::sculpt ? &summary.sculpts : kind == GeometryKind::avatar ? &summary.avatars :
                    kind == GeometryKind::attachment ? &summary.attachments : &summary.unsupported;
                if (add) ++*field; else --*field;
            };
            const auto count_asset = [&](const Mirror& item, bool add) {
                if (item.kind != GeometryKind::mesh) return;
                auto* field = item.asset_state == mesh::State::ready ? &summary.mesh_ready :
                    (item.asset_loading || item.asset_state == mesh::State::pending || item.asset_state == mesh::State::overflow) ? &summary.mesh_pending : &summary.mesh_failed;
                if (add) ++*field; else --*field;
            };
            for(std::size_t first=0;first<ids.size();first+=4) {
                {
                    std::lock_guard lock(mutex_);
                    if(output_bytes_>output_budget()/2) {
                        deferred_scene.insert(ids.begin()+first,ids.end());break;
                    }
                }
                const auto last=std::min(first+4,ids.size());
                std::map<std::string,Geometry> generated_shapes;
                std::map<std::string,std::shared_ptr<const MeshData>> prepared_meshes;
                std::vector<std::function<void()>> shape_jobs;
                for(auto i=first;i<last;++i) if(const auto* object=world.find(ids[i]);object && !world.avatar_ancestor(ids[i])) {
                    const auto previous=mirrors.find(ids[i]);
                    if(previous!=mirrors.end() && previous->second.visible && previous->second.lifetime==object->lifetime &&
                       previous->second.shape==object->description.shape && previous->second.pcode==object->description.pcode &&
                       previous->second.asset_id==object->description.asset_id && previous->second.kind!=GeometryKind::attachment &&
                       (!flexible_shape(object->description.shape) || previous->second.key==shape_key(object->description))) continue;
                    const auto key=shape_key(object->description);
                    if(auto found=cached.find(key);found!=cached.end()) {prepared_meshes[key]=found->second.mesh;continue;}
                    if(generated_shapes.contains(key)) continue;
                    auto* output=&generated_shapes[key];
                    shape_jobs.push_back([object,output]{*output=make_geometry(object->description);});
                }
                geometry_workers.run(std::move(shape_jobs),stop);
                for(auto shape_i=first;shape_i<last;++shape_i) {
                const auto id=ids[shape_i];
                {
                    std::lock_guard lock(mutex_);
                    if(output_bytes_>output_budget()/2) {deferred_scene.insert(id);continue;}
                }
                deferred_scene.erase(id);
                const auto* object_ptr = world.find(id);
                if (!object_ptr) {
                    const auto it = mirrors.find(id); if (it == mirrors.end()) continue;
                    count_asset(it->second,false); unbind(id,it->second);
                    if (it->second.light_visible) {
                        SceneChange change; change.type=SceneChange::Type::light; change.epoch=active_epoch;
                        change.id=id; change.lifetime=it->second.light_lifetime;
                        if (!emit(std::move(change),stop)) break;
                    }
                    if (it->second.sculpt_requested || it->second.sculpt_failed) {
                        SceneChange change; change.type=SceneChange::Type::sculpt_cancel; change.epoch=active_epoch;
                        change.id=id; change.lifetime=it->second.lifetime; change.sculpt_asset=it->second.asset_id;
                        change.sculpt_type=it->second.shape.sculpt_type; if (!emit(std::move(change),stop)) break;
                    }
                    if (it->second.visible) {
                        SceneChange change; change.type = SceneChange::Type::remove; change.epoch = active_epoch;
                        change.id = id; change.lifetime = it->second.lifetime;
                        if (!emit(std::move(change),stop)) break;
                    }
                    count(it->second.kind,false); mirrors.erase(it); continue;
                }
                const auto& object = *object_ptr; const auto pose = world.pose(id);
                auto [it,inserted] = mirrors.try_emplace(id); auto& previous = it->second;
                if (!inserted) count_asset(previous,false);
                const bool shape_changed = inserted || previous.lifetime != object.lifetime || previous.pcode != object.description.pcode ||
                                           previous.shape != object.description.shape || previous.asset_id != object.description.asset_id ||
                                           // A flexible prim's mesh is built at its size.
                                           (flexible_shape(object.description.shape) && previous.key != shape_key(object.description));
                const bool appearance_changed=inserted || previous.appearance!=object.description.appearance;
                const bool pbr_changed=inserted || previous.pbr_faces!=object.description.pbr_faces;
                const bool override_changed=inserted || previous.overrides!=object.overrides;
                const bool light_changed=inserted || previous.light!=object.description.light || previous.projector!=object.description.projector || previous.probe!=object.description.probe;
                const bool attached = world.avatar_ancestor(id);
                // The linkset root's ExtendedMesh flag makes every part an Animesh part.
                const bool animesh=[&] {
                    const auto* item=&object;
                    for(unsigned depth=0;depth<64 && item;++depth) {
                        if(!item->description.parent_id) return item->description.shape.animated;
                        item=world.find(item->parent);
                    }
                    return false;
                }();
                const bool has_light=pose && !attached && object.description.pcode!=0x2f && (object.description.light.has_value() || object.description.probe.has_value());
                if (previous.light_visible && (!has_light || previous.light_lifetime!=object.lifetime)) {
                    SceneChange change; change.type=SceneChange::Type::light; change.epoch=active_epoch;
                    change.id=id; change.lifetime=previous.light_lifetime;
                    if (!emit(std::move(change),stop)) break;
                    previous.light_visible=false;
                }
                if (has_light && (!previous.light_visible || previous.light_pose!=*pose || previous.light_scale!=object.description.scale ||
                                  previous.emitted_light!=object.description.light || previous.emitted_projector!=object.description.projector || previous.emitted_probe!=object.description.probe)) {
                    SceneChange change; change.type=SceneChange::Type::light; change.epoch=active_epoch;
                    change.id=id; change.lifetime=object.lifetime; change.pose=*pose; change.scale=object.description.scale;
                    change.light=object.description.light; change.projector=object.description.projector; change.probe=object.description.probe;
                    if (!emit(std::move(change),stop)) break;
                    previous.light_visible=true; previous.light_lifetime=object.lifetime; previous.light_pose=*pose;
                    previous.light_scale=object.description.scale; previous.emitted_light=object.description.light;
                    previous.emitted_projector=object.description.projector; previous.emitted_probe=object.description.probe;
                }
                const bool classification_changed = shape_changed || attached != (previous.kind == GeometryKind::attachment);
                std::shared_ptr<const MeshData> geometry;
                if (classification_changed || (pose && !previous.visible && (previous.kind == GeometryKind::prim || previous.kind == GeometryKind::flexible))) {
                    if (classification_changed && (previous.sculpt_requested || previous.sculpt_failed)) {
                        SceneChange change; change.type=SceneChange::Type::sculpt_cancel; change.epoch=active_epoch;
                        change.id=id; change.lifetime=previous.lifetime; change.sculpt_asset=previous.asset_id;
                        change.sculpt_type=previous.shape.sculpt_type; if (!emit(std::move(change),stop)) break;
                        previous.sculpt_requested=false;
                    }
                    if (classification_changed) unbind(id,previous);
                    if (classification_changed && !inserted) count(previous.kind,false);
                    const auto key = shape_key(object.description);
                    if (!attached) if (auto found = cached.find(key); found != cached.end()) { geometry = found->second.mesh; found->second.used = ++cache_clock; }
                    if(!attached && !geometry) if(auto found=prepared_meshes.find(key);found!=prepared_meshes.end()) geometry=found->second;
                    // Only procedural shapes are cached, and a flexible one is known by its path.
                    GeometryKind kind = attached ? GeometryKind::attachment : flexible_shape(object.description.shape) ? GeometryKind::flexible : GeometryKind::prim;
                    if (!attached && !geometry) {
                        auto found=generated_shapes.find(key);
                        if(found==generated_shapes.end()) throw std::logic_error("missing prepared geometry");
                        auto& generated=found->second; kind = generated.kind;
                        if (kind == GeometryKind::prim || kind == GeometryKind::flexible) {
                            geometry = std::make_shared<MeshData>(std::move(generated.mesh));
                            prepared_meshes[key]=geometry;
                            cache_geometry(key,geometry);
                        }
                    }
                    if (kind == GeometryKind::flexible && geometry) previous.flexible_faces = std::max<std::size_t>(1,geometry->sections.size());
                    previous.kind = kind; previous.key = key; previous.shape = object.description.shape;
                    previous.pcode = object.description.pcode; previous.asset_id = object.description.asset_id;
                    previous.sculpt_failed=false;
                    if (classification_changed && kind==GeometryKind::sculpt && previous.visible) {
                        SceneChange change; change.type=SceneChange::Type::remove; change.epoch=active_epoch;
                        change.id=id; change.lifetime=previous.lifetime; if (!emit(std::move(change),stop)) break;
                        previous.visible=false;
                    }
                    previous.asset_state = mesh::State::unavailable;
                    if (kind == GeometryKind::mesh && assets_ && object.description.shape.sculpt_type == 5 &&
                        std::any_of(previous.asset_id.begin(),previous.asset_id.end(),[](auto b) { return b != 0; })) {
                        asset_dependents[previous.asset_id].insert(id); previous.asset_registered = true;
                    }
                    if (classification_changed) count(previous.kind,true);
                }
                if (previous.kind==GeometryKind::sculpt && pose && !previous.visible && !previous.sculpt_requested && !previous.sculpt_failed &&
                    std::any_of(previous.asset_id.begin(),previous.asset_id.end(),[](auto b){return b!=0;})) {
                    SceneChange change; change.type=SceneChange::Type::sculpt_request; change.epoch=active_epoch;
                    change.id=id; change.lifetime=object.lifetime; change.sculpt_asset=previous.asset_id; change.sculpt_type=object.description.shape.sculpt_type;
                    if (!emit(std::move(change),stop)) break; previous.sculpt_requested=true;
                }
                bool asset_replaced=false;
                unsigned desired_lod=3; int priority=50;
                if(view && pose) {
                    const auto detail=mesh_detail(*view,object_detail,*pose,object.description.scale,previous.requested_lod);
                    desired_lod=detail.lod;priority=detail.priority;
                }
                // A linked object's owner is unknown until its parent chain resolves.
                // Do not send avatar attachments through the static mesh decoder.
                if(previous.asset_registered && !pose) {
                    previous.request={};previous.asset_loading=false;previous.asset_state=mesh::State::pending;deferred_assets.erase(id);
                }
                if(pose && previous.asset_registered && (!previous.visible || classification_changed || previous.asset_loading || desired_lod!=previous.requested_lod)) {
                    if(!previous.request || desired_lod!=previous.requested_lod) {
                        // Rigged meshes are accepted: like the reference viewer, a rigged
                        // mesh rezzed in-world (not Animesh) renders static in its bind pose.
                        auto request=assets_.request_mesh(previous.asset_id,{priority,desired_lod,true});
                        previous.request=std::move(request); previous.requested_lod=desired_lod;
                        previous.asset_loading=true;
                    }
                    previous.request.set_priority(priority);
                    const auto asset=previous.request.snapshot();
                    previous.asset_loading=asset.status().needs_poll();
                    if(previous.asset_loading) deferred_assets.insert(id); else deferred_assets.erase(id);
                    if(!previous.visible || classification_changed || asset.state==mesh::State::ready) previous.asset_state=asset.state;
                    previous.control_rendered=asset.state==mesh::State::ready && asset.skin && animesh;
                    if(asset.state==mesh::State::ready && !previous.control_rendered) {
                        std::string key="asset:"; key.append(reinterpret_cast<const char*>(previous.asset_id.data()),previous.asset_id.size());
                        key.push_back(static_cast<char>(asset.lod)); asset_replaced=key!=previous.key;
                        previous.key=std::move(key); geometry=asset.mesh;
                    }
                }
                count_asset(previous,true);
                if (!pose || previous.control_rendered || (previous.kind != GeometryKind::prim && previous.kind != GeometryKind::flexible &&
                              !(previous.kind == GeometryKind::sculpt && previous.visible) &&
                              !(previous.kind == GeometryKind::mesh && previous.asset_state == mesh::State::ready))) {
                    if (previous.visible) {
                        SceneChange change; change.type = SceneChange::Type::remove; change.epoch = active_epoch;
                        change.id = id; change.lifetime = previous.lifetime;
                        if (!emit(std::move(change),stop)) break;
                    }
                    previous.visible = false; previous.lifetime = object.lifetime; continue;
                }
                const auto selection=selection_key(world,object,active_epoch);
                const auto touch=touch_object(world,object,selection);
                const auto commerce=commerce_target(world,object,selection);
                const auto flags=edit_flags(world,selection);
                bool linked=false;
                const auto motion=scene_motion(object,id,linked);
                if (previous.motion!=motion || previous.texture_animation!=object.description.texture_animation ||
                    previous.selection!=selection || previous.touch_object!=touch || previous.commerce!=commerce || previous.edit_flags!=flags || previous.own_flags!=object.description.update_flags || previous.flexible!=object.description.flexible_params || previous.material!=object.description.material ||
                    asset_replaced || shape_changed || appearance_changed || pbr_changed || override_changed || light_changed || !previous.visible || (!linked && previous.pose != *pose) || previous.scale != object.description.scale) {
                    SceneChange change; change.type = SceneChange::Type::object; change.epoch = active_epoch;
                    change.id = id; change.lifetime = object.lifetime; change.pose = *pose; change.scale = object.description.scale;
                    change.region=object.description.region;
                    if (object.description.parent_id && !attached) {change.parent=object.parent;change.local=object.local;}
                    change.selection=selection;
                    change.touch_object=touch;
                    change.commerce=commerce;
                    change.edit_flags=flags;change.region_origin=region_origin(world,selection);
                    change.own_flags=object.description.update_flags;
                    change.shape=object.description.shape;change.material=object.description.material;
                    change.asset_id=object.description.asset_id;change.flexible=object.description.flexible_params;
                    change.key = previous.key; change.mesh = std::move(geometry); change.appearance=object.description.appearance;
                    change.pbr_faces=object.description.pbr_faces; change.overrides=object.overrides;
                    change.light=object.description.light; change.projector=object.description.projector; change.probe=object.description.probe;
                    change.motion=motion; change.texture_animation=object.description.texture_animation;
                    // A flexible prim is skinned to its rings and drawn at unit scale; the scene bends it.
                    if (previous.kind == GeometryKind::flexible) {
                        change.scale = {1,1,1};
                        change.flexible_prim = FlexiblePrim{flexible_settings(object.description.flexible_params),object.description.scale};
                        if (change.mesh) change.influences = flexible_influences(*change.mesh,object.description.scale[2]);
                        change.skin = flexible_rest(object.description.scale,previous.flexible_faces);
                    }
                    change.streamed_mesh = previous.kind == GeometryKind::mesh;
                    change.sculpt=previous.kind==GeometryKind::sculpt;
                    if (!emit(std::move(change),stop)) break;
                }
                previous.visible = true; previous.lifetime = object.lifetime; previous.pose = *pose; previous.scale = object.description.scale;
                previous.selection=selection;
                previous.touch_object=touch;
                previous.commerce=commerce;
                previous.edit_flags=flags;previous.own_flags=object.description.update_flags;previous.flexible=object.description.flexible_params;previous.material=object.description.material;
                previous.appearance=object.description.appearance;
                previous.pbr_faces=object.description.pbr_faces;
                previous.overrides=object.overrides;
                previous.light=object.description.light; previous.projector=object.description.projector; previous.probe=object.description.probe;
                previous.motion=motion; previous.texture_animation=object.description.texture_animation;
            }
        }
            }
        summary.terrain=0;
        for (const auto& [handle,state]:land) summary.terrain+=state.terrain.size();
        summary.iteration_ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-iteration_started).count();
        summary.dirty=dirty.size();
        { std::lock_guard lock(mutex_); if (active_epoch == epoch_) { summary.failed = stats_.failed; stats_ = summary; } }
        terrain_pending=false;
        if (current(active_epoch)) for (auto& [handle,state]:land) {
            if (std::exchange(state.publish,false)) {
                auto snapshot=std::make_shared<const Terrain>(state.terrain);
                std::lock_guard lock(mutex_);terrain_snapshots_[handle]=std::move(snapshot);
            }
            if (!state.pending) continue;
            const auto dirty_ids=state.terrain.take_dirty(8);
            state.pending=dirty_ids.size()==8;
            terrain_pending|=state.pending;
            std::vector<std::optional<MeshData>> generated_terrain(dirty_ids.size());
            std::vector<std::function<void()>> terrain_jobs;
            Terrain::Neighbours around{};
            for (int dx=-1;dx<=1;++dx) for (int dy=-1;dy<=1;++dy) if (dx || dy)
                if (const auto beside=land.find(region_beside(handle,dx,dy));beside!=land.end()) around[dx+1][dy+1]=&beside->second.terrain;
            for(std::size_t i=0;i<dirty_ids.size();++i) terrain_jobs.push_back([&,i]{generated_terrain[i]=state.terrain.mesh(dirty_ids[i],around);});
            geometry_workers.run(std::move(terrain_jobs),stop);
            for(std::size_t i=0;i<dirty_ids.size();++i) {
                const auto id=dirty_ids[i];auto& data=generated_terrain[i];if(!data) continue;
                SceneChange change; change.type = SceneChange::Type::terrain; change.epoch = active_epoch; change.region=handle;
                change.id=world.slot(handle,id+1)-1;
                change.pose.position=world.region_offset(handle);
                change.key = "land,"+std::to_string(id)+','+std::to_string(++serial);
                change.mesh = std::make_shared<MeshData>(std::move(*data));
                if (!emit(std::move(change),stop)) break;
            }
        }
    }
    if (recorder && !capture_finished) capture_status(false);
}
}
