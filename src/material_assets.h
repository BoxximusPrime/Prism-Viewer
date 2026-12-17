#pragma once
#include "asset_http_stats.h"

#include "material.h"
#include "session_http.h"
#include "asset_cache.h"
#include <functional>
#include <memory>

namespace prism::material {
enum class State { pending, ready, invalid, unavailable, overflow, too_large };
struct Asset { State state=State::pending; std::shared_ptr<const Pbr> value; bool retryable=false;  streaming::Failure failure=streaming::Failure::none;
    streaming::Status status() const {return streaming::asset_status(*this);}
};
using Fetch=std::function<session::HttpResult(const session::Uuid&,std::stop_token)>;
using Ready=std::function<void(const session::Uuid&,std::shared_ptr<const Pbr>)>;
using Failed=std::function<void(const session::Uuid&,std::span<const std::uint8_t>,const ParseDiagnostics&)>;
using Lookup=std::function<Asset(const session::Uuid&,std::stop_token)>;
struct Stats {
    streaming::HttpStats http;
    std::uint64_t requests=0, cache_hits=0, received_bytes=0, invalid=0, unavailable=0;
    std::uint64_t http_ok=0, http_status=0, http_network=0, http_tls=0, http_other=0;
    unsigned last_status=0, last_error=0, last_native_error=0;
    unsigned last_failure_status=0, last_failure_error=0, last_failure_native_error=0;
    std::array<std::uint64_t,unsigned(AssetEncoding::count)> invalid_encodings{};
    std::array<std::uint64_t,unsigned(AssetFailure::count)> invalid_assets{};
    std::array<std::uint64_t,unsigned(GltfFailure::count)> invalid_gltf{};
    std::array<std::uint64_t,unsigned(TextureFailure::count)> invalid_textures{};
    std::array<std::uint64_t,unsigned(UriShape::count)> invalid_uris{};
    ParseDiagnostics last_invalid;
    std::size_t queued=0, cached=0;
    bool failed=false;
};
// Typed format adapter. Lifecycle, interests, cache and scheduling are shared.
class Assets {
public:
    using Handle=streaming::Handle<Asset>;
    Assets(Fetch fetch, std::function<void()> notify={}, Ready ready={}, Lookup lookup={}, Failed failed={},
           std::shared_ptr<streaming::Pipeline> pipeline={});
    ~Assets();
    void shutdown() {cache_.close();}
    Asset request(const session::Uuid& id,streaming::Demand demand={}) { return cache_.request(id,normalize(demand)); }
    Handle acquire(const session::Uuid& id,streaming::Demand demand={}) { return cache_.acquire(id,normalize(demand)); }
    void release(const session::Uuid& id,unsigned detail=UINT32_MAX) { cache_.release(id,normalize({0,detail}).detail); }
    void reset() { cache_.reset(); }
    void trim() { cache_.trim(); }
    void retry_due() {cache_.retry_due();}
    void authorization_changed() {cache_.authorization_changed();}
    void hold(int priority,std::chrono::steady_clock::duration time) {cache_.hold(priority,time);}
    std::vector<session::Uuid> completed() { return cache_.completed(); }
    Stats stats() const { return cache_.stats(); }
    streaming::HttpStats http_stats() const {return cache_.http_stats();}
    streaming::AssetSummary summary() const { return cache_.summary(); }
private:
    static streaming::Demand normalize(streaming::Demand demand) { demand.detail=0; demand.variant=0; return demand; }
    using Cache=streaming::Cache<Asset,Stats>;
    streaming::Pipeline::Decode load(const Cache::Job&,std::stop_token);
    void publish(const Cache::Job&,Asset);
    Fetch fetch_; Ready ready_; Lookup lookup_; Failed failed_;
    Cache cache_;
};
}
