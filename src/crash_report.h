#pragma once
#include <filesystem>
#include <optional>

namespace prism::crash {
// Catches a crash anywhere in the viewer: an unhandled exception, std::terminate, a pure virtual call or an invalid
// argument to the C runtime. It writes crash-<UTC time>.txt (version, the fault and the stack as offsets that
// prism.map for that build names, tools/crash_report.py) and crash-<UTC time>.dmp (a minidump) to crash_directory(),
// prints the same text to the console, and lets Windows go on as before. Call once, first thing in main.
void install();
std::filesystem::path crash_directory(); // logs\crashes under log_directory()
// The newest crash report not yet shown on a launch, which is then marked shown (user preference crash.last_seen).
std::optional<std::filesystem::path> take_unseen();
}
