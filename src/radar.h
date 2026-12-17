#pragma once
// Nearby-avatar radar logic with no interface or session dependencies: VIP and search matching, and the
// category an avatar is listed under. The Radar windows (ui_radar.cpp) feed it names and distances.
#include <string>
#include <string_view>
#include <vector>

namespace prism::radar {

constexpr double near_meters=20.0;

// Lower case, keeping letters, digits and UTF-8 bytes; everything else is dropped.
std::string normalize(std::string_view value);
// A VIP term appears in any of the avatar's name forms, allowing a small number of typing errors in longer terms.
bool matches_vip(std::string_view display,std::string_view username,const std::vector<std::string>& terms);
// Substring or near match of the typed query against the avatar's name forms.
bool matches_search(std::string_view display,std::string_view username,std::string_view query);
// Adds a term unless an equivalent one exists (compared with normalize). False when nothing was added.
bool add_term(std::vector<std::string>& terms,std::string term);

enum class Category {vip,friends,nearby,distant};
Category categorize(bool vip,bool friend_,double meters);

}
