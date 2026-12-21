#pragma once

namespace prism {
// Asks everyone once, at the login screen, whether to reset their graphics settings to the current defaults.
// To ask again after changing defaults: raise graphics_notice by one and write the new message. Left alone, it stays
// quiet in every later version; somebody who skipped versions is asked once, with the newest message. 0 never asks.
// Dev > Graphics notice shows it at any time.
inline constexpr int graphics_notice=1;
inline constexpr const char* graphics_notice_message="I've updated some of the graphics settings, mostly hair.";
// The last notice shown. Not under "graphics.", which a reset clears.
inline constexpr const char* graphics_notice_seen_key="notice.graphics_seen";
}
