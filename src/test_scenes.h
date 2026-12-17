#pragma once
// Test scenes (doc/test-scenes.md): offline worlds of flat-coloured prims and terrain that show one rendering feature
// at a time, written by tools/test_scenes.py into data/scenes/ as a replay (<name>.events) and its views (<name>.json).
// The viewer opens one with --test-scene <name>, from the login screen's Test scenes strip and the Dev menu's Test
// scenes window (with Show Dev menu on), and agents through the Prism MCP server's scene tools.
#include "asset_streamer.h"
#include "session.h"
#include <nlohmann/json.hpp>
#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace prism::test_scenes {
// A place to look from, with its own lens (vertical field of view, degrees) and graphics settings by agent key.
struct View {std::string name,label;std::array<float,3> position{},look_at{};std::optional<float> fov;nlohmann::json settings=nlohmann::json::object();};
struct Scene {
    std::string name,title;
    int order=1000; // where tools/test_scenes.py lists it
    std::filesystem::path events;
    // The scene's own sky when the person has chosen no time of day: Second Life's default day at this position, with
    // the sun turned to `sun` (compass heading and elevation, degrees) where given.
    std::optional<float> day_position;
    std::optional<std::array<float,2>> sun;
    nlohmann::json settings=nlohmann::json::object(); // graphics settings by agent key, as a view's
    std::vector<View> views;
    const View* view(std::string_view name) const;
};
std::filesystem::path folder();
// Every scene in folder(), by name; none in a viewer without them.
std::vector<Scene> list();
std::optional<Scene> find(std::string_view name);
// The scene's replay as one session generation, the first view moved to `view` when one is named.
std::optional<std::vector<session::Event>> load(const Scene&,std::uint64_t generation,const View* view=nullptr);
// Textures a scene names by colour: a replay pseudonym 0xC0RRGGBB is an opaque image of that sRGB colour.
std::optional<std::array<std::uint8_t,3>> colour(const session::Uuid&);
streaming::Sources sources();
// Starts prism.exe again with these arguments, beside this process; false when it could not.
bool relaunch(const std::vector<std::wstring>& arguments);
}
