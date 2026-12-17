#pragma once
#include "asset_http_stats.h"
#include "animation_decode.h"
#include "asset_cache.h"

namespace prism::animation {
enum class State { pending, ready, invalid, unavailable, overflow, too_large, unsupported };
struct Asset {
    State state=State::pending;
    std::shared_ptr<const Clip> clip;
    bool retryable=false;
    streaming::Failure failure=streaming::Failure::none;
    std::string diagnostic;
    streaming::Status status() const {return streaming::asset_status(*this);}
};
using Fetch=std::function<session::HttpResult(const session::Uuid&,std::stop_token)>;
using Lookup=std::function<Asset(const session::Uuid&,std::stop_token)>;
using Ready=std::function<void(const session::Uuid&,std::shared_ptr<const Clip>)>;
struct Stats {
    streaming::HttpStats http;
    std::uint64_t requests=0,cache_hits=0,received_bytes=0,invalid=0,unavailable=0,unsupported=0;
    std::uint64_t http_ok=0,http_status=0,http_network=0,http_tls=0,http_other=0;
    unsigned last_status=0,last_error=0,last_native_error=0;
    unsigned last_failure_status=0,last_failure_error=0,last_failure_native_error=0;
    std::size_t queued=0,cached=0,cached_bytes=0;
    bool failed=false;
};
class Assets {
public:
    using Handle=streaming::Handle<Asset>;
    Assets(Fetch,Ready={},Lookup={},std::shared_ptr<streaming::Pipeline> pipeline={});
    ~Assets();
    Handle acquire(const session::Uuid& id,int priority=0) {return cache_.acquire(id,{priority,0,0});}
    void reset() {cache_.reset();}
    void trim() {cache_.trim();}
    void retry_due() {cache_.retry_due();}
    void authorization_changed() {cache_.authorization_changed();}
    void hold(int priority,std::chrono::steady_clock::duration time) {cache_.hold(priority,time);}
    void shutdown() {cache_.close();}
    Stats stats() const {return cache_.stats();}
    streaming::HttpStats http_stats() const {return cache_.http_stats();}
    streaming::AssetSummary summary() const {return cache_.summary();}
private:
    using Cache=streaming::Cache<Asset,Stats>;
    streaming::Pipeline::Decode load(const Cache::Job&,std::stop_token);
    void publish(const Cache::Job&,Asset);
    Fetch fetch_; Ready ready_; Lookup lookup_;
    Cache cache_;
};
}
