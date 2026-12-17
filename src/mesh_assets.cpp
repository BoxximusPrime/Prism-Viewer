#include "mesh_assets.h"
#include "asset_http_stats.h"
#include <bit>

namespace prism::mesh {
namespace {
State error(DecodeError e) {
    if(e==DecodeError::rigged) return State::rigged;
    if(e==DecodeError::too_large) return State::too_large;
    return State::invalid;
}
}
Assets::Assets(Fetch fetch,std::function<void()> notify,Ready ready,Lookup lookup,Failed failed,std::shared_ptr<streaming::Pipeline> pipeline,ReadySkin ready_skin,std::size_t cache_bytes)
    : fetch_(std::move(fetch)),ready_(std::move(ready)),lookup_(std::move(lookup)),failed_(std::move(failed)),ready_skin_(std::move(ready_skin)),
      cache_(std::move(pipeline),4096,cache_bytes,9*1024*1024+65536,
             [this](const auto& job,auto stop){return load(job,stop);},std::move(notify),{},
             cache_bytes ? std::nullopt : std::optional{memory::Pool::mesh}) {}
Assets::~Assets() {cache_.close();}
void Assets::publish(const Cache::Job& job,Asset asset) {
    if(!cache_.current(job)) return;
    // Rigged is the answer to a request that could not take a skin, not a mesh that failed.
    if(asset.state!=State::ready && asset.state!=State::rigged) streaming::log_failure("mesh",job.id,asset.status(),"LOD "+std::to_string(job.detail));
    if(asset.state==State::ready && !asset.skin && ready_) ready_(job.id,asset.mesh,asset.lod);
    if(asset.state==State::ready && asset.skin && ready_skin_) ready_skin_(job.id,asset);
    cache_.update_stats([&](auto& stats) {
        if(asset.state==State::ready) {if(asset.mesh) stats.uv_fallback_faces+=std::popcount(asset.mesh->uv_fallback_mask);}
        else {
            ++stats.failures;
            switch(asset.state) {
            case State::rigged: ++stats.rigged; break;
            case State::too_large: ++stats.too_large; break;
            case State::invalid: ++stats.invalid; break;
            case State::overflow: ++stats.overflow; break;
            default: ++stats.unavailable; break;
            }
        }
    });
    auto size=asset.mesh ? asset.mesh->vertices.capacity()*sizeof(Vertex)+asset.mesh->indices.capacity()*sizeof(std::uint32_t)+
        asset.mesh->sections.capacity()*sizeof(MeshSection) : 0;
    if (asset.influences) size+=asset.influences->capacity()*sizeof(Influence);
    if (asset.skin) {
        size+=sizeof(Skin)+asset.skin->joints.capacity()*sizeof(std::string)+
            (asset.skin->inverse_bind.capacity()+asset.skin->alternate_bind.capacity())*sizeof(SkinMatrix);
        for (const auto& name:asset.skin->joints) size+=name.capacity();
    }
    cache_.publish(job,std::move(asset),size);
}
streaming::Pipeline::Decode Assets::load(const Cache::Job& job,std::stop_token stop) {
    if(lookup_) {
        auto asset=lookup_(job.id,stop);
        if (!job.variant && asset.skin) asset={State::rigged};
        return [this,job,asset=std::move(asset)](auto) mutable {publish(job,std::move(asset));};
    }
    const auto fetch=[&](std::uint64_t offset,std::size_t size) {
        return streaming::fetch_retry([&] {
            auto result=fetch_ ? fetch_(job.id,offset,size,stop) : session::HttpResult{};
            return result;
        },stop,[&](const auto& result,auto elapsed,auto waited,bool retry) {
            cache_.update_stats([&](auto& stats){streaming::record_http(stats,result,elapsed,waited,retry);});
        });
    };
    auto first=fetch(0,65536);
    if(first.error!=session::HttpError::none) {
        Asset asset{first.error==session::HttpError::too_large ? State::too_large : State::unavailable};
        asset.retryable=streaming::transient(first); asset.failure=streaming::http_failure(first); publish(job,std::move(asset)); return {};
    }
    const auto header=decode_header(first.body,job.detail,job.variant!=0);
    if(header.error!=DecodeError::none) {
        if(failed_ && header.error!=DecodeError::rigged && cache_.current(job)) {
            auto failure=std::make_shared<DecodeFailure>(); failure->stage=1; failure->error=header.error;
            failure->received_prefix_bytes=unsigned(first.body.size()); failed_(job.id,std::move(failure));
        }
        publish(job,{error(header.error)}); return {};
    }
    const auto offset=header.header.header_bytes+header.header.offset,size=header.header.size;
    auto block=std::make_shared<std::vector<std::uint8_t>>();
    if(offset<=first.body.size() && size<=first.body.size()-offset)
        block->assign(first.body.begin()+offset,first.body.begin()+offset+size);
    else {
        auto second=fetch(offset,size);
        if(second.error!=session::HttpError::none || second.body.size()!=size) {
            Asset asset{State::unavailable}; asset.retryable=streaming::transient(second); asset.failure=streaming::http_failure(second); publish(job,std::move(asset)); return {};
        }
        *block=std::move(second.body);
    }
    auto skin_block=std::make_shared<std::vector<std::uint8_t>>();
    if (header.header.skin) {
        const auto start=header.header.header_bytes+header.header.skin->offset,length=header.header.skin->size;
        if (start<=first.body.size() && length<=first.body.size()-start)
            skin_block->assign(first.body.begin()+start,first.body.begin()+start+length);
        else {
            auto response=fetch(start,length);
            if (response.error!=session::HttpError::none || response.body.size()!=length) {
                Asset asset{State::unavailable}; asset.retryable=streaming::transient(response);
                asset.failure=streaming::http_failure(response); publish(job,std::move(asset)); return {};
            }
            *skin_block=std::move(response.body);
        }
    }
    job.control->retained_bytes=block->size()+skin_block->size();
    const auto prefix=unsigned(first.body.size());
    return [this,job,block,skin_block,header,prefix](auto decode_stop) {
        std::shared_ptr<const Skin> skin;
        if (header.header.skin) {
            auto decoded_skin=decode_skin(*skin_block,decode_stop);
            if (decode_stop.stop_requested()) return;
            if (decoded_skin.error!=DecodeError::none) { publish(job,{error(decoded_skin.error)}); return; }
            skin=std::make_shared<Skin>(std::move(decoded_skin.skin));
        }
        auto decoded=decode_lod(*block,decode_stop,skin?unsigned(skin->joints.size()):0);
        if(decode_stop.stop_requested()) return;
        // A repaired bind slot (Skin::repaired) stands in only while no vertex is weighted to it.
        if(decoded.error==DecodeError::none && skin && !skin->repaired.empty())
            for(const auto& v:decoded.influences)for(unsigned k=0;k<4;++k)
                if(v.weights[k]>0 && v.joints[k]<skin->repaired.size() && skin->repaired[v.joints[k]]) decoded.error=DecodeError::invalid;
        if(decoded.error==DecodeError::none) {
            Asset asset{State::ready,header.header.lod,std::make_shared<MeshData>(std::move(decoded.mesh))};
            asset.skin=std::move(skin);
            if (asset.skin) asset.influences=std::make_shared<std::vector<Influence>>(std::move(decoded.influences));
            publish(job,std::move(asset));
        }
        else {
            if(failed_ && decoded.error!=DecodeError::rigged && cache_.current(job)) {
                auto failure=std::make_shared<DecodeFailure>(); failure->stage=2; failure->lod=header.header.lod;
                failure->error=decoded.error; failure->received_prefix_bytes=prefix;
                failure->header_bytes=unsigned(header.header.header_bytes);
                failure->lod_offset=unsigned(header.header.offset); failure->lod_size=unsigned(header.header.size);
                failure->lod_data=*block; failed_(job.id,std::move(failure));
            }
            publish(job,{error(decoded.error)});
        }
    };
}
}
