#include "texture_upload.h"
#include "inventory.h"
#include <openjpeg.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace prism::texture_upload {
namespace {
struct Output {std::vector<std::uint8_t> bytes;std::size_t at=0;};
OPJ_SIZE_T write_stream(void* data,OPJ_SIZE_T size,void* user) {
    auto& out=*static_cast<Output*>(user);
    if(out.at+size>out.bytes.size())out.bytes.resize(out.at+size);
    std::memcpy(out.bytes.data()+out.at,data,size);out.at+=size;
    return size;
}
OPJ_OFF_T skip_stream(OPJ_OFF_T size,void* user) {
    auto& out=*static_cast<Output*>(user);
    if(size<0 && std::size_t(-size)>out.at)return -1;
    out.at=std::size_t(OPJ_OFF_T(out.at)+size);if(out.at>out.bytes.size())out.bytes.resize(out.at);
    return size;
}
OPJ_BOOL seek_stream(OPJ_OFF_T at,void* user) {
    auto& out=*static_cast<Output*>(user);
    if(at<0)return OPJ_FALSE;
    out.at=std::size_t(at);if(out.at>out.bytes.size())out.bytes.resize(out.at);
    return OPJ_TRUE;
}
std::string escape(const std::string& text) {
    std::string out;
    for(const char c:text) {
        if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else out+=c;
    }
    return out;
}
}

std::uint32_t upload_side(std::uint32_t side) {
    if(side<=min_side)return min_side;
    std::uint32_t lower=1;
    while(lower*2<=side)lower*=2;
    // The nearer power of two, leaning up: a side three quarters of the way to the next one goes up.
    const auto chosen=side==lower ? lower : (side*4>=lower*2*3 ? lower*2 : lower);
    return std::clamp(chosen,min_side,max_side);
}

bool has_alpha(const texture::Image& image) {
    for(std::size_t i=3;i<image.rgba.size();i+=4)if(image.rgba[i]!=255)return true;
    return false;
}

bool empty_alpha(const texture::Image& image) {
    std::size_t clear=0;const std::size_t pixels=image.rgba.size()/4;
    for(std::size_t i=3;i<image.rgba.size();i+=4)clear+=image.rgba[i]<=253;
    return pixels && clear*1000<=pixels;
}

texture::Image turned(const texture::Image& source,Turn turn) {
    texture::Image out;const auto w=source.width,h=source.height;
    const bool quarter=turn==Turn::left || turn==Turn::right;
    out.width=quarter ? h : w;out.height=quarter ? w : h;out.opaque=source.opaque;out.rgba.resize(source.rgba.size());
    for(std::uint32_t y=0;y<out.height;++y)for(std::uint32_t x=0;x<out.width;++x) {
        std::uint32_t sx=x,sy=y;
        switch(turn) {
        case Turn::left: sx=w-1-y;sy=x;break;
        case Turn::right: sx=y;sy=h-1-x;break;
        case Turn::mirror: sx=w-1-x;break;
        case Turn::flip: sy=h-1-y;break;
        }
        std::memcpy(out.rgba.data()+(std::size_t(y)*out.width+x)*4,source.rgba.data()+(std::size_t(sy)*w+sx)*4,4);
    }
    return out;
}

Crop shaped_crop(const Crop& within,std::uint32_t width,std::uint32_t height,double aspect) {
    if(aspect<=0)return within;
    // As large as the image allows, about the middle of what was chosen.
    const double w=std::max(1.,std::min(double(width),height*aspect)),h=std::max(1.,std::min(double(height),width/aspect));
    const double x=std::clamp(within.x+within.width/2-w/2,0.,width-w),y=std::clamp(within.y+within.height/2-h/2,0.,height-h);
    return {x,y,w,h};
}

Crop drag_crop(const Crop& from,int hx,int hy,double dx,double dy,std::uint32_t width,std::uint32_t height,double aspect) {
    Crop out=from;
    if(!hx && !hy) {
        out.x=std::clamp(from.x+dx,0.,std::max(0.,width-from.width));out.y=std::clamp(from.y+dy,0.,std::max(0.,height-from.height));
        return out;
    }
    const double least_x=std::min<double>(min_side,width),least_y=std::min<double>(min_side,height);
    // The room from the side that stays to the image's edge.
    const double room_x=hx<0 ? from.x+from.width : width-from.x,room_y=hy<0 ? from.y+from.height : height-from.y;
    if(hx)out.width=std::clamp(from.width+hx*dx,least_x,std::max(least_x,room_x));
    if(hy)out.height=std::clamp(from.height+hy*dy,least_y,std::max(least_y,room_y));
    if(aspect>0) {
        // A corner follows whichever way it was pulled further; a shape keeps to the room there is.
        double w=hx && hy ? std::max(out.width,out.height*aspect) : hx ? out.width : out.height*aspect;
        w=std::min({w,hx ? room_x : double(width),(hy ? room_y : double(height))*aspect});
        out.width=w;out.height=w/aspect;
        if(!hx)out.x=std::clamp(from.x+from.width/2-out.width/2,0.,width-out.width);
        if(!hy)out.y=std::clamp(from.y+from.height/2-out.height/2,0.,height-out.height);
    }
    if(hx<0)out.x=from.x+from.width-out.width;
    if(hy<0)out.y=from.y+from.height-out.height;
    return out;
}

std::vector<Size> sizes(const Crop& crop,std::uint32_t longest) {
    // Each side to its nearest size, then halved together, so every choice has the same shape.
    const double fit=std::min(1.,max_side/std::max({1.,crop.width,crop.height}));
    Size size{upload_side(std::uint32_t(std::lround(crop.width*fit))),upload_side(std::uint32_t(std::lround(crop.height*fit)))};
    // A crop already of a power-of-two shape (1:1, 2:1) keeps it: its sides could round different ways.
    if(crop.width>0 && crop.height>0)if(const double shape=std::log2(crop.width/crop.height);std::abs(shape-std::round(shape))<.01) {
        const int steps=int(std::round(shape));
        if(steps>=0)size.height=std::max(min_side,size.width>>std::min(steps,31));else size.width=std::max(min_side,size.height>>std::min(-steps,31));
    }
    std::vector<Size> out;
    for(;std::min(size.width,size.height)>=min_side && std::max(size.width,size.height)>=32;size.width/=2,size.height/=2)
        if(std::max(size.width,size.height)<=longest)out.push_back(size);
    if(out.empty())out.push_back({std::max(min_side,size.width),std::max(min_side,size.height)});
    return out;
}

texture::Image prepare(const texture::Image& source,const Crop& crop,const Size& size,bool drop_alpha) {
    texture::Image out;
    if(!source.width || !source.height || !size.width || !size.height || source.rgba.size()<std::size_t(source.width)*source.height*4)return out;
    // Whole pixels, so a crop of the size chosen is copied exactly.
    const auto left=std::min(std::uint32_t(std::lround(std::max(0.,crop.x))),source.width-1),top=std::min(std::uint32_t(std::lround(std::max(0.,crop.y))),source.height-1);
    const auto wide=std::clamp(std::uint32_t(std::lround(std::max(1.,crop.width))),1u,source.width-left),high=std::clamp(std::uint32_t(std::lround(std::max(1.,crop.height))),1u,source.height-top);
    out.width=size.width;out.height=size.height;out.rgba.resize(std::size_t(out.width)*out.height*4);
    // One axis at a time: for each pixel made, the source pixels it covers and how much of each when shrinking, or the
    // two it lies between when growing.
    struct Tap {std::uint32_t first=0;std::vector<float> weights;};
    const auto taps=[](std::uint32_t from,std::uint32_t to) {
        std::vector<Tap> list(to);const double step=double(from)/to;
        for(std::uint32_t i=0;i<to;++i) {
            auto& tap=list[i];
            if(step<1) {
                const double at=std::clamp((i+.5)*step-.5,0.,double(from-1));tap.first=std::uint32_t(at);
                const auto part=float(at-tap.first);tap.weights={1-part};
                if(tap.first+1<from)tap.weights.push_back(part);
                continue;
            }
            const double begin=i*step,end=std::min(double(from),(i+1)*step);tap.first=std::uint32_t(begin);
            for(auto p=tap.first;p<from && double(p)<end-1e-9;++p)tap.weights.push_back(float((std::min(end,p+1.)-std::max(begin,double(p)))/(end-begin)));
        }
        return list;
    };
    const auto across=taps(wide,out.width),down=taps(high,out.height);
    std::vector<float> row(std::size_t(out.width)*4),sum(row.size());
    std::uint32_t held=UINT32_MAX;
    const auto load=[&](std::uint32_t y) {
        if(held==y)return;
        held=y;const auto* pixels=source.rgba.data()+(std::size_t(top+y)*source.width+left)*4;
        for(std::uint32_t x=0;x<out.width;++x)for(int c=0;c<4;++c) {
            float value=0;const auto* p=pixels+std::size_t(across[x].first)*4+c;
            for(const auto weight:across[x].weights){value+=weight**p;p+=4;}
            row[std::size_t(x)*4+c]=value;
        }
    };
    for(std::uint32_t y=0;y<out.height;++y) {
        std::fill(sum.begin(),sum.end(),0.f);
        for(std::size_t i=0;i<down[y].weights.size();++i){load(down[y].first+std::uint32_t(i));const float weight=down[y].weights[i];for(std::size_t n=0;n<sum.size();++n)sum[n]+=weight*row[n];}
        auto* p=out.rgba.data()+std::size_t(y)*out.width*4;
        for(std::size_t n=0;n<sum.size();++n)p[n]=std::uint8_t(std::clamp(std::lround(sum[n]),0l,255l));
    }
    if(drop_alpha)for(std::size_t i=3;i<out.rgba.size();i+=4)out.rgba[i]=255;
    out.opaque=!has_alpha(out);
    return out;
}

std::optional<std::vector<std::uint8_t>> encode_j2c(const texture::Image& image,bool lossless) {
    const auto width=image.width,height=image.height;
    if(!width || !height || width>max_side || height>max_side || image.rgba.size()<std::size_t(width)*height*4)return std::nullopt;
    const unsigned channels=has_alpha(image) ? 4 : 3;
    opj_image_cmptparm_t parts[4]{};
    for(unsigned c=0;c<channels;++c){parts[c].dx=parts[c].dy=1;parts[c].w=width;parts[c].h=height;parts[c].prec=8;parts[c].sgnd=0;}
    const auto image_delete=[](opj_image_t* p){opj_image_destroy(p);};
    std::unique_ptr<opj_image_t,decltype(image_delete)> encoded(opj_image_create(channels,parts,OPJ_CLRSPC_SRGB),image_delete);
    if(!encoded)return std::nullopt;
    encoded->x0=encoded->y0=0;encoded->x1=width;encoded->y1=height;
    for(unsigned c=0;c<channels;++c) {
        auto* data=encoded->comps[c].data;
        for(std::size_t i=0,n=std::size_t(width)*height;i<n;++i)data[i]=image.rgba[i*4+c];
    }
    opj_cparameters_t parameters;opj_set_default_encoder_parameters(&parameters);
    // Resolution levels down to a few pixels, as many as the smaller side allows (six at most).
    int levels=1;
    while(levels<6 && (1u<<levels)<=std::min(width,height))++levels;
    parameters.numresolution=levels;
    parameters.tcp_numlayers=1;parameters.cp_disto_alloc=1;
    parameters.tcp_rates[0]=lossless ? 0.f : 8.f;   // a compression ratio; 0 keeps every bit
    parameters.irreversible=lossless ? 0 : 1;
    parameters.tcp_mct=1;
    const auto codec_delete=[](opj_codec_t* p){opj_destroy_codec(p);};
    std::unique_ptr<opj_codec_t,decltype(codec_delete)> codec(opj_create_compress(OPJ_CODEC_J2K),codec_delete);
    if(!codec || !opj_setup_encoder(codec.get(),&parameters,encoded.get()))return std::nullopt;
    Output output;
    const auto stream_delete=[](opj_stream_t* p){opj_stream_destroy(p);};
    std::unique_ptr<opj_stream_t,decltype(stream_delete)> stream(opj_stream_create(65536,OPJ_FALSE),stream_delete);
    if(!stream)return std::nullopt;
    opj_stream_set_user_data(stream.get(),&output,nullptr);
    opj_stream_set_write_function(stream.get(),write_stream);opj_stream_set_skip_function(stream.get(),skip_stream);opj_stream_set_seek_function(stream.get(),seek_stream);
    if(!opj_start_compress(codec.get(),encoded.get(),stream.get()) || !opj_encode(codec.get(),stream.get()) || !opj_end_compress(codec.get(),stream.get()))return std::nullopt;
    output.bytes.resize(output.at);
    return std::move(output.bytes);
}

std::string new_file_body(const session::Uuid& folder,const std::string& name,const std::string& description,std::int32_t expected_cost,
                          const std::string& asset_type,const std::string& inventory_type) {
    // Next owners may move and transfer it, as the reference viewer's default; nobody else gets anything.
    return "<llsd><map><key>folder_id</key><uuid>"+session::inventory_uuid(folder)+"</uuid><key>asset_type</key><string>"+asset_type+"</string>"
           "<key>inventory_type</key><string>"+inventory_type+"</string><key>name</key><string>"+escape(name)+"</string><key>description</key><string>"+escape(description)+
           "</string><key>everyone_mask</key><integer>0</integer><key>group_mask</key><integer>0</integer><key>next_owner_mask</key><integer>532480</integer>"
           "<key>expected_upload_cost</key><integer>"+std::to_string(expected_cost)+"</integer></map></llsd>";
}

}
