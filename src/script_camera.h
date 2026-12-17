#pragma once
// The camera scripts and seats ask for, as the reference viewer places it: llSetCameraParams' follow camera
// (LLFollowCamParams, LLFollowCamMgr, LLFollowCam) and, while seated, the seat's llSetCameraEyeOffset/AtOffset.
// Positions are in the scene's frame (SL axes, metres); CAMERA_POSITION and CAMERA_FOCUS arrive in region coordinates.
#include "session_messages.h"
#include "world.h"
#include <map>
#include <optional>
#include <vector>

namespace prism {
// One object's llSetCameraParams, clamped to the ranges the reference viewer allows.
struct FollowCamParams {
    float pitch=0,distance=3,position_lag=.1f,focus_lag=.1f,position_threshold=1,focus_threshold=1;
    float behindness_angle=10,behindness_lag=0;
    session::Vec3 focus_offset{1,0,0};
    std::optional<session::Vec3> position,focus;
    bool position_locked=false,focus_locked=false;
};
// Every object's parameters, and which is in charge: the one made active last that still is.
class FollowCamSources {
public:
    // A clear with a null source forgets every object (a new login).
    void apply(const session::FollowCamChange&);
    const FollowCamParams* active() const;
    // The objects whose cameras are on, the one in charge last.
    const std::vector<session::Uuid>& sources() const {return stack_;}
    // Turns an object's camera off, as CAMERA_ACTIVE 0 does: its parameters stay for a script to turn it on again.
    void deactivate(const session::Uuid& source) {std::erase(stack_,source);}
private:
    std::map<session::Uuid,FollowCamParams> params_;
    std::vector<session::Uuid> stack_;
};
// The follow camera's springs: the focus trails the subject past a dead zone, the eye keeps its distance and pitch and
// swings behind the subject's facing, and both are held in the subject's frame so a turn carries them round at once.
class FollowCamera {
public:
    void reset(const session::Vec3& position,const session::Vec3& focus);
    void update(const FollowCamParams&,const world::Pose& subject,const session::Vec3& region_origin,float seconds);
    session::Vec3 position() const;
    session::Vec3 focus() const;
    void zoom(float notches);
private:
    session::Vec3 position_{},focus_{},relative_position_{},relative_focus_{};
    world::Pose subject_;
    std::optional<session::Vec3> placed_position_,placed_focus_;
    float distance_=3,distance_param_=-1;
    bool fresh_=true;
};
class ScriptCamera {
public:
    void apply(const session::FollowCamChange& change) {sources_.apply(change);}
    // As the reference viewer's getOffObject and detachObject: the cameras of objects `off` names are turned off.
    template<class Off> void release(Off&& off) {
        for(const auto source:std::vector<session::Uuid>(sources_.sources()))if(off(source))sources_.deactivate(source);
    }
    const std::vector<session::Uuid>& sources() const {return sources_.sources();}
    void seat(const session::SitResponse&);
    struct View { session::Vec3 position{},focus{}; };
    // One frame. `subject`: the avatar, turned as it faces (as its seat when seated); `seat_root`: the seat's linkset root
    // while seated; `camera`: where the camera is now. None when neither camera applies.
    std::optional<View> update(const world::Pose& subject,const std::optional<world::Pose>& seat_root,
                               const session::Vec3& region_origin,const session::Vec3& camera,float seconds);
    bool following() const {return following_;}
    // A seat camera is in use: seated keys go to the simulator, as the reference viewer's sitCameraEnabled.
    bool seat_camera() const {return seated_ && sit_.has_value();}
    void zoom(float notches) {follow_.zoom(notches);}
private:
    FollowCamSources sources_;
    FollowCamera follow_;
    bool following_=false,seated_=false;
    std::optional<session::SitResponse> sit_;
};
}
