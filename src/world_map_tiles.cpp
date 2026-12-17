#include "world_map_tiles.h"
#include "session_http.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <span>
#include <string>

namespace prism::map {
namespace {
using Microsoft::WRL::ComPtr;
constexpr unsigned worker_count=4;
constexpr std::size_t queue_limit=96;
std::shared_ptr<const texture::Image> decode(IWICImagingFactory* factory,std::span<const std::uint8_t> bytes) {
    ComPtr<IWICStream> stream;ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;ComPtr<IWICFormatConverter> converter;
    if(bytes.empty() || FAILED(factory->CreateStream(&stream)) ||
       FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()),DWORD(bytes.size()))) ||
       FAILED(factory->CreateDecoderFromStream(stream.Get(),nullptr,WICDecodeMetadataCacheOnLoad,&decoder)) || FAILED(decoder->GetFrame(0,&frame)))return {};
    UINT width=0,height=0;
    if(FAILED(frame->GetSize(&width,&height)) || !width || !height || width>1024 || height>1024)return {};
    if(FAILED(factory->CreateFormatConverter(&converter)) ||
       FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return {};
    auto image=std::make_shared<texture::Image>();
    image->width=width;image->height=height;image->rgba.resize(std::size_t(width)*height*4);
    if(FAILED(converter->CopyPixels(nullptr,width*4,UINT(image->rgba.size()),image->rgba.data())))return {};
    image->opaque=true;
    return image;
}
}
Tiles::Tiles() {
    for(unsigned i=0;i<worker_count;++i)workers_.emplace_back([this](std::stop_token stop){run(stop);});
}
Tiles::~Tiles() {
    for(auto& worker:workers_)worker.request_stop();
    wake_.notify_all();
    workers_.clear();
}
Tiles::Tile Tiles::get(const TileKey& key) {
    std::lock_guard lock(mutex_);
    auto [found,added]=tiles_.try_emplace(key);found->second.used=frame_;
    if(found->second.state==State::loading) {
        // Newest first; a tile scrolled away long ago is dropped from the queue rather than fetched.
        if(const auto queued=std::find(queue_.begin(),queue_.end(),key);queued!=queue_.end())queue_.erase(queued);
        else if(!added){return found->second;} // being fetched now
        queue_.push_front(key);
        while(queue_.size()>queue_limit){tiles_.erase(queue_.back());queue_.pop_back();}
        wake_.notify_one();
    }
    return found->second;
}
std::vector<TileKey> Tiles::frame(std::size_t limit) {
    std::lock_guard lock(mutex_);
    ++frame_;
    std::vector<TileKey> forgotten;
    if(tiles_.size()<=limit)return forgotten;
    // The least recently used finished tiles go; loading ones stay until their fetch ends.
    std::vector<std::pair<std::uint64_t,TileKey>> finished;
    for(const auto& [key,tile]:tiles_)if(tile.state!=State::loading)finished.emplace_back(tile.used,key);
    std::sort(finished.begin(),finished.end());
    for(std::size_t i=0;i<finished.size() && tiles_.size()>limit;++i){tiles_.erase(finished[i].second);forgotten.push_back(finished[i].second);}
    return forgotten;
}
void Tiles::run(std::stop_token stop) {
    const bool com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
    {
        ComPtr<IWICImagingFactory> factory;
        if(SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))))
        while(!stop.stop_requested()) {
            TileKey key;
            {
                std::unique_lock lock(mutex_);
                if(!wake_.wait(lock,stop,[&]{return !queue_.empty();}))break;
                key=queue_.front();queue_.pop_front();
            }
            const auto url=session::parse_https_url_utf8("https://map.secondlife.com/map-"+std::to_string(key.level)+"-"+std::to_string(key.x)+"-"+std::to_string(key.y)+"-objects.jpg");
            std::shared_ptr<const texture::Image> image;bool missing=!url,retry=false;
            if(url) {
                const auto reply=session::https_get_large(*url,stop,std::chrono::seconds(20));
                if(reply.error==session::HttpError::none)image=decode(factory.Get(),reply.body);
                // No tile (open water) is a 404 or 403; anything else may work next time it is asked for.
                retry=!image && reply.error!=session::HttpError::none && !(reply.error==session::HttpError::status && (reply.status==404 || reply.status==403));
                missing=!image;
            }
            std::lock_guard lock(mutex_);
            if(const auto found=tiles_.find(key);found!=tiles_.end()) {
                if(retry)tiles_.erase(found);
                else {found->second.image=std::move(image);found->second.state=missing ? State::missing : State::ready;}
            }
        }
    }
    if(com)CoUninitialize();
}
}
