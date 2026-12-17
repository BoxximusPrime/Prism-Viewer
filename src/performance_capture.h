#pragma once

#include "frame_metrics.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <filesystem>
#include <future>
#include <string>
#include <vector>

namespace prism {
// Main-thread owner. GPU samples arrive after their normal frame fence completes.
class PerformanceCapture {
public:
    using Clock = std::chrono::steady_clock;
    static constexpr std::size_t capacity = 32768;
    enum class State { idle, recording, draining, saving, saved, failed };
    ~PerformanceCapture();
    bool start(const std::filesystem::path& root, nlohmann::json metadata,
               double seconds = 15., Clock::time_point now = Clock::now());
    bool begin_frame(Clock::time_point now = Clock::now());
    void complete(const Metrics&);
    void stop(const char* reason = "manual");
    void tick(Clock::time_point now = Clock::now());
    void finish();
    void fail(std::string error);
    // Sets a manifest field while the capture records or drains (agent control's requests); ignored otherwise.
    void annotate(const std::string& key, nlohmann::json value) { if (recording() || state_ == State::draining) metadata_[key] = std::move(value); }
    bool recording() const { return state_ == State::recording; }
    bool busy() const { return recording() || state_ == State::draining || state_ == State::saving; }
    State state() const { return state_; }
    const std::filesystem::path& directory() const { return directory_; }
    std::string status() const;
private:
    State state_ = State::idle;
    Clock::time_point started_{};
    double seconds_ = 15.;
    std::size_t expected_ = 0;
    std::filesystem::path directory_;
    nlohmann::json metadata_;
    std::vector<Metrics> samples_;
    std::future<void> writer_;
    std::string error_;
    void save_when_drained();
};

// Hash files before recording; never read executable/shader files in a measured frame.
nlohmann::json performance_build_fingerprint(const std::vector<std::filesystem::path>& files);
nlohmann::ordered_json metric_values(const Metrics&);
void write_metrics_header(std::ostream&);
void write_metrics_row(std::ostream&, const Metrics&);
}
