#include "asset_streamer.h"
#include "animation_file.h"
#include "asset_priority.h"
#include "io_counters.h"
#include "session.h"
#include "asset_bundle.h"

namespace prism::streaming {
struct AssetRuntime {
    std::shared_ptr<AssetDiskCache> disk;
    std::shared_ptr<Pipeline> pipeline;
    Sources::BakedSource baked_source;
    mesh::Assets meshes;
    texture::Assets textures;
    material::Assets materials;
    animation::Assets animations;
    legacy::Assets legacy;
    std::atomic_bool closed{false};
    std::atomic_uint64_t context_revision{0};
    std::mutex observers_mutex;
    std::vector<std::weak_ptr<MeshWatch>> observers,texture_observers;
    void publish(std::vector<std::weak_ptr<MeshWatch>>& list,const std::vector<session::Uuid>& ids) {
        std::vector<std::shared_ptr<MeshWatch>> targets;
        {std::lock_guard lock(observers_mutex);
         std::erase_if(list,[](const auto& item){return item.expired();});
         for(const auto& observer:list) if(auto target=observer.lock()) targets.push_back(std::move(target));}
        for(const auto& target:targets) target->publish(ids);
    }
    std::shared_ptr<MeshWatch> watch(std::vector<std::weak_ptr<MeshWatch>>& list,std::function<void()> wake) {
        auto value=std::shared_ptr<MeshWatch>(new MeshWatch(std::move(wake)));
        std::lock_guard lock(observers_mutex);
        std::erase_if(list,[](const auto& item){return item.expired();});
        if(closed || list.size()>=256) return {};
        list.push_back(value);return value;
    }
    std::mutex maintenance_mutex;
    std::condition_variable_any maintenance_wake;
    std::jthread maintenance;
    AssetRuntime(Sources source,unsigned fetchers,unsigned decoders,std::size_t bytes)
        : disk(std::move(source.disk_cache)),pipeline(std::make_shared<Pipeline>(fetchers,decoders,bytes)),
          baked_source(std::move(source.baked_source)),
          meshes(std::move(source.mesh_fetch),{},std::move(source.mesh_ready),std::move(source.mesh_lookup),std::move(source.mesh_failed),pipeline,std::move(source.mesh_skin_ready)),
          textures(std::move(source.texture_fetch),{},std::move(source.texture_decode),std::move(source.texture_ready),std::move(source.texture_lookup),pipeline,
                   std::move(source.baked_fetch),std::move(source.baked_ready),std::move(source.baked_lookup)),
          materials(std::move(source.material_fetch),{},std::move(source.material_ready),std::move(source.material_lookup),std::move(source.material_failed),pipeline),
          animations(std::move(source.animation_fetch),std::move(source.animation_ready),std::move(source.animation_lookup),pipeline),
          legacy(std::move(source.legacy_fetch),{},std::move(source.legacy_ready),std::move(source.legacy_lookup)) {
        meshes.set_notify([this]{publish(observers,meshes.completed());});
        textures.set_notify([this]{publish(texture_observers,textures.completed());});
        textures.set_decoded_store(disk);
        maintenance=std::jthread([this](std::stop_token stop) {counters::name_thread("Asset maintenance");
            std::unique_lock lock(maintenance_mutex);
            auto next_trim=std::chrono::steady_clock::now();
            while(!stop.stop_requested()) {
                maintenance_wake.wait_for(lock,stop,std::chrono::milliseconds(100),[]{return false;});
                if(stop.stop_requested())break;
                lock.unlock();
                meshes.retry_due();textures.retry_due();materials.retry_due();animations.retry_due();legacy.retry_due();
                if(std::chrono::steady_clock::now()>=next_trim) {
                    memory::refresh();meshes.trim();textures.trim();materials.trim();animations.trim();legacy.trim();pipeline->trim();
                    next_trim=std::chrono::steady_clock::now()+std::chrono::seconds(1);
                }
                lock.lock();
            }
        });
    }
    void authorization_changed() {
        meshes.authorization_changed();textures.authorization_changed();materials.authorization_changed();animations.authorization_changed();legacy.authorization_changed();
        ++context_revision;
    }
    void shutdown() {
        closed=true;maintenance.request_stop();maintenance_wake.notify_all();if(maintenance.joinable())maintenance.join();
        meshes.shutdown();textures.shutdown();materials.shutdown();animations.shutdown();legacy.shutdown();pipeline->shutdown();
    }
};
void MeshWatch::publish(std::span<const session::Uuid> ids) {
    {std::lock_guard lock(mutex_);for(const auto& id:ids) {
        if(ids_.size()>=2048) {overflow_=true;break;}ids_.insert(id);
    }}
    if(wake_) try {wake_();} catch(...) { /* A wake hint must not change an asset result. */ }
}
MeshWatch::Changes MeshWatch::poll() {
    std::lock_guard lock(mutex_);Changes result{{ids_.begin(),ids_.end()},overflow_};ids_.clear();overflow_=false;return result;
}
std::shared_ptr<MeshWatch> AssetClient::watch_meshes(std::function<void()> wake) const {
    const auto runtime=runtime_.lock();return runtime ? runtime->watch(runtime->observers,std::move(wake)) : nullptr;
}
std::shared_ptr<MeshWatch> AssetClient::watch_textures(std::function<void()> wake) const {
    const auto runtime=runtime_.lock();return runtime ? runtime->watch(runtime->texture_observers,std::move(wake)) : nullptr;
}
Handle<mesh::Asset> AssetClient::request_mesh(const session::Uuid& id,MeshDemand demand) const {
    const auto runtime=runtime_.lock();
    if(!runtime || runtime->closed) return Handle<mesh::Asset>::rejected(unavailable<mesh::Asset>(Failure::service_stopped));
    return runtime->meshes.acquire(id,{demand.priority,demand.max_lod},demand.skin);
}
Handle<texture::Asset> AssetClient::request_texture(const session::Uuid& id,TextureDemand demand) const {
    const auto runtime=runtime_.lock();
    if(!runtime || runtime->closed) return Handle<texture::Asset>::rejected(unavailable<texture::Asset>(Failure::service_stopped));
    return runtime->textures.acquire(id,{demand.priority,demand.max_dimension,unsigned(demand.sampling)});
}
Handle<material::Asset> AssetClient::request_material(const session::Uuid& id,int priority) const {
    const auto runtime=runtime_.lock();
    if(!runtime || runtime->closed) return Handle<material::Asset>::rejected(unavailable<material::Asset>(Failure::service_stopped));
    return runtime->materials.acquire(id,{priority});
}
Handle<texture::Asset> AssetClient::request_baked_texture(const session::Uuid& avatar,const session::Uuid& image,avatar::BakeSlot slot,TextureDemand demand) const {
    const auto runtime=runtime_.lock();
    if(!runtime || runtime->closed) return Handle<texture::Asset>::rejected(unavailable<texture::Asset>(Failure::service_stopped));
    if(avatar==session::Uuid{} || image==session::Uuid{} || unsigned(slot)>=avatar::baked_texture_faces.size() || avatar::special_texture(image))
        return Handle<texture::Asset>::rejected({texture::State::invalid});
    if(!runtime->baked_source) return Handle<texture::Asset>::rejected(unavailable<texture::Asset>(Failure::unsupported));
    const auto source=runtime->baked_source(avatar,image,slot);
    if(!source) {auto asset=unavailable<texture::Asset>(Failure::unavailable);asset.retryable=true;return Handle<texture::Asset>::rejected(std::move(asset));}
    return runtime->textures.acquire_baked(*source,{demand.priority,demand.max_dimension,unsigned(demand.sampling)});
}
Handle<animation::Asset> AssetClient::request_animation(const session::Uuid& id,int priority) const {
    if(auto clip=animation::local_clip(id))return Handle<animation::Asset>::rejected({animation::State::ready,std::move(clip)}); // already here
    const auto runtime=runtime_.lock();
    if(!runtime || runtime->closed) return Handle<animation::Asset>::rejected(unavailable<animation::Asset>(Failure::service_stopped));
    return runtime->animations.acquire(id,priority);
}
Handle<legacy::Asset> AssetClient::request_legacy(const session::Uuid& id,std::uint64_t region) const {
    const auto runtime=runtime_.lock();
    if(!runtime || runtime->closed) return Handle<legacy::Asset>::rejected(unavailable<legacy::Asset>(Failure::service_stopped));
    return runtime->legacy.acquire(id,region);
}
PipelineStats AssetClient::stats() const {const auto runtime=runtime_.lock();return runtime ? runtime->pipeline->stats() : PipelineStats{};}
AssetHttpStats AssetClient::http_stats() const {
    const auto runtime=runtime_.lock();if(!runtime)return {};
    return {runtime->meshes.http_stats(),runtime->textures.http_stats(),runtime->materials.http_stats(),
        runtime->animations.http_stats(),runtime->legacy.stats().http};
}
std::uint64_t AssetClient::context_revision() const {const auto runtime=runtime_.lock();return runtime ? runtime->context_revision.load() : 0;}
AssetReport AssetClient::report() const {
    const auto runtime=runtime_.lock();
    return runtime ? AssetReport{runtime->textures.summary(),runtime->meshes.summary(),runtime->materials.summary(),
                                 runtime->legacy.summary(),runtime->animations.summary()} : AssetReport{};
}
DiskCacheStats AssetClient::disk_stats() const {const auto runtime=runtime_.lock();return runtime && runtime->disk ? runtime->disk->stats() : DiskCacheStats{};}
mesh::Stats AssetClient::mesh_stats() const {const auto runtime=runtime_.lock();return runtime ? runtime->meshes.stats() : mesh::Stats{};}
texture::Stats AssetClient::texture_stats() const {const auto runtime=runtime_.lock();return runtime ? runtime->textures.stats() : texture::Stats{};}
material::Stats AssetClient::material_stats() const {const auto runtime=runtime_.lock();return runtime ? runtime->materials.stats() : material::Stats{};}
animation::Stats AssetClient::animation_stats() const {const auto runtime=runtime_.lock();return runtime ? runtime->animations.stats() : animation::Stats{};}
legacy::Stats AssetClient::legacy_stats() const {const auto runtime=runtime_.lock();return runtime ? runtime->legacy.stats() : legacy::Stats{};}
AssetStreamer::AssetStreamer(Sources source,unsigned fetchers,unsigned decoders,std::size_t bytes)
    : runtime_owner_(std::make_shared<AssetRuntime>(std::move(source),fetchers,decoders ? decoders : texture::codec_concurrency()+2,bytes)) {runtime_=runtime_owner_;}
AssetStreamer::~AssetStreamer() {runtime_owner_->shutdown();}
void AssetStreamer::reset_session() {runtime_owner_->meshes.reset();runtime_owner_->textures.reset();runtime_owner_->materials.reset();runtime_owner_->animations.reset();runtime_owner_->legacy.reset();}
void AssetStreamer::teleported() {
    // Until 2026-12-09 a teleport was a reset_session: every request, the carried avatar's among them, came back
    // context_reset and every download began again. Now only what is let go of stops (Cache::release, as the world
    // is cleared). The time is the world's own for a carried avatar (World::drop_carried, in the world worker).
    const auto time=std::chrono::seconds(30);
    runtime_owner_->meshes.hold(self_priority,time);runtime_owner_->textures.hold(self_priority,time);
    runtime_owner_->materials.hold(self_priority,time);runtime_owner_->animations.hold(self_priority,time);
    // Asked of one region's capability: what is in flight was for the region left behind.
    runtime_owner_->legacy.reset();
}
void AssetStreamer::set_test_texture_cache_limits(std::size_t entries,std::size_t bytes) {runtime_owner_->textures.set_cache_limits(entries,bytes);}
void AssetStreamer::on_session_event(const session::Event& event) {
    if (event.teleport_error) return;
    if(event.generation<generation_) return;
    const bool terminal=!event.world && !event.counters && !event.capability_update &&
        (event.state==session::State::offline || event.state==session::State::failed);
    if(event.generation>generation_ || (terminal && !terminal_)) {
        // A new generation while online is a teleport (Session counts one for each); a login follows a terminal event.
        if(generation_ && !terminal_ && !terminal)teleported();else reset_session();
        region_=0;generation_=event.generation;terminal_=terminal;capabilities_ready_=false;capability_revision_=0;
    }
    if(event.capability_update) {
        if(event.asset_context_revision>capability_revision_ || (event.capability_ready && !capabilities_ready_))runtime_owner_->authorization_changed();
        capability_revision_=std::max(capability_revision_,event.asset_context_revision);capabilities_ready_=event.capability_ready;
    }
    if(event.world) if(const auto* movement=std::get_if<session::Movement>(&*event.world)) {
        if(region_ && region_!=movement->region_handle) {runtime_owner_->legacy.reset();runtime_owner_->authorization_changed();}
        region_=movement->region_handle;
    }
}
std::future<bool> AssetStreamer::clear_disk_cache() {
    auto promise=std::make_shared<std::promise<bool>>();auto result=promise->get_future();
    auto control=std::make_shared<Pipeline::Control>();control->priority=100;
    if(!runtime_owner_->disk || !runtime_owner_->pipeline->submit(std::make_shared<Pipeline::Group>(),control,0,
        [cache=runtime_owner_->disk,promise](auto stop) {promise->set_value(cache->clear(stop));return Pipeline::Decode{};},
        [promise]{promise->set_value(false);})) promise->set_value(false);
    return result;
}
Sources cached_sources(Sources source,std::shared_ptr<AssetDiskCache> cache) {
    if(!cache) return source;
    source.disk_cache=cache;
    if(source.mesh_fetch) source.mesh_fetch=[cache,fetch=std::move(source.mesh_fetch)](const auto& id,auto offset,auto size,auto stop) {
        return cache->fetch(AssetKind::mesh,id,offset,size,stop,[&](auto shared_stop){return fetch(id,offset,size,shared_stop);});
    };
    if(source.texture_fetch) source.texture_fetch=[cache,fetch=std::move(source.texture_fetch)](const auto& id,auto offset,auto size,auto stop) {
        return cache->fetch_segments(AssetKind::texture,id,offset,size,stop,[&](auto at,auto length,auto shared_stop){return fetch(id,at,length,shared_stop);});
    };
    if(source.baked_fetch) source.baked_fetch=[cache,fetch=std::move(source.baked_fetch)](const auto& source,auto offset,auto size,auto stop) {
        const auto key=session::baked_cache_key(source);
        if(!key) return fetch(source,offset,size,stop);
        return cache->fetch_segments(AssetKind::baked_texture,*key,offset,size,stop,[&](auto at,auto length,auto shared_stop){return fetch(source,at,length,shared_stop);});
    };
    if(source.material_fetch) source.material_fetch=[cache,fetch=std::move(source.material_fetch)](const auto& id,auto stop) {
        return cache->fetch(AssetKind::material,id,0,2*1024*1024,stop,[&](auto shared_stop){return fetch(id,shared_stop);});
    };
    if(source.animation_fetch) source.animation_fetch=[cache,fetch=std::move(source.animation_fetch)](const auto& id,auto stop) {
        return cache->fetch(AssetKind::animation,id,0,animation::max_encoded_bytes,stop,[&](auto shared_stop){return fetch(id,shared_stop);});
    };
    return source;
}
Sources live_sources(session::Session& session,std::shared_ptr<capture::BundleWriter> bundle) {
    Sources source;
    source.mesh_fetch=[&session](const auto& id,auto offset,auto bytes,auto stop){return session.mesh_range(id,offset,bytes,stop);};
    source.texture_fetch=[&session](const auto& id,auto offset,auto bytes,auto stop){return session.texture_range(id,offset,bytes,stop);};
    source.baked_source=[&session](const auto& avatar,const auto& image,auto slot){return session.baked_source(avatar,image,slot);};
    source.baked_fetch=[&session](const auto& source,auto offset,auto bytes,auto stop){return session.baked_texture_range(source,offset,bytes,stop);};
    source.material_fetch=[&session](const auto& id,auto stop){return session.material_get(id,stop);};
    source.animation_fetch=[&session](const auto& id,auto stop){return session.animation_get(id,stop);};
    source.legacy_fetch=[&session](auto body,auto stop,auto region){return session.legacy_material_post(body,stop,region);};
    if(bundle) {
        source.mesh_ready=[bundle](const auto& id,auto mesh,auto lod){try{bundle->add_mesh(id,std::move(mesh),lod);}catch(...){bundle->fail();}};
        source.mesh_skin_ready=[bundle](const auto& id,const auto& asset){try{bundle->add_mesh(id,asset.mesh,asset.lod,asset.skin,asset.influences);}catch(...){bundle->fail();}};
        source.animation_ready=[bundle](const auto& id,auto clip){try{bundle->add_animation(id,std::move(clip));}catch(...){bundle->fail();}};
        source.texture_ready=[bundle](const auto& id,auto image){try{bundle->add_texture(id,std::move(image));}catch(...){bundle->fail();}};
        source.baked_ready=[bundle](const auto& source,auto image){try{bundle->add_texture(source.image,std::move(image));}catch(...){bundle->fail();}};
        source.material_ready=[bundle](const auto& id,auto value){try{bundle->add_pbr(id,std::move(value));}catch(...){bundle->fail();}};
        source.legacy_ready=[bundle](const auto& id,auto value){try{bundle->add_legacy(id,std::move(value));}catch(...){bundle->fail();}};
        source.mesh_failed=[bundle](const auto& id,auto failure){try{bundle->add_failed_mesh(id,std::move(failure));}catch(...){bundle->fail();}};
        source.material_failed=[bundle](const auto& id,auto body,const auto& diagnostic){try{bundle->add_failed_pbr(id,body,diagnostic);}catch(...){bundle->fail();}};
    }
    return cached_sources(std::move(source),std::make_shared<AssetDiskCache>(DiskCacheConfig{default_asset_cache_directory()}));
}
Sources replay_sources(const std::filesystem::path& directory) {
    Sources source;
    source.animation_lookup=[directory](const auto& id,auto stop) {
        if(stop.stop_requested()) return animation::Asset{animation::State::unavailable};
        auto clip=capture::read_animation(directory,id);
        return clip ? animation::Asset{animation::State::ready,std::move(clip)} : animation::Asset{animation::State::unavailable};
    };
    source.mesh_lookup=[directory](const auto& id,auto stop) {
        if(stop.stop_requested()) return mesh::Asset{mesh::State::unavailable};
        auto value=capture::read_mesh(directory,id);
        if (!value) return mesh::Asset{mesh::State::unavailable};
        mesh::Asset asset{mesh::State::ready,value->lod,std::move(value->data)};
        asset.skin=std::move(value->skin); asset.influences=std::move(value->influences); return asset;
    };
    source.texture_lookup=[directory](const auto& id,auto stop) {
        if(stop.stop_requested()) return texture::Asset{texture::State::unavailable};
        auto value=capture::read_texture(directory,id);
        return value ? texture::Asset{texture::State::ready,std::move(value)} : texture::Asset{texture::State::unavailable};
    };
    source.baked_source=[](const auto& avatar,const auto& image,auto slot) {
        return std::optional{session::BakedTextureSource{avatar,image,session::Uuid{1},slot,1}};
    };
    source.baked_lookup=[lookup=source.texture_lookup](const auto& source,auto stop){return lookup(source.image,stop);};
    source.material_lookup=[directory](const auto& id,auto stop) {
        if(stop.stop_requested()) return material::Asset{material::State::unavailable};
        auto value=capture::read_pbr(directory,id);
        return value ? material::Asset{material::State::ready,std::move(value)} : material::Asset{material::State::unavailable};
    };
    source.legacy_lookup=[directory](const auto& id,auto stop) {
        if(stop.stop_requested()) return legacy::Asset{legacy::State::unavailable};
        auto value=capture::read_legacy(directory,id);
        return value ? legacy::Asset{legacy::State::ready,std::move(value)} : legacy::Asset{legacy::State::unavailable};
    };
    return source;
}
}
