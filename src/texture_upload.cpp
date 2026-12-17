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

texture::Image prepare(const texture::Image& source) {
    texture::Image out;
    if(!source.width || !source.height || source.rgba.size()<std::size_t(source.width)*source.height*4)return out;
    out.width=upload_side(source.width);out.height=upload_side(source.height);
    out.rgba.resize(std::size_t(out.width)*out.height*4);
    const double sx=double(source.width)/out.width,sy=double(source.height)/out.height;
    for(std::uint32_t y=0;y<out.height;++y) {
        // The source pixels this one covers (at least one), each weighted by how much of it is covered.
        const double y0=y*sy,y1=std::max(y0+1e-9,(y+1)*sy);
        for(std::uint32_t x=0;x<out.width;++x) {
            const double x0=x*sx,x1=std::max(x0+1e-9,(x+1)*sx);
            double sum[4]{},total=0;
            if(sx<=1 && sy<=1) {
                // Growing: bilinear, so it does not look blocky.
                const double fx=std::clamp((x+.5)*sx-.5,0.,double(source.width-1)),fy=std::clamp((y+.5)*sy-.5,0.,double(source.height-1));
                const auto ix=std::uint32_t(fx),iy=std::uint32_t(fy);const auto jx=std::min(ix+1,source.width-1),jy=std::min(iy+1,source.height-1);
                const double ax=fx-ix,ay=fy-iy;
                const auto at=[&](std::uint32_t px,std::uint32_t py,int c){return double(source.rgba[(std::size_t(py)*source.width+px)*4+c]);};
                for(int c=0;c<4;++c)sum[c]=(at(ix,iy,c)*(1-ax)+at(jx,iy,c)*ax)*(1-ay)+(at(ix,jy,c)*(1-ax)+at(jx,jy,c)*ax)*ay;
                total=1;
            } else {
                for(auto py=std::uint32_t(y0);py<std::min<std::uint32_t>(source.height,std::uint32_t(std::ceil(y1)));++py) {
                    const double wy=std::min(y1,py+1.)-std::max(y0,double(py));if(wy<=0)continue;
                    for(auto px=std::uint32_t(x0);px<std::min<std::uint32_t>(source.width,std::uint32_t(std::ceil(x1)));++px) {
                        const double w=wy*(std::min(x1,px+1.)-std::max(x0,double(px)));if(w<=0)continue;
                        const auto* p=source.rgba.data()+(std::size_t(py)*source.width+px)*4;
                        for(int c=0;c<4;++c)sum[c]+=p[c]*w;
                        total+=w;
                    }
                }
            }
            auto* p=out.rgba.data()+(std::size_t(y)*out.width+x)*4;
            for(int c=0;c<4;++c)p[c]=std::uint8_t(std::clamp(std::lround(sum[c]/std::max(total,1e-9)),0l,255l));
        }
    }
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

std::string new_file_body(const session::Uuid& folder,const std::string& name,const std::string& description,std::int32_t expected_cost) {
    // Next owners may move and transfer it, as the reference viewer's default; nobody else gets anything.
    return "<llsd><map><key>folder_id</key><uuid>"+session::inventory_uuid(folder)+"</uuid><key>asset_type</key><string>texture</string>"
           "<key>inventory_type</key><string>texture</string><key>name</key><string>"+escape(name)+"</string><key>description</key><string>"+escape(description)+
           "</string><key>everyone_mask</key><integer>0</integer><key>group_mask</key><integer>0</integer><key>next_owner_mask</key><integer>532480</integer>"
           "<key>expected_upload_cost</key><integer>"+std::to_string(expected_cost)+"</integer></map></llsd>";
}

}
