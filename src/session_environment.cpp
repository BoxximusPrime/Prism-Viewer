#include "session_environment.h"
#include "environment.h"
#include "session_xml.h"
#include <fstream>
#include <mutex>

namespace prism::session {
namespace {
std::mutex capture_mutex;
std::filesystem::path capture_folder;
unsigned capture_count=0;
bool default_captured=false;
// Writes the body exactly as received: <kind>-<n>.<extension>.
void capture(std::string_view kind,std::string_view extension,const HttpResult& result) {
    std::lock_guard lock(capture_mutex);
    if (capture_folder.empty() || result.error!=HttpError::none || result.body.empty()) return;
    std::error_code error; std::filesystem::create_directories(capture_folder,error);
    const auto path=capture_folder/(std::string(kind)+"-"+std::to_string(++capture_count)+std::string(extension));
    std::ofstream(path,std::ios::binary).write(reinterpret_cast<const char*>(result.body.data()),std::streamsize(result.body.size()));
}
std::optional<llsd::Value> reply_llsd(const HttpResult& result) {
    if (result.error!=HttpError::none || result.body.empty()) return std::nullopt;
    auto xml=parse_inventory_llsd({reinterpret_cast<const char*>(result.body.data()),result.body.size()});
    return xml ? std::optional(environment::from_session(*xml)) : std::nullopt;
}
// While capturing, also save the default day asset once, so a run on a region with
// its own day still records a real settings asset as the asset server sends it.
void capture_default_day(const SettingsGet& settings_get,std::stop_token stop) {
    {std::lock_guard lock(capture_mutex); if (capture_folder.empty() || default_captured || !settings_get) return; default_captured=true;}
    capture("default-day",".llsd",settings_get(*parse_uuid(environment::default_day_asset),stop));
}
}

RegionEnvironmentResult fetch_region_environment(const EnvironmentCapabilities& caps,const SettingsGet& settings_get,
                                                 std::stop_token stop,const EnvironmentGet& get_in) {
    const EnvironmentGet get=get_in ? get_in : EnvironmentGet([](const HttpsUrl& url,std::stop_token s){return https_get_large(url,s,std::chrono::seconds(20));});
    std::optional<environment::Vec3> altitudes;
    if (caps.extended) {
        const auto result=get(*caps.extended,stop);
        capture("ext-environment",".xml",result);
        if (const auto reply=reply_llsd(result)) {
            const auto* map=std::get_if<llsd::Value::Map>(&reply->data);
            const llsd::Value* found=nullptr;
            if (map) if (const auto f=map->find("environment");f!=map->end()) found=&f->second;
            if (found) {
                if (auto value=environment::read_region_reply(*found)) {
                    capture_default_day(settings_get,stop);
                    return {std::make_shared<const environment::RegionEnvironment>(std::move(*value)),"region"};
                }
                // No day cycle of its own: the region shows the default day, at its own altitudes.
                if (const auto* m=std::get_if<llsd::Value::Map>(&found->data)) {
                    const auto t=m->find("track_altitudes");
                    if (t!=m->end()) if (const auto* a=std::get_if<llsd::Value::Array>(&t->second.data); a && a->size()>=3) {
                        environment::Vec3 v{};
                        for (std::size_t i=0;i<3;++i) {
                            if (const auto* d=std::get_if<double>(&(*a)[i].data)) v[i]=float(*d);
                            else if (const auto* n=std::get_if<std::int32_t>(&(*a)[i].data)) v[i]=float(*n);
                        }
                        altitudes=v;
                    }
                }
            }
        }
    } else if (caps.legacy) {
        const auto result=get(*caps.legacy,stop);
        capture("environment-settings",".xml",result);
        if (const auto reply=reply_llsd(result))
            if (auto value=environment::read_legacy_region_reply(*reply))
                return {std::make_shared<const environment::RegionEnvironment>(std::move(*value)),"legacy region"};
    }
    if (stop.stop_requested() || !settings_get) return {};
    const auto id=parse_uuid(environment::default_day_asset);
    const auto asset=settings_get(*id,stop);
    capture("default-day",".llsd",asset);
    if (asset.error!=HttpError::none) return {};
    const auto value=environment::decode_llsd(asset.body);
    const auto settings=value ? environment::read_settings(*value) : std::nullopt;
    if (!settings || !settings->day || !environment::usable(*settings->day)) return {};
    environment::RegionEnvironment region;
    region.day=*settings->day;
    if (altitudes) region.altitudes=*altitudes;
    return {std::make_shared<const environment::RegionEnvironment>(std::move(region)),"default day"};
}

ParcelEnvironmentResult fetch_parcel_environment(const EnvironmentCapabilities& caps,std::int32_t parcel,std::stop_token stop,
                                                 const EnvironmentGet& get_in) {
    // Legacy regions have no parcel environments.
    if (!caps.extended || parcel<0) return {true,nullptr};
    const EnvironmentGet get=get_in ? get_in : EnvironmentGet([](const HttpsUrl& url,std::stop_token s){return https_get_large(url,s,std::chrono::seconds(20));});
    const auto& base=*caps.extended;
    const auto url=parse_https_url(L"https://"+base.host()+(base.port()!=443 ? L":"+std::to_wstring(base.port()) : std::wstring())+base.path()+
                                   L"?parcelid="+std::to_wstring(parcel));
    if (!url) return {};
    const auto result=get(*url,stop);
    capture("ext-environment-parcel",".xml",result);
    const auto reply=reply_llsd(result);
    if (!reply) return {};
    const auto* map=std::get_if<llsd::Value::Map>(&reply->data);
    const auto found=map ? map->find("environment") : decltype(map->end()){};
    if (!map || found==map->end()) return {};
    // A reply with no usable day cycle, or about anything but this parcel, means the parcel shows the region's.
    auto value=environment::read_region_reply(found->second);
    if (!value || value->parcel_id!=parcel) return {true,nullptr};
    return {true,std::make_shared<const environment::RegionEnvironment>(std::move(*value))};
}
}

namespace prism::session {
void capture_environment_replies(std::filesystem::path folder) {
    std::lock_guard lock(capture_mutex);
    capture_folder=std::move(folder);
    capture_count=0;
    default_captured=false;
}
}
