#include "finite.h"
#include "camera.h"
#include "view_distance.h"
#include <algorithm>
#include <cmath>
#include <immintrin.h>
#include <numbers>
#include <utility>

namespace prism {
using namespace DirectX;
namespace {
XMVECTOR forward(const Camera& c) {
    return XMVectorSet(std::sin(c.yaw)*std::cos(c.pitch),std::sin(c.pitch),std::cos(c.yaw)*std::cos(c.pitch),0);
}
bool finite(const XMFLOAT3& p) {return is_finite(p.x) && is_finite(p.y) && is_finite(p.z);}
}
CameraBasis camera_basis(const Camera& c) {
    const float sy=std::sin(c.yaw),cy=std::cos(c.yaw),sp=std::sin(c.pitch),cp=std::cos(c.pitch);
    const float sr=std::sin(c.roll),cr=std::cos(c.roll);
    const XMFLOAT3 right{-cy,0,sy},up{-sy*sp,cp,-cy*sp};
    return {{sy*cp,sp,cy*cp},{right.x*cr+up.x*sr,right.y*cr+up.y*sr,right.z*cr+up.z*sr},{up.x*cr-right.x*sr,up.y*cr-right.y*sr,up.z*cr-right.z*sr}};
}
XMMATRIX camera_view(const Camera& camera) {
    if(camera.roll==0)return XMMatrixLookToRH(XMLoadFloat3(&camera.position),forward(camera),XMVectorSet(0,1,0,0));
    const auto basis=camera_basis(camera);
    return XMMatrixLookToRH(XMLoadFloat3(&camera.position),XMLoadFloat3(&basis.forward),XMLoadFloat3(&basis.up));
}
XMMATRIX camera_projection(const Camera& camera,unsigned width,unsigned height) {
    const float fov=is_finite(camera.fov) ? std::clamp(camera.fov,.02f,2.6f) : default_camera_fov;
    const float near=is_finite(camera.near_clip) ? std::clamp(camera.near_clip,.01f,1.f) : .1f;
    return XMMatrixPerspectiveFovRH(fov,float(width)/float(height),near,world_far_clip);
}
XMMATRIX eye_relative(const XMFLOAT4X4& world,const XMFLOAT3& eye) {
    // Nearby single-precision numbers subtract exactly, so this keeps all the precision the placement has.
    auto result=XMLoadFloat4x4(&world);
    result.r[3]=XMVectorSubtract(result.r[3],XMVectorSet(eye.x,eye.y,eye.z,0));
    return result;
}
XMFLOAT4X4 eye_relative_clip(const XMFLOAT4X4& clip,const XMFLOAT3& eye) {
    // Translation by the eye, then `clip`. The terms cancel, so they are summed in double precision.
    auto result=clip;
    for(unsigned column=0;column<4;++column)
        result.m[3][column]=float(double(eye.x)*clip.m[0][column]+double(eye.y)*clip.m[1][column]+
                                  double(eye.z)*clip.m[2][column]+double(clip.m[3][column]));
    return result;
}
ViewFrustum::ViewFrustum(FXMMATRIX view_projection) {
    const auto columns=XMMatrixTranspose(view_projection);
    const XMVECTOR planes[]{columns.r[3]+columns.r[0],columns.r[3]-columns.r[0],
        columns.r[3]+columns.r[1],columns.r[3]-columns.r[1],columns.r[2],columns.r[3]-columns.r[2]};
    for (unsigned i=0;i<6;++i) {
        XMStoreFloat4(&planes_[i],XMPlaneNormalize(planes[i]));
        nx_[i]=planes_[i].x;ny_[i]=planes_[i].y;nz_[i]=planes_[i].z;d_[i]=planes_[i].w;
    }
}
ViewFrustum::ViewFrustum(FXMMATRIX view_projection,const Camera& camera) : ViewFrustum(view_projection) {
    eye_=camera.position;
    draw_range_=bounded_draw_distance(camera.draw_distance);
}
bool ViewFrustum::intersects(XMFLOAT4 sphere) const {
    if (!is_finite(sphere.x) || !is_finite(sphere.y) || !is_finite(sphere.z) ||
        !is_finite(sphere.w) || sphere.w<0) return true;
    if (draw_range_ && !sphere_in_draw_range(sphere.x-eye_.x,sphere.y-eye_.y,sphere.z-eye_.z,sphere.w,draw_range_)) return false;
    if(packed.load(std::memory_order_relaxed)) {
        const auto distance=_mm256_add_ps(
            _mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(nx_),_mm256_set1_ps(sphere.x)),_mm256_mul_ps(_mm256_loadu_ps(ny_),_mm256_set1_ps(sphere.y))),
            _mm256_add_ps(_mm256_mul_ps(_mm256_loadu_ps(nz_),_mm256_set1_ps(sphere.z)),_mm256_loadu_ps(d_)));
        return !_mm256_movemask_ps(_mm256_cmp_ps(distance,_mm256_set1_ps(-sphere.w-.001f),_CMP_LT_OQ));
    }
    const auto point=XMVectorSet(sphere.x,sphere.y,sphere.z,1);
    for (const auto& plane:planes_)
        if (XMVectorGetX(XMVector4Dot(XMLoadFloat4(&plane),point)) < -sphere.w-.001f) return false;
    return true;
}
std::optional<XMFLOAT3> camera_surface(const Camera& camera,int x,int y,float depth,unsigned width,unsigned height,XMFLOAT2 jitter) {
    if(!width || !height || x<0 || y<0 || unsigned(x)>=width || unsigned(y)>=height ||
       !is_finite(depth) || depth<0 || depth>=1) return {};
    XMFLOAT3 point;
    // Unproject around the eye to avoid cancellation from large world translations.
    auto origin=camera;origin.position={};
    XMStoreFloat3(&point,XMVector3Unproject(XMVectorSet(float(x)+.5f-jitter.x,float(y)+.5f-jitter.y,depth,0),0,0,float(width),float(height),0,1,
        camera_projection(camera,width,height),camera_view(origin),XMMatrixIdentity())+XMLoadFloat3(&camera.position));
    return finite(point) ? std::optional{point} : std::nullopt;
}
Camera CameraSmoothing::view(const Camera& target) const {
    auto camera=smoothed_.value_or(target);
    camera.draw_distance=target.draw_distance;
    return camera;
}
Camera CameraSmoothing::update(const Camera& target,float seconds,float half_life,std::optional<XMFLOAT3> anchor) {
    half_life=bounded_camera_smoothing(half_life);
    if(anchor && !finite(*anchor)) anchor.reset();
    const auto previous=std::exchange(anchor_,anchor);
    if(!smoothed_ || half_life==0 || !is_finite(seconds) || seconds<=0) {
        smoothed_=target;
        return target;
    }
    const float blend=1.f-std::exp2(-seconds/half_life);
    auto& camera=*smoothed_;
    if(anchor && previous) XMStoreFloat3(&camera.position,XMLoadFloat3(&camera.position)+XMLoadFloat3(&*anchor)-XMLoadFloat3(&*previous));
    XMStoreFloat3(&camera.position,XMVectorLerp(XMLoadFloat3(&camera.position),XMLoadFloat3(&target.position),blend));
    constexpr float turn=2.f*std::numbers::pi_v<float>;
    camera.yaw=std::remainder(camera.yaw+std::remainder(target.yaw-camera.yaw,turn)*blend,turn);
    camera.pitch+=(target.pitch-camera.pitch)*blend;
    camera.roll=std::remainder(camera.roll+std::remainder(target.roll-camera.roll,turn)*blend,turn);
    camera.fov+=(target.fov-camera.fov)*blend;
    return view(target);
}
bool FreeCamera::focus(const Camera& camera,const XMFLOAT3& point) {
    if(!finite(point) || !finite(camera.position) || !is_finite(camera.yaw) || !is_finite(camera.pitch)) return false;
    const auto delta=XMLoadFloat3(&point)-XMLoadFloat3(&camera.position);
    const auto distance=XMVectorGetX(XMVector3Length(delta));
    if(!is_finite(distance) || distance<.0001f) return false;
    if(!focus_) XMStoreFloat3(&visible_focus_,XMLoadFloat3(&camera.position)+forward(camera)*distance);
    returning_=false;
    focus_start_=camera;focus_start_target_=visible_focus_;focus_elapsed_=0;
    focus_=point;goal_=camera;anchor_={};
    goal_.yaw=std::atan2(point.x-camera.position.x,point.z-camera.position.z);
    goal_.pitch=std::asin(std::clamp((point.y-camera.position.y)/distance,-1.f,1.f));
    return true;
}
bool FreeCamera::approach(const Camera& camera,const XMFLOAT3& point,float distance) {
    if(!focus(camera,point))return false;
    const auto delta=XMLoadFloat3(&point)-XMLoadFloat3(&camera.position);
    const float length=XMVectorGetX(XMVector3Length(delta));
    if(is_finite(distance) && distance>0 && length>distance)XMStoreFloat3(&goal_.position,XMLoadFloat3(&point)-delta/length*distance);
    return true;
}
bool FreeCamera::look(const Camera& camera,const XMFLOAT3& eye,const XMFLOAT3& point) {
    if(!finite(eye) || !finite(point))return false;
    const float distance=XMVectorGetX(XMVector3Length(XMLoadFloat3(&point)-XMLoadFloat3(&eye)));
    if(!is_finite(distance) || distance<.01f || !focus(camera,point))return false;
    // Straight up or down has no heading: as an orbit, it stops a degree short.
    constexpr float limit=89.f*std::numbers::pi_v<float>/180.f;
    if(std::hypot(point.x-eye.x,point.z-eye.z)>.0001f)goal_.yaw=std::atan2(point.x-eye.x,point.z-eye.z);
    else goal_.yaw=camera.yaw;
    goal_.pitch=std::clamp(std::asin(std::clamp((point.y-eye.y)/distance,-1.f,1.f)),-limit,limit);
    XMStoreFloat3(&goal_.position,XMLoadFloat3(&point)-forward(goal_)*distance);
    return true;
}
void FreeCamera::update_anchor(const std::optional<XMFLOAT3>& origin) {
    if(!anchor_.id || !focus_)return;
    if(!origin || !finite(*origin)) {anchor_={};return;}
    const auto movement=XMLoadFloat3(&*origin)-XMLoadFloat3(&anchor_origin_);
    XMStoreFloat3(&*focus_,XMLoadFloat3(&*focus_)+movement);
    XMStoreFloat3(&goal_.position,XMLoadFloat3(&goal_.position)+movement);
    anchor_origin_=*origin;
}
void FreeCamera::return_to_avatar(const Camera& camera) {
    if(!focus_) return;
    focus_.reset();anchor_={};returning_=true;focus_start_=camera;focus_elapsed_=0;
}
void FreeCamera::follow(Camera& camera,const Camera& avatar,float seconds) {
    if(active()) return;
    if(!returning_) {const auto range=camera.draw_distance;camera=avatar;camera.draw_distance=range;return;}
    if(!is_finite(seconds) || seconds<=0) return;
    focus_elapsed_=std::min(.4f,focus_elapsed_+seconds);
    const float t=focus_elapsed_/.4f,amount=t*t*(3.f-2.f*t);
    XMStoreFloat3(&camera.position,XMVectorLerp(XMLoadFloat3(&focus_start_.position),XMLoadFloat3(&avatar.position),amount));
    camera.yaw=std::remainder(focus_start_.yaw+std::remainder(avatar.yaw-focus_start_.yaw,2.f*std::numbers::pi_v<float>)*amount,
                             2.f*std::numbers::pi_v<float>);
    camera.pitch=focus_start_.pitch+(avatar.pitch-focus_start_.pitch)*amount;
    if(focus_elapsed_>=.4f) {const auto range=camera.draw_distance;camera=avatar;camera.draw_distance=range;returning_=false;}
}
void FreeCamera::drag(Camera&,float dx,float dy,float width,CameraDrag mode,bool zoom_vertical) {
    if(!focus_ || !is_finite(dx) || !is_finite(dy) || !is_finite(width) || width<=0) return;
    auto& camera=goal_;
    auto target=XMLoadFloat3(&*focus_);
    auto eye=XMLoadFloat3(&camera.position);
    float distance=XMVectorGetX(XMVector3Length(eye-target));
    if(mode==CameraDrag::pan) {
        const float sy=std::sin(camera.yaw),cy=std::cos(camera.yaw),sp=std::sin(camera.pitch),cp=std::cos(camera.pitch);
        const auto movement=(XMVectorSet(cy,0,-sy,0)*dx+XMVectorSet(-sy*sp,cp,-cy*sp,0)*dy)*(3.f*distance/width);
        XMStoreFloat3(&*focus_,target+movement);
        XMStoreFloat3(&camera.position,eye+movement);
        return;
    }
    // SL uses one full revolution per viewport width and a 0.99 zoom factor per logical pixel.
    const float radians=2.f*std::numbers::pi_v<float>/width;
    camera.yaw=std::remainder(camera.yaw-dx*radians,2.f*std::numbers::pi_v<float>);
    constexpr float limit=89.f*std::numbers::pi_v<float>/180.f;
    if(mode==CameraDrag::orbit) camera.pitch=std::clamp(camera.pitch-dy*radians,-limit,limit);
    else if(zoom_vertical) distance=std::clamp(distance*std::pow(.99f,-dy),.02f,bounded_draw_distance(camera.draw_distance)-4.f);
    XMStoreFloat3(&camera.position,target-forward(camera)*distance);
}
void FreeCamera::orbit(float yaw,float pitch) {
    if(!focus_ || !is_finite(yaw) || !is_finite(pitch)) return;
    const auto target=XMLoadFloat3(&*focus_);
    const float distance=XMVectorGetX(XMVector3Length(XMLoadFloat3(&goal_.position)-target));
    constexpr float limit=89.f*std::numbers::pi_v<float>/180.f;
    goal_.yaw=std::remainder(goal_.yaw+yaw,2.f*std::numbers::pi_v<float>);
    goal_.pitch=std::clamp(goal_.pitch+pitch,-limit,limit);
    XMStoreFloat3(&goal_.position,target-forward(goal_)*distance);
}
void FreeCamera::pan(float right,float up) {
    if(!focus_ || !is_finite(right) || !is_finite(up)) return;
    const float sy=std::sin(goal_.yaw),cy=std::cos(goal_.yaw),sp=std::sin(goal_.pitch),cp=std::cos(goal_.pitch);
    const auto movement=XMVectorSet(cy,0,-sy,0)*right+XMVectorSet(-sy*sp,cp,-cy*sp,0)*up;
    XMStoreFloat3(&*focus_,XMLoadFloat3(&*focus_)+movement);
    XMStoreFloat3(&goal_.position,XMLoadFloat3(&goal_.position)+movement);
}
void FreeCamera::zoom(float notches) {
    if(!focus_ || !is_finite(notches)) return;
    const auto target=XMLoadFloat3(&*focus_);
    const float distance=XMVectorGetX(XMVector3Length(XMLoadFloat3(&goal_.position)-target));
    XMStoreFloat3(&goal_.position,target-forward(goal_)*std::clamp(distance*std::exp2(-notches*.25f),.02f,bounded_draw_distance(goal_.draw_distance)-4.f));
}
void FreeCamera::update(Camera& camera,float seconds) {
    goal_.draw_distance=camera.draw_distance;
    if(!focus_ || !is_finite(seconds) || seconds<=0) return;
    // Prism's ZoomTime transition eases both the eye and look-at point when focus changes.
    if(focus_elapsed_<.4f) {
        focus_elapsed_=std::min(.4f,focus_elapsed_+seconds);
        const float t=focus_elapsed_/.4f,amount=t*t*(3.f-2.f*t);
        XMStoreFloat3(&camera.position,XMVectorLerp(XMLoadFloat3(&focus_start_.position),XMLoadFloat3(&goal_.position),amount));
        XMStoreFloat3(&visible_focus_,XMVectorLerp(XMLoadFloat3(&focus_start_target_),XMLoadFloat3(&*focus_),amount));
        const auto direction=XMLoadFloat3(&visible_focus_)-XMLoadFloat3(&camera.position);
        const float distance=XMVectorGetX(XMVector3Length(direction));
        if(distance>.0001f) {
            camera.yaw=std::atan2(visible_focus_.x-camera.position.x,visible_focus_.z-camera.position.z);
            camera.pitch=std::asin(std::clamp((visible_focus_.y-camera.position.y)/distance,-1.f,1.f));
        }
        return;
    }
    const float amount=1.f-std::exp2(-seconds/.02f);
    const float distance=XMVectorGetX(XMVector3Length(XMLoadFloat3(&camera.position)-XMLoadFloat3(&visible_focus_)));
    const float target_distance=XMVectorGetX(XMVector3Length(XMLoadFloat3(&goal_.position)-XMLoadFloat3(&*focus_)));
    XMStoreFloat3(&visible_focus_,XMVectorLerp(XMLoadFloat3(&visible_focus_),XMLoadFloat3(&*focus_),amount));
    camera.yaw=std::remainder(camera.yaw+std::remainder(goal_.yaw-camera.yaw,2.f*std::numbers::pi_v<float>)*amount,2.f*std::numbers::pi_v<float>);
    camera.pitch+=(goal_.pitch-camera.pitch)*amount;
    XMStoreFloat3(&camera.position,XMLoadFloat3(&visible_focus_)-forward(camera)*(distance+(target_distance-distance)*amount));
}
}
