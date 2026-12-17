#pragma once

#include "session_messages.h"
#include <algorithm>
#include <bit>

namespace prism::session {

// A failed read is sticky; callers publish only after validating the whole block.
class PacketReader {
public:
    explicit PacketReader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    bool ok() const { return ok_; }
    std::size_t position() const { return at_; }
    bool done() const { return ok_ && at_ == bytes_.size(); }
    std::size_t remaining() const { return ok_ ? bytes_.size()-at_ : 0; }
    std::span<const std::uint8_t> take(std::size_t n) {
        if (!ok_ || n > bytes_.size() - at_) { ok_ = false; return {}; }
        const auto result = bytes_.subspan(at_, n); at_ += n; return result;
    }
    std::uint8_t u8() { const auto b = take(1); return b.empty() ? 0 : b[0]; }
    std::uint16_t u16() { const auto b = take(2); return b.empty() ? 0 : std::uint16_t(b[0] | (std::uint16_t(b[1]) << 8)); }
    std::uint32_t u32() {
        const auto b = take(4); if (b.empty()) return 0;
        return std::uint32_t(b[0]) | (std::uint32_t(b[1]) << 8) | (std::uint32_t(b[2]) << 16) | (std::uint32_t(b[3]) << 24);
    }
    std::uint64_t u64() { const auto lo = u32(); const auto hi = u32(); return lo | (std::uint64_t(hi) << 32); }
    float f32() { return std::bit_cast<float>(u32()); }
    Vec3 vec3() { return {f32(), f32(), f32()}; }
    std::array<float,4> vec4() { return {f32(), f32(), f32(), f32()}; }
    Uuid uuid() { Uuid id{}; const auto b=take(id.size()); std::copy(b.begin(),b.end(),id.begin()); return id; }
    std::span<const std::uint8_t> variable1() { return take(u8()); }
    std::span<const std::uint8_t> variable2() { return take(u16()); }
    std::span<const std::uint8_t> variable4() { return take(u32()); }
    void string() { while (ok_ && u8() != 0) {} }
    // A NUL-terminated string's bytes, without the NUL. A string with no NUL fails the read.
    std::span<const std::uint8_t> zstring() {
        const auto start=at_; string(); return ok_ ? bytes_.subspan(start,at_-start-1) : std::span<const std::uint8_t>{};
    }
private:
    std::span<const std::uint8_t> bytes_;
    std::size_t at_ = 0;
    bool ok_ = true;
};
}
