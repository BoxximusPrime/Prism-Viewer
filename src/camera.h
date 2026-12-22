#pragma once
#include "view_distance.h"
#include <DirectXMath.h>
#include <atomic>
#include <cstdint>
#include <optional>

namespace prism {
inline constexpr float default_camera_fov=1.0471976f; // 60 degrees
struct Camera {
    DirectX::XMFLOAT3 position{10.f,9.f,-15.f};
    float yaw=-.588f,pitch=-.37f;
    float draw_distance=default_draw_distance;
    // About the view direction, positive turning the picture clockwise. Mouselook while seated follows the head's tilt.
    float roll=0;
    // Vertical field of view, radians. Photo mode's lens changes it.
    float fov=default_camera_fov;
    // Metres to the near plane: mouselook brings it in so the own head and shoulders cut less of the view.
    float near_clip=.1f;
};
DirectX::XMMATRIX camera_view(const Camera&);
// The view's axes in render space (Y up): right and up are those of the picture, with the roll.
struct CameraBasis {DirectX::XMFLOAT3 forward,right,up;};
CameraBasis camera_basis(const Camera&);
DirectX::XMMATRIX camera_projection(const Camera&,unsigned width,unsigned height);
// Geometry is placed relative to an eye before it is projected. A skybox at 3000 m has world
// coordinates that single precision resolves to a quarter millimetre, and projecting them
// directly subtracts two such numbers for every vertex. These move a world matrix into the
// eye's space and give the clip matrix that takes positions in that space.
DirectX::XMMATRIX eye_relative(const DirectX::XMFLOAT4X4& world,const DirectX::XMFLOAT3& eye);
DirectX::XMFLOAT4X4 eye_relative_clip(const DirectX::XMFLOAT4X4& clip,const DirectX::XMFLOAT3& eye);
struct ViewFrustum {
    explicit ViewFrustum(DirectX::FXMMATRIX view_projection);
    ViewFrustum(DirectX::FXMMATRIX view_projection,const Camera& camera);
    bool intersects(DirectX::XMFLOAT4 sphere) const;
    // Off: the planes are tried one after another, as before 2026-11-21 (agent switch debug.frustum_packed).
    static inline std::atomic<bool> packed{true};
private:
    DirectX::XMFLOAT4 planes_[6];
    // The planes again by component, eight wide, so a sphere meets all six in one step; the last two reject nothing.
    // A place with eight shadowed projectors tests every instance against ten frusta a frame.
    float nx_[8]{},ny_[8]{},nz_[8]{},d_[8]{};
    DirectX::XMFLOAT3 eye_{};
    float draw_range_=0;
};
std::optional<DirectX::XMFLOAT3> camera_surface(const Camera&,int x,int y,float depth,unsigned width,unsigned height,
                                               DirectX::XMFLOAT2 jitter={});

inline constexpr float default_camera_smoothing=.05f;
inline float bounded_camera_smoothing(float value) {
    return std::isfinite(value) ? std::clamp(value,0.f,1.f) : default_camera_smoothing;
}
class CameraSmoothing {
public:
    Camera view(const Camera& target) const;
    // `anchor`: what the camera follows (the agent's avatar as drawn), when it follows one. The camera is then smoothed
    // relative to it, as the reference viewer smooths an avatar-relative camera (LLAgentCamera::updateCamera): it moves
    // with its subject at once, and only its own movement about it is eased. Without one it is eased where it stands.
    Camera update(const Camera& target,float seconds,float half_life,std::optional<DirectX::XMFLOAT3> anchor={});
    void reset() {smoothed_.reset();anchor_.reset();}
private:
    std::optional<Camera> smoothed_;
    std::optional<DirectX::XMFLOAT3> anchor_;
};
struct CameraAnchor {
    std::uint64_t id=0,lifetime=0; // Avatar group IDs carry their own lifetime.
};

enum class CameraDrag { zoom,orbit,pan };
inline CameraDrag camera_drag_mode(bool control,bool shift) {
    return control ? (shift ? CameraDrag::pan : CameraDrag::orbit) : CameraDrag::zoom;
}
class FreeCamera {
public:
    bool focus(const Camera&,const DirectX::XMFLOAT3& point);
    // As focus, and the eye also moves in along its line to `distance` from the point (when it is farther).
    bool approach(const Camera&,const DirectX::XMFLOAT3& point,float distance);
    // As focus, and the eye also moves to `eye`.
    bool look(const Camera&,const DirectX::XMFLOAT3& eye,const DirectX::XMFLOAT3& point);
    void track(CameraAnchor anchor,const DirectX::XMFLOAT3& origin) {anchor_=anchor;anchor_origin_=origin;}
    // Keeps the focus where it is in space and stops following the anchor (an edited object moves without the camera).
    void untrack() {anchor_={};}
    CameraAnchor anchor() const {return anchor_;}
    void update_anchor(const std::optional<DirectX::XMFLOAT3>& origin);
    void drag(Camera&,float dx,float dy,float width,CameraDrag mode,bool zoom_vertical=true);
    void update(Camera&,float seconds);
    void return_to_avatar(const Camera&);
    void follow(Camera&,const Camera& avatar,float seconds);
    void zoom(float notches);
    // Camera Controls' pads: turns about the focus (radians, added to the view's yaw and pitch), and the eye and focus
    // moved together along the view's right and up (metres).
    void orbit(float yaw,float pitch);
    void pan(float right,float up);
    void reset() {focus_.reset();anchor_={};returning_=false;}
    bool active() const {return focus_.has_value();}
    bool returning() const {return returning_;}
    const std::optional<DirectX::XMFLOAT3>& target() const {return focus_;}
    // Where the eye is going, while active.
    const DirectX::XMFLOAT3& eye() const {return goal_.position;}
private:
    std::optional<DirectX::XMFLOAT3> focus_;
    CameraAnchor anchor_{};
    DirectX::XMFLOAT3 anchor_origin_{};
    DirectX::XMFLOAT3 visible_focus_{};
    Camera goal_{};
    Camera focus_start_{};
    DirectX::XMFLOAT3 focus_start_target_{};
    float focus_elapsed_=0;
    bool returning_=false;
};
}
