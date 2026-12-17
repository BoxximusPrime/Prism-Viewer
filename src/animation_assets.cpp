#include "animation_assets.h"
#include "asset_http_stats.h"

namespace prism::animation {
Assets::Assets(Fetch fetch,Ready ready,Lookup lookup,std::shared_ptr<streaming::Pipeline> pipeline)
    : fetch_(std::move(fetch)),ready_(std::move(ready)),lookup_(std::move(lookup)),
      cache_(std::move(pipeline),0,0,max_encoded_bytes,[this](const auto& job,auto stop){return load(job,stop);},{},{},memory::Pool::animation) {}
Assets::~Assets() {cache_.close();}
void Assets::publish(const Cache::Job& job,Asset asset) {
    if (!cache_.current(job)) return;
    if (asset.state==State::ready && !asset.clip) asset={State::invalid};
    if (asset.state==State::ready && ready_) ready_(job.id,asset.clip);
    cache_.update_stats([&](auto& stats) {
        if (asset.state==State::invalid) ++stats.invalid;
        if (asset.state==State::unsupported) ++stats.unsupported;
        if (asset.state==State::unavailable) ++stats.unavailable;
    });
    const auto bytes=asset.clip ? asset.clip->bytes() : 0; cache_.publish(job,std::move(asset),bytes);
}
streaming::Pipeline::Decode Assets::load(const Cache::Job& job,std::stop_token stop) {
    if (lookup_) {
        auto asset=lookup_(job.id,stop);
        return [this,job,asset=std::move(asset)](auto decode_stop) mutable {
            if (!decode_stop.stop_requested()) publish(job,std::move(asset));
        };
    }
    auto response=streaming::fetch_retry([&] {
        auto result=fetch_ ? fetch_(job.id,stop) : session::HttpResult{};
        return result;
    },stop,[&](const auto& result,auto elapsed,auto waited,bool retry) {
            cache_.update_stats([&](auto& stats){streaming::record_http(stats,result,elapsed,waited,retry);});
        });
    if (stop.stop_requested() || !cache_.current(job)) return {};
    if (response.error!=session::HttpError::none) {
        Asset asset{State::unavailable}; asset.retryable=streaming::transient(response); asset.failure=streaming::http_failure(response);
        publish(job,std::move(asset)); return {};
    }
    if (response.body.size()>max_encoded_bytes) {publish(job,{State::too_large}); return {};}
    auto body=std::make_shared<std::vector<std::uint8_t>>(std::move(response.body)); job.control->retained_bytes=body->size();
    return [this,job,body](auto decode_stop) {
        auto result=decode(*body,decode_stop);
        if (decode_stop.stop_requested() || !cache_.current(job)) return;
        Asset asset{State::invalid};
        switch (result.error) {
        case DecodeError::none: asset={State::ready,std::make_shared<Clip>(std::move(result.clip))}; break;
        case DecodeError::unsupported_version: asset.state=State::unsupported; break;
        case DecodeError::too_large: asset.state=State::too_large; break;
        case DecodeError::cancelled: return;
        default: break;
        }
        asset.diagnostic=std::move(result.diagnostic);
        publish(job,std::move(asset));
    };
}
}
