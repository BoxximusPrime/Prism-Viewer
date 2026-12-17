#include "avatar_motion.h"
#include <DirectXMath.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace prism::avatar {
namespace {
constexpr double acceleration_seconds = .25;
// The previous viewer draws a moving object through a low pass toward its predicted position
// (LLDrawable::updateXform, OBJECT_DAMPING_TIME_CONSTANT: a 60 ms half life). That filter is what
// turns the step between two predictions into an ease. Solved in time for a prediction of velocity v,
// the drawn position is prediction - v/rate + offset*exp(-rate*(t - blend_time)).
const double damping_rate = std::numbers::ln2/.06;
// A sample is taken up at most this long after it arrived (the limit on predicting without packets).
constexpr double shown_limit = 2.;
// Previous Prism: PELVIS_LAG_WALKING=.4, slerp fraction=frame_delta/lag.
// Scale the 60 Hz baseline to its 120 Hz behavior, including the old 10 ms minimum delta.
constexpr double reference_turn_fps = 60.;
constexpr double rotation_retention = 1. - 1. / (reference_turn_fps * .4);
const double turn_speed_multiplier = 120.*std::log(1.-.01/.4)/(reference_turn_fps*std::log(rotation_retention));
// Avatar bodies replay the previous viewer's per-frame orientation update (LLVOAvatar::updateOrientation)
// at 120 Hz on a fixed grid from the facing anchor: u=max(frame,10 ms)/lag per frame.
constexpr double frame_seconds = 1./120., minimum_frame = .01, degrees = std::numbers::pi/180.;
constexpr float snap_distance = 4.f;
// Samples this far apart say how the avatar travelled between them; `travel` averages over travel_seconds.
constexpr double travel_interval_min = .005, travel_interval_max = .5, travel_seconds = .15;
// A sample is mispredicted when it lies further from where the one before put it than 2 cm and a quarter of
// the step (the longer of the two). Arrival times stand in for the simulator's, so the allowance is wide.
constexpr double mispredicted_distance = .02, mispredicted_fraction = .25;
constexpr std::uint8_t doubt_limit = 6, doubt_max = 8;
double velocity_of(const RootMotion& motion,unsigned i) {
    return motion.observed ? double(motion.travel[i]) : motion.kinematics.velocity ? double((*motion.kinematics.velocity)[i]) : 0.;
}
double acceleration_of(const RootMotion& motion,unsigned i) {
    return motion.observed || !motion.kinematics.acceleration ? 0. : double((*motion.kinematics.acceleration)[i]);
}
DirectX::XMVECTOR quaternion(const world::Rotation& q) { return DirectX::XMVectorSet(q[0],q[1],q[2],q[3]); }
world::Rotation rotation(DirectX::FXMVECTOR q) {
    DirectX::XMFLOAT4 v;DirectX::XMStoreFloat4(&v,q);return {v.x,v.y,v.z,v.w};
}
float yaw(const world::Rotation& q) { return std::atan2(2.f*(q[0]*q[1]+q[3]*q[2]),1.f-2.f*(q[1]*q[1]+q[2]*q[2])); }
double wrap(double angle) { return std::remainder(angle,2.*std::numbers::pi); }
struct Facing {
    const RootMotion& motion;
    double hx,hy;
    bool fast;
    // Velocity `t` seconds after the sample, matching the position prediction.
    std::array<double,3> velocity(double t) const {
        std::array<double,3> v{};if(!motion.observed && !motion.kinematics.velocity)return v;
        const double accelerated=std::min(t,acceleration_seconds);
        for(unsigned i=0;i<3;++i)v[i]=velocity_of(motion,i)+acceleration_of(motion,i)*accelerated;
        return v;
    }
    // The body faces its heading at rest and its velocity from 2 m/s, blending from 0.5 m/s.
    // A signaled walk moving backward keeps facing ahead.
    std::array<double,2> forward(const std::array<double,3>& v,double speed) const {
        double fx=hx,fy=hy;
        if(const double blend=std::clamp((speed-.5)/1.5,0.,1.);blend>0) {
            const double length=std::sqrt(v[0]*v[0]+v[1]*v[1]+v[2]*v[2]);double x=v[0]/length,y=v[1]/length;
            if((motion.roles&body_walk) && x*hx+y*hy<-.5) {x=-x;y=-y;}
            fx+=(x-fx)*blend;fy+=(y-fy)*blend;
        }
        return {fx,fy};
    }
    // Hips hold until the facing is this far off: 60 degrees standing, 2 degrees from 1 m/s.
    double threshold(double speed) const { return (fast ? 2. : 60.+(2.-60.)*std::clamp((speed-.1)/.9,0.,1.))*degrees; }
    double lag(const BodyFacing& b) const { return motion.in_air ? .22*(3.-2.*std::clamp(double(b.speed)/15.,0.,1.)) : .4; }
};
// The old viewer tightens the threshold during a turn, scaled for frames shorter than 16 ms.
constexpr double turning_threshold = .4*frame_seconds/.016;
// One frame of the old speed average and orientation update; a fraction below 1 renders part of the next frame.
void frame(const Facing& f,BodyFacing& b,double t,double fraction) {
    const auto v=f.velocity(t);const double speed=std::hypot(v[0],v[1]);
    const double keep=fraction<1 ? std::pow(.95,fraction) : .95;
    b.speed=float(b.speed*keep+speed*(1-keep));
    if(f.motion.roles&body_hold)return;
    auto [fx,fy]=f.forward(v,speed);
    const double bx=std::cos(b.yaw),by=std::sin(b.yaw);
    double threshold=f.threshold(speed);
    const double angle=std::atan2(std::abs(bx*fy-by*fx),bx*fx+by*fy);
    if(!b.turning && angle>threshold*.75)b.turning=true;
    if(b.turning)threshold*=turning_threshold;
    if(angle<threshold)b.turning=false;
    // Close to the threshold the target eases back onto the current facing.
    const double hold=std::clamp((threshold-angle)/(.25*threshold),0.,1.);
    fx+=(bx-fx)*hold;fy+=(by-fy)*hold;
    if(fx*fx+fy*fy<1e-12)return;
    double u=std::min(1.,minimum_frame/f.lag(b));
    if(fraction<1)u=1.-std::pow(1.-u,fraction);
    b.yaw=float(wrap(b.yaw+u*wrap(std::atan2(fy,fx)-b.yaw)));
}
BodyFacing advance(const RootMotion& motion,double target) {
    const double heading=motion.facing_set ? double(motion.facing) : double(yaw(motion.sample.rotation));
    const Facing f{motion,std::cos(heading),std::sin(heading),motion.self && !(motion.roles&body_fly)};
    auto b=motion.anchored ? motion.body : BodyFacing{float(heading),0,false};
    const double start=motion.anchored ? std::max(0.,motion.body_time-motion.time) : 0.;
    const double elapsed=std::max(0.,target-motion.time-start);
    const auto frames=std::uint64_t(elapsed/frame_seconds);
    const auto& a=motion.kinematics.acceleration;
    const bool accelerating=!motion.observed && motion.kinematics.velocity && a && ((*a)[0] || (*a)[1] || (*a)[2]);
    std::uint64_t k=0;
    for(;k<frames && accelerating && start+double(k)*frame_seconds<acceleration_seconds;++k)frame(f,b,start+double(k+1)*frame_seconds,1);
    if(k<frames) {
        // Constant inputs from here: the hips either hold, or turn exponentially until inside the tightened threshold.
        const double t=start+double(frames)*frame_seconds;
        const auto v=f.velocity(t);const double speed=std::hypot(v[0],v[1]);
        const auto [fx,fy]=f.forward(v,speed);
        const double goal=std::atan2(fy,fx),threshold=f.threshold(speed),tight=threshold*turning_threshold;
        const bool still=(motion.roles&body_hold) || fx*fx+fy*fy<1e-12;
        while(k<frames) {
            const double angle=std::abs(wrap(b.yaw-goal));
            if(still || (!b.turning && angle<=threshold*.75)) {
                b.speed=float(speed+(b.speed-speed)*std::pow(.95,double(frames-k)));break;
            }
            if(b.turning && angle>=tight) {
                double offset=wrap(b.yaw-goal);
                for(;k<frames && std::abs(offset)>=tight;++k) {
                    b.speed=float(b.speed*.95+speed*.05);offset*=1.-std::min(1.,minimum_frame/f.lag(b));
                }
                b.yaw=float(wrap(goal+offset));continue;
            }
            frame(f,b,t,1);++k;
        }
    }
    const double fraction=elapsed/frame_seconds-double(frames);
    if(fraction>0)frame(f,b,start+elapsed,fraction);
    return b;
}
}
world::Pose evaluate_root(const RootMotion& motion, double target, double spin_target, bool* turning) {
    using namespace DirectX;
    auto result=motion.sample;if(turning) *turning=false;
    if(motion.valid && motion.seated && std::isfinite(target)) {
        // On a seat that moves between updates: where that seat's prims are drawn now.
        if(motion.seat) return world::predict(*motion.seat,std::isfinite(spin_target) ? spin_target : target,target);
        if(!motion.smoothing) return result;
        // What is left of the way from where it was drawn, as the seat's prims ease (WorldScene::damp_motion).
        const float left=float(std::exp(-damping_rate*std::max(0.,target-motion.blend_time)));
        for(unsigned i=0;i<3;++i) result.position[i]+=(motion.correction.position[i]-result.position[i])*left;
        const auto to=quaternion(result.rotation);auto from=quaternion(motion.correction.rotation);
        if(XMVectorGetX(XMQuaternionDot(to,from))<0) from=XMVectorNegate(from);
        result.rotation=rotation(XMQuaternionNormalize(XMVectorLerp(to,from,left)));
        return result;
    }
    if(!motion.valid || !motion.predicted || !std::isfinite(target)) return result;
    const double dt=std::max(0.,target-motion.time);
    // Acceleration estimates are short lived; continue at the resulting velocity
    // when the simulator suppresses unchanged motion packets.
    const double accelerated=std::min(dt,acceleration_seconds);
    const double since=std::max(0.,target-motion.blend_time),decay=std::exp(-damping_rate*since);
    for(unsigned i=0;i<3;++i) {
        const double velocity=velocity_of(motion,i),acceleration=acceleration_of(motion,i);
        result.position[i]+=float(velocity*dt+acceleration*accelerated*(dt-.5*accelerated)
            -(velocity+acceleration*accelerated)/damping_rate+motion.correction.position[i]*decay);
    }
    if(motion.steer) {
        const auto body=advance(motion,target);
        if(turning) *turning=body.turning && !(motion.roles&body_hold);
        result.rotation={0,0,std::sin(body.yaw*.5f),std::cos(body.yaw*.5f)};return result;
    }
    auto q=quaternion(result.rotation);
    // Visual turning is independent of the simulator's immediate movement heading.
    if(motion.smoothing) q=XMQuaternionSlerp(q,quaternion(motion.correction.rotation),float(std::pow(rotation_retention,since*reference_turn_fps*turn_speed_multiplier)));
    // Avatar facing follows the received heading; extrapolated spin would bypass turn easing.
    result.rotation=rotation(XMQuaternionNormalize(q));return result;
}
RootMotion root_sample(const world::Object& object,const world::Pose& pose,const RootMotion* previous,double shown) {
    RootMotion result;result.valid=true;result.sample=pose;result.kinematics=object.kinematics;
    result.time=result.blend_time=double(object.motion_time_us)*1e-6;result.predicted=!object.description.parent_id;
    // The old viewer's lag is shorter in the air; feet more than 0.25 m off the simulator's support plane.
    if(const auto& plane=object.kinematics.collision_plane;plane && (*plane)[2]>.1f) {
        const auto& p=object.local.position;
        result.in_air=(*plane)[0]*p[0]+(*plane)[1]*p[1]+(*plane)[2]*(p[2]-.5f*object.description.scale[2])-(*plane)[3]+.05f>.25f;
    } else result.in_air=true;
    // A seated avatar's sample is seat_sample's: it is drawn where its seat is.
    // How it travelled since the sample before, and whether that sample's received motion said so.
    for(unsigned i=0;i<3;++i)result.travel[i]=result.kinematics.velocity ? (*result.kinematics.velocity)[i] : 0.f;
    if(previous && previous->valid && previous->predicted && !previous->seated && result.predicted) {
        const double dt=result.time-previous->time,accelerated=std::min(dt,acceleration_seconds);
        std::array<double,3> step{};double error2=0,step2=0,predicted2=0;
        for(unsigned i=0;i<3;++i) {
            const double velocity=previous->kinematics.velocity ? (*previous->kinematics.velocity)[i] : 0.;
            const double acceleration=previous->kinematics.acceleration ? (*previous->kinematics.acceleration)[i] : 0.;
            const double predicted=velocity*dt+acceleration*accelerated*(dt-.5*accelerated);
            step[i]=double(pose.position[i])-previous->sample.position[i];
            error2+=(step[i]-predicted)*(step[i]-predicted);step2+=step[i]*step[i];predicted2+=predicted*predicted;
        }
        // A long silence means the simulator found the motion predictable; a jump is a new place, not travel.
        if(dt>travel_interval_min && dt<=travel_interval_max && step2<double(snap_distance)*snap_distance) {
            const double allowed=mispredicted_distance+mispredicted_fraction*std::sqrt(std::max(step2,predicted2));
            result.doubt=error2>allowed*allowed ? std::uint8_t(std::min<int>(doubt_max,previous->doubt+2)) : std::uint8_t(previous->doubt ? previous->doubt-1 : 0);
            const double keep=std::exp(-dt/travel_seconds);
            for(unsigned i=0;i<3;++i)result.travel[i]=float(step[i]/dt+(double(previous->travel[i])-step[i]/dt)*keep);
            result.observed=result.doubt>=doubt_limit;
        }
    }
    // The prediction `seconds` after the sample, and its velocity then.
    const auto predict=[&](double seconds,unsigned i,double& speed) {
        const double velocity=velocity_of(result,i),acceleration=acceleration_of(result,i);
        const double accelerated=std::min(seconds,acceleration_seconds);speed=velocity+acceleration*accelerated;
        return double(pose.position[i])+velocity*seconds+acceleration*accelerated*(seconds-.5*accelerated);
    };
    // With nothing drawn before it, the path starts on the sample and falls back to the filter's lag.
    for(unsigned i=0;i<3;++i) {double speed;predict(0,i,speed);result.correction.position[i]=float(speed/damping_rate);}
    if(previous && previous->valid && previous->predicted && result.predicted && result.time>previous->time) {
        // What was drawn last came from `previous`, at `shown` when that is later than this sample.
        const double from=std::isfinite(shown) && shown>result.time ? std::min(shown,result.time+shown_limit) : result.time;
        auto old=evaluate_root(*previous,from);
        std::array<double,3> offset{};double distance2=0;
        for(unsigned i=0;i<3;++i) {
            double speed;const double predicted=predict(from-result.time,i,speed);
            distance2+=(old.position[i]-predicted)*(old.position[i]-predicted);offset[i]=old.position[i]-predicted+speed/damping_rate;
        }
        result.smoothing=distance2<double(snap_distance)*snap_distance;
        if(result.smoothing) {
            result.blend_time=from;
            for(unsigned i=0;i<3;++i) result.correction.position[i]=float(offset[i]);
        } else old=evaluate_root(*previous,result.time); // A jump starts over on the sample.
        result.correction.rotation=old.rotation;
        if(previous->steer) {result.anchored=true;result.body=advance(*previous,result.blend_time);result.body_time=result.blend_time;}
    }
    return result;
}
RootMotion seat_sample(const world::Object& object,const world::Pose& pose,double time,std::optional<world::MotionPrediction> seat,
                       const RootMotion* previous,double shown) {
    RootMotion result;result.valid=true;result.seated=true;result.in_air=true;result.sample=result.correction=pose;result.kinematics=object.kinematics;
    result.time=result.blend_time=std::max(time,double(object.motion_time_us)*1e-6);result.seat=std::move(seat);
    // A seat that moves between updates is placed at once, as its prims are. One moved by an update, or one
    // that has just stopped, is eased to from where the avatar was drawn, as its prims are.
    if(result.seat || !previous || !previous->valid || !previous->seated) return result;
    const double from=std::isfinite(shown) && shown>result.time ? std::min(shown,result.time+shown_limit) : result.time;
    const auto old=evaluate_root(*previous,from);
    double distance2=0;
    for(unsigned i=0;i<3;++i) {const double d=double(old.position[i])-pose.position[i];distance2+=d*d;}
    // Prims moved more than 10 m are placed at once.
    if(old==pose || !(distance2<=100.)) return result;
    result.smoothing=true;result.blend_time=from;result.correction=old;return result;
}
RootMotion rebase_body(const RootMotion& motion,std::uint8_t roles,bool self,double time,std::optional<float> facing) {
    auto result=motion;
    if(motion.valid && motion.predicted && motion.steer && std::isfinite(time) && time>(motion.anchored ? motion.body_time : motion.time)) {
        result.body=advance(motion,time);result.body_time=time;result.anchored=true;
    }
    result.roles=roles;result.self=self;result.facing_set=self && facing.has_value();result.facing=result.facing_set ? *facing : 0.f;return result;
}
}
