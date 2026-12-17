#include "material_assets.h"
#include "asset_http_stats.h"

namespace prism::material {
Assets::Assets(Fetch fetch,std::function<void()> notify,Ready ready,Lookup lookup,Failed failed,std::shared_ptr<streaming::Pipeline> pipeline)
    : fetch_(std::move(fetch)),ready_(std::move(ready)),lookup_(std::move(lookup)),failed_(std::move(failed)),
      cache_(std::move(pipeline),0,0,2*1024*1024,
             [this](const auto& job,auto stop){return load(job,stop);},std::move(notify),{},memory::Pool::material) {}
Assets::~Assets() {cache_.close();}
void Assets::publish(const Cache::Job& job,Asset asset) {
    if(!cache_.current(job)) return;
    if(asset.state==State::ready && ready_) ready_(job.id,asset.value);
    if(asset.state!=State::ready) streaming::log_failure("PBR material",job.id,asset.status());
    cache_.update_stats([&](auto& stats) {
        if(asset.state==State::invalid) ++stats.invalid;
        if(asset.state==State::unavailable) ++stats.unavailable;
    });
    const auto bytes=asset.value ? sizeof(Pbr) : 0;
    cache_.publish(job,std::move(asset),bytes);
}
streaming::Pipeline::Decode Assets::load(const Cache::Job& job,std::stop_token stop) {
    if(lookup_) {
        auto asset=lookup_(job.id,stop);
        return [this,job,asset=std::move(asset)](auto) mutable {publish(job,std::move(asset));};
    }
    auto response=streaming::fetch_retry([&] {
        auto result=fetch_ ? fetch_(job.id,stop) : session::HttpResult{};
        return result;
    },stop,[&](const auto& result,auto elapsed,auto waited,bool retry) {
            cache_.update_stats([&](auto& stats){streaming::record_http(stats,result,elapsed,waited,retry);});
        });
    if(response.error!=session::HttpError::none) {
        Asset asset{State::unavailable}; asset.retryable=streaming::transient(response); asset.failure=streaming::http_failure(response);
        publish(job,std::move(asset)); return {};
    }
    auto body=std::make_shared<std::vector<std::uint8_t>>(std::move(response.body));
    job.control->retained_bytes=body->size();
    return [this,job,body](auto decode_stop) {
        ParseDiagnostics diagnostics;
        Asset asset{State::invalid};
        if(body->size()<=2*1024*1024) {
            if(auto value=parse_asset(*body,&diagnostics)) asset={State::ready,std::make_shared<Pbr>(std::move(*value))};
        } else {diagnostics.asset=AssetFailure::size; diagnostics.body_bytes=std::uint32_t(std::min<std::size_t>(body->size(),UINT32_MAX));}
        if(decode_stop.stop_requested() || !cache_.current(job)) return;
        if(asset.state==State::invalid) {
            cache_.update_stats([&](auto& stats) {
                stats.last_invalid=diagnostics;
                ++stats.invalid_encodings[unsigned(diagnostics.encoding)]; ++stats.invalid_assets[unsigned(diagnostics.asset)];
                ++stats.invalid_gltf[unsigned(diagnostics.gltf)]; ++stats.invalid_textures[unsigned(diagnostics.texture)];
                ++stats.invalid_uris[unsigned(diagnostics.uri)];
            });
            if(failed_) failed_(job.id,*body,diagnostics);
        }
        publish(job,std::move(asset));
    };
}
}
