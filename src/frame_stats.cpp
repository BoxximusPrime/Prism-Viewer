#include "frame_stats.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <numeric>
#include <vector>

namespace prism {
bool FrameStats::add(double interval_ms)
{
    if (!std::isfinite(interval_ms) || interval_ms <= 0.) return false;
    intervals_.push_back(interval_ms);
    total_ms_ += interval_ms;
    elapsed_ms_ += interval_ms;
    recent_.push_back({elapsed_ms_,interval_ms});
    while (recent_.size()>1 && (recent_.size()>capacity || recent_.front().time_ms<elapsed_ms_-recent_window_ms))
        recent_.pop_front();
    since_update_ms_ += interval_ms;
    while (intervals_.size()>1 && (intervals_.size()>capacity || total_ms_-intervals_.front()>=window_ms)) {
        total_ms_ -= intervals_.front();
        intervals_.pop_front();
    }
    if (since_update_ms_<250.) return false;
    since_update_ms_ = 0.;
    std::vector<double> slowest(intervals_.begin(),intervals_.end());
    std::sort(slowest.begin(),slowest.end(),std::greater<>());
    const auto low = [&](double fraction) {
        const auto count=std::max(std::size_t(1),std::size_t(std::ceil(slowest.size()*fraction)));
        return 1000.*double(count)/std::accumulate(slowest.begin(),slowest.begin()+count,0.);
    };
    double fps_ms = 0.;
    std::size_t fps_frames = 0;
    for (auto it=intervals_.rbegin(); it!=intervals_.rend() && fps_ms<fps_window_ms; ++it) {
        fps_ms += *it;
        ++fps_frames;
    }
    rates_ = {1000.*double(fps_frames)/fps_ms,low(.01),low(.001)};
    history_.push_back({elapsed_ms_,rates_});
    while (history_.size()>1 && (history_.size()>121 || history_.front().time_ms<elapsed_ms_-window_ms)) history_.pop_front();
    return true;
}

void FrameStats::clear()
{
    intervals_.clear(); history_.clear(); recent_.clear(); rates_ = {};
    total_ms_ = elapsed_ms_ = since_update_ms_ = 0.;
}
}
