#include "character_controller.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <numbers>

namespace prism {
void CharacterController::reset() {
    lifetime_=0;yaw_=0;pitch_=0;facing_={0,0,0,1};
    flying_=fly_pressed_=landable_=standing_up_=false;jump_seconds_=move_seconds_=0;jump_frames_=move_frames_=0;
    always_run_=temporary_run_=run_pressed_=forward_pressed_=false;tap_elapsed_=.25f;seat_yaw_.reset();
    mouselook_=look_seated_=false;look_yaw_=look_pitch_=0;camera_relative_=camera_turning_=false;
    sample_us_=0;sample_fresh_=pushed_=false;idle_=quiet_=carried_=0;
}
void CharacterController::set_mouselook(bool on,float yaw) {
    if(!std::isfinite(yaw))yaw=yaw_;
    yaw=std::remainder(yaw,2.f*std::numbers::pi_v<float>);
    // Standing, the view starts where the body faces, so entering mouselook turns nothing.
    if(on && !mouselook_) {look_yaw_=look_seated_ ? 0.f : 2.f*std::atan2(facing_[2],facing_[3]);look_pitch_=0;}
    if(!on && mouselook_) {yaw_=yaw;pitch_=0;}
    mouselook_=on && active();
}
void CharacterController::look(float dx,float dy) {
    if(!mouselook_ || !std::isfinite(dx) || !std::isfinite(dy))return;
    // The reference viewer's default MouseSensitivity (3) per mouse count.
    constexpr float sensitivity=.0024f,limit=1.55f;
    look_yaw_=std::remainder(look_yaw_-dx*sensitivity,2.f*std::numbers::pi_v<float>);
    look_pitch_=std::clamp(look_pitch_-dy*sensitivity,-limit,limit);
}
void CharacterController::bind(std::uint64_t lifetime,const world::Pose& pose,bool crossing) {
    if(lifetime_==lifetime)return;
    if (crossing && lifetime_) {lifetime_=lifetime;return;}
    reset();lifetime_=lifetime;
    const auto& q=pose.rotation;yaw_=std::atan2(2.f*(q[0]*q[1]+q[3]*q[2]),1.f-2.f*(q[1]*q[1]+q[2]*q[2]));
    facing_={0,0,std::sin(yaw_*.5f),std::cos(yaw_*.5f)};
}
void CharacterController::orbit(float dx,float dy) {
    if(!active() || !std::isfinite(dx) || !std::isfinite(dy))return;
    yaw_=std::remainder(yaw_-dx*settings.sensitivity,2.f*std::numbers::pi_v<float>);
    pitch_=std::clamp(pitch_-dy*settings.sensitivity,settings.min_pitch,settings.max_pitch);
}
void CharacterController::face_camera() {
    if(active()) {facing_={0,0,std::sin(yaw_*.5f),std::cos(yaw_*.5f)};camera_turning_=true;}
}
std::uint32_t CharacterController::turn_controls(bool turning,float offset) {
    // The own avatar's hips hold inside .75 of their 2 degree threshold (avatar_motion.cpp): there no turn is due. Not
    // `turning` alone: the facing reaches the drawn body some frames after face_camera.
    if(!turning && std::abs(offset)<=1.5f*std::numbers::pi_v<float>/180.f) camera_turning_=false;
    if(!turning || (camera_relative_ && !camera_turning_)) return 0;
    return offset>0 ? session::control_turn_left : session::control_turn_right;
}
void CharacterController::observe(const world::Object& object,const avatar::Animations* animations) {
    static const auto standup=*session::parse_uuid("3da1d753-028a-5446-24f3-9c9b856d9422");
    standing_up_=animations && std::any_of(animations->playing.begin(),animations->playing.end(),
        [&](const auto& animation){return animation.id==standup;});
    landable_=false;
    const auto& motion=object.kinematics;
    sample_fresh_=object.motion_time_us!=sample_us_;sample_us_=object.motion_time_us;sample_position_=object.local.position;
    sample_speed_=motion.velocity ? std::hypot((*motion.velocity)[0],(*motion.velocity)[1]) : 0.f;
    if(motion.collision_plane && motion.velocity && object.description.scale[2]>0) {
        const auto& plane=*motion.collision_plane;const auto& velocity=*motion.velocity;const auto& p=object.local.position;
        const float feet=plane[0]*p[0]+plane[1]*p[1]+plane[2]*(p[2]-.5f*object.description.scale[2])-plane[3]+.05f;
        // Use the simulator's support plane; absent contact must never land a hovering avatar.
        landable_=plane[2]>.5f && std::abs(feet)<=.25f && velocity[0]*velocity[0]+velocity[1]*velocity[1]<16.f && std::abs(velocity[2])<.5f;
    }
}
void CharacterController::zoom(float notches) {
    if(std::isfinite(notches)) settings.distance=std::clamp(settings.distance*std::exp2(-notches*.25f),3.0923292f*.25f,3.0923292f*8.f);
}
session::AgentInput CharacterController::update(const world::Pose& pose,const LocomotionInput& input,bool seated,float delta) {
    session::AgentInput result;
    constexpr float tau=2.f*std::numbers::pi_v<float>;
    const float seconds=std::isfinite(delta) ? std::clamp(delta,0.f,.1f) : 0.f;
    const auto yaw_of=[](const world::Rotation& q){return std::atan2(2.f*(q[0]*q[1]+q[3]*q[2]),1.f-2.f*(q[1]*q[1]+q[2]*q[2]));};
    // The reference viewer's keys while a script drives (takes movement keys without passing them on), or holds them at
    // all while seated, or a scripted camera follows; seated, only then do the keys reach the simulator. Keys passed on
    // alone leave walking as it is: attachments take them only to keep running where scripts are off.
    const bool reference=reference_keys_ || (script_taken_&session::script_movement_controls)!=0 ||
                         (seated && (script_held_&session::script_movement_controls)!=0);
    const bool keys=active() && input.enabled && (!seated || reference);
    const bool enabled=keys && !seated;
    camera_relative_=!mouselook_ && !reference;
    // Seated, the camera keeps its place in the seat's frame as the seat turns, as the reference viewer's does.
    if(active() && seated) {
        const float yaw=yaw_of(pose.rotation);
        if(seat_yaw_) yaw_=std::remainder(yaw_+std::remainder(yaw-*seat_yaw_,tau),tau);
        seat_yaw_=yaw;
    } else seat_yaw_.reset();
    // Mouselook's view is the region's standing and the head's seated: a sit or stand starts it again from there.
    if(seated!=look_seated_) {
        if(mouselook_) {look_yaw_=seated ? 0.f : yaw_of(pose.rotation);look_pitch_=0;}
        look_seated_=seated;
    }
    tap_elapsed_=std::min(.25f,tap_elapsed_+(std::isfinite(delta) ? std::max(0.f,delta) : .25f));
    if(active() && input.enabled && input.toggle_run && !run_pressed_ && !limits_.always_run) {
        always_run_=!always_run_;temporary_run_=false;tap_elapsed_=.25f;
    }
    run_pressed_=input.toggle_run;
    if(!enabled || input.stop || !input.forward || input.back) temporary_run_=false;
    if(!enabled || input.stop || input.back || input.left || input.right) tap_elapsed_=.25f;
    if(enabled && !input.stop && input.forward && !input.back && !forward_pressed_) {
        if(tap_elapsed_<.25f && !always_run_) temporary_run_=true;
        tap_elapsed_=0;
    }
    forward_pressed_=enabled && input.forward;
    result.running=(always_run_ && !limits_.always_run) || (temporary_run_ && !limits_.temporary_run);
    if(!active() || seated || standing_up_) flying_=false;
    if(enabled && !standing_up_ && input.fly && !fly_pressed_ && (flying_ || !limits_.fly)) flying_=!flying_;
    fly_pressed_=input.fly;
    // Holding jump flies, unless a script took the up key without passing it on (the reference viewer's upGrabbed).
    if(enabled && !standing_up_ && input.jump && !input.crouch && !input.stop && !limits_.fly && !(script_taken_&session::control_up)) {
        jump_seconds_=std::min(.5f,jump_seconds_+seconds);
        jump_frames_=std::min(jump_frames_+1,5u);
        if(jump_seconds_>=.5f && jump_frames_>4) flying_=true;
    } else {jump_seconds_=0;jump_frames_=0;}
    if(enabled && flying_ && input.crouch && !input.jump && landable_) flying_=false;
    const int forward=int(input.forward)-int(input.back),right=int(input.right)-int(input.left);
    if(mouselook_) result.controls|=session::control_mouselook;
    // Seated, the keys reach the scripts holding them as they do in third person (below), in mouselook too. The
    // reference viewer's first-person keys slide with A and D, which vehicles take as a drift or handbrake turn.
    if(mouselook_ && !seated) {
        // The keys walk and slide along the view, and the arrows turn it. The body faces where the view looks while
        // they do; otherwise it turns only once the view is more than the deadzone away (the reference viewer's
        // mouselook pelvis threshold), so small mouse movements play no turn animations.
        bool steering=false;
        if(enabled && !input.stop) {
            const int turn=int(input.turn_left)-int(input.turn_right);
            if(turn)look_yaw_=std::remainder(look_yaw_+float(turn)*std::numbers::pi_v<float>*.5f*seconds,tau);
            if(forward)result.controls|=forward>0 ? session::control_forward : session::control_back;
            if(right)result.controls|=right<0 ? session::control_left : session::control_right;
            steering=turn || forward || right;
        }
        if(steering || std::abs(std::remainder(look_yaw_-yaw_of(facing_),tau))>settings.mouselook_deadzone)
            facing_={0,0,std::sin(look_yaw_*.5f),std::cos(look_yaw_*.5f)};
        yaw_=look_yaw_;
    }
    else if(reference && keys && !input.stop) {
        if(forward) result.controls|=forward>0 ? session::control_forward : session::control_back;
        // A and D turn; with Shift, or for a script that holds only the slide controls, they slide.
        const bool slide=input.slide || ((script_held_&(session::control_left|session::control_right)) &&
                                         !(script_held_&(session::control_yaw_left|session::control_yaw_right)));
        const int turn=int(input.turn_left || (input.left && !slide))-int(input.turn_right || (input.right && !slide));
        if(slide && right) result.controls|=right<0 ? session::control_left : session::control_right;
        if(turn) {
            result.controls|=turn>0 ? session::control_yaw_left : session::control_yaw_right;
            if(!seated && !(script_taken_&(session::control_yaw_left|session::control_yaw_right))) {
                // 90 degrees a second, as the reference viewer; the camera turns with the body to stay behind it.
                const float angle=float(turn)*std::numbers::pi_v<float>*.5f*seconds,facing=yaw_of(facing_)+angle;
                facing_={0,0,std::sin(facing*.5f),std::cos(facing*.5f)};
                yaw_=std::remainder(yaw_+angle,tau);
            }
        }
    }
    const float sy=std::sin(yaw_),cy=std::cos(yaw_),sp=std::sin(pitch_),cp=std::cos(pitch_);
    auto& camera=result.camera;
    const float zoom=settings.distance/3.0923292f;
    float blend=settings.shoulder && !seated ? std::clamp((3.f-settings.distance)/2.f,0.f,1.f) : 0.f;
    blend=blend*blend*(3.f-2.f*blend);
    const float side=-.65f*blend,height=(-.33f-std::max(0.f,settings.head_drop-.1f))*blend;
    const float rear=(-3.f*cp-.75f*sp)*zoom,up=(-3.f*sp+.75f*cp)*zoom;
    camera.position={pose.position[0]+cy*rear-sy*side,pose.position[1]+sy*rear+cy*side,pose.position[2]+settings.focus_height+up+height};
    const float dx=cy*(cp-sp-rear),dy=sy*(cp-sp-rear),dz=sp+cp-1.f-up;
    const float length=std::sqrt(dx*dx+dy*dy+dz*dz);
    camera.at={dx/length,dy/length,dz/length};camera.left={-sy,cy,0};
    camera.up={-cy*camera.at[2],-sy*camera.at[2],std::sqrt(camera.at[0]*camera.at[0]+camera.at[1]*camera.at[1])};
    if(settings.rig) {
        // The same placing with offsets of its own, and a side to each.
        const auto& [eye,focus]=*settings.rig;
        const auto turned=[&](const world::Vec3& v,float size) {
            const float ahead=(v[0]*cp-v[2]*sp)*size,left=v[1]*size;
            return world::Vec3{cy*ahead-sy*left,sy*ahead+cy*left,(v[0]*sp+v[2]*cp)*size};
        };
        const auto from=turned(eye,zoom),to=turned(focus,1);
        camera.position={pose.position[0]+from[0],pose.position[1]+from[1],pose.position[2]+settings.focus_height+from[2]};
        float x=to[0]-from[0],y=to[1]-from[1];const float z=to[2]-settings.focus_height-from[2];
        // Eye and focus above one another have no heading: the orbit's then, almost straight up or down.
        if(const float flat=std::hypot(x,y),least=std::max(.02f*std::abs(z),.001f);flat<least) {x=cy*least;y=sy*least;}
        const float size=std::sqrt(x*x+y*y+z*z),flat=std::hypot(x,y);
        camera.at={x/size,y/size,z/size};camera.left={-y/flat,x/flat,0};
        camera.up={-x/flat*camera.at[2],-y/flat*camera.at[2],flat/size};
    }
    if(!mouselook_ && !reference && enabled && !input.stop && (forward || right)) {
        const float heading=std::atan2(sy*float(forward)-cy*float(right),cy*float(forward)+sy*float(right));
        // Forward input is relative to this simulator heading; ease only the rendered root, never steering.
        facing_={0,0,std::sin(heading*.5f),std::cos(heading*.5f)};camera_turning_=false;
        result.controls=session::control_forward;
    }
    if(keys && !input.stop && input.jump!=input.crouch && !(limits_.jump && input.jump && !flying_ && !seated))
        result.controls|=(input.jump ? session::control_up : session::control_down)|session::control_fast_up;
    if(flying_) result.controls|=session::control_fly;
    if((flying_ || result.running) && (result.controls&(session::control_forward|session::control_back))) {
        move_seconds_=std::min(.25f,move_seconds_+seconds);
        move_frames_=std::min(move_frames_+1,3u);
        if(move_seconds_>=.25f && move_frames_>2) result.controls|=session::control_fast_forward;
    } else {move_seconds_=0;move_frames_=0;}
    if(enabled && input.stop) result.controls|=session::control_stop;
    note_carry(pose,result.controls,seated,seconds);
    result.body_rotation=facing_;return result;
}
// Notes in the log when the avatar moves on with the keys idle for a second, to tell two things apart. Either the
// region still reports it moving: the stop did not reach it, or something else moves the avatar. Or the region has
// said nothing for a second and the avatar is drawn carrying on at the last velocity it was given: the update saying
// it stopped was lost or is late, and the next one says how far it is put back. Not while flying, which drifts.
void CharacterController::note_carry(const world::Pose& pose,std::uint32_t controls,bool seated,float seconds) {
    constexpr std::uint32_t keys=session::control_forward|session::control_back|session::control_left|session::control_right|
                                 session::control_up|session::control_down;
    const float speed=seconds>0 ? std::hypot(pose.position[0]-drawn_[0],pose.position[1]-drawn_[1])/seconds : 0.f;
    idle_=(controls&keys) || seated || !active() ? 0.f : idle_+seconds;
    quiet_=sample_fresh_ ? 0.f : quiet_+seconds;
    char line[200]{};
    if(carried_>0 && sample_fresh_) {
        std::snprintf(line,sizeof line,"Own avatar: the region's next update came %.1f s after it went quiet and put the avatar back %.1f m\n",
            carried_,std::hypot(sample_position_[0]-drawn_[0],sample_position_[1]-drawn_[1]));
        carried_=0;
    }
    const bool moving=idle_>=1.f && speed>=.5f && !flying_;
    if(!moving) pushed_=false;
    else if(quiet_>=1.f) {
        if(carried_==0) std::snprintf(line,sizeof line,"Own avatar: drawn moving at %.1f m/s with the keys idle for %.1f s and no update from the region for %.1f s\n",speed,idle_,quiet_);
        carried_=quiet_;
    } else if(sample_speed_>=.5f && !pushed_) {
        pushed_=true;
        std::snprintf(line,sizeof line,"Own avatar: the region still moves it at %.1f m/s with the keys idle for %.1f s\n",sample_speed_,idle_);
    }
    if(line[0] && notes_<60) {++notes_;std::cout << line << std::flush;}
    drawn_=pose.position;sample_fresh_=false;
}
}
