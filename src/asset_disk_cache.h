#pragma once
#include "session_http.h"
#include "session_messages.h"
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace prism::streaming {
// decoded_texture is not fetched: it is what a texture decoded to (read_record, write_record).
enum class AssetKind : unsigned { mesh=1, texture, material, animation, baked_texture, decoded_texture };
struct DiskCacheConfig {
    std::filesystem::path directory;
    // 2 GiB held less than one visit to a crowded venue: 2.3 to 2.7 GB came from the network in the first 100
    // seconds of each of two logins there minutes apart, and each visit evicted the last (2026-11-23).
    std::uint64_t bytes=16ull*1024*1024*1024;
    std::size_t entries=262144; // Textures use several segment records each. Raised with the size (entry_limit).
};
struct DiskCacheStats {
    std::uint64_t hits=0, misses=0, shared=0, writes=0, corrupt=0, errors=0, evictions=0, bytes=0;
};
std::filesystem::path default_asset_cache_directory();
// Settings' limit on the cache's size, for every cache in the process (zero: each keeps its configured size).
// A smaller limit takes effect at the next write.
void set_asset_cache_limit(std::uint64_t bytes);
// Canonical texture range boundaries: doubling from 16 KiB to 1 MiB, then every MiB.
// Texture requests start and end on these, and the cache stores one record per
// segment, so a prefix fetched for a low resolution is reused by later requests.
inline std::uint64_t texture_segment_end(std::uint64_t offset) {
    constexpr std::uint64_t kib=1024,mib=1024*kib;
    for(auto boundary=16*kib;boundary<mib;boundary*=2) if(offset<boundary) return boundary;
    if(offset<mib) return mib;
    return (offset/mib+1)*mib;
}

// Immutable encoded ranges, independent of decoded representations and GPU LOD.
// Call on fetch workers. Construction and stats never access the filesystem.
class AssetDiskCache {
public:
    explicit AssetDiskCache(DiskCacheConfig);
    ~AssetDiskCache();
    AssetDiskCache(const AssetDiskCache&)=delete;
    AssetDiskCache& operator=(const AssetDiskCache&)=delete;
    using Fetch=std::function<session::HttpResult(std::stop_token)>;
    session::HttpResult fetch(AssetKind,const session::Uuid&,std::uint64_t offset,std::size_t length,
                              std::stop_token,const Fetch&);
    // Texture ranges: stored as canonical segments (see texture_segment_end). Cached
    // leading segments are read locally; the rest is one network range request,
    // split into segment records. A range that is not segment-aligned uses fetch().
    session::HttpResult fetch_segments(AssetKind,const session::Uuid&,std::uint64_t offset,std::size_t length,
                                       std::stop_token,const std::function<session::HttpResult(std::uint64_t,std::size_t,std::stop_token)>&);
    // A whole record under the caller's tag, made here rather than fetched (a texture as it decoded, at one size
    // and sampling). Verified on reading like any record, held to the same limits, at most 8 MiB.
    std::optional<std::vector<std::uint8_t>> read_record(AssetKind,const session::Uuid&,std::uint64_t tag,std::stop_token = {});
    void write_record(AssetKind,const session::Uuid&,std::uint64_t tag,std::vector<std::uint8_t> bytes,std::stop_token = {});
    DiskCacheStats stats() const;
    bool clear(std::stop_token = {});
private:
    session::HttpResult fetch_impl(AssetKind,const session::Uuid&,std::uint64_t offset,std::size_t length,
                                   std::stop_token,const Fetch&,bool store);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
