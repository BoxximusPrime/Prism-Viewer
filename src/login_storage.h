#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace prism {

enum class StorageResult { ok, missing, invalid, unavailable };
struct SavedLogin {
    std::string username;
    std::vector<std::uint8_t> password;
    SavedLogin() = default;
    SavedLogin(std::string_view username, std::string_view password);
    SavedLogin(SavedLogin&&) noexcept = default;
    SavedLogin& operator=(SavedLogin&&) noexcept;
    SavedLogin(const SavedLogin&) = delete;
    SavedLogin& operator=(const SavedLogin&) = delete;
    ~SavedLogin();
};
struct StoredLogin {
    StorageResult result = StorageResult::unavailable;
    std::optional<SavedLogin> login;
};
struct StoredAccounts { StorageResult result=StorageResult::ok; std::vector<std::string> usernames; };
class CredentialStore {
public:
    virtual ~CredentialStore() = default;
    virtual StoredLogin load() = 0;
    virtual StorageResult save(const SavedLogin& login) = 0;
    virtual StorageResult remove() = 0;
    virtual StoredAccounts accounts();
    virtual StoredLogin load(std::string_view username);
    virtual StorageResult remove(std::string_view username);
};
class WindowsCredentialStore final : public CredentialStore {
public:
    explicit WindowsCredentialStore(std::wstring target) : target_(std::move(target)) {}
    StoredLogin load() override;
    StorageResult save(const SavedLogin& login) override;
    StorageResult remove() override;
    StoredAccounts accounts() override;
    StoredLogin load(std::string_view username) override;
    StorageResult remove(std::string_view username) override;
private:
    std::wstring target_;
};

// The name an account is filed under: lower case, "first last", with "resident" for a missing last name.
std::string login_account_key(std::string_view name);
// The multi-factor token the grid gave an account at its last login (mfa_hash), kept in Windows' Credential Manager
// apart from the saved password, so a code is asked for only when the grid asks again, as in the official viewer.
std::string load_mfa_token(std::string_view username);
void save_mfa_token(std::string_view username,std::string_view token);

enum class LoginStorageError { none, load, save, remove };
class LoginMemory {
public:
    explicit LoginMemory(CredentialStore* store) : store_(store) {}
    std::optional<SavedLogin> load();
    std::optional<SavedLogin> select(std::string_view username);
    // An account that is about to be typed: nothing selected, remembered or not as asked.
    void fresh(bool remember);
    std::vector<std::string> accounts();
    void set_enabled(bool enabled);
    bool enabled() const { return enabled_; }
    bool username_changed(std::string_view username);
    void password_changed();
    void begin(std::string_view username, std::string_view password);
    void online();
    void failed();
    std::optional<SavedLogin> offline(std::string_view current_username);
    LoginStorageError error() const { return error_; }
private:
    CredentialStore* store_ = nullptr;
    std::optional<SavedLogin> pending_;
    std::string autofilled_username_, attempt_username_, selected_username_;
    bool enabled_ = false, autofilled_ = false, was_online_ = false, saved_attempt_ = false;
    LoginStorageError error_ = LoginStorageError::none;
};

}
