#pragma once
#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

namespace prism::lighting {
// Fixed times of day, chosen from the World menu. Each shows a keyframe of Second Life's
// standard default day (sky_lighting.h's default_day_position); without that day, only
// where the sun and moon are changes.
enum class Preset : std::uint8_t { sunrise, midday, sunset, midnight };
inline constexpr std::array<Preset,4> presets{Preset::sunrise,Preset::midday,Preset::sunset,Preset::midnight};
// Stable names for preferences, the command line and capture metadata.
inline constexpr std::string_view preset_name(Preset preset) {
    constexpr std::array<std::string_view,4> names{"sunrise","midday","sunset","midnight"};
    return std::size_t(preset)<names.size() ? names[std::size_t(preset)] : "midday";
}
inline constexpr std::optional<Preset> preset_from_name(std::string_view name) {
    for(const auto preset:presets)if(preset_name(preset)==name)return preset;
    return std::nullopt;
}
}
