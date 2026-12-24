#pragma once

#include "session_http.h"
#include "session_messages.h"
#include "session_xml.h"
#include "inventory.h"

namespace prism::session {

struct LoginInput {
    std::string first, last, password, token, mfa_hash, device_mac, device_volume;
    std::string start = "last"; // where to appear: "last" location or "home"
    bool agree_to_tos = false, read_critical = false;
    LoginInput() = default;
    LoginInput(LoginInput&&) noexcept = default;
    LoginInput& operator=(LoginInput&&) noexcept = delete;
    LoginInput(const LoginInput&) = delete;
    LoginInput& operator=(const LoginInput&) = delete;
    ~LoginInput();
};

enum class LoginDisposition { invalid, rejected, mfa, tos, critical, redirect, accepted };
struct LoginReply {
    LoginDisposition disposition = LoginDisposition::invalid;
    CircuitIdentity identity;
    // secure_session_id: with an upload's transaction it makes the uploaded asset's id (AssetUpload).
    Uuid secure_session{};
    std::string simulator_ip, next_method, challenge;
    std::optional<std::string> mfa_hash;
    std::uint16_t simulator_port = 0;
    std::optional<HttpsUrl> url;
    std::optional<MeshEndpoint> appearance_service;
    unsigned appearance_service_flags = 0; // supplied, accepted asset endpoint, invalid, HTTP
    std::optional<Uuid> inventory_root;
    InventoryBootstrap inventory;
    struct Friend { Uuid id{}; std::uint32_t rights_has=0, rights_given=0; bool online=false; };
    std::vector<Friend> friends;
    bool friends_available=false;
    // Active gestures: (inventory item, gesture asset).
    std::vector<std::pair<Uuid,Uuid>> gestures;
    // account_level_benefits' group_membership_limit, or the older max-agent-groups.
    std::optional<std::uint32_t> group_limit;
    // account_level_benefits' texture_upload_cost, and the least of large_texture_upload_cost.
    std::optional<std::uint32_t> texture_cost,large_texture_cost;
    LoginReply() = default;
    LoginReply(LoginReply&&) noexcept = default;
    LoginReply& operator=(LoginReply&&) noexcept = delete;
    LoginReply(const LoginReply&) = delete;
    LoginReply& operator=(const LoginReply&) = delete;
    ~LoginReply();
};

std::optional<std::string> make_login_request(const LoginInput& input, std::string_view method);
// The password as the grid takes it, "$1$" and its MD5 in hex: what is sent, and what is saved for a remembered login
// in place of the password itself. One already in that form is returned as it is (passwords are at most 16 characters).
std::string login_password_hash(std::string_view password);
LoginReply read_login_reply(const XmlResponse& response);
bool load_device_identifiers(LoginInput& input);

}
