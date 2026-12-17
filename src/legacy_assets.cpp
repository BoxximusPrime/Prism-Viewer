#include "legacy_assets.h"
#include "io_counters.h"
#include <algorithm>
#include <chrono>

namespace prism::legacy {
std::size_t Assets::Hash::operator()(const session::Uuid& id) const noexcept {
    std::size_t value=14695981039346656037ull; for (auto b:id) { value^=b; value*=1099511628211ull; } return value;
}
Assets::Assets(Fetch fetch,std::function<void()> notify,Ready ready,Lookup lookup)
    : fetch_(std::move(fetch)),notify_(std::move(notify)),ready_(std::move(ready)),lookup_(std::move(lookup)),
      worker_([this](std::stop_token stop){counters::name_thread("Legacy assets");run(stop);}) {access_->owner=this;}
Assets::~Assets() {shutdown();}
void Assets::shutdown() {
    {std::lock_guard lock(access_->mutex); access_->owner=nullptr;}
    worker_.request_stop(); changed_.notify_all(); if(worker_.joinable()) worker_.join();
    reset(false);
}
Assets::Handle Assets::acquire(const session::Uuid& id,std::uint64_t region) {
    std::lock_guard lock(access_->mutex);
    if(!access_->owner) return Handle::rejected(streaming::unavailable<Asset>(streaming::Failure::service_stopped));
    auto lease=access_->leases[id].lock(); const auto epoch=access_->epoch;
    const std::weak_ptr<Access> weak=access_;
    if(!lease) {
        std::erase_if(access_->leases,[](const auto& item){return item.second.expired();});
        if(access_->leases.size()>=budget_.limit()/2048) return Handle::rejected(Asset{State::overflow});
        lease=std::make_shared<streaming::Lease>();
        lease->release=[weak,id,epoch] {if(auto access=weak.lock()) {std::lock_guard lock(access->mutex);
            if(access->owner && epoch==access->epoch) access->owner->release_impl(id,false);}};
        access_->leases[id]=lease;
    }
    request_impl(id,false,region);
    return {lease,[weak,id,epoch,region] {
        if(auto access=weak.lock()) {std::lock_guard lock(access->mutex);
            if(!access->owner) return streaming::unavailable<Asset>(streaming::Failure::service_stopped);
            if(epoch==access->epoch) return access->owner->request_impl(id,false,region);
            return streaming::unavailable<Asset>(streaming::Failure::context_reset);}
        return streaming::unavailable<Asset>(streaming::Failure::service_stopped);
    },{}};
}
Asset Assets::request(const session::Uuid& id) { return request_impl(id,true); }
void Assets::trim_locked() {
    budget_.usage(entries_.size()*(sizeof(Entry)+sizeof(Material)+128));entry_limit_=test_entry_limit_.value_or(budget_.limit()/4096);
    while(entries_.size()>entry_limit_) {
        auto victim=entries_.end();
        for(auto it=entries_.begin();it!=entries_.end();++it)
            if(it->second.asset.state!=State::pending && (victim==entries_.end() || it->second.used<victim->second.used))victim=it;
        if(victim==entries_.end())break;entries_.erase(victim);
    }
    budget_.usage(entries_.size()*(sizeof(Entry)+sizeof(Material)+128));
}
void Assets::trim(){std::lock_guard lock(mutex_);trim_locked();}
void Assets::authorization_changed() {
    std::lock_guard lock(mutex_);++authorization_;
    // As streaming::Cache::authorization_changed: a fetch the capability was not there for is asked again now.
    for(auto& [id,entry]:entries_)
        if(entry.asset.failure==streaming::Failure::access_denied || entry.asset.failure==streaming::Failure::unavailable || entry.asset.retryable) {
            entry.asset.retryable=true;entry.retry=std::chrono::steady_clock::now();
        }
}
void Assets::retry_due() {
    std::lock_guard access_lock(access_->mutex);
    std::vector<session::Uuid> due;
    {
        std::lock_guard lock(mutex_);const auto now=std::chrono::steady_clock::now();
        for(const auto& [id,entry]:entries_)if(entry.asset.retryable && now>=entry.retry) {
            const auto lease=access_->leases.find(id);
            if(entry.legacy || (lease!=access_->leases.end() && !lease->second.expired())) {due.push_back(id);if(due.size()==256)break;}
        }
    }
    for(const auto& id:due)request_impl(id,false);
}
Asset Assets::request_impl(const session::Uuid& id,bool legacy,std::uint64_t region) {
    if (std::none_of(id.begin(),id.end(),[](auto b){return b!=0;})) return {State::invalid};
    std::unique_lock lock(mutex_); if (stats_.failed) return {State::unavailable};
    trim_locked();
    std::vector<std::uint64_t> asked;
    if (auto found=entries_.find(id);found!=entries_.end()) {
        auto& entry=found->second;
        const bool retry=entry.asset.retryable && std::chrono::steady_clock::now()>=entry.retry;
        // The region asked did not have it, and this caller's object is in one that has not been asked.
        const bool elsewhere=region && entry.asset.failure==streaming::Failure::not_found && entry.asked.size()<16 &&
            std::find(entry.asked.begin(),entry.asked.end(),region)==entry.asked.end();
        if(retry || elsewhere) {
            legacy|=entry.legacy;asked=std::move(entry.asked);
            if(!region && !asked.empty())region=asked.back(); // a retry with no caller asks where it asked last
            entries_.erase(found);
        }
        else {
        found->second.legacy|=legacy;
        found->second.used=++clock_; if (found->second.asset.state==State::ready) ++stats_.cache_hits;
        return found->second.asset;
        }
    }
    if (entries_.size()>=entry_limit_) {
        auto victim=entries_.end();
        for (auto it=entries_.begin();it!=entries_.end();++it)
            if (it->second.asset.state!=State::pending && (victim==entries_.end() || it->second.used<victim->second.used)) victim=it;
        if (victim==entries_.end()) return {State::overflow}; entries_.erase(victim);
    }
    if (queue_.size()>=entry_limit_) return {State::overflow};
    auto cancel=std::make_shared<std::stop_source>();
    std::erase(asked,region);asked.push_back(region);
    entries_.emplace(id,Entry{{State::pending},++clock_,epoch_,cancel,{},legacy,std::move(asked)}); queue_.push_back({id,epoch_,std::move(cancel),authorization_,region});
    ++stats_.requests; changed_.notify_all(); return {State::pending};
}
void Assets::release(const session::Uuid& id) {
    std::lock_guard access_lock(access_->mutex); release_impl(id,true);
}
void Assets::release_impl(const session::Uuid& id,bool legacy) {
    std::lock_guard lock(mutex_); const auto found=entries_.find(id);
    if(found==entries_.end()) return;
    if(legacy) found->second.legacy=false;
    const auto lease=access_->leases.find(id);
    if(found->second.legacy || (lease!=access_->leases.end() && !lease->second.expired()) || found->second.asset.state!=State::pending) return;
    const auto cancel=found->second.cancel; cancel->request_stop(); entries_.erase(found);
    std::erase_if(queue_,[&](const Pending& item){return item.cancel==cancel;}); changed_.notify_all();
    if (active_cancel_ && std::all_of(active_items_.begin(),active_items_.end(),[](const auto& item){return item->stop_requested();}))
        active_cancel_->request_stop();
}
void Assets::reset(bool preserve) {
    {std::lock_guard lock(access_->mutex); ++access_->epoch; access_->leases.clear();}
    std::lock_guard lock(mutex_); ++epoch_;
    for (auto& [id,entry]:entries_) if (entry.cancel) entry.cancel->request_stop();
    if (active_cancel_) active_cancel_->request_stop();
    // A material is the same in every region (its id is made from what it holds; the region is only where to ask):
    // one that has arrived stays, so what the player's avatar wears has its materials on the far side of a teleport
    // or a crossing without asking a region that may not have been sent the attachments yet.
    std::erase_if(entries_,[&](auto& item){item.second.legacy=false;return !preserve || item.second.asset.state!=State::ready;});
    queue_.clear(); completed_.clear(); budget_.usage(entries_.size()*(sizeof(Entry)+sizeof(Material)+128));changed_.notify_all();
}
std::vector<session::Uuid> Assets::completed() {
    std::lock_guard lock(mutex_); std::vector<session::Uuid> result(completed_.begin(),completed_.end());
    completed_.clear(); changed_.notify_all(); return result;
}
Stats Assets::stats() const { std::lock_guard lock(mutex_); auto result=stats_; result.queued=queue_.size(); result.cached=entries_.size(); return result; }
streaming::AssetSummary Assets::summary() const {
    std::lock_guard access_lock(access_->mutex); std::lock_guard lock(mutex_); streaming::AssetSummary result;
    for(const auto& [id,entry]:entries_) {
        const auto lease=access_->leases.find(id);
        if(entry.legacy || (lease!=access_->leases.end() && !lease->second.expired())) result.add(id,entry.asset.status());
    }
    return result;
}
void Assets::run(std::stop_token stop) {
    try {
        auto next_request=std::chrono::steady_clock::time_point{};
        while (!stop.stop_requested()) {
            std::vector<Pending> batch; std::shared_ptr<std::stop_source> batch_cancel; std::uint64_t region=0;
            { std::unique_lock lock(mutex_); if (!changed_.wait(lock,stop,[&]{return !queue_.empty();})) break;
              // One region answers a batch: the oldest request's, and whatever else waits for it.
              region=queue_.front().region;
              const auto count=std::size_t(lookup_ ? 1 : 50);
              for (auto it=queue_.begin();it!=queue_.end() && batch.size()<count;) {
                  if (it->region!=region) {++it;continue;}
                  auto item=std::move(*it); it=queue_.erase(it);
                  if (!item.cancel->stop_requested()) batch.push_back(std::move(item)); }
              if (batch.empty()) continue;
              active_cancel_=batch_cancel=std::make_shared<std::stop_source>(); active_items_.clear();
              for (const auto& item:batch) active_items_.push_back(item.cancel);
            }
            std::stop_source combined;
            std::stop_callback shutdown(stop,[&]{combined.request_stop();});
            std::stop_callback cancelled(batch_cancel->get_token(),[&]{combined.request_stop();});
            const auto job_stop=combined.get_token();
            if (job_stop.stop_requested()) { std::lock_guard lock(mutex_); active_cancel_.reset(); active_items_.clear(); continue; }
            session::HttpResult response; std::map<session::Uuid,Material> decoded; bool invalid=false;
            Asset lookup_asset{State::unavailable};
            if (lookup_) lookup_asset=lookup_(batch.front().id,job_stop);
            else {
              std::vector<session::Uuid> ids; ids.reserve(batch.size()); for (const auto& item:batch) ids.push_back(item.id);
              if (const auto request=make_request(ids)) {
                const auto bytes=std::span(reinterpret_cast<const std::uint8_t*>(request->data()),request->size());
                auto waiting=std::chrono::steady_clock::now();
                for (unsigned attempt=0;attempt<4 && !job_stop.stop_requested();++attempt) {
                    { std::unique_lock lock(mutex_);
                      changed_.wait_until(lock,job_stop,next_request,[]{return false;}); }
                    if (job_stop.stop_requested()) break;
                    const auto begin=std::chrono::steady_clock::now();
                    response=fetch_ ? fetch_(bytes,job_stop,region) : session::HttpResult{};
                    const auto finished=std::chrono::steady_clock::now();
                    {std::lock_guard lock(mutex_);streaming::record_http(stats_,response,
                        std::chrono::duration_cast<std::chrono::microseconds>(finished-begin).count(),
                        attempt ? std::chrono::duration_cast<std::chrono::microseconds>(begin-waiting).count() : 0,attempt!=0);}
                    waiting=finished;
                    if (response.error!=session::HttpError::not_ready && response.error!=session::HttpError::capability_unavailable)
                        next_request=std::chrono::steady_clock::now()+std::chrono::seconds(1);
                    if (!streaming::transient(response)) break;
                    std::unique_lock lock(mutex_); changed_.wait_for(lock,job_stop,std::chrono::milliseconds(500),[]{return false;});
                }
                if (response.error==session::HttpError::none && !job_stop.stop_requested()) {
                    const std::string_view xml(reinterpret_cast<const char*>(response.body.data()),response.body.size());
                    auto parsed=parse_response(xml,ids); if (parsed) decoded=std::move(*parsed); else invalid=true;
                }
              } else invalid=true;
            }
            if (stop.stop_requested()) break;
            { std::lock_guard lock(mutex_); active_cancel_.reset(); active_items_.clear();
              if (job_stop.stop_requested()) continue;

            }
            for (const auto& pending:batch) {
                Asset published{State::unavailable};
                if (lookup_) published=lookup_asset;
                else if (invalid) published.state=State::invalid;
                else if (const auto found=decoded.find(pending.id);found!=decoded.end()) published={State::ready,std::make_shared<Material>(found->second)};
                if(!lookup_ && published.state==State::unavailable) {published.retryable=streaming::transient(response);published.failure=streaming::http_failure(response);}
                // The region answered, and without this one: it is on none of that region's objects.
                if(!lookup_ && published.state==State::unavailable && response.error==session::HttpError::none) published.failure=streaming::Failure::not_found;
                if (published.state==State::ready && ready_ && !job_stop.stop_requested() && !pending.cancel->stop_requested()) ready_(pending.id,published.value);
                { std::lock_guard lock(mutex_); const auto found=entries_.find(pending.id);
                  if (job_stop.stop_requested() || pending.cancel->stop_requested() || found==entries_.end() ||
                      found->second.epoch!=pending.epoch || found->second.cancel!=pending.cancel) continue;
                  if (published.state==State::invalid) ++stats_.invalid; if (published.state==State::unavailable) ++stats_.unavailable;
                  const bool stale_denial=published.failure==streaming::Failure::access_denied && pending.authorization!=authorization_;
                  if(stale_denial)published.retryable=true;
                  found->second.asset=published; found->second.used=++clock_;
                  found->second.retry=std::chrono::steady_clock::now()+(stale_denial ? std::chrono::seconds(0) : std::chrono::seconds(5)); }
                { std::lock_guard lock(mutex_); const auto found=entries_.find(pending.id);
                  if (job_stop.stop_requested() || pending.cancel->stop_requested() || found==entries_.end() ||
                      found->second.epoch!=pending.epoch || found->second.cancel!=pending.cancel) continue;
                  if(completed_.size()>=std::max<std::size_t>(1,entry_limit_)) completed_.pop_front();
                  completed_.push_back(pending.id); }
            }
            if (notify_) notify_();
        }
    } catch (...) {
        { std::lock_guard lock(mutex_); stats_.failed=true; completed_.clear(); queue_.clear();
          for (auto& [id,entry]:entries_) if (entry.asset.state==State::pending) { entry.asset.state=State::unavailable; completed_.push_back(id); } }
        if (notify_) notify_();
    }
}
}
