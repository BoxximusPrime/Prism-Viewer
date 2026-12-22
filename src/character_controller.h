#pragma once
#include "world.h"
#include <cmath>
#include <numbers>
#include <optional>

namespace prism {
// turn_left/right: the arrow keys, which only turn the body in the reference viewer's keys; slide: Shift, A and D slide there.
struct LocomotionInput { bool forward=false,back=false,left=false,right=false,turn_left=false,turn_right=false,slide=false,enabled=false,jump=false,crouch=false,fly=false,stop=false,toggle_run=false; };
// Where the camera behind the avatar stands and looks: metres in the avatar's frame, x ahead, y left, z up. The eye is
// from the focus height (and zoom multiplies it), the focus from the avatar's middle. The reference viewer's rear view.
struct CameraRig { world::Vec3 eye{-3.f,0,.75f},focus{1.f,0,1.f}; bool operator==(const CameraRig&) const=default; };
// CPU-only controller. Positions are simulator-authoritative, in SL Z-up coordinates.
class CharacterController {
public:
    struct Settings { float distance=3.0923292f,focus_height=1.f,sensitivity=.004f,min_pitch=-1.2f,max_pitch=.8f; bool shoulder=true;float head_drop=0;
        float mouselook_deadzone=.5236f; // radians the view turns, standing in mouselook, before the body follows
        std::optional<CameraRig> rig; }; // in place of the usual one (RLV's offsets, rlv_view.h); the shoulder view is off then
    Settings settings;
    void reset();
    void bind(std::uint64_t lifetime,const world::Pose&,bool crossing=false);
    void observe(const world::Object&,const avatar::Animations*);
    void orbit(float dx,float dy);
    // Turn the avatar to face the camera's direction; it keeps that facing until it moves.
    void face_camera();
    void zoom(float notches);
    // The controls scripts hold (Session::script_controls). When a script takes movement controls without pass_on, holds
    // any while seated, or with `keys` (a scripted or seat camera), the keys work as the reference viewer's: W and S walk
    // forward and back, A and D turn the body (the camera staying behind it), and seated they reach the scripts. A turn key
    // a script took without pass_on leaves the body be.
    void set_script_controls(std::uint32_t held,std::uint32_t taken,bool keys) {script_held_=held;script_taken_=taken;reference_keys_=keys;}
    // Something else places the camera (a scripted camera): its heading, so the camera carries on from there after.
    // Escape: the orbit goes back behind the avatar, level, wherever a right drag left it.
    void behind() {if(active()) {yaw_=2.f*std::atan2(facing_[2],facing_[3]);pitch_=0;}}
    void align(float yaw) {if(active() && std::isfinite(yaw)) yaw_=std::remainder(yaw,2.f*std::numbers::pi_v<float>);}
    // Mouselook (main.cpp places the camera at the head). Standing, look_yaw/look_pitch are the view's heading and
    // pitch in the region, the body faces that heading, W and S walk and A and D slide along it. Seated, they turn the
    // view from where the head looks, and the keys reach the scripts holding them as in third person (A and D turn, not
    // the reference viewer's first-person slide). Turning it on starts from `yaw` (the camera's heading, standing);
    // turning it off puts the third-person camera behind `yaw`.
    void set_mouselook(bool on,float yaw);
    bool mouselook() const {return mouselook_;}
    // Raw mouse counts.
    void look(float dx,float dy);
    float look_yaw() const {return look_yaw_;}
    float look_pitch() const {return look_pitch_;}
    session::AgentInput update(const world::Pose&,const LocomotionInput&,bool seated=false,float delta=1.f/60.f);
    // The reference viewer's TURN_LEFT/RIGHT, while the drawn body turns in place (`turning`, avatar::evaluate_root)
    // `offset` radians short of its facing. Moving relative to the camera, the hips catching up after a walk play no
    // turn; a face-camera turn does, until the body faces the camera.
    std::uint32_t turn_controls(bool turning,float offset);
    bool active() const {return lifetime_!=0;}
    bool flying() const {return flying_;}
    // Simulator support contact at rest: feet on the plane, slow and not rising or falling.
    bool grounded() const {return landable_;}
    bool always_running() const {return always_run_;}
    // What RLV forbids: starting to fly, going up with both feet on the ground, and running. What was on comes back after.
    struct Limits { bool fly=false,jump=false,temporary_run=false,always_run=false; };
    void set_limits(const Limits& limits) {limits_=limits;}
    // A script's: @fly, and @setrot turning the body (radians from east, anticlockwise), with the camera behind it.
    void set_flying(bool on) {if(active())flying_=on;}
    void face(float yaw) {if(active() && std::isfinite(yaw)) {facing_={0,0,std::sin(yaw*.5f),std::cos(yaw*.5f)};align(yaw);look_yaw_=yaw_;camera_turning_=true;}}
private:
    std::uint64_t lifetime_=0;
    float yaw_=0,pitch_=0;
    world::Rotation facing_{0,0,0,1};
    bool flying_=false,fly_pressed_=false,landable_=false,standing_up_=false;
    float jump_seconds_=0,move_seconds_=0;
    unsigned jump_frames_=0,move_frames_=0;
    bool always_run_=false,temporary_run_=false,run_pressed_=false,forward_pressed_=false;
    Limits limits_;
    float tap_elapsed_=.25f;
    std::uint32_t script_held_=0,script_taken_=0;
    bool reference_keys_=false;
    std::optional<float> seat_yaw_; // the seat's heading last frame: the camera turns with it
    bool mouselook_=false,look_seated_=false;
    float look_yaw_=0,look_pitch_=0;
    bool camera_relative_=false,camera_turning_=false; // last update moved relative to the camera; a face-camera turn is due
    // Notes in the log when the avatar moves on with the keys idle (note_carry).
    void note_carry(const world::Pose&,std::uint32_t controls,bool seated,float seconds);
    std::uint64_t sample_us_=0;
    bool sample_fresh_=false,pushed_=false;
    world::Vec3 sample_position_{},drawn_{};
    float sample_speed_=0,idle_=0,quiet_=0,carried_=0;
    unsigned notes_=0;
};
}
