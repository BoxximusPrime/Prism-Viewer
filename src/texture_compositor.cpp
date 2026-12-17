#include "texture_compositor.h"
#include "wearable_asset.h"
#include <algorithm>
#include <cmath>

namespace prism::avatar {
namespace {
using Color=std::array<float,4>;
constexpr float alpha_test=.004f;
const LayerSetDefinition* layer_set(const AvatarDefinition& definition,BakeSlot slot) {
    for(const auto& set:definition.layer_sets)if(set.slot==unsigned(slot))return &set;
    return nullptr;
}
int parameter_wearable(const VisualParameter& p) {
    if(p.wearable.empty())return -1;
    const auto* kind=session::wearable_kind(p.wearable);return kind ? int(kind->type) : -1;
}
// Every parameter's weight with these wearables worn: each wearable's own values in wearing order, `top`'s last
// (the wearable a layer is being drawn for), then what the drivers make of them. A parameter of the other sex
// counts at its default, as the reference viewer's effective weight does.
std::vector<float> weights(const AvatarDefinition& d,std::span<const WornWearable> worn,const WornWearable* top) {
    std::vector<float> out;out.reserve(d.parameters.size());
    for(const auto& p:d.parameters)out.push_back(p.initial);
    const auto apply=[&](const WornWearable& wearable) {
        for(const auto& [id,value]:wearable.parameters)if(const auto found=d.parameter_ids.find(id);found!=d.parameter_ids.end() && std::isfinite(value)) {
            const auto& p=d.parameters[found->second];out[found->second]=std::clamp(value,p.minimum,p.maximum);
        }
    };
    for(const auto& wearable:worn)apply(wearable);
    if(top)apply(*top);
    for(const auto index:d.driver_order) {
        const auto& p=d.parameters[index];
        for(const auto& driven:p.driven)out[driven.target]=driven_weight(out[index],p,d.parameters[driven.target],driven);
    }
    const auto male=d.parameter_ids.find(80);
    const unsigned sex=male!=d.parameter_ids.end() && out[male->second]>.5f ? 2u : 1u;
    for(unsigned i=0;i<d.parameters.size();++i) {
        const auto& p=d.parameters[i];
        out[i]=(p.sex & sex) ? std::clamp(out[p.master],p.minimum,p.maximum) : p.initial;
    }
    return out;
}
Color net_color(const LayerColor& c,float weight) {
    const int last=int(c.colors.size())-1;
    const float scaled=std::clamp(weight,0.f,1.f)*float(last);const int start=std::min(int(scaled),last);
    if(start==last)return c.colors[last];
    const float t=scaled-float(start);Color out;
    for(unsigned i=0;i<4;++i)out[i]=(1-t)*c.colors[start][i]+t*c.colors[start+1][i];
    return out;
}
void combine(std::span<const LayerColor> colors,std::span<const float> weight,Color& net) {
    for(const auto& c:colors) {
        const auto value=net_color(c,weight[c.parameter]);
        for(unsigned i=0;i<4;++i) {
            if(c.operation==LayerColor::Operation::add)net[i]+=value[i];
            else if(c.operation==LayerColor::Operation::multiply)net[i]*=value[i];
            else net[i]=std::lerp(net[i],value[i],weight[c.parameter]);
        }
    }
    for(auto& v:net)v=std::clamp(v,0.f,1.f);
}
Color global_color(const AvatarDefinition& d,std::string_view name,std::span<const float> weight) {
    for(const auto& g:d.global_colors)if(g.name==name) {
        if(g.colors.empty())break;
        Color net{};combine(g.colors,weight,net);return net;
    }
    return {1,1,1,1};
}
// A layer's colour, and whether it has one of its own (a layer without draws a quad only for its textures).
bool layer_color(const AvatarDefinition& d,const LayerDefinition& layer,std::span<const float> own,std::span<const float> avatar,Color& net) {
    if(!layer.colors.empty()) {
        if(!layer.global_color.empty())net=global_color(d,layer.global_color,avatar);
        else if(layer.fixed_color[3]>0)net=layer.fixed_color;
        else net={};
        combine(layer.colors,own,net);return true;
    }
    if(!layer.global_color.empty()){net=global_color(d,layer.global_color,avatar);return true;}
    if(layer.fixed_color[3]>0){net=layer.fixed_color;return true;}
    net={1,1,1,1};return false;
}
// A source image stretched over the composite: 1 or 4 channels at size x size, sampled with clamped bilinear filtering.
struct Stretched {
    std::vector<std::uint8_t> owned;
    const std::uint8_t* pixels=nullptr;
    unsigned channels=0;
    explicit operator bool() const {return pixels!=nullptr;}
};
Stretched stretch(const std::uint8_t* source,unsigned width,unsigned height,unsigned channels,unsigned size) {
    Stretched out;out.channels=channels;
    if(!source || !width || !height)return out;
    if(width==size && height==size){out.pixels=source;return out;}
    out.owned.resize(std::size_t(size)*size*channels);
    const float sx=float(width)/float(size),sy=float(height)/float(size);
    std::vector<unsigned> x0(size),x1(size);std::vector<float> fx(size);
    for(unsigned x=0;x<size;++x) {
        const float at=std::max(0.f,(float(x)+.5f)*sx-.5f);x0[x]=std::min(unsigned(at),width-1);x1[x]=std::min(x0[x]+1,width-1);fx[x]=at-float(x0[x]);
    }
    for(unsigned y=0;y<size;++y) {
        const float at=std::max(0.f,(float(y)+.5f)*sy-.5f);const unsigned y0=std::min(unsigned(at),height-1),y1=std::min(y0+1,height-1);const float fy=at-float(y0);
        const auto* top=source+std::size_t(y0)*width*channels;const auto* bottom=source+std::size_t(y1)*width*channels;
        auto* row=out.owned.data()+std::size_t(y)*size*channels;
        for(unsigned x=0;x<size;++x)for(unsigned c=0;c<channels;++c) {
            const float a=std::lerp(float(top[x0[x]*channels+c]),float(top[x1[x]*channels+c]),fx[x]);
            const float b=std::lerp(float(bottom[x0[x]*channels+c]),float(bottom[x1[x]*channels+c]),fx[x]);
            row[x*channels+c]=std::uint8_t(std::lerp(a,b,fy)+.5f);
        }
    }
    out.pixels=out.owned.data();return out;
}
Stretched stretch(const LayerImage* image,unsigned size) {
    if(!image || (image->channels!=1 && image->channels!=4) || image->pixels.size()!=std::size_t(image->width)*image->height*image->channels)return {};
    return stretch(image->pixels.data(),image->width,image->height,image->channels,size);
}
Stretched stretch(const texture::Image* image,unsigned size) {
    if(!image || image->rgba.size()!=std::size_t(image->width)*image->height*4)return {};
    return stretch(image->rgba.data(),image->width,image->height,4,size);
}
struct Canvas {
    unsigned size=0;
    std::vector<float> rgba; // straight colour, 0..1
    std::size_t pixels() const {return std::size_t(size)*size;}
};
enum class Blend { alpha, replace, through_mask };
// One full-canvas draw of `color` times a source (none: the colour alone). `mask_source`: a 1-channel image is a
// mask (white, its value as alpha) rather than a grey picture. `test`: fragments under the alpha test are dropped.
void draw(Canvas& canvas,const Color& color,const Stretched* source,bool mask_source,bool opaque_source,Blend blend,bool test) {
    const auto count=canvas.pixels();
    for(std::size_t i=0;i<count;++i) {
        float s[4]{color[0],color[1],color[2],color[3]};
        if(source && *source) {
            if(source->channels==4) {
                const auto* p=source->pixels+i*4;
                s[0]*=float(p[0])/255.f;s[1]*=float(p[1])/255.f;s[2]*=float(p[2])/255.f;if(!opaque_source)s[3]*=float(p[3])/255.f;
            } else {
                const float v=float(source->pixels[i])/255.f;
                if(mask_source)s[3]*=v;else {s[0]*=v;s[1]*=v;s[2]*=v;}
            }
        }
        auto* d=canvas.rgba.data()+i*4;
        if(blend==Blend::replace){d[0]=s[0];d[1]=s[1];d[2]=s[2];d[3]=s[3];continue;}
        if(test && s[3]<alpha_test)continue;
        const float a=blend==Blend::through_mask ? d[3] : s[3];
        for(unsigned c=0;c<4;++c)d[c]=s[c]*a+d[c]*(1-a);
    }
}
session::Uuid worn_texture(const WornWearable& wearable,int entry) {
    const auto found=wearable.textures.find(unsigned(entry));
    return found==wearable.textures.end() ? session::Uuid{} : found->second;
}
// Nothing to draw: no image, or the reference viewer's default avatar image.
bool no_picture(const session::Uuid& id) {return id==session::Uuid{} || id==special_textures[11];}
struct Composer {
    const AvatarDefinition& definition;
    std::span<const WornWearable> worn;
    const CompositeSources& sources;
    Canvas canvas;
    unsigned missing=0;
    std::uint32_t worn_types=0;
    std::vector<float> avatar;
    const LayerImage* file(std::string_view name) const {return sources.file && !name.empty() ? sources.file(name) : nullptr;}
    // The alpha parameters accumulated into the canvas's alpha, then narrowed by the layer's own alpha sources.
    void mask(const LayerDefinition& layer,std::span<const float> own,const Color& color,const Stretched* texture,bool texture_alpha) {
        const auto count=canvas.pixels();auto* d=canvas.rgba.data();
        if(!layer.alphas.front().multiply)for(std::size_t i=0;i<count;++i)d[i*4+3]=0;
        for(const auto& alpha:layer.alphas) {
            const auto& p=definition.parameters[alpha.parameter];const float weight=own[alpha.parameter];
            if(alpha.skip_if_zero && std::abs(weight)<1e-5f)continue;
            if(const auto type=parameter_wearable(p);type>=0 && !(worn_types & (1u<<type)))continue;
            if(alpha.file.empty()) {
                const float v=std::clamp(weight,0.f,1.f);
                for(std::size_t i=0;i<count;++i)d[i*4+3]=alpha.multiply ? d[i*4+3]*v : std::min(1.f,d[i*4+3]+v);
                continue;
            }
            const auto image=stretch(file(alpha.file),canvas.size);
            if(!image || image.channels!=1)continue;
            // The image's values through the reference viewer's ramp: a step at 1-weight for domain 0, else a ramp `domain` wide.
            std::array<float,256> lut;
            if(alpha.domain>0) {
                const float scale=1/alpha.domain,bias=-scale*(1-alpha.domain)*std::clamp(1-weight,0.f,1.f);
                for(unsigned i=0;i<256;++i)lut[i]=std::clamp(float(i)/255.f*scale+bias,0.f,1.f);
            } else {
                const auto threshold=unsigned(255.f*std::clamp(1-weight,0.f,1.f));
                for(unsigned i=0;i<256;++i)lut[i]=i>=threshold ? 1.f : 0.f;
            }
            for(std::size_t i=0;i<count;++i) {
                const float v=lut[image.pixels[i]];
                d[i*4+3]=alpha.multiply ? d[i*4+3]*v : std::min(1.f,d[i*4+3]+v);
            }
        }
        if(texture && *texture && texture_alpha)for(std::size_t i=0;i<count;++i)d[i*4+3]*=float(texture->pixels[i*4+3])/255.f;
        if(layer.file_is_mask)if(const auto image=stretch(file(layer.file),canvas.size))
            for(std::size_t i=0;i<count;++i)d[i*4+3]*=float(image.pixels[i*image.channels+image.channels-1])/255.f;
        if(std::abs(color[3]-1)>1e-5f)for(std::size_t i=0;i<count;++i)d[i*4+3]*=color[3];
    }
    void layer(const LayerDefinition& layer,const WornWearable* wearable) {
        std::vector<float> own_storage;std::span<const float> own=avatar;
        if(wearable){own_storage=weights(definition,worn,wearable);own=own_storage;}
        Color color;const bool specified=layer_color(definition,layer,own,avatar,color);
        if(color[3]<1e-5f)return;
        // The wearable's texture: absent (nothing to draw), or wanted and not here yet (leave the layer out for now).
        std::shared_ptr<const texture::Image> held;Stretched texture;
        if(layer.texture_entry>=0 && wearable)if(const auto id=worn_texture(*wearable,layer.texture_entry);!no_picture(id) && id!=special_textures[12]) {
            held=sources.image ? sources.image(id) : nullptr;
            if(!held){++missing;return;}
            texture=stretch(held.get(),canvas.size);
        }
        const bool masked=!layer.alphas.empty();
        if(masked)mask(layer,own,color,&texture,held && !held->opaque);
        const auto blend=layer.write_all_channels ? Blend::replace : masked ? Blend::through_mask : Blend::alpha;
        if(layer.texture_entry>=0 && !layer.alpha_only && texture)draw(canvas,color,&texture,false,held->opaque,blend,true);
        if(!layer.file.empty())if(const auto image=stretch(file(layer.file),canvas.size))draw(canvas,color,&image,layer.file_is_mask,false,blend,true);
        if((layer.texture_entry<0 || layer.alpha_only) && layer.file.empty() && specified)draw(canvas,color,nullptr,false,false,blend,false);
    }
    template<class F> void each_wearable(int type,F&& f) const {for(const auto& wearable:worn)if(int(wearable.type)==type)f(wearable);}
};
}
std::optional<LayerImage> decode_tga(std::span<const std::uint8_t> bytes) {
    if(bytes.size()<18)return {};
    const unsigned id_length=bytes[0],color_map=bytes[1],type=bytes[2],width=bytes[12]|(bytes[13]<<8),height=bytes[14]|(bytes[15]<<8),bits=bytes[16],descriptor=bytes[17];
    const bool rle=type==10 || type==11,grey=type==3 || type==11;
    if(color_map || (type!=2 && type!=3 && !rle) || !width || !height || width>4096 || height>4096 || (descriptor & 0x10))return {};
    if((grey && bits!=8) || (!grey && bits!=24 && bits!=32))return {};
    const unsigned source=bits/8;LayerImage out;out.width=width;out.height=height;out.channels=grey ? 1 : 4;
    out.pixels.resize(std::size_t(width)*height*out.channels);
    std::size_t at=18+id_length;const std::size_t total=std::size_t(width)*height;
    const bool top_first=(descriptor & 0x20)!=0;
    const auto put=[&](std::size_t index,const std::uint8_t* p) {
        const auto y=index/width,x=index%width;
        auto* d=out.pixels.data()+((top_first ? y : height-1-y)*width+x)*out.channels;
        if(grey)d[0]=p[0];else {d[0]=p[2];d[1]=p[1];d[2]=p[0];d[3]=source==4 ? p[3] : 255;}
    };
    if(!rle) {
        if(bytes.size()-at<total*source)return {};
        for(std::size_t i=0;i<total;++i)put(i,bytes.data()+at+i*source);
        return out;
    }
    for(std::size_t i=0;i<total;) {
        if(at>=bytes.size())return {};
        const unsigned header=bytes[at++],count=(header & 0x7f)+1;
        if(i+count>total)return {};
        if(header & 0x80) {
            if(bytes.size()-at<source)return {};
            for(unsigned n=0;n<count;++n)put(i++,bytes.data()+at);
            at+=source;
        } else {
            if(bytes.size()-at<std::size_t(count)*source)return {};
            for(unsigned n=0;n<count;++n,at+=source)put(i++,bytes.data()+at);
        }
    }
    return out;
}
std::uint32_t composite_wearables(const AvatarDefinition& definition,BakeSlot slot) {
    std::uint32_t types=0;const auto* set=layer_set(definition,slot);if(!set)return 0;
    const auto add=[&](std::span<const LayerColor> colors){for(const auto& c:colors)if(const auto type=parameter_wearable(definition.parameters[c.parameter]);type>=0)types|=1u<<type;};
    for(const auto& layer:set->layers) {
        if(layer.bump)continue;
        if(layer.wearable>=0)types|=1u<<layer.wearable;
        add(layer.colors);
        for(const auto& a:layer.alphas)if(const auto type=parameter_wearable(definition.parameters[a.parameter]);type>=0)types|=1u<<type;
        if(!layer.global_color.empty())for(const auto& g:definition.global_colors)if(g.name==layer.global_color)add(g.colors);
    }
    return types;
}
CompositeNeeds composite_needs(const AvatarDefinition& definition,std::span<const WornWearable> worn,BakeSlot slot) {
    CompositeNeeds out;const auto* set=layer_set(definition,slot);if(!set)return out;
    for(const auto& layer:set->layers) {
        if(layer.bump)continue;
        if(!layer.file.empty())out.files.push_back(layer.file);
        for(const auto& a:layer.alphas)if(!a.file.empty())out.files.push_back(a.file);
        if(layer.texture_entry>=0)for(const auto& wearable:worn)if(int(wearable.type)==layer.wearable)
            if(const auto id=worn_texture(wearable,layer.texture_entry);!no_picture(id) && id!=special_textures[12])out.images.push_back(id);
    }
    const auto unique=[](auto& values){std::sort(values.begin(),values.end());values.erase(std::unique(values.begin(),values.end()),values.end());};
    unique(out.images);unique(out.files);return out;
}
CompositeResult composite(const AvatarDefinition& definition,std::span<const WornWearable> worn,BakeSlot slot,unsigned size,const CompositeSources& sources) {
    CompositeResult out;const auto* set=layer_set(definition,slot);
    if(!set || size<16 || size>2048 || (size & (size-1)))return out;
    Composer c{definition,worn,sources};c.canvas.size=size;c.canvas.rgba.resize(c.canvas.pixels()*4);
    for(const auto& wearable:worn)if(wearable.type<32)c.worn_types|=1u<<wearable.type;
    c.avatar=weights(definition,worn,nullptr);
    const auto count=c.canvas.pixels();auto* d=c.canvas.rgba.data();
    // An alpha wearable whose texture is the invisible image hides the whole region.
    for(const auto& layer:set->layers)if(layer.visibility_mask && layer.texture_entry>=0)
        c.each_wearable(layer.wearable,[&](const WornWearable& w){if(worn_texture(w,layer.texture_entry)==special_textures[12])out.invisible=true;});
    if(!out.invisible) {
        for(std::size_t i=0;i<count;++i)d[i*4+3]=1;
        for(const auto& layer:set->layers) {
            if(layer.bump || layer.visibility_mask)continue;
            if(layer.texture_entry>=0)c.each_wearable(layer.wearable,[&](const WornWearable& w){c.layer(layer,&w);});
            else c.layer(layer,nullptr);
        }
        const bool masks=std::any_of(set->layers.begin(),set->layers.end(),[](const auto& layer){return layer.visibility_mask;});
        if(set->clear_alpha || masks)for(std::size_t i=0;i<count;++i)d[i*4+3]=1;
        for(const auto& layer:set->layers) {
            if(!layer.visibility_mask)continue;
            const auto multiply=[&](const Stretched& image,bool mask) {
                if(!image)return;
                if(image.channels==1 && !mask)return;
                for(std::size_t i=0;i<count;++i)d[i*4+3]*=float(image.pixels[i*image.channels+image.channels-1])/255.f;
            };
            if(!layer.file.empty())multiply(stretch(c.file(layer.file),size),true);
            else if(layer.texture_entry>=0)c.each_wearable(layer.wearable,[&](const WornWearable& w) {
                const auto id=worn_texture(w,layer.texture_entry);if(no_picture(id))return;
                const auto image=sources.image ? sources.image(id) : nullptr;
                if(!image){++c.missing;return;}
                if(!image->opaque)multiply(stretch(image.get(),size),false);
            });
        }
    }
    auto image=std::make_shared<texture::Image>();image->width=image->height=size;image->rgba.resize(count*4);
    bool opaque=true;
    for(std::size_t i=0;i<count*4;++i) {
        const auto v=std::uint8_t(std::clamp(d[i],0.f,1.f)*255.f+.5f);image->rgba[i]=v;
        if((i&3)==3 && v!=255)opaque=false;
    }
    image->opaque=opaque;out.image=std::move(image);out.missing=c.missing;return out;
}
}
