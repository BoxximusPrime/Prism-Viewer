#include "script_camera.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace prism {
namespace {
using session::Vec3;
// The reference viewer's limits (llfollowcam.cpp); the eye stays within 50 m of the subject (MAX_CAMERA_DISTANCE_FROM_AGENT).
constexpr float max_distance=50.f,min_distance=.5f;
Vec3 add(const Vec3& a,const Vec3& b) {return {a[0]+b[0],a[1]+b[1],a[2]+b[2]};}
Vec3 sub(const Vec3& a,const Vec3& b) {return {a[0]-b[0],a[1]-b[1],a[2]-b[2]};}
Vec3 scale(const Vec3& a,float s) {return {a[0]*s,a[1]*s,a[2]*s};}
Vec3 lerp(const Vec3& a,const Vec3& b,float t) {return add(a,scale(sub(b,a),t));}
float length(const Vec3& a) {return std::sqrt(a[0]*a[0]+a[1]*a[1]+a[2]*a[2]);}
world::Rotation inverse(const world::Rotation& q) {return {-q[0],-q[1],-q[2],q[3]};}
bool finite(const Vec3& a) {return std::isfinite(a[0]) && std::isfinite(a[1]) && std::isfinite(a[2]);}
}

void FollowCamSources::apply(const session::FollowCamChange& change) {
    if(change.clear) {
        if(change.source==session::Uuid{}) {params_.clear();stack_.clear();}
        else {params_.erase(change.source);std::erase(stack_,change.source);}
        return;
    }
    auto& p=params_[change.source];
    std::optional<Vec3> position,focus,offset;
    const auto component=[](std::optional<Vec3>& vector,int index,float value){if(!vector)vector=Vec3{};(*vector)[index]=value;};
    // CAMERA_* rules, as LSL numbers them; vectors arrive as their X, Y and Z rules.
    for(const auto& [type,value]:change.properties) switch(type) {
        case 0: p.pitch=std::clamp(value,-45.f,80.f);break;
        case 2: case 3: case 4: component(offset,type-2,value);break;
        case 5: p.position_lag=std::clamp(value,0.f,3.f);break;
        case 6: p.focus_lag=std::clamp(value,0.f,3.f);break;
        case 7: p.distance=std::clamp(value,min_distance,max_distance);break;
        case 8: p.behindness_angle=std::clamp(value,0.f,180.f);break;
        case 9: p.behindness_lag=std::clamp(value,0.f,3.f);break;
        case 10: p.position_threshold=std::clamp(value,0.f,4.f);break;
        case 11: p.focus_threshold=std::clamp(value,0.f,4.f);break;
        case 12: std::erase(stack_,change.source);if(value!=0)stack_.push_back(change.source);break;
        case 14: case 15: case 16: component(position,type-14,value);break;
        case 18: case 19: case 20: component(focus,type-18,value);break;
        case 21: p.position_locked=value!=0;break;
        case 22: p.focus_locked=value!=0;break;
        default: break;
    }
    if(position)p.position=*position;
    if(focus)p.focus=*focus;
    if(offset)for(int i=0;i<3;++i)p.focus_offset[i]=std::clamp((*offset)[i],-10.f,10.f);
}
const FollowCamParams* FollowCamSources::active() const {
    if(stack_.empty())return nullptr;
    const auto found=params_.find(stack_.back());return found==params_.end() ? nullptr : &found->second;
}

void FollowCamera::reset(const Vec3& position,const Vec3& focus) {
    position_=position;focus_=focus;placed_position_.reset();placed_focus_.reset();fresh_=true;
}
void FollowCamera::update(const FollowCamParams& p,const world::Pose& subject,const Vec3& origin,float seconds) {
    if(!finite(subject.position) || !std::isfinite(seconds))return;
    seconds=std::clamp(seconds,0.f,.25f);
    // A lag is a half-life: the share of the way covered this frame.
    const auto pull=[&](float lag){return lag<=0 ? 1.f : std::clamp(1.f-std::exp2(-seconds/lag),0.f,1.f);};
    subject_=subject;
    const auto to_subject=inverse(subject.rotation);
    if(p.distance!=distance_param_) {distance_param_=p.distance;distance_=p.distance;}
    // CAMERA_POSITION and CAMERA_FOCUS move the camera there once each time they change.
    if(p.position && p.position!=placed_position_) {placed_position_=p.position;position_=add(*p.position,origin);}
    if(p.focus && p.focus!=placed_focus_) {placed_focus_=p.focus;focus_=add(*p.focus,origin);}
    const Vec3 target=add(subject.position,world::rotate(subject.rotation,p.focus_offset));
    const float relax=fresh_ ? 1.f : pull(.05f);fresh_=false;
    if(p.focus_locked) relative_focus_=world::rotate(to_subject,sub(focus_,subject.position));
    else {
        // The focus waits until the subject is past the threshold from it, then trails it to the threshold's edge.
        const auto gap=sub(target,focus_);const float distance=length(gap);
        if(distance>p.focus_threshold && distance>1e-4f)
            focus_=lerp(focus_,add(focus_,scale(gap,(distance-p.focus_threshold)/distance)),pull(p.focus_lag));
        relative_focus_=lerp(relative_focus_,world::rotate(to_subject,sub(focus_,subject.position)),relax);
    }
    if(p.position_locked) relative_position_=world::rotate(to_subject,sub(position_,subject.position));
    else {
        // The ideal eye keeps the camera's bearing on the subject, `distance` away and `pitch` above it.
        const auto to_target=sub(target,position_);const float reach=length(to_target);
        const float flat=std::hypot(to_target[0],to_target[1]);
        const Vec3 bearing=flat<1e-4f ? Vec3{0,0,1} : Vec3{to_target[0]/flat,to_target[1]/flat,0};
        const float pitch=p.pitch*std::numbers::pi_v<float>/180.f;
        const Vec3 ideal=sub(target,scale({bearing[0]*std::cos(pitch),bearing[1]*std::cos(pitch),-std::sin(pitch)},distance_));
        const auto gap=sub(ideal,position_);const float distance=length(gap);
        if(distance>p.position_threshold && distance>1e-4f)
            position_=lerp(position_,add(position_,scale(gap,(distance-p.position_threshold)/distance)),pull(p.position_lag));
        if(reach>max_distance) position_=sub(target,scale(to_target,max_distance/reach));
        // Behindness: an eye further round than the angle from behind the subject swings back toward behind it.
        if(p.behindness_angle<179.f) {
            const float dx=position_[0]-focus_[0],dy=position_[1]-focus_[1],around=std::hypot(dx,dy);
            const auto back=world::rotate(subject.rotation,{-1,0,0});
            if(around>1e-4f && std::hypot(back[0],back[1])>1e-4f) {
                const float behind=std::atan2(back[1],back[0]);
                const float offset=std::remainder(std::atan2(dy,dx)-behind,2.f*std::numbers::pi_v<float>);
                const float angle=std::abs(offset)*180.f/std::numbers::pi_v<float>,limit=p.behindness_angle;
                if(angle>limit) {
                    const float keep=1.f-(angle-limit)/angle*pull(p.behindness_lag),heading=behind+offset*keep;
                    position_[0]=focus_[0]+around*std::cos(heading);position_[1]=focus_[1]+around*std::sin(heading);
                }
            }
        }
        relative_position_=lerp(relative_position_,world::rotate(to_subject,sub(position_,subject.position)),relax);
    }
}
Vec3 FollowCamera::position() const {return add(subject_.position,world::rotate(subject_.rotation,relative_position_));}
Vec3 FollowCamera::focus() const {return add(subject_.position,world::rotate(subject_.rotation,relative_focus_));}
void FollowCamera::zoom(float notches) {
    if(std::isfinite(notches))distance_=std::clamp(distance_*std::exp2(-notches*.25f),min_distance,max_distance);
}

void ScriptCamera::seat(const session::SitResponse& response) {
    // As the reference viewer: a seat whose eye and focus offsets meet has no camera of its own.
    if(length(sub(response.eye,response.at))>.001f) sit_=response; else sit_.reset();
}
std::optional<ScriptCamera::View> ScriptCamera::update(const world::Pose& subject,const std::optional<world::Pose>& seat_root,
                                                       const Vec3& origin,const Vec3& camera,float seconds) {
    // The seat's camera lasts until the avatar stands; it arrives before the avatar is seated.
    if(seat_root) seated_=true; else if(seated_) {seated_=false;sit_.reset();}
    if(const auto* params=sources_.active()) {
        if(!following_) {follow_.reset(camera,add(subject.position,world::rotate(subject.rotation,params->focus_offset)));following_=true;}
        follow_.update(*params,subject,origin,seconds);
        const View view{follow_.position(),follow_.focus()};
        if(finite(view.position) && finite(view.focus) && length(sub(view.focus,view.position))>1e-3f) return view;
        return {};
    }
    following_=false;
    if(seat_root && sit_)
        return View{add(seat_root->position,world::rotate(seat_root->rotation,sit_->eye)),add(seat_root->position,world::rotate(seat_root->rotation,sit_->at))};
    return {};
}
}
