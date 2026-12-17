#pragma once
#include "memory_budget.h"
#include <list>
#include <optional>
#include "asset_pipeline.h"
#include "session_messages.h"
#include <algorithm>
#include <deque>
#include <map>
#include <set>

namespace prism::streaming {
// Shared lifecycle for typed loaders. Snapshot reads never invoke callbacks.
// Legacy request/release is one interest; acquired handles are a separate interest.
template<class Asset,class Stats,class Id=session::Uuid> class Cache {
    using Status=decltype(Asset{}.state);
    using Clock=std::chrono::steady_clock;
    struct Key { Id id; unsigned detail; unsigned variant=0; auto operator<=>(const Key&) const=default; };
public:
    struct Job { Id id; unsigned detail; std::uint64_t epoch; std::shared_ptr<Pipeline::Control> control; unsigned variant=0; std::uint64_t authorization=0; };
    using Load=std::function<Pipeline::Decode(const Job&,std::stop_token)>;
private:
    struct Entry {
        Asset asset;
        std::size_t bytes=0,required=0;
        typename std::list<Key>::iterator lru;
        bool in_lru=false;
        bool queued=false,legacy=false,incomplete=false;
        int priority=0;
        std::shared_ptr<Pipeline::Control> control;
        Clock::time_point retry{};
        std::uint8_t failures=0; // failed fetches in a row: each doubles the wait before the next
    };
    struct Data : std::enable_shared_from_this<Data> {
        mutable std::mutex mutex;
        std::map<Key,Entry> entries;
        std::list<Key> lru;
        struct Interest { std::weak_ptr<Lease> lease; std::shared_ptr<std::atomic_int> priority; bool held=false; };
        std::map<Key,std::vector<Interest>> leases;
        std::vector<std::shared_ptr<Lease>> held; // the cache's own interests (Cache::hold), let go at held_until
        Clock::time_point held_until{};
        std::deque<Id> completed;
        std::set<Id> announced;
        std::shared_ptr<Pipeline> pipeline;
        std::shared_ptr<Pipeline::Group> group=std::make_shared<Pipeline::Group>();
        std::size_t entry_limit,byte_limit,reservation,cached=0,interests=0;
        std::uint64_t epoch=1;
        std::uint64_t authorization=0;
        std::optional<memory::Account> memory;
        bool closed=false;
        Stats stats;
        Load load;
        std::function<void()> notify;
        std::function<bool(const Asset&)> pinned;

        void account() {
            if(memory)memory->usage(cached+entries.size()*(sizeof(Entry)+sizeof(Key)+64)+interests*256);
        }
        void touch(const Key& key,Entry& entry) {
            // What is still loading is never given up (evict) and sat at the front of the list: with thousands
            // queued, each image published walked past all of them, a lookup each, under the lock every request
            // takes (2026-12-06). It joins the list when it is published.
            if(entry.asset.state==Status::pending || entry.incomplete) {
                if(entry.in_lru) {lru.erase(entry.lru);entry.in_lru=false;}
                return;
            }
            if(entry.in_lru)lru.splice(lru.end(),lru,entry.lru);
            else {lru.push_back(key);entry.lru=std::prev(lru.end());entry.in_lru=true;}
        }
        auto erase(typename std::map<Key,Entry>::iterator it) {
            if(it->second.in_lru)lru.erase(it->second.lru);
            cached-=it->second.bytes;return entries.erase(it);
        }
        void sync_budget() {
            account();
            if(memory) {byte_limit=memory->limit();entry_limit=byte_limit/4096;}
            evict(0,false);
            while(entries.size()>entry_limit)if(!evict(0,true))break;
            account();
        }

        int priority(const Key& key,int base) {
            if(auto it=leases.find(key);it!=leases.end()) {
                std::erase_if(it->second,[](const auto& item){return item.lease.expired();});
                for(const auto& item:it->second) if(!item.lease.expired()) base=std::max(base,item.priority->load());
            }
            return base;
        }

        bool evict(std::size_t need,bool slot,const Key* keep=nullptr) {
            if(need>byte_limit) return false;
            // One walk for all that must go: starting again for each passed every image in use again, a lookup each.
            auto order=lru.begin();
            while(cached>byte_limit-need || (slot && entries.size()>=entry_limit)) {
                auto victim=entries.end();
                for(;order!=lru.end() && victim==entries.end();++order) {
                    auto it=entries.find(*order);
                    if((!keep || it->first!=*keep) && it->second.asset.state!=Status::pending && !it->second.incomplete &&
                       (!pinned || !pinned(it->second.asset))) victim=it;
                }
                if(victim==entries.end()) return false;
                erase(victim);
            }
            return true;
        }
        Asset request_locked(const Key& key,int priority,bool legacy) {
            if(closed) return unavailable<Asset>(Failure::service_stopped);
            sync_budget();
            const bool valid_id=[&] {
                if constexpr(requires {key.id.valid();}) return key.id.valid();
                else return std::any_of(key.id.begin(),key.id.end(),[](auto b){return b!=0;});
            }();
            if(!valid_id) return Asset{Status::invalid};
            auto found=entries.find(key);
            if(found!=entries.end()) {
                auto& entry=found->second; touch(key,entry); entry.legacy|=legacy;
                if(legacy) entry.priority=priority;
                if(entry.control) entry.control->priority=this->priority(key,entry.legacy ? entry.priority : -100);
                const bool pressure=entry.asset.state==Status::overflow && entry.required;
                const bool retry=(entry.asset.retryable || (entry.asset.state==Status::overflow && !entry.required)) && Clock::now()>=entry.retry;
                if(!pressure && !retry) {
                    if(entry.asset.state==Status::ready) ++stats.cache_hits;
                    return entry.asset;
                }
                if(pressure && !evict(entry.required,false,&key)) return entry.asset;
                cached-=entry.bytes; entry.bytes=0; entry.required=0; entry.asset={};
            } else {
                if(!evict(0,true)) return Asset{Status::overflow};
                found=entries.emplace(key,Entry{}).first; found->second.legacy=legacy;touch(key,found->second);
            }
            if(legacy) found->second.priority=priority;
            auto control=std::make_shared<Pipeline::Control>(); control->priority=this->priority(key,found->second.legacy ? found->second.priority : -100);
            found->second.control=control; found->second.queued=true;touch(key,found->second);account();
            Job job{key.id,key.detail,epoch,control,key.variant,authorization};
            const auto self=this->shared_from_this();
            if(!pipeline->submit(group,control,reservation,[self,job](auto stop) {
                { std::lock_guard lock(self->mutex); auto it=self->entries.find({job.id,job.detail,job.variant});
                  if(!self->valid(job,it)) return Pipeline::Decode{};
                  it->second.queued=false; }
                return self->load(job,stop);
            },[self,job]{self->publish(job,unavailable<Asset>(Failure::internal),0);} )) {
                found->second.asset={Status::overflow}; found->second.queued=false;touch(key,found->second);
                found->second.retry=Clock::now()+std::chrono::milliseconds(250);
            } else ++stats.requests;
            return found->second.asset;
        }
        bool valid(const Job& job,typename std::map<Key,Entry>::iterator it) {
            return !closed && job.epoch==epoch && it!=entries.end() && it->second.control==job.control && !job.control->cancel.stop_requested();
        }
        void publish(const Job& job,Asset asset,std::size_t bytes,bool final=true) {
            std::function<void()> wake;
            {
                std::lock_guard lock(mutex); const Key key{job.id,job.detail,job.variant}; auto it=entries.find(key);
                if(!valid(job,it)) return;
                cached-=it->second.bytes;it->second.bytes=0;it->second.required=0;
                it->second.incomplete=!final;
                if(memory)byte_limit=memory->limit();
                // Capacity pressure can recover; only the codec decides that an
                // individual asset is malformed or exceeds its format bound.
                if(!evict(bytes,false,&key)) { it->second.required=bytes; asset={Status::overflow}; }
                else { it->second.bytes=bytes; cached+=bytes; }
                const bool stale_denial=asset.failure==Failure::access_denied && job.authorization!=authorization;
                if(stale_denial)asset.retryable=true;
                it->second.asset=std::move(asset); it->second.queued=false;touch(key,it->second);account();
                // A failed fetch waits 5 s, then twice as long each time it fails again, up to 5 minutes.
                auto& failures=it->second.failures;failures=it->second.asset.retryable ? std::uint8_t(std::min(failures+1,7)) : std::uint8_t(0);
                it->second.retry=Clock::now()+std::min<std::chrono::seconds>(std::chrono::seconds(5<<std::max(failures-1,0)),std::chrono::minutes(5));
                if(stale_denial)it->second.retry=Clock::now();
                if(announced.insert(job.id).second) {
                    if(completed.size()>=std::max<std::size_t>(1,entry_limit*2)) { announced.erase(completed.front()); completed.pop_front(); }
                    completed.push_back(job.id);
                }
                wake=notify;
            }
            if(wake) wake();
        }
        void release(const Key& key,bool legacy,std::uint64_t generation) {
            std::unique_lock lock(mutex); if(generation!=epoch || closed) return;
            if(!legacy) {
                --interests;
                if(auto it=leases.find(key);it!=leases.end()) {
                    std::erase_if(it->second,[](const auto& item){return item.lease.expired();});
                    if(it->second.empty()) leases.erase(it);
                }
            }
            const auto it=entries.find(key); if(it==entries.end()) return;
            if(legacy) it->second.legacy=false;
            const auto lease=leases.find(key);
            if(it->second.legacy || (lease!=leases.end() && std::any_of(lease->second.begin(),lease->second.end(),[](const auto& item){return !item.lease.expired();}))) {
                if(it->second.control) it->second.control->priority=priority(key,it->second.legacy ? it->second.priority : -100);
                return;
            }
            if(it->second.asset.state==Status::pending || it->second.incomplete) {
                const auto control=it->second.control; erase(it);account();
                lock.unlock(); pipeline->cancel(control);
            }
        }
    };
    std::shared_ptr<Data> data_;
public:
    Cache(std::shared_ptr<Pipeline> pipeline,std::size_t entries,std::size_t bytes,std::size_t reservation,
          Load load,std::function<void()> notify={},std::function<bool(const Asset&)> pinned={},
          std::optional<memory::Pool> pool={},unsigned decode_limit=UINT32_MAX) : data_(std::make_shared<Data>()) {
        data_->pipeline=pipeline ? std::move(pipeline) : default_pipeline();
        data_->group->decode_limit=std::max(1u,decode_limit);
        data_->entry_limit=entries; data_->byte_limit=bytes; data_->reservation=reservation;
        data_->load=std::move(load); data_->notify=std::move(notify); data_->pinned=std::move(pinned);
        if(pool)data_->memory.emplace(*pool);
        data_->sync_budget();
    }
    ~Cache() { close(); }
    Cache(const Cache&)=delete;
    Cache& operator=(const Cache&)=delete;
    void set_notify(std::function<void()> notify) { std::lock_guard lock(data_->mutex); data_->notify=std::move(notify); }
    void trim() {std::lock_guard lock(data_->mutex);data_->sync_budget();}
    void retry_due() {
        std::vector<std::shared_ptr<Lease>> expired; // let go after the lock: a lease's release takes it
        std::lock_guard lock(data_->mutex);if(data_->closed)return;
        std::vector<Key> due;const auto now=Clock::now();
        if(!data_->held.empty() && now>=data_->held_until)expired.swap(data_->held);
        for(const auto& [key,entry]:data_->entries) {
            if((!entry.asset.retryable && !(entry.asset.state==Status::overflow && !entry.required)) || entry.retry>now)continue;
            const auto leases=data_->leases.find(key);
            if(entry.legacy || (leases!=data_->leases.end() && std::any_of(leases->second.begin(),leases->second.end(),[](const auto& item){return !item.lease.expired();}))) {
                due.push_back(key);if(due.size()==256)break;
            }
        }
        for(const auto& key:due)data_->request_locked(key,0,false);
    }
    // New capabilities, or another region's. What failed for want of them is asked again now: a denial, a fetch the
    // capability was not there for, and whatever was already waiting to be tried again, whose wait (up to five
    // minutes) was counted against the service that has gone.
    void authorization_changed() {
        std::lock_guard lock(data_->mutex);++data_->authorization;
        for(auto& [key,entry]:data_->entries)
            if(entry.asset.failure==Failure::access_denied || entry.asset.failure==Failure::unavailable || entry.asset.retryable) {
                entry.asset.retryable=true;entry.retry=Clock::now();entry.failures=0;
            }
    }
    // A teleport lets go of the world and, with it, of each request for what was in it: a download nothing wants any
    // more is dropped where it waits (release). What the player's avatar wears is wanted again as soon as the avatar
    // is put back (World::carry_in), so the cache keeps an interest of its own in each request wanted at `priority`
    // or above, for `time`: the download goes on through the gap and is there for whoever asks again.
    void hold(int priority,Clock::duration time) {
        std::vector<std::shared_ptr<Lease>> old; // let go after the lock: a lease's release takes it
        std::lock_guard lock(data_->mutex);if(data_->closed)return;
        old.swap(data_->held);data_->held_until=Clock::now()+time;
        const std::weak_ptr<Data> weak=data_;const auto epoch=data_->epoch;
        for(auto& [key,interests]:data_->leases) {
            std::optional<int> wanted; // by something other than an earlier hold
            for(const auto& item:interests)if(!item.held && !item.lease.expired())wanted=std::max(wanted.value_or(item.priority->load()),item.priority->load());
            if(!wanted || *wanted<priority)continue;
            auto lease=std::make_shared<Lease>();
            lease->release=[weak,key=key,epoch]{if(auto data=weak.lock()) data->release(key,false,epoch);};
            interests.push_back({lease,std::make_shared<std::atomic_int>(*wanted),true});++data_->interests;
            data_->held.push_back(std::move(lease));
        }
    }
    void set_limits(std::size_t entries,std::size_t bytes) {
        std::lock_guard lock(data_->mutex);data_->memory.reset();
        data_->entry_limit=entries;data_->byte_limit=bytes;data_->sync_budget();
    }
    void close() {
        std::vector<std::shared_ptr<Lease>> held;
        { std::lock_guard lock(data_->mutex); data_->closed=true; held.swap(data_->held); }
        held.clear();
        data_->pipeline->cancel_and_wait(data_->group);
        std::lock_guard lock(data_->mutex);
        data_->entries.clear();data_->lru.clear();data_->leases.clear();data_->completed.clear();data_->announced.clear();data_->cached=0;data_->interests=0;data_->account();
    }
    Asset request(const Id& id,Demand demand={}) {
        std::lock_guard lock(data_->mutex); return data_->request_locked({id,demand.detail,demand.variant},demand.priority,true);
    }
    Handle<Asset> acquire(const Id& id,Demand demand={}) {
        std::lock_guard lock(data_->mutex); const Key key{id,demand.detail,demand.variant};
        if(data_->closed) return Handle<Asset>::rejected(unavailable<Asset>(Failure::service_stopped));
        const std::weak_ptr<Data> weak=data_; const auto epoch=data_->epoch;
        data_->sync_budget();
        if(data_->interests>=data_->entry_limit*16) return Handle<Asset>::rejected(Asset{Status::overflow});
        auto lease=std::make_shared<Lease>();
        auto priority=std::make_shared<std::atomic_int>(demand.priority);
        lease->release=[weak,key,epoch]{if(auto data=weak.lock()) data->release(key,false,epoch);};
        data_->leases[key].push_back({lease,priority});
        ++data_->interests;
        data_->request_locked(key,demand.priority,false);
        return {lease,[weak,key,epoch] {
            if(auto data=weak.lock()) { std::lock_guard lock(data->mutex);
                if(data->closed) return unavailable<Asset>(Failure::service_stopped);
                if(epoch==data->epoch) return data->request_locked(key,0,false);
                return unavailable<Asset>(Failure::context_reset); }
            return unavailable<Asset>(Failure::service_stopped);
        },[weak,key,epoch,priority](int value) {
            if (priority->exchange(value)==value) return;
            if(auto data=weak.lock()) { std::lock_guard lock(data->mutex);
                if(epoch==data->epoch) if(auto it=data->entries.find(key);it!=data->entries.end() && it->second.control)
                    it->second.control->priority=data->priority(key,it->second.legacy ? it->second.priority : -100); }
        }};
    }
    void release(const Id& id,unsigned detail=0) { data_->release({id,detail},true,generation()); }
    std::uint64_t generation() const { std::lock_guard lock(data_->mutex); return data_->epoch; }
    void reset(bool preserve=true) {
        std::vector<std::shared_ptr<Pipeline::Control>> cancelled;
        std::vector<std::shared_ptr<Lease>> held; // let go after the lock; of the epoch ending here, they release nothing
        std::unique_lock lock(data_->mutex); ++data_->epoch; held.swap(data_->held); data_->leases.clear(); data_->interests=0; data_->completed.clear(); data_->announced.clear();
        for(auto it=data_->entries.begin();it!=data_->entries.end();) {
            if(it->second.control) cancelled.push_back(it->second.control);
            if(!preserve || it->second.incomplete || it->second.asset.state!=Status::ready) it=data_->erase(it);
            else {it->second.legacy=false; ++it;}
        }
        data_->account();lock.unlock(); for(const auto& control:cancelled) data_->pipeline->cancel(control);
    }
    void publish(const Job& job,Asset asset,std::size_t bytes=0,bool final=true) { data_->publish(job,std::move(asset),bytes,final); }
    bool resume(const Job& job,Pipeline::Fetch fetch) {
        std::lock_guard lock(data_->mutex);
        if(!data_->valid(job,data_->entries.find({job.id,job.detail,job.variant}))) return false;
        auto self=data_;
        job.control->retained_bytes=SIZE_MAX;
        return data_->pipeline->submit(data_->group,job.control,data_->reservation,std::move(fetch),
            [self,job]{self->publish(job,unavailable<Asset>(Failure::internal),0);});
    }
    bool current(const Job& job) { std::lock_guard lock(data_->mutex); return data_->valid(job,data_->entries.find({job.id,job.detail,job.variant})); }
    template<class F> void update_stats(F&& f) { std::lock_guard lock(data_->mutex); f(data_->stats); }
    auto http_stats() const {std::lock_guard lock(data_->mutex);return data_->stats.http;}
    Stats stats() const {
        std::lock_guard lock(data_->mutex); auto stats=data_->stats;
        stats.queued=std::count_if(data_->entries.begin(),data_->entries.end(),[](const auto& item){return item.second.queued;});
        if constexpr(requires {stats.cached_bytes;}) stats.cached_bytes=data_->cached;
        if constexpr(requires {stats.cached;}) stats.cached=data_->entries.size();
        return stats;
    }
    AssetSummary summary() const {
        std::lock_guard lock(data_->mutex); AssetSummary result;
        for(const auto& [key,entry]:data_->entries) {
            const auto leases=data_->leases.find(key);
            if(!entry.legacy && (leases==data_->leases.end() ||
               std::none_of(leases->second.begin(),leases->second.end(),[](const auto& item){return !item.lease.expired();}))) continue;
            std::string_view diagnostic;
            if constexpr(requires {entry.asset.diagnostic;}) diagnostic=entry.asset.diagnostic;
            if constexpr(requires {key.id.image;}) result.add(key.id.image,entry.asset.status(),diagnostic);
            else result.add(key.id,entry.asset.status(),diagnostic);
        }
        return result;
    }
    std::vector<Id> completed() {
        std::lock_guard lock(data_->mutex); std::vector<Id> out(data_->completed.begin(),data_->completed.end());
        data_->completed.clear(); data_->announced.clear(); return out;
    }
};
}
