#pragma once
// Whether a number is finite, without leaving the caller. With this compiler std::isfinite is a call
// into the C runtime's DLL (_fdclass), about 4 ns, and the frustum, cascade and projector tests of the
// draw made some sixty of them for every instance of every frame: in a crowd under eight shadowed
// projectors, about 150 ns of each instance's 350 (measured 2026-11-21).
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdint>

namespace prism {
// Off: std::isfinite, as before, for measuring one against the other (agent switch debug.finite_inline).
inline std::atomic<bool> finite_inline{true};
inline bool is_finite(float x) noexcept {
    return finite_inline.load(std::memory_order_relaxed) ? (std::bit_cast<std::uint32_t>(x)&0x7f800000u)!=0x7f800000u : std::isfinite(x);
}
inline bool is_finite(double x) noexcept {
    return finite_inline.load(std::memory_order_relaxed) ? (std::bit_cast<std::uint64_t>(x)&0x7ff0000000000000ull)!=0x7ff0000000000000ull : std::isfinite(x);
}
}
