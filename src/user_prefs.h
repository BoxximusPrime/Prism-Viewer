#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <nlohmann/json.hpp>

namespace prism {

// Process-wide, thread-safe storage for nonsecret JSON preferences.
class UserPrefs final {
public:
    UserPrefs() = delete;
    static std::filesystem::path DefaultPath();
    // Call before using preferences. An empty path selects an in-memory store.
    static bool Load(const std::filesystem::path& path = DefaultPath());
    // Saves immediately; false leaves the previous file and in-memory value intact.
    static bool Save(const std::string& key, const nlohmann::json& value);

    // Whether any preference's key starts with `prefix`, and forgetting all of those in one save. Accounts' own are not looked at.
    static bool Any(std::string_view prefix);
    static bool Remove(std::string_view prefix);

    static bool SaveForAccount(const std::string& account, const std::string& key, const nlohmann::json& value);
    template<class T>
    static T GetForAccount(const std::string& account, const std::string& key, const T& fallback) {
        if(account.empty())return fallback;
        const auto value=Read(key,account);
        if(value.is_null())return fallback;
        try {return value.get<T>();}
        catch(const nlohmann::json::exception&) {return fallback;}
    }

    // The fallback defines the default, including for values with the wrong type.
    template<class T>
    static T Get(const std::string& key, const T& fallback) {
        const auto value = Read(key);
        if (value.is_null()) return fallback;
        try { return value.get<T>(); }
        catch (const nlohmann::json::exception&) { return fallback; }
    }

private:
    static nlohmann::json Read(const std::string& key, const std::string& account = {});
    static bool Write(const std::string& key, const nlohmann::json& value, const std::string& account);
};

}
