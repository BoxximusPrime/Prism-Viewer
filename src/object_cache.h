#pragma once
#include "world_protocol.h"
#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <unordered_map>

namespace prism::world {
// Persistent simulator object cache, one file per region UUID. Stores the
// compressed update block of each cacheable object with the CRC the simulator
// reports in ObjectUpdateCached; a matching CRC replays the stored block instead
// of requesting the object again. Objects with PBR materials are not stored (their
// material overrides are not part of the block). Files are untrusted: every block is decoded
// and validated like a network update, and any malformed file is discarded.
class ObjectCache {
public:
    static constexpr std::size_t region_entries=65536, block_limit=4096;
    static constexpr std::uint64_t region_bytes=64ull*1024*1024;
    // Region files kept on disk, the most recently written; the official viewer keeps 128 regions' objects. And regions
    // held in memory, the most recently visited; one left behind is written and dropped.
    static constexpr std::size_t kept_regions=128,held_regions=16;

    explicit ObjectCache(std::filesystem::path directory) : directory_(std::move(directory)) {
        if(directory_.empty()) return;
        try {
            std::error_code error;std::vector<std::pair<std::filesystem::file_time_type,std::filesystem::path>> files;
            for(const auto& item:std::filesystem::directory_iterator(directory_,error))
                if(item.path().extension()==".objects")files.emplace_back(item.last_write_time(error),item.path());
            if(files.size()<=kept_regions) return;
            std::sort(files.begin(),files.end(),std::greater<>());
            for(std::size_t i=kept_regions;i<files.size();++i)std::filesystem::remove(files[i].second,error);
        } catch(const std::exception&) {}
    }
    ObjectCache(const ObjectCache&)=delete;
    ObjectCache& operator=(const ObjectCache&)=delete;
    ~ObjectCache() {try {flush();} catch(...) {}}

    // True when a previous visit left entries, i.e. the simulator should send probes.
    bool populated(const session::Uuid& region) {
        std::lock_guard lock(mutex_);return !load(region).blocks.empty();
    }
    // Whether find() would answer, without copying the block.
    bool has(const session::Uuid& region,std::uint32_t local_id,std::uint32_t crc) {
        std::lock_guard lock(mutex_);auto& entry=load(region);
        const auto found=entry.blocks.find(local_id);
        if(found==entry.blocks.end() || found->second.crc!=crc) {++misses_;return false;}
        return true;
    }
    std::optional<CachedBlock> find(const session::Uuid& region,std::uint32_t local_id,std::uint32_t crc) {
        std::lock_guard lock(mutex_);auto& entry=load(region);
        const auto found=entry.blocks.find(local_id);
        if(found==entry.blocks.end() || found->second.crc!=crc) {++misses_;return {};}
        ++hits_;return found->second;
    }
    void store(const session::Uuid& region,CachedBlock block) {
        if(block.data.empty() || block.data.size()>block_limit || !block.local_id) return;
        std::lock_guard lock(mutex_);auto& entry=load(region);
        auto found=entry.blocks.find(block.local_id);
        if(found!=entry.blocks.end()) {
            if(found->second.crc==block.crc && found->second.data==block.data) return;
            entry.bytes-=found->second.data.size();
        } else if(entry.blocks.size()>=region_entries) return;
        if(entry.bytes+block.data.size()>region_bytes) {if(found!=entry.blocks.end()) entry.blocks.erase(found);return;}
        entry.bytes+=block.data.size();entry.blocks[block.local_id]=std::move(block);entry.dirty=true;
    }
    void forget(const session::Uuid& region,std::uint32_t local_id) {
        std::lock_guard lock(mutex_);
        const auto found=regions_.find(region);if(found==regions_.end()) return;
        auto& entry=found->second;const auto block=entry.blocks.find(local_id);if(block==entry.blocks.end()) return;
        entry.bytes-=block->second.data.size();entry.blocks.erase(block);entry.dirty=true;
    }
    // Writes changed regions. Disk failures leave the in-memory cache intact.
    void flush() {
        std::lock_guard lock(mutex_);
        for(auto& [region,entry]:regions_) if(entry.dirty) entry.dirty=!save(region,entry);
    }
    // Settings' Clear: every region, in memory and on disk.
    void clear() {
        std::lock_guard lock(mutex_);regions_.clear();
        if(directory_.empty()) return;
        try {
            std::error_code error;
            for(const auto& item:std::filesystem::directory_iterator(directory_,error))
                if(item.path().extension()==".objects" || item.path().extension()==".tmp")std::filesystem::remove(item.path(),error);
        } catch(const std::exception&) {}
    }
    std::uint64_t hits() const {std::lock_guard lock(mutex_);return hits_;}
    std::uint64_t misses() const {std::lock_guard lock(mutex_);return misses_;}
    static std::filesystem::path file(const std::filesystem::path& directory,const session::Uuid& region) {
        constexpr char digits[]="0123456789abcdef";std::string name;
        for(const auto b:region) {name+=digits[b>>4];name+=digits[b&15];}
        return directory/(name+".objects");
    }
private:
    struct Region {std::unordered_map<std::uint32_t,CachedBlock> blocks;std::uint64_t bytes=0;bool loaded=false,dirty=false;std::uint64_t used=0;};
    // Version 2: files written before PBR objects were excluded are discarded.
    static constexpr std::array<char,8> magic{'P','R','O','B','J','C','2','\n'};
    Region& load(const session::Uuid& region) {
        auto& entry=regions_[region];entry.used=++used_;
        if(entry.loaded) return entry;
        entry.loaded=true;
        while(regions_.size()>held_regions) {
            const auto oldest=std::min_element(regions_.begin(),regions_.end(),[](const auto& a,const auto& b){return a.second.used<b.second.used;});
            if(oldest->second.dirty)save(oldest->first,oldest->second);
            regions_.erase(oldest);
        }
        if(directory_.empty()) return entry;
        std::ifstream in(file(directory_,region),std::ios::binary);
        if(!in) return entry;
        const auto u32=[&](std::uint32_t& value) {
            std::array<unsigned char,4> b{};if(!in.read(reinterpret_cast<char*>(b.data()),4)) return false;
            value=b[0]|(std::uint32_t(b[1])<<8)|(std::uint32_t(b[2])<<16)|(std::uint32_t(b[3])<<24);return true;
        };
        std::array<char,8> header{};session::Uuid stored{};std::uint32_t count=0;
        if(!in.read(header.data(),header.size()) || header!=magic || !in.read(reinterpret_cast<char*>(stored.data()),stored.size()) ||
           stored!=region || !u32(count) || count>region_entries) return entry;
        std::unordered_map<std::uint32_t,CachedBlock> blocks;std::uint64_t bytes=0;
        for(std::uint32_t i=0;i<count;++i) {
            CachedBlock block;std::uint32_t size=0;
            if(!u32(block.local_id) || !u32(block.crc) || !u32(block.update_flags) || !u32(size) || !size || size>block_limit) return entry;
            block.data.resize(size);
            if(!in.read(reinterpret_cast<char*>(block.data.data()),size) || !block.local_id || blocks.contains(block.local_id)) return entry;
            bytes+=size;if(bytes>region_bytes) return entry;
            blocks.emplace(block.local_id,std::move(block));
        }
        if(in.peek()!=std::char_traits<char>::eof()) return entry;
        entry.blocks=std::move(blocks);entry.bytes=bytes;return entry;
    }
    bool save(const session::Uuid& region,const Region& entry) {
        if(directory_.empty()) return true;
        std::error_code error;std::filesystem::create_directories(directory_,error);if(error) return false;
        const auto path=file(directory_,region);auto temporary=path;temporary+=".tmp";
        {
            std::ofstream out(temporary,std::ios::binary|std::ios::trunc);if(!out) return false;
            const auto u32=[&](std::uint32_t value) {
                const std::array<char,4> b{char(value),char(value>>8),char(value>>16),char(value>>24)};out.write(b.data(),4);
            };
            out.write(magic.data(),magic.size());out.write(reinterpret_cast<const char*>(region.data()),region.size());
            u32(std::uint32_t(entry.blocks.size()));
            for(const auto& [id,block]:entry.blocks) {
                u32(block.local_id);u32(block.crc);u32(block.update_flags);u32(std::uint32_t(block.data.size()));
                out.write(reinterpret_cast<const char*>(block.data.data()),std::streamsize(block.data.size()));
            }
            if(!out.flush()) {out.close();std::filesystem::remove(temporary,error);return false;}
        }
        std::filesystem::rename(temporary,path,error);
        if(error) {std::filesystem::remove(temporary,error);return false;}
        return true;
    }
    std::filesystem::path directory_;
    mutable std::mutex mutex_;
    std::map<session::Uuid,Region> regions_;
    std::uint64_t hits_=0,misses_=0,used_=0;
};
}
