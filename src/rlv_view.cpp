// RLV's hold on the camera, the sky and the debug settings (rlv_view.h, doc/rlv.md).
#include "rlv_view.h"
#include "inventory.h"
#include <algorithm>
#include <cmath>
#include <format>
#include <numbers>

namespace prism::rlv {
namespace {
using B=Behaviour;
using environment::Sky;
constexpr float pi=std::numbers::pi_v<float>,turn=2*pi;
// What a script may ask of the camera: more than any product uses, and nothing the renderer has not been drawn from.
constexpr float widest_angle=2.6f,narrowest_angle=5*pi/180; // camera_projection's limit, and the least RLVa's viewer has
constexpr float farthest_offset=64,largest_scale=64,farthest_eye=256,farthest_look=512;
constexpr std::size_t most_sky_changes=4096;                // waiting, for an asset or a frame
constexpr auto asset_wait=std::chrono::seconds(30);

float bounded(double v,float low,float high) {return std::isfinite(v) ? float(std::clamp(v,double(low),double(high))) : low;}
float wrapped(float v) {v=std::fmod(v,1.f);return v<0 ? v+1 : v;} // a part of a turn, 0 to 1
float length(const DirectX::XMFLOAT3& a,const DirectX::XMFLOAT3& b) {return std::hypot(a.x-b.x,a.y-b.y,a.z-b.z);}
std::optional<Vec3> offset(std::string_view option) {
    auto v=vector(option);
    if(v)for(auto& c:*v)c=bounded(c,-farthest_offset,farthest_offset);
    return v;
}

// ---- The sky's values by the names scripts have for them. A script's value is (stored-base)/scale.
struct SkyValue {
    enum class Kind : std::uint8_t { number, colour, pair, image, sun_azimuth, sun_elevation, moon_azimuth, moon_elevation, east, altitude } kind;
    float* (*at)(Sky&)=nullptr;
    float scale=1,base=0;
    Uuid* (*image)(Sky&)=nullptr;
};
struct SkyName { std::string_view name; SkyValue value; };
using K=SkyValue::Kind;
#define PRISM_AT(member) +[](Sky& s) {return &s.member;}
#define PRISM_ARRAY(member) +[](Sky& s) {return s.member.data();}
#define PRISM_IMAGE(member) K::image,nullptr,1,0,+[](Sky& s) {return &s.textures.member;}
constexpr SkyName sky_names[]={
    {"ambient",{K::colour,PRISM_ARRAY(ambient),3}},
    {"bluedensity",{K::colour,PRISM_ARRAY(blue_density),2}},
    {"bluehorizon",{K::colour,PRISM_ARRAY(blue_horizon),2}},
    {"sunlightcolor",{K::colour,PRISM_ARRAY(sunlight_color),3}},
    {"cloudcolor",{K::colour,PRISM_ARRAY(cloud_color)}},
    {"clouddensity",{K::colour,PRISM_ARRAY(cloud_pos_density1)}},
    {"clouddetail",{K::colour,PRISM_ARRAY(cloud_pos_density2)}},
    {"cloudscroll",{K::pair,PRISM_ARRAY(cloud_scroll_rate)}},
    {"cloudcoverage",{K::number,PRISM_AT(cloud_shadow)}},
    {"cloudscale",{K::number,PRISM_AT(cloud_scale)}},
    {"cloudvariance",{K::number,PRISM_AT(cloud_variance)}},
    {"densitymultiplier",{K::number,PRISM_AT(density_multiplier),.001f}},
    {"distancemultiplier",{K::number,PRISM_AT(distance_multiplier)}},
    {"dropletradius",{K::number,PRISM_AT(droplet_radius)}},
    {"hazedensity",{K::number,PRISM_AT(haze_density)}},
    {"hazehorizon",{K::number,PRISM_AT(haze_horizon)}},
    {"icelevel",{K::number,PRISM_AT(ice_level)}},
    {"maxaltitude",{K::number,PRISM_AT(max_y)}},
    {"moisturelevel",{K::number,PRISM_AT(moisture_level)}},
    {"scenegamma",{K::number,PRISM_AT(gamma)}},
    {"moonbrightness",{K::number,PRISM_AT(moon_brightness)}},
    {"moonscale",{K::number,PRISM_AT(moon_scale)}},
    {"sunscale",{K::number,PRISM_AT(sun_scale)}},
    {"starbrightness",{K::number,PRISM_AT(star_brightness)}},
    {"sunglowsize",{K::number,PRISM_AT(glow[0]),-20,40}},
    {"sunglowfocus",{K::number,PRISM_AT(glow[2]),-5}},
    {"cloudtexture",{PRISM_IMAGE(cloud)}},
    {"moontexture",{PRISM_IMAGE(moon)}},
    {"suntexture",{PRISM_IMAGE(sun)}},
    {"sunazimuth",{K::sun_azimuth}},
    {"sunelevation",{K::sun_elevation}},
    {"moonazimuth",{K::moon_azimuth}},
    {"moonelevation",{K::moon_elevation}},
    // Older names, and RLV's own.
    {"sunmooncolor",{K::colour,PRISM_ARRAY(sunlight_color),3}},
    {"cloud",{K::colour,PRISM_ARRAY(cloud_pos_density1)}},
    {"cloudimage",{PRISM_IMAGE(cloud)}},
    {"moonimage",{PRISM_IMAGE(moon)}},
    {"sunimage",{PRISM_IMAGE(sun)}},
    {"sunazim",{K::sun_azimuth}},
    {"sunelev",{K::sun_elevation}},
    {"moonazim",{K::moon_azimuth}},
    {"moonelev",{K::moon_elevation}},
    {"moonnbrightness",{K::number,PRISM_AT(moon_brightness)}}, // as RLV's wiki prints it
    {"eastangle",{K::east}},
    {"sunmoonposition",{K::altitude}},
};
#undef PRISM_AT
#undef PRISM_ARRAY
#undef PRISM_IMAGE
// Those whose parts have a name of their own, one letter longer.
constexpr std::string_view parted_names[]={"ambient","bluedensity","bluehorizon","cloudcolor","cloud","clouddetail","sunmooncolor","cloudscroll"};
constexpr int whole=-1,intensity=3,no_part=-2;
struct SkyPlace { const SkyValue* value=nullptr; int part=whole; }; // part: 0 to 2, or `intensity`: the largest of the three
const SkyValue* sky_value(std::string_view name) {
    for(const auto& n:sky_names)if(n.name==name)return &n.value;
    return nullptr;
}
SkyPlace sky_place(std::string_view name) {
    if(const auto* value=sky_value(name))return {value};
    if(name.size()<2 || std::ranges::find(parted_names,name.substr(0,name.size()-1))==std::end(parted_names))return {};
    SkyPlace place{sky_value(name.substr(0,name.size()-1)),no_part};
    switch(name.back()) {
        case 'r': case 'x': place.part=0;break;
        case 'g': case 'y': place.part=1;break;
        case 'b': case 'd': place.part=2;break;
        case 'i': place.part=intensity;break;
    }
    if(place.value->kind==K::pair && place.part>1)place.part=no_part;
    return place;
}
// As stored: finite, and near enough the range for environment::bound to do the rest.
float stored(const SkyValue& value,double given) {return bounded(given*value.scale+value.base,-1e6f,1e6f);}
std::string six(float v) {return std::format("{:.6f}",v+0.f);}
// A direction's azimuth, anticlockwise from east (0 to a turn), and its elevation, in radians.
std::pair<float,float> polar(const environment::Quat& rotation) {
    const auto d=environment::rotate_x(rotation);
    float azimuth=std::hypot(d[0],d[1])>1e-6f ? std::atan2(d[1],d[0]) : 0.f;
    if(azimuth<0)azimuth+=turn;
    return {azimuth>=turn-1e-6f ? 0.f : azimuth,std::asin(std::clamp(d[2],-1.f,1.f))};
}
}

View::View(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {
    add_camera();add_sky();add_debug();
    engine_.on_change([this](const Change& change) {changed(change);});
    engine_.on_gone([this](const Uuid& object) {if(divisor_>1 && object==divisor_from_)set_divisor(1,object);});
}
void View::update(Clock::time_point) {
    if(sky_queue_.empty() && !draft_new_)return;
    run_sky();show_sky();
}
void View::reset() {
    forced_eye_.reset();forced_focus_.reset();forced_scale_.reset();forced_angle_.reset();angle_before_.reset();
    mode_.reset();look_.reset();return_=false;held_ratio_=1;
    sky_queue_.clear();draft_.reset();draft_new_=false;sun_set_.reset();
    if(auto* control=sky()) {control->lock(false);control->clear_scripted();}
    avatar_sex_.clear();set_divisor(1,{});
    refresh();
}
void View::changed(const Change& change) {
    const auto b=change.entry.behaviour;
    if(b<B::showself || b>B::setsphere)return;
    if(b==B::setenv)if(auto* control=sky()) {
        if(change.added) {
            // What was asked for before it is not part of the holder's copy; what others still wait for is not to arrive.
            run_sky();show_sky();
            std::erase_if(sky_queue_,[&](const SkyChange& c) {return c.object!=change.entry.object;});
            control->lock(true);
        } else if(!engine_.present(B::setenv)) {
            sky_queue_.clear();draft_.reset();draft_new_=false;control->lock(false);
        }
    }
    refresh();
}
// Everything here is asked as if nobody acted: a script's own limits hold what it forces as well, or the camera would be
// pulled back a frame later.
void View::refresh() {
    const Engine::Acting nobody(engine_,Uuid{});
    const auto value=[](std::optional<double> v,float low,float high) {return v ? std::optional(bounded(*v,low,high)) : std::nullopt;};
    constexpr float far=65536;
    head_near_=value(engine_.highest(B::setcam_avdistmin),0,far);head_far_=value(engine_.lowest(B::setcam_avdistmax),0,far);
    const auto origin_near=value(engine_.highest(B::setcam_origindistmin),0,far),origin_far=value(engine_.lowest(B::setcam_origindistmax),0,far);
    // RLVa's order: equal head limits hold the camera at that distance; else any origin limit sets the head's aside.
    const bool fixed=head_near_ && head_far_ && *head_near_==*head_far_;
    // @camdraw...: the camera stays well inside its first shell round the head, or it would look at it from the outside.
    const auto dark=value(engine_.highest(B::camdrawmin),.4f,far);
    from_origin_=!fixed && !dark && (origin_near || origin_far);
    far_=(from_origin_ ? origin_far : head_far_).value_or(unlimited);
    if(dark)far_=std::min(far_,*dark*.75f);
    near_=std::min((from_origin_ ? origin_near : head_near_).value_or(0),far_); // crossed, the greatest distance wins
    if(!distance_limited())held_ratio_=1; // hold(), which measures it, may not run again: the next zoom is an ordinary one
    angle_least_=value(engine_.highest(B::setcam_fovmin),narrowest_angle,widest_angle);
    angle_most_=value(engine_.lowest(B::setcam_fovmax),narrowest_angle,widest_angle);
    if(const bool limited=angle_least_ || angle_most_;limited!=angle_limited_) {
        angle_limited_=limited;
        if(limited)angle_before_=forced_angle_;else forced_angle_=std::exchange(angle_before_,std::nullopt);
    }
    mouselook_=engine_.held(B::setcam_mouselook) || head_near_.value_or(0)>0;
    if(const bool unlock=engine_.held(B::setcam_unlock);unlock!=unlock_) {
        unlock_=unlock;if(unlock) {return_=true;look_.reset();}
    }
    // Letting go of @setcam gives the camera back as it was.
    if(const bool held=engine_.held(B::setcam);held!=camera_held_) {
        camera_held_=held;
        if(!held) {forced_eye_.reset();forced_focus_.reset();forced_scale_.reset();(angle_limited_ ? angle_before_ : forced_angle_).reset();}
    }
    looks_=camera_held_ || engine_.held(B::setenv);
    for(auto b=std::size_t(B::setcam_avdistmin);b<=std::size_t(B::camdrawcolor) && !looks_;++b)looks_=engine_.held(B(b));
    for(const auto b:{B::showself,B::showselfhead,B::setoverlay,B::setsphere})looks_=looks_ || engine_.held(b);
    sky_locked_=engine_.held(B::setenv);
    place_rig();
}
void View::place_rig() {
    const Engine::Acting nobody(engine_,Uuid{});
    // The oldest of each that counts, else what was forced, else the usual.
    const auto oldest=[&](Behaviour b) -> const Entry* {const auto held=engine_.of(b);return held.empty() ? nullptr : held.front();};
    std::optional<Vec3> eye=forced_eye_,focus=forced_focus_;auto scale=forced_scale_;
    if(const auto* e=oldest(B::setcam_eyeoffset))eye=offset(e->option);
    if(const auto* e=oldest(B::setcam_focusoffset))focus=offset(e->option);
    if(const auto* e=oldest(B::setcam_eyeoffsetscale))scale=bounded(e->value.value_or(1),0,largest_scale);
    rig_.reset();
    if(eye || focus || scale) {
        rig_.emplace();
        if(eye)rig_->eye=*eye;
        if(focus)rig_->focus=*focus;
        if(scale)for(auto& c:rig_->eye)c=std::clamp(c**scale,-farthest_eye,farthest_eye);
    }
    acts();
}
void View::acts() {
    camera_acts_=distance_limited() || angle_limited_ || forced_angle_ || rig_ || mouselook_ || unlock_ || looks_ || mode_ || look_ || return_;
}

// ---- The camera

void View::add_camera() {
    engine_.on_force("setcam_eyeoffset",[this](const Call& call) {return force_offset(call,0);});
    engine_.on_force("setcam_eyeoffsetscale",[this](const Call& call) {return force_offset(call,1);});
    engine_.on_force("setcam_focusoffset",[this](const Call& call) {return force_offset(call,2);});
    engine_.on_force("setcam_fov",[this](const Call& call) {
        if(engine_.held_by_other(B::setcam,call.object))return Result::refused;
        double angle=default_view_angle;
        if(!call.option.empty()) {const auto given=number(call.option);if(!given || *given<=0)return Result::option;angle=*given;}
        forced_angle_=bounded(angle,narrowest_angle,widest_angle);
        acts();return Result::ok;
    });
    engine_.on_force("setcam_focus",[this](const Call& call) {return force_focus(call);});
    engine_.on_force("setcam_mode",[this](const Call& call) {
        std::optional<Mode> mode;
        if(call.option.empty() || call.option=="reset")mode=Mode::reset;
        else if(call.option=="thirdperson")mode=Mode::third_person;
        else if(call.option=="mouselook")mode=Mode::mouselook;
        if(!mode)return Result::option;
        if(*mode==Mode::mouselook && !mouselook_allowed())return Result::ok; // RLVa: understood, and nothing happens
        mode_=mode;look_.reset();acts();return Result::ok;
    });
    for(const auto* name:{"getcam_avdist","getcam_avdistmin","getcam_avdistmax","getcam_fov","getcam_fovmin","getcam_fovmax","getcam_zoom","getcam_zoommin","getcam_zoommax"})
        engine_.on_query(name,[this](const Call& call) {return camera_query(call);});
}
Result View::force_offset(const Call& call,int which) {
    if(engine_.held_by_other(B::setcam,call.object))return Result::refused;
    for(const auto b:{B::setcam_eyeoffset,B::setcam_eyeoffsetscale,B::setcam_focusoffset})if(engine_.present(b))return Result::refused;
    if(which==1) {
        const auto scale=call.option.empty() ? std::nullopt : number(call.option);
        if(!call.option.empty() && !scale)return Result::option;
        forced_scale_=scale ? std::optional(bounded(*scale,0,largest_scale)) : std::nullopt;
    } else {
        const auto given=call.option.empty() ? std::nullopt : offset(call.option);
        if(!call.option.empty() && !given)return Result::option;
        (which ? forced_focus_ : forced_eye_)=given;
    }
    place_rig();return Result::ok;
}
// "<id or x/y/z>[;<distance>[;<direction from it to the camera>]]"
Result View::force_focus(const Call& call) {
    const auto fields=split(call.option,';');
    if(fields.size()>3 || fields[0].empty())return Result::option;
    std::optional<double> distance;std::optional<Vec3> direction;
    if(fields.size()>1 && !fields[1].empty()) {distance=number(fields[1]);if(!distance || *distance<0)return Result::option;}
    if(fields.size()>2 && !fields[2].empty()) {
        direction=vector(fields[2]);if(!direction)return Result::option;
        // Made a unit in two steps: a script's numbers may be too large or small to square.
        const float largest=std::max({std::abs((*direction)[0]),std::abs((*direction)[1]),std::abs((*direction)[2])});
        if(!std::isfinite(largest))return Result::option;
        if(largest<1e-6f)direction.reset();
        else {for(auto& c:*direction)c/=largest;const float size=std::hypot((*direction)[0],(*direction)[1],(*direction)[2]);for(auto& c:*direction)c/=size;}
    }
    std::optional<Target> target;
    if(const auto id=session::parse_uuid(fields[0])) {
        if(access_.target)target=access_.target(*id);
        if(target && !distance)distance=std::max(target->size,.5f);
    } else {
        const auto at=vector(fields[0]);if(!at)return Result::option;
        for(const float c:*at)if(!(std::abs(c)<=8192))return Result::option;
        if(access_.place)if(const auto point=access_.place(*at))target=Target{*point};
    }
    if(!target || !access_.camera)return Result::failed;
    if(engine_.held(B::setcam_unlock))return Result::refused; // another's: its own lets it point the camera
    const auto camera=access_.camera();
    const auto& p=target->point;
    const float now=length(camera.position,p);
    if(!(now<=farthest_look))return Result::failed;
    // With no distance the camera stays as far as it is, and without a direction either it only turns.
    const float away=bounded(distance.value_or(0),0,farthest_look)>0 ? bounded(*distance,.05f,farthest_look) : now;
    Point to;
    if(direction)to={(*direction)[0],(*direction)[2],-(*direction)[1]};
    else if(now>.01f)to={(camera.position.x-p.x)/now,(camera.position.y-p.y)/now,(camera.position.z-p.z)/now};
    else {const auto ahead=camera_basis(camera).forward;to={-ahead.x,-ahead.y,-ahead.z};}
    const Look look{{p.x+to.x*away,p.y+to.y*away,p.z+to.z*away},p,target->anchor,target->origin};
    if(!std::isfinite(look.eye.x+look.eye.y+look.eye.z) || away<.01f)return Result::failed;
    if(!within(look.eye))return Result::refused;
    look_=look;mode_.reset();acts();return Result::ok;
}
float View::angle() const {
    float angle=forced_angle_.value_or(asked_angle_);
    if(angle_least_)angle=std::max(angle,*angle_least_);
    if(angle_most_)angle=std::min(angle,*angle_most_); // crossed, the greatest angle wins
    return angle;
}
std::optional<std::string> View::camera_query(const Call& call) const {
    if(!call.option.empty())return {};
    const auto text=[](std::optional<float> v) {return v ? std::format("{:.3f}",*v) : std::string();};
    const auto zoom=[&](std::optional<float> angle) {return text(angle ? std::optional(default_view_angle/ *angle) : std::nullopt);};
    const auto what=std::string_view(call.name).substr(7);
    if(what=="avdistmin")return text(head_near_);
    if(what=="avdistmax")return text(head_far_);
    if(what=="fovmin")return text(angle_least_);
    if(what=="fovmax")return text(angle_most_);
    if(what=="fov")return text(angle());
    // RLV's, the other way up: the most zoom is the least angle, as with @camzoommax.
    if(what=="zoom")return zoom(angle());
    if(what=="zoommin")return zoom(angle_most_);
    if(what=="zoommax")return zoom(angle_least_);
    return text(body_ && access_.camera ? length(access_.camera().position,body_->centre) : 0.f);
}
float View::view_angle(float asked,bool forced) {
    asked_angle_=std::isfinite(asked) ? asked : default_view_angle;
    if(forced)return angle();
    const auto kept=std::exchange(forced_angle_,std::nullopt);const float result=angle();
    forced_angle_=kept;return result;
}
float View::excess(const Point& eye) const {
    if(!body_ || !distance_limited())return 0;
    const float distance=length(eye,from_origin_ ? body_->origin : body_->head);
    return std::isfinite(distance) ? std::max({near_-distance,distance-far_,0.f}) : unlimited;
}
void View::hold(Camera& camera,bool asked) {
    if(asked)held_ratio_=1;
    if(!asked) {
        if(angle_least_)camera.fov=std::max(camera.fov,*angle_least_);
        if(angle_most_)camera.fov=std::min(camera.fov,*angle_most_);
    }
    if(!body_ || !distance_limited())return;
    const auto& from=from_origin_ ? body_->origin : body_->head;
    auto& eye=camera.position;
    const float distance=length(eye,from);
    if(!std::isfinite(distance)) {eye=from;return;}
    const float kept=std::clamp(distance,near_,far_);
    if(asked && kept!=distance)held_ratio_=distance>.001f ? kept/distance : 2.f;
    if(std::abs(kept-distance)<1e-5f)return;
    if(distance>1e-4f) {const float k=kept/distance;eye={from.x+(eye.x-from.x)*k,from.y+(eye.y-from.y)*k,from.z+(eye.z-from.z)*k};}
    else {const auto ahead=camera_basis(camera).forward;eye={from.x-ahead.x*kept,from.y-ahead.y*kept,from.z-ahead.z*kept};}
}
bool View::zoom_allowed(float notches) const {
    if(!distance_limited())return true;
    if(near_>=far_)return false;
    return !(notches<0 && held_ratio_<1) && !(notches>0 && held_ratio_>1);
}
std::optional<View::Mode> View::take_mode() {const auto mode=std::exchange(mode_,std::nullopt);if(mode)acts();return mode;}
std::optional<View::Look> View::take_look() {const auto look=std::exchange(look_,std::nullopt);if(look)acts();return look;}
bool View::take_return() {const bool back=std::exchange(return_,false);if(back)acts();return back;}
void View::release_camera() {
    if(!engine_.held(B::setdebug))set_divisor(1,{});
    if(camera_held_)return;
    forced_eye_.reset();forced_focus_.reset();forced_scale_.reset();forced_angle_.reset();angle_before_.reset();
    place_rig();
}

// ---- The sky

void View::add_sky() {
    engine_.on_force_family("setenv_",[this](const Call& call) {return force_sky(call);});
    engine_.on_query_family("getenv_",[this](const Call& call) {return sky_query(call);});
}
Result View::force_sky(const Call& call) {
    const auto name=std::string_view(call.name).substr(7);
    const std::string_view option=call.option;
    SkyChange change;change.object=call.object;
    auto* control=sky();
    if(name=="daytime" || name=="reset") {
        const auto at=name=="reset" ? std::optional(-1.) : whole_number(option);
        if(!at || (*at!=-1 && !(*at>=0 && *at<=1)))return Result::option;
        if(*at==-1)change.kind=SkyChange::Kind::shared;
        else {change.kind=SkyChange::Kind::moment;change.moment=float(*at);}
    }
    else if(name=="asset" || name=="preset" || name=="daycycle") {
        change.kind=SkyChange::Kind::asset;
        if(option.empty())return Result::option;
        if(const auto id=session::parse_uuid(option)) {if(*id==Uuid{})return Result::option;change.asset=session::inventory_uuid(*id);}
        else if(name=="asset")return Result::option;
        else {
            // By name, one of the person's own before the Library's.
            const auto kind=name=="preset" ? environment::Kind::sky : environment::Kind::day;
            if(control)for(const auto& item:control->items().items)if(item.kind==kind && lower(item.name)==option) {change.asset=item.asset;break;}
        }
    }
    else {
        const auto place=sky_place(name);
        if(!place.value || place.part==no_part)return Result::unknown;
        const auto* value=place.value;
        if(value->kind==K::image) {
            const auto id=session::parse_uuid(option);if(!id)return Result::option;
            change.edit=[value,id=*id](Sky& s) {*value->image(s)=id;};
        }
        else if(place.part==whole && (value->kind==K::colour || value->kind==K::pair)) {
            // "/" is RLVa's, ";" RLV's.
            const auto fields=split(option,option.find('/')!=option.npos ? '/' : ';');
            const std::size_t count=value->kind==K::pair ? 2 : 3;
            if(fields.size()!=count)return Result::option;
            std::array<float,3> v{};
            for(std::size_t i=0;i<count;++i) {const auto n=number(fields[i]);if(!n)return Result::option;v[i]=stored(*value,*n);}
            change.edit=[value,v,count](Sky& s) {std::copy_n(v.begin(),count,value->at(s));};
        }
        else {
            const auto given=number(option);if(!given)return Result::option;
            const float radians=bounded(*given,-1e4f,1e4f);
            switch(value->kind) {
                case K::number: case K::colour: case K::pair: {
                    const float v=stored(*value,*given);
                    if(place.part==intensity)change.edit=[value,v](Sky& s) {
                        // The old editor's intensity: the largest of the three, which carries the others with it.
                        auto* c=value->at(s);const float largest=std::max({c[0],c[1],c[2]});
                        for(int i=0;i<3;++i)c[i]=largest>1e-6f ? c[i]*v/largest : v;
                    };
                    else change.edit=[value,v,i=std::max(place.part,0)](Sky& s) {value->at(s)[i]=v;};
                    break;
                }
                case K::sun_azimuth: change.edit=[radians](Sky& s) {s.sun_rotation=environment::from_azimuth_altitude(radians,polar(s.sun_rotation).second);};break;
                case K::moon_azimuth: change.edit=[radians](Sky& s) {s.moon_rotation=environment::from_azimuth_altitude(radians,polar(s.moon_rotation).second);};break;
                case K::sun_elevation: change.edit=[e=std::clamp(radians,-pi/2,pi/2)](Sky& s) {s.sun_rotation=environment::from_azimuth_altitude(polar(s.sun_rotation).first,e);};break;
                case K::moon_elevation: change.edit=[e=std::clamp(radians,-pi/2,pi/2)](Sky& s) {s.moon_rotation=environment::from_azimuth_altitude(polar(s.moon_rotation).first,e);};break;
                case K::east: change.edit=[this,v=radians*turn](Sky& s) {turn_sun(s,v,{});};break;
                case K::altitude: change.edit=[this,v=radians*turn](Sky& s) {turn_sun(s,{},v);};break;
                default: return Result::unknown;
            }
        }
    }
    if(!control)return Result::failed;
    if(engine_.held_by_other(B::setenv,call.object) || sky_queue_.size()>=most_sky_changes)return Result::refused;
    if(change.kind==SkyChange::Kind::asset) {
        if(change.asset.empty() || !control->asset(change.asset,true))return Result::failed;
        change.until=Clock::now()+asset_wait;
    }
    sky_queue_.push_back(std::move(change));
    return Result::ok;
}
// The old controls: an azimuth clockwise from east, and an altitude that goes on past the top. The moon stands opposite.
void View::turn_sun(Sky& sky,std::optional<float> east,std::optional<float> altitude) {
    const auto now=sun_angles(sky);
    SunSet set{east.value_or(now.first),altitude.value_or(now.second)};
    sky.sun_rotation=set.rotation=environment::from_azimuth_altitude(-set.east,set.altitude);
    sky.moon_rotation=environment::from_azimuth_altitude(pi-set.east,-set.altitude);
    sun_set_=set;
}
std::pair<float,float> View::sun_angles(const Sky& sky) const {
    if(sun_set_ && sun_set_->rotation==sky.sun_rotation)return {sun_set_->east,sun_set_->altitude};
    const auto [azimuth,elevation]=polar(sky.sun_rotation);
    return {-azimuth,elevation};
}
// A copy of what is drawn, holding still: false while that is not known, until the next frame.
bool View::draft_from_shown(environment::Control& control) {
    if(const auto& layer=control.scripted();layer && layer->sky) {draft_=*layer->sky;draft_water_=layer->water;return true;}
    if(!control.shown_current())return false;
    const auto layer=control.drawn();
    if(layer.sky)draft_=*layer.sky;
    else {
        const auto day=access_.day ? access_.day() : nullptr;
        draft_=day ? environment::sample_sky(*day,.5f).value_or(environment::default_sky()) : environment::default_sky();
    }
    draft_water_=layer.water;
    return true;
}
void View::run_sky() {
    auto* control=sky();
    if(!control) {sky_queue_.clear();return;}
    // Another took its place (the person chose one, a teleport, a relog): it is no longer what the next change begins from.
    if(draft_ && !draft_new_ && (!control->scripted() || control->scripted()->revision!=draft_revision_))draft_.reset();
    while(!sky_queue_.empty()) {
        auto& change=sky_queue_.front();
        switch(change.kind) {
            case SkyChange::Kind::shared: draft_.reset();draft_new_=false;control->clear_scripted();break;
            case SkyChange::Kind::moment: {
                const auto day=access_.day ? access_.day() : nullptr;
                auto found=day ? environment::sample_sky(*day,change.moment) : std::nullopt;
                if(!found)break;
                const auto water=environment::sample_water(*day,change.moment);
                draft_=std::move(*found);draft_->next={};draft_->texture_blend=0;
                draft_water_=water ? std::make_shared<const environment::Water>(*water) : nullptr;draft_new_=true;
                break;
            }
            case SkyChange::Kind::asset: {
                const auto* asset=control->asset(change.asset);
                if(asset && asset->pending && Clock::now()<*change.until)return;
                // It may have been long on its way: whether its object still may is asked again.
                if(!asset || !asset->settings || engine_.held_by_other(B::setenv,change.object))break;
                const auto& found=*asset->settings;
                if(found.day) {
                    environment::Layer layer;layer.day=found.day;layer.name=found.name;
                    const auto land=control->shared();
                    if(const auto& around=land.parcel ? land.parcel : land.region;around && around->day_length>0) {layer.day_length=around->day_length;layer.day_offset=around->day_offset;}
                    draft_.reset();draft_new_=false;control->set_scripted(std::move(layer));
                    break;
                }
                if((!found.sky || !found.water) && !draft_ && !draft_from_shown(*control))return;
                if(found.sky)draft_=*found.sky;
                if(found.water)draft_water_=found.water;
                draft_new_=true;break;
            }
            case SkyChange::Kind::edit:
                if(!draft_ && !draft_from_shown(*control))return;
                change.edit(*draft_);environment::bound(*draft_);draft_new_=true;break;
        }
        sky_queue_.pop_front();
    }
}
void View::show_sky() {
    auto* control=sky();
    if(!control || !draft_new_ || !draft_)return;
    environment::Layer layer;layer.sky=std::make_shared<const Sky>(*draft_);layer.water=draft_water_;
    control->set_scripted(std::move(layer));
    draft_revision_=control->scripted()->revision;draft_new_=false;
}
std::optional<std::string> View::sky_query(const Call& call) {
    const auto name=std::string_view(call.name).substr(7);
    if(name=="asset" || name=="preset" || name=="daycycle")return silent;
    auto* control=sky();
    if(name=="daytime") {
        if(!control)return "-1.000000";
        run_sky();
        const auto& shown=control->shown();
        const bool still=draft_ || (control->scripted() ? control->scripted()->fixed() :
            shown.sky && (!shown.day_position || shown.source==environment::Shown::Source::preset) && shown.source!=environment::Shown::Source::script);
        return still ? "2.000000" : "-1.000000"; // 2 changes nothing when it is sent back
    }
    const auto place=sky_place(name);
    if(!place.value)return {};
    if(place.part==no_part)return silent; // a part no such value has
    if(!control)return {};
    // What was asked for so far, shown or not yet.
    run_sky();
    auto s=draft_ ? *draft_ : control->scripted() && control->scripted()->sky ? *control->scripted()->sky :
        control->shown().sky ? *control->shown().sky : environment::default_sky();
    const auto& value=*place.value;
    const auto given=[&](float stored) {return six((stored-value.base)/value.scale);};
    switch(value.kind) {
        case K::image: return session::inventory_uuid(*value.image(s));
        case K::sun_azimuth: return six(polar(s.sun_rotation).first);
        case K::sun_elevation: return six(polar(s.sun_rotation).second);
        case K::moon_azimuth: return six(polar(s.moon_rotation).first);
        case K::moon_elevation: return six(polar(s.moon_rotation).second);
        case K::east: return six(wrapped(sun_angles(s).first/turn));
        case K::altitude: return six(wrapped(sun_angles(s).second/turn));
        default: break;
    }
    const auto* v=value.at(s);
    if(place.part==intensity)return given(std::max({v[0],v[1],v[2]}));
    if(place.part!=whole || value.kind==K::number)return given(v[std::max(place.part,0)]);
    std::string text=given(v[0])+"/"+given(v[1]);
    if(value.kind==K::colour)text+="/"+given(v[2]);
    return text;
}

// ---- Debug settings: the few there are, whatever the case of the name

void View::set_divisor(unsigned by,const Uuid& object) {
    const auto before=divisor_>1 ? std::optional(divisor_from_) : std::nullopt;
    divisor_=by;divisor_from_=by>1 ? object : Uuid{};
    if(before && *before!=divisor_from_)engine_.keep(*before,false);
    if(by>1)engine_.keep(object,true);
}
void View::add_debug() {
    engine_.on_force_family("setdebug_",[this](const Call& call) {
        const auto name=std::string_view(call.name).substr(9);
        if(name!="avatarsex" && name!="renderresolutiondivisor")return Result::unknown;
        if(engine_.held_by_other(B::setdebug,call.object))return Result::refused;
        if(name=="avatarsex") {if(call.option.empty())return Result::option;avatar_sex_=std::string(cut_utf8(call.option,64));return Result::ok;}
        const auto by=whole_number(call.option);
        if(!by || *by<1 || *by!=std::floor(*by))return Result::option;
        set_divisor(unsigned(std::min(*by,256.)),call.object);return Result::ok;
    });
    engine_.on_query_family("getdebug_",[this](const Call& call) -> std::optional<std::string> {
        const auto name=std::string_view(call.name).substr(9);
        if(name=="avatarsex")return !avatar_sex_.empty() ? avatar_sex_ : access_.male && access_.male().value_or(false) ? "1" : "0";
        if(name=="aspectratio")return std::format("{:.3f}",access_.aspect ? bounded(access_.aspect(),0,1000) : 0.f);
        if(name=="renderresolutiondivisor")return std::to_string(divisor_);
        if(name=="restrainedloveforbidgivetorlv" || name=="restrainedlovenosetenv")return "0"; // Prism has neither
        if(name=="windlightuseatmosshaders")return "1";
        return {};
    });
}
}
