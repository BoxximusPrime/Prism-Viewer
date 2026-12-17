#pragma once
// Thumbnails for web links in direct messages, fetched and decoded off the frame (shown by ui_link_previews.cpp).
//
// What a link can do to the person it is sent to, and what stops it:
// - Tell the sender their IP address, and that they read it (loading a link tells its site who asked), or put a
//   picture in front of them they did not choose to see (no site, the trusted ones included, checks every upload):
//   one's own and friends' links preview; a stranger's only as Settings > General > Link previews > From non-friends
//   says: none (the default), trusted sites (Source::trusted: their logs are not the sender's to read), or all.
//   ui_link_previews.cpp decides; nothing here fetches without being asked.
// - Reach this computer or the local network (a router's page, a local service): every connection, redirects
//   included, must go over HTTPS to port 443 at a public address, checked on the address it actually uses.
// - Attack an image decoder: only JPEG, PNG, GIF and WebP are decoded, by Windows' own codecs, after their signature
//   is checked; sizes are capped before decoding and the picture is shrunk to thumbnail size at once.
// - Use up memory or the network: bodies are capped (a page's first 512 KB, an image's 8 MB), transfers time out,
//   two run at a time, and finished previews are kept only up to a limit.
// - Put markup in the HUD: nothing from a page is shown but its picture.
// No cookies, credentials, referrer or language are sent.
#include "texture_decode.h"
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace prism::link_preview {
enum class Kind : std::uint8_t { image, video };
struct Source {
    std::string fetch;    // the thumbnail YouTube, Imgur or GIPHY makes for the link, or the link itself
    // One of those thumbnails, or a direct link on a large image host: a site the sender cannot see the logs of.
    // Fetched without following redirects (so it cannot be sent on elsewhere), and only an image is accepted.
    bool trusted=false;
    Kind kind=Kind::image;
};
// What to fetch for a link's preview, or none when it is not a web address that can have one.
std::optional<Source> source(std::string_view link);
// A page's picture: og:image, else twitter:image, else <link rel="image_src">, made absolute against the page's
// address and moved to HTTPS. Empty when there is none or it is not a usable address.
std::string page_image(std::string_view html,std::string_view page_url);

class Previews {
public:
    enum class State : std::uint8_t { loading, ready, none };
    struct Preview { State state=State::loading; std::shared_ptr<const texture::Image> image; Kind kind=Kind::image; std::uint64_t used=0; };
    Previews();
    ~Previews();
    Previews(const Previews&)=delete;
    Previews& operator=(const Previews&)=delete;
    // The link's preview as it is now; asks for it when it is not here. The most recently asked are fetched first.
    Preview get(const std::string& link,const Source&);
    // Finished previews beyond `limit`, the least recently asked first, are forgotten; their links come back for the
    // caller to release what it made of them.
    std::vector<std::string> frame(std::size_t limit=96);
private:
    void run(std::stop_token);
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::map<std::string,Preview> previews_;
    std::deque<std::pair<std::string,Source>> queue_;
    std::uint64_t frame_=0;
    std::vector<std::jthread> workers_;
};
}
