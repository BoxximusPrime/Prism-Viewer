#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace prism {
// Pointer -> 32-bit value map for per-frame lookups, with no allocation per entry. clear()
// is constant time: the table keeps its storage between frames and marks slots by a frame
// stamp. It stays at most half full, so a probe always ends at an unused slot.
class PointerOffsets {
public:
    void clear() {
        count_=0;
        if(++stamp_==0) {for(auto& slot:slots_)slot.stamp=0;stamp_=1;}
    }
    std::size_t size() const {return count_;}
    const std::uint32_t* find(const void* key) const {
        if(slots_.empty())return nullptr;
        for(auto i=index(key);;i=(i+1)&(slots_.size()-1)) {
            const auto& slot=slots_[i];
            if(slot.stamp!=stamp_)return nullptr;
            if(slot.key==key)return &slot.value;
        }
    }
    // The key must not be present.
    void insert(const void* key,std::uint32_t value) {
        if((count_+1)*2>slots_.size())grow();
        place(key,value);++count_;
    }
private:
    struct Slot {const void* key=nullptr;std::uint32_t value=0,stamp=0;};
    std::size_t index(const void* key) const {
        return std::size_t((std::uint64_t(reinterpret_cast<std::uintptr_t>(key))*0x9E3779B97F4A7C15ull)>>32)&(slots_.size()-1);
    }
    void place(const void* key,std::uint32_t value) {
        auto i=index(key);
        while(slots_[i].stamp==stamp_)i=(i+1)&(slots_.size()-1);
        slots_[i]={key,value,stamp_};
    }
    void grow() {
        auto old=std::move(slots_);
        slots_.assign(old.empty() ? 1024 : old.size()*2,Slot{});
        for(const auto& slot:old)if(slot.stamp==stamp_)place(slot.key,slot.value);
    }
    std::vector<Slot> slots_;
    std::uint32_t stamp_=1;
    std::size_t count_=0;
};
}
