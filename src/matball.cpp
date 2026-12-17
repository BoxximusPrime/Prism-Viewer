#include "matball.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace prism::material {
namespace {
using V3=std::array<float,3>;
constexpr float pi=std::numbers::pi_v<float>;
V3 add(const V3& a,const V3& b) {return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
V3 sub(const V3& a,const V3& b) {return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
V3 mul(const V3& a,float s) {return {a[0]*s,a[1]*s,a[2]*s};}
V3 mul(const V3& a,const V3& b) {return {a[0]*b[0],a[1]*b[1],a[2]*b[2]};}
V3 mix(const V3& a,const V3& b,float t) {return add(a,mul(sub(b,a),t));}
float dot(const V3& a,const V3& b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
V3 cross(const V3& a,const V3& b) {return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
V3 normalize(const V3& a) {const float l=std::sqrt(dot(a,a));return l>1e-12f ? mul(a,1/l) : V3{0,0,1};}
float saturate(float v) {return std::clamp(v,0.f,1.f);}

const std::array<float,256>& srgb_table() {
    static const auto table=[]{
        std::array<float,256> t{};
        for(unsigned i=0;i<256;++i){const float v=float(i)/255.f;t[i]=v<=.04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f);}
        return t;
    }();
    return table;
}
std::uint8_t encode_srgb(float v) {
    v=saturate(v);
    const float s=v<.0031308f ? 12.92f*v : 1.055f*std::pow(v,1/2.4f)-.055f;
    return std::uint8_t(std::lround(s*255));
}
// One texture of the material, with its transform (KHR_texture_transform: scale, then rotation, then offset), sampled
// bilinearly and wrapped. Bytes come back as 0..1; `srgb` decodes colour channels to linear.
struct Sampler {
    const texture::Image* image=nullptr;
    Transform transform;
    bool usable() const {return image && image->width && image->height && image->rgba.size()>=std::size_t(image->width)*image->height*4;}
    std::array<float,4> operator()(float u,float v,bool srgb) const {
        const auto& t=transform;
        const float su=u*t.scale[0],sv=v*t.scale[1],c=std::cos(t.rotation),s=std::sin(t.rotation);
        u=c*su+s*sv+t.offset[0];v=-s*su+c*sv+t.offset[1];
        const int w=int(image->width),h=int(image->height);
        const float x=u*float(w)-.5f,y=v*float(h)-.5f;
        const float fx=std::floor(x),fy=std::floor(y),ax=x-fx,ay=y-fy;
        const auto wrap=[](long long i,int n){return int(((i%n)+n)%n);};
        const int x0=wrap((long long)fx,w),x1=wrap((long long)fx+1,w),y0=wrap((long long)fy,h),y1=wrap((long long)fy+1,h);
        const auto& table=srgb_table();
        std::array<float,4> out{};
        for(unsigned k=0;k<4;++k) {
            const auto at=[&](int px,int py){const auto byte=image->rgba[(std::size_t(py)*w+px)*4+k];return srgb && k<3 ? table[byte] : float(byte)/255.f;};
            const float top=at(x0,y0)+(at(x1,y0)-at(x0,y0))*ax,bottom=at(x0,y1)+(at(x1,y1)-at(x0,y1))*ax;
            out[k]=top+(bottom-top)*ay;
        }
        return out;
    }
};

// The studio: a key light up and to the left, a dimmer fill from the right, under a sky that fades to a dark floor.
const V3 key_direction=normalize({-.45f,.7f,.55f}),fill_direction=normalize({.8f,-.15f,.45f});
const V3 key_light{3.2f,3.05f,2.85f},fill_light{.55f,.6f,.7f};
V3 environment(const V3& d,float roughness) {
    const V3 top{.5f,.53f,.58f},horizon{.92f,.92f,.92f},floor{.1f,.095f,.09f};
    const float y=d[1];
    const V3 sky=mix(horizon,top,std::pow(saturate(y),.6f)),ground=mix(mul(horizon,.5f),floor,std::pow(saturate(-y),.5f));
    // The horizon between them is sharp on smooth surfaces and soft on rough ones.
    const float width=.03f+roughness*.7f;float t=saturate((y+width)/(2*width));t=t*t*(3-2*t);
    V3 c=mix(ground,sky,t);
    // The key light's softbox, seen in reflections: sharp on smooth surfaces, spread and dimmed on rough ones.
    const float spread=std::max(4.f,256.f*(1-roughness)*(1-roughness));
    c=add(c,mul(key_light,std::pow(std::max(0.f,dot(d,key_direction)),spread)*(.25f+spread/64.f)*.5f));
    return c;
}
V3 irradiance(const V3& n) {
    const V3 sky{.55f,.6f,.7f},ground{.16f,.14f,.13f};
    return mix(ground,sky,n[1]*.5f+.5f);
}
V3 direct(const V3& n,const V3& v,const V3& l,const V3& radiance,const V3& diffuse,const V3& f0,float roughness) {
    const float nl=dot(n,l);
    if(nl<=0)return {};
    const auto h=normalize(add(v,l));
    const float nv=std::max(dot(n,v),1e-4f),nh=std::max(dot(n,h),0.f),vh=std::max(dot(v,h),0.f);
    const float a=roughness*roughness,a2=a*a,d=nh*nh*(a2-1)+1;
    const float distribution=a2/(pi*d*d);
    const float k=(roughness+1)*(roughness+1)/8;
    const float geometry=nv/(nv*(1-k)+k)*nl/(nl*(1-k)+k);
    const float fresnel=std::pow(1-vh,5.f);
    V3 f;for(unsigned i=0;i<3;++i)f[i]=f0[i]+(1-f0[i])*fresnel;
    V3 out;
    for(unsigned i=0;i<3;++i)out[i]=(diffuse[i]*(1-f[i])/pi+distribution*geometry*f[i]/(4*nv*nl+1e-4f))*radiance[i]*nl;
    return out;
}
// The split-sum environment term, by Karis's analytic fit.
std::array<float,2> environment_brdf(float roughness,float nv) {
    const float r0=-roughness+1,r1=-.0275f*roughness+.0425f,r2=-.572f*roughness+1.04f,r3=.022f*roughness-.04f;
    const float a004=std::min(r0*r0,std::exp2(-9.28f*nv))*r0+r1;
    return {-1.04f*a004+r2,1.04f*a004+r3};
}
V3 tone(const V3& c) {
    // The ACES fit (Narkowicz): highlights roll off instead of clipping.
    V3 out;for(unsigned i=0;i<3;++i){const float x=c[i];out[i]=saturate(x*(2.51f*x+.03f)/(x*(2.43f*x+.59f)+.14f));}
    return out;
}
}

std::shared_ptr<texture::Image> draw_ball(const Pbr& m,const BallTextures& textures,unsigned size) {
    size=std::clamp(size,16u,512u);
    std::array<Sampler,slot_count> samplers;
    for(unsigned s=0;s<slot_count;++s){samplers[s].image=textures[s].get();samplers[s].transform=m.textures[s].transform;if(!samplers[s].usable())samplers[s].image=nullptr;}
    const auto& base_map=samplers[unsigned(Slot::base_color)];const auto& normal_map=samplers[unsigned(Slot::normal)];
    const auto& orm_map=samplers[unsigned(Slot::metallic_roughness)];const auto& emissive_map=samplers[unsigned(Slot::emissive)];
    const auto& occlusion_map=samplers[unsigned(Slot::occlusion)];
    V3 base_factor;for(unsigned i=0;i<3;++i)base_factor[i]=m.base_color[i];
    auto image=std::make_shared<texture::Image>();
    image->width=image->height=size;image->rgba.assign(std::size_t(size)*size*4,0);image->opaque=false;
    const float radius=.94f;
    const V3 view{0,0,1};
    // Four samples a pixel, so the ball's edge is smooth.
    constexpr float offsets[4][2]{{.25f,.25f},{.75f,.25f},{.25f,.75f},{.75f,.75f}};
    for(unsigned py=0;py<size;++py)for(unsigned px=0;px<size;++px) {
        V3 sum{};float covered=0;
        for(const auto& o:offsets) {
            const float x=((float(px)+o[0])/float(size)*2-1)/radius,y=(1-(float(py)+o[1])/float(size)*2)/radius;
            const float r2=x*x+y*y;
            if(r2>=1)continue;
            const V3 n0{x,y,std::sqrt(1-r2)};
            // The front of the sphere shows the texture once across: U around, V from top to bottom.
            const float u=.5f+std::atan2(n0[0],n0[2])/pi,v=.5f-std::asin(std::clamp(n0[1],-1.f,1.f))/pi;
            const V3 tangent=normalize(std::abs(n0[0])+std::abs(n0[2])>1e-6f ? V3{n0[2],0,-n0[0]} : V3{1,0,0});
            const V3 bitangent=cross(n0,tangent);
            V3 n=n0;
            if(normal_map.image) {
                const auto t=normal_map(u,v,false);
                const float tx=(t[0]*2-1)*m.normal_scale,ty=(t[1]*2-1)*m.normal_scale,tz=t[2]*2-1;
                n=normalize(add(add(mul(tangent,tx),mul(bitangent,ty)),mul(n0,tz)));
            }
            V3 base=base_factor;float alpha=m.base_color[3];
            if(base_map.image){const auto t=base_map(u,v,true);base=mul(base,V3{t[0],t[1],t[2]});alpha*=t[3];}
            float metallic=m.metallic,roughness=m.roughness;
            if(orm_map.image){const auto t=orm_map(u,v,false);roughness*=t[1];metallic*=t[2];}
            roughness=std::clamp(roughness,.045f,1.f);metallic=saturate(metallic);
            float occlusion=1;
            if(occlusion_map.image)occlusion=1+(occlusion_map(u,v,false)[0]-1)*m.occlusion_strength;
            V3 emissive=mul(V3{m.emissive[0],m.emissive[1],m.emissive[2]},m.emissive_strength);
            if(emissive_map.image){const auto t=emissive_map(u,v,true);emissive=mul(emissive,V3{t[0],t[1],t[2]});}
            const V3 diffuse=mul(base,1-metallic);
            const V3 f0=mix(V3{.04f,.04f,.04f},base,metallic);
            V3 color=add(direct(n,view,key_direction,key_light,diffuse,f0,roughness),direct(n,view,fill_direction,fill_light,diffuse,f0,roughness));
            const float nv=std::max(dot(n,view),1e-4f);
            const auto brdf=environment_brdf(roughness,nv);
            const V3 reflected=sub(mul(n,2*dot(n,view)),view);
            V3 specular;for(unsigned i=0;i<3;++i)specular[i]=f0[i]*brdf[0]+brdf[1];
            const V3 ambient=add(mul(diffuse,irradiance(n)),mul(environment(reflected,roughness),specular));
            color=add(add(color,mul(ambient,occlusion)),emissive);
            // Masked and blended materials show what is behind them: a checker.
            if(m.alpha==Alpha::mask)alpha=alpha<m.alpha_cutoff ? 0.f : 1.f;
            if(m.alpha==Alpha::opaque)alpha=1;
            if(alpha<1) {
                const bool light=((px/12)+(py/12))%2==0;
                const float shade=light ? .42f : .2f;
                color=mix(V3{shade,shade,shade},color,saturate(alpha));
            }
            sum=add(sum,tone(color));covered+=1;
        }
        if(covered==0)continue;
        // The edge is partly covered: its colour is premultiplied by how much.
        auto* out=&image->rgba[(std::size_t(py)*size+px)*4];
        const float coverage=covered/4;
        for(unsigned i=0;i<3;++i)out[i]=std::uint8_t(std::lround(float(encode_srgb(sum[i]/covered))*coverage));
        out[3]=std::uint8_t(std::lround(coverage*255));
    }
    return image;
}
}
