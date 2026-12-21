#include "texture_assets.h"
#include "asset_http_stats.h"
#include "asset_disk_cache.h"
#include "texture_layout.h"
#include "asset_priority.h"
#include "texture_bc7.h"
#include "texture_bc1.h"
#include <chrono>
#include <algorithm>
#include <cstring>

namespace prism::texture {
namespace {
constexpr std::size_t encoded_limit=16*1024*1024, chunk=1024*1024;
// Decoded images on disk (AssetDiskCache::write_record): the block levels and what was learned of the image, 24
// bytes and then the blocks. With the cache holding a crowded venue whole, what a login there waited for was
// the decoders: 1,200 to 2,500 images queued through its first minute (2026-11-23). The base level's RGBA is
// four times the size of every BC7 level together (eight times BC1's) and is not kept: it is made again from the blocks. The tag
// names the size asked for and the sampling; a change to what a decode produces (the encoder, the mip
// filter, sizing) takes a new format, and the old records are passed over until they are evicted.
constexpr std::uint64_t stored_format=3; // 2: mode 5 for blocks that are not solid (texture_bc7.cpp); 3: BC1 for opaque colour
constexpr std::uint32_t stored_magic=0x31445450,stored_header=24;
std::uint64_t stored_tag(unsigned detail,unsigned variant) {return stored_format<<40 | std::uint64_t(variant)<<32 | detail;}
void put32(std::vector<std::uint8_t>& out,std::uint32_t value) {for(unsigned n=0;n<4;++n) out.push_back(std::uint8_t(value>>(n*8)));}
std::uint32_t get32(const std::uint8_t* at) {return at[0] | std::uint32_t(at[1])<<8 | std::uint32_t(at[2])<<16 | std::uint32_t(at[3])<<24;}
std::vector<std::uint8_t> pack(const Image& image) {
    std::vector<std::uint8_t> out;out.reserve(stored_header+image.blocks.size());
    put32(out,stored_magic);put32(out,image.width);put32(out,image.height);put32(out,image.source_width);put32(out,image.source_height);
    put32(out,std::uint32_t(image.mips.size()) | std::uint32_t(image.opaque)<<8 | std::uint32_t(image.alpha_mask)<<9 |
          std::uint32_t(image.block_format==Blocks::bc1)<<10);
    out.insert(out.end(),image.blocks.begin(),image.blocks.end());return out;
}
// The image a record holds, without its base RGBA (unpack_base); nothing when the record is not a whole one.
std::optional<Image> unpack(std::span<const std::uint8_t> in) {
    if(in.size()<stored_header || get32(in.data())!=stored_magic) return {};
    Image image;image.width=get32(in.data()+4);image.height=get32(in.data()+8);
    image.source_width=get32(in.data()+12);image.source_height=get32(in.data()+16);
    const auto flags=get32(in.data()+20);image.opaque=flags>>8&1;image.alpha_mask=flags>>9&1;
    image.block_format=flags>>10&1 ? Blocks::bc1 : Blocks::bc7;
    if(!image.width || !image.height || image.width>2048 || image.height>2048 || image.width%4 || image.height%4) return {};
    unsigned levels=1;for(auto size=std::max(image.width,image.height);size>1;size/=2) ++levels;
    if((flags&255)+1!=levels) return {};
    std::size_t total=level_bytes(image.block_format,image.width,image.height);
    for(auto width=image.width,height=image.height;image.mips.size()+1<levels;) {
        width=std::max(1u,width/2);height=std::max(1u,height/2);
        image.mips.push_back({width,height,{}});total+=level_bytes(image.block_format,width,height);
    }
    if(in.size()-stored_header!=total) return {};
    image.blocks.assign(in.begin()+stored_header,in.end());return image;
}
// The base level's RGBA from its blocks, for what reads an image on the CPU (the interface's pictures): what
// the GPU shows of it, not what was decoded.
void unpack_base(Image& image) {
    image.rgba.resize(std::size_t(image.width)*image.height*4);
    const std::size_t across=image.width/4,size=block_bytes(image.block_format);std::uint8_t block[64];
    for(std::size_t by=0;by<image.height/4;++by)for(std::size_t bx=0;bx<across;++bx) {
        const auto* at=image.blocks.data()+(by*across+bx)*size;
        if(image.block_format==Blocks::bc1) decode_bc1_block(at,block); else decode_bc7_block(at,block);
        for(std::size_t row=0;row<4;++row) std::memcpy(image.rgba.data()+((by*4+row)*image.width+bx*4)*4,block+row*16,16);
    }
}
State error(DecodeError e) {
    if(e==DecodeError::memory_pressure) return State::overflow;
    if(e==DecodeError::too_large) return State::too_large;
    if(e==DecodeError::unsupported) return State::unsupported;
    if(e==DecodeError::unavailable) return State::unavailable;
    return State::invalid;
}
}
// The player's own textures (self tier) stay RGBA: they are few, and full
// fidelity matters most on the avatar and HUDs.
bool Assets::compress(const Cache::Job& job,Image& image,std::stop_token stop) {
    if(job.control->priority.load()>=streaming::self_priority || !compressible(image,Sampling(job.variant))) return true;
    const auto begin=std::chrono::steady_clock::now();
    const auto before=image_bytes(image);
    if(!compress_image(image,Sampling(job.variant),stop)) return false;
    const auto elapsed=std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-begin).count());
    const auto rgba=before-image.morph_mask.size(); // every RGBA level the GPU would have held
    cache_.update_stats([&](auto& stats) {
        ++stats.compressed;stats.compress_us+=elapsed;stats.compressed_saved_bytes+=rgba>image.blocks.size() ? rgba-image.blocks.size() : 0;
        if(image.block_format==Blocks::bc1)++stats.compressed_bc1;
    });
    return true;
}
Assets::Assets(Fetch fetch,std::function<void()> notify,Decode decode,Ready ready,Lookup lookup,std::shared_ptr<streaming::Pipeline> pipeline,
               BakedFetch baked_fetch,BakedReady baked_ready,BakedLookup baked_lookup)
    : fetch_(std::move(fetch)),decode_(std::move(decode)),ready_(std::move(ready)),lookup_(std::move(lookup)),
      baked_fetch_(std::move(baked_fetch)),baked_ready_(std::move(baked_ready)),baked_lookup_(std::move(baked_lookup)),
      cache_(std::move(pipeline),0,0,encoded_limit,
             [this](const auto& job,auto stop){return load(job,stop);},std::move(notify),
             [](const Asset& asset){return asset.image && asset.image.use_count()>1;},memory::Pool::texture,codec_concurrency()) {}
Assets::~Assets() { shutdown(); }
bool Assets::stored(const Cache::Job& job) const {
    return store_ && !decode_ && !ready_ && !job.id.baked && job.variant!=unsigned(Sampling::exact) && block_compression() &&
           job.control->priority.load()<streaming::self_priority;
}
void Assets::shutdown() {
    cache_.close();std::lock_guard lock(encoded_mutex_);encoded_.clear();encoded_lru_.clear();encoded_bytes_=0;encoded_budget_.usage(0);
}
void Assets::trim_encoded(std::size_t needed) {
    const auto limit=encoded_budget_.limit();
    while(!encoded_.empty() && (needed>limit || encoded_bytes_>limit-needed || encoded_.size()>limit/4096)) {
        auto oldest=encoded_.find(encoded_lru_.front());
        encoded_bytes_-=oldest->second.bytes->size();encoded_.erase(oldest);encoded_lru_.pop_front();
    }
    encoded_budget_.usage(encoded_bytes_);
}
void Assets::trim() {cache_.trim();std::lock_guard lock(encoded_mutex_);trim_encoded();}
void Assets::publish(const Cache::Job& job,Asset asset) {
    if(!cache_.current(job)) return;
    if(asset.state==State::ready && !asset.preview) {
        if(job.id.baked) {if(baked_ready_) baked_ready_(*job.id.baked,asset.image);}
        else if(ready_) ready_(job.id.image,asset.image);
    }
    cache_.update_stats([&](auto& stats) {
        if(asset.state!=State::ready) {
            ++stats.failures;
            switch(asset.state) {
            case State::invalid: ++stats.invalid; break;
            case State::unsupported: ++stats.unsupported; break;
            case State::too_large: ++stats.too_large; break;
            case State::overflow: ++stats.overflow; break;
            default: ++stats.unavailable; break;
            }
        }
    });
    if(asset.state!=State::ready)
        streaming::log_failure(job.id.baked ? "baked texture" : "texture",job.id.image,asset.status(),"size "+std::to_string(job.detail)+(asset.diagnostic.empty() ? "" : ", "+asset.diagnostic));
    const auto bytes=asset.image ? image_bytes(*asset.image) : 0;
    const bool final=!asset.preview;
    cache_.publish(job,std::move(asset),bytes,final);
}
session::HttpResult Assets::fetch(const Cache::Job& job,std::uint64_t offset,std::size_t size,std::stop_token stop) {
    return streaming::fetch_retry([&] {
        auto result=job.id.baked ? (baked_fetch_ ? baked_fetch_(*job.id.baked,offset,size,stop) : session::HttpResult{}) :
                                  (fetch_ ? fetch_(job.id.image,offset,size,stop) : session::HttpResult{});
        return result;
    },stop,[&](const auto& result,auto elapsed,auto waited,bool retry) {
            cache_.update_stats([&](auto& stats){streaming::record_http(stats,result,elapsed,waited,retry);});
        });
}
streaming::Pipeline::Decode Assets::load(const Cache::Job& job,std::stop_token stop) {
    if(job.id.baked ? bool(baked_lookup_) : bool(lookup_)) {
        auto asset=job.id.baked ? baked_lookup_(*job.id.baked,stop) : lookup_(job.id.image,stop);
        job.control->retained_bytes=asset.image ? image_bytes(*asset.image) : 0;
        return [this,job,asset=std::move(asset)](auto stop) mutable {
            if(asset.image && (job.detail<2048 || job.variant)) {
                auto image=std::make_shared<Image>(*asset.image);
                if(!prepare_image(*image,job.detail,Sampling(job.variant),stop)) {if(!stop.stop_requested()) publish(job,{State::invalid}); return;}
                if(!compress(job,*image,stop)) return;
                asset.image=std::move(image);
            }
            publish(job,std::move(asset));
        };
    }
    // An image kept decoded on disk is read in place of its encoded ranges, and is neither decoded nor
    // compressed again. Its base RGBA is made on a decode worker, as the decode was.
    if(stored(job)) if(auto record=store_->read_record(streaming::AssetKind::decoded_texture,job.id.image,stored_tag(job.detail,job.variant),stop))
        if(auto kept=unpack(*record)) {
            job.control->retained_bytes=kept->blocks.size();
            return [this,job,image=std::make_shared<Image>(std::move(*kept))](std::stop_token decode_stop) {
                unpack_base(*image);
                if(!decode_stop.stop_requested()) publish(job,{State::ready,image});
            };
        }
    // Injected decoders (tests, benchmarks) take whole payloads only.
    const auto need_for=[&](std::span<const std::uint8_t> prefix,std::uint64_t total) {
        return decode_ ? total : needed_bytes(codestream_layout(prefix),total,job.detail);
    };
    {
        std::shared_ptr<const std::vector<std::uint8_t>> prefix;std::uint64_t total=0;
        {
            std::lock_guard lock(encoded_mutex_);
            if(auto it=encoded_.find(job.id);it!=encoded_.end()) {
                encoded_lru_.splice(encoded_lru_.end(),encoded_lru_,it->second.order);
                prefix=it->second.bytes;total=it->second.total;
            }
        }
        if(prefix) {
            const auto need=prefix->size()>=total ? total : need_for(*prefix,total);
            if(prefix->size()>=need) {
                cache_.update_stats([](auto& stats){++stats.encoded_hits;});
                job.control->retained_bytes=prefix->size();
                return decode(job,prefix,prefix->size()<total);
            }
            // Reuse the retained prefix; fetch only the missing tail.
            return fetch_remaining(job,std::make_shared<std::vector<std::uint8_t>>(*prefix),total,need,stop);
        }
    }
    // The first range is sized for the requested resolution; boundaries are
    // canonical so the persistent cache reuses records across resolutions.
    const std::uint64_t first_size=job.detail<=256 ? 32*1024 : job.detail<=512 ? 128*1024 : job.detail<=1024 ? 512*1024 : chunk;
    auto first=fetch(job,0,std::size_t(first_size),stop);
    if(first.error!=session::HttpError::none) {
        Asset asset{first.error==session::HttpError::too_large ? State::too_large : State::unavailable};
        asset.retryable=streaming::transient(first); asset.failure=streaming::http_failure(first); publish(job,std::move(asset)); return {};
    }
    const auto total=first.total_bytes;
    if(!total || total>encoded_limit) {publish(job,{State::too_large}); return {};}
    if(first.body.size()!=std::min<std::uint64_t>(first_size,total)) {publish(job,{State::invalid}); return {};}
    auto encoded=std::make_shared<std::vector<std::uint8_t>>(std::move(first.body));
    const auto need=encoded->size()>=total ? total : need_for(*encoded,total);
    if(encoded->size()>=need) {
        remember(job.id,encoded,total);job.control->retained_bytes=encoded->size();
        const bool partial=encoded->size()<total;
        return decode(job,std::move(encoded),partial);
    }
    // A long remaining download publishes a small preview first, then continues
    // as a separate job so other work can use this fetch worker.
    if(!decode_ && first_size>=chunk && encoded->size()>=4 && (*encoded)[0]==0xff && (*encoded)[1]==0x4f) {
        job.control->retained_bytes=encoded->size();
        return [this,job,encoded,total,need](auto decode_stop) {
            thread_local Decoder decoder;
            auto preview=decoder.decode(*encoded,decode_stop,std::min(job.detail,128u),true,bool(job.id.baked));
            if(preview.error==DecodeError::none && prepare_image(preview.image,std::min(job.detail,128u),Sampling(job.variant),decode_stop))
                publish(job,{State::ready,std::make_shared<Image>(std::move(preview.image)),false,true});
            if(decode_stop.stop_requested()) return;
            if(!cache_.resume(job,[this,job,encoded,total,need](auto stop){return fetch_remaining(job,encoded,total,need,stop);})) {
                Asset unavailable{State::unavailable};unavailable.retryable=true;publish(job,std::move(unavailable));
            }
        };
    }
    return fetch_remaining(job,std::move(encoded),total,need,stop);
}
void Assets::remember(const Source& id,std::shared_ptr<const std::vector<std::uint8_t>> encoded,std::uint64_t total) {
    std::lock_guard lock(encoded_mutex_);
    if(auto old=encoded_.find(id);old!=encoded_.end()) {
        if(old->second.bytes->size()>=encoded->size()) return; // Never replace a longer prefix.
        encoded_bytes_-=old->second.bytes->size();encoded_lru_.erase(old->second.order);encoded_.erase(old);
    }
    trim_encoded(encoded->size());
    if(encoded->size()<=encoded_budget_.limit()) {
        encoded_lru_.push_back(id);encoded_.emplace(id,Encoded{encoded,total,std::prev(encoded_lru_.end())});
        encoded_bytes_+=encoded->size();encoded_budget_.usage(encoded_bytes_);
    }
}
streaming::Pipeline::Decode Assets::fetch_remaining(const Cache::Job& job,std::shared_ptr<std::vector<std::uint8_t>> encoded,
                                                   std::uint64_t total,std::uint64_t need,std::stop_token stop) {
    // Round up to a range boundary: the extra bytes are cheap and keep cache records canonical.
    std::uint64_t target=total;
    if(need<total) {
        target=encoded->size();
        while(target<need) target=streaming::texture_segment_end(target);
        target=std::min(target,total);
    }
    encoded->reserve(std::size_t(target));
    while(encoded->size()<target && !stop.stop_requested()) {
        // At most four MiB per request; the cache splits it into canonical records.
        std::uint64_t end=encoded->size();
        while(end<target && end-encoded->size()<4*chunk) end=streaming::texture_segment_end(end);
        const auto size=std::size_t(std::min(end,target)-encoded->size());
        auto part=fetch(job,encoded->size(),size,stop);
        if(part.error!=session::HttpError::none || part.total_bytes!=total || part.body.size()!=size) {
            Asset asset{part.error==session::HttpError::none ? State::invalid : State::unavailable};
            asset.retryable=streaming::transient(part); asset.failure=streaming::http_failure(part); publish(job,std::move(asset)); return {};
        }
        encoded->insert(encoded->end(),part.body.begin(),part.body.end());
    }
    if(stop.stop_requested()) return {};
    remember(job.id,encoded,total);
    job.control->retained_bytes=encoded->size();
    const bool partial=encoded->size()<total;
    return decode(job,std::move(encoded),partial);
}
streaming::Pipeline::Decode Assets::decode(const Cache::Job& job,std::shared_ptr<const std::vector<std::uint8_t>> encoded,bool partial) {
    return [this,job,encoded=std::move(encoded),partial](std::stop_token decode_stop) {
        const auto begin=std::chrono::steady_clock::now();
        std::uint64_t total=encoded->size();
        if(partial) {std::lock_guard lock(encoded_mutex_);if(auto it=encoded_.find(job.id);it!=encoded_.end()) total=it->second.total;}
        auto result=[&] {
            if(decode_) return decode_(*encoded,decode_stop);
            thread_local Decoder decoder;
            return decoder.decode(*encoded,decode_stop,job.detail,partial,bool(job.id.baked),!partial);
        }();
        const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-begin).count();
        cache_.update_stats([&](auto& stats){stats.decode_us+=elapsed; stats.max_decode_us=std::max(stats.max_decode_us,std::uint64_t(elapsed));});
        if(decode_stop.stop_requested()) return;
        if(result.error!=DecodeError::none) {Asset failed{error(result.error)};failed.diagnostic=std::move(result.diagnostic);publish(job,std::move(failed)); return;}
        if(!prepare_image(result.image,job.detail,Sampling(job.variant),decode_stop)) {if(!decode_stop.stop_requested()) publish(job,{State::invalid}); return;}
        if(!compress(job,result.image,decode_stop)) return;
        // Kept for the next session (load). Not an image pieced together from an incomplete download.
        if(!result.recovered && !result.image.blocks.empty() && stored(job))
            store_->write_record(streaming::AssetKind::decoded_texture,job.id.image,stored_tag(job.detail,job.variant),pack(result.image),decode_stop);
        Asset asset{State::ready,std::make_shared<Image>(std::move(result.image))};
        asset.recovered=result.recovered;asset.diagnostic=std::move(result.diagnostic);
        if(asset.recovered)cache_.update_stats([](auto& stats){++stats.recovered;});
        if(partial)cache_.update_stats([&](auto& stats){++stats.partial_decodes;stats.partial_saved_bytes+=total>encoded->size() ? total-encoded->size() : 0;});
        publish(job,std::move(asset));
    };
}
}
