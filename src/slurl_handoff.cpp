#include "slurl_handoff.h"
#include <algorithm>
#include <vector>

namespace slurl {
namespace {
constexpr ULONG_PTR copy_data_tag=0x50534C55; // "PSLU"
constexpr std::size_t longest=2048;
bool starts(std::string_view text,std::string_view prefix) {
    return text.size()>=prefix.size() && std::equal(prefix.begin(),prefix.end(),text.begin(),[](char a,char b){return a==(b>='A' && b<='Z' ? char(b-'A'+'a') : b);});
}
}

std::optional<std::string> normalize(std::string_view url) {
    while(!url.empty() && (url.front()==' ' || url.front()=='"'))url.remove_prefix(1);
    while(!url.empty() && (url.back()==' ' || url.back()=='"'))url.remove_suffix(1);
    if(url.empty() || url.size()>longest)return {};
    for(const char c:url)if(static_cast<unsigned char>(c)<32 || c==127)return {};
    if(starts(url,"secondlife://"))return std::string(url);
    // x-grid-location-info://<grid>/<region>/x/y/z or x-grid-location-info://<grid>/app/...: only Second Life's grids.
    constexpr std::string_view grid_scheme="x-grid-location-info://";
    if(!starts(url,grid_scheme))return {};
    url.remove_prefix(grid_scheme.size());
    const auto slash=url.find('/');if(slash==std::string_view::npos)return {};
    std::string grid(url.substr(0,slash));std::ranges::transform(grid,grid.begin(),[](char c){return c>='A' && c<='Z' ? char(c-'A'+'a') : c;});
    const bool second_life=grid.empty() || grid.ends_with("lindenlab.com") || grid.ends_with("secondlife.com") || grid=="agni" || grid=="secondlife";
    if(!second_life)return {};
    const auto rest=url.substr(slash+1);
    return std::string(starts(rest,"app/") ? "secondlife:///" : "secondlife://")+std::string(rest);
}

bool started_for_url(int argc,char** argv) {
    for(int i=1;i<argc;++i)if(std::string_view(argv[i])=="-url" || std::string_view(argv[i])=="--url")return true;
    return false;
}

std::optional<std::string> command_line_url(int argc,char** argv) {
    for(int i=1;i+1<argc;++i) {
        const std::string_view arg=argv[i];
        if(arg=="-url" || arg=="--url")return normalize(argv[i+1]);
    }
    return {};
}

bool send_to_running_viewer(const std::string& url) {
    // Every visible Prism window; hidden ones are offline checks and benchmarks.
    std::vector<HWND> windows;
    EnumWindows([](HWND window,LPARAM found)->BOOL {
        wchar_t name[32]{};
        if(GetClassNameW(window,name,32) && std::wstring_view(name)==L"PrismWindow" && IsWindowVisible(window))
            reinterpret_cast<std::vector<HWND>*>(found)->push_back(window);
        return TRUE;
    },reinterpret_cast<LPARAM>(&windows));
    for(const auto window:windows) {
        DWORD process=0;GetWindowThreadProcessId(window,&process);
        AllowSetForegroundWindow(process); // so it can come to the front
        COPYDATASTRUCT data{copy_data_tag,DWORD(url.size()),const_cast<char*>(url.data())};
        DWORD_PTR result=0;
        if(SendMessageTimeoutW(window,WM_COPYDATA,0,reinterpret_cast<LPARAM>(&data),SMTO_ABORTIFHUNG,5000,&result) && result==TRUE)return true;
    }
    return false;
}

std::optional<std::string> received(LPARAM copy_data) {
    const auto* data=reinterpret_cast<const COPYDATASTRUCT*>(copy_data);
    if(!data || data->dwData!=copy_data_tag || !data->lpData || data->cbData>longest)return {};
    return normalize(std::string_view(static_cast<const char*>(data->lpData),data->cbData));
}
}
