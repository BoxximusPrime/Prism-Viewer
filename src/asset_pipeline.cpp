#include "asset_pipeline.h"
#include "io_counters.h"
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include "asset_priority.h"
#include <algorithm>
#include <stdexcept>

namespace prism::streaming {
namespace {
using Clock=std::chrono::steady_clock;
std::uint64_t micros(Clock::duration d) { return std::chrono::duration_cast<std::chrono::microseconds>(d).count(); }
bool cancelled(const Pipeline::Group& group,const Pipeline::Control& control) {
    return group.cancel.stop_requested() || control.cancel.stop_requested();
}
// What has been fetched and waits to be decoded is held to the pipeline's allowance, and to no less than this. The
// allowance follows free memory: with 1.8 GB of RAM free it was 70 to 100 MB. Until 2026-12-19 a fetch was charged
// the largest payload its kind allows from the moment it started (16 MiB a texture, 9 a mesh) for a first range of
// 32 KiB to 1 MiB, so two or three of the sixteen fetchers ran and a region loaded at a crawl. A fetch in flight is
// charged nothing now: how many run is the worker count's to say, and what they hold is what they asked for.
constexpr std::size_t backlog_floor=std::size_t(64)<<20;
// A queued job is a few hundred bytes, and one refused is an asset not asked for: the count does not follow memory.
constexpr std::size_t queue_ceiling=262144;
std::size_t backlog_limit(std::size_t allowance) {return std::max(allowance,backlog_floor);}
}
Pipeline::Pipeline(unsigned fetchers,unsigned decoders,std::size_t bytes) : byte_limit_(bytes) {
    if (!fetchers || !decoders || fetchers>64 || decoders>16) throw std::invalid_argument("invalid asset worker limits");
    if(!bytes){budget_.emplace(memory::Pool::pipeline);byte_limit_=backlog_limit(budget_->limit());queue_limit_=queue_ceiling;}
    stats_.fetch_workers=fetchers;stats_.decode_workers=decoders;
    for(unsigned i=0;i<fetchers;++i) workers_.emplace_back([this](auto stop){counters::name_thread("Asset fetch");run(stop,false);});
    for(unsigned i=0;i<decoders;++i) workers_.emplace_back([this](auto stop){counters::name_thread("Asset decode");run(stop,true);});
}
Pipeline::~Pipeline() { shutdown(); }
void Pipeline::shutdown() {
    { std::lock_guard lock(mutex_); if(closing_) return; closing_=true; }
    for(auto& worker:workers_) worker.request_stop();
    fetch_changed_.notify_all();decode_changed_.notify_all();
    workers_.clear();
    std::vector<std::shared_ptr<Job>> fetch,decode;
    {std::lock_guard lock(mutex_); fetch.swap(fetch_); decode.swap(decode_); stats_.reserved_bytes=0;}
    for(auto& queue:{&fetch,&decode}) {
        for(auto& job:*queue) {job->fetch={}; job->decode={}; job->failed={}; finish(job);}
        queue->clear();
    }
}
bool Pipeline::submit(std::shared_ptr<Group> group,std::shared_ptr<Control> control,std::size_t bytes,Fetch fetch,std::function<void()> failed) {
    std::lock_guard lock(mutex_);
    if(budget_)byte_limit_=backlog_limit(budget_->limit());
    if(closing_ || fetch_.size()+decode_.size()>=queue_limit_ || group->cancel.stop_requested()) return false;
    auto job=std::make_shared<Job>(Job{group,std::move(control),bytes,std::move(fetch),{},std::move(failed),Clock::now()});
    fetch_.push_back(std::move(job));
    { std::lock_guard group_lock(group->mutex); ++group->jobs; }
    fetch_changed_.notify_one(); return true;
}
void Pipeline::cancel_and_wait(const std::shared_ptr<Group>& group) {
    group->cancel.request_stop();
    {std::lock_guard lock(mutex_);++cancel_pending_;}
    fetch_changed_.notify_all();decode_changed_.notify_all();
    std::unique_lock lock(group->mutex); group->changed.wait(lock,[&]{return !group->jobs;});
}
void Pipeline::cancel(const std::shared_ptr<Control>& control) {
    // Marked, not looked for: the next worker to take a job drops every cancelled one in one pass. Searching the
    // queue here, under the lock that every worker scans the whole queue with, and waking all of them, was a
    // millisecond or more a call with 7,000 fetches queued, and a scene giving up its textures makes thousands of
    // calls at once (2026-11-28, a furniture store: frames of 165 and 229 ms).
    control->cancel.request_stop();
    // The first of a burst wakes a worker. The lock orders the count with a worker's look at it before it waits.
    if(cancel_pending_.fetch_add(1)==0) { {std::lock_guard lock(mutex_);} fetch_changed_.notify_one(); }
}
void Pipeline::purge_cancelled(std::vector<std::shared_ptr<Job>>& purged) {
    const auto purge=[&](auto& queue,bool reserved) {
        for(auto& job:queue) if(cancelled(*job->group,*job->control)) {
            if(reserved) stats_.reserved_bytes-=job->bytes;
            ++stats_.cancelled; purged.push_back(std::move(job));
        }
        std::erase(queue,nullptr);
    };
    purge(fetch_,false); purge(decode_,true);
}
void Pipeline::finish(const std::shared_ptr<Job>& job) {
    std::lock_guard lock(job->group->mutex); --job->group->jobs; job->group->changed.notify_all();
}
PipelineStats Pipeline::stats() const {
    std::lock_guard lock(mutex_); auto result=stats_; result.fetch_queued=fetch_.size(); result.decode_queued=decode_.size();result.reservation_limit=byte_limit_;return result;
}
void Pipeline::trim() {
    {std::lock_guard lock(mutex_);if(budget_)byte_limit_=backlog_limit(budget_->limit());}
    fetch_changed_.notify_all();decode_changed_.notify_all();
}
void Pipeline::set_limit(std::size_t bytes) {
    {std::lock_guard lock(mutex_);budget_.reset();byte_limit_=bytes;}
    fetch_changed_.notify_all();decode_changed_.notify_all();
}
void Pipeline::run(std::stop_token stop,bool decoding) {
#ifdef _WIN32
    // Decoding is CPU-bound background work: yield to the main and render threads.
    if(decoding) SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
#endif
    for(;;) {
        std::shared_ptr<Job> job;
        std::vector<std::shared_ptr<Job>> purged;
        bool reserved=false;
        {
            std::unique_lock lock(mutex_);
            auto& queue=decoding ? decode_ : fetch_;
            auto& changed=decoding ? decode_changed_ : fetch_changed_;
            // A fetch starts while what waits to be decoded is under the limit: the decoders are behind otherwise,
            // and more fetched would only wait in memory. With the backlog full, a wake does not walk the fetch
            // queue, thousands long in a busy arrival, under the lock every request and cancel takes.
            const auto room=[&]{return decoding || stats_.reserved_bytes<byte_limit_;};
            const auto eligible=[&](const auto& item) {
                return cancelled(*item->group,*item->control) || (decoding ? item->group->decoding<item->group->decode_limit : room());
            };
            if(!changed.wait(lock,stop,[&]{return cancel_pending_.load()>0 || (room() && std::any_of(queue.begin(),queue.end(),eligible));})) return;
            if(cancel_pending_.exchange(0)) purge_cancelled(purged);
            const auto now=Clock::now();
            const auto score=[&](const auto& item) {
                if(cancelled(*item->group,*item->control)) return std::int64_t(INT64_MAX);
                const auto age=std::chrono::duration_cast<std::chrono::milliseconds>(now-item->queued).count()/100;
                return std::int64_t(clamp_priority(item->control->priority.load()))+std::min<std::int64_t>(age,max_age_bonus);
            };
            auto best=queue.end(); std::int64_t best_score=0; std::size_t candidates=0;
            for(auto it=queue.begin();it!=queue.end();++it) if(eligible(*it)) {
                ++candidates;
                if(const auto value=score(*it);best==queue.end() || value>best_score) {best=it;best_score=value;}
            }
            if(best==queue.end()) {
                lock.unlock();
                for(auto& item:purged) {item->fetch={}; item->decode={}; item->failed={}; finish(item);}
                continue;
            }
            // More could start than this one: the next worker of this kind is woken for it.
            if(candidates>1) changed.notify_one();
            job=std::move(*best); queue.erase(best);
            stats_.queue_us+=micros(now-job->queued);
            if(decoding) stats_.decode_queue_us+=micros(now-job->queued); else stats_.fetch_queue_us+=micros(now-job->queued);
            if(decoding) { ++stats_.decoding; ++job->group->decoding; reserved=true; }
            else if(!cancelled(*job->group,*job->control)) { ++stats_.fetching; reserved=true; }
        }
        for(auto& item:purged) {item->fetch={}; item->decode={}; item->failed={}; finish(item);}
        purged.clear();
        std::stop_source combined;
        std::stop_callback shutdown(stop,[&]{combined.request_stop();});
        std::stop_callback group_stop(job->group->cancel.get_token(),[&]{combined.request_stop();});
        std::stop_callback request_stop(job->control->cancel.get_token(),[&]{combined.request_stop();});
        const auto begin=Clock::now();
        try {
            if(!combined.stop_requested()) {
                if(decoding) job->decode(combined.get_token());
                else job->decode=job->fetch(combined.get_token());
            }
        } catch(...) { if(!combined.stop_requested() && job->failed) { try {job->failed();} catch(...) {} } }
        bool handed_off=false;
        {
            std::lock_guard lock(mutex_);
            if(decoding) { --job->group->decoding; --stats_.decoding;stats_.decode_us+=micros(Clock::now()-begin);++stats_.decode_completed; }
            else if(reserved) { --stats_.fetching;stats_.fetch_us+=micros(Clock::now()-begin);++stats_.fetch_completed; }
            if(!decoding && job->decode && !combined.stop_requested()) {
                // Charged from here to the end of its decode: what the loader holds for it (its payload), or the
                // most its kind allows where the loader did not say.
                job->bytes=std::min(job->bytes,job->control->retained_bytes.load());
                stats_.reserved_bytes+=job->bytes;stats_.peak_reserved_bytes=std::max(stats_.peak_reserved_bytes,stats_.reserved_bytes);
                job->fetch={}; job->queued=Clock::now(); decode_.push_back(job); handed_off=true;
            } else {
                if(decoding) stats_.reserved_bytes-=job->bytes;
                if(combined.stop_requested()) ++stats_.cancelled; else ++stats_.completed;
            }
            // Room was given back (a fetch may start) and a decode was handed on or a decoder freed: one of each
            // kind looks, not every worker.
            fetch_changed_.notify_one();decode_changed_.notify_one();
        }
        if(!handed_off) {
            // Release loader captures before waking its destructor. Otherwise the
            // final pipeline owner could be released by one of its own workers.
            job->fetch={}; job->decode={}; job->failed={}; finish(job);
        }
    }
}
std::shared_ptr<Pipeline> default_pipeline() {
    static std::mutex mutex; static std::weak_ptr<Pipeline> weak;
    std::lock_guard lock(mutex); auto pipeline=weak.lock();
    if(!pipeline) { pipeline=std::make_shared<Pipeline>(); weak=pipeline; }
    return pipeline;
}
bool transient(const session::HttpResult& result) {
    // cancelled: stopped by something other than the request itself, whose own stop is looked at before this is. The
    // session ends every download in flight at a teleport, and a shared download (AssetDiskCache) can end with the
    // request that began it: published as final, the player's avatar, the one thing asked for on both sides of a
    // teleport, kept the failure for the rest of the session (2026-12-09).
    return result.error==session::HttpError::timeout || result.error==session::HttpError::network ||
        result.error==session::HttpError::not_ready || result.error==session::HttpError::cancelled ||
        (result.error==session::HttpError::status && !result.range_error &&
         (result.status==408 || result.status==429 || result.status==500 || result.status==502 || result.status==503 || result.status==504));
}
session::HttpResult fetch_retry(const std::function<session::HttpResult()>& fetch,std::stop_token stop,FetchObserver observe) {
    session::HttpResult result;std::uint64_t waited=0;
    for(unsigned attempt=0;attempt<4 && !stop.stop_requested();++attempt) {
        const auto begin=Clock::now();result=fetch();
        if(observe)observe(result,micros(Clock::now()-begin),waited,attempt!=0);
        if(!transient(result) || attempt==3) return result;
        std::mutex mutex; std::condition_variable_any changed; std::unique_lock lock(mutex);
        const auto wait_begin=Clock::now();
        changed.wait_for(lock,stop,std::chrono::milliseconds(100u<<(attempt*2)),[]{return false;});
        waited=micros(Clock::now()-wait_begin);
    }
    if(stop.stop_requested()) result.error=session::HttpError::cancelled;
    return result;
}
}
