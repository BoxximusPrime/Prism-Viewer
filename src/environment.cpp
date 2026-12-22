#include "environment.h"
#include "session_xml.h"
#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <string_view>

namespace prism::environment {
namespace {
using llsd::Value;
constexpr float nan=std::numeric_limits<float>::quiet_NaN(); // "no bound" in a range

const Value::Map* map_of(const Value& v) { return std::get_if<Value::Map>(&v.data); }
const Value::Array* array_of(const Value& v) { return std::get_if<Value::Array>(&v.data); }
const Value* field(const Value::Map& m,std::string_view key) {
    const auto found=m.find(key);
    return found==m.end() || std::holds_alternative<std::monostate>(found->second.data) ? nullptr : &found->second;
}
std::optional<double> number(const Value& v) {
    if (const auto* i=std::get_if<std::int32_t>(&v.data)) return *i;
    if (const auto* d=std::get_if<double>(&v.data)) return std::isfinite(*d) ? std::optional(*d) : std::nullopt;
    return std::nullopt;
}
float number_or(const Value* v,float fallback) {
    if (!v) return fallback;
    if (const auto n=number(*v)) return float(*n);
    if (const auto* b=std::get_if<bool>(&v->data)) return *b ? 1.f : 0.f;
    return fallback;
}
std::optional<Uuid> uuid_of(const Value& v) {
    if (const auto* id=std::get_if<Uuid>(&v.data)) return *id;
    if (const auto* text=std::get_if<std::string>(&v.data)) return text->empty() ? std::optional(Uuid{}) : session::parse_uuid(*text);
    return std::nullopt;
}
float clamp(float v,float lo,float hi) {
    if (!std::isnan(lo) && v<lo) v=lo;
    if (!std::isnan(hi) && v>hi) v=hi;
    return v;
}
template<std::size_t N> void clamp(std::array<float,N>& v,std::array<float,N> lo,std::array<float,N> hi) {
    for (std::size_t i=0;i<N;++i) v[i]=clamp(v[i],lo[i],hi[i]);
}

// Reads one settings map the way Second Life's validator does: each key has a
// type and may be required. A missing optional key reads as zero, as LLSD's
// asReal does, unless a default is given.
class Reader {
public:
    explicit Reader(const Value::Map& m) : m_(m) {}
    bool ok=true;
    const Value* get(std::string_view key,bool required) {
        const auto* v=field(m_,key);
        if (!v && required) ok=false;
        return v;
    }
    float real(std::string_view key,bool required,float missing=0) {
        const auto* v=get(key,required); if (!v) return missing;
        const auto n=number(*v); if (!n) {ok=false; return missing;}
        return float(*n);
    }
    // Arrays: the first N entries; absent entries read as zero (LLColor3 from a short array).
    template<std::size_t N> std::array<float,N> vec(std::string_view key,bool required,std::array<float,N> missing={}) {
        const auto* v=get(key,required); if (!v) return missing;
        return vec_of<N>(*v);
    }
    template<std::size_t N> std::array<float,N> vec_of(const Value& v) {
        std::array<float,N> out{};
        const auto* a=array_of(v); if (!a) {ok=false; return out;}
        for (std::size_t i=0;i<N && i<a->size();++i) out[i]=number_or(&(*a)[i],0);
        return out;
    }
    Quat quat(std::string_view key,bool required) {
        const auto* v=get(key,required); if (!v) return {0,0,0,1};
        const auto* a=array_of(*v); if (!a || a->size()!=4) {ok=false; return {0,0,0,1};}
        Quat q{}; for (std::size_t i=0;i<4;++i) q[i]=number_or(&(*a)[i],0);
        return q;
    }
    Uuid uuid(std::string_view key,bool required) {
        const auto* v=get(key,required); if (!v) return {};
        const auto id=uuid_of(*v); if (!id) {ok=false; return {};}
        return *id;
    }
    void array(std::string_view key,bool required) { if (const auto* v=get(key,required); v && !array_of(*v)) ok=false; }
private:
    const Value::Map& m_;
};

Quat normalized(Quat q) {
    const float length=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    if (!std::isfinite(length) || length<1e-6f) return {0,0,0,1};
    for (auto& c:q) c/=length;
    return q;
}

void clamp_sky(Sky& s) {
    const Vec3 zero{0,0,0},one{1,1,1},three{3,3,3};
    clamp(s.cloud_color,zero,one);
    clamp(s.cloud_pos_density1,zero,{1,1,3});
    clamp(s.cloud_pos_density2,zero,one);
    s.cloud_scale=clamp(s.cloud_scale,.001f,3);
    clamp(s.cloud_scroll_rate,{-50,-50},{50,50});
    s.cloud_shadow=clamp(s.cloud_shadow,0,1);
    s.cloud_variance=clamp(s.cloud_variance,0,1);
    s.gamma=clamp(s.gamma,0,20);
    clamp(s.glow,{.2f,nan,-10},{40,nan,10});
    s.max_y=clamp(s.max_y,0,10000);
    s.moon_scale=clamp(s.moon_scale,.25f,20);
    s.moon_brightness=clamp(s.moon_brightness,0,1);
    s.star_brightness=clamp(s.star_brightness,0,500);
    clamp(s.sunlight_color,zero,three);
    s.sun_scale=clamp(s.sun_scale,.25f,20);
    s.moisture_level=clamp(s.moisture_level,0,1);
    s.droplet_radius=clamp(s.droplet_radius,5,1000);
    s.ice_level=clamp(s.ice_level,0,1);
    if (s.reflection_probe_ambiance) *s.reflection_probe_ambiance=clamp(*s.reflection_probe_ambiance,0,10);
    clamp(s.ambient,zero,three); clamp(s.blue_density,zero,three); clamp(s.blue_horizon,zero,three);
    s.haze_density=clamp(s.haze_density,0,5);
    s.haze_horizon=clamp(s.haze_horizon,0,5);
    s.density_multiplier=clamp(s.density_multiplier,.0001f,2);
    s.distance_multiplier=clamp(s.distance_multiplier,.0001f,1000);
    s.sun_rotation=normalized(s.sun_rotation);
    s.moon_rotation=normalized(s.moon_rotation);
}

void clamp_water(Water& w) {
    w.blur_multiplier=clamp(w.blur_multiplier,-.5f,.5f);
    clamp(w.fog_color,{0,0,0},{1,1,1});
    w.fog_density=clamp(w.fog_density,.001f,100);
    w.underwater_fog_mod=clamp(w.underwater_fog_mod,0,20);
    w.fresnel_offset=clamp(w.fresnel_offset,0,1);
    w.fresnel_scale=clamp(w.fresnel_scale,0,1);
    clamp(w.normal_scale,{0,0,0},{10,10,10});
    w.scale_above=clamp(w.scale_above,0,3);
    w.scale_below=clamp(w.scale_below,0,3);
    clamp(w.wave1_direction,{-20,-20},{20,20});
    clamp(w.wave2_direction,{-20,-20},{20,20});
}

// A settings name as Second Life keeps it: at most 63 bytes, not cut inside a UTF-8 sequence.
std::string truncated(std::string_view name) {
    if (name.size()<=63) return std::string(name);
    std::size_t size=63; while (size && (static_cast<unsigned char>(name[size])&0xc0)==0x80) --size;
    return std::string(name.substr(0,size));
}

template<class T> void sort_track(Track<T>& track) {
    std::stable_sort(track.begin(),track.end(),[](const auto& a,const auto& b){return a.position<b.position;});
    // A later keyframe at the same position replaces an earlier one, as a map insert would.
    Track<T> unique;
    for (auto& k:track) {
        if (!unique.empty() && unique.back().position==k.position) unique.back()=std::move(k);
        else unique.push_back(std::move(k));
    }
    track=std::move(unique);
}

float lerp(float a,float b,float t) { return a+(b-a)*t; }
template<std::size_t N> std::array<float,N> lerp(const std::array<float,N>& a,const std::array<float,N>& b,float t) {
    std::array<float,N> out{}; for (std::size_t i=0;i<N;++i) out[i]=lerp(a[i],b[i],t); return out;
}
Quat slerp(Quat a,Quat b,float t) {
    float cosine=a[0]*b[0]+a[1]*b[1]+a[2]*b[2]+a[3]*b[3];
    if (cosine<0) { for (auto& c:b) c=-c; cosine=-cosine; }
    float wa=1-t,wb=t;
    if (cosine<.9999f) {
        const float angle=std::acos(std::min(cosine,1.f)),s=std::sin(angle);
        wa=std::sin((1-t)*angle)/s; wb=std::sin(t*angle)/s;
    }
    return normalized({a[0]*wa+b[0]*wb,a[1]*wa+b[1]*wb,a[2]*wa+b[2]*wb,a[3]*wa+b[3]*wb});
}

template<class T> std::optional<T> sample(const Track<T>& track,float position) {
    if (track.empty()) return std::nullopt;
    if (track.size()==1) return *track.front().value;
    // The keyframe at or before the position and the one after it, both wrapping.
    const auto after=std::upper_bound(track.begin(),track.end(),position,[](float p,const auto& k){return p<k.position;});
    const auto& k1=after==track.end() ? track.front() : *after;
    const auto& k0=after==track.begin() ? track.back() : *(after-1);
    float span=k1.position-k0.position; if (span<=0) span+=1;
    const float p=position<k0.position ? position+1 : position;
    return blend(*k0.value,*k1.value,std::clamp((p-k0.position)/span,0.f,1.f));
}

std::string_view trim(std::string_view text) {
    while (!text.empty() && (text.front()==' ' || text.front()=='\t' || text.front()=='\r' || text.front()=='\n')) text.remove_prefix(1);
    return text;
}
}

// The sky Second Life builds when a legacy preset leaves a value out
// (LLSettingsSky::defaults at track position 0).
Sky default_sky() {
    Sky s;
    constexpr float degree=std::numbers::pi_v<float>/180;
    // defaults() passes its altitude and azimuth to the conversion swapped.
    s.sun_rotation=from_azimuth_altitude(0,80*degree);
    s.moon_rotation=from_azimuth_altitude(std::numbers::pi_v<float>*.125f,80*degree+std::numbers::pi_v<float>*.125f);
    s.textures.moon=*session::parse_uuid("d07f6eed-b96a-47cd-b51d-400ad4a1c428");
    s.textures.cloud=*session::parse_uuid("1dc1368f-e8fe-f02d-a08d-9d9f11c1af6b");
    s.textures.bloom=*session::parse_uuid("3c59f7fe-9dc8-47f9-8aaf-a9dd1fbc3bef");
    s.textures.rainbow=*session::parse_uuid("11b4c57c-56b3-04ed-1f82-2004363882e4");
    s.textures.halo=*session::parse_uuid("12149143-f599-91a7-77ac-b52a3c0f59cd");
    return s;
}
Water default_water() {
    Water w;
    w.textures.normal_map=*session::parse_uuid("822ded49-9a6c-f61c-cb89-6df54f42cdf4");
    w.textures.transparent=*session::parse_uuid("2bfd3884-7e27-69b9-ba3a-3e673f680004");
    return w;
}

void bound(Sky& sky) {clamp_sky(sky);}

Quat from_azimuth_altitude(float azimuth,float altitude) {
    const Vec3 dir{std::cos(azimuth)*std::cos(altitude),std::sin(azimuth)*std::cos(altitude),std::sin(altitude)};
    // axis = +X cross dir, angle = acos(+X . dir)
    Vec3 axis{0,-dir[2],dir[1]};
    const float length=std::sqrt(axis[1]*axis[1]+axis[2]*axis[2]);
    if (length<1e-6f) return dir[0]>=0 ? Quat{0,0,0,1} : Quat{0,0,1,0};
    for (auto& c:axis) c/=length;
    const float half=std::acos(std::clamp(dir[0],-1.f,1.f))/2,s=std::sin(half);
    return {axis[0]*s,axis[1]*s,axis[2]*s,std::cos(half)};
}

Vec3 rotate_x(const Quat& raw) {
    const auto q=normalized(raw);
    const float x=q[0],y=q[1],z=q[2],w=q[3];
    // q (1,0,0) q*
    return {1-2*(y*y+z*z),2*(x*y+w*z),2*(x*z-w*y)};
}
Vec3 sun_direction(const Sky& s) { return rotate_x(s.sun_rotation); }
Vec3 moon_direction(const Sky& s) { return rotate_x(s.moon_rotation); }

std::optional<llsd::Value> decode_llsd(std::span<const std::uint8_t> bytes) {
    constexpr std::size_t limit=4*1024*1024;
    if (bytes.empty() || bytes.size()>limit) return std::nullopt;
    std::string_view text(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    text=trim(text);
    // Settings assets are stored with a trailing NUL (a C string terminator); Second
    // Life's reader stops after the value and ignores it.
    while (!text.empty() && (text.back()=='\0' || text.back()==' ' || text.back()=='\t' || text.back()=='\r' || text.back()=='\n')) text.remove_suffix(1);
    const auto xml=[&](std::string_view body)->std::optional<llsd::Value> {
        auto value=session::parse_inventory_llsd(body);
        return value ? std::optional(from_session(*value)) : std::nullopt;
    };
    if (text.starts_with("<?")) {
        const auto end=text.find("?>"); if (end==std::string_view::npos) return std::nullopt;
        std::string header(text.substr(2,end-2));
        std::transform(header.begin(),header.end(),header.begin(),[](unsigned char c){return char(std::tolower(c));});
        auto body=text.substr(end+2);
        if (header.find("binary")!=std::string::npos) {
            if (!body.empty() && body.front()=='\n') body.remove_prefix(1);
            return llsd::parse_binary({reinterpret_cast<const std::uint8_t*>(body.data()),body.size()});
        }
        if (header.find("notation")!=std::string::npos) return llsd::parse_notation(trim(body),limit);
        if (header.find("xml")!=std::string::npos) return xml(text.substr(text.starts_with("<?xml") ? 0 : end+2));
        return std::nullopt;
    }
    if (text.starts_with("<llsd")) return xml(text);
    if (auto notation=llsd::parse_notation(text,limit)) return notation;
    return llsd::parse_binary({reinterpret_cast<const std::uint8_t*>(text.data()),text.size()});
}

llsd::Value from_session(const session::Value& in) {
    llsd::Value out;
    std::visit([&](const auto& v) {
        using T=std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T,std::int64_t>) out.data=std::int32_t(std::clamp<std::int64_t>(v,INT32_MIN,INT32_MAX));
        else if constexpr (std::is_same_v<T,session::Value::Array>) {
            llsd::Value::Array a; a.reserve(v.size()); for (const auto& e:v) a.push_back(from_session(e)); out.data=std::move(a);
        } else if constexpr (std::is_same_v<T,session::Value::Object>) {
            llsd::Value::Map m; for (const auto& [k,e]:v) m.emplace(k,from_session(e)); out.data=std::move(m);
        } else out.data=v;
    },in.data);
    return out;
}

namespace {
// The values of one settings map; the public readers keep the map as the value's source.
std::optional<Sky> sky_values(const llsd::Value& value) {
    const auto* m=map_of(value); if (!m) return std::nullopt;
    Reader r(*m); Sky s;
    s.textures.bloom=r.uuid("bloom_id",true);
    s.textures.rainbow=r.uuid("rainbow_id",false);
    s.textures.halo=r.uuid("halo_id",false);
    s.textures.cloud=r.uuid("cloud_id",false);
    s.textures.moon=r.uuid("moon_id",false);
    s.textures.sun=r.uuid("sun_id",false);
    s.cloud_color=r.vec<3>("cloud_color",true);
    s.cloud_pos_density1=r.vec<3>("cloud_pos_density1",true);
    s.cloud_pos_density2=r.vec<3>("cloud_pos_density2",true);
    s.cloud_scale=r.real("cloud_scale",true);
    s.cloud_scroll_rate=r.vec<2>("cloud_scroll_rate",true);
    s.cloud_shadow=r.real("cloud_shadow",true);
    s.cloud_variance=r.real("cloud_variance",false);
    r.real("dome_offset",false); r.real("dome_radius",false); // stored, never used (section 3.2)
    s.gamma=r.real("gamma",true);
    s.glow=r.vec<3>("glow",true);
    s.max_y=r.real("max_y",true);
    s.moon_rotation=r.quat("moon_rotation",true);
    s.moon_scale=r.real("moon_scale",false,1);
    s.moon_brightness=r.real("moon_brightness",false);
    s.star_brightness=r.real("star_brightness",true);
    s.sunlight_color=r.vec<3>("sunlight_color",true);
    s.sun_rotation=r.quat("sun_rotation",true);
    s.sun_scale=r.real("sun_scale",false,1);
    for (const auto* key:{"planet_radius","sky_bottom_radius","sky_top_radius","sun_arc_radians"}) r.real(key,true);
    s.moisture_level=r.real("moisture_level",false);
    s.droplet_radius=r.real("droplet_radius",false);
    s.ice_level=r.real("ice_level",false);
    if (const auto* v=r.get("reflection_probe_ambiance",false)) {
        if (const auto n=number(*v)) s.reflection_probe_ambiance=float(*n); else r.ok=false;
    }
    for (const auto* key:{"rayleigh_config","absorption_config","mie_config"}) r.array(key,true);
    // The haze values are read only from legacy_haze; validation strips them from the top level.
    if (const auto* haze=r.get("legacy_haze",false)) {
        const auto* h=map_of(*haze); if (!h) return std::nullopt;
        Reader hr(*h);
        s.ambient=hr.vec<3>("ambient",false,s.ambient);
        s.blue_density=hr.vec<3>("blue_density",false,s.blue_density);
        s.blue_horizon=hr.vec<3>("blue_horizon",false,s.blue_horizon);
        s.haze_density=hr.real("haze_density",false,s.haze_density);
        s.haze_horizon=hr.real("haze_horizon",false,s.haze_horizon);
        s.density_multiplier=hr.real("density_multiplier",false,s.density_multiplier);
        s.distance_multiplier=hr.real("distance_multiplier",false,s.distance_multiplier);
        if (!hr.ok) return std::nullopt;
    }
    if (!r.ok) return std::nullopt;
    clamp_sky(s);
    return s;
}

std::optional<Water> water_values(const llsd::Value& value) {
    const auto* m=map_of(value); if (!m) return std::nullopt;
    Reader r(*m); Water w;
    w.blur_multiplier=r.real("blur_multiplier",true);
    w.fog_color=r.vec<3>("water_fog_color",true);
    w.fog_density=r.real("water_fog_density",true);
    w.underwater_fog_mod=r.real("underwater_fog_mod",true);
    w.fresnel_offset=r.real("fresnel_offset",true);
    w.fresnel_scale=r.real("fresnel_scale",true);
    w.textures.normal_map=r.uuid("normal_map",true);
    w.normal_scale=r.vec<3>("normal_scale",true);
    w.scale_above=r.real("scale_above",true);
    w.scale_below=r.real("scale_below",true);
    w.wave1_direction=r.vec<2>("wave1_direction",true);
    w.wave2_direction=r.vec<2>("wave2_direction",true);
    w.textures.transparent=r.uuid("transparent_texture",false);
    if (!r.ok) return std::nullopt;
    clamp_water(w);
    return w;
}

std::optional<DayCycle> day_values(const llsd::Value& value) {
    const auto* m=map_of(value); if (!m) return std::nullopt;
    const auto* tracks_value=field(*m,"tracks");const auto* frames_value=field(*m,"frames");
    const auto* tracks=tracks_value ? array_of(*tracks_value) : nullptr;
    const auto* frames=frames_value ? map_of(*frames_value) : nullptr;
    if (!tracks || !frames) return std::nullopt;
    // Frames that fail validation are skipped; an unknown frame type rejects the day.
    std::map<std::string,std::shared_ptr<const Sky>,std::less<>> skies;
    std::map<std::string,std::shared_ptr<const Water>,std::less<>> waters;
    for (const auto& [name,frame]:*frames) {
        const auto* f=map_of(frame); const auto* type=f ? field(*f,"type") : nullptr;
        const auto* kind=type ? std::get_if<std::string>(&type->data) : nullptr;
        if (!kind) return std::nullopt;
        if (*kind=="sky") { if (auto sky=read_sky(frame)) skies.emplace(name,std::make_shared<const Sky>(std::move(*sky))); }
        else if (*kind=="water") { if (auto water=read_water(frame)) waters.emplace(name,std::make_shared<const Water>(std::move(*water))); }
        else return std::nullopt;
    }
    DayCycle day;
    if (const auto* name=field(*m,"name")) if (const auto* text=std::get_if<std::string>(&name->data)) day.name=truncated(*text);
    for (std::size_t t=0;t<tracks->size() && t<5;++t) {
        const auto* track=array_of((*tracks)[t]); if (!track) continue;
        for (std::size_t i=0;i<track->size() && i<56;++i) {
            const auto* entry=map_of((*track)[i]); if (!entry) continue;
            const auto* frame=field(*entry,"key_keyframe"); const auto* key=field(*entry,"key_name");
            const auto position=frame ? number(*frame) : std::nullopt;
            const auto* name=key ? std::get_if<std::string>(&key->data) : nullptr;
            if (!position || !name) continue;
            const float p=std::clamp(float(*position),0.f,1.f);
            if (t==0) { if (const auto w=waters.find(*name);w!=waters.end()) day.water.push_back({p,w->second}); }
            else if (const auto s=skies.find(*name);s!=skies.end()) day.skies[t-1].push_back({p,s->second});
        }
    }
    sort_track(day.water); for (auto& track:day.skies) sort_track(track);
    const bool has_sky=std::any_of(day.skies.begin(),day.skies.end(),[](const auto& t){return !t.empty();});
    if (day.water.empty() || !has_sky) return std::nullopt;
    return day;
}
}

std::optional<Sky> read_sky(const llsd::Value& value) {
    auto s=sky_values(value); if (s) s->source=std::make_shared<const llsd::Value>(value); return s;
}
std::optional<Water> read_water(const llsd::Value& value) {
    auto w=water_values(value); if (w) w->source=std::make_shared<const llsd::Value>(value); return w;
}
std::optional<DayCycle> read_day(const llsd::Value& value) {
    auto d=day_values(value); if (d) d->source=std::make_shared<const llsd::Value>(value); return d;
}

std::optional<Settings> read_settings(const llsd::Value& value) {
    const auto* m=map_of(value); const auto* type=m ? field(*m,"type") : nullptr;
    const auto* kind=type ? std::get_if<std::string>(&type->data) : nullptr;
    if (!kind) return std::nullopt;
    Settings out;
    if (*kind=="sky") { if (auto s=read_sky(value)) out.sky=std::make_shared<const Sky>(std::move(*s)); else return std::nullopt; }
    else if (*kind=="water") { if (auto w=read_water(value)) out.water=std::make_shared<const Water>(std::move(*w)); else return std::nullopt; }
    else if (*kind=="daycycle") { if (auto d=read_day(value)) out.day=std::make_shared<const DayCycle>(std::move(*d)); else return std::nullopt; }
    else return std::nullopt;
    if (const auto* name=field(*m,"name")) if (const auto* text=std::get_if<std::string>(&name->data)) out.name=truncated(*text);
    return out;
}
std::uint32_t settings_flags(const llsd::Value& settings) {
    const auto* m=map_of(settings); const auto* flags=m ? field(*m,"flags") : nullptr; const auto n=flags ? number(*flags) : std::nullopt;
    return n ? std::uint32_t(std::int32_t(std::clamp(*n,-2147483648.,2147483647.))) : 0;
}

std::optional<Sky> read_legacy_sky(const llsd::Value& value) {
    const auto* m=map_of(value); if (!m) return std::nullopt;
    Reader r(*m); Sky s=default_sky(); bool converted=false;
    // Most legacy scalars are four-element arrays; the value is element 0.
    const auto scalar=[&](std::string_view key,float& out) {
        const auto* v=field(*m,key); if (!v) return;
        if (const auto* a=array_of(*v); a && !a->empty()) out=number_or(&a->front(),out); else out=number_or(v,out);
        converted=true;
    };
    const auto color=[&](std::string_view key,Vec3& out) { if (const auto* v=field(*m,key)) { out=r.vec_of<3>(*v); converted=true; } };
    color("ambient",s.ambient); color("blue_density",s.blue_density); color("blue_horizon",s.blue_horizon);
    scalar("density_multiplier",s.density_multiplier); scalar("distance_multiplier",s.distance_multiplier);
    scalar("haze_density",s.haze_density); scalar("haze_horizon",s.haze_horizon);
    color("cloud_color",s.cloud_color); color("cloud_pos_density1",s.cloud_pos_density1); color("cloud_pos_density2",s.cloud_pos_density2);
    scalar("cloud_scale",s.cloud_scale);
    if (const auto* v=field(*m,"cloud_scroll_rate")) {
        auto rate=r.vec_of<2>(*v); rate[0]-=10; rate[1]-=10;
        if (const auto* e=field(*m,"enable_cloud_scroll")) if (const auto* a=array_of(*e)) {
            for (std::size_t i=0;i<2 && i<a->size();++i) if (number_or(&(*a)[i],1)==0) rate[i]=0;
        }
        s.cloud_scroll_rate=rate; converted=true;
    }
    scalar("cloud_shadow",s.cloud_shadow); scalar("gamma",s.gamma);
    color("glow",s.glow); scalar("max_y",s.max_y);
    if (const auto* v=field(*m,"star_brightness")) { s.star_brightness=number_or(v,0)*250; converted=true; }
    color("sunlight_color",s.sunlight_color);
    const auto* east=field(*m,"east_angle"); const auto* angle=field(*m,"sun_angle");
    if (east && angle) {
        // Legacy east angle is clockwise; the moon was diametrically opposite the sun.
        const float azimuth=-number_or(east,0),altitude=number_or(angle,0);
        s.sun_rotation=from_azimuth_altitude(azimuth,altitude);
        s.moon_rotation=from_azimuth_altitude(azimuth+std::numbers::pi_v<float>,-altitude);
        converted=true;
    }
    if (!r.ok || !converted) return std::nullopt;
    clamp_sky(s);
    return s;
}

std::optional<Water> read_legacy_water(const llsd::Value& value) {
    const auto* m=map_of(value); if (!m) return std::nullopt;
    Reader r(*m); Water w=default_water(); bool converted=false;
    const auto real=[&](std::string_view key,float& out) { if (const auto* v=field(*m,key)) { out=number_or(v,out); converted=true; } };
    real("blurMultiplier",w.blur_multiplier);
    if (const auto* v=field(*m,"waterFogColor")) { w.fog_color=r.vec_of<3>(*v); converted=true; }
    real("waterFogDensity",w.fog_density); real("underWaterFogMod",w.underwater_fog_mod);
    real("fresnelOffset",w.fresnel_offset); real("fresnelScale",w.fresnel_scale);
    if (const auto* v=field(*m,"normalMap")) { if (const auto id=uuid_of(*v)) w.textures.normal_map=*id; converted=true; }
    if (const auto* v=field(*m,"normScale")) { w.normal_scale=r.vec_of<3>(*v); converted=true; }
    real("scaleAbove",w.scale_above); real("scaleBelow",w.scale_below);
    if (const auto* v=field(*m,"wave1Dir")) { w.wave1_direction=r.vec_of<2>(*v); converted=true; }
    if (const auto* v=field(*m,"wave2Dir")) { w.wave2_direction=r.vec_of<2>(*v); converted=true; }
    if (!r.ok || !converted) return std::nullopt;
    clamp_water(w);
    return w;
}

std::optional<DayCycle> read_legacy_day(const llsd::Value& day_value,const llsd::Value& skies_value,const llsd::Value& water_value) {
    const auto* entries=array_of(day_value); const auto* skies=map_of(skies_value);
    if (!entries || !skies) return std::nullopt;
    DayCycle day; day.name="Region (legacy)";
    auto water=read_legacy_water(water_value); if (!water) return std::nullopt;
    day.water.push_back({0,std::make_shared<const Water>(std::move(*water))});
    std::map<std::string,std::shared_ptr<const Sky>,std::less<>> converted;
    for (const auto& [name,sky]:*skies) if (auto s=read_legacy_sky(sky)) converted.emplace(name,std::make_shared<const Sky>(std::move(*s)));
    for (std::size_t i=0;i<entries->size() && i<56;++i) {
        const auto* pair=array_of((*entries)[i]); if (!pair || pair->size()<2) continue;
        const auto position=number((*pair)[0]); const auto* name=std::get_if<std::string>(&(*pair)[1].data);
        if (!position || !name) continue;
        if (const auto s=converted.find(*name);s!=converted.end()) day.skies[0].push_back({std::clamp(float(*position),0.f,1.f),s->second});
    }
    sort_track(day.skies[0]);
    if (day.skies[0].empty()) return std::nullopt;
    return day;
}

bool usable(const DayCycle& day) { return !day.water.empty() && !day.skies[0].empty(); }

std::optional<RegionEnvironment> read_region_reply(const llsd::Value& environment) {
    const auto* m=map_of(environment); if (!m) return std::nullopt;
    const auto* cycle=field(*m,"day_cycle"); if (!cycle) return std::nullopt;
    auto day=read_day(*cycle); if (!day || !usable(*day)) return std::nullopt;
    RegionEnvironment out; out.day=std::move(*day);
    const auto integer=[&](std::string_view key,std::int32_t missing) {
        const auto* v=field(*m,key); const auto n=v ? number(*v) : std::nullopt;
        return n ? std::int32_t(std::clamp(*n,-2147483648.,2147483647.)) : missing;
    };
    out.day_length=integer("day_length",-1);
    out.day_offset=integer("day_offset",-1);
    out.parcel_id=integer("parcel_id",-1);
    bool is_default=true; if (const auto* v=field(*m,"is_default")) if (const auto* b=std::get_if<bool>(&v->data)) is_default=*b;
    out.version=integer("env_version",is_default ? -1 : -2);
    if (const auto* v=field(*m,"track_altitudes")) if (const auto* a=array_of(*v); a && a->size()>=3)
        for (std::size_t i=0;i<3;++i) out.altitudes[i]=number_or(&(*a)[i],out.altitudes[i]);
    if (const auto* v=field(*m,"day_names"); v && out.day.name.empty()) if (const auto* text=std::get_if<std::string>(&v->data)) out.day.name=*text;
    return out;
}

std::optional<RegionEnvironment> read_legacy_region_reply(const llsd::Value& reply) {
    const auto* a=array_of(reply); if (!a || a->size()<4 || !map_of((*a)[0])) return std::nullopt;
    auto day=read_legacy_day((*a)[1],(*a)[2],(*a)[3]); if (!day) return std::nullopt;
    RegionEnvironment out; out.day=std::move(*day); out.legacy=true;
    // Legacy regions have only the ground-level sky track.
    out.altitudes={10001,10002,10003};
    return out;
}

Sky blend(const Sky& a,const Sky& b,float t) {
    t=std::clamp(t,0.f,1.f);
    Sky r=a;
    r.sun_rotation=slerp(a.sun_rotation,b.sun_rotation,t);
    r.moon_rotation=slerp(a.moon_rotation,b.moon_rotation,t);
    r.sunlight_color=lerp(a.sunlight_color,b.sunlight_color,t);
    r.sun_scale=lerp(a.sun_scale,b.sun_scale,t); r.moon_scale=lerp(a.moon_scale,b.moon_scale,t);
    r.moon_brightness=lerp(a.moon_brightness,b.moon_brightness,t); r.star_brightness=lerp(a.star_brightness,b.star_brightness,t);
    r.ambient=lerp(a.ambient,b.ambient,t); r.blue_density=lerp(a.blue_density,b.blue_density,t); r.blue_horizon=lerp(a.blue_horizon,b.blue_horizon,t);
    r.haze_density=lerp(a.haze_density,b.haze_density,t); r.haze_horizon=lerp(a.haze_horizon,b.haze_horizon,t);
    r.density_multiplier=lerp(a.density_multiplier,b.density_multiplier,t); r.distance_multiplier=lerp(a.distance_multiplier,b.distance_multiplier,t);
    r.max_y=lerp(a.max_y,b.max_y,t); r.gamma=lerp(a.gamma,b.gamma,t); r.glow=lerp(a.glow,b.glow,t);
    r.cloud_color=lerp(a.cloud_color,b.cloud_color,t);
    r.cloud_pos_density1=lerp(a.cloud_pos_density1,b.cloud_pos_density1,t); r.cloud_pos_density2=lerp(a.cloud_pos_density2,b.cloud_pos_density2,t);
    r.cloud_scale=lerp(a.cloud_scale,b.cloud_scale,t); r.cloud_variance=lerp(a.cloud_variance,b.cloud_variance,t);
    r.cloud_scroll_rate=lerp(a.cloud_scroll_rate,b.cloud_scroll_rate,t);
    r.moisture_level=lerp(a.moisture_level,b.moisture_level,t); r.droplet_radius=lerp(a.droplet_radius,b.droplet_radius,t);
    r.ice_level=lerp(a.ice_level,b.ice_level,t);
    // Probe ambiance blends toward the destination; whether the sky counts as pre-PBR follows the destination.
    r.reflection_probe_ambiance=b.reflection_probe_ambiance ?
        std::optional(lerp(a.reflection_probe_ambiance.value_or(0),*b.reflection_probe_ambiance,t)) : std::nullopt;
    r.fading_probe_ambiance=b.reflection_probe_ambiance ? 0.f : lerp(a.reflection_probe_ambiance.value_or(a.fading_probe_ambiance),0.f,t);
    // Textures cross-fade rather than interpolate. Clouds fade in or out when one side has none.
    // (The old viewer interpolates cloud_shadow twice in the ordinary case; this does it once.)
    const bool from_cloud=a.textures.cloud!=Uuid{},to_cloud=b.textures.cloud!=Uuid{};
    r.next=b.textures;
    if (from_cloud && !to_cloud) { r.cloud_shadow=lerp(a.cloud_shadow,0,t); r.next.cloud=a.textures.cloud; }
    else if (!from_cloud && to_cloud) { r.cloud_shadow=lerp(0,b.cloud_shadow,t); r.textures.cloud=b.textures.cloud; }
    else r.cloud_shadow=lerp(a.cloud_shadow,b.cloud_shadow,t);
    r.texture_blend=t;
    return r;
}

Water blend(const Water& a,const Water& b,float t) {
    t=std::clamp(t,0.f,1.f);
    Water r=a;
    r.fog_color=lerp(a.fog_color,b.fog_color,t);
    r.fog_density=lerp(a.fog_density,b.fog_density,t); r.underwater_fog_mod=lerp(a.underwater_fog_mod,b.underwater_fog_mod,t);
    r.fresnel_scale=lerp(a.fresnel_scale,b.fresnel_scale,t); r.fresnel_offset=lerp(a.fresnel_offset,b.fresnel_offset,t);
    r.scale_above=lerp(a.scale_above,b.scale_above,t); r.scale_below=lerp(a.scale_below,b.scale_below,t);
    r.blur_multiplier=lerp(a.blur_multiplier,b.blur_multiplier,t);
    r.normal_scale=lerp(a.normal_scale,b.normal_scale,t);
    r.wave1_direction=lerp(a.wave1_direction,b.wave1_direction,t); r.wave2_direction=lerp(a.wave2_direction,b.wave2_direction,t);
    r.next=b.textures; r.texture_blend=t;
    return r;
}

float day_position(double unix_seconds,std::int32_t day_length,std::int32_t day_offset) {
    // A missing day length is stored as -1; Second Life's position then stays at 0.
    if (day_length<=0 || !std::isfinite(unix_seconds)) return 0;
    double position=std::fmod(unix_seconds+double(day_offset),double(day_length));
    if (position<0) position+=day_length;
    return std::clamp(float(position/day_length),0.f,1.f);
}

int sky_track(const Vec3& altitudes,float height) {
    const std::array<float,4> bounds{0,altitudes[0],altitudes[1],altitudes[2]};
    const auto found=std::find_if_not(bounds.begin(),bounds.end(),[&](float b){return height>b;});
    if (found==bounds.begin()) return 1;
    if (found==bounds.end()) return 4;
    return std::min(int(found-bounds.begin()),4);
}

std::optional<Sky> sample_sky(const DayCycle& day,float position,int track) {
    for (int t=std::clamp(track,1,4);t>=1;--t) if (!day.skies[t-1].empty()) return sample(day.skies[t-1],position);
    return std::nullopt;
}
std::optional<Water> sample_water(const DayCycle& day,float position) { return sample(day.water,position); }

namespace {
// Keys every sky carries that Prism does not keep (the unused advanced atmosphere, section 3.5, and the dome), as the
// default day's skies have them. A sky with no source map, or a source without them, takes these.
constexpr std::string_view sky_template=
    "{'absorption_config':[{'constant_term':r0,'exp_scale':r0,'exp_term':r0,'linear_term':r0,'width':r25000},"
    "{'constant_term':r1,'exp_scale':r0,'exp_term':r0,'linear_term':r0,'width':r0}],'dome_offset':r0.96,'dome_radius':r15000,"
    "'mie_config':[{'anisotropy':r0.8,'constant_term':r0,'exp_scale':r-0.000833333,'exp_term':r1,'linear_term':r0,'width':r0}],"
    "'planet_radius':r6360,'rayleigh_config':[{'constant_term':r0,'exp_scale':r-0.000125,'exp_term':r1,'linear_term':r0,'width':r0}],"
    "'sky_bottom_radius':r6360,'sky_top_radius':r6420,'sun_arc_radians':r0.00045}";
const Value::Map& sky_defaults() {
    static const Value::Map map=std::get<Value::Map>(llsd::parse_notation(sky_template)->data);
    return map;
}

void put(Value::Map& m,std::string_view key,Value value) { m.insert_or_assign(std::string(key),std::move(value)); }
void erase(Value::Map& m,std::string_view key) { if (const auto found=m.find(key);found!=m.end()) m.erase(found); }
Value real(float v) { return {double(v)}; }
Value text(std::string_view v) { return {std::string(v)}; }
// N reals. A longer array already there keeps its extra entries (the grid stores some colours with an alpha).
template<std::size_t N> void put(Value::Map& m,std::string_view key,const std::array<float,N>& v) {
    Value::Array a;
    if (const auto* old=field(m,key)) if (const auto* o=array_of(*old); o && o->size()>N) a=*o;
    a.resize(std::max(a.size(),N));
    for (std::size_t i=0;i<N;++i) a[i].data=double(v[i]);
    put(m,key,Value{std::move(a)});
}
// A UUID the session's XML reader left as a string.
void uuid_value(Value::Map& m,std::string_view key) {
    if (const auto found=m.find(key);found!=m.end()) if (const auto* s=std::get_if<std::string>(&found->second.data))
        if (const auto id=session::parse_uuid(*s)) found->second.data=*id;
}

void put_sky(Value::Map& m,const Sky& s) {
    put(m,"bloom_id",Value{s.textures.bloom}); put(m,"cloud_id",Value{s.textures.cloud}); put(m,"halo_id",Value{s.textures.halo});
    put(m,"moon_id",Value{s.textures.moon}); put(m,"rainbow_id",Value{s.textures.rainbow}); put(m,"sun_id",Value{s.textures.sun});
    put(m,"cloud_color",s.cloud_color); put(m,"cloud_pos_density1",s.cloud_pos_density1); put(m,"cloud_pos_density2",s.cloud_pos_density2);
    put(m,"cloud_scale",real(s.cloud_scale)); put(m,"cloud_scroll_rate",s.cloud_scroll_rate);
    put(m,"cloud_shadow",real(s.cloud_shadow)); put(m,"cloud_variance",real(s.cloud_variance));
    put(m,"gamma",real(s.gamma)); put(m,"glow",s.glow); put(m,"max_y",real(s.max_y));
    put(m,"moon_brightness",real(s.moon_brightness)); put(m,"moon_rotation",s.moon_rotation); put(m,"moon_scale",real(s.moon_scale));
    put(m,"star_brightness",real(s.star_brightness));
    put(m,"sun_rotation",s.sun_rotation); put(m,"sun_scale",real(s.sun_scale)); put(m,"sunlight_color",s.sunlight_color);
    put(m,"moisture_level",real(s.moisture_level)); put(m,"droplet_radius",real(s.droplet_radius)); put(m,"ice_level",real(s.ice_level));
    // Its absence marks a pre-PBR sky (section 16.5), so it is written only when the sky has one (sky_map sees to one made here).
    if (s.reflection_probe_ambiance) put(m,"reflection_probe_ambiance",real(*s.reflection_probe_ambiance));
    else erase(m,"reflection_probe_ambiance");
    // The haze values live only in legacy_haze; validation strips them from the top level (section 3.2).
    Value::Map haze;
    if (const auto* old=field(m,"legacy_haze")) if (const auto* h=map_of(*old)) haze=*h;
    put(haze,"ambient",s.ambient); put(haze,"blue_density",s.blue_density); put(haze,"blue_horizon",s.blue_horizon);
    put(haze,"density_multiplier",real(s.density_multiplier)); put(haze,"distance_multiplier",real(s.distance_multiplier));
    put(haze,"haze_density",real(s.haze_density)); put(haze,"haze_horizon",real(s.haze_horizon));
    put(m,"legacy_haze",Value{std::move(haze)});
}
void put_water(Value::Map& m,const Water& w) {
    put(m,"blur_multiplier",real(w.blur_multiplier)); put(m,"water_fog_color",w.fog_color); put(m,"water_fog_density",real(w.fog_density));
    put(m,"underwater_fog_mod",real(w.underwater_fog_mod)); put(m,"fresnel_offset",real(w.fresnel_offset)); put(m,"fresnel_scale",real(w.fresnel_scale));
    put(m,"normal_map",Value{w.textures.normal_map}); put(m,"normal_scale",w.normal_scale);
    put(m,"scale_above",real(w.scale_above)); put(m,"scale_below",real(w.scale_below));
    put(m,"wave1_direction",w.wave1_direction); put(m,"wave2_direction",w.wave2_direction);
    put(m,"transparent_texture",Value{w.textures.transparent});
}
// The keys a value owns, as text: two values that write the same are the same settings.
template<class T> std::string owned(const T& value,void (*put_value)(Value::Map&,const T&)) {
    Value::Map m; put_value(m,value); return llsd::format_notation(Value{std::move(m)});
}
// Second Life clears asset_id whenever a settings object is edited (section 2): kept only while the values still
// read the same as the map they came from.
template<class T> bool edited(const T& value,std::optional<T> (*read)(const Value&),void (*put_value)(Value::Map&,const T&)) {
    if (!value.source) return true;
    const auto original=read(*value.source);
    return !original || owned(*original,put_value)!=owned(value,put_value);
}
// What every sky and water map ends with. A day's frames go without name, id and hash, as the old viewer writes them.
void finish(Value::Map& m,std::string_view type,std::string_view name,bool changed,bool frame) {
    put(m,"type",text(type));
    if (frame) { erase(m,"name"); erase(m,"id"); erase(m,"hash"); }
    else put(m,"name",text(truncated(name)));
    // Written with every sky and water, 0 when no permission bit is set.
    const auto* flags=field(m,"flags"); const auto n=flags ? number(*flags) : std::nullopt;
    put(m,"flags",Value{std::int32_t(n ? std::clamp(*n,-2147483648.,2147483647.) : 0)});
    if (changed) { erase(m,"asset_id"); erase(m,"hash"); }
    uuid_value(m,"id"); uuid_value(m,"asset_id");
}
Value::Map start(const std::shared_ptr<const Value>& source) {
    if (source) if (const auto* m=map_of(*source)) return *m;
    return {};
}
// Whether a sky was made here: no map it was read from, or one that says so (write_sky, kept) with an undefined ambiance.
bool made_here(const Sky& s) {
    const auto* m=s.source ? map_of(*s.source) : nullptr; if (!m) return true;
    const auto found=m->find("reflection_probe_ambiance");
    return found!=m->end() && std::holds_alternative<std::monostate>(found->second.data);
}
Value::Map sky_map(const Sky& s,std::string_view name,bool frame,bool kept) {
    auto m=start(s.source);
    for (const auto& [key,value]:sky_defaults()) if (!field(m,key)) put(m,key,value);
    put_sky(m,s);
    if (!s.reflection_probe_ambiance && made_here(s)) put(m,"reflection_probe_ambiance",kept ? Value{} : real(0));
    finish(m,"sky",name,edited<Sky>(s,sky_values,put_sky),frame);
    return m;
}
Value::Map water_map(const Water& w,std::string_view name,bool frame) {
    auto m=start(w.source);
    put_water(m,w);
    finish(m,"water",name,edited<Water>(w,water_values,put_water),frame);
    return m;
}

// "tracks" and "frames" of a day (section 5). Frames are named by a hash of their text, as Second Life names them with
// numbers: the same object, or two that write the same, share one entry.
Value::Map day_content(const DayCycle& day,bool kept) {
    Value::Map frames; std::map<const void*,std::string> names;
    const auto name_of=[&](const void* object,auto write)->std::string {
        if (const auto found=names.find(object);found!=names.end()) return found->second;
        Value frame{write()}; const auto content=llsd::format_notation(frame);
        std::uint64_t hash=14695981039346656037ull; for (const unsigned char c:content) hash=(hash^c)*1099511628211ull;
        std::string name=std::to_string(hash);
        for (int i=2;;++i) {
            const auto found=frames.find(name);
            if (found==frames.end()) { frames.emplace(name,std::move(frame)); break; }
            if (llsd::format_notation(found->second)==content) break;
            name=std::to_string(hash)+"-"+std::to_string(i);
        }
        names.emplace(object,name);
        return name;
    };
    const auto key=[](float position,std::string name) {
        Value::Map k; put(k,"key_keyframe",real(std::clamp(position,0.f,1.f))); put(k,"key_name",text(name));
        return Value{std::move(k)};
    };
    Value::Array tracks(5,Value{Value::Array{}});
    auto& water=std::get<Value::Array>(tracks[0].data);
    for (const auto& k:day.water) if (k.value)
        water.push_back(key(k.position,name_of(k.value.get(),[&]{return water_map(*k.value,{},true);})));
    for (std::size_t t=0;t<day.skies.size();++t) {
        auto& track=std::get<Value::Array>(tracks[t+1].data);
        for (const auto& k:day.skies[t]) if (k.value)
            track.push_back(key(k.position,name_of(k.value.get(),[&]{return sky_map(*k.value,{},true,kept);})));
    }
    Value::Map out; put(out,"tracks",Value{std::move(tracks)}); put(out,"frames",Value{std::move(frames)});
    return out;
}
}

llsd::Value write_sky(const Sky& s,std::string_view name,bool kept) { return {sky_map(s,name,false,kept)}; }
llsd::Value write_water(const Water& w,std::string_view name) { return {water_map(w,name,false)}; }
llsd::Value write_day(const DayCycle& day,std::string_view name,bool kept) {
    auto m=start(day.source);
    auto content=day_content(day,kept);
    bool changed=true;
    if (day.source) if (const auto original=day_values(*day.source))
        changed=llsd::format_notation(Value{day_content(*original,kept)})!=llsd::format_notation(Value{content});
    for (auto& [key,value]:content) put(m,key,std::move(value));
    // A day carries no flags of its own (the old viewer writes none at this level).
    put(m,"type",text("daycycle")); put(m,"name",text(truncated(name)));
    if (changed) { erase(m,"asset_id"); erase(m,"hash"); }
    uuid_value(m,"id"); uuid_value(m,"asset_id");
    return {std::move(m)};
}
std::string format_asset(const llsd::Value& settings) {
    // The header, then the value, then the C string terminator the old viewer's upload sends with it.
    auto out="<? llsd/notation ?>\n"+llsd::format_notation(settings);
    out.push_back('\0');
    return out;
}

// The old viewer's Personal Lighting and sky editor (llfloaterenvironmentadjust.cpp, onSunAzimElevChanged, and
// LLVirtualTrackball::getAzimuthAndElevation). Azimuth runs clockwise seen from above: 0 east (+X), 90 south (-Y),
// 180 west, 270 north. Worked in doubles so the two round-trip to well under the controls' 0.01 degree.
Vec2 azimuth_elevation(const Quat& q) {
    constexpr double tiny=.00001,pi=std::numbers::pi;
    double length=0; for (const auto c:q) length+=double(c)*c;
    length=std::sqrt(length);
    if (!std::isfinite(length) || length<1e-6) return {0,0};
    const double x=q[0]/length,y=q[1]/length,z=q[2]/length,w=q[3]/length;
    // +X rotated by q: the body's direction.
    const double dx=1-2*(y*y+z*z),dy=2*(x*y+w*z),dz=2*(x*z-w*y);
    double azimuth;
    if (std::abs(dx)>=tiny || std::abs(dy)>=tiny) azimuth=std::atan2(dx,dy)-pi/2;
    // Straight up or down the old viewer shows 270. The rotated +Y axis still holds the azimuth the controls set, so
    // a body moved to the zenith keeps its azimuth instead of jumping.
    else azimuth=std::atan2(2*(x*y-w*z),1-2*(x*x+z*z));
    // 0 to 360, never -0, and never 360 once rounded to a float.
    float degrees=float(std::fmod(azimuth*180/pi+720,360.)); if (degrees>=360) degrees=0;
    return {degrees,float(std::asin(std::clamp(dz,-1.,1.))*180/pi)};
}
Quat from_azimuth_elevation(float azimuth,float elevation) {
    constexpr double degree=std::numbers::pi/180;
    const double az=double(azimuth)*degree; double el=double(std::clamp(elevation,-90.f,90.f))*degree;
    // The old viewer keeps a body off the exact horizon (F_APPROXIMATELY_ZERO).
    if (std::abs(el)<.00001) el=.00001;
    // Up by the elevation about Y, then clockwise by the azimuth about Z, composed as the old viewer does (its w
    // comes out negative; the rotation is the same).
    const double sa=std::sin(az/2),ca=std::cos(az/2),se=std::sin(el/2),ce=std::cos(el/2);
    return {float(sa*se),float(ca*se),float(sa*ce),float(-ca*ce)};
}
}
