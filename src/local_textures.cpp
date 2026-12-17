#include "local_textures.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <bcrypt.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>

namespace prism::local {
namespace {
using Microsoft::WRL::ComPtr;
std::shared_ptr<const texture::Image> scaled(IWICImagingFactory* factory,IWICBitmapSource* source,UINT width,UINT height,unsigned limit) {
    UINT w=width,h=height;
    if(w>limit || h>limit) {
        const double scale=double(limit)/std::max(w,h);
        w=std::max(1u,UINT(w*scale+.5));h=std::max(1u,UINT(h*scale+.5));
    }
    ComPtr<IWICBitmapSource> input=source;
    ComPtr<IWICBitmapScaler> scaler;
    if(w!=width || h!=height) {
        if(FAILED(factory->CreateBitmapScaler(&scaler)) || FAILED(scaler->Initialize(source,w,h,WICBitmapInterpolationModeFant)))return {};
        input=scaler;
    }
    // The scaler may hand back another pixel order; whatever comes out is put back to RGBA.
    ComPtr<IWICFormatConverter> converter;
    if(FAILED(factory->CreateFormatConverter(&converter)) ||
       FAILED(converter->Initialize(input.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom)))return {};
    input=converter;
    auto image=std::make_shared<texture::Image>();
    image->width=w;image->height=h;image->rgba.resize(std::size_t(w)*h*4);
    if(FAILED(input->CopyPixels(nullptr,w*4,UINT(image->rgba.size()),image->rgba.data())))return {};
    image->opaque=true;
    for(std::size_t i=3;i<image->rgba.size();i+=4)if(image->rgba[i]!=255){image->opaque=false;break;}
    return image;
}
session::Uuid random_id() {
    session::Uuid id{};
    if(BCryptGenRandom(nullptr,id.data(),ULONG(id.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return {};
    id[6]=std::uint8_t((id[6]&0x0f)|0x40);id[8]=std::uint8_t((id[8]&0x3f)|0x80);
    return id;
}
}

Loaded load_image_file(const std::filesystem::path& path,unsigned max_dimension,unsigned thumbnail_dimension) {
    Loaded out;
    std::error_code error;
    const auto bytes=std::filesystem::file_size(path,error);
    if(error){out.error="The file can't be read.";return out;}
    if(bytes>256ull*1024*1024){out.error="The file is too large.";return out;}
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICBitmapDecoder> decoder;ComPtr<IWICBitmapFrameDecode> frame;ComPtr<IWICFormatConverter> converter;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))){out.error="Images can't be read on this computer.";return out;}
    if(FAILED(factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder)) || FAILED(decoder->GetFrame(0,&frame))) {
        out.error="This isn't an image Windows can read.";return out;
    }
    UINT width=0,height=0;
    if(FAILED(frame->GetSize(&width,&height)) || !width || !height || width>16384 || height>16384){out.error="The image is empty or too large.";return out;}
    if(FAILED(factory->CreateFormatConverter(&converter)) ||
       FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) {
        out.error="The image's format isn't supported.";return out;
    }
    // Decode once into memory, then scale both sizes from it.
    ComPtr<IWICBitmap> bitmap;
    if(FAILED(factory->CreateBitmapFromSource(converter.Get(),WICBitmapCacheOnLoad,&bitmap))){out.error="The image couldn't be decoded.";return out;}
    out.image=scaled(factory.Get(),bitmap.Get(),width,height,max_dimension);
    out.thumbnail=scaled(factory.Get(),bitmap.Get(),width,height,thumbnail_dimension);
    if(!out.image || !out.thumbnail){out={};out.error="The image couldn't be decoded.";return out;}
    out.width=width;out.height=height;
    return out;
}

std::string LocalTextures::add(const std::filesystem::path& path,std::string& error) {
    std::error_code code;
    const auto absolute=std::filesystem::absolute(path,code);
    if(code || !std::filesystem::is_regular_file(absolute,code)){error="That file can't be found.";return {};}
    for(const auto& t:textures_)if(std::filesystem::equivalent(t.path,absolute,code))return t.key;
    Texture t;t.key="local-"+std::to_string(next_key_++);t.id=random_id();t.path=absolute;
    if(t.id==session::Uuid{}){error="No id could be made for the file.";return {};}
    textures_.push_back(std::move(t));watches_.emplace_back();
    start(textures_.size()-1);
    ++revision_;
    return textures_.back().key;
}

void LocalTextures::remove(std::string_view key) {
    for(std::size_t i=0;i<textures_.size();++i)if(textures_[i].key==key) {
        // A load still running finishes on its own; its result is dropped with the future.
        textures_.erase(textures_.begin()+std::ptrdiff_t(i));watches_.erase(watches_.begin()+std::ptrdiff_t(i));++revision_;return;
    }
}

void LocalTextures::start(std::size_t index) {
    auto& watch=watches_[index];
    std::error_code code;
    watch.time=std::filesystem::last_write_time(textures_[index].path,code);
    watch.size=std::filesystem::file_size(textures_[index].path,code);
    watch.loading=true;
    watch.load=std::async(std::launch::async,[path=textures_[index].path] {
        const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        auto loaded=load_image_file(path);
        if(SUCCEEDED(com))CoUninitialize();
        return loaded;
    });
}

bool LocalTextures::poll(std::chrono::steady_clock::time_point now) {
    bool changed=false;
    for(std::size_t i=0;i<textures_.size();++i) {
        auto& watch=watches_[i];
        if(!watch.loading || watch.load.wait_for(std::chrono::seconds(0))!=std::future_status::ready)continue;
        auto loaded=watch.load.get();watch.loading=false;
        auto& t=textures_[i];
        if(loaded.error.empty()) {t.image=std::move(loaded.image);t.thumbnail=std::move(loaded.thumbnail);t.width=loaded.width;t.height=loaded.height;t.error.clear();++t.revision;}
        else t.error=std::move(loaded.error); // the last good picture stays
        changed=true;
    }
    // Saving a file again is noticed within a second.
    if(now>=next_check_) {
        next_check_=now+std::chrono::seconds(1);
        for(std::size_t i=0;i<textures_.size();++i) {
            auto& watch=watches_[i];
            if(watch.loading)continue;
            std::error_code code;
            const auto time=std::filesystem::last_write_time(textures_[i].path,code);if(code)continue;
            const auto size=std::filesystem::file_size(textures_[i].path,code);if(code)continue;
            if(time!=watch.time || size!=watch.size)start(i);
        }
    }
    if(changed)++revision_;
    return changed;
}

const Texture* LocalTextures::find(std::string_view key) const {
    for(const auto& t:textures_)if(t.key==key)return &t;
    return nullptr;
}
const Texture* LocalTextures::by_id(const session::Uuid& id) const {
    for(const auto& t:textures_)if(t.id==id)return &t;
    return nullptr;
}
}
