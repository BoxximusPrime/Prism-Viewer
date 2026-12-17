#pragma once
// The resource monitor's data (the window is ui_resource_monitor.cpp). While it is active the renderer and the
// frame loop fill every Metrics field, as during a capture, and hand each finished frame to add(). A thread of
// its own samples the process, its threads, memory and the I/O counters (io_counters.h) twice a second, and
// folds the frames since the last sample into one Sample. Nothing here runs in a frame but add()'s copy.
#include "frame_metrics.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace prism {
namespace monitor {
enum CpuPart : unsigned { cpu_session, cpu_scene, cpu_avatars, cpu_culling, cpu_encoding, cpu_interface, cpu_other, cpu_waiting, cpu_part_count };
inline constexpr std::array<const char*,cpu_part_count> cpu_part_names{
    "Session and network","Scene","Avatars and camera","Culling and lists","GPU encoding","Interface","Other","Waiting"};
enum GpuPart : unsigned { gpu_shadows, gpu_sky, gpu_water, gpu_objects, gpu_probes, gpu_transparent, gpu_effects, gpu_interface, gpu_other, gpu_part_count };
inline constexpr std::array<const char*,gpu_part_count> gpu_part_names{
    "Shadows","Sky and clouds","Water","Objects and avatars","Probes and uploads","Transparent and particles","Effects","Interface","Other"};
enum Subsystem : unsigned { sub_rendering, sub_scene, sub_avatars, sub_assets, sub_interface, sub_network, sub_audio, sub_driver, sub_other, subsystem_count };
inline constexpr std::array<const char*,subsystem_count> subsystem_names{
    "Rendering","Scene and world","Avatars","Asset streaming","Interface","Session and network","Audio","Driver and system","Other"};
enum VideoPart : unsigned { video_textures, video_geometry, video_shadows, video_targets, video_other, video_part_count };
inline constexpr std::array<const char*,video_part_count> video_part_names{"Textures","Meshes and geometry","Shadow maps","Render targets","Other"};

// One drawn frame, in milliseconds. cpu is the application thread's frame split by what it did; with the render
// thread the draw's own parts (culling, encoding) ran beside it, so the parts can add up to more than interval.
struct Frame {
    float interval=0,work=0,gpu=0;
    float gpu_wait=0,present=0; // waiting for a frame slot (the graphics card), and in Present
    bool vsync=false,render_thread=false;
    std::array<float,cpu_part_count> cpu{};
    std::array<float,gpu_part_count> gpu_parts{};
    bool gpu_valid=false;
};

struct ThreadGroup {
    std::string name;
    Subsystem subsystem=sub_other;
    unsigned count=0;
    float cores=0; // cores' worth of processor time over the last sample
};

// Half a second. Times are means per frame unless named otherwise; rates are per second.
struct Sample {
    double time=0; // seconds since the monitor started
    unsigned frames=0,stutters=0; // stutters: frames over twice the median
    float fps=0,frame_ms=0,frame_low_ms=0,frame_max_ms=0; // median, 99th percentile, worst interval
    float work_ms=0,gpu_ms=0,gpu_wait_ms=0,present_ms=0;
    bool vsync=false,render_thread=false; // as most of the sample's frames had them
    std::array<float,cpu_part_count> cpu{};
    std::array<float,gpu_part_count> gpu{};
    bool gpu_valid=false;
    // Processor: the whole process in cores, the same as a percentage of the machine, and the machine itself.
    float cores=0,process_percent=0,machine_percent=0;
    std::array<float,subsystem_count> subsystem_cores{},subsystem_frame_ms{},subsystem_gpu_ms{};
    // Memory, bytes.
    std::uint64_t private_bytes=0,working_set=0,ram_total=0,ram_available=0,managed=0,managed_budget=0;
    std::uint64_t vram=0,vram_budget=0,vram_shared=0;
    std::array<std::uint64_t,video_part_count> video{};
    // Network: kilobits per second, packets per second, milliseconds, percent.
    float udp_in_kbps=0,udp_out_kbps=0,http_in_kbps=0,http_out_kbps=0,packets_in=0,packets_out=0,resent=0,http_requests=0,ping_ms=-1,loss_percent=0;
    // Disk: kilobytes per second, and the asset cache in bytes.
    float disk_read_kBps=0,disk_write_kBps=0;
    std::uint64_t cache_bytes=0,cache_limit=0;
    // Scene, from the last frame of the sample.
    std::uint64_t avatars=0,instances=0,visible_instances=0,occluded=0,draws=0,triangles=0,shadow_draws=0,meshes=0,lights=0,particles=0,pending=0,failed=0,probes=0;
    std::uint64_t fetch_queued=0,decode_queued=0,texture_pending_bytes=0;
    // Region: the simulator's last SimStats by Second Life's stat id; region_age is seconds since it came.
    std::array<float,48> region{};
    std::uint64_t region_present=0;
    std::uint32_t object_capacity=0;
    float region_age=-1;
};

// What limits the frame rate, from the last samples (ui_resource_monitor.cpp). A frame can go no faster than its
// slowest path: the graphics card, or the processor side. With the render thread the processor side is two threads
// beside one another, the application thread's own work and the draw's (culling and encoding), and the slower one
// counts. Whatever the interval holds beyond the slowest path is waiting the measurements do not explain.
struct Analysis {
    enum Limit { limit_none, limit_gpu, limit_app, limit_draw, limit_capped, limit_unmeasured };
    Limit limit=limit_none;
    float frame=0,gpu=0,app=0,draw=0,cpu_path=0,busiest=0,overhead=0,wait=0,present=0;
    bool render_thread=false,vsync=false,gpu_valid=false;
    std::array<float,cpu_part_count> cpu{};
    std::array<float,gpu_part_count> gpu_parts{};
    unsigned samples=0;
    bool draw_part(unsigned part) const {return render_thread && (part==cpu_culling || part==cpu_encoding);}
    // Frame time if the graphics card, the application thread and the draw took these times instead.
    float frame_with(float g,float a,float d) const {return std::max(g,render_thread ? std::max(a,d) : a+d)+overhead;}
    // Frames per second gained over now (over the uncapped rate when vertical sync holds it back).
    float gain(float g,float a,float d) const {
        const float base=limit==limit_capped ? busiest : frame,next=frame_with(g,a,d);
        return base>0 && next>0 ? 1000.f/next-1000.f/base : 0.f;
    }
};
Analysis analyse(const std::deque<Sample>& samples,std::size_t window=20);

class ResourceMonitor {
public:
    static ResourceMonitor& instance();
    static constexpr auto period=std::chrono::milliseconds(500);
    static constexpr std::size_t history=120,frame_history=1200;
    ~ResourceMonitor();
    // Starting clears the history. The renderer and the frame loop measure in detail while active.
    void set_active(bool);
    bool active() const {return active_.load(std::memory_order_relaxed);}
    // Any thread; a finished frame's metrics.
    void add(const Metrics&);
    // Bumped by every sample, for readers to skip copying when nothing changed.
    std::uint64_t serial() const {return serial_.load(std::memory_order_acquire);}
    void copy(std::deque<Sample>& samples,std::vector<ThreadGroup>& threads) const;
    // Appends the frames finished after `since` (a count of frames) to `out`, keeping at most frame_history.
    std::uint64_t take_frames(std::uint64_t since,std::deque<Frame>& out) const;
    unsigned logical_cores() const {return cores_;}
    void set_device_name(std::string name) {std::lock_guard lock(mutex_);device_=std::move(name);}
    std::string device_name() const {std::lock_guard lock(mutex_);return device_;}
private:
    ResourceMonitor();
    void run(std::stop_token);
    void take_sample(double elapsed_s,double time_s);
    struct ThreadState {std::uint64_t time=0;std::string name;bool seen=false;};
    mutable std::mutex mutex_;
    std::condition_variable_any wake_;
    std::atomic<bool> active_{false};
    std::atomic<std::uint64_t> serial_{0};
    std::deque<Sample> samples_;
    std::vector<ThreadGroup> threads_;
    std::deque<Frame> frames_;          // recent finished frames, for the per-frame graph
    std::uint64_t frame_count_=0;       // frames ever added since starting
    std::vector<Frame> pending_;        // frames since the last sample
    Metrics latest_;                    // the last frame's
    bool have_latest_=false;
    std::string device_;
    unsigned cores_=1;
    // Monitor thread only.
    std::unordered_map<unsigned long,ThreadState> thread_states_;
    std::uint64_t process_time_=0,system_idle_=0,system_total_=0;
    std::array<std::uint64_t,12> io_{};
    std::uint64_t region_serial_=0;
    std::chrono::steady_clock::time_point region_at_{},started_{};
    std::jthread thread_;
};
}
}
