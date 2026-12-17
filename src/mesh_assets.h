#pragma once
#include "asset_http_stats.h"

#include "mesh_decode.h"
#include "session_http.h"
#include "asset_cache.h"
#include "session_messages.h"
#include <functional>
#include <memory>

namespace prism::mesh {

using Fetch = std::function<session::HttpResult(const session::Uuid&,std::uint64_t,std::size_t,std::stop_token)>;
enum class State { pending, ready, rigged, unavailable, too_large, invalid, overflow };
struct Asset { State state = State::pending; unsigned lod = 0; std::shared_ptr<const MeshData> mesh; bool retryable=false;  streaming::Failure failure=streaming::Failure::none;
    std::shared_ptr<const Skin> skin;
    std::shared_ptr<const std::vector<Influence>> influences;
    streaming::Status status() const {return streaming::asset_status(*this);}
};
using Ready = std::function<void(const session::Uuid&,std::shared_ptr<const MeshData>,unsigned)>;
using ReadySkin = std::function<void(const session::Uuid&,const Asset&)>;
using Lookup = std::function<Asset(const session::Uuid&,std::stop_token)>;
using Failed = std::function<void(const session::Uuid&,std::shared_ptr<const DecodeFailure>)>;
struct Stats {
    streaming::HttpStats http;
    std::uint64_t requests = 0, http_requests = 0, received_bytes = 0, cache_hits = 0, failures = 0;
    std::uint64_t rigged = 0, too_large = 0, invalid = 0, unavailable = 0, overflow = 0;
    std::uint64_t uv_fallback_faces = 0;
    std::uint64_t http_ok = 0, http_status = 0, http_tls = 0, http_network = 0, http_timeout = 0, http_redirect = 0, http_other = 0;
    unsigned last_http_status = 0, last_http_error = 0, last_native_error = 0, last_range_error = 0;
    std::size_t queued = 0, cached_bytes = 0;
    bool failed = false;
};

// Typed format adapter. Lifecycle, interests, cache and scheduling are shared.
class Assets {
public:
    using Handle=streaming::Handle<Asset>;
    Assets(Fetch fetch, std::function<void()> notify, Ready ready={}, Lookup lookup={}, Failed failed={},
           std::shared_ptr<streaming::Pipeline> pipeline={},ReadySkin ready_skin={},std::size_t cache_bytes=0);
    ~Assets();
    void shutdown() { cache_.close(); }
    void set_notify(std::function<void()> notify) { cache_.set_notify(std::move(notify)); }
    Asset request(const session::Uuid& id,streaming::Demand demand={}) { return cache_.request(id,normalize(demand)); }
    Handle acquire(const session::Uuid& id,streaming::Demand demand={},bool skin=false) {
        demand=normalize(demand); demand.variant=unsigned(skin); return cache_.acquire(id,demand);
    }
    void release(const session::Uuid& id,unsigned detail=UINT32_MAX) { cache_.release(id,normalize({0,detail}).detail); }
    void reset() { cache_.reset(); }
    void trim() { cache_.trim(); }
    void retry_due() {cache_.retry_due();}
    void authorization_changed() {cache_.authorization_changed();}
    void hold(int priority,std::chrono::steady_clock::duration time) {cache_.hold(priority,time);}
    void set_cache_limits(std::size_t entries,std::size_t bytes) {cache_.set_limits(entries,bytes);}
    std::vector<session::Uuid> completed() { return cache_.completed(); }
    Stats stats() const { return cache_.stats(); }
    streaming::HttpStats http_stats() const {return cache_.http_stats();}
    streaming::AssetSummary summary() const { return cache_.summary(); }
private:
    static streaming::Demand normalize(streaming::Demand demand) { demand.detail=std::min(3u,demand.detail); demand.variant=0; return demand; }
    using Cache=streaming::Cache<Asset,Stats>;
    streaming::Pipeline::Decode load(const Cache::Job&,std::stop_token);
    void publish(const Cache::Job&,Asset);
    Fetch fetch_; Ready ready_; Lookup lookup_; Failed failed_;
    ReadySkin ready_skin_;
    Cache cache_;
};
}
