#pragma once

#include <chrono>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>
#include "baked_texture.h"

namespace prism::session {
// The viewer's HTTP User-Agent: "Prism/" and its version.
std::wstring user_agent();

class HttpsUrl {
public:
    HttpsUrl(HttpsUrl&&) noexcept = default;
    HttpsUrl& operator=(HttpsUrl&&) noexcept;
    HttpsUrl(const HttpsUrl&) = delete;
    HttpsUrl& operator=(const HttpsUrl&) = delete;
    ~HttpsUrl();
    const std::wstring& host() const { return host_; }
    const std::wstring& path() const { return path_; }
    std::uint16_t port() const { return port_; }
private:
    HttpsUrl() = default;
    std::wstring host_, path_;
    std::uint16_t port_ = 443;
    friend std::optional<HttpsUrl> parse_https_url(std::wstring_view);
};

std::optional<HttpsUrl> parse_https_url(std::wstring_view url);
std::optional<HttpsUrl> parse_https_url_utf8(std::string_view url);
bool same_authority(const HttpsUrl& first, const HttpsUrl& second);

// Only asset GET APIs accept this endpoint. Other capabilities remain HTTPS-only.
class MeshEndpoint {
public:
    MeshEndpoint(MeshEndpoint&&) noexcept = default;
    MeshEndpoint& operator=(MeshEndpoint&&) noexcept;
    MeshEndpoint(const MeshEndpoint&) = delete;
    MeshEndpoint& operator=(const MeshEndpoint&) = delete;
    ~MeshEndpoint();
    const std::wstring& host() const { return host_; }
    const std::wstring& path() const { return path_; }
    std::uint16_t port() const { return port_; }
    bool secure() const { return secure_; }
private:
    MeshEndpoint() = default;
    std::wstring host_, path_;
    std::uint16_t port_ = 0;
    bool secure_ = false;
    friend std::optional<MeshEndpoint> parse_mesh_capability_utf8(std::string_view);
    friend std::optional<MeshEndpoint> mesh_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> texture_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> material_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> animation_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> settings_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> sound_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> gesture_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> landmark_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&);
    friend std::optional<MeshEndpoint> wearable_url(const MeshEndpoint&, const std::array<std::uint8_t,16>&, bool);
    friend std::optional<MeshEndpoint> baked_texture_url(const MeshEndpoint&, const BakedTextureSource&);
};
std::optional<MeshEndpoint> parse_mesh_capability_utf8(std::string_view url);
std::optional<MeshEndpoint> mesh_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
std::optional<MeshEndpoint> texture_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
std::optional<MeshEndpoint> material_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
std::optional<MeshEndpoint> animation_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
// ViewerAsset's settings_id= form, for sky, water and day-cycle assets.
std::optional<MeshEndpoint> settings_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
std::optional<MeshEndpoint> baked_texture_url(const MeshEndpoint&, const BakedTextureSource&);
// ViewerAsset's sound_id= form.
std::optional<MeshEndpoint> sound_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
// ViewerAsset's gesture_id= form.
std::optional<MeshEndpoint> gesture_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
// ViewerAsset's landmark_id= form.
std::optional<MeshEndpoint> landmark_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id);
// ViewerAsset's bodypart_id= (shape, skin, hair, eyes) or clothing_id= form.
std::optional<MeshEndpoint> wearable_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id, bool bodypart);

enum class HttpError { none, invalid_url, cancelled, timeout, network, tls, redirect, status, too_large, not_ready, capability_unavailable };
enum class HttpContent { xmlrpc, llsd, binary, inventory };

struct HttpResult {
    HttpError error = HttpError::network;
    unsigned status = 0;
    std::uint32_t native_error = 0;
    unsigned range_error = 0;
    std::uint64_t total_bytes = 0;
    bool from_cache = false;
    std::vector<std::uint8_t> body;
    HttpResult() = default;
    HttpResult(HttpResult&&) noexcept = default;
    HttpResult& operator=(HttpResult&&) noexcept;
    HttpResult(const HttpResult&) = delete;
    HttpResult& operator=(const HttpResult&) = delete;
    ~HttpResult();
};

HttpResult https_post(const HttpsUrl& url, std::span<const std::uint8_t> body, HttpContent type,
                      std::stop_token stop, std::chrono::milliseconds timeout);
HttpResult https_put(const HttpsUrl&,std::span<const std::uint8_t>,HttpContent,std::stop_token,std::chrono::milliseconds);
HttpResult https_patch(const HttpsUrl&,std::span<const std::uint8_t>,HttpContent,std::stop_token,std::chrono::milliseconds);
HttpResult notecard_get(const MeshEndpoint&,const std::array<std::uint8_t,16>&,std::stop_token);
HttpResult https_get(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout);
// As https_get, for LLSD replies up to 4 MB (a region environment holds a whole day cycle).
HttpResult https_get_large(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout);
// As https_get, for LLSD replies up to `limit` bytes (at most 16 MB).
HttpResult https_get_llsd(const HttpsUrl& url,std::size_t limit,std::stop_token stop,std::chrono::milliseconds timeout);
HttpResult https_get_inventory(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout);
// Every inventory request (AIS /category/ and /item/ paths, descendent fetches) from here on, one line each with its
// status and time, to `file` (emptied first); an empty path stops it.
void log_inventory_requests(const std::wstring& file);
HttpResult https_delete(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout);
HttpResult https_get_range(const HttpsUrl& url, std::uint64_t offset, std::size_t length,
                           std::stop_token stop, std::chrono::milliseconds timeout);
HttpResult mesh_get_range(const MeshEndpoint& url, std::uint64_t offset, std::size_t length,
                          std::stop_token stop, std::chrono::milliseconds timeout);
HttpResult texture_get_range(const MeshEndpoint& url, std::uint64_t offset, std::size_t length,
                             std::stop_token stop, std::chrono::milliseconds timeout);
HttpResult material_get(const MeshEndpoint& url, std::size_t limit,
                        std::stop_token stop, std::chrono::milliseconds timeout);
HttpResult animation_get(const MeshEndpoint& url, std::stop_token stop, std::chrono::milliseconds timeout);
bool content_range(std::wstring_view value, std::uint64_t offset, std::size_t length,
                   std::uint64_t& returned, std::uint64_t& total);

}
