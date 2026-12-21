#include "build_object.h"
#include "inventory.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace prism::build {
namespace {
using namespace session;
using Field=PropertyChange::Field;
std::string fixed(float value,int decimals) {
    char buffer[48];std::snprintf(buffer,sizeof buffer,"%.*f",decimals,value==0 ? 0.0 : double(value));return buffer;
}
void put_f32(std::vector<std::uint8_t>& out,float value) {
    const auto bits=std::bit_cast<std::uint32_t>(value);
    for(unsigned i=0;i<4;++i)out.push_back(std::uint8_t(bits>>(8*i)));
}
std::uint8_t byte_of(double value,double scale,double add=0) {return std::uint8_t(std::clamp(std::floor((value+add)*scale),0.0,255.0));}
float read_f32(const std::vector<std::uint8_t>& b,std::size_t at) {
    std::uint32_t v=0;for(unsigned i=0;i<4;++i)v|=std::uint32_t(b[at+i])<<(8*i);return std::bit_cast<float>(v);
}
constexpr float default_light_radius=10,default_light_falloff=.75f;
constexpr float default_projector_fov=1.5707964f;
constexpr const char* materials[]{"stone","metal","glass","wood","flesh","plastic","rubber","light"};

Step property_step(PropertyChange change,bool every_prim=false) {Step s;s.change=std::move(change);s.every_prim=every_prim;return s;}
Step flags_step(FlagsChange flags,bool every_prim=false) {Step s;s.flags=std::move(flags);s.every_prim=every_prim;return s;}
Step extra_step(std::uint16_t type,bool in_use,std::vector<std::uint8_t> data) {
    PropertyChange c;c.field=Field::extra_param;c.param_type=type;c.in_use=in_use;c.param_data=std::move(data);return property_step(std::move(c));
}
Step shape_step(const PrimShape& shape) {PropertyChange c;c.field=Field::shape;c.shape=shape;return property_step(std::move(c));}

bool is_mesh(const world::Shape& shape) {return shape.sculpt && (shape.sculpt_type&7)==sculpt_mesh_type;}

// The Texture tab's wire values, as the reference viewer packs them (LLPrimitive::packTEMessage, lltextureentry.h).
constexpr float pi=3.14159265358979f;
constexpr std::uint8_t bump_mask=0x1f,fullbright_bit=0x20,shiny_mask=0xc0,tex_gen_mask=0x06,tex_gen_planar=0x02;
constexpr const char* bump_names[]{"none","brightness","darkness","woodgrain","bark","bricks","checker","concrete","crustytile","cutstone","discs",
                                   "gravel","petridish","siding","stonetile","stucco","suction","weave"};
constexpr const char* shiny_names[]{"none","low","medium","high"};
constexpr const char* alpha_names[]{"none","blend","mask","emissive"};
constexpr char alpha_gradient[]="e97cf410-8e61-7005-ec06-629eba4cd1fb"; // IMG_ALPHA_GRAD: a face showing it hides water
constexpr char plywood[]="89556747-24cb-43ed-920b-47caed15465f";
float offset_of(std::int16_t raw) {return float(raw)/32767.f;}
float rotation_of(std::int16_t raw) {return float(raw)/32768.f*2*pi;}
std::int16_t raw_offset(float v) {return std::int16_t(std::lround(std::clamp(v,-1.f,1.f)*32767));}
std::int16_t raw_rotation(float radians) {
    if(!std::isfinite(radians))return 0;
    return std::int16_t(std::clamp(std::lround(std::fmod(radians,2*pi)/(2*pi)*32768),-32768l,32767l));
}
bool planar(const world::TextureFace& f) {return (f.media&tex_gen_mask)==tex_gen_planar;}
float repeats_of(float s,float t,std::uint32_t index,const std::array<float,3>& size) {
    const auto axes=face_axes(index);
    const float a=size[axes[0]]>0 ? s/size[axes[0]] : 0,b=size[axes[1]]>0 ? t/size[axes[1]] : 0;
    return std::max(a,b);
}
bool mapping_edit(const SurfaceEdit& e) {return e.scale_u || e.scale_v || e.offset_u || e.offset_v || e.rotation || e.repeats;}
// One layer's mapping (repeats as stored, offsets, rotation in radians) changed as the edit asks.
void edit_mapping(float& s,float& t,float& u,float& v,float& rotation,const SurfaceEdit& e,bool flat,std::uint32_t index,const std::array<float,3>& size) {
    // Planar faces are projected at twice the repeats they hold, so they hold half of what is typed.
    const float held=flat ? .5f : 1;
    if(e.scale_u)s=*e.scale_u*held;
    if(e.scale_v)t=*e.scale_v*held;
    if(e.offset_u)u=std::clamp(*e.offset_u,-1.f,1.f);
    if(e.offset_v)v=std::clamp(*e.offset_v,-1.f,1.f);
    if(e.rotation)rotation=*e.rotation*pi/180;
    if(e.repeats){const auto axes=face_axes(index);s=size[axes[0]]**e.repeats;t=size[axes[1]]**e.repeats;}
}
MapRows rows_of(float s,float t,float u,float v,float rotation,bool flat,std::uint32_t index,const std::array<float,3>& size,std::uint32_t mixed) {
    MapRows rows;const float shown=flat ? 2.f : 1.f;
    rows.scale_u=mixed&face_mixed_scale_u ? "" : fixed(s*shown,5);rows.scale_v=mixed&face_mixed_scale_v ? "" : fixed(t*shown,5);
    rows.offset_u=mixed&face_mixed_offset_u ? "" : fixed(u,5);rows.offset_v=mixed&face_mixed_offset_v ? "" : fixed(v,5);
    rows.rotation=mixed&face_mixed_rotation ? "" : fixed(rotation*180/pi,2);
    rows.repeats=mixed&face_mixed_repeats ? "" : fixed(repeats_of(s,t,index,size),1);
    return rows;
}
}

std::array<unsigned,2> face_axes(std::uint32_t face) {
    // By face index alone, for every prim type (the reference viewer's own note says it only fits boxes).
    switch(face) {
    case 0: return {0,1};
    case 1: case 3: return {0,2};
    case 2: case 4: return {1,2};
    default: return {0,1};
    }
}
std::uint32_t face_differences(const world::TextureFace& f,std::uint32_t index,const std::array<float,3>& size,
                               const world::TextureFace& a,std::uint32_t first,const std::array<float,3>& first_size) {
    std::uint32_t out=0;
    if(f.glow!=a.glow)out|=face_mixed_glow;
    if((f.bump^a.bump)&fullbright_bit)out|=face_mixed_fullbright;
    if((f.bump^a.bump)&bump_mask)out|=face_mixed_bump;
    if((f.bump^a.bump)&shiny_mask)out|=face_mixed_shiny;
    if((f.media^a.media)&tex_gen_mask)out|=face_mixed_tex_gen;
    if(f.scale_s!=a.scale_s)out|=face_mixed_scale_u;
    if(f.scale_t!=a.scale_t)out|=face_mixed_scale_v;
    if(f.offset_s!=a.offset_s)out|=face_mixed_offset_u;
    if(f.offset_t!=a.offset_t)out|=face_mixed_offset_v;
    if(f.rotation!=a.rotation)out|=face_mixed_rotation;
    if(f.material!=a.material)out|=face_mixed_material;
    if(std::abs(repeats_of(f.scale_s,f.scale_t,index,size)-repeats_of(a.scale_s,a.scale_t,first,first_size))>1e-4f)out|=face_mixed_repeats;
    return out;
}
bool planar_mapping(const world::TextureFace& f) {return planar(f);}
std::vector<StretchedFace> stretch_entry(world::TextureEntry& entry,std::uint32_t faces,const Vec3& before,const Vec3& after,bool stretch) {
    std::vector<StretchedFace> out;
    for(unsigned i=0;i<3;++i)if(!(before[i]>0) || !(after[i]>0) || !std::isfinite(before[i]) || !std::isfinite(after[i]))return out;
    const auto count=std::max<std::uint32_t>({faces,std::uint32_t(entry.faces.size()),1u});
    for(std::uint32_t index=0;index<count;++index) {
        if(planar(entry.face(index))!=stretch)continue;
        const auto axes=face_axes(index);
        const float s=stretch ? before[axes[0]]/after[axes[0]] : after[axes[0]]/before[axes[0]];
        const float t=stretch ? before[axes[1]]/after[axes[1]] : after[axes[1]]/before[axes[1]];
        if(std::abs(s-1)<1e-4f && std::abs(t-1)<1e-4f)continue;
        auto& face=world::own_face(entry,index);face.scale_s*=s;face.scale_t*=t;
        out.push_back({index,s,t});
    }
    return out;
}
FaceMapping face_mapping(const world::TextureFace& f) {return {f.scale_s,f.scale_t,offset_of(f.offset_s),offset_of(f.offset_t),rotation_of(f.rotation)};}
SurfaceEdit aligned_edit(const FaceMapping& m,bool all_layers) {
    // As shown, a planar face's repeats are twice what it holds.
    SurfaceEdit e;e.all_layers=all_layers;
    e.scale_u=m.scale_s*2;e.scale_v=m.scale_t*2;e.offset_u=m.offset_s;e.offset_v=m.offset_t;e.rotation=m.rotation*180/pi;
    return e;
}
namespace {
Vec3 cross3(const Vec3& a,const Vec3& b) {return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};}
float dot3(const Vec3& a,const Vec3& b) {return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];}
Quat about(const Vec3& axis,float angle) {const float s=std::sin(angle/2);return {axis[0]*s,axis[1]*s,axis[2]*s,std::cos(angle/2)};}
// The rotation taking the X, Y and Z axes to these (orthonormal) axes.
Quat from_axes(const Vec3& x,const Vec3& y,const Vec3& z) {
    const float trace=x[0]+y[1]+z[2];Quat q;
    if(trace>0){const float s=std::sqrt(trace+1)*2;q={(y[2]-z[1])/s,(z[0]-x[2])/s,(x[1]-y[0])/s,s/4};}
    else if(x[0]>y[1] && x[0]>z[2]){const float s=std::sqrt(1+x[0]-y[1]-z[2])*2;q={s/4,(y[0]+x[1])/s,(z[0]+x[2])/s,(y[2]-z[1])/s};}
    else if(y[1]>z[2]){const float s=std::sqrt(1+y[1]-x[0]-z[2])*2;q={(y[0]+x[1])/s,s/4,(z[1]+y[2])/s,(z[0]-x[2])/s};}
    else {const float s=std::sqrt(1+z[2]-x[0]-y[1])*2;q={(z[0]+x[2])/s,(z[1]+y[2])/s,s/4,(x[1]-y[0])/s};}
    const float l=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
    for(auto& c:q)c/=l;
    return q;
}
}
PlanarFace planar_face(const Vec3& n,const Vec3& b,const Quat& rotation,const Vec3& position) {
    // planarProjection's axes for this normal, and where the face's binormal lands in its coordinates (less the half
    // xform adds): its length is the face's scale, its direction how far the face's own frame is turned.
    const Vec3 axis_b=std::abs(n[0])>=.5f ? Vec3{0,n[0]<0 ? -1.f : 1.f,0} : Vec3{n[1]>0 ? -1.f : 1.f,0,0};
    const auto axis_t=cross3(axis_b,n);
    const float u=2*dot3(axis_b,b),v=-2*dot3(axis_t,b);
    PlanarFace out;out.position=position;out.scale=std::hypot(u,v);
    if(out.scale<1e-6f)return out;
    float angle=std::acos(std::clamp(v/out.scale,-1.f,1.f));
    if(u<0)angle=-angle;
    const auto turned=rotate(about(n,angle),b);
    out.rotation=multiply(rotation,from_axes(cross3(turned,n),turned,n));
    return out;
}
std::optional<FaceMapping> aligned_planar(const PlanarFace& reference,const FaceMapping& m,const PlanarFace& face) {
    if(reference.scale<1e-6f || face.scale<1e-6f)return std::nullopt;
    // The reference's texture turned as it lies, and that seen from this face.
    const auto texture=multiply(reference.rotation,about({0,0,1},m.rotation));
    const auto seen=multiply(conjugate(face.rotation),texture);
    FaceMapping out;out.rotation=euler(seen)[2];
    Vec3 apart;for(unsigned i=0;i<3;++i)apart[i]=face.position[i]-reference.position[i];
    const auto along=rotate(conjugate(texture),apart);
    const float s=m.scale_s*reference.scale,t=m.scale_t*reference.scale;
    out.offset_s=m.offset_s+along[0]*s;out.offset_t=m.offset_t+along[1]*t;
    out.offset_s-=std::trunc(out.offset_s);out.offset_t-=std::trunc(out.offset_t);
    out.scale_s=s/face.scale;out.scale_t=t/face.scale;
    if(!std::isfinite(out.offset_s) || !std::isfinite(out.offset_t) || !std::isfinite(out.scale_s) || !std::isfinite(out.scale_t) || !std::isfinite(out.rotation))return std::nullopt;
    return out;
}
bool hides_water(const world::TextureFace& face,const std::optional<legacy::Material>& material) {
    if(face.texture!=parse_uuid(alpha_gradient).value_or(Uuid{}) || face.color[3]!=255)return false;
    return !material || (!material->normal.image && !material->specular.image && material->alpha_mode==1);
}

PrimShape prim_shape(const world::Shape& s) {
    PrimShape p;
    p.path_curve=s.path;p.profile_curve=s.profile;p.path_begin=s.path_begin;p.path_end=s.path_end;p.profile_begin=s.profile_begin;p.profile_end=s.profile_end;
    p.hollow=s.hollow;p.path_scale_x=s.scale_x;p.path_scale_y=s.scale_y;p.path_shear_x=std::uint8_t(s.shear_x);p.path_shear_y=std::uint8_t(s.shear_y);
    p.twist=s.twist;p.twist_begin=s.twist_begin;p.radius_offset=s.radius;p.taper_x=s.taper_x;p.taper_y=s.taper_y;p.revolutions=s.revolutions;p.skew=s.skew;
    return p;
}

float srgb_from_linear(float v) {
    v=std::clamp(v,0.f,1.f);
    return v<.0031308f ? 12.92f*v : 1.055f*std::pow(v,1/2.4f)-.055f;
}
float linear_from_srgb(float v) {
    v=std::clamp(v,0.f,1.f);
    return v<.04045f ? v/12.92f : std::pow((v+.055f)/1.055f,2.4f);
}
std::string hex_color(const std::array<float,3>& c) {
    char buffer[16];
    std::snprintf(buffer,sizeof buffer,"#%02x%02x%02x",unsigned(std::lround(std::clamp(c[0],0.f,1.f)*255)),unsigned(std::lround(std::clamp(c[1],0.f,1.f)*255)),unsigned(std::lround(std::clamp(c[2],0.f,1.f)*255)));
    return buffer;
}
std::optional<std::array<float,3>> parse_hex_color(const std::string& text) {
    std::string digits=text;
    if(!digits.empty() && digits[0]=='#')digits.erase(0,1);
    if(digits.size()!=6 || !std::all_of(digits.begin(),digits.end(),[](unsigned char c){return std::isxdigit(c)!=0;}))return std::nullopt;
    const auto channel=[&](unsigned at){return float(std::stoi(digits.substr(at,2),nullptr,16))/255.f;};
    return std::array<float,3>{channel(0),channel(2),channel(4)};
}

std::vector<std::uint8_t> flexible_block(float softness,float tension,float drag,float gravity,float wind,const std::array<float,3>& force) {
    const int soft=int(std::clamp(std::lround(softness),0L,3L));
    std::vector<std::uint8_t> out;
    out.push_back(std::uint8_t(byte_of(std::clamp(tension,0.f,10.f),10.01)|((soft&2)<<6)));
    out.push_back(std::uint8_t(byte_of(std::clamp(drag,0.f,10.f),10.01)|((soft&1)<<7)));
    out.push_back(byte_of(std::clamp(gravity,-10.f,10.f),10.01,10));
    out.push_back(byte_of(std::clamp(wind,0.f,10.f),10.01));
    for(const float v:force)put_f32(out,std::isfinite(v) ? v : 0.f);
    return out;
}
std::vector<std::uint8_t> light_block(const std::array<std::uint8_t,4>& rgba,float radius,float cutoff,float falloff) {
    std::vector<std::uint8_t> out(rgba.begin(),rgba.end());
    put_f32(out,std::clamp(radius,0.f,20.f));put_f32(out,std::clamp(cutoff,0.f,180.f));put_f32(out,std::clamp(falloff,0.f,2.f));
    return out;
}
std::vector<std::uint8_t> projector_block(const Uuid& texture,float fov,float focus,float ambiance) {
    std::vector<std::uint8_t> out(texture.begin(),texture.end());
    put_f32(out,std::clamp(fov,0.f,3.f));put_f32(out,std::clamp(focus,-20.f,20.f));put_f32(out,std::clamp(ambiance,0.f,1.f));
    return out;
}
std::vector<std::uint8_t> probe_block(float ambiance,float clip,std::uint8_t flags) {
    std::vector<std::uint8_t> out;
    put_f32(out,std::clamp(ambiance,0.f,100.f));put_f32(out,std::clamp(clip,0.f,1024.f));out.push_back(flags);
    return out;
}
std::vector<std::uint8_t> sculpt_block(const Uuid& texture,std::uint8_t type) {
    std::vector<std::uint8_t> out(texture.begin(),texture.end());out.push_back(type);return out;
}
std::vector<std::uint8_t> animated_mesh_block(bool on) {return {std::uint8_t(on ? 1 : 0),0,0,0};}

ObjectModel describe_object(const ObjectState& s) {
    ObjectModel m;
    if(!s.present)return m;
    m.present=true;
    const bool modify=(s.flags&world::object_modify_flag)!=0;
    const bool mesh=is_mesh(s.shape),flexible=s.shape.flexible;
    const bool permanent=(s.flags&world::object_permanent_flag)!=0;
    // Flags: lock needs ownership; the rest need modify rights and are refused for what the simulator forbids.
    m.locked={s.properties && !(s.properties->owner_mask&permission_move),s.self_owned && s.properties};
    m.physical={(s.flags&world::object_use_physics_flag)!=0,modify && !flexible && !permanent};
    m.temporary={(s.flags&world::object_temporary_flag)!=0,modify && !permanent};
    m.phantom={(s.flags&world::object_phantom_flag)!=0,modify && !flexible && !(s.flags&world::object_character_flag) && !(s.flags&world::object_volume_detect_flag)};
    // Physics and material.
    m.physics_enabled=modify && s.physics;
    m.material_enabled=modify;
    if(s.physics) {
        m.physics_shape=s.physics->shape_type==1 ? "none" : s.physics->shape_type==2 ? "hull" : "prim";
        m.gravity=fixed(s.physics->gravity,3);m.friction=fixed(s.physics->friction,3);m.density=fixed(s.physics->density,1);m.restitution=fixed(s.physics->restitution,3);
    }
    m.material=materials[std::min<unsigned>(s.material&0x0f,7)];
    // Flexible path.
    m.flexible={flexible,modify && (flexible || s.shape.path==0x10 || s.shape.path==0x80) && !mesh};
    m.flexible_values_enabled=modify && flexible;
    if(s.flexible) {
        const auto& f=*s.flexible;
        m.softness=std::to_string(((f.tension>>6)&2)|((f.drag>>7)&1));
        m.flex_tension=fixed((f.tension&0x7f)/10.f,1);m.flex_drag=fixed((f.drag&0x7f)/10.f,1);
        m.flex_gravity=fixed(f.gravity/10.f-10.f,1);m.flex_wind=fixed(f.wind/10.f,1);
        m.flex_force_x=fixed(f.force[0],3);m.flex_force_y=fixed(f.force[1],3);m.flex_force_z=fixed(f.force[2],3);
    }
    // Light and projector.
    m.light={s.light.has_value(),modify};
    m.light_values_enabled=modify && s.light;
    if(s.light) {
        const auto& l=*s.light;
        m.light_color=hex_color({srgb_from_linear(l.color[0]/255.f),srgb_from_linear(l.color[1]/255.f),srgb_from_linear(l.color[2]/255.f)});
        m.light_intensity=fixed(l.color[3]/255.f,3);m.light_radius=fixed(l.radius,3);m.light_falloff=fixed(l.falloff,3);
    } else {m.light_intensity="1.000";m.light_radius=fixed(default_light_radius,3);m.light_falloff=fixed(default_light_falloff,3);}
    m.fov=fixed(default_projector_fov,3);
    if(s.projector) {
        m.projector_texture=s.projector->texture==Uuid{} ? "None" : inventory_uuid(s.projector->texture);
        m.fov=fixed(s.projector->params[0],3);m.focus=fixed(s.projector->params[1],3);m.ambiance=fixed(s.projector->params[2],3);
    }
    // Reflection probe.
    m.probe={s.probe.has_value(),modify && !mesh};
    if(s.probe) {
        const auto flags=s.probe->flags;
        const bool mirror=(flags&4)!=0,dynamic=(flags&2)!=0;
        m.probe_values_enabled=modify && !mirror;m.probe_volume_enabled=modify && !mirror;
        m.probe_volume=(flags&1) ? "box" : "sphere";
        m.probe_update=mirror ? (dynamic ? "mirror-everything" : "mirror-environment") : dynamic ? "dynamic" : "static";
        m.probe_ambiance=fixed(s.probe->ambiance,3);m.probe_clip=fixed(s.probe->near_clip,3);
    }
    m.animesh={s.shape.animated,modify && mesh};
    // Shape.
    const auto wire=prim_shape(s.shape);
    const auto base=detect_base_shape(wire,s.shape.sculpt,s.shape.sculpt_type);
    m.base=base_shape_name(base);m.mesh=mesh;
    m.shape_enabled=modify && !mesh;
    m.shape=shape_to_ui(wire,base);
    if(s.shape.sculpt) {
        const auto type=std::uint8_t(s.shape.sculpt_type&7);
        m.sculpt_stitch=type==2 ? "torus" : type==4 ? "cylinder" : type==1 ? "sphere" : "plane";
        m.sculpt_mirror={(s.shape.sculpt_type&sculpt_mirror)!=0,modify && !mesh};
        m.sculpt_invert={(s.shape.sculpt_type&sculpt_invert)!=0,modify && !mesh};
        m.sculpt_texture=s.asset_id==Uuid{} ? "None" : inventory_uuid(s.asset_id);
    }
    // Textures: faces with media on them are left alone (their media would be lost), so are those without modify rights.
    // As in the reference viewer, a face that hides water shows nothing else to change, and one with a PBR material
    // keeps its colour, diffuse texture and legacy material (the PBR material draws instead).
    const bool water=s.hide_water && !(s.face_mixed&face_mixed_hide_water);
    const bool pbr=s.pbr!=Uuid{} || s.pbr_mixed;
    const bool editable=modify && s.diffuse_known && !water;
    m.texture_enabled=editable && !pbr;
    if(s.diffuse_known)m.diffuse_texture=!s.diffuse ? "Several" : *s.diffuse==Uuid{} ? "None" : inventory_uuid(*s.diffuse);
    // Face colours are stored sRGB, as shown; transparency is what alpha leaves.
    const auto& c=s.face_color;
    m.face_color=hex_color({c[0]/255.f,c[1]/255.f,c[2]/255.f});m.color_mixed=s.color_mixed;
    m.transparency=s.alpha_mixed ? "" : std::to_string(std::lround((255-c[3])*100/255.0));
    // The rest of the tab, from the first face.
    const auto& f=s.face;const auto mixed=[&](std::uint32_t bit){return (s.face_mixed&bit)!=0;};
    m.faces_enabled=editable;
    m.hide_water={water,modify && s.diffuse_known && !s.media && !pbr};
    m.glow=mixed(face_mixed_glow) ? "" : fixed(f.glow/255.f,2);
    m.fullbright={(f.bump&fullbright_bit)!=0,m.texture_enabled};
    const auto& lm=s.legacy;
    const bool normal=lm && lm->normal.image,specular=lm && lm->specular.image;
    m.bumpiness=normal ? "texture" : bump_names[std::min<unsigned>(f.bump&bump_mask,17)];
    m.shininess=specular ? "texture" : shiny_names[(f.bump&shiny_mask)>>6];
    const bool flat=planar(f);
    m.mapping=flat ? "planar" : "default";
    const auto& size=s.face_scale;
    m.maps[0]=rows_of(f.scale_s,f.scale_t,offset_of(f.offset_s),offset_of(f.offset_t),rotation_of(f.rotation),flat,s.face_index,size,s.face_mixed);
    // A material shared by every face shows its maps' mapping; faces with different materials show the first one's.
    const auto layer_rows=[&](const material::Texture& t) {
        const auto& x=t.transform;
        return rows_of(x.scale[0],x.scale[1],x.offset[0],x.offset[1],x.rotation,flat,s.face_index,size,0);
    };
    if(lm){m.maps[1]=layer_rows(lm->normal);m.maps[2]=layer_rows(lm->specular);}
    m.materials_enabled=editable && !pbr && s.legacy_capable && !s.legacy_pending;
    m.maps_enabled={m.texture_enabled,m.materials_enabled && normal,m.materials_enabled && specular};
    if(lm) {
        m.alpha_mode=alpha_names[std::min<unsigned>(lm->alpha_mode,3)];m.alpha_cutoff=std::to_string(lm->alpha_cutoff);
        m.normal_texture=normal ? inventory_uuid(*lm->normal.image) : "None";
        m.specular_texture=specular ? inventory_uuid(*lm->specular.image) : "None";
        m.glossiness=std::to_string(lm->exponent);m.environment=std::to_string(lm->environment);
        const auto& sc=lm->specular_color;m.specular_color=hex_color({sc[0]/255.f,sc[1]/255.f,sc[2]/255.f});
    }
    if(mixed(face_mixed_material)){m.normal_texture=m.specular_texture="Several";}
    // The material page that fits: media, then PBR, then textures (the reference viewer's choice for one face).
    m.material_kind=s.media ? "media" : pbr ? "pbr" : "textures";m.media=s.media;
    m.pbr_material=s.pbr_mixed ? "Several" : s.pbr==Uuid{} ? "None" : inventory_uuid(s.pbr);
    m.pbr_enabled=editable && s.pbr_capable;
    m.media_enabled=editable && s.media_capable;
    m.media_url=s.media_url;m.media_auto_play={s.media_auto_play,m.media_enabled};
    m.planar_align_enabled=m.maps_enabled[0] && flat && !mixed(face_mixed_tex_gen);
    if(water)m.texture_note="These faces hide water. Untick Hide water to change anything else.";
    else if(pbr && modify)m.texture_note="These faces have a PBR material: color, transparency, full bright, textures and mapping come from it.";
    return m;
}

std::vector<Step> flag_steps(ObjectFlag flag,bool on) {
    if(flag==ObjectFlag::locked) {
        // Locking takes move and modify from the owner's mask; unlocking puts them back.
        PropertyChange c;c.field=Field::permissions;c.mask_field=mask_owner;c.mask=permission_move|permission_modify;c.set=!on;
        return {property_step(std::move(c))};
    }
    FlagsChange f;
    if(flag==ObjectFlag::physical)f.physical=on;else if(flag==ObjectFlag::temporary)f.temporary=on;else f.phantom=on;
    return {flags_step(f)};
}

ObjectEditRequest edit_for_other(const ObjectEditRequest& request,const ObjectModel& m) {
    using Kind=ObjectEditRequest::Kind;
    const std::string& f=request.field;
    if(f.empty() || (request.kind!=Kind::feature && request.kind!=Kind::shape))return request;
    const auto num=[](const std::string& s,float fallback){char* end=nullptr;const float v=std::strtof(s.c_str(),&end);return end!=s.c_str() && std::isfinite(v) ? v : fallback;};
    auto out=request;
    if(request.kind==Kind::feature) {
        const auto& r=request.features;FeatureValues v;
        v.physics_shape=m.physics_shape;v.material=m.material;
        v.gravity=num(m.gravity,v.gravity);v.friction=num(m.friction,v.friction);v.density=num(m.density,v.density);v.restitution=num(m.restitution,v.restitution);
        v.flexible=m.flexible.checked;v.softness=num(m.softness,v.softness);v.flex_tension=num(m.flex_tension,v.flex_tension);v.flex_drag=num(m.flex_drag,v.flex_drag);
        v.flex_gravity=num(m.flex_gravity,v.flex_gravity);v.flex_wind=num(m.flex_wind,v.flex_wind);
        v.flex_force={num(m.flex_force_x,0),num(m.flex_force_y,0),num(m.flex_force_z,0)};
        v.light=m.light.checked;v.light_color=parse_hex_color(m.light_color).value_or(v.light_color);
        v.intensity=num(m.light_intensity,v.intensity);v.radius=num(m.light_radius,v.radius);v.falloff=num(m.light_falloff,v.falloff);
        v.fov=num(m.fov,v.fov);v.focus=num(m.focus,v.focus);v.ambiance=num(m.ambiance,v.ambiance);
        v.probe=m.probe.checked;v.probe_volume=m.probe_volume;v.probe_update=m.probe_update;v.probe_ambiance=num(m.probe_ambiance,0);v.probe_clip=num(m.probe_clip,0);
        v.animesh=m.animesh.checked;
        if(f=="build-physics-shape")v.physics_shape=r.physics_shape;else if(f=="build-material")v.material=r.material;
        else if(f=="build-physics-gravity")v.gravity=r.gravity;else if(f=="build-physics-friction")v.friction=r.friction;
        else if(f=="build-physics-density")v.density=r.density;else if(f=="build-physics-restitution")v.restitution=r.restitution;
        else if(f=="build-flexible")v.flexible=r.flexible;else if(f=="build-flex-softness")v.softness=r.softness;
        else if(f=="build-flex-tension")v.flex_tension=r.flex_tension;else if(f=="build-flex-drag")v.flex_drag=r.flex_drag;
        else if(f=="build-flex-gravity")v.flex_gravity=r.flex_gravity;else if(f=="build-flex-wind")v.flex_wind=r.flex_wind;
        else if(f=="build-flex-force-x")v.flex_force[0]=r.flex_force[0];else if(f=="build-flex-force-y")v.flex_force[1]=r.flex_force[1];
        else if(f=="build-flex-force-z")v.flex_force[2]=r.flex_force[2];
        else if(f=="build-light")v.light=r.light;else if(f=="build-light-hex")v.light_color=r.light_color;
        else if(f=="build-light-intensity")v.intensity=r.intensity;else if(f=="build-light-radius")v.radius=r.radius;
        else if(f=="build-light-falloff")v.falloff=r.falloff;else if(f=="build-light-fov")v.fov=r.fov;
        else if(f=="build-light-focus")v.focus=r.focus;else if(f=="build-light-ambiance")v.ambiance=r.ambiance;
        else if(f=="build-probe")v.probe=r.probe;else if(f=="build-probe-volume")v.probe_volume=r.probe_volume;
        else if(f=="build-probe-update")v.probe_update=r.probe_update;else if(f=="build-probe-ambiance")v.probe_ambiance=r.probe_ambiance;
        else if(f=="build-probe-clip")v.probe_clip=r.probe_clip;else if(f=="build-animesh")v.animesh=r.animesh;
        else return request;
        out.features=v;
        return out;
    }
    if(request.shape!=ObjectSection::shape_values)return request;
    const auto& r=request.values.shape;ShapeUi u=m.shape;
    if(f=="build-cut-begin")u.cut_begin=r.cut_begin;else if(f=="build-cut-end")u.cut_end=r.cut_end;
    else if(f=="build-slice-begin" || f=="build-dimple-begin" || f=="build-profile-begin")u.slice_begin=r.slice_begin;
    else if(f=="build-slice-end" || f=="build-dimple-end" || f=="build-profile-end")u.slice_end=r.slice_end;
    else if(f=="build-hollow")u.hollow=r.hollow;else if(f=="build-hollow-shape")u.hole_shape=r.hole_shape;
    else if(f=="build-twist-begin")u.twist_begin=r.twist_begin;else if(f=="build-twist-end")u.twist_end=r.twist_end;
    else if(f=="build-hole-x")u.hole_x=r.hole_x;else if(f=="build-hole-y")u.hole_y=r.hole_y;
    else if(f=="build-taper-x")u.taper_x=r.taper_x;else if(f=="build-taper-y")u.taper_y=r.taper_y;
    else if(f=="build-shear-x")u.shear_x=r.shear_x;else if(f=="build-shear-y")u.shear_y=r.shear_y;
    else if(f=="build-skew")u.skew=r.skew;else if(f=="build-radius-offset")u.radius_offset=r.radius_offset;
    else if(f=="build-revolutions")u.revolutions=r.revolutions;
    else return request;
    out.values.base=m.base;out.values.shape=u;
    return out;
}

std::vector<Step> feature_steps(FeatureSection section,const FeatureValues& v,const ObjectState& s) {
    std::vector<Step> steps;
    switch(section) {
    case FeatureSection::physics: {
        // The simulator's values must have arrived: an edit sends all of them, and zeros would be sent for the rest.
        if(!s.physics)return {};
        PhysicsParams p;
        p.shape_type=v.physics_shape=="none" ? 1 : v.physics_shape=="hull" ? 2 : 0;
        p.gravity=std::clamp(v.gravity,-1.f,28.f);p.friction=std::clamp(v.friction,0.f,255.f);
        p.density=std::clamp(v.density,1.f,22587.f);p.restitution=std::clamp(v.restitution,0.f,1.f);
        FlagsChange f;f.physics=p;
        steps.push_back(flags_step(f,true));
        break;
    }
    case FeatureSection::material: {
        // Light (code 7) is shown for fullbright materials but is never set from here.
        std::optional<std::uint8_t> chosen;
        for(unsigned i=0;i<7;++i)if(v.material==materials[i])chosen=std::uint8_t(i);
        if(!chosen)return {};
        const std::uint8_t code=*chosen;
        PropertyChange c;c.field=Field::material;c.material=std::uint8_t(code|(s.material&0xf0));
        steps.push_back(property_step(std::move(c),true));
        break;
    }
    case FeatureSection::flexible: {
        const bool was=s.shape.flexible;
        if(v.flexible && !was) {
            // A flexible prim is phantom and not physical, and sitting on it is not allowed.
            if(s.click_action==click_sit) {PropertyChange c;c.field=Field::click_action;c.click_action=click_none;steps.push_back(property_step(std::move(c)));}
            FlagsChange f;f.physical=false;f.phantom=true;steps.push_back(flags_step(f));
            steps.push_back(extra_step(param_flexible,true,flexible_block(2,1,2,.3f,0,{0,0,0})));
            auto shape=prim_shape(s.shape);if(shape.path_curve==0x10)shape.path_curve=0x80;
            steps.push_back(shape_step(shape));
        } else if(!v.flexible && was) {
            auto shape=prim_shape(s.shape);shape.path_curve=0x10;
            steps.push_back(shape_step(shape));
            FlagsChange f;f.phantom=false;steps.push_back(flags_step(f));
            std::vector<std::uint8_t> data=flexible_block(2,1,2,.3f,0,{0,0,0});
            if(s.flexible) {
                data={s.flexible->tension,s.flexible->drag,s.flexible->gravity,s.flexible->wind};
                for(const float x:s.flexible->force)put_f32(data,x);
            }
            steps.push_back(extra_step(param_flexible,false,std::move(data)));
        } else if(v.flexible && was) {
            steps.push_back(extra_step(param_flexible,true,flexible_block(v.softness,v.flex_tension,v.flex_drag,v.flex_gravity,v.flex_wind,v.flex_force)));
        }
        break;
    }
    case FeatureSection::light: {
        const bool was=s.light.has_value();
        if(v.light && !was) {
            steps.push_back(extra_step(param_light,true,light_block({255,255,255,255},default_light_radius,0,default_light_falloff)));
        } else if(!v.light && was) {
            const auto& l=*s.light;
            steps.push_back(extra_step(param_light,false,light_block(l.color,l.radius,l.cutoff,l.falloff)));
        } else if(v.light && was) {
            const auto channel=[](float srgb){return std::uint8_t(std::clamp(std::lround(linear_from_srgb(srgb)*255),0L,255L));};
            const std::array<std::uint8_t,4> rgba{channel(v.light_color[0]),channel(v.light_color[1]),channel(v.light_color[2]),
                std::uint8_t(std::clamp(std::lround(std::clamp(v.intensity,0.f,1.f)*255),0L,255L))};
            steps.push_back(extra_step(param_light,true,light_block(rgba,v.radius,s.light->cutoff,v.falloff)));
            // A projector's own values ride with the light's.
            if(s.projector && s.projector->texture!=Uuid{}) {
                const Vec3 now=s.projector->params;
                if(std::abs(now[0]-v.fov)>.0005f || std::abs(now[1]-v.focus)>.0005f || std::abs(now[2]-v.ambiance)>.0005f)
                    steps.push_back(extra_step(param_projector,true,projector_block(s.projector->texture,v.fov,v.focus,v.ambiance)));
            }
        }
        break;
    }
    case FeatureSection::light_paste: {
        if(!v.light) {
            if(s.light){const auto& l=*s.light;steps.push_back(extra_step(param_light,false,light_block(l.color,l.radius,l.cutoff,l.falloff)));}
            break;
        }
        const auto channel=[](float srgb){return std::uint8_t(std::clamp(std::lround(linear_from_srgb(std::clamp(srgb,0.f,1.f))*255),0L,255L));};
        const std::array<std::uint8_t,4> rgba{channel(v.light_color[0]),channel(v.light_color[1]),channel(v.light_color[2]),
            std::uint8_t(std::clamp(std::lround(std::clamp(v.intensity,0.f,1.f)*255),0L,255L))};
        steps.push_back(extra_step(param_light,true,light_block(rgba,std::clamp(v.radius,0.f,20.f),s.light ? s.light->cutoff : 0,std::clamp(v.falloff,0.f,2.f))));
        if(v.projector && *v.projector!=Uuid{})steps.push_back(extra_step(param_projector,true,projector_block(*v.projector,v.fov,v.focus,v.ambiance)));
        break;
    }
    case FeatureSection::probe: {
        const bool was=s.probe.has_value();
        if(v.probe && !was) {
            // A probe is phantom and drawn as a sphere.
            steps.push_back(extra_step(param_probe,true,probe_block(0,0,0)));
            FlagsChange f;f.phantom=true;steps.push_back(flags_step(f));
            steps.push_back(shape_step(default_shape(BaseShape::sphere)));
            Step uniform;uniform.uniform_scale=true;steps.push_back(uniform);
        } else if(!v.probe && was) {
            FlagsChange f;f.phantom=false;steps.push_back(flags_step(f));
            steps.push_back(extra_step(param_probe,false,probe_block(s.probe->ambiance,s.probe->near_clip,s.probe->flags)));
        } else if(v.probe && was) {
            const bool mirror=v.probe_update=="mirror-environment" || v.probe_update=="mirror-everything";
            const bool dynamic=v.probe_update=="dynamic" || v.probe_update=="mirror-everything";
            // A mirror is always a box.
            const bool box=mirror || v.probe_volume=="box";
            const std::uint8_t flags=std::uint8_t((box ? 1 : 0)|(dynamic ? 2 : 0)|(mirror ? 4 : 0));
            steps.push_back(extra_step(param_probe,true,probe_block(v.probe_ambiance,v.probe_clip,flags)));
            if(box!=((s.probe->flags&1)!=0)) {
                steps.push_back(shape_step(default_shape(box ? BaseShape::box : BaseShape::sphere)));
                if(!box){Step uniform;uniform.uniform_scale=true;steps.push_back(uniform);}
            }
        }
        break;
    }
    case FeatureSection::animesh:
        steps.push_back(extra_step(param_animated_mesh,true,animated_mesh_block(v.animesh)));
        break;
    }
    return steps;
}

bool changes_faces(const SurfaceEdit& e) {
    return e.color || e.transparency || e.glow || e.fullbright || e.planar || e.hide_water || e.bump || e.shiny || e.texture || e.align_planar ||
           e.remove_media || e.media_url || e.normal_map || e.specular_map ||
           (mapping_edit(e) && (e.layer==MapLayer::diffuse || e.all_layers));
}
bool changes_materials(const SurfaceEdit& e) {
    // A bumpiness or shininess preset takes the place of a map, and hiding water takes both off.
    return e.normal_map || e.specular_map || e.alpha_mode || e.alpha_cutoff || e.glossiness || e.environment || e.specular_color ||
           e.align || e.bump || e.shiny || (e.hide_water && *e.hide_water) || (mapping_edit(e) && (e.layer!=MapLayer::diffuse || e.all_layers));
}
bool surface_allowed(const ObjectModel& m,const SurfaceEdit& e) {
    if(e.hide_water)return m.hide_water.enabled;
    if((e.color || e.transparency || e.texture || e.fullbright) && !m.texture_enabled)return false;
    if((e.glow || e.bump || e.shiny || e.planar || e.remove_media) && !m.faces_enabled)return false;
    if(e.media_url && !m.media_enabled)return false;
    if(e.pbr && !m.pbr_enabled)return false;
    if(mapping_edit(e) && !m.maps_enabled[unsigned(e.layer)])return false;
    if(e.align_planar && !m.planar_align_enabled)return false;
    if((e.normal_map || e.specular_map || e.alpha_mode || e.alpha_cutoff || e.glossiness || e.environment || e.specular_color || e.align) && !m.materials_enabled)return false;
    return true;
}

world::TextureEntry surface_entry(world::TextureEntry entry,const SurfaceEdit& edit,std::span<const std::uint32_t> only,std::uint32_t faces,const std::array<float,3>& scale) {
    const bool mapping=mapping_edit(edit) && (edit.layer==MapLayer::diffuse || edit.all_layers);
    const auto set=[&](world::TextureFace& face,std::uint32_t index) {
        if(edit.color)for(unsigned i=0;i<3;++i)face.color[i]=std::uint8_t(std::lround(std::clamp((*edit.color)[i],0.f,1.f)*255));
        if(edit.transparency)face.color[3]=std::uint8_t(std::lround((1-std::clamp(*edit.transparency,0.f,100.f)/100)*255));
        if(edit.texture)face.texture=*edit.texture;
        if(edit.glow)face.glow=std::uint8_t(std::lround(std::clamp(*edit.glow,0.f,1.f)*255));
        if(edit.fullbright)face.bump=std::uint8_t((face.bump&~fullbright_bit)|(*edit.fullbright ? fullbright_bit : 0));
        if(edit.bump)face.bump=std::uint8_t((face.bump&~bump_mask)|std::min<std::uint8_t>(*edit.bump,17));
        if(edit.shiny)face.bump=std::uint8_t((face.bump&~shiny_mask)|((*edit.shiny&3)<<6));
        if(edit.planar)face.media=std::uint8_t((face.media&~tex_gen_mask)|(*edit.planar ? tex_gen_planar : 0));
        if(edit.remove_media)face.media&=std::uint8_t(~1u);
        if(edit.media_url)face.media|=1u;
        // A normal or specular map takes the place of the bumpiness or shininess preset (the reference viewer sends 0).
        if(edit.normal_map && *edit.normal_map!=Uuid{})face.bump&=std::uint8_t(~bump_mask);
        if(edit.specular_map && *edit.specular_map!=Uuid{})face.bump&=std::uint8_t(~shiny_mask);
        if(edit.hide_water) {
            // As the reference viewer: hiding water is the alpha gradient, opaque, with no bumpiness or shininess; showing
            // water again is plywood at two repeats a metre.
            if(*edit.hide_water){face.texture=parse_uuid(alpha_gradient).value_or(Uuid{});face.color[3]=255;face.bump&=fullbright_bit;}
            else {face.texture=parse_uuid(plywood).value_or(Uuid{});const auto axes=face_axes(index);face.scale_s=scale[axes[0]]*2;face.scale_t=scale[axes[1]]*2;}
        }
        if(mapping) {
            float u=offset_of(face.offset_s),v=offset_of(face.offset_t),rotation=rotation_of(face.rotation);
            edit_mapping(face.scale_s,face.scale_t,u,v,rotation,edit,planar(face),index,scale);
            face.offset_s=raw_offset(u);face.offset_t=raw_offset(v);face.rotation=raw_rotation(rotation);
        }
    };
    if(!only.empty()) {
        for(const auto index:only)set(world::own_face(entry,index),index);
        return entry;
    }
    // Repeats per metre differ face by face: every face gets its own.
    if((mapping && edit.repeats) || (edit.hide_water && !*edit.hide_water)) {
        const auto count=std::max<std::uint32_t>({faces,std::uint32_t(entry.faces.size()),1u});
        for(std::uint32_t i=0;i<count;++i)world::own_face(entry,i);
        for(std::uint32_t i=0;i<entry.faces.size();++i)set(entry.faces[i],i);
        set(entry.base,0);
        return entry;
    }
    set(entry.base,0);
    for(std::uint32_t i=0;i<entry.faces.size();++i)set(entry.faces[i],i);
    return entry;
}

std::optional<legacy::Material> material_edit(std::optional<legacy::Material> current,const SurfaceEdit& e,const world::TextureFace& face,
                                              std::uint32_t index,const std::array<float,3>& scale) {
    auto m=current.value_or(legacy::Material{});
    const auto map=[](const std::optional<Uuid>& id){return *id==Uuid{} ? std::optional<Uuid>{} : id;};
    // A bumpiness or shininess preset takes the place of the map (the reference viewer's sendBump and sendShiny).
    if(e.bump)m.normal.image.reset();
    if(e.shiny)m.specular.image.reset();
    if(e.normal_map)m.normal.image=map(e.normal_map);
    if(e.specular_map)m.specular.image=map(e.specular_map);
    if(e.hide_water && *e.hide_water){m.normal.image.reset();m.specular.image.reset();m.alpha_mode=1;}
    if(e.alpha_mode)m.alpha_mode=std::min<std::uint8_t>(*e.alpha_mode,3);
    if(e.alpha_cutoff)m.alpha_cutoff=*e.alpha_cutoff;
    if(e.glossiness)m.exponent=*e.glossiness;
    if(e.environment)m.environment=*e.environment;
    if(e.specular_color)for(unsigned i=0;i<3;++i)m.specular_color[i]=std::uint8_t(std::lround(std::clamp((*e.specular_color)[i],0.f,1.f)*255));
    const auto layer=[&](material::Texture& t,MapLayer which) {
        if(!t.image)return;
        auto& x=t.transform;
        // Align: the map takes the diffuse texture's mapping, as the face holds it.
        if(e.align){x.scale={face.scale_s,face.scale_t};x.offset={offset_of(face.offset_s),offset_of(face.offset_t)};x.rotation=rotation_of(face.rotation);return;}
        if(!mapping_edit(e) || (e.layer!=which && !e.all_layers))return;
        edit_mapping(x.scale[0],x.scale[1],x.offset[0],x.offset[1],x.rotation,e,planar(face),index,scale);
    };
    layer(m.normal,MapLayer::normal);layer(m.specular,MapLayer::specular);
    if(!m.normal.image && !m.specular.image && m.alpha_mode==1)return std::nullopt;
    return m;
}

std::vector<Step> sculpt_texture_steps(const Uuid& texture,const ObjectState& s) {
    const auto current=detect_base_shape(prim_shape(s.shape),s.shape.sculpt,s.shape.sculpt_type);
    if(texture==Uuid{} || current!=BaseShape::sculpted)return {};
    return {extra_step(param_sculpt,true,sculpt_block(texture,s.shape.sculpt_type))};
}
std::vector<Step> projector_texture_steps(const Uuid& texture,const ObjectState& s) {
    if(!s.light)return {};
    if(texture==Uuid{}) {
        if(!s.projector)return {};
        const auto& p=s.projector->params;
        return {extra_step(param_projector,false,projector_block(s.projector->texture,p[0],p[1],p[2]))};
    }
    const Vec3 p=s.projector ? s.projector->params : Vec3{default_projector_fov,0,0};
    return {extra_step(param_projector,true,projector_block(texture,p[0],p[1],p[2]))};
}

std::vector<Step> object_steps(ObjectSection section,const ObjectValues& v,const ObjectState& s) {
    std::vector<Step> steps;
    const auto wire=prim_shape(s.shape);
    const auto current=detect_base_shape(wire,s.shape.sculpt,s.shape.sculpt_type);
    const bool flexible=s.shape.flexible;
    if(current==BaseShape::mesh)return {};
    switch(section) {
    case ObjectSection::shape_type: {
        const auto wanted=base_shape_from_name(v.base);
        if(!wanted || *wanted==BaseShape::mesh || *wanted==current)return {};
        if(*wanted==BaseShape::sculpted) {
            Uuid texture{};
            if(const auto parsed=parse_uuid(sculpt_default_texture))texture=*parsed;
            steps.push_back(extra_step(param_sculpt,true,sculpt_block(texture,1)));
            steps.push_back(shape_step(default_shape(BaseShape::sculpted)));
        } else if(current==BaseShape::sculpted) {
            steps.push_back(extra_step(param_sculpt,false,sculpt_block(s.asset_id,s.shape.sculpt_type)));
            steps.push_back(shape_step(default_shape(*wanted,flexible)));
        } else steps.push_back(shape_step(change_base_shape(wire,current,*wanted,flexible)));
        break;
    }
    case ObjectSection::shape_values:
        if(current==BaseShape::sculpted)return {};
        steps.push_back(shape_step(shape_from_ui(v.shape,current,wire,flexible)));
        break;
    case ObjectSection::paste: {
        const auto wanted=base_shape_from_name(v.base);
        if(!wanted || *wanted==BaseShape::mesh)return {};
        if(*wanted==BaseShape::sculpted) {
            Uuid texture=current==BaseShape::sculpted ? s.asset_id : Uuid{};
            if(v.sculpt_map && *v.sculpt_map!=Uuid{})texture=*v.sculpt_map;
            if(texture==Uuid{})if(const auto parsed=parse_uuid(sculpt_default_texture))texture=*parsed;
            const std::uint8_t type=v.sculpt_stitch=="torus" ? 2 : v.sculpt_stitch=="plane" ? 3 : v.sculpt_stitch=="cylinder" ? 4 : 1;
            steps.push_back(extra_step(param_sculpt,true,sculpt_block(texture,std::uint8_t(type|(v.sculpt_invert ? sculpt_invert : 0)|(v.sculpt_mirror ? sculpt_mirror : 0)))));
            if(current!=BaseShape::sculpted)steps.push_back(shape_step(default_shape(BaseShape::sculpted)));
            break;
        }
        if(current==BaseShape::sculpted)steps.push_back(extra_step(param_sculpt,false,sculpt_block(s.asset_id,s.shape.sculpt_type)));
        const auto from=*wanted==current ? wire : current==BaseShape::sculpted ? default_shape(*wanted,flexible) : change_base_shape(wire,current,*wanted,flexible);
        steps.push_back(shape_step(shape_from_ui(v.shape,*wanted,from,flexible)));
        break;
    }
    case ObjectSection::sculpt: {
        if(current!=BaseShape::sculpted)return {};
        const std::uint8_t type=v.sculpt_stitch=="torus" ? 2 : v.sculpt_stitch=="plane" ? 3 : v.sculpt_stitch=="cylinder" ? 4 : 1;
        steps.push_back(extra_step(param_sculpt,true,sculpt_block(s.asset_id,std::uint8_t(type|(v.sculpt_invert ? sculpt_invert : 0)|(v.sculpt_mirror ? sculpt_mirror : 0)))));
        break;
    }
    }
    return steps;
}

}
