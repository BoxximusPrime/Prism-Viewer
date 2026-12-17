#pragma once
// SLURLs from outside the viewer. The installer registers secondlife:// and x-grid-location-info:// links to run
// `prism.exe -url "<url>"`, as the official viewer's installer does. A viewer already running takes the URL (sent as
// WM_COPYDATA to its window, as the official viewer does) and the new process exits; otherwise this one starts with it.
#include <windows.h>
#include <optional>
#include <string>
#include <string_view>

namespace slurl {
// Whether the command line has `-url` (or `--url`): started for a link. The URL must be the last argument: anything
// after it is ignored, so a link cannot add options.
bool started_for_url(int argc,char** argv);
// The URL after `-url`; empty when there is none or it is not one Prism opens.
std::optional<std::string> command_line_url(int argc,char** argv);
// secondlife://... as given; x-grid-location-info://<Second Life grid>/... as the same secondlife:// URL. Anything
// else, another grid's link included, is refused.
std::optional<std::string> normalize(std::string_view url);
// True when a running viewer's window took the URL (it comes to the front itself).
bool send_to_running_viewer(const std::string& url);
// A WM_COPYDATA's URL, when it is one send_to_running_viewer sent.
std::optional<std::string> received(LPARAM copy_data);
}
