#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "asset_disk_cache.h"
#include "io_counters.h"
#include <windows.h>
#include <shlobj.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <fstream>
#include <map>
#include <mutex>
#include <set>

namespace prism::streaming {
namespace {
using Bytes=std::vector<std::uint8_t>;
using Time=std::filesystem::file_time_type;
constexpr std::size_t header_size=60, digest_size=32, payload_limit=8*1024*1024;
std::atomic_uint64_t chosen_limit{0}; // set_asset_cache_limit
struct Key {
    AssetKind kind;
    session::Uuid id;
    std::uint64_t offset;
    std::size_t length;
    auto operator<=>(const Key&) const=default;
};
void integer(Bytes& out,std::uint64_t value,unsigned bytes=8) {
    for(unsigned n=0;n<bytes;++n) out.push_back(std::uint8_t(value>>(n*8)));
}
std::uint64_t integer(std::span<const std::uint8_t> bytes) {
    std::uint64_t value=0; for(unsigned n=0;n<bytes.size();++n) value|=std::uint64_t(bytes[n])<<(n*8); return value;
}
std::string name(const Key& key) {
    constexpr char digits[]="0123456789abcdef";
    std::string out="prism-"+std::to_string(unsigned(key.kind))+"-";
    for(auto b:key.id) {out+=digits[b>>4]; out+=digits[b&15];}
    for(auto value:{key.offset,std::uint64_t(key.length)}) {
        out+='-'; for(int shift=60;shift>=0;shift-=4) out+=digits[(value>>shift)&15];
    }
    return out+".cache";
}
bool owned_name(std::string_view value) {
    if(value.size()!=80 || !value.starts_with("prism-") || value[6]<'1' || value[6]>'6' ||
       value[7]!='-' || value[40]!='-' || value[57]!='-' || !value.ends_with(".cache")) return false;
    for(std::size_t i=8;i<74;++i) if(i!=40 && i!=57 && !((value[i]>='0' && value[i]<='9') || (value[i]>='a' && value[i]<='f'))) return false;
    return true;
}
Bytes header(const Key& key,const session::HttpResult& result) {
    Bytes out{'P','R','C','A','C','H','E','1'}; integer(out,unsigned(key.kind),4);
    out.insert(out.end(),key.id.begin(),key.id.end()); integer(out,key.offset); integer(out,key.length);
    integer(out,result.total_bytes); integer(out,result.body.size()); return out;
}
std::optional<std::array<std::uint8_t,32>> digest(std::span<const std::uint8_t> prefix,std::span<const std::uint8_t> body) {
    BCRYPT_HASH_HANDLE hash=nullptr; std::array<std::uint8_t,32> result{};
    if(BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&hash,nullptr,0,nullptr,0,0)<0) return {};
    const bool good=BCryptHashData(hash,const_cast<PUCHAR>(prefix.data()),ULONG(prefix.size()),0)>=0 &&
                    BCryptHashData(hash,const_cast<PUCHAR>(body.data()),ULONG(body.size()),0)>=0 &&
                    BCryptFinishHash(hash,result.data(),ULONG(result.size()),0)>=0;
    BCryptDestroyHash(hash); return good ? std::optional(result) : std::nullopt;
}
bool valid(const Key& key,const session::HttpResult& result) {
    return result.error==session::HttpError::none && !result.range_error && result.total_bytes>key.offset &&
           result.body.size()==std::min<std::uint64_t>(key.length,result.total_bytes-key.offset) && result.body.size()<=payload_limit;
}
session::HttpResult cancelled() { session::HttpResult r; r.error=session::HttpError::cancelled; return r; }
session::HttpResult copy(const session::HttpResult& source) {
    session::HttpResult r; r.error=source.error; r.status=source.status; r.native_error=source.native_error;
    r.range_error=source.range_error; r.total_bytes=source.total_bytes; r.body=source.body; r.from_cache=true; return r;
}
}
struct AssetDiskCache::Impl {
    DiskCacheConfig config;
    struct Entry {std::uint64_t bytes; Time used;};
    std::mutex disk_mutex;
    std::map<std::string,Entry> entries;
    std::set<std::pair<Time,std::string>> oldest;
    bool initialized=false, disabled=false;
    // Another viewer holds the cache (cache.lock): this one reads what was there when it started and writes, evicts and
    // clears nothing, as a second instance of the official viewer shares its cache.
    bool borrowed=false;
    HANDLE owner=INVALID_HANDLE_VALUE;
    std::atomic_uint64_t hits=0,misses=0,shared=0,writes=0,corrupt=0,errors=0,evictions=0,bytes=0;
    std::atomic_uint64_t generation=1;
    struct Flight {
        std::condition_variable_any ready;
        std::stop_source cancel;
        std::atomic_uint interests=0;
        bool done=false;
        session::HttpResult result;
    };
    std::mutex flight_mutex;
    std::map<Key,std::shared_ptr<Flight>> flights;
    explicit Impl(DiskCacheConfig value):config(std::move(value)) {counters::io.cache_limit.store(limit());}
    std::uint64_t limit() const {const auto chosen=chosen_limit.load(); return chosen ? chosen : config.bytes;}
    // A record averaged 74 KiB (27,854 in 2 GiB, 2026-11-23); the count is bounded for the index's sake.
    std::size_t entry_limit() const {return config.entries ? std::max<std::size_t>(config.entries,std::size_t(limit()/32768)) : 0;}
    ~Impl() {if(owner!=INVALID_HANDLE_VALUE) CloseHandle(owner);}

    void forget(std::map<std::string,Entry>::iterator it) {
        bytes-=it->second.bytes; oldest.erase({it->second.used,it->first}); entries.erase(it);
    }
    bool remove(const std::string& filename) {
        std::error_code error; std::filesystem::remove(config.directory/filename,error);
        if(error) {++errors; return false;}
        if(auto it=entries.find(filename);it!=entries.end()) forget(it);
        return true;
    }
    bool trim(std::uint64_t additional,bool slot) {
        auto most=limit(); const auto count=entry_limit();
        // The cache gives way to the volume it is on: it may hold what it holds now and what is free beyond the
        // reserve, and where less than the reserve is free it gives up the difference, oldest records first.
        if(const auto free=room();free!=UINT64_MAX) {
            const auto held=bytes.load();
            most=std::min<std::uint64_t>(most,free>=reserve ? held+(free-reserve) : held-std::min<std::uint64_t>(held,reserve-free));
        }
        if(additional>most || !count) return false;
        bool evicted=false;
        while(bytes>most-additional || (slot ? entries.size()>=count : entries.size()>count)) {
            if(oldest.empty() || !remove(oldest.begin()->second)) return false;
            ++evictions; evicted=true;
        }
        if(evicted) free_checked={}; // what that freed is not in the figure held
        return true;
    }
    // Bytes free on the cache's volume for this user, asked for at most once a second; UINT64_MAX when it
    // cannot be told, and then only a failed write says the volume is full.
    static constexpr std::uint64_t reserve=2ull*1024*1024*1024;
    std::uint64_t free_bytes=UINT64_MAX; std::chrono::steady_clock::time_point free_checked{},writes_resume{};
    std::uint64_t room() {
        const auto now=std::chrono::steady_clock::now();
        if(now-free_checked>=std::chrono::seconds(1)) {
            std::error_code error; const auto space=std::filesystem::space(config.directory,error);
            free_bytes=error ? UINT64_MAX : std::uint64_t(space.available); free_checked=now;
        }
        return free_bytes;
    }
    bool initialize(std::stop_token stop) {
        if(disabled || config.directory.empty() || !config.bytes || !config.entries) return false;
        if(initialized) return true;
        std::error_code error;
        std::filesystem::create_directories(config.directory,error);
        if(error) {disabled=true; ++errors; return false;}
        if(owner==INVALID_HANDLE_VALUE) owner=CreateFileW((config.directory/L"cache.lock").c_str(),GENERIC_READ|GENERIC_WRITE,0,
                                                         nullptr,OPEN_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(owner==INVALID_HANDLE_VALUE) {
            if(GetLastError()!=ERROR_SHARING_VIOLATION) {disabled=true; ++errors; return false;}
            borrowed=true;
        }
        entries.clear(); oldest.clear(); bytes=0;
        for(std::filesystem::directory_iterator it(config.directory,error),end; !error && it!=end;it.increment(error)) {
            if(stop.stop_requested()) return false;
            if(!std::filesystem::is_regular_file(it->symlink_status(error)) || error) continue;
            const auto filename=it->path().filename().string();
            if(filename.ends_with(".tmp") && owned_name(std::string_view(filename).substr(0,filename.size()-4))) {
                if(!borrowed) {std::filesystem::remove(it->path(),error); if(error) {++errors; error.clear();}}
                continue;
            }
            if(!owned_name(filename)) continue;
            const auto size=it->file_size(error); if(error) break;
            const auto used=it->last_write_time(error); if(error) break;
            entries.emplace(filename,Entry{size,used}); oldest.emplace(used,filename); bytes+=size;
            // Bound the startup index as well as disk usage, even after a crash.
            if(borrowed) {if(entries.size()>=entry_limit()) break;}
            else if(!trim(0,false)) {disabled=true; ++errors; return false;}
        }
        if(error) {disabled=true; ++errors; return false;}
        initialized=true; return true;
    }
    std::optional<session::HttpResult> read(const Key& key,std::stop_token stop) {
        const auto filename=name(key);
        std::uint64_t size=0;
        {
            std::lock_guard lock(disk_mutex);
            if(!initialize(stop)) return {};
            const auto it=entries.find(filename); if(it==entries.end()) return {};
            size=it->second.bytes;
        }
        session::HttpResult result;
        bool good=false;
        if(size>=header_size+digest_size && size<=header_size+digest_size+payload_limit) {
            std::ifstream file(config.directory/filename,std::ios::binary);
            Bytes prefix(header_size); std::array<std::uint8_t,32> stored{};
            result.body.resize(std::size_t(size)-header_size-digest_size);
            if(file.read(reinterpret_cast<char*>(prefix.data()),prefix.size()) &&
               file.read(reinterpret_cast<char*>(result.body.data()),result.body.size()) &&
               file.read(reinterpret_cast<char*>(stored.data()),stored.size()) && file.peek()==std::char_traits<char>::eof()) {
                result.error=session::HttpError::none; result.total_bytes=integer(std::span(prefix).subspan(44,8));
                result.status=(key.kind==AssetKind::material || key.kind==AssetKind::animation) ? 200 : 206; result.from_cache=true;
                const auto hash=digest(prefix,result.body);
                good=valid(key,result) && prefix==header(key,result) && hash && *hash==stored;
            }
        }
        std::lock_guard lock(disk_mutex);
        if(!good) { // a borrowed record may have been replaced or evicted by the viewer that owns the cache
            if(!borrowed) {++corrupt; remove(filename);}
            else if(auto it=entries.find(filename);it!=entries.end()) forget(it);
            return {};
        }
        if(auto it=entries.find(filename);it!=entries.end()) {
            const auto now=Time::clock::now(),previous=it->second.used;
            oldest.erase({previous,filename}); it->second.used=now; oldest.emplace(now,filename);
            if(!borrowed && std::chrono::duration_cast<std::chrono::minutes>(now.time_since_epoch())!=
               std::chrono::duration_cast<std::chrono::minutes>(previous.time_since_epoch())) {
                std::error_code error; std::filesystem::last_write_time(config.directory/filename,now,error); if(error) ++errors;
            }
        }
        counters::add(counters::io.disk_read,size);counters::io.cache_bytes.store(bytes.load());
        ++hits; return result;
    }
    void write(const Key& key,const session::HttpResult& result,std::stop_token stop,std::uint64_t epoch) {
        if(stop.stop_requested() || !valid(key,result)) return;
        const auto prefix=header(key,result);
        const auto filename=name(key);
        const auto hash=digest(prefix,result.body); if(!hash) {++errors; return;}
        const auto size=prefix.size()+result.body.size()+hash->size();
        std::lock_guard lock(disk_mutex);
        if(epoch!=generation || !initialize(stop) || borrowed || entries.contains(filename) || std::chrono::steady_clock::now()<writes_resume || !trim(size,true)) return;
        const auto path=config.directory/filename,temporary=config.directory/(filename+".tmp");
        // A volume that filled all the same (the figure for what is free is up to a second old, and a quota may
        // not show in it): the record is given up, nothing more is written for five seconds, and the next
        // write asks again what is free.
        DWORD failure=0;
        const auto failed=[&] {
            std::error_code ignored; std::filesystem::remove(temporary,ignored);
            if(stop.stop_requested()) return;
            ++errors;
            if(failure==ERROR_DISK_FULL || failure==ERROR_HANDLE_DISK_FULL || failure==ERROR_DISK_QUOTA_EXCEEDED) {
                writes_resume=std::chrono::steady_clock::now()+std::chrono::seconds(5); free_checked={};
            }
        };
        const auto file=CreateFileW(temporary.c_str(),GENERIC_WRITE,0,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(file==INVALID_HANDLE_VALUE) {failure=GetLastError(); ++errors; return;}
        const auto write=[&](std::span<const std::uint8_t> data) {
            DWORD written=0;
            if(!WriteFile(file,data.data(),DWORD(data.size()),&written,nullptr)) {failure=GetLastError(); return false;}
            if(written!=data.size()) {failure=ERROR_DISK_FULL; return false;} // a short write is a full volume
            return true;
        };
        const bool written=write(prefix) && write(result.body) && write(*hash);
        const bool good=CloseHandle(file) && written;
        if(!good || stop.stop_requested()) {failed(); return;}
        if(!MoveFileExW(temporary.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING)) {failure=GetLastError(); failed(); return;}
        const auto used=Time::clock::now(); entries.emplace(filename,Entry{size,used}); oldest.emplace(used,filename);
        bytes+=size; ++writes;counters::add(counters::io.disk_write,size);counters::io.cache_bytes.store(bytes.load());
    }
};
std::filesystem::path default_asset_cache_directory() {
    PWSTR path=nullptr;
    if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&path))) return {};
    std::filesystem::path result=std::filesystem::path(path)/L"Prism"/L"cache"/L"secondlife-v1";
    CoTaskMemFree(path); return result;
}
AssetDiskCache::AssetDiskCache(DiskCacheConfig config):impl_(std::make_unique<Impl>(std::move(config))) {}
void set_asset_cache_limit(std::uint64_t bytes) {chosen_limit.store(bytes); if(bytes) counters::io.cache_limit.store(bytes);}
AssetDiskCache::~AssetDiskCache()=default;
// The record's key is a range like any other's: it starts at the tag and may be as long as a record may be, of
// a whole that ends where the bytes do.
std::optional<std::vector<std::uint8_t>> AssetDiskCache::read_record(AssetKind kind,const session::Uuid& id,std::uint64_t tag,std::stop_token stop) {
    auto& data=*impl_;
    try {if(auto found=data.read({kind,id,tag,payload_limit},stop)) return std::move(found->body);} catch(...) {++data.errors;}
    return {};
}
void AssetDiskCache::write_record(AssetKind kind,const session::Uuid& id,std::uint64_t tag,std::vector<std::uint8_t> bytes,std::stop_token stop) {
    if(bytes.empty() || bytes.size()>payload_limit || tag>UINT64_MAX-payload_limit) return;
    auto& data=*impl_; session::HttpResult record;
    record.error=session::HttpError::none; record.status=200; record.total_bytes=tag+bytes.size(); record.body=std::move(bytes);
    try {data.write({kind,id,tag,payload_limit},record,stop,data.generation.load());} catch(...) {++data.errors;}
}
DiskCacheStats AssetDiskCache::stats() const {
    const auto& s=*impl_; return {s.hits.load(),s.misses.load(),s.shared.load(),s.writes.load(),s.corrupt.load(),s.errors.load(),s.evictions.load(),s.bytes.load()};
}
bool AssetDiskCache::clear(std::stop_token stop) {
    auto& data=*impl_; std::lock_guard lock(data.disk_mutex);
    ++data.generation;
    struct Advance {std::atomic_uint64_t& epoch; ~Advance(){++epoch;}} advance{data.generation};
    if(stop.stop_requested() || !data.initialize(stop) || data.borrowed) return false;
    bool success=true;
    for(auto it=data.entries.begin();it!=data.entries.end();) {
        if(stop.stop_requested()) return false;
        const auto filename=(it++)->first;
        if(!data.remove(filename)) success=false;
    }
    return success;
}
session::HttpResult AssetDiskCache::fetch(AssetKind kind,const session::Uuid& id,std::uint64_t offset,std::size_t length,
                                         std::stop_token stop,const Fetch& fetch) {
    return fetch_impl(kind,id,offset,length,stop,fetch,true);
}
session::HttpResult AssetDiskCache::fetch_segments(AssetKind kind,const session::Uuid& id,std::uint64_t offset,std::size_t length,std::stop_token stop,
                                                   const std::function<session::HttpResult(std::uint64_t,std::size_t,std::stop_token)>& network) {
    const auto end=offset+length;
    const bool aligned=length && offset<=UINT64_MAX-length && (!offset || texture_segment_end(offset-1)==offset);
    // An unaligned range is an ordinary exact-range record.
    if(!aligned) return fetch(kind,id,offset,length,stop,[&](auto shared_stop){return network(offset,length,shared_stop);});
    // Records always use the full canonical segment length; the last segment of
    // an asset simply holds fewer bytes.
    std::vector<std::uint64_t> segments;
    for(auto at=offset;at<end;at=texture_segment_end(at)) segments.push_back(at);
    auto& data=*impl_;const auto epoch=data.generation.load();
    session::HttpResult out;out.error=session::HttpError::none;out.status=206;out.from_cache=true;
    std::size_t first_missing=0;
    for(;first_missing<segments.size();++first_missing) {
        if(stop.stop_requested()) return cancelled();
        const auto at=segments[first_missing];
        if(out.total_bytes && at>=out.total_bytes) break;
        std::optional<session::HttpResult> cached;
        try {cached=data.read({kind,id,at,std::size_t(texture_segment_end(at)-at)},stop);} catch(...) {++data.errors;}
        if(!cached || (out.total_bytes && cached->total_bytes!=out.total_bytes)) break;
        out.total_bytes=cached->total_bytes;
        const auto keep=std::size_t(std::min<std::uint64_t>(cached->body.size(),end-at));
        out.body.insert(out.body.end(),cached->body.begin(),cached->body.begin()+keep);
    }
    // Network for the rest. A transfer already in flight from the same offset
    // (another resolution of this texture) is joined instead of duplicated.
    for(auto at=first_missing<segments.size() ? segments[first_missing] : end;at<end && !(out.total_bytes && at>=out.total_bytes);) {
        std::size_t piece=std::size_t(end-at);
        {
            std::lock_guard lock(data.flight_mutex);
            const auto it=data.flights.lower_bound(Key{kind,id,at,0});
            if(it!=data.flights.end() && it->first.kind==kind && it->first.id==id && it->first.offset==at && !it->second->cancel.stop_requested())
                piece=it->first.length;
        }
        auto result=fetch_impl(kind,id,at,piece,stop,[&](auto shared_stop){return network(at,piece,shared_stop);},false);
        if(result.error!=session::HttpError::none) return result;
        if((out.total_bytes && result.total_bytes!=out.total_bytes) || !valid({kind,id,at,piece},result)) {
            session::HttpResult mismatch;mismatch.error=session::HttpError::status;mismatch.range_error=5;return mismatch;
        }
        out.total_bytes=result.total_bytes;out.from_cache=out.from_cache && result.from_cache;
        // Store every canonical segment the piece covers (both requests were aligned).
        const auto piece_end=at+result.body.size();
        for(auto segment=at;segment<piece_end;) {
            const auto next=std::min(piece_end,texture_segment_end(segment));
            session::HttpResult record;record.error=session::HttpError::none;record.status=206;record.total_bytes=out.total_bytes;
            record.body.assign(result.body.begin()+std::size_t(segment-at),result.body.begin()+std::size_t(next-at));
            try {data.write({kind,id,segment,std::size_t(texture_segment_end(segment)-segment)},record,stop,epoch);} catch(...) {++data.errors;}
            segment=next;
        }
        const auto keep=std::size_t(std::min<std::uint64_t>(result.body.size(),end-at));
        out.body.insert(out.body.end(),result.body.begin(),result.body.begin()+keep);
        at+=piece;
    }
    return out;
}
session::HttpResult AssetDiskCache::fetch_impl(AssetKind kind,const session::Uuid& id,std::uint64_t offset,std::size_t length,
                                               std::stop_token stop,const Fetch& fetch,bool store) {
    if(stop.stop_requested()) return cancelled();
    if(!length || length>payload_limit || offset>UINT64_MAX-length || unsigned(kind)<1 || unsigned(kind)>unsigned(AssetKind::baked_texture) ||
       std::all_of(id.begin(),id.end(),[](auto b){return !b;})) {session::HttpResult r; r.error=session::HttpError::invalid_url; return r;}
    const Key key{kind,id,offset,length}; auto& data=*impl_;
    const auto epoch=data.generation.load();
    std::shared_ptr<Impl::Flight> flight; bool leader=false;
    {
        std::lock_guard lock(data.flight_mutex);
        auto& item=data.flights[key];
        if(!item || item->cancel.stop_requested()) {item=std::make_shared<Impl::Flight>(); leader=true;}
        flight=item; ++flight->interests;
    }
    std::atomic_bool interested=true;
    const auto release=[&] {if(interested.exchange(false) && --flight->interests==0) flight->cancel.request_stop();};
    std::stop_callback on_cancel(stop,release);
    struct Release {const decltype(release)& fn; ~Release(){fn();}} release_on_exit{release};
    if(!leader) {
        ++data.shared;
        std::unique_lock lock(data.flight_mutex);
        if(!flight->ready.wait(lock,stop,[&]{return flight->done;})) return cancelled();
        if(stop.stop_requested()) return cancelled();
        lock.unlock();
        return copy(flight->result);
    }
    session::HttpResult result;
    try {
        std::optional<session::HttpResult> cached;
        try {cached=data.read(key,flight->cancel.get_token());} catch(...) {++data.errors;}
        if(cached) result=std::move(*cached);
        else if(flight->cancel.stop_requested()) result=cancelled();
        else {
            ++data.misses; result=fetch(flight->cancel.get_token());
            // Cache failures must never discard a successful network response.
            if(store) try {data.write(key,result,flight->cancel.get_token(),epoch);} catch(...) {++data.errors;}
        }
    } catch(...) {++data.errors; result.error=session::HttpError::network;}
    {
        std::lock_guard lock(data.flight_mutex);
        flight->result=std::move(result); flight->done=true;
        const auto it=data.flights.find(key); if(it!=data.flights.end() && it->second==flight) data.flights.erase(it);
    }
    flight->ready.notify_all();
    if(stop.stop_requested()) return cancelled();
    auto output=copy(flight->result); output.from_cache=flight->result.from_cache; return output;
}
}
