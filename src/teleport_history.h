#pragma once
// Teleport history (the Teleport History window, ui_teleport_history.cpp): the places the agent arrived at, by
// teleport or at login, kept per account. Behaves as the reference viewer's LLTeleportHistoryStorage and its panel:
// a place visited again (same title, within 5 m) moves to the top keeping its first position, and the list is shown
// in sections by how long ago, with a time of day only for today and yesterday. Pure, so it can be tested.
#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace prism::history {
struct Place {
    std::string title;  // "Parcel, Region", or the region alone
    std::string region;
    float x=0,y=0,z=0;  // in the region
    std::int64_t time=0;// seconds since 1970
    bool operator==(const Place&) const = default;
};
inline constexpr std::size_t place_limit=300;
// Oldest first. A repeat visit replaces the earlier entry; the oldest go past place_limit.
void add(std::vector<Place>&,Place);
nlohmann::json to_json(const std::vector<Place>&);
std::vector<Place> from_json(const nlohmann::json&);
// The sections, newest first.
inline constexpr const char* section_names[]{"Today","Yesterday","2 days ago","3 days ago","4 days ago","5 days ago",
    "6 days and older","1 month and older","6 months and older"};
inline constexpr unsigned section_count=9;
// Which section a visit at `time` falls in, seen at `now` (both seconds since 1970, in the computer's time zone).
unsigned section(std::int64_t time,std::int64_t now);
// "3:42 PM" for today and yesterday; empty for older visits.
std::string time_of_day(std::int64_t time,std::int64_t now);
// "https://maps.secondlife.com/secondlife/Region/x/y/z": a SLurl, as teleports and the place window read it.
std::string slurl(const Place&);
}
