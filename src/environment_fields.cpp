#include "environment_fields.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <functional>

namespace prism::environment::fields {
namespace {
using G=Group;
using C=Control;

// A field and where its value lives. scalar: shown = stored*scale+offset. vector: a colour's three channels as stored,
// or a pad's two, each shown = stored*scale. The accessors only read when given a value through a const_cast.
template<class T> struct Row {
    Field field;
    float* (*scalar)(T&)=nullptr;
    float scale=1,offset=0;
    float* (*vector)(T&)=nullptr;
    Quat* (*rotation)(T&)=nullptr;
    Uuid* (*image)(T&)=nullptr;
    std::optional<float>* (*optional)(T&)=nullptr;
};
template<class T> constexpr Row<T> slider(Field f,float* (*at)(T&),float scale=1,float offset=0) { Row<T> r{f}; r.scalar=at; r.scale=scale; r.offset=offset; return r; }
template<class T> constexpr Row<T> channels(Field f,float* (*at)(T&),float scale=1) { Row<T> r{f}; r.vector=at; r.scale=scale; return r; }
constexpr Row<Sky> direction(Field f,Quat* (*at)(Sky&)) { Row<Sky> r{f}; r.rotation=at; return r; }
template<class T> constexpr Row<T> image(Field f,Uuid* (*at)(T&)) { Row<T> r{f}; r.image=at; return r; }

// The old viewer's fixed sky editor (Atmosphere & Lighting, Sun & Moon, Clouds) and Personal Lighting (personal):
// its ranges, steps, decimals and display conversions (llpaneleditsky.cpp, llfloaterenvironmentadjust.cpp). Its
// Density tab edits keys nothing draws, so it is left out.
constexpr Row<Sky> sky_rows[]={
    channels<Sky>({"ambient","Ambient",G::atmosphere,"Lighting",C::color,0,3,.01f,2,true},[](Sky& s){return s.ambient.data();}),
    [] {
        Row<Sky> r{{"probe_ambiance","Probe Ambiance",G::atmosphere,"Lighting",C::slider,0,10,.01f,2,true}};
        r.optional=[](Sky& s){return &s.reflection_probe_ambiance;}; return r;
    }(),
    // Reads "HDR Scale" once the sky has probe ambiance (label()).
    slider<Sky>({"gamma","Brightness",G::atmosphere,"Lighting",C::slider,0,20,.01f,2,true},[](Sky& s){return &s.gamma;}),
    channels<Sky>({"blue_horizon","Blue Horizon",G::atmosphere,"Sky",C::color,0,2,.01f,2,true},[](Sky& s){return s.blue_horizon.data();}),
    channels<Sky>({"blue_density","Blue Density",G::atmosphere,"Sky",C::color,0,2,.01f,2,true},[](Sky& s){return s.blue_density.data();}),
    slider<Sky>({"haze_horizon","Haze Horizon",G::atmosphere,"Haze",C::slider,0,5,.01f,2,true},[](Sky& s){return &s.haze_horizon;}),
    slider<Sky>({"haze_density","Haze Density",G::atmosphere,"Haze",C::slider,0,5,.01f,2,true},[](Sky& s){return &s.haze_density;}),
    // Shown x1000; the lowest it shows is the lowest Second Life keeps (0.0001 stored).
    slider<Sky>({"density_multiplier","Density Multiplier",G::atmosphere,"Haze",C::slider,.1f,2,.0001f,4},[](Sky& s){return &s.density_multiplier;},1000),
    slider<Sky>({"distance_multiplier","Distance Multiplier",G::atmosphere,"Haze",C::slider,.05f,1000,.01f,2},[](Sky& s){return &s.distance_multiplier;}),
    slider<Sky>({"max_altitude","Max Altitude",G::atmosphere,"Haze",C::slider,0,10000,.01f,2},[](Sky& s){return &s.max_y;}),
    slider<Sky>({"moisture_level","Moisture",G::atmosphere,"Rainbow & Halo",C::slider,0,1,.001f,3},[](Sky& s){return &s.moisture_level;}),
    slider<Sky>({"droplet_radius","Droplet Radius",G::atmosphere,"Rainbow & Halo",C::slider,5,1000,.01f,2},[](Sky& s){return &s.droplet_radius;}),
    slider<Sky>({"ice_level","Ice",G::atmosphere,"Rainbow & Halo",C::slider,0,1,.001f,3},[](Sky& s){return &s.ice_level;}),

    direction({"sun_position","Position",G::light,"Sun",C::direction,0,359.99f,.01f,2,true},[](Sky& s){return &s.sun_rotation;}),
    image<Sky>({"sun_image","Image",G::light,"Sun",C::texture},[](Sky& s){return &s.textures.sun;}),
    slider<Sky>({"sun_scale","Scale",G::light,"Sun",C::slider,.25f,20,.01f,2,true},[](Sky& s){return &s.sun_scale;}),
    // Also the moon's light.
    channels<Sky>({"sun_color","Color",G::light,"Sun",C::color,0,3,.01f,2,true},[](Sky& s){return s.sunlight_color.data();}),
    // glow.z shown /-5 (stored 10..-10); glow.x shown as 2 - x/20 (stored 40..0.2).
    slider<Sky>({"glow_focus","Glow Focus",G::light,"Sun",C::slider,-2,2,.01f,2,true},[](Sky& s){return &s.glow[2];},-.2f),
    slider<Sky>({"glow_size","Glow Size",G::light,"Sun",C::slider,0,1.99f,.01f,2,true},[](Sky& s){return &s.glow[0];},-.05f,2),
    direction({"moon_position","Position",G::light,"Moon",C::direction,0,359.99f,.01f,2,true},[](Sky& s){return &s.moon_rotation;}),
    image<Sky>({"moon_image","Image",G::light,"Moon",C::texture},[](Sky& s){return &s.textures.moon;}),
    slider<Sky>({"moon_scale","Scale",G::light,"Moon",C::slider,.25f,20,.01f,2},[](Sky& s){return &s.moon_scale;}),
    slider<Sky>({"moon_brightness","Brightness",G::light,"Moon",C::slider,0,1,.01f,2},[](Sky& s){return &s.moon_brightness;}),
    slider<Sky>({"star_brightness","Brightness",G::light,"Stars",C::slider,0,500,.01f,2,true},[](Sky& s){return &s.star_brightness;}),

    channels<Sky>({"cloud_color","Color",G::clouds,"Clouds",C::color,0,1,.01f,2,true},[](Sky& s){return s.cloud_color.data();}),
    slider<Sky>({"cloud_coverage","Coverage",G::clouds,"Clouds",C::slider,0,1,.01f,2,true},[](Sky& s){return &s.cloud_shadow;}),
    slider<Sky>({"cloud_scale","Scale",G::clouds,"Clouds",C::slider,.01f,3,.01f,2,true},[](Sky& s){return &s.cloud_scale;}),
    slider<Sky>({"cloud_variance","Variance",G::clouds,"Clouds",C::slider,0,1,.01f,2},[](Sky& s){return &s.cloud_variance;}),
    // The old pad stops at 30; this one covers what Second Life keeps (50).
    channels<Sky>({"cloud_scroll","Scroll",G::clouds,"Clouds",C::pad,-50,50,.01f,2,false,true},[](Sky& s){return s.cloud_scroll_rate.data();}),
    image<Sky>({"cloud_image","Image",G::clouds,"Clouds",C::texture,0,1,.01f,2,true},[](Sky& s){return &s.textures.cloud;}),
    slider<Sky>({"cloud_density_x","X",G::clouds,"Density",C::slider,0,1,.01f,2},[](Sky& s){return &s.cloud_pos_density1[0];}),
    slider<Sky>({"cloud_density_y","Y",G::clouds,"Density",C::slider,0,1,.01f,2},[](Sky& s){return &s.cloud_pos_density1[1];}),
    slider<Sky>({"cloud_density_d","Density",G::clouds,"Density",C::slider,0,3,.01f,2},[](Sky& s){return &s.cloud_pos_density1[2];}),
    slider<Sky>({"cloud_detail_x","X",G::clouds,"Detail",C::slider,0,1,.01f,2},[](Sky& s){return &s.cloud_pos_density2[0];}),
    slider<Sky>({"cloud_detail_y","Y",G::clouds,"Detail",C::slider,0,1,.01f,2},[](Sky& s){return &s.cloud_pos_density2[1];}),
    slider<Sky>({"cloud_detail_d","Detail",G::clouds,"Detail",C::slider,0,1,.01f,2},[](Sky& s){return &s.cloud_pos_density2[2];}),
};

// The old water editor (llpaneleditwater.cpp). Wave pads show the stored direction negated, so north and east read
// positive. Personal Lighting has only the normal map.
constexpr Row<Water> water_rows[]={
    channels<Water>({"fog_color","Color",G::water,"Fog",C::color,0,1,.01f,2},[](Water& w){return w.fog_color.data();}),
    slider<Water>({"fog_density","Density",G::water,"Fog",C::slider,.001f,100,.01f,2},[](Water& w){return &w.fog_density;}),
    slider<Water>({"underwater_fog","Underwater",G::water,"Fog",C::slider,0,20,.01f,2},[](Water& w){return &w.underwater_fog_mod;}),
    slider<Water>({"fresnel_scale","Fresnel Scale",G::water,"Reflection",C::slider,0,1,.01f,2},[](Water& w){return &w.fresnel_scale;}),
    slider<Water>({"fresnel_offset","Fresnel Offset",G::water,"Reflection",C::slider,0,1,.01f,2},[](Water& w){return &w.fresnel_offset;}),
    image<Water>({"normal_map","Normal Map",G::water,"Waves",C::texture,0,1,.01f,2,true},[](Water& w){return &w.textures.normal_map;}),
    channels<Water>({"wave1","Large Waves",G::water,"Waves",C::pad,-20,20,.01f,2},[](Water& w){return w.wave1_direction.data();},-1),
    channels<Water>({"wave2","Small Waves",G::water,"Waves",C::pad,-20,20,.01f,2},[](Water& w){return w.wave2_direction.data();},-1),
    slider<Water>({"wavelet_x","Wavelet X",G::water,"Waves",C::slider,0,10,.01f,2},[](Water& w){return &w.normal_scale[0];}),
    slider<Water>({"wavelet_y","Wavelet Y",G::water,"Waves",C::slider,0,10,.01f,2},[](Water& w){return &w.normal_scale[1];}),
    slider<Water>({"wavelet_z","Wavelet Z",G::water,"Waves",C::slider,0,10,.01f,2},[](Water& w){return &w.normal_scale[2];}),
    slider<Water>({"refraction_above","Refraction Above",G::water,"Refraction",C::slider,0,3,.01f,2},[](Water& w){return &w.scale_above;}),
    slider<Water>({"refraction_below","Refraction Below",G::water,"Refraction",C::slider,0,3,.01f,2},[](Water& w){return &w.scale_below;}),
    slider<Water>({"blur_multiplier","Blur",G::water,"Refraction",C::slider,0,.5f,.001f,3},[](Water& w){return &w.blur_multiplier;}),
};

template<class T,std::size_t N> constexpr std::array<Field,N> table(const Row<T> (&rows)[N]) {
    std::array<Field,N> out{}; for (std::size_t i=0;i<N;++i) out[i]=rows[i].field; return out;
}
constexpr auto sky_table=table(sky_rows);
constexpr auto water_table=table(water_rows);

// The row of a field from the table (found by address), or of one copied from it (found by id).
template<class T,std::size_t N> const Row<T>* row(const Field& f,const std::array<Field,N>& fields,const Row<T> (&rows)[N]) {
    const std::less<const Field*> before;
    if (!before(&f,fields.data()) && before(&f,fields.data()+N)) return &rows[&f-fields.data()];
    for (std::size_t i=0;i<N;++i) if (fields[i].id==f.id) return &rows[i];
    return nullptr;
}
float bound(const Field& f,float v) { return std::isfinite(v) ? std::clamp(v,f.min,f.max) : f.min; }

template<class T> Values read(const Row<T>* r,const T& value) {
    if (!r) return {};
    auto& v=const_cast<T&>(value);
    if (r->scalar) return {*r->scalar(v)*r->scale+r->offset,0,0};
    if (r->optional) return {r->optional(v)->value_or(0),0,0};
    if (r->vector) {
        const auto* c=r->vector(v);
        return r->field.control==Control::color ? Values{c[0],c[1],c[2]} : Values{c[0]*r->scale,c[1]*r->scale,0};
    }
    if (r->rotation) { const auto ae=azimuth_elevation(*r->rotation(v)); return {ae[0],ae[1],0}; }
    return {};
}
template<class T> void write(const Row<T>* r,T& value,const Values& in) {
    if (!r) return;
    const auto& f=r->field;
    if (r->scalar) *r->scalar(value)=(bound(f,in[0])-r->offset)/r->scale;
    else if (r->optional) *r->optional(value)=bound(f,in[0]);
    else if (r->vector) {
        auto* c=r->vector(value);
        if (f.control==Control::color) for (std::size_t i=0;i<3;++i) c[i]=bound(f,in[i]);
        else for (std::size_t i=0;i<2;++i) c[i]=bound(f,in[i])/r->scale;
    } else if (r->rotation) {
        // Azimuth wraps; elevation stops at the poles.
        float azimuth=std::isfinite(in[0]) ? std::fmod(in[0],360.f) : 0; if (azimuth<0) azimuth+=360;
        const float elevation=std::isfinite(in[1]) ? std::clamp(in[1],-90.f,90.f) : 0;
        *r->rotation(value)=from_azimuth_elevation(azimuth,elevation);
    }
}
}

std::span<const Field> sky_fields() { return sky_table; }
std::span<const Field> water_fields() { return water_table; }
const Field* find(std::string_view id) {
    for (const auto& f:sky_table) if (f.id==id) return &f;
    for (const auto& f:water_table) if (f.id==id) return &f;
    return nullptr;
}

Values get(const Field& f,const Sky& s) { return read(row(f,sky_table,sky_rows),s); }
void set(const Field& f,Sky& s,const Values& v) { write(row(f,sky_table,sky_rows),s,v); }
Values get(const Field& f,const Water& w) { return read(row(f,water_table,water_rows),w); }
void set(const Field& f,Water& w,const Values& v) { write(row(f,water_table,water_rows),w,v); }
Uuid texture(const Field& f,const Sky& s) {
    const auto* r=row(f,sky_table,sky_rows); return r && r->image ? *r->image(const_cast<Sky&>(s)) : Uuid{};
}
void set_texture(const Field& f,Sky& s,const Uuid& id) { if (const auto* r=row(f,sky_table,sky_rows); r && r->image) *r->image(s)=id; }
Uuid texture(const Field& f,const Water& w) {
    const auto* r=row(f,water_table,water_rows); return r && r->image ? *r->image(const_cast<Water&>(w)) : Uuid{};
}
void set_texture(const Field& f,Water& w,const Uuid& id) { if (const auto* r=row(f,water_table,water_rows); r && r->image) *r->image(w)=id; }

std::string_view label(const Field& f,const Sky& s) {
    // As the old viewer: with probe ambiance the sky is lit as HDR and gamma scales it.
    if (f.id=="gamma" && s.reflection_probe_ambiance.value_or(0)!=0) return "HDR Scale";
    return f.label;
}
std::string format(const Field& f,float value) {
    if (!std::isfinite(value)) value=0;
    std::array<char,64> text{};
    const auto [end,error]=std::to_chars(text.data(),text.data()+text.size(),value,std::chars_format::fixed,std::clamp(f.digits,0,6));
    if (error!=std::errc{}) return "0";
    std::string out(text.data(),end);
    if (out.starts_with('-') && out.find_first_not_of("-0.")==std::string::npos) out.erase(0,1); // "-0.00"
    return out;
}
}
