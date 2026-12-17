#pragma once
#include "session_http.h"
#include "asset_status.h"
#include "memory_budget.h"
#include <optional>
#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace prism::streaming {
struct Demand { int priority=0; unsigned detail=UINT32_MAX; unsigned variant=0; };
struct PipelineStats {
    std::size_t fetch_queued=0, decode_queued=0, fetching=0, decoding=0, reserved_bytes=0, peak_reserved_bytes=0;
    std::uint64_t queue_us=0, fetch_queue_us=0, decode_queue_us=0, fetch_us=0, decode_us=0, completed=0, cancelled=0;
    std::uint64_t fetch_completed=0,decode_completed=0;
    unsigned fetch_workers=0,decode_workers=0;
    std::size_t reservation_limit=0;
};
struct FailedAsset {
    session::Uuid id{};
    Failure reason=Failure::none;
    bool retryable=false;
    std::string diagnostic;
};
struct AssetSummary {
    std::size_t pending=0, ready=0, failed=0;
    std::vector<FailedAsset> failures;
    void add(const session::Uuid& id,Status status,std::string_view diagnostic={}) {
        if(status.phase==Phase::pending || status.phase==Phase::preview) ++pending;
        else if(status.phase==Phase::ready) ++ready;
        else if(status.phase==Phase::failed) {
            ++failed;
            if(failures.size()<64) failures.push_back({id,status.failure,status.retryable,std::string(diagnostic.substr(0,192))});
        }
    }
};

// Reservations cover encoded payloads through decode completion. Decoder scratch
// and decoded caches have separate limits; they are not included in this number.
class Pipeline {
public:
    struct Control { std::stop_source cancel; std::atomic_int priority{0}; std::atomic_size_t retained_bytes{SIZE_MAX}; };
    struct Group {
        std::stop_source cancel;
        std::mutex mutex;
        std::condition_variable changed;
        std::size_t jobs=0;
        // Admission is checked under the owning pipeline mutex, before a worker leaves the queue.
        unsigned decode_limit=UINT32_MAX,decoding=0;
    };
    using Decode=std::function<void(std::stop_token)>;
    using Fetch=std::function<Decode(std::stop_token)>;
    explicit Pipeline(unsigned fetchers=8,unsigned decoders=4,std::size_t bytes=0);
    ~Pipeline();
    void shutdown();
    bool submit(std::shared_ptr<Group>,std::shared_ptr<Control>,std::size_t bytes,Fetch,std::function<void()> failed);
    void cancel_and_wait(const std::shared_ptr<Group>&);
    void cancel(const std::shared_ptr<Control>&);
    PipelineStats stats() const;
    void trim();
    void set_limit(std::size_t bytes);
private:
    struct Job {
        std::shared_ptr<Group> group;
        std::shared_ptr<Control> control;
        std::size_t bytes=0;
        Fetch fetch; Decode decode; std::function<void()> failed;
        std::chrono::steady_clock::time_point queued;
    };
    void run(std::stop_token,bool decode);
    void finish(const std::shared_ptr<Job>&);
    void purge_cancelled(std::vector<std::shared_ptr<Job>>& purged);
    mutable std::mutex mutex_;
    // Each kind of worker waits on its own; a change wakes one worker, which wakes the next if there is more to take.
    std::condition_variable_any fetch_changed_,decode_changed_;
    // Requests cancelled since a worker last dropped the cancelled jobs from the queues (cancel).
    std::atomic_size_t cancel_pending_{0};
    std::vector<std::shared_ptr<Job>> fetch_,decode_;
    // No queued fetch reserves less than this: with less room left, a worker has nothing to look for in the queue.
    std::size_t fetch_floor_=SIZE_MAX;
    PipelineStats stats_;
    std::size_t byte_limit_;
    std::size_t queue_limit_=16384; // Explicit test budgets retain their independent queue bound.
    std::optional<memory::Account> budget_;
    bool closing_=false;
    std::vector<std::jthread> workers_;
};
std::shared_ptr<Pipeline> default_pipeline();
bool transient(const session::HttpResult&);
using FetchObserver=std::function<void(const session::HttpResult&,std::uint64_t,std::uint64_t,bool)>;
session::HttpResult fetch_retry(const std::function<session::HttpResult()>&,std::stop_token,FetchObserver={});

struct Lease { std::function<void()> release; ~Lease() { if(release) release(); } };
// Copies share one interest. Independently acquired handles also keep the request
// alive; dropping the last handle cancels work. Handles do not pin decoded bytes.
template<class Asset> class Handle {
public:
    Handle()=default;
    Handle(std::shared_ptr<Lease> lease,std::function<Asset()> read,std::function<void(int)> priority)
        : lease_(std::move(lease)),read_(std::move(read)),priority_(std::move(priority)) {}
    static Handle rejected(Asset result) { return {{},[result=std::move(result)]{return result;},{}}; }
    Asset snapshot() const { return read_ ? read_() : unavailable<Asset>(Failure::no_interest); }
    void set_priority(int value) const { if(priority_) priority_(value); }
    explicit operator bool() const { return bool(lease_); }
private:
    std::shared_ptr<Lease> lease_;
    std::function<Asset()> read_;
    std::function<void(int)> priority_;
};
}
