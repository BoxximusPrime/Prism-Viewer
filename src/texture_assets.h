#pragma once
#include "asset_http_stats.h"

#include "session_http.h"
#include "asset_cache.h"
#include "session_messages.h"
#include "texture_decode.h"
#include "baked_texture.h"
#include <functional>
#include <memory>

namespace prism::streaming { class AssetDiskCache; }
namespace prism::texture {

using Fetch = std::function<session::HttpResult(const session::Uuid&,std::uint64_t,std::size_t,std::stop_token)>;
using Decode = std::function<DecodeResult(std::span<const std::uint8_t>,std::stop_token)>;
enum class State { pending, ready, unavailable, invalid, unsupported, too_large, overflow };
struct Asset { State state = State::pending; std::shared_ptr<const Image> image; bool retryable=false, preview=false;  streaming::Failure failure=streaming::Failure::none;
    bool recovered=false;
    std::string diagnostic;
    streaming::Status status() const {return streaming::asset_status(*this);}
};
using Ready = std::function<void(const session::Uuid&,std::shared_ptr<const Image>)>;
using Lookup = std::function<Asset(const session::Uuid&,std::stop_token)>;
using BakedFetch = std::function<session::HttpResult(const session::BakedTextureSource&,std::uint64_t,std::size_t,std::stop_token)>;
using BakedLookup = std::function<Asset(const session::BakedTextureSource&,std::stop_token)>;
using BakedReady = std::function<void(const session::BakedTextureSource&,std::shared_ptr<const Image>)>;
struct Source {
    session::Uuid image{};
    std::optional<session::BakedTextureSource> baked;
    bool valid() const {return baked ? baked->valid() && baked->image==image :
        std::any_of(image.begin(),image.end(),[](auto b){return b!=0;});}
    auto operator<=>(const Source&) const=default;
};
struct Stats {
    streaming::HttpStats http;
    std::uint64_t requests = 0, http_requests = 0, received_bytes = 0, cache_hits = 0, failures = 0;
    std::uint64_t unavailable = 0, invalid = 0, unsupported = 0, too_large = 0, overflow = 0;
    std::uint64_t http_ok = 0, http_status = 0, http_tls = 0, http_network = 0, http_timeout = 0, http_redirect = 0, http_other = 0;
    unsigned last_http_status = 0, last_http_error = 0, last_native_error = 0, last_range_error = 0;
    unsigned last_failure_status = 0, last_failure_error = 0, last_failure_native_error = 0, last_failure_range_error = 0;
    std::uint64_t decode_us = 0, max_decode_us = 0;
    std::uint64_t encoded_hits=0;
    std::uint64_t recovered=0;
    // Reduced-resolution decodes from a codestream prefix, and the bytes they left unfetched.
    std::uint64_t partial_decodes=0, partial_saved_bytes=0;
    // Block-compressed results (those of them BC1), encode time, and GPU texture bytes saved against RGBA (all levels).
    std::uint64_t compressed=0, compressed_bc1=0, compress_us=0, compressed_saved_bytes=0;
    std::size_t queued = 0, cached_bytes = 0;
    bool failed = false;
};

// Typed format adapter. Lifecycle, interests, cache and scheduling are shared.
class Assets {
public:
    using Handle=streaming::Handle<Asset>;
    Assets(Fetch fetch, std::function<void()> notify, Decode decode={}, Ready ready={}, Lookup lookup={},
           std::shared_ptr<streaming::Pipeline> pipeline={}, BakedFetch baked_fetch={}, BakedReady baked_ready={}, BakedLookup baked_lookup={});
    ~Assets();
    void shutdown();
    Asset request(const session::Uuid& id,streaming::Demand demand={}) { return cache_.request({id},normalize(demand)); }
    Handle acquire(const session::Uuid& id,streaming::Demand demand={}) { return cache_.acquire({id},normalize(demand)); }
    Handle acquire_baked(const session::BakedTextureSource& source,streaming::Demand demand={}) {return cache_.acquire({source.image,source},normalize(demand));}
    void release(const session::Uuid& id,unsigned detail=UINT32_MAX) { cache_.release({id},normalize({0,detail}).detail); }
    void reset() { cache_.reset(); }
    void trim();
    void retry_due() {cache_.retry_due();}
    void authorization_changed() {cache_.authorization_changed();}
    void hold(int priority,std::chrono::steady_clock::duration time) {cache_.hold(priority,time);}
    void set_cache_limits(std::size_t entries,std::size_t bytes) {cache_.set_limits(entries,bytes);}
    void set_notify(std::function<void()> notify) { cache_.set_notify(std::move(notify)); }
    // The disk cache, to keep decoded images in beside the encoded ranges they came from (load, decode).
    void set_decoded_store(std::shared_ptr<streaming::AssetDiskCache> store) { store_=std::move(store); }
    // Image UUIDs of completed representations, including server bakes.
    std::vector<session::Uuid> completed() {
        std::vector<session::Uuid> ids; for(const auto& source:cache_.completed()) ids.push_back(source.image); return ids;
    }
    Stats stats() const { return cache_.stats(); }
    streaming::HttpStats http_stats() const {return cache_.http_stats();}
    streaming::AssetSummary summary() const { return cache_.summary(); }
private:
    static streaming::Demand normalize(streaming::Demand demand) {
        demand.detail=std::clamp(demand.detail,1u,2048u);
        if(demand.variant>unsigned(Sampling::srgb_mips)) demand.variant=unsigned(Sampling::exact);
        return demand;
    }
    using Cache=streaming::Cache<Asset,Stats,Source>;
    session::HttpResult fetch(const Cache::Job&,std::uint64_t,std::size_t,std::stop_token);
    streaming::Pipeline::Decode load(const Cache::Job&,std::stop_token);
    // Extends the codestream prefix to at least `need` bytes (rounded to a range boundary).
    streaming::Pipeline::Decode fetch_remaining(const Cache::Job&,std::shared_ptr<std::vector<std::uint8_t>>,std::uint64_t total,std::uint64_t need,std::stop_token);
    // `partial`: a resolution-ordered prefix decoded at the job's reduced resolution.
    streaming::Pipeline::Decode decode(const Cache::Job&,std::shared_ptr<const std::vector<std::uint8_t>>,bool partial=false);
    void remember(const Source&,std::shared_ptr<const std::vector<std::uint8_t>>,std::uint64_t total);
    void publish(const Cache::Job&,Asset);
    // Block-compresses a prepared scene texture on the decode worker; false when stopped.
    bool compress(const Cache::Job&,Image&,std::stop_token);
    // Whether this job's image is one kept decoded on disk: a compressed scene texture, not the player's own
    // (never compressed), a server bake, or anything while a recording wants whole images.
    bool stored(const Cache::Job&) const;
    std::shared_ptr<streaming::AssetDiskCache> store_;
    Fetch fetch_; Decode decode_; Ready ready_; Lookup lookup_;
    BakedFetch baked_fetch_; BakedReady baked_ready_; BakedLookup baked_lookup_;
    // A complete codestream, or a prefix of one when only lower resolutions were needed.
    struct Encoded {std::shared_ptr<const std::vector<std::uint8_t>> bytes; std::uint64_t total=0; std::list<Source>::iterator order;};
    std::mutex encoded_mutex_;
    memory::Account encoded_budget_{memory::Pool::encoded};
    void trim_encoded(std::size_t needed=0);
    std::map<Source,Encoded> encoded_;
    std::list<Source> encoded_lru_;
    std::size_t encoded_bytes_=0;
    Cache cache_;
};
}
