#pragma once

#include "web_get.h"

#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace prism {

// The page a new version is downloaded from: GitHub sends it on to the newest release.
inline constexpr const wchar_t* release_page=L"https://github.com/BoxximusPrime/Prism-Viewer/releases/latest";

// The version in GitHub's "latest release" answer when it is newer than `current` ("0.2.3" from the tag "v0.2.3"), empty
// when it is not, nothing when the answer has no version.
std::optional<std::string> parse_newer_release(std::string_view json,std::string_view current);

// Asks GitHub for the newest release (drafts and prereleases aside) on a thread of its own.
class ReleaseCheck {
public:
    struct Result { bool ok=false; std::string newer; }; // `newer` is empty when this version is the newest
    ~ReleaseCheck();
    void request();               // ask now; nothing while a check is under way
    std::optional<Result> take(); // the result of a check that finished since the last call
private:
    std::mutex mutex_;
    bool running_=false;
    std::optional<Result> result_;
    WebGet web_;
    std::jthread thread_;
};

}
