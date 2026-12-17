#pragma once
#include "session_messages.h"
#include <chrono>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace prism::strings {
std::string format_integer_with_commas(std::int64_t value);
// How long ago an account was made, from the date a profile gives ("2007-08-18", or "8/18/2007" from older replies): "20 years, 5 months",
// "3 months" or "5 days" ("Today" for none). Empty when the date cannot be read or is in the future.
std::string account_age(std::string_view born,std::chrono::sys_days today);
// Plain user text in; escaped RmlUi anchors out (SLURLs, http(s) URLs and [url label] links). Location labels use decoded region names; hrefs retain full destinations.
// A secondlife:///app/... link (Viewer URI Name Space) that Prism can act on.
struct AppLink {
    enum class Kind { agent, group, location, object, window };
    Kind kind=Kind::agent;
    session::Uuid id{};
    std::string action;    // inventory window links carry the item in id; agent: about, inspect, im, requestfriend, pay, ... (map/share/voice for the *avatar namespaces); group: about, inspect; window: inventory, outfits, settings, people
    std::string name;      // object: decoded object name
    std::string location;  // location/object: secondlife://Region/x/y/z, accepted by session::parse_slurl
};
std::optional<AppLink> parse_app_link(std::string_view url);
// Avatar names for link labels. display is empty when it is only the default derived from the username.
struct LinkName { std::string display, username; };
using LinkNameLookup=std::function<std::optional<LinkName>(const session::Uuid&)>;
// With a lookup, avatar links are labelled with names; *pending is set when a name is still loading.
// landmarks gives the name of an inventory item that is a landmark; a secondlife:///app/inventory/<item>/select link to one is labelled with it.
using LandmarkNameLookup=std::function<std::optional<std::string>(const session::Uuid&)>;
std::string linkify_slurls(std::string_view text,const LinkNameLookup& names={},bool* pending=nullptr,const LandmarkNameLookup& landmarks={});
std::optional<session::Uuid> slurl_avatar(std::string_view url);
// http(s) URL safe to hand to the system browser: no whitespace, quotes or control characters, and a non-empty host.
bool web_url(std::string_view url);
}
