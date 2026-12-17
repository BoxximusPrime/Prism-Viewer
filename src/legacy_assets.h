#pragma once
#include "asset_http_stats.h"

#include "legacy_material.h"
#include "session_http.h"
#include "asset_pipeline.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

namespace prism::legacy {
enum class State { pending, ready, invalid, unavailable, overflow };
struct Asset { State state=State::pending; std::shared_ptr<const Material> value; bool retryable=false;  streaming::Failure failure=streaming::Failure::none;
    streaming::Status status() const {return streaming::asset_status(*this);}
};
// The last argument is the handle of the region to ask (0: the agent's).
using Fetch=std::function<session::HttpResult(std::span<const std::uint8_t>,std::stop_token,std::uint64_t)>;
using Ready=std::function<void(const session::Uuid&,std::shared_ptr<const Material>)>;
using Lookup=std::function<Asset(const session::Uuid&,std::stop_token)>;
struct Stats {
    streaming::HttpStats http;
    std::uint64_t requests=0, cache_hits=0, received_bytes=0, invalid=0, unavailable=0;
    std::uint64_t http_ok=0, http_status=0, http_network=0, http_tls=0, http_other=0;
    unsigned last_status=0, last_error=0, last_native_error=0;
    unsigned last_failure_status=0, last_failure_error=0, last_failure_native_error=0;
    std::size_t queued=0, cached=0; bool failed=false;
};
// RenderMaterials IDs are not ViewerAsset IDs: a region answers only for the materials on its own
// objects. A request names the region its object is in, and a batch goes to one region. An id is a
// hash of the material, so a value from any region serves every user of it; one a region answered
// without (not_found) is asked again of a region that has not been asked, when an object there uses it.
// The worker resets its entire cache at a session boundary.
class Assets {
public:
    Assets(Fetch fetch,std::function<void()> notify={},Ready ready={},Lookup lookup={});
    ~Assets();
    void shutdown();
    using Handle=streaming::Handle<Asset>;
    Handle acquire(const session::Uuid& id,std::uint64_t region=0);
    Asset request(const session::Uuid& id);
    void release(const session::Uuid& id);
    void reset(bool preserve=true); // preserve: materials that have arrived stay
    void trim();
    void retry_due();
    void authorization_changed();
    void set_test_cache_limit(std::size_t entries) {std::lock_guard lock(mutex_);test_entry_limit_=entries;trim_locked();}
    std::vector<session::Uuid> completed();
    Stats stats() const;
    streaming::AssetSummary summary() const;
private:
    struct Hash { std::size_t operator()(const session::Uuid& id) const noexcept; };
    struct Entry { Asset asset; std::uint64_t used=0,epoch=0; std::shared_ptr<std::stop_source> cancel; std::chrono::steady_clock::time_point retry{}; bool legacy=false; std::vector<std::uint64_t> asked; };
    struct Pending { session::Uuid id; std::uint64_t epoch=0; std::shared_ptr<std::stop_source> cancel; std::uint64_t authorization=0,region=0; };
    void run(std::stop_token stop);
    Asset request_impl(const session::Uuid&,bool legacy,std::uint64_t region=0);
    void trim_locked();
    void release_impl(const session::Uuid&,bool legacy);
    Fetch fetch_; std::function<void()> notify_; Ready ready_; Lookup lookup_;
    mutable std::mutex mutex_; std::condition_variable_any changed_;
    std::deque<Pending> queue_; std::deque<session::Uuid> completed_;
    std::unordered_map<session::Uuid,Entry,Hash> entries_;
    memory::Account budget_{memory::Pool::legacy};
    std::size_t entry_limit_=0;
    std::optional<std::size_t> test_entry_limit_;
    std::shared_ptr<std::stop_source> active_cancel_;
    std::vector<std::shared_ptr<std::stop_source>> active_items_;
    Stats stats_; std::uint64_t clock_=0,epoch_=1,authorization_=0; std::jthread worker_;
    struct Access { std::mutex mutex; Assets* owner=nullptr; std::map<session::Uuid,std::weak_ptr<streaming::Lease>> leases; std::uint64_t epoch=1; };
    std::shared_ptr<Access> access_=std::make_shared<Access>();
};
}
