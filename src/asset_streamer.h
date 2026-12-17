#pragma once
#include "mesh_assets.h"
#include "texture_assets.h"
#include "material_assets.h"
#include "animation_assets.h"
#include "legacy_assets.h"
#include "asset_disk_cache.h"
#include <filesystem>
#include <future>

namespace prism::session { class Session; struct Event; }
namespace prism::capture { class BundleWriter; }
namespace prism::streaming {
struct Sources {
    texture::Decode texture_decode;
    mesh::Fetch mesh_fetch; texture::Fetch texture_fetch; material::Fetch material_fetch; legacy::Fetch legacy_fetch;
    mesh::Lookup mesh_lookup; texture::Lookup texture_lookup; material::Lookup material_lookup; legacy::Lookup legacy_lookup;
    mesh::Ready mesh_ready; texture::Ready texture_ready; material::Ready material_ready; legacy::Ready legacy_ready;
    mesh::Failed mesh_failed; material::Failed material_failed;
    animation::Fetch animation_fetch;
    animation::Lookup animation_lookup;
    animation::Ready animation_ready;
    mesh::ReadySkin mesh_skin_ready;
    using BakedSource=std::function<std::optional<session::BakedTextureSource>(const session::Uuid&,const session::Uuid&,avatar::BakeSlot)>;
    BakedSource baked_source;
    texture::BakedFetch baked_fetch;
    texture::BakedLookup baked_lookup;
    texture::BakedReady baked_ready;
    std::shared_ptr<AssetDiskCache> disk_cache;
};
Sources cached_sources(Sources,std::shared_ptr<AssetDiskCache>);
Sources live_sources(session::Session&,std::shared_ptr<capture::BundleWriter> bundle={});
Sources replay_sources(const std::filesystem::path& directory);
struct MeshDemand { int priority=0; unsigned max_lod=3; bool skin=false; };
struct TextureDemand { int priority=0; unsigned max_dimension=2048; texture::Sampling sampling=texture::Sampling::exact; };
struct AssetReport { AssetSummary textures, meshes, materials, legacy, animations; };

struct AssetRuntime;
// Completion hints are private to each subscriber; polling one cannot drain another.
// Used for meshes and textures (texture hints carry the image UUID, baked or not).
class MeshWatch {
public:
    struct Changes {std::vector<session::Uuid> ids;bool overflow=false;};
    Changes poll();
private:
    friend struct AssetRuntime;
    friend class AssetClient;
    explicit MeshWatch(std::function<void()> wake):wake_(std::move(wake)) {}
    void publish(std::span<const session::Uuid>);
    std::mutex mutex_;
    std::set<session::Uuid> ids_;
    bool overflow_=false;
    std::function<void()> wake_;
};
// Consumer view: requests, private completion hints and read-only statistics.
class AssetClient {
public:
    AssetClient()=default;
    explicit operator bool() const {return !runtime_.expired();}
    Handle<mesh::Asset> request_mesh(const session::Uuid&,MeshDemand={}) const;
    Handle<texture::Asset> request_texture(const session::Uuid&,TextureDemand={}) const;
    Handle<texture::Asset> request_baked_texture(const session::Uuid& avatar,const session::Uuid& image,avatar::BakeSlot,TextureDemand={}) const;
    Handle<material::Asset> request_material(const session::Uuid&,int priority=0) const;
    Handle<animation::Asset> request_animation(const session::Uuid&,int priority=0) const;
    // region: the handle of the region the material's object is in (0: the agent's).
    Handle<legacy::Asset> request_legacy(const session::Uuid&,std::uint64_t region=0) const;
    std::shared_ptr<MeshWatch> watch_meshes(std::function<void()> wake) const;
    // Hints for every texture representation that published a preview, final image or failure.
    std::shared_ptr<MeshWatch> watch_textures(std::function<void()> wake) const;
    // True when both views refer to the same streamer (or are both empty).
    bool same_runtime(const AssetClient& other) const {return !runtime_.owner_before(other.runtime_) && !other.runtime_.owner_before(runtime_);}
    PipelineStats stats() const;
    AssetHttpStats http_stats() const;
    std::uint64_t context_revision() const;
    AssetReport report() const;
    DiskCacheStats disk_stats() const;
    mesh::Stats mesh_stats() const;
    texture::Stats texture_stats() const;
    material::Stats material_stats() const;
    animation::Stats animation_stats() const;
    legacy::Stats legacy_stats() const;
private:
    friend class AssetStreamer;
    explicit AssetClient(std::shared_ptr<AssetRuntime> runtime):runtime_(std::move(runtime)) {}
    std::weak_ptr<AssetRuntime> runtime_;
};
// Only the application owns lifecycle operations. Borrowed clients survive shutdown
// safely, but cannot keep workers running after their owner is destroyed.
class AssetStreamer : public AssetClient {
public:
    // Fetch workers are blocking HTTP requests, shared by every asset kind. Arrival in a busy
    // region is limited by them, not by decoding. For comparison, the reference viewer defaults
    // to 8 texture + 8 mesh connections and allows up to 12 + 32.
    // Measured at 32 on 2026-11-11: all 32 stayed busy and arrival was still fetch-bound, so
    // the count went back to the reference viewer's total rather than add CDN connections.
    static constexpr unsigned default_fetchers=16;
    // decoders=0: sized for the texture codec limit plus two workers for other assets.
    explicit AssetStreamer(Sources,unsigned fetchers=default_fetchers,unsigned decoders=0,std::size_t encoded_bytes=0);
    ~AssetStreamer();
    AssetStreamer(const AssetStreamer&)=delete;
    AssetStreamer& operator=(const AssetStreamer&)=delete;
    AssetClient client() const {return *this;}
    void reset_session();
    // A teleport within one login. Requests stay good: the world lets go of what it no longer wants, and what the
    // player's avatar wears is held until the avatar is back in the world.
    void teleported();
    void on_session_event(const session::Event&);
    std::future<bool> clear_disk_cache();
    void set_test_texture_cache_limits(std::size_t entries,std::size_t bytes);
private:
    std::shared_ptr<AssetRuntime> runtime_owner_;
    std::uint64_t generation_=0,region_=0;
    bool terminal_=true;
    bool capabilities_ready_=false;
    std::uint64_t capability_revision_=0;
};
}
