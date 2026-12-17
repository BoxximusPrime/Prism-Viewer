#include "avatar_physics.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace prism::avatar {
namespace {
using namespace DirectX;
// Parameter ids from avatar_lad.xml: the motion's controller (whose driven parameters carry the volume
// morphs), then its part's Mass, Gravity and Drag, then its own Max Effect, Spring, Gain and Damping.
// Joints and axes are the reference viewer's (llphysicsmotion.cpp), so the morphs move the same way.
struct MotionSpec {unsigned controller,mass,gravity,drag,limit,spring,gain,damping;std::string_view joint;XMFLOAT3 axis;};
constexpr MotionSpec specs[]{
    {1101,10000,10001,10002,10007,10008,10009,10010,"mChest",{-1,0,0}},  // breast in/out (cleavage)
    {1100,10000,10001,10002,10003,10004,10005,10006,"mChest",{0,0,1}},   // breast up/down
    {1105,10000,10001,10002,10029,10030,10031,10032,"mChest",{0,-1,0}},  // breast left/right
    {1103,10018,10019,10020,10021,10022,10023,10024,"mPelvis",{0,0,-1}}, // butt up/down
    {1104,10018,10019,10020,10025,10026,10027,10028,"mPelvis",{0,-1,0}}, // butt left/right
    {1102,10011,10012,10013,10014,10015,10016,10017,"mPelvis",{0,0,-1}}, // belly up/down
};
// The reference viewer's units, kept so a wearable's steady sag and sway match it: its drive was
// Gain x (joint acceleration in centimetres per 1/30 s squared) = Gain x a / 9 parameter units per
// second squared for a in metres per second squared. A mass lagging L metres behind a spring of
// stiffness k under acceleration a has L = a / k, so Gain / 9 parameter units per metre of lag gives
// the same steady response. Its gravity, Gravity parameter units per second squared, becomes a pull
// of 9 x Gravity / Gain metres per second squared on the mass for the same sag.
constexpr float reference_units=9;
// Drag was a force growing with the square of the joint's own speed: it did little to small movements,
// pinned a part against its limit while walking, and is why large movements overshot. Here it adds a
// little to the part's damping instead.
constexpr float drag_damping=.05f;
// No spring at all would let the mass drift without bound; the reference viewer's walls stopped it.
constexpr float least_stiffness=1,most_lag=1;
// Spring sets how fast and how long a part jiggles, not how far it moves: the lag (which shrinks as the
// spring stiffens) is scaled back up by the stiffness against the default wearable's (Spring 10, Mass
// 0.1), so Gain alone sets the size. Below this the scale stops falling, so a very soft spring still moves.
constexpr float reference_stiffness=100,least_scale_stiffness=40;
// Max Effect as a cushion in the simulation itself, not only a limit on what is shown: past `cushion_knee`
// of the way to Max Effect the mass is pushed back ever harder (cushion_stiffness x the spring, at least
// least_cushion_stiffness, times the square of how far into the cushion it is) and moving outwards is
// damped, so a large movement slows and turns before the limit instead of sitting on it and snapping across.
// Movement violent enough to get through the cushion stops dead at backstop x Max Effect.
constexpr float cushion_knee=.6f,cushion_stiffness=6,least_cushion_stiffness=40,cushion_damping=2,deepest_cushion=2.5f,backstop=1.6f;
// What is shown follows the mass in full up to show_knee of Max Effect, then eases towards it.
constexpr float show_knee=.75f;
float shown(float u) {
    const auto a=std::abs(u);
    return a<=show_knee ? u : std::copysign(show_knee+(1-show_knee)*std::tanh((a-show_knee)/(1-show_knee)),u);
}
// A volume moving faster than this between frames has been teleported or re-placed, not moved.
constexpr float teleport_speed=50;
constexpr double longest_gap=.25;
float weight(const AvatarDefinition& definition,const AvatarShape& shape,unsigned id,bool& found) {
    const auto entry=definition.parameter_ids.find(id);
    if(entry==definition.parameter_ids.end() || entry->second>=shape.weights.size()) {found=false;return 0;}
    return shape.weights[entry->second];
}
}
PhysicsRig prepare_physics(const AvatarDefinition& definition,const AvatarShape& shape) {
    PhysicsRig rig;const unsigned sex=shape.male ? 2u : 1u;
    for(const auto& spec:specs) {
        bool found=true;
        const auto mass=std::max(weight(definition,shape,spec.mass,found),.1f),gravity=weight(definition,shape,spec.gravity,found);
        const auto drag=weight(definition,shape,spec.drag,found),limit=weight(definition,shape,spec.limit,found);
        const auto spring=weight(definition,shape,spec.spring,found),gain=std::max(weight(definition,shape,spec.gain,found),1.f);
        const auto damping=weight(definition,shape,spec.damping,found);
        const auto controller=definition.parameter_ids.find(spec.controller);const auto joint=definition.skeleton.find(spec.joint);
        if(!found || !(limit>0) || controller==definition.parameter_ids.end() || joint==no_joint) continue;
        PhysicsMotion motion;motion.joint=joint;motion.axis=spec.axis;
        for(const auto& driven:definition.parameters[controller->second].driven) {
            const auto& p=definition.parameters[driven.target];
            if(!(p.sex & sex) || p.deltas.empty() || !(p.maximum>p.minimum)) continue;
            motion.targets.push_back({driven.target,shape.weights[driven.target],p.minimum,p.maximum,p.deltas});
            for(const auto& delta:p.deltas) {
                if(std::find(motion.anchors.begin(),motion.anchors.end(),delta.joint)==motion.anchors.end())motion.anchors.push_back(delta.joint);
                if(std::find(rig.volumes.begin(),rig.volumes.end(),delta.joint)==rig.volumes.end())rig.volumes.push_back(delta.joint);
            }
        }
        if(motion.targets.empty()) continue;
        motion.stiffness=std::max(spring/mass,least_stiffness);
        motion.damping=(damping+drag_damping*drag)/mass;
        const auto scale=std::max(motion.stiffness,least_scale_stiffness)/reference_stiffness;
        motion.gain=gain/reference_units*scale;
        // The reference viewer's sag, Gravity / stiffness parameter units, whatever the scale above.
        motion.gravity=reference_units*gravity/gain/scale;
        motion.limit=.5f*std::min(limit,1.f);
        rig.motions.push_back(std::move(motion));
    }
    return rig;
}
void apply_physics(const SkeletonDefinition& skeleton,const PhysicsRig& rig,const PhysicsControl& control,const LocalTransform& root,double target,
                   std::span<const LocalTransform> locals,SkeletonPose& pose,PhysicsState& state) {
    if(!control.enabled || rig.motions.empty() || !std::isfinite(target)) {state.reset();return;}
    const auto count=rig.motions.size();
    if(state.motions.size()!=count) state.reset();
    // Each motion's anchor and axis in the region, from the pose before physics.
    const auto turn=XMLoadFloat4(&root.rotation);const auto place=XMLoadFloat3(&root.position);
    std::array<XMVECTOR,std::size(specs)> anchors,axes;
    for(std::size_t m=0;m<count;++m) {
        const auto& motion=rig.motions[m];auto sum=XMVectorZero();
        for(const auto joint:motion.anchors) sum+=XMLoadFloat4x4(&pose.world[joint]).r[3];
        anchors[m]=XMVector3Rotate(sum/float(motion.anchors.size()),turn)+place;
        axes[m]=XMVector3Rotate(XMVector3Rotate(XMLoadFloat3(&motion.axis),XMLoadFloat4(&pose.rotations[motion.joint])),turn);
    }
    const double gap=target-state.frame;
    bool reset=!state.ready || gap<0 || gap>longest_gap;
    std::array<XMVECTOR,std::size(specs)> speeds;
    if(!reset && gap>0)for(std::size_t m=0;m<count;++m) {
        speeds[m]=(anchors[m]-XMLoadFloat3(&state.motions[m].anchor))/float(gap);
        reset|=!(XMVectorGetX(XMVector3LengthSq(speeds[m]))<teleport_speed*teleport_speed);
    }
    if(reset) {
        // At rest: hanging from the anchor, sagging under its gravity.
        state.motions.assign(count,{});
        for(std::size_t m=0;m<count;++m) {
            auto& s=state.motions[m];s.lag={0,0,-rig.motions[m].gravity/rig.motions[m].stiffness};XMStoreFloat3(&s.anchor,anchors[m]);
        }
        state.base=state.frame=target;state.steps=0;state.ready=true;state.moving=false;
    } else if(gap>0) {
        // The anchors move in straight lines between frames, so between frames the mass feels no
        // acceleration from them; each frame's change of anchor velocity is one kick to the lag's
        // velocity. Nothing is differenced twice, and the steps below are the same at any frame rate.
        // The kick belongs at the last frame's time, which the state may trail by part of a step: apply
        // it at the state's time with the lag moved back to match, as if it had come at its own time.
        const auto early=float(state.frame-state.time());
        for(std::size_t m=0;m<count;++m) {
            auto& s=state.motions[m];
            if(state.moving) {
                const auto kick=XMLoadFloat3(&s.anchor_velocity)-speeds[m];
                XMStoreFloat3(&s.velocity,XMLoadFloat3(&s.velocity)+kick);XMStoreFloat3(&s.lag,XMLoadFloat3(&s.lag)-kick*early);
            }
            XMStoreFloat3(&s.anchor,anchors[m]);XMStoreFloat3(&s.anchor_velocity,speeds[m]);
        }
        state.moving=true;
        const auto h=float(physics_step);
        // Each motion's cushion: the lag along its axis (positive as shown) at which it would show Max Effect.
        std::array<float,std::size(specs)> cushion{};
        for(std::size_t m=0;m<count;++m) {
            const auto& motion=rig.motions[m];const auto shown_per_metre=control.strength*motion.gain;
            cushion[m]=shown_per_metre>0 ? motion.limit*control.reach/shown_per_metre : 0;
        }
        while(state.base+double(state.steps+1)*physics_step<=target+1e-9) {
            for(std::size_t m=0;m<count;++m) {
                const auto& motion=rig.motions[m];auto& s=state.motions[m];
                auto lag=XMLoadFloat3(&s.lag),velocity=XMLoadFloat3(&s.velocity);
                auto pull=lag*-motion.stiffness-velocity*motion.damping+XMVectorSet(0,0,-motion.gravity,0);
                if(cushion[m]>0) {
                    const auto out=-axes[m];const auto u=XMVectorGetX(XMVector3Dot(lag,out))/cushion[m];
                    const auto depth=std::min((std::abs(u)-cushion_knee)/(1-cushion_knee),deepest_cushion);
                    if(depth>0) {
                        const auto side=std::copysign(1.f,u);const auto stiffness=std::max(motion.stiffness,least_cushion_stiffness);
                        auto push=-side*cushion_stiffness*stiffness*cushion[m]*depth*depth;
                        const auto outward=XMVectorGetX(XMVector3Dot(velocity,out));
                        if(outward*side>0)push-=cushion_damping*std::sqrt(stiffness)*depth*outward;
                        pull+=out*push;
                    }
                }
                velocity+=pull*h;lag+=velocity*h;
                if(cushion[m]>0) {
                    const auto out=-axes[m];const auto along=XMVectorGetX(XMVector3Dot(lag,out));
                    if(std::abs(along)>backstop*cushion[m]) {
                        const auto side=std::copysign(1.f,along);lag+=out*(side*backstop*cushion[m]-along);
                        velocity-=out*std::max(XMVectorGetX(XMVector3Dot(velocity,out))*side,0.f)*side;
                    }
                }
                const auto length=XMVectorGetX(XMVector3Length(lag));
                if(length>most_lag) {
                    const auto out=lag/length;lag=out*most_lag;
                    velocity-=out*std::max(XMVectorGetX(XMVector3Dot(velocity,out)),0.f);
                }
                XMStoreFloat3(&s.lag,lag);XMStoreFloat3(&s.velocity,velocity);
            }
            ++state.steps;
        }
        state.frame=target;
    }
    // A lag against the axis is a positive parameter offset (the reference viewer's sign). The cushion
    // keeps the mass near Max Effect; what is shown follows it, easing in only at the very end.
    std::array<XMFLOAT3,8> offsets{};
    const auto slots=std::min(rig.volumes.size(),offsets.size());
    for(std::size_t m=0;m<count;++m) {
        const auto& motion=rig.motions[m];const auto limit=motion.limit*control.reach;
        if(!(limit>0)) continue;
        // The state trails the frame by less than a step; carry it forward to the frame's time.
        const auto& s=state.motions[m];
        const auto ahead=XMLoadFloat3(&s.lag)+XMLoadFloat3(&s.velocity)*float(target-state.time());
        const auto lag=-XMVectorGetX(XMVector3Dot(ahead,axes[m]));
        const auto share=limit*shown(control.strength*motion.gain*lag/limit);
        for(const auto& t:motion.targets) {
            const auto change=std::clamp(t.rest+share*(t.maximum-t.minimum),t.minimum,t.maximum)-t.rest;
            for(const auto& delta:t.deltas) {
                const auto slot=std::size_t(std::find(rig.volumes.begin(),rig.volumes.end(),delta.joint)-rig.volumes.begin());
                if(slot>=slots) continue;
                XMStoreFloat3(&offsets[slot],XMLoadFloat3(&offsets[slot])+XMLoadFloat3(&delta.offset)*change);
            }
        }
    }
    // Collision volumes parent nothing, so moving one changes only its own transform. Its local offset
    // is scaled by its parent's scale and turned by its parent's rotation, as evaluate_skeleton does.
    for(std::size_t i=0;i<slots;++i) {
        const auto joint=rig.volumes[i];const auto parent=skeleton.joints[joint].parent;
        if(parent==no_joint) continue;
        auto world=XMLoadFloat4x4(&pose.world[joint]);
        world.r[3]=XMVectorSetW(world.r[3]+XMVector3Rotate(XMLoadFloat3(&offsets[i])*XMLoadFloat3(&locals[parent].scale),XMLoadFloat4(&pose.rotations[parent])),1);
        XMStoreFloat4x4(&pose.world[joint],world);
    }
}
}
