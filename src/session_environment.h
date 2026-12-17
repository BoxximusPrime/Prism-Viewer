#pragma once
// Fetching a region's environment (doc/environment-settings.md, section 12).
#include "session_capabilities.h"
#include <filesystem>
#include <functional>
#include <memory>

namespace prism::environment { struct RegionEnvironment; }

namespace prism::session {
using EnvironmentGet=std::function<HttpResult(const HttpsUrl&,std::stop_token)>;
using SettingsGet=std::function<HttpResult(const Uuid&,std::stop_token)>;
struct RegionEnvironmentResult {
    std::shared_ptr<const environment::RegionEnvironment> value;
    // "region", "legacy region" or "default day"; empty when nothing was usable.
    std::string source;
};
// Asks ExtEnvironment for the region, or EnvironmentSettings on a region
// without it. A region with no day cycle of its own, or a failed request,
// shows the default day asset, fetched through settings_get.
RegionEnvironmentResult fetch_region_environment(const EnvironmentCapabilities&,const SettingsGet& settings_get,
                                                 std::stop_token,const EnvironmentGet& get={});
// A parcel's own environment: ExtEnvironment?parcelid=<local id> (section 12.3). answered is false when the
// request failed, which leaves whatever is showing; value is empty when the parcel uses the region's.
struct ParcelEnvironmentResult { bool answered=false; std::shared_ptr<const environment::RegionEnvironment> value; };
ParcelEnvironmentResult fetch_parcel_environment(const EnvironmentCapabilities&,std::int32_t parcel,std::stop_token,
                                                 const EnvironmentGet& get={});
// Opt-in (--capture-environment): saves each raw reply body the fetch receives
// into this folder, for building test fixtures. Empty turns it off.
void capture_environment_replies(std::filesystem::path folder);
}
