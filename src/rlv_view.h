#pragma once
// RLV and what the person sees (doc/rlv.md): the camera's limits and offsets, the sky a script sets, and the few debug
// settings. What is drawn (spheres, overlay, silhouettes) is in rlv_vision.h. The renderer never asks it: the frame is
// handed values. Main thread only.
//
// The camera: commands only leave wishes and limits here. main.cpp's update_view takes the wishes, tells where the avatar is
// and holds the camera to the limits each frame; whatever moves the camera asks first, so that nothing pulls against them.
// The sky: commands wait in a queue, in order, and make at most one change a frame, to environment::Control's scripted layer.
#include "camera.h"
#include "character_controller.h"
#include "environment_control.h"
#include "rlv.h"
#include <cstddef>
#include <deque>
#include <limits>
#include <utility>

namespace prism::session { class Session; }

namespace prism::rlv {
class View {
public:
    using Point=DirectX::XMFLOAT3; // as the camera has it: the scene's metres, y up
    // Something @setcam_focus can name: where to look, how large it is, and what the camera follows if it moves.
    struct Target { Point point{}; float size=0; CameraAnchor anchor{}; Point origin{}; };
    // What it needs of the viewer; main.cpp fills it in. Any may be unset or give nothing (offline).
    struct Access {
        std::function<session::Session*()> session;
        std::function<Uuid()> agent;
        std::function<Camera()> camera;                                        // as drawn last
        std::function<std::optional<Target>(const Uuid&)> target;              // an avatar (its head) or a prim in the world
        std::function<std::optional<Point>(const Vec3& region)> place;         // a point of the agent's region
        std::function<environment::Control*()> sky;
        std::function<std::shared_ptr<const environment::DayCycle>()> day;     // the parcel's or region's, else the default day
        std::function<std::optional<bool>()> male;                             // the agent's shape
        std::function<float()> aspect;                                         // the view's width by its height
    };
    View(Engine&,Access); // registers its queries, forced actions and checks
    View(const View&)=delete;
    View& operator=(const View&)=delete;
    // Once a frame, also while minimised, after commands have run.
    void update(Clock::time_point now);
    // A logout or a new login, or RLV switched off: whatever it has under way is dropped, and what scripts set without a
    // restriction ends. The engine has told of every entry before.
    void reset();

    // ---- What the person may do. Each is a flag kept as restrictions change.
    bool mouselook_allowed() const {return !mouselook_;}
    bool focus_allowed() const {return !unlock_;}      // Alt-click, pan, pivot and Zoom In: a focus away from the avatar
    bool pictures_allowed() const {return !looks_;}    // photo mode and the agent pipe's camera
    bool sky_allowed() const {return !sky_locked_;}    // choosing or editing an environment

    // ---- The camera (update_view)
    // Something below has an effect: a limit, an offset, a forced view angle, or a wish not taken yet.
    bool camera_acts() const {return camera_acts_;}
    struct Body { Point head{},origin{},centre{}; };   // the eyes; where the camera rests by default (camera_rest); the middle
    void set_body(const std::optional<Body>& body) {body_=body;}
    // The camera's resting place in the avatar's frame, from the height it looks from: the usual one or the script's.
    Vec3 camera_rest() const {return rig_.value_or(CameraRig{}).eye;}
    const std::optional<CameraRig>& rig() const {return rig_;}
    bool distance_limited() const {return near_>0 || far_<unlimited;}
    // The view angle to use for `asked`, the viewer's own; a forced one replaces it where `forced` may.
    float view_angle(float asked,bool forced);
    // Puts the eye back within the distances and the view angle within its own; the camera keeps looking the way it did.
    // `asked` for the camera as it was asked for, before it is eased: what zoom_allowed goes by.
    void hold(Camera&,bool asked);
    bool within(const Point& eye,float slack=0) const {return excess(eye)<=slack+.001f;}
    // Metres the eye is outside the distances; 0 within them.
    float excess(const Point& eye) const;
    // The wheel: not further past a limit the camera is held at. take_rest_zoom is what the following camera's distance has to
    // be multiplied by first, so that a zoom back begins from where the camera is and not from where it was asked to be.
    bool zoom_allowed(float notches) const;
    float take_rest_zoom() {return std::exchange(held_ratio_,1.f);}
    enum class Mode : std::uint8_t { mouselook, third_person, reset };
    struct Look { Point eye{},point{}; CameraAnchor anchor{}; Point origin{}; };
    std::optional<Mode> take_mode();
    std::optional<Look> take_look();
    bool take_return();          // the camera goes back to the avatar: @setcam_unlock has just begun
    // The person's own Reset, in Camera Controls: ends what scripts forced without holding it, the divisor below too.
    void release_camera();

    // @setdebug_renderresolutiondivisor: above 1 the scene is to be shown in squares of this many pixels. It ends with the
    // object that forced it last.
    unsigned resolution_divisor() const {return divisor_;}
private:
    static constexpr float unlimited=std::numeric_limits<float>::infinity();
    struct SkyChange {
        enum class Kind : std::uint8_t { edit, moment, shared, asset } kind=Kind::edit;
        Uuid object{};                                   // who asked
        std::function<void(environment::Sky&)> edit;
        float moment=0;                                  // of the day
        std::string asset;
        std::optional<Clock::time_point> until;          // an asset's wait
    };
    void add_camera();
    void add_sky();
    void add_debug();
    void set_divisor(unsigned by,const Uuid& object);
    void changed(const Change&);
    void refresh();
    void place_rig();
    void acts();
    Result force_offset(const Call&,int which);
    Result force_focus(const Call&);
    std::optional<std::string> camera_query(const Call&) const;
    float angle() const;
    environment::Control* sky() const {return access_.sky ? access_.sky() : nullptr;}
    Result force_sky(const Call&);
    std::optional<std::string> sky_query(const Call&);
    void run_sky();              // what waits, as far as it can go
    void show_sky();             // the draft, to Control
    bool draft_from_shown(environment::Control&);
    void turn_sun(environment::Sky&,std::optional<float> east,std::optional<float> altitude);
    std::pair<float,float> sun_angles(const environment::Sky&) const;
    Engine& engine_;
    Access access_;
    // Restrictions as they count now
    bool mouselook_=false,unlock_=false,looks_=false,sky_locked_=false,camera_held_=false,angle_limited_=false,camera_acts_=false;
    std::optional<float> head_near_,head_far_;           // the effective @setcam_avdist limits, for the queries
    float near_=0,far_=unlimited;                        // the distances that apply
    bool from_origin_=false;                             // measured from the default camera and not from the head
    std::optional<float> angle_least_,angle_most_;
    // What scripts forced, and the angle from before the first limit on it
    std::optional<Vec3> forced_eye_,forced_focus_;
    std::optional<float> forced_scale_,forced_angle_,angle_before_;
    std::optional<CameraRig> rig_;
    std::optional<Body> body_;
    float asked_angle_=default_view_angle,held_ratio_=1;
    std::optional<Mode> mode_;
    std::optional<Look> look_;
    bool return_=false;
    // The sky
    std::deque<SkyChange> sky_queue_;
    std::optional<environment::Sky> draft_;              // the scripted sky being changed; as shown unless draft_new_
    std::shared_ptr<const environment::Water> draft_water_;
    std::uint64_t draft_revision_=0;                     // of the layer it was shown as
    bool draft_new_=false;
    // The old sun controls can't be read back from a rotation once the sun is past the top: what they were set to, and the
    // rotation it gave.
    struct SunSet { float east=0,altitude=0; environment::Quat rotation{}; };
    std::optional<SunSet> sun_set_;
    // Debug settings
    std::string avatar_sex_;
    unsigned divisor_=1;
    Uuid divisor_from_{};                                // who forced it, while it is above 1
};
}
