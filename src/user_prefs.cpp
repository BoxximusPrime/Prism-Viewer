#include "user_prefs.h"

#include <windows.h>
#include <shlobj.h>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <mutex>

namespace prism {
namespace {
std::mutex mutex;
std::filesystem::path file;
nlohmann::json values = nlohmann::json::object();
bool writable = false;
constexpr std::size_t max_bytes = 1024 * 1024;

bool failure(const char* operation) {
    std::cerr << "User preferences: " << operation << " failed; the saved file was left unchanged.\n";
    return false;
}
// Another Prism process may have saved since this one loaded; start each save from the file on disk so its keys survive.
void refresh_from_disk() {
    try {
        if (file.empty() || !std::filesystem::exists(file) || std::filesystem::file_size(file) > max_bytes) return;
        std::ifstream input(file,std::ios::binary); if (!input) return;
        auto loaded = nlohmann::json::parse(input,nullptr,false);
        if (!input.bad() && loaded.is_object()) values = std::move(loaded);
    } catch (const std::exception&) {}
}
// A file that is not a preference object (cut short, emptied, edited by hand) is moved beside itself as
// user-prefs.unreadable-<UTC time>.json, and the viewer starts from its defaults and saves again. Kept, not deleted,
// so a tester can send it.
bool set_aside_unreadable() {
    SYSTEMTIME now{};GetSystemTime(&now);
    wchar_t name[64];
    swprintf_s(name,L"user-prefs.unreadable-%04u%02u%02u-%02u%02u%02u.json",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond);
    if (!MoveFileExW(file.c_str(),(file.parent_path()/name).c_str(),MOVEFILE_WRITE_THROUGH)) return false;
    std::cerr << "User preferences: the saved file could not be read; it was set aside and defaults are in use.\n";
    return true;
}
// Replaces the file, then the values in memory; on failure both stay as they were. `mutex` is held.
bool store(nlohmann::json next) {
    auto temporary = file;
    temporary += L".tmp." + std::to_wstring(GetCurrentProcessId());
    try {
        if (!file.empty()) {
            const auto contents = next.dump(2) + '\n';
            if (contents.size() > max_bytes) return failure("save (size limit)");
            if (!file.parent_path().empty()) std::filesystem::create_directories(file.parent_path());
            std::ofstream output(temporary,std::ios::binary | std::ios::trunc);
            output << contents;
            output.close();
            if (!output || !MoveFileExW(temporary.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
                throw std::runtime_error("Preference file replacement failed");
        }
        values = std::move(next);
        return true;
    } catch (const std::exception&) {
        std::error_code ignored;
        std::filesystem::remove(temporary,ignored);
        return failure("save");
    }
}
}

std::filesystem::path UserPrefs::DefaultPath()
{
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,KF_FLAG_DONT_VERIFY,nullptr,&path))) {
        failure("locating user directory; using memory only");
        return {};
    }
    const auto result = std::filesystem::path(path)/L"Prism"/L"user-prefs.json";
    CoTaskMemFree(path);
    return result;
}

bool UserPrefs::Load(const std::filesystem::path& path)
{
    std::lock_guard lock(mutex);
    file = path;
    values = nlohmann::json::object();
    writable = false;
    try {
        if (!file.empty() && std::filesystem::exists(file)) {
            std::ifstream input(file,std::ios::binary);
            if (!input) return failure("load");
            auto loaded = std::filesystem::file_size(file) > max_bytes ? nlohmann::json() : nlohmann::json::parse(input,nullptr,false);
            if (input.bad()) return failure("load");
            input.close();
            if (loaded.is_object()) values = std::move(loaded);
            else if (!set_aside_unreadable()) return failure("load");
        }
        writable = true;
        return true;
    } catch (const std::exception&) { return failure("load"); }
}

nlohmann::json UserPrefs::Read(const std::string& key, const std::string& account)
{
    std::lock_guard lock(mutex);
    const auto* scope=&values;
    if(!account.empty()) {
        const auto accounts=values.find("accounts");
        if(accounts==values.end() || !accounts->is_object())return {};
        const auto user=accounts->find(account);if(user==accounts->end() || !user->is_object())return {};
        scope=&*user;
    }
    const auto it=scope->find(key);return it==scope->end()?nlohmann::json{}:*it;
}

bool UserPrefs::Save(const std::string& key, const nlohmann::json& value) {return Write(key,value,{});}
bool UserPrefs::SaveForAccount(const std::string& account,const std::string& key,const nlohmann::json& value) {
    return !account.empty() && Write(key,value,account);
}
bool UserPrefs::Any(std::string_view prefix) {
    std::lock_guard lock(mutex);
    for(const auto& item:values.items())if(item.key().starts_with(prefix))return true;
    return false;
}
bool UserPrefs::Remove(std::string_view prefix) {
    std::lock_guard lock(mutex);
    if (!writable) return failure("save (store unavailable)");
    refresh_from_disk();
    auto next=nlohmann::json::object();
    for(const auto& item:values.items())if(!item.key().starts_with(prefix))next[item.key()]=item.value();
    return next.size()==values.size() || store(std::move(next));
}
bool UserPrefs::Write(const std::string& key, const nlohmann::json& value, const std::string& account)
{
    std::lock_guard lock(mutex);
    if (!writable) return failure("save (store unavailable)");
    try {
        refresh_from_disk();
        auto next = values;
        auto& scope=account.empty()?next:next["accounts"][account];
        if(scope.contains(key) && scope[key]==value)return true;
        scope[key]=value;
        return store(std::move(next));
    } catch (const std::exception&) { return failure("save"); }
}

}
