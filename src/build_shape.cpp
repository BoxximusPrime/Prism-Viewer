#include "build_shape.h"
#include <algorithm>
#include <cmath>

namespace prism::build {
namespace {
constexpr double quanta=.00002;
constexpr std::uint8_t line=0x10,circular=0x20,flexible_path=0x80;
constexpr std::uint8_t circle_profile=0,square_profile=1,equilateral_profile=3,half_circle_profile=5;
bool linear(std::uint8_t path) {return path==line || path==flexible_path;}
bool box_like(BaseShape b) {return b==BaseShape::box || b==BaseShape::cylinder || b==BaseShape::prism;}
bool torus_like(BaseShape b) {return b==BaseShape::torus || b==BaseShape::tube || b==BaseShape::ring;}
long rounded(double v) {return std::lround(v);}
std::uint16_t cut_begin_wire(double v) {return std::uint16_t(rounded(std::round(v*1e5)/1e5/quanta));}
std::uint16_t cut_end_wire(double v) {return std::uint16_t(50000-rounded(std::round(v*1e5)/1e5/quanta));}
float begin_from_wire(std::uint16_t w) {return float(w*quanta);}
float end_from_wire(std::uint16_t w) {return float(1-w*quanta);}
// The least a cut's two ends may be apart, and the limits of each.
void constrain_cut(float& begin,float& end) {
    end=std::clamp(end,.02f,1.f);begin=std::clamp(begin,0.f,.98f);
    if(begin>end-.02f)begin=end-.02f;
}
std::int8_t signed_wire(double v,long limit) {return std::int8_t(std::clamp(rounded(v/.01),-limit,limit));}
std::uint8_t unsigned_of(std::int8_t v) {return std::uint8_t(v);}
}

const char* base_shape_name(BaseShape b) {
    static constexpr const char* names[]{"box","cylinder","prism","sphere","torus","tube","ring","sculpted","mesh"};
    return names[unsigned(b)];
}
std::optional<BaseShape> base_shape_from_name(std::string_view name) {
    for(unsigned i=0;i<=unsigned(BaseShape::mesh);++i)if(name==base_shape_name(BaseShape(i)))return BaseShape(i);
    return std::nullopt;
}

session::PrimShape default_shape(BaseShape base,bool flexible) {
    session::PrimShape p;
    p.path_begin=p.profile_begin=0;p.path_end=p.profile_end=0;p.hollow=0;
    p.path_scale_x=p.path_scale_y=100;p.path_shear_x=p.path_shear_y=0;p.revolutions=0;
    p.twist=p.twist_begin=p.radius_offset=p.taper_x=p.taper_y=p.skew=0;
    switch(base) {
    case BaseShape::box: case BaseShape::mesh: p.path_curve=line;p.profile_curve=square_profile;break;
    case BaseShape::cylinder: p.path_curve=line;p.profile_curve=circle_profile;break;
    case BaseShape::prism: p.path_curve=line;p.profile_curve=equilateral_profile;break;
    case BaseShape::sphere: p.path_curve=circular;p.profile_curve=half_circle_profile;break;
    case BaseShape::torus: p.path_curve=circular;p.profile_curve=circle_profile;p.path_scale_y=175;break;
    case BaseShape::tube: p.path_curve=circular;p.profile_curve=square_profile;p.path_scale_y=175;break;
    case BaseShape::ring: p.path_curve=circular;p.profile_curve=equilateral_profile;p.path_scale_y=175;break;
    case BaseShape::sculpted: p.path_curve=circular;p.profile_curve=circle_profile;p.path_scale_y=150;break;
    }
    if(flexible && p.path_curve==line)p.path_curve=flexible_path;
    return p;
}

BaseShape detect_base_shape(const session::PrimShape& p,bool sculpt,std::uint8_t sculpt_type) {
    if(sculpt)return (sculpt_type&7)==sculpt_mesh_type ? BaseShape::mesh : BaseShape::sculpted;
    const auto profile=std::uint8_t(p.profile_curve&0x0f);
    const float ratio_y=float((200-int(p.path_scale_y))*.01);
    if(linear(p.path_curve)) {
        if(profile==circle_profile)return BaseShape::cylinder;
        if(profile==square_profile)return BaseShape::box;
        if(profile==2 || profile==equilateral_profile || profile==4)return BaseShape::prism;
        return p.path_curve==flexible_path ? BaseShape::cylinder : BaseShape::box;
    }
    if(p.path_curve==circular) {
        if(profile==circle_profile)return ratio_y>.75f ? BaseShape::sphere : BaseShape::torus;
        if(profile==half_circle_profile)return BaseShape::sphere;
        if(profile==equilateral_profile)return BaseShape::ring;
        if(profile==square_profile && ratio_y<=.75f)return BaseShape::tube;
        return BaseShape::box;
    }
    if(p.path_curve==0x30 && profile==circle_profile)return BaseShape::sphere;
    return BaseShape::box;
}

ShapeUi shape_to_ui(const session::PrimShape& p,BaseShape base) {
    ShapeUi u;
    const float profile_begin=begin_from_wire(p.profile_begin),profile_end=end_from_wire(p.profile_end);
    const float path_begin=begin_from_wire(p.path_begin),path_end=end_from_wire(p.path_end);
    if(box_like(base)){u.cut_begin=profile_begin;u.cut_end=profile_end;u.slice_begin=path_begin;u.slice_end=path_end;}
    else {u.cut_begin=path_begin;u.cut_end=path_end;u.slice_begin=profile_begin;u.slice_end=profile_end;}
    u.hollow=float(p.hollow*quanta*100);
    u.hole_shape=std::min(3,(p.profile_curve&0xf0)>>4);
    const float range=linear(p.path_curve) ? 180.f : 360.f;
    u.twist_begin=float(p.twist_begin*.01*range);u.twist_end=float(p.twist*.01*range);
    const float ratio_x=float((200-int(p.path_scale_x))*.01),ratio_y=float((200-int(p.path_scale_y))*.01);
    if(box_like(base)){u.taper_x=1-ratio_x;u.taper_y=1-ratio_y;}
    else {u.hole_x=ratio_x;u.hole_y=ratio_y;u.taper_x=float(p.taper_x*.01);u.taper_y=float(p.taper_y*.01);}
    u.shear_x=float(std::int8_t(p.path_shear_x)*.01);u.shear_y=float(std::int8_t(p.path_shear_y)*.01);
    u.skew=float(p.skew*.01);u.radius_offset=float(p.radius_offset*.01);u.revolutions=float(p.revolutions*.015+1);
    return u;
}

session::PrimShape shape_from_ui(const ShapeUi& u,BaseShape base,const session::PrimShape& previous,bool flexible) {
    auto p=previous;
    const auto fixed=default_shape(base,flexible);
    p.path_curve=fixed.path_curve;
    p.profile_curve=std::uint8_t(fixed.profile_curve|(std::clamp(u.hole_shape,0,3)<<4));
    if(base==BaseShape::sculpted || base==BaseShape::mesh) {
        // A sculpt has no shape rows: its path and profile are fixed.
        auto s=fixed;s.profile_curve=circle_profile;return s;
    }
    float cut_b=u.cut_begin,cut_e=u.cut_end,slice_b=u.slice_begin,slice_e=u.slice_end;
    constrain_cut(cut_b,cut_e);constrain_cut(slice_b,slice_e);
    const float profile_b=box_like(base) ? cut_b : slice_b,profile_e=box_like(base) ? cut_e : slice_e;
    const float path_b=box_like(base) ? slice_b : cut_b,path_e=box_like(base) ? slice_e : cut_e;
    p.profile_begin=cut_begin_wire(profile_b);p.profile_end=cut_end_wire(profile_e);
    p.path_begin=cut_begin_wire(path_b);p.path_end=cut_end_wire(path_e);
    const bool square_hole=((p.profile_curve&0xf0)>>4)==2;
    const bool limited=square_hole && (base==BaseShape::cylinder || base==BaseShape::torus || base==BaseShape::prism || base==BaseShape::ring || base==BaseShape::sphere);
    p.hollow=std::uint16_t(rounded(std::clamp(u.hollow,0.f,limited ? 70.f : 95.f)/100.0/quanta));
    const float range=linear(p.path_curve) ? 180.f : 360.f;
    p.twist_begin=signed_wire(u.twist_begin/range,100);p.twist=signed_wire(u.twist_end/range,100);
    const auto scale_wire=[](float ratio){return std::uint8_t(std::clamp(200-rounded(ratio/.01),0L,200L));};
    if(box_like(base)) {
        p.path_scale_x=scale_wire(1-std::clamp(u.taper_x,-1.f,1.f));p.path_scale_y=scale_wire(1-std::clamp(u.taper_y,-1.f,1.f));
        p.path_shear_x=unsigned_of(signed_wire(std::clamp(u.shear_x,-.5f,.5f),50));p.path_shear_y=unsigned_of(signed_wire(std::clamp(u.shear_y,-.5f,.5f),50));
    } else if(base==BaseShape::sphere) {
        p.path_scale_x=p.path_scale_y=100;p.revolutions=0;p.radius_offset=0;p.skew=0;p.taper_x=p.taper_y=0;
    } else if(torus_like(base)) {
        const float hole_x=std::clamp(u.hole_x,.05f,1.f),hole_y=std::clamp(u.hole_y,.05f,.5f);
        p.path_scale_x=scale_wire(hole_x);p.path_scale_y=scale_wire(hole_y);
        p.path_shear_x=unsigned_of(signed_wire(std::clamp(u.shear_x,-.5f,.5f),50));p.path_shear_y=unsigned_of(signed_wire(std::clamp(u.shear_y,-.5f,.5f),50));
        const float taper_x=std::clamp(u.taper_x,-1.f,1.f),taper_y=std::clamp(u.taper_y,-1.f,1.f);
        p.taper_x=signed_wire(taper_x,100);p.taper_y=signed_wire(taper_y,100);
        const float revolutions=std::clamp(u.revolutions,1.f,4.f);
        p.revolutions=std::uint8_t(std::clamp(rounded((revolutions-1)/.015),0L,200L));
        // The offset can reach only as far as the hole and taper leave room for.
        float radius=std::clamp(u.radius_offset,-1.f,1.f);
        const float taper_magnitude=(taper_y>0)==(radius>0) || taper_y==0 ? std::abs(taper_y) : 0.f;
        const float room=hole_y<1 ? std::max(0.f,1-hole_y*(1-taper_magnitude)/(1-hole_y)) : 0.f;
        radius=std::clamp(radius,-room,room);
        p.radius_offset=signed_wire(radius,100);
        float skew=std::clamp(u.skew,-.95f,.95f);
        const float least=std::abs(revolutions-1)<.001f ? 0.f : 1-1/(revolutions*hole_x+1);
        if(std::abs(skew)<least)skew=skew<0 ? -least : least;
        p.skew=signed_wire(skew,95);
    }
    return p;
}

session::PrimShape change_base_shape(const session::PrimShape& current,BaseShape from,BaseShape to,bool flexible) {
    const auto old=shape_to_ui(current,from);
    const auto start=default_shape(to,flexible);
    auto next=shape_to_ui(start,to);
    next.cut_begin=old.cut_begin;next.cut_end=old.cut_end;next.hollow=old.hollow;next.hole_shape=old.hole_shape;
    next.shear_x=old.shear_x;next.shear_y=old.shear_y;
    // Twist keeps its share of the range, which differs between line and circle paths.
    const float old_range=linear(current.path_curve) ? 180.f : 360.f,new_range=linear(start.path_curve) ? 180.f : 360.f;
    next.twist_begin=old.twist_begin/old_range*new_range;next.twist_end=old.twist_end/old_range*new_range;
    return shape_from_ui(next,to,start,flexible);
}

}
