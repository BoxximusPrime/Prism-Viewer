#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace prism {
struct RetainedHandle {
    std::uint32_t index=UINT32_MAX;
    std::uint64_t generation=0;
    explicit operator bool() const {return generation!=0;}
};

// Each GPU frame owns a snapshot. Consume its dirty ranges only after its fence completes.
template<class T> class RetainedTable {
    static_assert(std::is_trivially_copyable_v<T>);
    struct Entry {std::uint64_t generation=0;bool used=false;};
    std::vector<T> values_;
    std::vector<Entry> entries_;
    std::vector<std::uint32_t> free_;
    std::array<std::vector<unsigned char>,3> dirty_;
    std::array<std::size_t,3> dirty_count_{};
    std::uint64_t generation_=0;
    std::size_t limit_,live_=0;
    void dirty(std::size_t index) {
        for(unsigned frame=0;frame<3;++frame)if(!dirty_[frame][index]) {
            dirty_[frame][index]=1;++dirty_count_[frame];
        }
    }
public:
    explicit RetainedTable(std::size_t limit=65536):limit_(limit) {}
    std::size_t size() const {return values_.size();}
    std::size_t live() const {return live_;}
    bool valid(RetainedHandle h) const {
        return h.index<entries_.size() && entries_[h.index].used && entries_[h.index].generation==h.generation;
    }
    const T& value(RetainedHandle h) const {
        if(!valid(h))throw std::runtime_error("stale retained table handle");
        return values_[h.index];
    }
    RetainedHandle create(const T& value={}) {
        std::uint32_t index;
        if(!free_.empty()) {index=free_.back();free_.pop_back();}
        else {
            if(values_.size()>=limit_)return {};
            index=std::uint32_t(values_.size());values_.emplace_back();entries_.emplace_back();
            for(auto& d:dirty_)d.push_back(0);
        }
        if(generation_==UINT64_MAX)throw std::runtime_error("retained table generation exhausted");
        entries_[index]={++generation_,true};values_[index]=value;++live_;dirty(index);
        return {index,generation_};
    }
    bool update(RetainedHandle h,const T& value) {
        if(!valid(h))throw std::runtime_error("stale retained table handle");
        if(!std::memcmp(&values_[h.index],&value,sizeof(T)))return false;
        values_[h.index]=value;dirty(h.index);return true;
    }
    void erase(RetainedHandle h) {
        if(!valid(h))return;
        entries_[h.index].used=false;values_[h.index]={};free_.push_back(h.index);--live_;dirty(h.index);
    }
    // Writes this frame slot's changed entries. A run of changed entries takes with it the unchanged
    // ones up to the next changed entry when at most `bridge` lie between: they hold what the GPU
    // already has, and one larger write costs the caller less than two.
    template<class Write> std::size_t upload(unsigned frame,bool replaced,Write write,std::size_t bridge=0) {
        if(frame>=3)throw std::runtime_error("invalid retained table frame slot");
        auto& d=dirty_[frame];std::size_t bytes=0;
        if(replaced && !values_.empty()) {
            bytes=values_.size()*sizeof(T);write(values_.data(),bytes,0);
            std::fill(d.begin(),d.end(),0);dirty_count_[frame]=0;return bytes;
        }
        if(!dirty_count_[frame])return 0;
        for(std::size_t first=0;first<d.size();) {
            if(!d[first]) {++first;continue;}
            auto end=first+1;
            for(auto next=end;next<d.size() && next-end<=bridge;++next)if(d[next])end=next+1;
            const auto count=(end-first)*sizeof(T);write(values_.data()+first,count,first*sizeof(T));bytes+=count;
            std::fill(d.begin()+first,d.begin()+end,0);first=end;
        }
        dirty_count_[frame]=0;return bytes;
    }
};
}
