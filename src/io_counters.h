#pragma once
// Process-wide running totals for the resource monitor (resource_monitor.h), written where the bytes move.
// Totals only grow; the monitor turns them into rates. Relaxed atomics: they are read twice a second.
#include <array>
#include <atomic>
#include <cstdint>
#include <mutex>

extern "C" __declspec(dllimport) long __stdcall SetThreadDescription(void*,const wchar_t*);
extern "C" __declspec(dllimport) void* __stdcall GetCurrentThread();
extern "C" __declspec(dllimport) int __stdcall SetThreadPriority(void*,int);

namespace prism::counters {
struct Io {
    // Simulator UDP (every circuit), HTTP bodies (assets, capabilities, login), and the asset disk cache.
    std::atomic<std::uint64_t> udp_in{0},udp_out{0},udp_packets_in{0},udp_packets_out{0},udp_resent{0};
    std::atomic<std::uint64_t> http_in{0},http_out{0},http_requests{0};
    std::atomic<std::uint64_t> disk_read{0},disk_write{0},cache_bytes{0},cache_limit{0};
    // Round trip of the primary circuit's last answered ping, in milliseconds; negative before the first.
    std::atomic<float> ping_ms{-1.f};
};
inline Io io;

// The last SimStats message from the primary region, by Second Life's stat id.
struct Region {
    static constexpr unsigned stat_count=48;
    std::array<float,stat_count> stats{};
    std::uint32_t present=0,present_high=0; // which ids were sent (bits 0-31, 32-47)
    std::uint32_t object_capacity=0;
    std::uint64_t serial=0;
};
inline std::mutex region_mutex;
inline Region region;
inline void add(std::atomic<std::uint64_t>& total,std::uint64_t value) {total.fetch_add(value,std::memory_order_relaxed);}
// Names the calling thread for the resource monitor's thread list and for debuggers. SetThreadDescription is
// declared above rather than through <windows.h>, which this header is too widely included to pull in.
inline void name_thread(const char* name) {
    wchar_t wide[64];std::size_t i=0;
    for(;name[i] && i<63;++i)wide[i]=wchar_t(static_cast<unsigned char>(name[i]));
    wide[i]=0;SetThreadDescription(GetCurrentThread(),wide);
}
// The calling thread one step above normal priority, or back at normal.
inline void raise_thread(bool raised) {SetThreadPriority(GetCurrentThread(),raised ? 1 : 0);}
}
