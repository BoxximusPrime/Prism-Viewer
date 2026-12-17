#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "grid_status.h"
#include "session_http.h"

#include <nlohmann/json.hpp>
#include <windows.h>
#include <winhttp.h>

#include <algorithm>
#include <charconv>
#include <chrono>

namespace prism {
namespace {
std::string text_of(const nlohmann::json& object,const char* key)
{
    const auto it=object.find(key);
    return it!=object.end() && it->is_string() ? it->get<std::string>() : std::string();
}
// "in_progress" as "In progress".
std::string words(std::string state)
{
    std::replace(state.begin(),state.end(),'_',' ');
    if (!state.empty() && state[0]>='a' && state[0]<='z') state[0]=char(state[0]-'a'+'A');
    return state;
}
}

std::string grid_time(std::string_view iso)
{
    // YYYY-MM-DDTHH:MM, then seconds and the zone.
    if (iso.size()<16 || iso[4]!='-' || iso[7]!='-' || iso[10]!='T' || iso[13]!=':') return {};
    const auto number=[&](std::size_t at,std::size_t length) {
        int value=-1; const auto* first=iso.data()+at;
        const auto result=std::from_chars(first,first+length,value);
        return result.ec==std::errc{} && result.ptr==first+length ? value : -1;
    };
    const int year=number(0,4),month=number(5,2),day=number(8,2),hour=number(11,2),minute=number(14,2);
    if (year<2000 || month<1 || month>12 || day<1 || day>31 || hour<0 || hour>23 || minute<0 || minute>59) return {};
    const std::chrono::year_month_day date{std::chrono::year{year},std::chrono::month{unsigned(month)},std::chrono::day{unsigned(day)}};
    if (!date.ok()) return {};
    static constexpr const char* days[]{"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
    static constexpr const char* months[]{"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    const auto weekday=std::chrono::weekday{std::chrono::sys_days{date}}.c_encoding();
    std::string out=std::string(days[weekday])+", "+months[month-1]+" "+std::to_string(day)+" \xC2\xB7 "+
        std::to_string(hour%12==0 ? 12 : hour%12)+":"+(minute<10 ? "0" : "")+std::to_string(minute)+(hour<12 ? " AM" : " PM");
    // Pacific time is Second Life time.
    const auto zone=iso.size()>=6 ? iso.substr(iso.size()-6) : std::string_view{};
    if (zone=="-08:00" || zone=="-07:00") out+=" SLT";
    return out;
}

std::optional<GridStatus> parse_grid_status(std::string_view summary_json)
{
    const auto data=nlohmann::json::parse(summary_json,nullptr,false);
    if (!data.is_object()) return std::nullopt;
    const auto status=data.find("status");
    if (status==data.end() || !status->is_object()) return std::nullopt;
    GridStatus out;
    out.description=text_of(*status,"description");
    const auto indicator=text_of(*status,"indicator");
    out.level=indicator=="none" ? GridStatus::Level::ok : indicator=="maintenance" ? GridStatus::Level::maintenance :
              indicator=="minor" ? GridStatus::Level::minor : GridStatus::Level::major;
    if (out.description.empty()) return std::nullopt;
    if (const auto incidents=data.find("incidents");incidents!=data.end() && incidents->is_array())
        for (const auto& incident : *incidents) {
            if (!incident.is_object() || out.items.size()>=3) continue;
            GridStatus::Item item;
            item.title=text_of(incident,"name"); item.when=words(text_of(incident,"status")); item.link=text_of(incident,"shortlink");
            if (!item.title.empty()) out.items.push_back(std::move(item));
        }
    if (const auto planned=data.find("scheduled_maintenances");planned!=data.end() && planned->is_array())
        for (const auto& maintenance : *planned) {
            if (!maintenance.is_object() || out.items.size()>=3) continue;
            GridStatus::Item item; item.maintenance=true;
            item.title=text_of(maintenance,"name"); item.link=text_of(maintenance,"shortlink");
            const auto state=text_of(maintenance,"status");
            item.when=state=="scheduled" ? grid_time(text_of(maintenance,"scheduled_for")) : words(state);
            if (state!="scheduled" && out.level==GridStatus::Level::ok) out.level=GridStatus::Level::maintenance;
            if (!item.title.empty()) out.items.push_back(std::move(item));
        }
    // Only pages the status site itself serves are opened from the login screen.
    for (auto& item : out.items)
        if (!item.link.starts_with("https://stspg.io/") && !item.link.starts_with("https://status.secondlifegrid.net/")) item.link.clear();
    return out;
}

// Alternating lines of name and value; "inworld" is the number of people in world.
std::optional<std::uint32_t> parse_grid_online(std::string_view text)
{
    std::string_view previous;
    while (!text.empty()) {
        const auto end=text.find('\n');
        auto line=text.substr(0,end);
        text.remove_prefix(end==std::string_view::npos ? text.size() : end+1);
        while (!line.empty() && (line.back()=='\r' || line.back()==' ')) line.remove_suffix(1);
        if (previous=="inworld") {
            std::uint32_t value=0;
            const auto result=std::from_chars(line.data(),line.data()+line.size(),value);
            if (result.ec==std::errc{} && result.ptr==line.data()+line.size() && value<100000000u) return value;
            return std::nullopt;
        }
        previous=line;
    }
    return std::nullopt;
}

GridStatusFeed::GridStatusFeed() : thread_([this](std::stop_token stop) { run(stop); }) {}

GridStatusFeed::~GridStatusFeed()
{
    {
        std::lock_guard lock(mutex_);
        closing_=true;
        // Ends a request that is waiting on the network, so closing the viewer never waits for it.
        if (request_) { WinHttpCloseHandle(static_cast<HINTERNET>(request_)); request_=nullptr; }
    }
    thread_.request_stop();
    changed_.notify_all();
}

void GridStatusFeed::request()
{
    { std::lock_guard lock(mutex_); if (fetching_ || wanted_) return; wanted_=true; }
    changed_.notify_all();
}

std::optional<GridStatus> GridStatusFeed::take()
{
    std::lock_guard lock(mutex_);
    return std::exchange(result_,std::nullopt);
}

std::optional<std::string> GridStatusFeed::get(const wchar_t* host,const wchar_t* path,std::size_t limit)
{
    struct Handle { HINTERNET value=nullptr; ~Handle() { if (value) WinHttpCloseHandle(value); } };
    Handle session{WinHttpOpen(session::user_agent().c_str(),WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
    if (!session.value) return std::nullopt;
    WinHttpSetTimeouts(session.value,6000,6000,6000,8000);
    Handle connection{WinHttpConnect(session.value,host,INTERNET_DEFAULT_HTTPS_PORT,0)};
    if (!connection.value) return std::nullopt;
    const wchar_t* accept[]{L"application/json",L"text/plain",nullptr};
    HINTERNET request=WinHttpOpenRequest(connection.value,L"GET",path,nullptr,WINHTTP_NO_REFERER,accept,WINHTTP_FLAG_SECURE);
    if (!request) return std::nullopt;
    {
        std::lock_guard lock(mutex_);
        if (closing_) { WinHttpCloseHandle(request); return std::nullopt; }
        request_=request;
    }
    // The destructor may have closed the request meanwhile; every call on it then fails and this returns nothing.
    std::optional<std::string> body;
    DWORD disabled=WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
    DWORD status=0,size=sizeof(status);
    if (WinHttpSetOption(request,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)) &&
        WinHttpSendRequest(request,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0) && WinHttpReceiveResponse(request,nullptr) &&
        WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX) &&
        status==200) {
        std::string received; bool complete=false;
        for (;;) {
            char buffer[8192]; DWORD count=0;
            if (!WinHttpReadData(request,buffer,sizeof(buffer),&count)) break;
            if (!count) { complete=true; break; }
            if (count>limit-received.size()) break;
            received.append(buffer,count);
        }
        if (complete) body=std::move(received);
    }
    std::lock_guard lock(mutex_);
    if (request_) { WinHttpCloseHandle(request); request_=nullptr; }
    return body;
}

void GridStatusFeed::run(std::stop_token stop)
{
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock,stop,[&] { return wanted_; });
            if (stop.stop_requested()) return;
            wanted_=false; fetching_=true;
        }
        std::optional<GridStatus> status;
        if (const auto summary=get(L"status.secondlifegrid.net",L"/api/v2/summary.json",512*1024)) status=parse_grid_status(*summary);
        if (status && !stop.stop_requested())
            if (const auto feed=get(L"api.secondlife.com",L"/datafeeds/homepage.txt",16*1024)) status->online=parse_grid_online(*feed);
        std::lock_guard lock(mutex_);
        fetching_=false;
        if (status) result_=std::move(status);
    }
}

}
