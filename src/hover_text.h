#pragma once

#include "world.h"
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace prism::world {

// Floating text a script set on a prim (llSetText), as the world worker last saw it.
struct HoverText {
    ObjectId object=0;
    std::uint64_t lifetime=0;
    std::string text;
    std::array<std::uint8_t,4> color{};
    // The prim's size: the text sits above it, and toward the camera by its radius.
    Vec3 scale{};
    // Worn by an avatar (HUDs included): placed from the attachment as drawn, not the world pose.
    bool attached=false;
    session::Uuid prim{}; // the prim's own id, which RLV names it by
    bool operator==(const HoverText&) const = default;
};
struct HoverTexts {
    std::uint64_t epoch=0,revision=0;
    std::vector<HoverText> items;
};
// One text where it is drawn this frame. `position` is the point the text stands on: scene
// coordinates for world and worn prims, HUD coordinates (X depth, Y up, Z right) for HUD prims.
struct HoverTextPlacement {
    const HoverText* text=nullptr;
    Vec3 position{};
    float radius=0;
    bool hud=false;
};

// The lines drawn for a text, in order. CR and LF both break a line and empty lines are dropped,
// as the reference viewer does; invalid UTF-8 becomes U+FFFD, tabs become spaces, and other
// control characters are removed.
std::vector<std::string> hover_text_lines(std::string_view text);

}
