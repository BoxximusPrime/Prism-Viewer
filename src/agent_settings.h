#pragma once
// The Graphics settings agent control lists and sets (doc/mcp-server.md), by the preference key the Settings window
// saves each under. Made from the same control tables the Settings window uses, so a new slider is listed here too.
#include "graphics_settings.h"
#include <nlohmann/json.hpp>
#include <functional>
#include <string>
#include <vector>

namespace prism {
struct AgentSetting {
    std::string key, kind; // kind: "number", "bool" or "choice"
    nlohmann::json minimum, maximum, choices; // a number's range, or a choice's values
    bool saved=true; // kept in the preferences; time of day and the day's position are not
    bool nullable=false; // null is a value: follow the region
    std::function<nlohmann::json(const GraphicsSettings&)> get;
    // Throws std::invalid_argument for a value of the wrong type or outside the range or choices.
    std::function<void(GraphicsSettings&,const nlohmann::json&)> set;
};
const std::vector<AgentSetting>& agent_settings();
const AgentSetting* agent_setting(std::string_view key);
}
