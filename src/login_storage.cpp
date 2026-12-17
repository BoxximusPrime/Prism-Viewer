#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "login_storage.h"
#include <windows.h>
#include <wincred.h>

#include <algorithm>

namespace prism {
namespace {
void wipe(std::vector<std::uint8_t>& value) { if (!value.empty()) SecureZeroMemory(value.data(),value.size()); }
void wipe(std::string& value) { if (!value.empty()) SecureZeroMemory(value.data(),value.size()); }
bool valid_utf8(std::string_view value, std::size_t limit)
{
    return !value.empty() && value.size() <= limit && value.find('\0') == std::string_view::npos &&
           MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),int(value.size()),nullptr,0) > 0;
}
std::optional<std::wstring> wide(std::string_view value)
{
    const int count = MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),int(value.size()),nullptr,0);
    if (count <= 0) return std::nullopt;
    std::wstring output(std::size_t(count),L'\0');
    if (MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,value.data(),int(value.size()),output.data(),count) != count) return std::nullopt;
    return output;
}
std::optional<std::string> utf8(std::wstring_view value)
{
    const int count = WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),int(value.size()),nullptr,0,nullptr,nullptr);
    if (count <= 0 || count > 128) return std::nullopt;
    std::string output(std::size_t(count),'\0');
    if (WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,value.data(),int(value.size()),output.data(),count,nullptr,nullptr) != count)
        return std::nullopt;
    return output;
}
struct CredentialBlock {
    PCREDENTIALW value = nullptr;
    ~CredentialBlock() {
        if (!value) return;
        if (value->CredentialBlob && value->CredentialBlobSize <= CRED_MAX_CREDENTIAL_BLOB_SIZE)
            SecureZeroMemory(value->CredentialBlob,value->CredentialBlobSize);
        CredFree(value);
    }
};
}

SavedLogin::SavedLogin(std::string_view name, std::string_view secret) : username(name), password(secret.begin(),secret.end()) {}
SavedLogin& SavedLogin::operator=(SavedLogin&& other) noexcept
{
    if (this != &other) { wipe(username); wipe(password); username = std::move(other.username); password = std::move(other.password); }
    return *this;
}
SavedLogin::~SavedLogin() { wipe(username); wipe(password); }

namespace {
StoredLogin read_credential(const std::wstring& target_)
{
    CredentialBlock block;
    if (target_.empty() || target_.find(L'\0') != std::wstring::npos) return {StorageResult::invalid,{}};
    if (!CredReadW(target_.c_str(),CRED_TYPE_GENERIC,0,&block.value))
        return {GetLastError() == ERROR_NOT_FOUND ? StorageResult::missing : StorageResult::unavailable,{}};
    if (!block.value->UserName || !block.value->CredentialBlob || !block.value->CredentialBlobSize ||
        block.value->CredentialBlobSize > 1024) return {StorageResult::invalid,{}};
    const auto length = wcsnlen_s(block.value->UserName,CRED_MAX_USERNAME_LENGTH+1);
    if (!length || length > CRED_MAX_USERNAME_LENGTH) return {StorageResult::invalid,{}};
    auto username = utf8(std::wstring_view(block.value->UserName,length));
    const std::string_view password(reinterpret_cast<const char*>(block.value->CredentialBlob),block.value->CredentialBlobSize);
    if (!username || !valid_utf8(*username,128) || !valid_utf8(password,1024)) return {StorageResult::invalid,{}};
    SavedLogin login(*username,password);
    wipe(*username);
    return {StorageResult::ok,std::move(login)};
}

StorageResult write_credential(const std::wstring& target_,const SavedLogin& login)
{
    if (login.password.empty()) return StorageResult::invalid;
    const std::string_view password(reinterpret_cast<const char*>(login.password.data()),login.password.size());
    if (target_.empty() || target_.find(L'\0') != std::wstring::npos || !valid_utf8(login.username,128) || !valid_utf8(password,1024))
        return StorageResult::invalid;
    auto username = wide(login.username);
    if (!username) return StorageResult::invalid;
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target_.c_str());
    credential.UserName = username->data();
    credential.CredentialBlobSize = DWORD(login.password.size());
    credential.CredentialBlob = const_cast<LPBYTE>(login.password.data());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    const bool success = CredWriteW(&credential,0) != FALSE;
    SecureZeroMemory(username->data(),username->size()*sizeof(wchar_t));
    return success ? StorageResult::ok : StorageResult::unavailable;
}

StorageResult delete_credential(const std::wstring& target_)
{
    if (target_.empty() || target_.find(L'\0') != std::wstring::npos) return StorageResult::invalid;
    if (CredDeleteW(target_.c_str(),CRED_TYPE_GENERIC,0) || GetLastError() == ERROR_NOT_FOUND) return StorageResult::ok;
    return StorageResult::unavailable;
}

}
// The name an account is filed under: lower case, "first last", with "resident" for a missing last name.
std::string login_account_key(std::string_view name) {
    std::string key;bool space=false;
    for(unsigned char c:name) {
        if(c==' ' || c=='\t' || c=='.'){space=!key.empty();continue;}
        if(space){key+=' ';space=false;}
        key+=char(c>='A' && c<='Z'?c+('a'-'A'):c);
    }
    if(!key.empty() && key.find(' ')==std::string::npos)key+=" resident";
    return key;
}
namespace {
std::string account_key(std::string_view name) {return login_account_key(name);}
std::wstring account_target(const std::wstring& prefix,std::string_view name) {
    constexpr wchar_t hex[]=L"0123456789abcdef";std::wstring result=prefix+L"/account/";
    for(unsigned char c:account_key(name)){result+=hex[c>>4];result+=hex[c&15];}return result;
}
}
StoredAccounts CredentialStore::accounts() {
    auto saved=load();return {saved.result==StorageResult::missing?StorageResult::ok:saved.result,saved.login?std::vector{saved.login->username}:std::vector<std::string>{}};
}
StoredLogin CredentialStore::load(std::string_view username) {
    auto saved=load();if(saved.login && account_key(saved.login->username)!=account_key(username))return {StorageResult::missing,{}};return saved;
}
StorageResult CredentialStore::remove(std::string_view username) {
    auto saved=load();if(saved.result==StorageResult::missing)return StorageResult::ok;
    if(saved.result!=StorageResult::ok)return saved.result;
    return saved.login && account_key(saved.login->username)==account_key(username)?remove():StorageResult::ok;
}
StoredAccounts WindowsCredentialStore::accounts() {
    StoredAccounts result;DWORD count=0;PCREDENTIALW* values=nullptr;
    if(target_.empty() || target_.find(L'\0')!=std::wstring::npos)return {StorageResult::invalid,{}};
    const auto filter=target_+L"/account/*";
    if(CredEnumerateW(filter.c_str(),0,&count,&values)) {
        for(DWORD i=0;i<count;++i) {
            auto* value=values[i];
            if(value->Type==CRED_TYPE_GENERIC && value->UserName) {
                const auto length=wcsnlen_s(value->UserName,CRED_MAX_USERNAME_LENGTH+1);
                if(length && length<=CRED_MAX_USERNAME_LENGTH)if(auto name=utf8({value->UserName,length}))result.usernames.push_back(std::move(*name));
            }
            if(value->CredentialBlob && value->CredentialBlobSize<=CRED_MAX_CREDENTIAL_BLOB_SIZE)SecureZeroMemory(value->CredentialBlob,value->CredentialBlobSize);
        }
        CredFree(values);
    } else if(GetLastError()!=ERROR_NOT_FOUND)return {StorageResult::unavailable,{}};
    auto legacy=read_credential(target_);
    if(legacy.login)result.usernames.push_back(legacy.login->username);
    else if(legacy.result!=StorageResult::missing)return {legacy.result,{}};
    std::sort(result.usernames.begin(),result.usernames.end(),[](const auto& a,const auto& b){return account_key(a)<account_key(b);});
    result.usernames.erase(std::unique(result.usernames.begin(),result.usernames.end(),[](const auto& a,const auto& b){return account_key(a)==account_key(b);}),result.usernames.end());
    return result;
}
StoredLogin WindowsCredentialStore::load() {
    auto result=read_credential(target_);if(result.result!=StorageResult::missing)return result;
    const auto names=accounts();if(names.result!=StorageResult::ok)return {names.result,{}};
    return names.usernames.empty()?StoredLogin{StorageResult::missing,{}}:load(names.usernames.front());
}
StoredLogin WindowsCredentialStore::load(std::string_view name) {
    if(!valid_utf8(name,128))return {StorageResult::invalid,{}};
    auto saved=read_credential(account_target(target_,name));
    if(saved.result!=StorageResult::missing)return saved;
    saved=read_credential(target_);
    if(saved.login && account_key(saved.login->username)!=account_key(name))return {StorageResult::missing,{}};
    return saved;
}
StorageResult WindowsCredentialStore::save(const SavedLogin& login) {
    if(target_.empty() || target_.find(L'\0')!=std::wstring::npos || !valid_utf8(login.username,128))return StorageResult::invalid;
    // Keep the old single-account entry when the first additional account is saved.
    auto previous=read_credential(target_);
    if(previous.login) {
        auto result=write_credential(account_target(target_,previous.login->username),*previous.login);
        if(result!=StorageResult::ok)return result;
    } else if(previous.result!=StorageResult::missing)return previous.result;
    auto result=write_credential(account_target(target_,login.username),login);
    return result==StorageResult::ok?write_credential(target_,login):result;
}
StorageResult WindowsCredentialStore::remove(std::string_view name) {
    if(!valid_utf8(name,128))return StorageResult::invalid;
    auto result=delete_credential(account_target(target_,name));if(result!=StorageResult::ok)return result;
    auto latest=read_credential(target_);
    if(latest.login && account_key(latest.login->username)==account_key(name))return delete_credential(target_);
    return latest.result==StorageResult::missing || latest.result==StorageResult::ok?StorageResult::ok:latest.result;
}
StorageResult WindowsCredentialStore::remove() {
    auto names=accounts();if(names.result!=StorageResult::ok)return names.result;
    for(const auto& name:names.usernames){auto result=remove(name);if(result!=StorageResult::ok)return result;}
    return delete_credential(target_);
}

std::optional<SavedLogin> LoginMemory::load()
{
    if (!store_) return std::nullopt;
    auto result = store_->load();
    if (result.result == StorageResult::missing) { enabled_ = false; error_ = LoginStorageError::none; return std::nullopt; }
    if (result.result != StorageResult::ok || !result.login) { enabled_ = false; error_ = LoginStorageError::load; return std::nullopt; }
    selected_username_=result.login->username; enabled_ = true; error_ = LoginStorageError::none; autofilled_ = true; autofilled_username_ = result.login->username;
    return std::move(result.login);
}

std::optional<SavedLogin> LoginMemory::select(std::string_view username) {
    pending_.reset();autofilled_=false;autofilled_username_.clear();selected_username_=username;enabled_=false;
    if(!store_)return {};
    auto result=store_->load(username);
    error_=result.result==StorageResult::ok || result.result==StorageResult::missing?LoginStorageError::none:LoginStorageError::load;
    if(result.login){enabled_=true;autofilled_=true;autofilled_username_=result.login->username;}
    return std::move(result.login);
}
void LoginMemory::fresh(bool remember) {
    pending_.reset();autofilled_=false;autofilled_username_.clear();selected_username_.clear();
    enabled_=remember && store_;error_=LoginStorageError::none;
}
std::vector<std::string> LoginMemory::accounts() {
    if(!store_)return {};
    auto result=store_->accounts();if(result.result!=StorageResult::ok)error_=LoginStorageError::load;
    return std::move(result.usernames);
}

void LoginMemory::set_enabled(bool enabled)
{
    enabled_ = enabled;
    if (!enabled) {
        pending_.reset(); saved_attempt_ = false;
        error_ = store_ && (selected_username_.empty()?StorageResult::ok:store_->remove(selected_username_)) == StorageResult::ok ? LoginStorageError::none : LoginStorageError::remove;
    } else if (!store_) error_ = LoginStorageError::save;
}
bool LoginMemory::username_changed(std::string_view username)
{
    selected_username_=username;
    if (!autofilled_ || username == autofilled_username_) return false;
    autofilled_ = false; autofilled_username_.clear(); return true;
}
void LoginMemory::password_changed() { autofilled_ = false; autofilled_username_.clear(); }
void LoginMemory::begin(std::string_view username, std::string_view password)
{
    pending_.reset(); was_online_ = false; saved_attempt_ = false; attempt_username_ = username; selected_username_=username;
    if (enabled_ && store_) pending_.emplace(username,password);
}
void LoginMemory::online()
{
    if (was_online_) return;
    was_online_ = true;
    if (pending_) {
        saved_attempt_ = enabled_ && store_ && store_->save(*pending_) == StorageResult::ok;
        error_ = saved_attempt_ ? LoginStorageError::none : LoginStorageError::save;
        pending_.reset();
    }
}
void LoginMemory::failed()
{
    pending_.reset(); was_online_ = false; saved_attempt_ = false;
}
std::string load_mfa_token(std::string_view username)
{
    if (!valid_utf8(username,128)) return {};
    const auto saved = read_credential(account_target(L"Prism.SecondLife.MFA.v1",username));
    return saved.login ? std::string(saved.login->password.begin(),saved.login->password.end()) : std::string();
}
void save_mfa_token(std::string_view username,std::string_view token)
{
    if (!token.empty() && valid_utf8(username,128)) write_credential(account_target(L"Prism.SecondLife.MFA.v1",username),SavedLogin(username,token));
}
std::optional<SavedLogin> LoginMemory::offline(std::string_view current_username)
{
    pending_.reset();
    const bool restore = was_online_ && saved_attempt_ && enabled_ && store_ && current_username == attempt_username_;
    was_online_ = false; saved_attempt_ = false;
    if (!restore) return std::nullopt;
    auto result = store_->load(attempt_username_);
    if (result.result != StorageResult::ok || !result.login || result.login->username != attempt_username_) {
        error_ = LoginStorageError::load; return std::nullopt;
    }
    error_ = LoginStorageError::none; autofilled_ = true; autofilled_username_ = result.login->username;
    return std::move(result.login);
}

}
