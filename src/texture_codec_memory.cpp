#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <malloc.h>
#include <limits>
#include "memory_budget.h"

namespace {
prism::memory::Account& budget(){static prism::memory::Account value(prism::memory::Pool::codec);return value;}
struct alignas(32) Header {std::size_t bytes;};
std::atomic_size_t used{0};
std::atomic_uint64_t refused{0};
thread_local std::uint64_t thread_refused=0;
void refusal(){++refused;++thread_refused;}
// The allowance is for the decoder's image and coefficient buffers, whose failure it reports as a
// failed decode. Its bookkeeping is not all written to fail: its condition variable takes sixteen
// bytes for a list node and writes to them unchecked, and the viewer ended there when the
// allowance had shrunk with the machine's free memory (2026-11-13). Nor is its tile setup: a
// precinct's tag trees (8 to 40 KB for a 1024 or 2048 texture) went unchecked into the packet reader,
// which read through a null tree (2026-12-10). Blocks this small are counted and never refused; what
// is refused is the image and coefficient buffers, megabytes each, whose failure is checked.
constexpr std::size_t always_granted=std::size_t(1)<<20;
void* allocate(std::size_t bytes) {
    const auto limit=budget().limit();
    if(!bytes)return nullptr;
    const auto total=bytes+sizeof(Header);
    if(bytes<=always_granted)used+=total;
    else {
        if(limit<sizeof(Header) || bytes>limit-sizeof(Header)){refusal();return nullptr;}
        auto current=used.load();
        do {if(current>limit || total>limit-current) {refusal();return nullptr;}}
        while(!used.compare_exchange_weak(current,current+total));
    }
    auto* block=static_cast<Header*>(_aligned_malloc(total,32));
    if(!block) {used-=total;refusal();return nullptr;}
    budget().usage(used.load());block->bytes=bytes;return block+1;
}
void release(void* pointer) {
    if(!pointer) return;
    auto* block=static_cast<Header*>(pointer)-1;const auto size=block->bytes+sizeof(Header);
    _aligned_free(block);used-=size;budget().usage(used.load());
}
void* resize(void* pointer,std::size_t bytes) {
    if(!bytes) return nullptr;
    auto* replacement=allocate(bytes);if(!replacement) return nullptr;
    if(pointer) std::memcpy(replacement,pointer,std::min(bytes,(static_cast<Header*>(pointer)-1)->bytes));
    release(pointer);return replacement;
}
}
// All native decoder workers share one RAM-aware scratch allowance.
extern "C" {
void* opj_malloc(std::size_t bytes) {return allocate(bytes);}
void* opj_calloc(std::size_t count,std::size_t bytes) {
    if(bytes && count>std::numeric_limits<std::size_t>::max()/bytes) return nullptr;
    auto* pointer=allocate(count*bytes);if(pointer) std::memset(pointer,0,count*bytes);return pointer;
}
void* opj_realloc(void* pointer,std::size_t bytes) {return resize(pointer,bytes);}
void opj_free(void* pointer) {release(pointer);}
void* opj_aligned_malloc(std::size_t bytes) {return allocate(bytes);}
void* opj_aligned_32_malloc(std::size_t bytes) {return allocate(bytes);}
void* opj_aligned_realloc(void* pointer,std::size_t bytes) {return resize(pointer,bytes);}
void* opj_aligned_32_realloc(void* pointer,std::size_t bytes) {return resize(pointer,bytes);}
void opj_aligned_free(void* pointer) {release(pointer);}
std::uint64_t prism_codec_memory_failures() {return refused.load();}
std::uint64_t prism_codec_thread_memory_failures() {return thread_refused;}
std::size_t prism_codec_memory_used() {return used.load();}
}
