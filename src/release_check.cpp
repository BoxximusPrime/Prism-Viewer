#include "release_check.h"
#include "version.h"

#include <nlohmann/json.hpp>

#include <array>
#include <charconv>
#include <utility>

namespace prism {
namespace {
// "v0.2.3" or "0.2.3".
std::optional<std::array<unsigned,3>> version_numbers(std::string_view text)
{
    if (text.starts_with('v')) text.remove_prefix(1);
    std::array<unsigned,3> numbers{};
    const char* at=text.data(); const char* const end=at+text.size();
    for (std::size_t i=0;i<numbers.size();++i) {
        if (i) { if (at==end || *at!='.') return std::nullopt; ++at; }
        const auto result=std::from_chars(at,end,numbers[i]);
        if (result.ec!=std::errc{}) return std::nullopt;
        at=result.ptr;
    }
    return at==end ? std::optional(numbers) : std::nullopt;
}
}

std::optional<std::string> parse_newer_release(std::string_view json,std::string_view current)
{
    const auto data=nlohmann::json::parse(json,nullptr,false);
    if (!data.is_object()) return std::nullopt;
    const auto tag=data.find("tag_name");
    if (tag==data.end() || !tag->is_string()) return std::nullopt;
    const auto latest=version_numbers(tag->get_ref<const std::string&>()),own=version_numbers(current);
    if (!latest || !own) return std::nullopt;
    if (*latest<=*own) return std::string();
    return std::to_string((*latest)[0])+"."+std::to_string((*latest)[1])+"."+std::to_string((*latest)[2]);
}

ReleaseCheck::~ReleaseCheck() { web_.close(); }

void ReleaseCheck::request()
{
    { std::lock_guard lock(mutex_); if (running_) return; running_=true; }
    thread_=std::jthread([this] {
        Result result;
        if (const auto body=web_.get(L"api.github.com",L"/repos/BoxximusPrime/Prism-Viewer/releases/latest",512*1024))
            if (auto newer=parse_newer_release(*body,version_text())) result={true,std::move(*newer)};
        std::lock_guard lock(mutex_);
        result_=std::move(result); running_=false;
    });
}

std::optional<ReleaseCheck::Result> ReleaseCheck::take()
{
    std::lock_guard lock(mutex_);
    return std::exchange(result_,std::nullopt);
}

}
