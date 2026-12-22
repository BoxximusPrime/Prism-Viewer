#include "sky_lighting.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iterator>
#include <limits>
#include <numbers>

namespace prism::lighting {
using DirectX::XMFLOAT3;
namespace {
XMFLOAT3 mul(XMFLOAT3 a,XMFLOAT3 b) { return {a.x*b.x,a.y*b.y,a.z*b.z}; }
XMFLOAT3 add(XMFLOAT3 a,XMFLOAT3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
XMFLOAT3 sub(XMFLOAT3 a,XMFLOAT3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
XMFLOAT3 scale(XMFLOAT3 a,float s) { return {a.x*s,a.y*s,a.z*s}; }
XMFLOAT3 splat(float s) { return {s,s,s}; }
XMFLOAT3 exp3(XMFLOAT3 a) { return {std::exp(a.x),std::exp(a.y),std::exp(a.z)}; }
XMFLOAT3 vec(const environment::Vec3& v) { return {v[0],v[1],v[2]}; }
float dot(XMFLOAT3 a,XMFLOAT3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
XMFLOAT3 srgb(XMFLOAT3 c) { return {from_srgb(c.x),from_srgb(c.y),from_srgb(c.z)}; }
// The light's elevation as the shaders read it: Second Life clamps it at -0.1 and does not renormalise.
XMFLOAT3 light_norm(XMFLOAT3 l) { return {l.x,std::max(l.y,-.1f),l.z}; }
}

float from_srgb(float x) { return x<.04045f ? x/12.92f : std::pow((x+.055f)/1.055f,2.4f); }

float default_day_position(Preset preset) {
    switch (preset) {
    case Preset::sunrise: return .12f;
    case Preset::sunset: return .875f;
    case Preset::midnight: return 0;
    case Preset::midday: break;
    }
    return .5f;
}

std::shared_ptr<const environment::DayCycle> load_default_day(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);
    const std::string text{std::istreambuf_iterator<char>(file),{}};
    if (text.empty()) return nullptr;
    const auto value=environment::decode_llsd({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
    const auto settings=value ? environment::read_settings(*value) : std::nullopt;
    return settings && settings->day && environment::usable(*settings->day) ? settings->day : nullptr;
}

XMFLOAT3 sky_radiance(const Atmosphere& a,const XMFLOAT3& light,const XMFLOAT3& view) {
    // The view ray meets Second Life's dome (radius 15000 m, centred 14400 m below the
    // camera), measured from 50 m below the camera; then its length is limited to
    // max_y above the horizon and 32000 m below it.
    constexpr float height=14400,radius=15000;
    const float b=height*view.y,length=-b+std::sqrt(b*b+radius*radius-height*height);
    XMFLOAT3 rel{view.x*length,view.y*length+50,view.z*length};
    if (rel.y>0) rel=scale(rel,a.max_y/rel.y); else if (rel.y<0) rel=scale(rel,-32000/rel.y);
    const float distance=std::sqrt(dot(rel,rel));
    const XMFLOAT3 dir=distance>0 ? scale(rel,1/distance) : XMFLOAT3{0,1,0};
    const XMFLOAT3 norm=light_norm(light);
    XMFLOAT3 sunlight=a.sun_up ? a.light_color : scale(a.light_color,.7f);
    const XMFLOAT3 light_atten=scale(add(a.blue_density,splat(a.haze_density*.25f)),a.density_multiplier*a.max_y);
    XMFLOAT3 combined{std::max(std::abs(a.blue_density.x)+std::abs(a.haze_density),1e-6f),std::max(std::abs(a.blue_density.y)+std::abs(a.haze_density),1e-6f),
                      std::max(std::abs(a.blue_density.z)+std::abs(a.haze_density),1e-6f)};
    const XMFLOAT3 blue_weight{a.blue_density.x/combined.x,a.blue_density.y/combined.y,a.blue_density.z/combined.z};
    const XMFLOAT3 haze_weight{a.haze_density/combined.x,a.haze_density/combined.y,a.haze_density/combined.z};
    sunlight=mul(sunlight,exp3(scale(light_atten,-1/std::max(1e-6f,std::max(0.f,dir.y)+norm.y))));
    combined=exp3(scale(combined,-distance*a.density_multiplier));
    float glow=std::pow(std::max(1-dot(dir,norm),.001f)*a.glow_size,a.glow_focus);
    glow=a.glow_factor<1 ? 0 : a.glow_factor*(glow+.25f);
    const XMFLOAT3 blue=mul(a.blue_horizon,blue_weight),haze=scale(haze_weight,a.haze_horizon);
    XMFLOAT3 color=add(mul(blue,add(sunlight,a.ambient)),mul(haze,add(scale(sunlight,glow),a.ambient)));
    color=mul(color,sub(splat(1),combined));
    const XMFLOAT3 cloudy_ambient=add(a.ambient,scale(XMFLOAT3{std::max(0.f,1-a.ambient.x),std::max(0.f,1-a.ambient.y),std::max(0.f,1-a.ambient.z)},a.cloud_shadow*.5f));
    const XMFLOAT3 shaded=scale(sunlight,std::max(0.f,1-a.cloud_shadow));
    const XMFLOAT3 below=add(mul(blue,add(shaded,cloudy_ambient)),mul(haze,add(scale(shaded,glow),cloudy_ambient)));
    const XMFLOAT3 root{std::sqrt(combined.x),std::sqrt(combined.y),std::sqrt(combined.z)};
    color=add(color,mul(sub(below,color),XMFLOAT3{1-std::sqrt(root.x),1-std::sqrt(root.y),1-std::sqrt(root.z)}));
    color=scale(color,2);
    color={std::clamp(color.x,0.f,5.f),std::clamp(color.y,0.f,5.f),std::clamp(color.z,0.f,5.f)};
    // A classic sky's pixels are brightened 1.1 times (softenLightF.glsl, final_scale).
    return scale(srgb(color),a.hdr_scale*(a.classic ? 1.1f : 1));
}

float glow_phase(float size,float focus) {
    // Second Life's glow (section 16.3) and the Henyey-Greenstein phase, each as the ratio of its value 5
    // degrees from the sun to its value 60 degrees away.
    const auto ratio=[](auto&& f) { return f(std::cos(5*std::numbers::pi_v<float>/180))/f(.5f); };
    const auto fit=[&](float s,float f) {
        const float target=ratio([&](float c) { return std::pow(std::max(1-c,.001f)*s,f)+.25f; });
        float low=-.9f,high=.95f;
        for (int i=0;i<40;++i) {
            const float g=(low+high)/2;
            (ratio([&](float c) { return 1/std::pow(1+g*g-2*g*c,1.5f); })<target ? low : high)=g;
        }
        return (low+high)/2;
    };
    static const float earth=fit(environment::Sky{}.glow[0],environment::Sky{}.glow[2]);
    if (!std::isfinite(size) || !std::isfinite(focus) || size<=0) return .8f;
    return std::clamp(.8f+fit(size,focus)-earth,0.f,.95f);
}

PhysicalAtmosphere physical_atmosphere(const environment::Sky& sky) {
    PhysicalAtmosphere p;
    const auto positive=[](XMFLOAT3 c) { return XMFLOAT3{std::max(c.x,0.f),std::max(c.y,0.f),std::max(c.z,0.f)}; };
    // Second Life's air is a slab max_y thick at density_multiplier times each density per metre; each
    // layer keeps that slab's vertical optical depth over its own scale height.
    const float column=std::max(sky.density_multiplier,0.f)*std::max(sky.max_y,0.f);
    p.surface_rayleigh=scale(positive(vec(sky.blue_density)),column/physical_rayleigh_height);
    p.surface_mie=std::max(sky.haze_density,0.f)*column/physical_mie_height;
    // The tables scatter without absorbing. blue_horizon's hue (its largest channel 1, made linear) sets how
    // much each channel of the Rayleigh layer scatters; haze_horizon how much of the haze is in the sky.
    // Brightness comes from the gains the summary pass matches to Second Life's sky.
    const XMFLOAT3 horizon=positive(vec(sky.blue_horizon));
    const float largest=std::max({horizon.x,horizon.y,horizon.z});
    p.rayleigh=mul(p.surface_rayleigh,largest>0 ? srgb(scale(horizon,1/largest)) : splat(1));
    p.mie=p.surface_mie*std::min(1.f,std::max(sky.haze_horizon,0.f)/physical_colour_reference);
    p.mie_g=glow_phase(sky.glow[0],sky.glow[2]);
    // Ozone tints the sky lavender, which only a blue sky's air hides: Earth's layer under a Rayleigh layer as
    // much bluer than red as Second Life's default sky's, none under a grey one, in between by its blueness.
    const auto blueness=[](const environment::Sky& s) {
        const XMFLOAT3 d{std::max(s.blue_density[0],0.f),std::max(s.blue_density[1],0.f),std::max(s.blue_density[2],0.f)};
        const XMFLOAT3 h{std::max(s.blue_horizon[0],0.f),std::max(s.blue_horizon[1],0.f),std::max(s.blue_horizon[2],0.f)};
        const float most=std::max({h.x,h.y,h.z});
        const XMFLOAT3 hue=most>0 ? srgb(scale(h,1/most)) : splat(1);
        const float red=d.x*hue.x,blue=d.z*hue.z;
        return red>0 ? blue/red : blue>0 ? std::numeric_limits<float>::infinity() : 1.f;
    };
    static const float earth=blueness(environment::Sky{});
    p.ozone=p.surface_ozone=std::clamp((blueness(sky)-1)/std::max(earth-1,1e-3f),0.f,1.f);
    // The sky's light above the atmosphere: the colour surfaces get, at the brightness Second Life's sky uses.
    const XMFLOAT3 light=positive(vec(sky.sunlight_color));
    const float brightest=std::max({1.f,light.x,light.y,light.z});
    p.sun_source=scale(srgb(scale(light,1/brightest)),brightest);
    p.moon_source=scale(p.sun_source,physical_moon_source);
    const auto bodies=from_second_life(environment::sun_direction(sky),environment::moon_direction(sky));
    p.sun=bodies.sun; p.moon=bodies.moon;
    return p;
}

namespace {
XMFLOAT3 optical_depth(XMFLOAT3 rayleigh_extinction,float mie_extinction,float ozone_share,float altitude,const XMFLOAT3& d) {
    constexpr float ground=physical_ground_radius,top=physical_top_radius;
    const float r=ground+std::clamp(altitude,0.f,top-ground-1),mu=d.y;
    // Toward the ground, past the horizon, nothing arrives.
    const float discriminant=r*r*(mu*mu-1)+ground*ground;
    if (mu<0 && discriminant>=0) {
        constexpr float infinite=std::numeric_limits<float>::infinity();
        return {infinite,infinite,infinite};
    }
    const float length=-r*mu+std::sqrt(std::max(0.f,r*r*(mu*mu-1)+top*top));
    // Steps grow with the square of their index, so the dense air near the start is finely sampled.
    constexpr int steps=128;
    XMFLOAT3 depth{};
    for (int i=0;i<steps;++i) {
        const float a=float(i)/steps,b=float(i+1)/steps,t=length*(a*a+b*b)/2,dt=length*(b*b-a*a);
        const float h=std::sqrt(r*r+t*t+2*r*mu*t)-ground;
        const float rayleigh=std::exp(-h/physical_rayleigh_height),mie=std::exp(-h/physical_mie_height);
        const float ozone=ozone_share*std::max(0.f,1-std::abs(h-physical_ozone_centre)/physical_ozone_half_width);
        depth=add(depth,scale(add(add(scale(rayleigh_extinction,rayleigh),splat(mie_extinction*mie)),scale(physical_ozone,ozone)),dt));
    }
    return depth;
}
}
XMFLOAT3 physical_optical_depth(const PhysicalAtmosphere& p,float altitude,const XMFLOAT3& d) {
    return optical_depth(p.rayleigh,p.mie,p.ozone,altitude,d);
}
XMFLOAT3 physical_surface_depth(const PhysicalAtmosphere& p,float altitude,const XMFLOAT3& d) {
    return optical_depth(p.surface_rayleigh,p.surface_mie*physical_surface_mie_share,p.surface_ozone,altitude,d);
}

Environment sky_environment(const environment::Sky& sky,const PhysicalSkyOptions& physical) {
    const auto bodies=from_second_life(environment::sun_direction(sky),environment::moon_direction(sky));
    const bool sun_up=bodies.sun.y>=0,moon_up=!sun_up && bodies.moon.y>=0;
    Environment e{};
    e.sun_direction=light_direction(bodies);
    auto& a=e.atmosphere;
    a.enabled=true;
    a.classic=!sky.reflection_probe_ambiance;
    a.probe_ambiance=sky.reflection_probe_ambiance.value_or(0);
    a.hdr_scale=a.probe_ambiance>0 ? 2*std::sqrt(std::max(sky.gamma,0.f)) : 1;
    a.gamma=sky.gamma; a.legacy_gamma=a.probe_ambiance==0 && sky.fading_probe_ambiance==0;
    a.sun_up=sun_up;
    a.glow_factor=sun_up ? 1 : moon_up ? sky.moon_brightness*.25f : 0;
    a.ambient=vec(sky.ambient); a.blue_density=vec(sky.blue_density); a.blue_horizon=vec(sky.blue_horizon);
    a.haze_density=sky.haze_density; a.haze_horizon=sky.haze_horizon;
    a.density_multiplier=sky.density_multiplier; a.distance_multiplier=sky.distance_multiplier; a.max_y=sky.max_y;
    a.glow_size=sky.glow[0]; a.glow_focus=sky.glow[2]; a.cloud_shadow=sky.cloud_shadow;
    a.sun_body=bodies.sun; a.moon_body=bodies.moon;
    a.sun_scale=sky.sun_scale; a.moon_scale=sky.moon_scale; a.moon_brightness=sky.moon_brightness; a.star_brightness=sky.star_brightness;
    if (physical.enabled) {
        a.physical=true; auto& p=a.physical_values; p=physical_atmosphere(sky); p.absolute=physical.absolute;
        // The look's settings: the amounts scale the tables' layers (not the light on surfaces, which keeps
        // Second Life's optical depths and the sky's own ozone); the rest goes to the GPU as it is.
        const auto look=bounded_physical_sky_settings(physical.look);
        p.rayleigh=scale(p.rayleigh,look.air_amount); p.mie*=look.haze_amount;
        p.colour_match=look.colour_match; p.highlight_start=look.highlight_start; p.highlight_strength=look.highlight_strength;
        p.highlight_whitening=look.highlight_whitening; p.sun_core=look.sun_core; p.sun_core_g=physical_sun_core_g(look.sun_core_width);
        p.glow_strength=look.glow_strength; p.altitude_effect=look.altitude_effect; p.ozone*=look.ozone_amount;
        // The haze toward surfaces at the ground as thick as Second Life's (atmosphere_extinction; the distance
        // multiplier stretches both alike), by luminance: the physical haze keeps its colour and thins with height.
        const XMFLOAT3 luminance{.2126f,.7152f,.0722f};
        const float region=(dot(vec(sky.blue_density),luminance)+sky.haze_density)*sky.density_multiplier,own=dot(p.rayleigh,luminance)+p.mie;
        const float matched=own>1e-12f && region>0 && std::isfinite(region/own) ? std::clamp(region/own,0.f,64.f) : 1.f;
        p.fog_scale=std::lerp(1.f,matched,look.fog_match);
    }
    // A colour as the probes' irradiance pass greys blue_horizon and blue_density: its HSL lightness, as Second
    // Life's draw_color does for every shader in that pass (llsettingsvo.cpp, max_vec).
    const auto grey=[](XMFLOAT3 c) {const float v=(std::max(std::max(c.x,c.y),c.z)+std::min(std::min(c.x,c.y),c.z))/2; return XMFLOAT3{v,v,v};};
    if (sun_up || moon_up) {
        a.light_color=vec(sky.sunlight_color);
        // Surfaces get the colour divided by its largest channel, then attenuated by the atmosphere
        // along the light's path (pipeline.cpp's mSunDiffuse, atmosphericsFuncs.glsl's sunlit).
        XMFLOAT3 c=a.light_color;
        const float largest=std::max({c.x,c.y,c.z});
        if (largest>1) c=scale(c,1/largest);
        c={std::clamp(c.x,0.f,1.f),std::clamp(c.y,0.f,1.f),std::clamp(c.z,0.f,1.f)};
        if (a.physical) {
            // The same colour through the physical atmosphere from the camera's height, the haze counted at
            // Second Life's quarter share; the same body as Second Life's surfaces use.
            a.sunlit=mul(c,exp3(scale(physical_surface_depth(a.physical_values,physical.altitude*a.physical_values.altitude_effect,e.sun_direction),-1)));
        } else {
            const XMFLOAT3 light_atten=scale(add(a.blue_density,splat(a.haze_density*.25f)),a.density_multiplier*a.max_y);
            a.sunlit=mul(c,exp3(scale(light_atten,-1/std::max(1e-6f,light_norm(e.sun_direction).y))));
        }
        // In the irradiance pass, Second Life's attenuation with blue_density grey, under the physical sky too,
        // where that pass draws Second Life's sky.
        const XMFLOAT3 grey_atten=scale(add(grey(a.blue_density),splat(a.haze_density*.25f)),a.density_multiplier*a.max_y);
        e.irradiance_sunlit=mul(c,exp3(scale(grey_atten,-1/std::max(1e-6f,light_norm(e.sun_direction).y))));
    }
    // The linear light for everything that does not use the classic recombination
    // (non-classic surfaces, water, the sun disc); classic skies boost it 1.35 times.
    e.sun_color=srgb(scale(a.sunlit,a.classic ? 1.35f : 1));
    e.irradiance_sun_color=srgb(scale(e.irradiance_sunlit,a.classic ? 1.35f : 1));
    if (a.probe_ambiance>0) { if (a.hdr_scale>1) {a.exposure_min=1/a.hdr_scale; a.exposure_max=a.hdr_scale;} else a.exposure_min=a.exposure_max=1; }
    else a.exposure_min=a.exposure_max=1;
    // A rotationally symmetric gradient of the same sky, for probe captures and the
    // fallback reflection: averaged around the horizon, overhead, and below the horizon.
    const auto ring=[&](const Atmosphere& s,float y) {
        XMFLOAT3 sum{};
        const float r=std::sqrt(std::max(0.f,1-y*y));
        for (int i=0;i<16;++i) {
            const float angle=float(i)*std::numbers::pi_v<float>/8;
            sum=add(sum,sky_radiance(s,e.sun_direction,{r*std::cos(angle),y,r*std::sin(angle)}));
        }
        return scale(sum,1.f/16);
    };
    // Overhead is the average of the cap within 37 degrees of straight up: straight up alone is the glow's peak, many
    // times brighter than all around it, whenever the sun stands there.
    XMFLOAT3 overhead{};
    for (int i=0;i<16;++i) {
        const float y=1-.2f*(float(i)+.5f)/16,r=std::sqrt(1-y*y),angle=float(i)*2.39996323f;
        overhead=add(overhead,scale(sky_radiance(a,e.sun_direction,{r*std::cos(angle),y,r*std::sin(angle)}),1.f/16));
    }
    e.horizon=ring(a,.02f); e.zenith=overhead; e.ground=ring(a,-.5f);
    // The same as the probes' irradiance pass sees the sky (ReflectionProbes::sky): no ambient light, blue_horizon
    // and blue_density grey (above). Under a PBR-era sky, its irradiance times the probe ambiance is the ambient
    // light where no probe capture reaches.
    if (a.classic) return e;
    auto bare=a;
    bare.ambient={}; bare.blue_horizon=grey(a.blue_horizon); bare.blue_density=grey(a.blue_density);
    // Its light on surfaces facing up, level and down, added up over the whole sky in rings around the glow's peak that
    // are narrower toward it, each at its share of the sky: the glow there reaches a hundred times the sky's brightness
    // over a few degrees. One look straight up stood for a third of the sky before, and with the sun overhead lit
    // everything past the camera's probe 20 to 80 times too brightly (Midday 3 and Foggy as PBR-era skies: white land).
    const auto unit=[](XMFLOAT3 v) {return scale(v,1/std::max(std::sqrt(dot(v,v)),1e-6f));};
    const auto cross=[](XMFLOAT3 p,XMFLOAT3 q) {return XMFLOAT3{p.y*q.z-p.z*q.y,p.z*q.x-p.x*q.z,p.x*q.y-p.y*q.x};};
    XMFLOAT3 up{},level{},down{};
    const auto gather=[&](const Atmosphere& s,const XMFLOAT3& from_light,float amount) {
        const XMFLOAT3 axis=unit(light_norm(from_light)),side=unit(cross(std::fabs(axis.y)<.99f ? XMFLOAT3{0,1,0} : XMFLOAT3{1,0,0},axis)),other=cross(axis,side);
        constexpr int rings=10,around=8;
        constexpr float pi=std::numbers::pi_v<float>;
        for (int k=0;k<rings;++k) {
            const float from=pi*float(k*k)/float(rings*rings),to=pi*float((k+1)*(k+1))/float(rings*rings),angle=(from+to)/2;
            const float share=amount*2*pi*(std::cos(from)-std::cos(to))/float(around);
            for (int i=0;i<around;++i) {
                const float turn=(float(i)+(k&1 ? .5f : 0.f))*2*pi/float(around);
                const XMFLOAT3 d=unit(add(scale(axis,std::cos(angle)),scale(add(scale(side,std::cos(turn)),scale(other,std::sin(turn))),std::sin(angle))));
                const XMFLOAT3 light=scale(sky_radiance(s,from_light,d),share);
                if (d.y<=0) continue; // the ground, below
                up=add(up,scale(light,d.y/pi));
                level=add(level,scale(light,std::sqrt(std::max(0.f,1-d.y*d.y))/(pi*pi)));
            }
        }
    };
    gather(bare,e.sun_direction,1);
    // Second Life's one light turns from the sun to the moon at the horizon, and this light on the ground dropped to a
    // third at once, while the physical sky fades through twilight (physical_sky.hlsl, summary). It fades alike: the sun
    // just below the horizon gives way over 12 degrees to the moon, held to a few times the moonlit sky in thick haze.
    if (a.physical && bodies.sun.y<0) {
        const float s=std::clamp(1+bodies.sun.y/.208f,0.f,1.f),fade=s*s*(3-2*s),dusk=fade*fade;
        const auto luminance=[](XMFLOAT3 c) {return dot(c,XMFLOAT3{.2126f,.7152f,.0722f});};
        const XMFLOAT3 moon[2]{up,level};
        auto lit=bare; lit.sun_up=true; lit.glow_factor=1; lit.light_color=e.twilight_light=vec(sky.sunlight_color);
        up=level={};
        if (dusk>0) gather(lit,bodies.sun,1);
        const float most=(1-.035f/std::min(bodies.sun.y,-1e-5f))*luminance(moon[0]);
        e.twilight_sun=dusk*(moon_up ? std::min(1.f,most/std::max(luminance(up),1e-30f)) : 1.f); e.twilight_moon=1-dusk;
        up=add(scale(up,e.twilight_sun),scale(moon[0],e.twilight_moon)); level=add(scale(level,e.twilight_sun),scale(moon[1],e.twilight_moon));
    }
    // Below stands ground, three tenths white, in this light and the sun's or the moon's, as the captures have the real one.
    // Second Life's sky goes on there as full haze: by day brighter than any ground, and under the moon next to nothing,
    // where walls in the shade turned five times darker past the camera's probe.
    const XMFLOAT3 below=scale(add(scale(up,a.probe_ambiance),scale(e.irradiance_sun_color,std::max(e.sun_direction.y,0.f))),.3f);
    down=below; level=add(level,scale(below,.5f));
    // The gradient whose blur (scene.hlsl, gradient_light) gives just that light up, level and down.
    const XMFLOAT3 bend=scale(sub(scale(add(up,down),.5f),level),128.f/15),slope=scale(sub(up,down),.75f);
    const XMFLOAT3 horizon=sub(level,scale(bend,27.f/128)),middle=add(horizon,scale(bend,.5f));
    e.irradiance_sky[0]=horizon; e.irradiance_sky[1]=add(middle,slope); e.irradiance_sky[2]=sub(middle,slope);
    return e;
}
}
