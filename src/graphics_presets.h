#pragma once
// Settings > Graphics > Preset: named sets of the Graphics settings that trade picture for frame rate, by the
// preference keys agent_settings() knows them by. A preset holds only what costs frame time and changes the picture;
// the look (colours, strengths), the display (HDR, VSync, frame limits) and the GPU's own features (DLSS, resolution
// scaling, frame generation, variable-rate shading) stay as the person set them.
#include "graphics_settings.h"
#include <nlohmann/json.hpp>
#include <string>
#include <utility>
#include <vector>

namespace prism {
struct GraphicsPreset {std::string name,label;std::vector<std::pair<std::string,nlohmann::json>> values;};
const std::vector<GraphicsPreset>& graphics_presets(); // best first
const GraphicsPreset* graphics_preset(std::string_view name);
void apply_graphics_preset(GraphicsSettings&,const GraphicsPreset&);
// The preset every one of whose values the settings hold, or none: a person's own mix shows as Custom.
const GraphicsPreset* matching_graphics_preset(const GraphicsSettings&);
}
