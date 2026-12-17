#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace prism {

// What the login screen says about the grid: Second Life's status page (status.secondlifegrid.net, a Statuspage
// summary) and how many people are in world (the home page data feed).
struct GridStatus {
    enum class Level { ok, maintenance, minor, major };
    Level level=Level::ok;
    std::string description;             // "All Systems Operational"
    std::optional<std::uint32_t> online; // people in world
    // Open incidents, then maintenance that is planned or under way. `when` is a state ("Investigating") or a time
    // in Second Life time ("Tue, Dec 1 · 6:00 AM SLT"); `link` is the notice's page.
    struct Item { std::string title, when, link; bool maintenance=false; };
    std::vector<Item> items;
};

std::optional<GridStatus> parse_grid_status(std::string_view summary_json);
std::optional<std::uint32_t> parse_grid_online(std::string_view homepage_text);
// "2026-12-01T06:00:00.000-08:00" as "Tue, Dec 1 · 6:00 AM SLT" (the page's times are Pacific); empty when not a time.
std::string grid_time(std::string_view iso);

// Fetches both on a thread of its own, so the login screen never waits for the network.
class GridStatusFeed {
public:
    GridStatusFeed();
    ~GridStatusFeed();
    GridStatusFeed(const GridStatusFeed&) = delete;
    GridStatusFeed& operator=(const GridStatusFeed&) = delete;
    void request();                   // fetch now; nothing while a fetch is under way
    std::optional<GridStatus> take(); // the result of a fetch that finished since the last call
private:
    void run(std::stop_token stop);
    std::optional<std::string> get(const wchar_t* host,const wchar_t* path,std::size_t limit);
    std::mutex mutex_;
    std::condition_variable_any changed_;
    bool wanted_=false, fetching_=false, closing_=false;
    std::optional<GridStatus> result_;
    void* request_=nullptr; // the WinHTTP request in flight, so closing can end it
    std::jthread thread_;
};

}
