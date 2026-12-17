#include "cloud_field.h"
#include <algorithm>
#include <cmath>

namespace prism::clouds {
namespace {
double wrap16(double x) {x=std::fmod(x,16.);return x<0 ? x+16 : x;}
std::uint32_t hash(std::uint32_t x) {x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;}
std::uint32_t hash3(int x,int y,int z,std::uint32_t seed) {return hash(std::uint32_t(x)*0x8da6b343u^std::uint32_t(y)*0xd8163841u^std::uint32_t(z)*0xcb1ab31fu^seed);}
float unit(std::uint32_t h) {return float(h&0xffffffu)/16777216.f;}
int wrap(int i,int n) {i%=n;return i<0 ? i+n : i;}
// Worley noise tiling every `cells` cells: one jittered point per cell; 1 at a point, falling to 0 a cell away.
float worley(float x,float y,float z,int cells,std::uint32_t seed) {
    x*=cells;y*=cells;z*=cells;
    const int ix=int(std::floor(x)),iy=int(std::floor(y)),iz=int(std::floor(z));
    float nearest=4;
    for(int dz=-1;dz<=1;++dz)for(int dy=-1;dy<=1;++dy)for(int dx=-1;dx<=1;++dx) {
        const int cx=ix+dx,cy=iy+dy,cz=iz+dz;
        const auto h=hash3(wrap(cx,cells),wrap(cy,cells),wrap(cz,cells),seed);
        const float px=cx+unit(h),py=cy+unit(hash(h)),pz=cz+unit(hash(h^0x5bd1e995u));
        nearest=std::min(nearest,(x-px)*(x-px)+(y-py)*(y-py)+(z-pz)*(z-pz));
    }
    return std::clamp(1-std::sqrt(nearest),0.f,1.f);
}
// Gradient noise tiling every `cells` cells, roughly 0 to 1.
float gradient(float x,float y,float z,int cells,std::uint32_t seed) {
    x*=cells;y*=cells;z*=cells;
    const int ix=int(std::floor(x)),iy=int(std::floor(y)),iz=int(std::floor(z));
    const float fx=x-ix,fy=y-iy,fz=z-iz;
    const auto fade=[](float t) {return t*t*t*(t*(t*6-15)+10);};
    const auto corner=[&](int dx,int dy,int dz) {
        const auto h=hash3(wrap(ix+dx,cells),wrap(iy+dy,cells),wrap(iz+dz,cells),seed);
        const float gx=unit(h)*2-1,gy=unit(hash(h))*2-1,gz=unit(hash(h^0x68e31da4u))*2-1;
        const float length=std::max(std::sqrt(gx*gx+gy*gy+gz*gz),1e-4f);
        return (gx*(fx-dx)+gy*(fy-dy)+gz*(fz-dz))/length;
    };
    const float u=fade(fx),v=fade(fy),w=fade(fz);
    const auto lerp=[](float a,float b,float t) {return a+(b-a)*t;};
    const float value=lerp(lerp(lerp(corner(0,0,0),corner(1,0,0),u),lerp(corner(0,1,0),corner(1,1,0),u),v),
                           lerp(lerp(corner(0,0,1),corner(1,0,1),u),lerp(corner(0,1,1),corner(1,1,1),u),v),w);
    return std::clamp(value*.9f+.5f,0.f,1.f);
}
std::uint8_t byte(float v) {return std::uint8_t(std::lround(std::clamp(v,0.f,1.f)*255));}
}

void Scroll::advance(double seconds,const environment::Vec2& rate,float drift) {
    if(rate[0]==0 && rate[1]==0) {offset={};return;}
    if(!(seconds>0) || !std::isfinite(seconds))return;
    const double scale=seconds*std::max(0.f,drift)/100;
    offset={wrap16(offset[0]+rate[0]*scale),wrap16(offset[1]+rate[1]*scale)};
}

bool visible(const environment::Sky& sky,const CloudSettings& tuning) {
    if(sky.textures.cloud==environment::Uuid{} && sky.next.cloud==environment::Uuid{})return false;
    if(!(sky.cloud_pos_density1[2]>0))return false;
    // Largest value alpha1 can reach before Second Life's x10 ramp: each noise term at most +0.5, and
    // variance can bring a negative threshold all the way up to zero.
    const float cover=std::clamp(sky.cloud_shadow+tuning.coverage,0.f,1.f);
    float bias=2*(cover-.25f);
    if(sky.cloud_variance>0)bias=std::max(bias,0.f);
    return .5f+.5f*sky.cloud_pos_density2[2]+bias>0;
}

double period(float cloud_scale,float base,float top,float water_height) {
    // Second Life's dome puts the texture 600 m above the eye overhead, one repeat every
    // 30000 x cloud_scale metres there; at height H the same angle covers H/600 times as much.
    const double height=std::max(100.,(double(base)+top)/2-water_height);
    return 50.*std::max(cloud_scale,.001f)*height;
}

CloudFrame frame(const environment::Sky& sky,const CloudSettings& settings,const Scroll& scroll,const std::array<double,2>& origin,float water_height) {
    CloudFrame f;
    const auto tuning=bounded_cloud_settings(settings);
    if(tuning.mode==CloudMode::off || !visible(sky,tuning))return f;
    f.mode=tuning.mode;f.quality=tuning.quality;f.tuning=tuning;
    f.color=sky.cloud_color;f.density1=sky.cloud_pos_density1;f.density2=sky.cloud_pos_density2;
    // Second Life adds the scroll offset to the main layer's position, x negated (llsettingsvo.cpp).
    f.density1[0]=float(wrap16(f.density1[0]-scroll.offset[0]));f.density1[1]=float(wrap16(f.density1[1]+scroll.offset[1]));
    f.scale=std::clamp(sky.cloud_scale*tuning.size,.001f,12.f);
    f.cover=std::clamp(sky.cloud_shadow+tuning.coverage,0.f,1.f);
    f.variance=sky.cloud_variance;
    // A sky with no texture of its own shows the one it is blending toward (section 6).
    f.blend=sky.textures.cloud==environment::Uuid{} ? 1.f : sky.next.cloud==environment::Uuid{} ? 0.f : std::clamp(sky.texture_blend,0.f,1.f);
    f.base=tuning.altitude;f.top=tuning.altitude+tuning.thickness;
    f.period=float(period(f.scale,f.base,f.top,water_height));
    f.origin=origin;
    return f;
}

std::vector<std::uint8_t> shape_noise(unsigned size) {
    std::vector<std::uint8_t> texels(std::size_t(size)*size*size*4);
    std::vector<float> billow(std::size_t(size)*size*size);
    for(unsigned z=0;z<size;++z)for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x) {
        const float px=(x+.5f)/size,py=(y+.5f)/size,pz=(z+.5f)/size;
        // Billows: low-frequency gradient noise carved by Worley cells, eight to a tile.
        const float smooth=gradient(px,py,pz,4,11)*.625f+gradient(px,py,pz,8,12)*.25f+gradient(px,py,pz,16,13)*.125f;
        const float cells=worley(px,py,pz,8,21)*.625f+worley(px,py,pz,16,22)*.25f+worley(px,py,pz,32,23)*.125f;
        // Mostly the smooth noise carved by the cells, so the undersides of thick cloud do not show the cells as bubbles.
        const float billows=std::clamp((smooth-(cells-1))/(1-(cells-1)),0.f,1.f)*.8f+cells*.2f;
        const auto index=(std::size_t(z)*size+y)*size+x;
        billow[index]=billows;
        auto* t=&texels[index*4];
        t[1]=byte(worley(px,py,pz,16,31));t[2]=byte(worley(px,py,pz,32,32));t[3]=byte(worley(px,py,pz,64,33));
    }
    // Spread the billows over the whole range, 2nd to 98th percentile, so cover maps evenly onto them.
    auto sorted=billow;
    std::nth_element(sorted.begin(),sorted.begin()+sorted.size()/50,sorted.end());const float low=sorted[sorted.size()/50];
    std::nth_element(sorted.begin(),sorted.end()-1-sorted.size()/50,sorted.end());const float high=sorted[sorted.size()-1-sorted.size()/50];
    for(std::size_t i=0;i<billow.size();++i)texels[i*4]=byte((billow[i]-low)/std::max(high-low,1e-4f));
    return texels;
}

std::vector<std::uint8_t> half_volume(const std::vector<std::uint8_t>& texels,unsigned size) {
    const unsigned half=std::max(1u,size/2);
    std::vector<std::uint8_t> result(std::size_t(half)*half*half*4);
    for(unsigned z=0;z<half;++z)for(unsigned y=0;y<half;++y)for(unsigned x=0;x<half;++x)for(unsigned c=0;c<4;++c) {
        unsigned sum=0;
        for(unsigned d=0;d<8;++d) {
            const unsigned sx=std::min(size-1,2*x+(d&1)),sy=std::min(size-1,2*y+((d>>1)&1)),sz=std::min(size-1,2*z+(d>>2));
            sum+=texels[((std::size_t(sz)*size+sy)*size+sx)*4+c];
        }
        result[((std::size_t(z)*half+y)*half+x)*4+c]=std::uint8_t((sum+4)/8);
    }
    return result;
}

std::vector<std::vector<std::uint8_t>> stand_in_weather(unsigned size) {
    std::vector<float> values(std::size_t(size)*size);
    double sum=0,squares=0;
    for(unsigned y=0;y<size;++y)for(unsigned x=0;x<size;++x) {
        const float px=(x+.5f)/size,py=(y+.5f)/size;
        float v=0,weight=.5f;
        for(int octave=0;octave<6;++octave) {v+=gradient(px,py,.5f,4<<octave,41+octave)*weight;weight*=.5f;}
        values[std::size_t(y)*size+x]=v;sum+=v;squares+=double(v)*v;
    }
    // Spread to a mean of one half and a standard deviation of 0.22, about the contrast of a cloud texture.
    const double mean=sum/values.size(),deviation=std::sqrt(std::max(1e-12,squares/values.size()-mean*mean));
    std::vector<std::vector<std::uint8_t>> levels;
    std::vector<float> level(values.size());
    for(std::size_t i=0;i<values.size();++i)level[i]=float(.5+(values[i]-mean)/deviation*.22);
    for(unsigned s=size;s>=1;s/=2) {
        std::vector<std::uint8_t> rgba(std::size_t(s)*s*4);
        for(std::size_t i=0;i<std::size_t(s)*s;++i) {const auto b=byte(level[i]);rgba[i*4]=rgba[i*4+1]=rgba[i*4+2]=b;rgba[i*4+3]=255;}
        levels.push_back(std::move(rgba));
        if(s==1)break;
        std::vector<float> next(std::size_t(s/2)*(s/2));
        for(unsigned y=0;y<s/2;++y)for(unsigned x=0;x<s/2;++x)
            next[std::size_t(y)*(s/2)+x]=(level[(2*y)*s+2*x]+level[(2*y)*s+2*x+1]+level[(2*y+1)*s+2*x]+level[(2*y+1)*s+2*x+1])/4;
        level=std::move(next);
    }
    return levels;
}
}
