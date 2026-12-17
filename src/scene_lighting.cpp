#include "scene_lighting.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace prism::lighting {
using namespace DirectX;
namespace {
bool finite(const XMFLOAT3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite(const XMFLOAT4& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z) && std::isfinite(v.w); }
XMFLOAT3 xyz(FXMVECTOR v) { XMFLOAT3 out; XMStoreFloat3(&out,v); return out; }
// Recorded Deterministic Midday 2 sun, render space.
constexpr XMFLOAT3 midday_sun{.36932260f,.87898405f,-.30164192f};
// Second Life direction at an azimuth counter-clockwise from east and an
// elevation above the horizon, converted to render space (x, z, -y).
XMFLOAT3 sky_direction(float azimuth_degrees,float elevation_degrees) {
    constexpr float radians=std::numbers::pi_v<float>/180;
    const float a=azimuth_degrees*radians,e=elevation_degrees*radians;
    return {std::cos(a)*std::cos(e),std::sin(e),-std::sin(a)*std::cos(e)};
}
// The moon sits opposite the sun, as legacy WindLight placed it.
SkyBodies opposed(XMFLOAT3 sun) { return {sun,{-sun.x,-sun.y,-sun.z}}; }
}
SkyBodies preset_bodies(Preset preset) {
    switch (preset) {
    case Preset::sunrise: return opposed(sky_direction(0,6));
    case Preset::sunset: return opposed(sky_direction(180,6));
    case Preset::midnight: return opposed(sky_direction(0,-50));
    case Preset::midday: break;
    }
    return opposed(midday_sun);
}
XMFLOAT3 light_direction(const SkyBodies& bodies) {
    if (bodies.sun.y>=0) return bodies.sun;
    if (bodies.moon.y>=0) return bodies.moon;
    return {0,-1,0};
}
SkyBodies from_second_life(const std::array<float,3>& sun,const std::array<float,3>& moon) {
    return {{sun[0],sun[2],-sun[1]},{moon[0],moon[2],-moon[1]}};
}
Environment light_environment(const SkyBodies& bodies) {
    auto environment=midday_environment();
    environment.sun_direction=light_direction(bodies);
    return environment;
}
Environment preset_environment(Preset preset) { return light_environment(preset_bodies(preset)); }
float rayleigh_sky(float sun_color,float sun_cos,float view_cos,float scatter_cos_squared,float optical_depth) {
    if (!std::isfinite(sun_color) || !std::isfinite(sun_cos) || !std::isfinite(view_cos) ||
        !std::isfinite(scatter_cos_squared) || !std::isfinite(optical_depth) || sun_color<0 ||
        sun_cos<=0 || sun_cos>1 || view_cos<=0 || view_cos>1 || scatter_cos_squared<0 ||
        scatter_cos_squared>1 || optical_depth<0) return 0;
    // Integrate direct light along the view ray. The incoming sun_color is
    // measured at the observer, so recover incident flux above each scatterer
    // while accounting for attenuation on the path back to the observer.
    const double ratio=1.-double(view_cos)/sun_cos;
    const double path=std::abs(ratio)<1e-6 ? double(optical_depth)/view_cos :
        -std::expm1(-double(optical_depth)*(1./view_cos-1./sun_cos))/ratio;
    const double phase=(3./16.)*(1.+scatter_cos_squared); // pi times the normalized Rayleigh phase
    const double radiance=double(sun_color)*phase*path;
    return std::isfinite(radiance) ? float(std::min(radiance,60000.)) : 0;
}
Environment midday_environment() {
    // Plane-parallel, single-Rayleigh-scattering estimate driven by the
    // recorded solar color, blue-density coefficients, density multiplier,
    // and 8 km exponential scale height. Horizon air mass is bounded at 20;
    // ground assumes a neutral 18% Lambertian reflector. This is not the
    // viewer's full atmosphere, multiple scattering, or default sky probe.
    constexpr XMFLOAT3 sun=midday_sun;
    constexpr XMFLOAT3 irradiance{1.74117994f,1.74117994f,1.92940998f};
    constexpr float density[]{.17919999f,.3696f,.9408f};
    constexpr float energy[]{irradiance.x,irradiance.y,irradiance.z};
    auto sky=[&](float mu,float phase_cos2) {
        float channel[3]{};
        for (unsigned i=0;i<3;++i) {
            const float optical=density[i]*.0001126f*8000.f;
            channel[i]=rayleigh_sky(energy[i],sun.y,mu,phase_cos2,optical);
        }
        return XMFLOAT3{channel[0],channel[1],channel[2]};
    };
    const auto horizon=sky(.05f,(1.f-sun.y*sun.y)*.5f);
    const auto zenith=sky(1.f,sun.y*sun.y);
    const float ground_scale=.18f*sun.y;
    return {sun,irradiance,horizon,zenith,{irradiance.x*ground_scale,irradiance.y*ground_scale,irradiance.z*ground_scale}};
}
std::vector<XMFLOAT2> integrate_ggx(unsigned dimension,unsigned samples) {
    if (!dimension || dimension>256 || !samples || samples>4096) return {};
    std::vector<XMFLOAT2> result(std::size_t(dimension)*dimension);
    const auto radical=[](unsigned value) {
        value=(value<<16)|(value>>16);
        value=((value&0x55555555u)<<1)|((value&0xaaaaaaaau)>>1);
        value=((value&0x33333333u)<<2)|((value&0xccccccccu)>>2);
        value=((value&0x0f0f0f0fu)<<4)|((value&0xf0f0f0f0u)>>4);
        value=((value&0x00ff00ffu)<<8)|((value&0xff00ff00u)>>8);
        return float(value)*2.3283064365386963e-10f;
    };
    for (unsigned y=0;y<dimension;++y) for (unsigned x=0;x<dimension;++x) {
        const float rough=(y+.5f)/dimension,nov=(x+.5f)/dimension;
        const float alpha=rough*rough,alpha2=alpha*alpha,vx=std::sqrt(std::max(0.f,1.f-nov*nov));
        const auto masking=[&](float ndot) { const float k=alpha*.5f;return ndot/(ndot*(1-k)+k); };
        const float random=std::sin(std::fmod(78.233f,3.14f))*43758.5453f;
        const float rotation=(random-std::floor(random))*.1f;
        double a=0,b=0;
        for (unsigned i=0;i<samples;++i) {
            const float u=float(i)/samples,v=radical(i),phi=2.f*std::numbers::pi_v<float>*u+rotation;
            const float nh=std::sqrt((1.f-v)/(1.f+(alpha2-1.f)*v));
            const float sh=std::sqrt(std::max(0.f,1.f-nh*nh));
            const float vh=std::max(0.f,vx*std::sin(phi)*sh+nov*nh);
            const float nl=2.f*vh*nh-nov;
            if (!(nl>0) || !(nh>0)) continue;
            const float visibility=masking(nov)*masking(nl)*vh/(nh*nov);
            const float fresnel=std::pow(1.f-vh,5.f);
            a+=(1.f-fresnel)*visibility; b+=fresnel*visibility;
        }
        result[std::size_t(y)*dimension+x]={float(a/samples),float(b/samples)};
    }
    return result;
}
std::optional<ProjectorFrame> projector_frame(const SceneLight& light) {
    const float fov=light.projector_params.x,focus=light.projector_params.y,ambiance=light.projector_params.z;
    if (!finite(light.position) || !finite(light.scale) || !finite(light.rotation) || !finite(light.projector_params) ||
        !std::isfinite(light.radius) || light.radius<=0 || light.scale.x<=.0001f || light.scale.y<=.0001f || light.scale.z<=.0001f ||
        fov<=.001f || fov>=std::numbers::pi_v<float>-.001f) return std::nullopt;
    auto q=XMLoadFloat4(&light.rotation); const float length=XMVectorGetX(XMVector4LengthSq(q));
    if (!(length>1e-12f) || !std::isfinite(length)) return std::nullopt;
    q=XMQuaternionNormalize(q);
    const auto right=XMVector3Rotate(XMVectorSet(1,0,0,0),q);
    const auto up=XMVector3Rotate(XMVectorSet(0,0,-1,0),q);
    const auto forward=XMVector3Rotate(XMVectorSet(0,-1,0,0),q);
    const float tangent=std::tan(fov*.5f),near_distance=(light.scale.z*.5f)/tangent;
    const float far_distance=light.radius*1.5f+near_distance-light.scale.y;
    if (!std::isfinite(tangent) || !std::isfinite(near_distance) || !std::isfinite(far_distance) ||
        tangent<=0 || near_distance<=0 || far_distance<=near_distance) return std::nullopt;
    const auto origin=XMVectorAdd(XMLoadFloat3(&light.position),XMVectorScale(forward,light.scale.y*.5f-near_distance));
    return ProjectorFrame{xyz(origin),xyz(right),xyz(up),xyz(forward),near_distance,far_distance,tangent,
                          light.scale.x/light.scale.z,focus,ambiance};
}
float probe_light_scale(float ambiance) {
    return std::isfinite(ambiance) && ambiance>max_probe_light_ambiance ? max_probe_light_ambiance/ambiance : 1.f;
}
std::optional<XMFLOAT2> project(const ProjectorFrame& frame,const XMFLOAT3& point) {
    if (!finite(point)) return std::nullopt;
    const auto delta=XMVectorSubtract(XMLoadFloat3(&point),XMLoadFloat3(&frame.origin));
    const auto dot=[&](const XMFLOAT3& axis) { return XMVectorGetX(XMVector3Dot(delta,XMLoadFloat3(&axis))); };
    const auto depth=dot(frame.forward);
    if (!std::isfinite(depth) || depth<frame.near_distance || depth>frame.far_distance) return std::nullopt;
    const auto x=dot(frame.right)/(depth*frame.tangent*frame.aspect),y=dot(frame.up)/(depth*frame.tangent);
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x)>1 || std::abs(y)>1) return std::nullopt;
    return XMFLOAT2{.5f+.5f*x,.5f-.5f*y};
}
bool sphere_visible(const XMFLOAT3& position,float radius,const XMFLOAT3& camera,float yaw,float pitch,float aspect,float far_distance,float roll) {
    if (!finite(position) || !finite(camera) || !std::isfinite(radius) || !std::isfinite(yaw) || !std::isfinite(pitch) ||
        !std::isfinite(aspect) || !std::isfinite(far_distance) || radius<0 || aspect<=0 || far_distance<=0) return false;
    const float sy=std::sin(yaw),cy=std::cos(yaw),sp=std::sin(pitch),cp=std::cos(pitch);
    const XMFLOAT3 delta{position.x-camera.x,position.y-camera.y,position.z-camera.z};
    const float depth=delta.x*sy*cp+delta.y*sp+delta.z*cy*cp;
    const float level=-delta.x*cy+delta.z*sy,upright=-delta.x*sy*sp+delta.y*cp-delta.z*cy*sp;
    const float sr=std::isfinite(roll) ? std::sin(roll) : 0.f,cr=std::isfinite(roll) ? std::cos(roll) : 1.f;
    const float horizontal=level*cr+upright*sr,vertical=upright*cr-level*sr;
    constexpr float tan_v=.57735026919f;
    const float tan_h=tan_v*aspect;
    return depth+radius>=.1f && depth-radius<=far_distance &&
           std::abs(horizontal)<=depth*tan_h+radius*std::sqrt(1+tan_h*tan_h) &&
           std::abs(vertical)<=depth*tan_v+radius*std::sqrt(1+tan_v*tan_v);
}
Selection select(std::span<const SceneLight> lights,const XMFLOAT3& camera,
                 const std::function<bool(std::uint64_t)>& texture_ready) {
    Selection result; std::vector<const SceneLight*> ordered; ordered.reserve(lights.size());
    if (!finite(camera)) { result.invalid=lights.size(); return result; }
    for (const auto& light:lights) {
        if (!finite(light.position) || !finite(light.color) || !std::isfinite(light.radius) ||
            !std::isfinite(light.falloff) || !std::isfinite(light.cutoff) || light.radius<0 || light.falloff<0 ||
            light.color.x<0 || light.color.y<0 || light.color.z<0) { ++result.invalid; continue; }
        if (light.radius==0 || (light.color.x==0 && light.color.y==0 && light.color.z==0)) { ++result.inactive; continue; }
        ++result.candidates; ordered.push_back(&light);
    }
    const auto distance=[&](const SceneLight* light) {
        const auto dx=light->position.x-camera.x,dy=light->position.y-camera.y,dz=light->position.z-camera.z;
        return std::max(0.f,std::sqrt(dx*dx+dy*dy+dz*dz)-light->radius*1.5f);
    };
    std::sort(ordered.begin(),ordered.end(),[&](const auto* a,const auto* b) {
        const auto da=distance(a),db=distance(b); return da==db ? a->id<b->id : da<db;
    });
    result.lights.reserve(std::min<std::size_t>(ordered.size(),max_lights));
    for (const auto* light:ordered) {
        if (result.lights.size()>=max_lights) { ++result.dropped; continue; }
        SelectedLight selected; selected.light=*light;
        if (light->projector) {
            selected.projector=projector_frame(*light);
            if (!selected.projector) { ++result.invalid; continue; }
            if (light->projector_texture==no_texture || !texture_ready || !texture_ready(light->projector_texture)) { ++result.missing_maps; continue; }
            auto found=std::find(result.maps.begin(),result.maps.end(),light->projector_texture);
            if (found==result.maps.end()) {
                if (result.maps.size()>=max_projector_maps) { ++result.dropped; continue; }
                result.maps.push_back(light->projector_texture); found=std::prev(result.maps.end());
            }
            selected.map=unsigned(found-result.maps.begin());
        }
        result.lights.push_back(std::move(selected));
    }
    return result;
}
}
