#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "session_login.h"
#include "version.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <iphlpapi.h>

#include <algorithm>
#include <charconv>
#include <set>

namespace prism::session {
namespace {
void wipe(std::string& value) { if (!value.empty()) SecureZeroMemory(value.data(),value.size()); }
struct Algorithm {
    BCRYPT_ALG_HANDLE handle = nullptr;
    ~Algorithm() { if (handle) BCryptCloseAlgorithmProvider(handle,0); }
};
std::optional<std::string> md5(std::span<const std::uint8_t> data)
{
    Algorithm algorithm;
    if (BCryptOpenAlgorithmProvider(&algorithm.handle,BCRYPT_MD5_ALGORITHM,nullptr,0) < 0) return std::nullopt;
    std::array<unsigned char,16> digest{};
    if (BCryptHash(algorithm.handle,nullptr,0,const_cast<PUCHAR>(data.data()),
                   ULONG(data.size()),digest.data(),ULONG(digest.size())) < 0) return std::nullopt;
    constexpr char hex[] = "0123456789abcdef";
    std::string result;
    for (auto byte : digest) { result += hex[byte >> 4]; result += hex[byte & 15]; }
    SecureZeroMemory(digest.data(),digest.size());
    return result;
}
const Value* field(const Value::Object& object, std::string_view name)
{
    const auto it = object.find(name); return it == object.end() ? nullptr : &it->second;
}
const std::string* text(const Value::Object& object, std::string_view name)
{
    const auto* value = field(object,name); return value ? std::get_if<std::string>(&value->data) : nullptr;
}
std::optional<std::uint32_t> number(const Value::Object& object, std::string_view name)
{
    const auto* value = field(object,name);
    if (!value) return std::nullopt;
    if (const auto* integer = std::get_if<std::int64_t>(&value->data)) {
        if (*integer < 0 || std::uint64_t(*integer) > UINT32_MAX) return std::nullopt;
        return std::uint32_t(*integer);
    }
    if (const auto* string = std::get_if<std::string>(&value->data)) {
        std::uint32_t result = 0;
        const auto [end,error] = std::from_chars(string->data(),string->data()+string->size(),result);
        if (!string->empty() && error == std::errc{} && end == string->data()+string->size()) return result;
    }
    return std::nullopt;
}
}

LoginInput::~LoginInput() { wipe(first); wipe(last); wipe(password); wipe(token); wipe(mfa_hash); wipe(device_mac); wipe(device_volume); }
LoginReply::~LoginReply() { SecureZeroMemory(&identity,sizeof(identity)); wipe(simulator_ip); wipe(next_method); wipe(challenge); if (mfa_hash) wipe(*mfa_hash); }

bool load_device_identifiers(LoginInput& input)
{
    // A physical adapter that is up, else any physical adapter (one behind a VPN, or with its cable out), else none:
    // the official viewer then sends the hash of six zero bytes and logs in, and so does this.
    std::optional<std::string> mac;
    ULONG size = 0;
    constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    if (GetAdaptersAddresses(AF_UNSPEC,flags,nullptr,nullptr,&size) == ERROR_BUFFER_OVERFLOW && size <= 1024*1024) {
        std::vector<std::uint8_t> buffer(size);
        auto* adapters = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
        if (GetAdaptersAddresses(AF_UNSPEC,flags,nullptr,adapters,&size) == NO_ERROR)
            for (const bool up_only:{true,false})
                for (auto* adapter = adapters; adapter && !mac; adapter = adapter->Next) {
                    if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK || adapter->IfType == IF_TYPE_TUNNEL ||
                        (up_only && adapter->OperStatus != IfOperStatusUp) || adapter->PhysicalAddressLength != 6) continue;
                    mac = md5(std::span<const std::uint8_t>(adapter->PhysicalAddress,6));
                }
        SecureZeroMemory(buffer.data(),buffer.size());
    }
    if (!mac) {const std::uint8_t none[6]{};mac = md5(std::span<const std::uint8_t>(none,6));}
    wchar_t windows_path[MAX_PATH]{}, root[MAX_PATH]{};
    DWORD serial = 0; // likewise zero where the system volume gives no serial number
    if (!mac) return false;
    if (GetWindowsDirectoryW(windows_path,MAX_PATH) && GetVolumePathNameW(windows_path,root,MAX_PATH))
        GetVolumeInformationW(root,nullptr,0,&serial,nullptr,nullptr,nullptr,0);
    auto volume = md5(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(&serial),sizeof(serial)));
    SecureZeroMemory(&serial,sizeof(serial));
    if (!volume) return false;
    input.device_mac = std::move(*mac); input.device_volume = std::move(*volume);
    return true;
}

std::string login_password_hash(std::string_view password)
{
    const bool hashed = password.size() == 35 && password.starts_with("$1$") &&
        password.find_first_not_of("0123456789abcdef",3) == std::string_view::npos;
    if (hashed) return std::string(password);
    auto hash = md5(std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t*>(password.data()),password.size()));
    if (!hash) return {};
    std::string result = "$1$" + *hash;
    wipe(*hash);
    return result;
}

std::optional<std::string> make_login_request(const LoginInput& input, std::string_view method)
{
    if (input.first.empty() || input.first.size() > 64 || input.last.empty() || input.last.size() > 64 || input.token.size() > 128 ||
        input.password.empty() || input.password.size() > 1024 || input.mfa_hash.size() > 1024 ||
        input.device_mac.size() != 32 || input.device_volume.size() != 32)
        return std::nullopt;
    auto hash = login_password_hash(input.password);
    if (hash.empty()) return std::nullopt;
    Value::Object fields;
    auto string = [&](const char* key, std::string value) { fields.emplace(key,Value(Value::Data(std::move(value)))); };
    string("first",input.first); string("last",input.last); string("passwd",std::move(hash));
    string("token",input.token); string("mfa_hash",input.mfa_hash); string("start",input.start=="home" || input.start.starts_with("uri:") ? input.start : std::string("last"));
    string("mac",input.device_mac); string("id0",input.device_volume);
    string("channel","Prism"); string("version",prism::version_text()); string("platform","Win");
    fields.emplace("address_size",Value(Value::Data(std::int64_t(64))));
    fields.emplace("agree_to_tos",Value(Value::Data(input.agree_to_tos)));
    fields.emplace("read_critical",Value(Value::Data(input.read_critical)));
    Value::Array options;
    for (const auto* name : {"inventory-root","inventory-skeleton","inventory-lib-root","inventory-lib-owner","inventory-skel-lib","buddy-list","gestures","account_level_benefits"})
        options.emplace_back(Value::Data(std::string(name)));
    fields.emplace("options",Value(Value::Data(std::move(options))));
    return make_xmlrpc_call(method,fields);
}

LoginReply read_login_reply(const XmlResponse& response)
{
    LoginReply reply;
    if (response.fault) return reply;
    const auto* object = std::get_if<Value::Object>(&response.value.data);
    if (!object) return reply;
    const auto* login = text(*object,"login");
    if (!login) return reply;
    if (const auto* hash = text(*object,"mfa_hash")) {
        if (hash->size() > 1024) return reply;
        reply.mfa_hash = *hash;
    }
    if (*login == "indeterminate") {
        const auto* next = text(*object,"next_url"); const auto* method = text(*object,"next_method");
        if (!next || !method || method->empty() || method->size() > 128) return reply;
        reply.url = parse_https_url_utf8(*next);
        if (!reply.url) return reply;
        reply.next_method = *method; reply.disposition = LoginDisposition::redirect; return reply;
    }
    if (*login == "false") {
        const auto* reason = text(*object,"reason");
        if (reason && *reason == "mfa_challenge") reply.disposition = LoginDisposition::mfa;
        else if (reason && *reason == "tos") reply.disposition = LoginDisposition::tos;
        else if (reason && *reason == "critical") reply.disposition = LoginDisposition::critical;
        else reply.disposition = LoginDisposition::rejected;
        // The official viewer shows the terms' web page whatever the message says; this shows the message, cut to 64 KB,
        // and where there is none, where the terms are.
        if (reply.disposition == LoginDisposition::tos || reply.disposition == LoginDisposition::critical) {
            const auto* message = text(*object,"message");
            if (message) reply.challenge = message->substr(0,65536);
            if (message && message->size() > 65536) { // not through a character
                while (!reply.challenge.empty() && (reply.challenge.back() & 0xC0) == 0x80) reply.challenge.pop_back();
                if (!reply.challenge.empty() && (reply.challenge.back() & 0x80)) reply.challenge.pop_back();
            }
            if (reply.challenge.find_first_not_of(" \t\r\n") == std::string::npos)
                reply.challenge = reply.disposition == LoginDisposition::tos ?
                    "Second Life's Terms of Service have changed.\n\nhttps://lindenlab.com/tos\nhttps://lindenlab.com/privacy" :
                    "Second Life has an important message for this account. Log in with the official viewer to read it.";
        }
        // Why the grid refused (a wrong password, already logged in, an account on hold, an update required): its own
        // words, shown to the person as the official viewer does.
        if (reply.disposition == LoginDisposition::rejected)
            if (const auto* message = text(*object,"message"); message && message->size() <= 4096) reply.challenge = *message;
        return reply;
    }
    if (*login != "true") return reply;
    const auto* agent = text(*object,"agent_id"); const auto* session = text(*object,"session_id");
    const auto* ip = text(*object,"sim_ip"); const auto* seed = text(*object,"seed_capability");
    auto circuit = number(*object,"circuit_code"); auto port = number(*object,"sim_port");
    if (!agent || !session || !ip || !seed || !circuit || !*circuit || !port || !*port || *port > 65535) return reply;
    const auto agent_id = parse_uuid(*agent); const auto session_id = parse_uuid(*session);
    in_addr address{};
    if (!agent_id || !session_id || InetPtonA(AF_INET,ip->c_str(),&address) != 1 || address.S_un.S_addr == 0) return reply;
    reply.url = parse_https_url_utf8(*seed);
    if (!reply.url) return reply;
    if (object->contains("agent_appearance_service")) {
        reply.appearance_service_flags=1;
        if (const auto* service=text(*object,"agent_appearance_service"); service && !service->empty())
            reply.appearance_service=parse_mesh_capability_utf8(*service);
        reply.appearance_service_flags|=reply.appearance_service ? 2u : 4u;
        if (reply.appearance_service && !reply.appearance_service->secure()) reply.appearance_service_flags|=8u;
    }
    if (const auto* root=field(*object,"inventory-root")) {
        const auto* array=std::get_if<Value::Array>(&root->data);
        const auto* item=array && array->size()==1?std::get_if<Value::Object>(&array->front().data):nullptr;
        const auto* id=item?text(*item,"folder_id"):nullptr;
        if (id) reply.inventory_root=parse_uuid(*id);
    }
    reply.identity = {*agent_id,*session_id,*circuit};
    if (const auto* benefits=field(*object,"account_level_benefits")) if (const auto* map=std::get_if<Value::Object>(&benefits->data)) {
        reply.group_limit=number(*map,"group_membership_limit");
        reply.texture_cost=number(*map,"texture_upload_cost");
        if (const auto* large=field(*map,"large_texture_upload_cost")) if (const auto* list=std::get_if<Value::Array>(&large->data)) for (const auto& entry:*list)
            if (const auto* cost=std::get_if<std::int64_t>(&entry.data);cost && *cost>=0 && *cost<=1000000 && (!reply.large_texture_cost || *cost<*reply.large_texture_cost))
                reply.large_texture_cost=std::uint32_t(*cost);
        // As the reference viewer (LLAgentBenefits::init): no price of its own is the ordinary one.
        if (!reply.large_texture_cost) reply.large_texture_cost=reply.texture_cost;
    }
    if (!reply.group_limit) reply.group_limit=number(*object,"max-agent-groups");
    if (const auto* secure=text(*object,"secure_session_id")) if (auto id=parse_uuid(*secure)) reply.secure_session=*id;
    if (const auto* buddies=field(*object,"buddy-list")) if (const auto* array=std::get_if<Value::Array>(&buddies->data); array && array->size()<=100000) {
        reply.friends_available=true;
        std::set<Uuid> seen;
        for (const auto& entry : *array) if (const auto* buddy=std::get_if<Value::Object>(&entry.data)) {
            const auto* raw=text(*buddy,"buddy_id"); const auto id=raw?parse_uuid(*raw):std::nullopt;
            if (id && *id!=Uuid{} && *id!=*agent_id && seen.insert(*id).second)
                reply.friends.push_back({*id,number(*buddy,"buddy_rights_has").value_or(0),number(*buddy,"buddy_rights_given").value_or(0),false});
        }
    }
    if (const auto* gestures=field(*object,"gestures")) if (const auto* array=std::get_if<Value::Array>(&gestures->data); array && array->size()<=4096) {
        for (const auto& entry : *array) if (const auto* gesture=std::get_if<Value::Object>(&entry.data)) {
            const auto* item=text(*gesture,"item_id"); const auto* asset=text(*gesture,"asset_id");
            const auto item_id=item?parse_uuid(*item):std::nullopt, asset_id=asset?parse_uuid(*asset):std::nullopt;
            if (item_id && asset_id && *item_id!=Uuid{} && *asset_id!=Uuid{}) reply.gestures.emplace_back(*item_id,*asset_id);
        }
    }
    reply.inventory=inventory_bootstrap(*object,*agent_id);
    reply.simulator_ip = *ip; reply.simulator_port = std::uint16_t(*port); reply.disposition = LoginDisposition::accepted;
    return reply;
}

}
