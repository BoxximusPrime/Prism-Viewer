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
// Nothing is refused for the allowance: only what the system itself cannot give. The allowance follows
// free memory, and with 1.8 GB of RAM free it was 70 to 100 MB between eight decoders, when one 2048
// image's tile buffers are 64 MB: every such decode failed part way ("Size of tile data exceeds system
// limits"), was tried again five seconds later at the same size, and the player's own avatar, asked for
// at 2048, stayed untextured for as long as memory was short (2026-12-19). The allowance is now how much
// may be decoded at once: texture_decode.cpp admits a decode by its size before it starts, and one alone
// whatever its size, so a decode waits its turn and is then given what it asks for. The decoder's small
// blocks were never safe to refuse in any case: its condition variable writes unchecked to a sixteen-byte
// list node (2026-11-13), and its packet reader read through a null tag tree (2026-12-10).
void* allocate(std::size_t bytes) {
    if(!bytes)return nullptr;
    if(bytes>std::numeric_limits<std::size_t>::max()-sizeof(Header)){refusal();return nullptr;}
    const auto total=bytes+sizeof(Header);
    auto* block=static_cast<Header*>(_aligned_malloc(total,32));
    if(!block) {refusal();return nullptr;}
    used+=total;budget().usage(used.load());block->bytes=bytes;return block+1;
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
// What the decodes running at once may ask for between them: the allowance, and never less than two
// whole 2048 images' worth, so the largest textures are not decoded strictly one at a time.
std::size_t prism_codec_memory_limit() {return std::max(budget().limit(),std::size_t(256)<<20);}
}
