#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>

namespace prism {

struct FrameRates { double fps = 0, low1 = 0, low01 = 0; };
struct FrameRatePoint { double time_ms; FrameRates rates; };
struct FrameIntervalPoint { double time_ms; double interval_ms; };
struct RenderStats {
    std::uint64_t draws=0,occluded_draws=0,occluded_objects=0,triangles=0;
    bool valid=false,occlusion_enabled=false,indirect=false;
    bool operator==(const RenderStats&) const = default;
};

// FPS uses the last 500 ms; lows and history retain 30 seconds. Updates at most four times per second.
class FrameStats {
public:
    bool add(double interval_ms);
    void clear();
    const FrameRates& rates() const { return rates_; }
    const std::deque<FrameRatePoint>& history() const { return history_; }
    const std::deque<FrameIntervalPoint>& recent() const { return recent_; }
    std::size_t samples() const { return intervals_.size(); }
    static constexpr double fps_window_ms = 500.;
    static constexpr double window_ms = 30000.;
    static constexpr double recent_window_ms = 1000.;
    static constexpr std::size_t capacity = 16384;
private:
    std::deque<double> intervals_;
    std::deque<FrameRatePoint> history_;
    std::deque<FrameIntervalPoint> recent_;
    FrameRates rates_;
    double total_ms_ = 0, elapsed_ms_ = 0, since_update_ms_ = 0;
};
}
