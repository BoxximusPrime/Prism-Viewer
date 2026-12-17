#include "teleport_history.h"
#include <algorithm>
#include <cmath>
#include <ctime>
#include <format>

namespace prism::history {
namespace {
// The reference viewer's MAX_GLOBAL_POS_OFFSET: closer than this, a visit is to the same place.
constexpr float same_place=5.f;
std::tm local(std::int64_t time) {std::tm out{};const std::time_t t=std::time_t(time);localtime_s(&out,&t);return out;}
// Local midnight at the start of the day `days` before the day of `now`.
std::int64_t midnight(std::int64_t now,int days) {
    auto day=local(now);day.tm_hour=day.tm_min=day.tm_sec=0;day.tm_mday-=days;day.tm_isdst=-1;
    return std::int64_t(std::mktime(&day));
}
// The same day and time `months` back (the reference viewer's month boundaries).
std::int64_t months_back(std::int64_t now,int months) {
    auto day=local(now);day.tm_hour=day.tm_min=day.tm_sec=0;day.tm_mon-=months;day.tm_isdst=-1;
    return std::int64_t(std::mktime(&day));
}
}
void add(std::vector<Place>& places,Place place) {
    const auto found=std::find_if(places.begin(),places.end(),[&](const Place& p) {
        return p.title==place.title && std::hypot(p.x-place.x,p.y-place.y,p.z-place.z)<same_place;
    });
    // Teleporting back through the history can land a little off each time: keep the first position.
    if(found!=places.end()){place.x=found->x;place.y=found->y;place.z=found->z;places.erase(found);}
    places.push_back(std::move(place));
    if(places.size()>place_limit)places.erase(places.begin(),places.begin()+std::ptrdiff_t(places.size()-place_limit));
}
nlohmann::json to_json(const std::vector<Place>& places) {
    auto out=nlohmann::json::array();
    for(const auto& p:places)out.push_back({{"title",p.title},{"region",p.region},{"x",p.x},{"y",p.y},{"z",p.z},{"time",p.time}});
    return out;
}
std::vector<Place> from_json(const nlohmann::json& json) {
    std::vector<Place> out;
    if(!json.is_array())return out;
    for(const auto& entry:json) {
        if(!entry.is_object())continue;
        Place p;
        try {
            p.title=entry.value("title",std::string{});p.region=entry.value("region",std::string{});
            p.x=entry.value("x",0.f);p.y=entry.value("y",0.f);p.z=entry.value("z",0.f);p.time=entry.value("time",std::int64_t(0));
        } catch(const nlohmann::json::exception&) {continue;}
        if(p.region.empty() || !std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))continue;
        if(p.title.empty())p.title=p.region;
        out.push_back(std::move(p));
    }
    if(out.size()>place_limit)out.erase(out.begin(),out.begin()+std::ptrdiff_t(out.size()-place_limit));
    return out;
}
unsigned section(std::int64_t time,std::int64_t now) {
    for(int day=0;day<6;++day)if(time>=midnight(now,day))return unsigned(day);
    if(time>=months_back(now,1))return 6;
    if(time>=months_back(now,6))return 7;
    return 8;
}
std::string time_of_day(std::int64_t time,std::int64_t now) {
    if(section(time,now)>1)return {};
    const auto t=local(time);
    const int hour=t.tm_hour%12==0 ? 12 : t.tm_hour%12;
    return std::format("{}:{:02} {}",hour,t.tm_min,t.tm_hour<12 ? "AM" : "PM");
}
std::string slurl(const Place& place) {
    static constexpr char hex[]="0123456789ABCDEF";
    std::string url="https://maps.secondlife.com/secondlife/";
    for(const unsigned char c:place.region) {
        if((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_' || c=='.' || c=='~')url+=char(c);
        else {url+='%';url+=hex[c>>4];url+=hex[c&15];}
    }
    for(const float v:{place.x,place.y,place.z})url+="/"+std::to_string(std::lround(v));
    return url;
}
}
