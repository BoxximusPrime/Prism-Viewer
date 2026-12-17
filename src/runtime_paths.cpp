#include "runtime_paths.h"
#include <cctype>
#include <cstdlib>
#include <list>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace prism {
namespace {
// Whether path begins with the folder root, compared without regard to case or slash direction.
bool under(std::string_view path,std::string_view root,std::string_view& rest) {
    if(path.size()<root.size())return false;
    for(std::size_t i=0;i<root.size();++i) {
        auto a=path[i],b=root[i];if(a=='\\')a='/';if(b=='\\')b='/';
        if(std::tolower(static_cast<unsigned char>(a))!=std::tolower(static_cast<unsigned char>(b)))return false;
    }
    if(path.size()==root.size()) {rest={};return true;} // the folder itself
    if(path[root.size()]!='/' && path[root.size()]!='\\')return false;
    rest=path.substr(root.size()+1);return true;
}
std::filesystem::path local_app_data() {
    wchar_t* local=nullptr;std::size_t size=0;std::filesystem::path directory=std::filesystem::temp_directory_path()/L"Prism";
    if(_wdupenv_s(&local,&size,L"LOCALAPPDATA")==0 && local) {directory=std::filesystem::path(local)/L"Prism";std::free(local);}
    return directory;
}
std::filesystem::path made(std::filesystem::path directory) {std::error_code ignored;std::filesystem::create_directories(directory,ignored);return directory;}
}
std::filesystem::path executable_directory() {
    static const auto directory=[] {
        std::wstring path(32768,L'\0');const auto length=GetModuleFileNameW(nullptr,path.data(),DWORD(path.size()));
        path.resize(length && length<path.size() ? length : 0);return std::filesystem::path(path).parent_path();
    }();
    return directory;
}
bool packaged() {
    static const bool is=[] {std::error_code error;return std::filesystem::is_directory(executable_directory()/L"shaders",error);}();
    return is;
}
const char* runtime_path(const char* build_path) {
    if(!packaged())return build_path;
    static std::mutex mutex;static std::unordered_map<std::string_view,const std::string*> found;static std::list<std::string> held;
    std::lock_guard lock(mutex);
    if(const auto it=found.find(build_path);it!=found.end())return it->second->c_str();
    // The build tree lies inside the source tree, so it is tried first. Its shaders all lie in its top folder, which
    // the shader folder macros name itself.
    std::string_view rest;std::filesystem::path path;
    if(under(build_path,PRISM_BUILD_ROOT,rest))path=executable_directory()/L"shaders"/std::filesystem::path(rest);
    else if(under(build_path,PRISM_SOURCE_ROOT,rest))path=executable_directory()/std::filesystem::path(rest);
    else path=build_path;
    const auto& text=held.emplace_back(path.make_preferred().string());
    found.emplace(std::string_view(held.emplace_back(build_path)),&text);
    return text.c_str();
}
std::filesystem::path log_directory() {
    return packaged() ? made(local_app_data()/L"logs") : std::filesystem::path(PRISM_SESSION_EVIDENCE).parent_path();
}
std::filesystem::path session_evidence_path() {
    return packaged() ? log_directory()/L"session-evidence.jsonl" : std::filesystem::path(PRISM_SESSION_EVIDENCE);
}
std::filesystem::path licenses_directory() {
    return packaged() ? executable_directory()/L"licenses" : std::filesystem::path(PRISM_SOURCE_ROOT)/L"third_party"/L"licenses";
}
std::filesystem::path performance_directory() {
    return packaged() ? local_app_data()/L"performance" : std::filesystem::path(PRISM_PERFORMANCE_DIR);
}
}
