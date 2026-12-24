#pragma once
// The build tool's in-world handles: their geometry, which one is under the pointer, and what a drag
// on one does. Everything is in Second Life world coordinates (X east, Y north, Z up, metres) except
// overlay vertices, which are in the renderer's coordinates (camera.h).
#include "camera.h"
#include <array>
#include <cstdint>
#include <optional>
#include <vector>

namespace prism::build {

using Vec3=std::array<float,3>;
using Quat=std::array<float,4>; // x, y, z, w

enum class Tool : std::uint8_t { move, rotate, stretch };
enum class Part : std::uint8_t { none, axis, plane, center, ring, view_ring, trackball, face, corner };
struct Handle {
    Part part=Part::none;
    std::uint8_t axis=0; // axis, plane normal or ring axis; corner: one bit per positive axis
    std::int8_t sign=1;  // which face of the box
    bool operator==(const Handle&) const = default;
    explicit operator bool() const {return part!=Part::none;}
};
// What is being edited: its placement, and the box the stretch handles sit on, in its own frame.
struct Target {
    Vec3 position{};
    Quat rotation{0,0,0,1};
    Vec3 box_center{},box_half{.5f,.5f,.5f};
    Vec3 scale{1,1,1}; // size of the part whose placement this is; stretches are kept within prim limits
};
struct View {
    Camera camera;
    unsigned width=1,height=1;
    float dpi=1; // physical pixels per 96-dpi pixel
    // The HUD's orthographic view instead of the camera's (avatar::hud::View): X is depth (away from the eye), -Y is
    // screen right and Z is up, the screen's height spans 1/zoom, and rays start at near_depth.
    bool hud=false;
    float zoom=1,near_depth=-1;
};
struct Settings {
    Tool tool=Tool::move;
    bool local=false;       // move and rotate along the object's axes rather than the world's
    bool snap=false;
    float grid=1;           // metres
    Vec3 grid_origin{};     // world position of the region's corner: snapped positions are whole region coordinates
    bool both_sides=false;  // stretching keeps the centre rather than the opposite side
    bool faces=true;        // single-axis stretch handles; a linkset only stretches evenly from its corners
};
// A drag's effect, relative to the state the drag began from. Only one kind is ever not identity.
struct Transform {
    Vec3 translation{};
    Quat rotation{0,0,0,1};
    Vec3 pivot{};            // rotation centre, world
    Vec3 scale{1,1,1};       // per axis of the target's frame
    Vec3 anchor{};           // point that a stretch keeps still, in the target's frame
};
struct Placement {Vec3 position{};Quat rotation{0,0,0,1};Vec3 scale{1,1,1};};
Vec3 rotate(const Quat&,const Vec3&);
Quat multiply(const Quat&,const Quat&);
inline Quat conjugate(const Quat& q) {return {-q[0],-q[1],-q[2],q[3]};}
// Second Life Euler angles (X, then Y, then Z) in radians, as the build window shows rotations.
Vec3 euler(const Quat&);
Quat from_euler(const Vec3& radians);
// Where a part that sat at `part` when the drag began goes. `start` is the target as it was then.
Placement apply(const Transform&,const Target& start,const Placement& part);
inline constexpr float min_prim_size=.01f,max_prim_size=64;

// color: RGBA8, red in the low byte. style: overlay_behind_scene hides it where the scene is nearer; overlay_ban_stripes draws
// the ban-line bands, `pattern` being metres along the wall and its height.
inline constexpr std::uint32_t overlay_behind_scene=1,overlay_ban_stripes=2;
struct OverlayVertex {DirectX::XMFLOAT3 position;std::uint32_t color;DirectX::XMFLOAT2 pattern{};std::uint32_t style=0;};

class Manipulator {
public:
    Handle hit(const View&,const Target&,const Settings&,float x,float y) const;
    // Triangles. `hover` is drawn highlighted; while dragging only the active handle is drawn, with a guide.
    void draw(std::vector<OverlayVertex>&,const View&,const Target&,const Settings&,Handle hover) const;
    bool begin(const View&,const Target&,const Settings&,Handle,float x,float y);
    // Moves the drag to the pointer; false when nothing changed (or the pointer gives no answer).
    bool update(const View&,float x,float y);
    void end() {active_={};}
    // Aim at cursor, in a drag of the free rotation sphere: turns the target's underside (its own -Z, the way a projector
    // shines) to face `point`, by the shortest way from how it stood when aiming began. end_aim gives the drag back to the
    // sphere from there, the pointer being at x, y. aim is false when nothing changed.
    bool aim(const Vec3& point);
    void end_aim(const View&,float x,float y);
    // Replaces the drag's move (surface and vertex snap work out where it goes themselves).
    void set_translation(const Vec3& translation) {transform_.translation=translation;}
    bool dragging() const {return bool(active_);}
    Handle active() const {return active_;}
    const Transform& transform() const {return transform_;}
    const Target& start() const {return start_;}
private:
    Handle active_;
    Target start_;
    Settings settings_;
    Transform transform_;
    Vec3 grab_{},axis_{},previous_{};
    float grab_param_=0,extent_=0,angle_=0;
    Quat accumulated_{0,0,0,1};
    std::optional<Quat> aim_from_; // the turn so far when aiming began
    bool screen_ring_=false;
    float ring_pixels_=0;
    std::array<float,2> pointer_{},tangent_{};
};

// A point's place in the window (pixels) and its depth, or nothing when it is behind the eye.
std::optional<std::array<float,3>> screen_point(const View&,const Vec3&);
// The ray under a pointer: where it starts and which way it goes (unit length).
struct PointerRay {Vec3 origin,direction;};
PointerRay pointer_ray(const View&,float x,float y);
// Metres a 96-dpi pixel covers one metre in front of the eye (it grows with distance).
float pixel_slope(const View&);
// The vertex and surface snap markers: a screen-facing square `size` 96-dpi pixels across at `point`, filled or
// drawn as an outline with a dot.
inline constexpr std::uint32_t marker_yellow=0xff26ccffu,marker_green=0xff99ff33u; // RGBA8, red in the low byte
void draw_point_marker(std::vector<OverlayVertex>&,const View&,const Vec3& point,std::uint32_t color,bool filled,float size=12);

// Many screen-facing lines `width` 96-dpi pixels wide (the Land tool's brush).
void draw_lines(std::vector<OverlayVertex>&,const View&,const std::vector<std::array<Vec3,2>>& lines,float width,std::uint32_t color);
// Aim at cursor's dotted line.
void draw_dotted_line(std::vector<OverlayVertex>&,const View&,const Vec3& from,const Vec3& to,std::uint32_t color);

// Build > Show Lights and Show Probes: a badge `source_icon_size` 96-dpi pixels across on a light's or a reflection
// probe's own position (renderer space), a bulb or a ringed ball. Drawn over everything, as in the previous viewer.
enum class SourceIcon : std::uint8_t { light, probe };
inline constexpr float source_icon_size=28,source_icon_range=128; // pixels; metres from the eye
void draw_source_icon(std::vector<OverlayVertex>&,const View&,const DirectX::XMFLOAT3& position,SourceIcon);

// Where an object dragged from the inventory would be rezzed: a flat target on the surface at `point` (renderer space,
// y up), sized for its distance from `eye`, with a ring that pulses outward over time. Green when it can go there, red
// when it cannot (another region, an avatar).
void draw_rez_marker(std::vector<OverlayVertex>&,const DirectX::XMFLOAT3& point,const DirectX::XMFLOAT3& eye,bool allowed,float seconds);

}
