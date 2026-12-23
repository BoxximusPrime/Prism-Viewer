#pragma once

#include <cstdint>

// The region restart warning's sound, a grid asset (the reference viewer's UISndRestart), kept loaded from login so the
// warning is heard at once.
inline constexpr const char* region_restart_sound="b92a0f64-7709-8811-40c5-16afd624a45f";

enum class UiSound { click, window_open, window_close, dm_new, dm_reply, dm_send, typing, flying, count }; // flying: Audio::update_flying

// The volume sliders in Settings > Audio, each 0..1. Master scales everything (the listener's gain); music and
// voice are applied by their own players. Interface sounds have their own; world effects are SFX; avatar gestures and
// sounds from worn attachments are Gestures.
enum class AudioChannel : std::uint8_t { sfx, gesture };
struct AudioVolumes {
    float master=1, sfx=1, gesture=1, music=.5f, voice=1, ui=1; // ui: the interface's own sounds; avatars typing are sfx
    bool operator==(const AudioVolumes&) const = default;
};
