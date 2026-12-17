#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "login_cards.h"
#include "login_storage.h"
#include "picture_file.h"

#include <nlohmann/json.hpp>
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <vector>

namespace prism {
namespace {
using Microsoft::WRL::ComPtr;

// The folder a card lives in: the account's key (lower case, "first last") with anything a file name cannot hold
// spelled out.
std::wstring folder_name(std::string_view account)
{
    constexpr wchar_t hex[]=L"0123456789abcdef";
    std::wstring name;
    for (unsigned char c : login_account_key(account)) {
        if ((c>='a' && c<='z') || (c>='0' && c<='9')) name+=wchar_t(c);
        else if (c==' ') name+=L'.';
        else { name+=L'~'; name+=hex[c>>4]; name+=hex[c&15]; }
    }
    return name;
}

const std::array<float,256>& linear_table()
{
    static const auto table=[] {
        std::array<float,256> result{};
        for (unsigned i=0;i<256;++i) { const float v=i/255.f; result[i]=v<=.04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f); }
        return result;
    }();
    return table;
}
std::uint8_t encoded(float linear)
{
    static const auto table=[] {
        std::array<std::uint8_t,4097> result{};
        for (unsigned i=0;i<=4096;++i) {
            const float v=i/4096.f;
            result[i]=std::uint8_t(std::lround(255.f*(v<=.0031308f ? 12.92f*v : 1.055f*std::pow(v,1.f/2.4f)-.055f)));
        }
        return result;
    }();
    return table[std::size_t(std::clamp(linear,0.f,1.f)*4096.f+.5f)];
}

// Area-averages a rectangle of an RGBA picture down (or up) to out_width x out_height, in linear light; opaque.
std::vector<std::uint8_t> resample(std::span<const std::uint8_t> rgba,unsigned width,unsigned left,unsigned top,
                                   unsigned crop_width,unsigned crop_height,unsigned out_width,unsigned out_height)
{
    const auto& linear=linear_table();
    std::vector<std::uint8_t> out(std::size_t(out_width)*out_height*4);
    const float scale_x=float(crop_width)/out_width, scale_y=float(crop_height)/out_height;
    for (unsigned y=0;y<out_height;++y) {
        const float y0=y*scale_y, y1=(y+1)*scale_y;
        for (unsigned x=0;x<out_width;++x) {
            const float x0=x*scale_x, x1=(x+1)*scale_x;
            float sum[3]{}, total=0;
            for (unsigned sy=unsigned(y0);sy<std::min(crop_height,unsigned(std::ceil(y1)));++sy) {
                const float wy=std::min(y1,float(sy+1))-std::max(y0,float(sy));
                const auto* row=rgba.data()+(std::size_t(top+sy)*width+left)*4;
                for (unsigned sx=unsigned(x0);sx<std::min(crop_width,unsigned(std::ceil(x1)));++sx) {
                    const float weight=wy*(std::min(x1,float(sx+1))-std::max(x0,float(sx)));
                    const auto* pixel=row+std::size_t(sx)*4;
                    for (unsigned c=0;c<3;++c) sum[c]+=linear[pixel[c]]*weight;
                    total+=weight;
                }
            }
            auto* pixel=out.data()+(std::size_t(y)*out_width+x)*4;
            for (unsigned c=0;c<3;++c) pixel[c]=total>0 ? encoded(sum[c]/total) : 0;
            pixel[3]=255;
        }
    }
    return out;
}

std::shared_ptr<const texture::Image> read_picture(const std::filesystem::path& path)
{
    std::error_code error;
    const auto bytes=std::filesystem::file_size(path,error);
    if (error || !bytes || bytes>8*1024*1024) return {};
    ComPtr<IWICImagingFactory> factory; ComPtr<IWICBitmapDecoder> decoder; ComPtr<IWICBitmapFrameDecode> frame; ComPtr<IWICFormatConverter> converter;
    UINT width=0,height=0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder)) ||
        FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&width,&height)) || !width || !height || width>2048 || height>2048 ||
        FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom))) return {};
    auto image=std::make_shared<texture::Image>();
    image->width=width; image->height=height; image->rgba.resize(std::size_t(width)*height*4);
    if (FAILED(converter->CopyPixels(nullptr,width*4,UINT(image->rgba.size()),image->rgba.data()))) return {};
    for (std::size_t i=3;i<image->rgba.size();i+=4) image->rgba[i]=255;
    return image;
}
}

std::filesystem::path LoginCards::folder(std::string_view account) const
{
    const auto name=folder_name(account);
    return root_.empty() || name.empty() ? std::filesystem::path{} : root_/name;
}

LoginCard LoginCards::load(std::string_view account) const
{
    LoginCard card; card.account=account;
    const auto directory=folder(account);
    if (directory.empty()) return card;
    std::error_code error;
    card.avatar=std::filesystem::is_regular_file(directory/L"avatar.png",error);
    card.preview=std::filesystem::is_regular_file(directory/L"preview.jpg",error);
    std::ifstream input(directory/L"card.json",std::ios::binary);
    if (!input) return card;
    const auto data=nlohmann::json::parse(input,nullptr,false);
    if (!data.is_object()) return card;
    const auto text=[&](const char* key) { const auto it=data.find(key); return it!=data.end() && it->is_string() ? it->get<std::string>() : std::string(); };
    const auto number=[&](const char* key) { const auto it=data.find(key); return it!=data.end() && it->is_number_integer() ? it->get<std::int64_t>() : 0; };
    card.name=text("name"); card.region=text("region"); card.parcel=text("parcel"); card.profile_image=text("profile_image");
    card.x=int(number("x")); card.y=int(number("y")); card.z=int(number("z")); card.seen=number("seen");
    return card;
}

bool LoginCards::save(const LoginCard& card) const
{
    const auto directory=folder(card.account);
    if (directory.empty()) return false;
    std::error_code error;
    std::filesystem::create_directories(directory,error);
    if (error) return false;
    const nlohmann::json data{{"account",card.account},{"name",card.name},{"region",card.region},{"parcel",card.parcel},{"x",card.x},{"y",card.y},{"z",card.z},
                              {"seen",card.seen},{"profile_image",card.profile_image}};
    auto temporary=directory/L"card.json.tmp";
    {
        std::ofstream output(temporary,std::ios::binary | std::ios::trunc);
        output << data.dump(2) << '\n';
        if (!output) { output.close(); std::filesystem::remove(temporary,error); return false; }
    }
    if (MoveFileExW(temporary.c_str(),(directory/L"card.json").c_str(),MOVEFILE_REPLACE_EXISTING)) return true;
    std::filesystem::remove(temporary,error);
    return false;
}

std::vector<std::string> LoginCards::accounts() const
{
    std::vector<std::string> names;
    std::error_code error;
    if (root_.empty()) return names;
    for (std::filesystem::directory_iterator entry(root_,error),end;!error && entry!=end;entry.increment(error)) {
        std::ifstream input(entry->path()/L"card.json",std::ios::binary);
        if (!input) continue;
        const auto data=nlohmann::json::parse(input,nullptr,false);
        const auto account=data.is_object() ? data.find("account") : data.end();
        if (data.is_object() && account!=data.end() && account->is_string() && !account->get_ref<const std::string&>().empty()) names.push_back(account->get<std::string>());
    }
    return names;
}

// Only the files this class writes, then the folder if that left it empty.
void LoginCards::remove(std::string_view account) const
{
    const auto directory=folder(account);
    if (directory.empty()) return;
    std::error_code error;
    for (const wchar_t* file : {L"card.json",L"avatar.png",L"preview.jpg"}) std::filesystem::remove(directory/file,error);
    std::filesystem::remove(directory,error);
}

bool LoginCards::save_avatar(std::string_view account,const texture::Image& image) const
{
    const auto directory=folder(account);
    if (directory.empty() || !image.width || !image.height || image.rgba.size()!=std::size_t(image.width)*image.height*4) return false;
    std::error_code error;
    std::filesystem::create_directories(directory,error);
    if (error) return false;
    constexpr unsigned edge=256;
    return write_picture(directory/L"avatar.png",resample(image.rgba,image.width,0,0,image.width,image.height,edge,edge),edge,edge,false);
}

bool LoginCards::save_preview(std::string_view account,std::span<const std::uint8_t> rgba,unsigned width,unsigned height) const
{
    const auto directory=folder(account);
    if (directory.empty() || width<64 || height<36 || rgba.size()!=std::size_t(width)*height*4) return false;
    std::error_code error;
    std::filesystem::create_directories(directory,error);
    if (error) return false;
    // The middle of the frame at 16:9, whatever shape the window was.
    unsigned crop_width=width, crop_height=height;
    if (std::uint64_t(width)*9>std::uint64_t(height)*16) crop_width=unsigned(std::uint64_t(height)*16/9);
    else crop_height=unsigned(std::uint64_t(width)*9/16);
    const unsigned out_width=std::min(1280u,crop_width), out_height=std::max(1u,unsigned(std::uint64_t(out_width)*9/16));
    return write_picture(directory/L"preview.jpg",
        resample(rgba,width,(width-crop_width)/2,(height-crop_height)/2,crop_width,crop_height,out_width,out_height),out_width,out_height,true);
}

std::shared_ptr<const texture::Image> LoginCards::avatar(std::string_view account) const
{
    const auto directory=folder(account);
    return directory.empty() ? nullptr : read_picture(directory/L"avatar.png");
}
std::shared_ptr<const texture::Image> LoginCards::preview(std::string_view account) const
{
    const auto directory=folder(account);
    return directory.empty() ? nullptr : read_picture(directory/L"preview.jpg");
}

std::string time_ago(std::int64_t then,std::int64_t now)
{
    if (then<=0 || now<then) return {};
    const auto seconds=now-then;
    const auto count=[](std::int64_t value,const char* unit) { return std::to_string(value)+" "+unit+(value==1 ? "" : "s")+" ago"; };
    if (seconds<90) return "just now";
    if (seconds<3600) return count((seconds+30)/60,"minute");
    if (seconds<86400) return count((seconds+1800)/3600,"hour");
    if (seconds<2*86400) return "yesterday";
    if (seconds<14*86400) return count(seconds/86400,"day");
    if (seconds<60*86400) return count(seconds/(7*86400),"week");
    if (seconds<365*86400) return count(seconds/(30*86400),"month");
    return "over a year ago";
}

}
