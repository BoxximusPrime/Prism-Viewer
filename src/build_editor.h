#pragma once
// Build mode's edit tool: keeps the simulator's selection in step with the viewer's, lets handles
// move, rotate and stretch the selected linkset when the simulator allows it, and sends the result.
#include "manipulator.h"
#include "scene.h"
#include "world_protocol.h"
#include <array>
#include <optional>
#include <span>
#include <utility>
#include <cmath>
#include <string>
#include <string_view>
#include <vector>

namespace prism::world {class WorldScene;}
namespace prism::session {class Session;}
namespace prism::build {

// The prim each Create button makes, with the reference viewer's shape parameters, at its default
// size of half a metre. A tree or grass is a plant of its own (not a volume), not selected when it arrives, its kind
// (one of 21 trees, 6 grasses) and a grass patch's size picked from `random`, as the reference viewer picks them.
inline std::optional<session::ObjectCreate> new_prim(std::string_view shape,unsigned random=0) {
    if(shape=="tree" || shape=="grass") {
        session::ObjectCreate plant;
        const bool tree=shape=="tree";
        plant.pcode=tree ? 255 : 95;plant.flags=0;plant.state=std::uint8_t(random%(tree ? 21u : 6u));
        // No shape of its own: the reference viewer sends its default (a circle along a line).
        plant.profile_curve=0x00;plant.path_curve=0x10;plant.path_scale_x=plant.path_scale_y=0;
        if(!tree) {
            const auto part=[&](unsigned shift,float low,float range){return low+float((random>>shift)&0xff)/255*range;};
            plant.scale={part(8,10,20),part(16,10,20),part(24,1,2)};
        }
        return plant;
    }
    struct Kind {const char* name;std::uint8_t profile,path;float s0,s1,t0,t1,ratio_x,ratio_y,shear_x;bool turned;};
    constexpr std::uint8_t square=0x01,circle=0x00,triangle=0x03,half_circle=0x05,line=0x10,ring=0x20;
    static constexpr Kind kinds[]{
        {"cube",square,line,0,1,0,1,1,1,0,false},{"prism",square,line,0,1,0,1,0,1,-.5f,false},
        {"pyramid",square,line,0,1,0,1,0,0,0,false},{"tetrahedron",triangle,line,0,1,0,1,0,0,0,false},
        {"cylinder",circle,line,0,1,0,1,1,1,0,false},{"hemicylinder",circle,line,.25f,.75f,0,1,1,1,0,false},
        {"cone",circle,line,0,1,0,1,0,0,0,false},{"hemicone",circle,line,.25f,.75f,0,1,0,0,0,false},
        {"sphere",half_circle,ring,0,1,0,1,1,1,0,true},{"hemisphere",half_circle,ring,0,1,0,.5f,1,1,0,false},
        {"torus",circle,ring,0,1,0,1,1,.25f,0,true},{"tube",square,ring,0,1,0,1,1,.25f,0,true},
        {"ring",triangle,ring,0,1,0,1,1,.25f,0,true}};
    const auto cut=[](float v){return std::uint16_t(std::lround(v/.00002f));};
    const auto ratio=[](float v){return std::uint8_t(200-std::lround(v/.01f));};
    for(const auto& kind:kinds) {
        if(shape!=kind.name)continue;
        session::ObjectCreate prim;
        prim.profile_curve=kind.profile;prim.path_curve=kind.path;
        prim.profile_begin=cut(kind.s0);prim.profile_end=std::uint16_t(50000-cut(kind.s1));
        prim.path_begin=cut(kind.t0);prim.path_end=std::uint16_t(50000-cut(kind.t1));
        prim.path_scale_x=ratio(kind.ratio_x);prim.path_scale_y=ratio(kind.ratio_y);
        prim.path_shear_x=std::uint8_t(std::int8_t(std::lround(kind.shear_x/.01f)));
        // Round shapes lie on their side: turned a quarter about Y.
        if(kind.turned)prim.rotation={0,.70710678f,0,.70710678f};
        return prim;
    }
    return std::nullopt;
}

// What the build window shows about the selection.
struct Selection {
    enum class State { none, editable, locked, no_modify, no_move, attachment, other_region } state=State::none;
    unsigned parts=0;
    Vec3 position{},size{},rotation{}; // region coordinates, metres, Euler degrees
    bool can_move=false,can_stretch=false; // position and rotation need move rights; size needs modify as well
    bool child=false; // one prim of a linkset, not its root (Edit linked parts)
    bool worn=false;  // the agent's own attachment: the position shown is its offset from the attachment point
    bool hud=false;   // on the agent's HUD
    bool several=false; // the refusal is for another object selected with it (Shift+click), not this one
};
// A placement in the frame of `parent` (the root for a child prim, the attachment point for a worn root), as
// MultipleObjectUpdate carries it for those.
inline Placement local_placement(const Placement& parent,const Placement& placed) {
    const auto inverse=conjugate(parent.rotation);
    Vec3 offset;for(unsigned i=0;i<3;++i)offset[i]=placed.position[i]-parent.position[i];
    return {rotate(inverse,offset),multiply(inverse,placed.rotation),placed.scale};
}
// The Object tab's transform rows.
enum class TransformField : std::uint8_t { position, size, rotation };

class Editor {
public:
    struct Frame {
        world::WorldScene* scene=nullptr;
        session::Session* session=nullptr; // null when offline: nothing is selected or sent
        SelectionKey selected;
        SceneId part=0;                    // the prim picked within it (Edit linked parts edits that prim alone)
        bool edit_parts=false;             // Edit linked parts
        std::uint64_t agent_region=0;      // only objects in this region are edited
        bool selecting=false;              // build mode is on: the selection is kept in step with the simulator
        std::optional<Tool> tool;          // none when no handles are shown (another tool, or faces being picked)
        Settings settings;
        View view;
        View hud_view;                     // the HUD's (View::hud), for an object on the HUD
        bool vertex_key=false;             // V is held: vertex snap (the window has the keyboard and nothing is typed into)
        bool aim_key=false;                // Ctrl+Shift are held: a drag of the free rotation sphere aims at the cursor
        // The other objects selected (Shift+click), each with the prim picked in it for Edit linked parts: the handles
        // move, rotate and stretch them with the selection, as long as the tool may act on every one.
        std::vector<std::pair<SelectionKey,SceneId>> others;
    };
    // Once per frame, after the scene has taken this frame's updates and before it is drawn.
    // Returns the handles to draw.
    std::vector<OverlayVertex> update(const Frame&);
    // Pointer input in window pixels. press is true when it took the pointer for a drag. With `copy` (Shift) a move
    // leaves a copy of the selection where it stood once the pointer has really moved: take_copy says when to make it.
    bool press(float x,float y,bool copy=false);
    bool take_copy() {return std::exchange(copy_ready_,false);}
    // A stretch was let go and sent: once, for Stretch textures (the scene's edit still holds where each prim began).
    bool take_stretched() {return std::exchange(stretched_,false);}
    void move(float x,float y);
    void release();
    void cancel();
    bool dragging() const {return manipulator_.dragging();}
    bool hovering() const {return bool(hover_) || bool(pivot_);}
    // Surface snap: a drag on the move tool's centre handle sets a world object down on whatever surface is under the
    // pointer, its side against it (its bottom on a floor, its top under a ceiling, a side against a wall). The surface
    // comes from a camera pick that sees through the object: take the pixel to pick (once per request), with the
    // prims to see through, and hand back what it found (world coordinates, the normal facing the eye).
    std::optional<std::array<int,2>> take_surface_pick() {return std::exchange(surface_wanted_,std::nullopt);}
    std::vector<SceneId> surface_skip() const {return moving_;}
    void surface_hit(const Vec3& point,const Vec3& normal);
    // The handles last returned are in HUD space (Renderer::set_hud_overlay), not the world's.
    bool on_hud() const {return hud_;}
    const Selection& selection() const {return selection_;}
    // Whether the selected object would take a drag with this tool, and why not. Moving and rotating a
    // whole linkset needs only the simulator's move permission; stretching needs modify as well.
    static Selection::State permission(std::uint32_t flags,Tool tool) {
        const bool move=(flags&world::object_move_flag)!=0,modify=(flags&world::object_modify_flag)!=0;
        const bool owner=(flags&world::object_you_owner_flag)!=0;
        if(tool==Tool::stretch && !modify)return Selection::State::no_modify;
        if(!move)return owner && modify ? Selection::State::locked : Selection::State::no_move;
        return Selection::State::editable;
    }
    // Whether the agent may take the object out of the world, as the reference viewer decides: it can
    // modify it, owns it, or nobody owns it. Attachments are detached instead.
    static bool deletable(std::uint32_t flags) {
        return (flags&world::object_modify_flag) || (flags&world::object_you_owner_flag) || !(flags&world::object_any_owner_flag);
    }
    // Why deleting deserves a second thought (locked, the only copy, someone else's), or empty.
    static std::string delete_warning(std::uint32_t flags) {
        std::string reasons;
        const auto add=[&](const char* reason){reasons+=reasons.empty() ? reason : std::string(", ")+reason;};
        if(!(flags&world::object_move_flag))add("is locked");
        if(!(flags&world::object_copy_flag))add("can't be copied");
        if((flags&world::object_any_owner_flag) && !(flags&world::object_you_owner_flag))add("belongs to someone else");
        if(reasons.empty())return {};
        if(const auto last=reasons.rfind(", ");last!=std::string::npos)reasons.replace(last,2," and ");
        return "This object "+reasons+". Delete it anyway?";
    }
private:
    void select(session::Session*,const std::optional<session::CommerceObject>&);
    // The vertex of `prims` (or, with `skip`, of the world prims near the pointer but those) nearest the pointer on
    // screen, within reach of it.
    std::optional<Vec3> nearest_vertex(std::span<const SceneId> prims,float x,float y);
    std::optional<Vec3> nearest_world_vertex(std::span<const SceneId> skip,float x,float y);
    // Vertex snap while dragging: the dragged vertex onto another prim's vertex near the pointer (along the handle's
    // axis or plane when one is dragged). True when the drag changed.
    bool snap_vertex(float x,float y);
    world::WorldScene* scene_=nullptr;
    session::Session* session_=nullptr;
    Manipulator manipulator_;
    std::optional<Target> target_;
    Placement root_{},drag_root_{};
    // The frame placements are sent in (see EditTarget::parent), now and as the drag began; whether the whole linkset moves.
    std::optional<Placement> parent_,drag_parent_;
    SceneId part_=0;
    bool linked_=true,hud_=false;
    Vec3 region_origin_{};
    SelectionKey key_;
    session::CommerceObject root_object_;
    std::optional<session::CommerceObject> selected_;
    Settings settings_;
    View view_;
    bool allowed_=false;
    Handle hover_;
    // Surface and vertex snap (V). The selection's prims; whether the object may take either (a world object with
    // the move tool); the vertex under the pointer that the handles stand on while V is held; the drag's kind.
    std::vector<SceneId> parts_;
    // The other objects a drag takes along (now, and as the drag began), and every prim moving, sorted (what the snaps
    // see through). With others the handles act on one box around them all: drag_box_ is that box as the drag began.
    struct Other {SelectionKey key;SceneId part=0;session::CommerceObject root;Placement placement;std::optional<Placement> parent;Vec3 region_origin{};Target target;};
    std::vector<Other> others_,drag_others_;
    Target drag_box_;
    std::vector<std::pair<SelectionKey,SceneId>> other_keys_;
    std::vector<SceneId> moving_;
    bool copy_wanted_=false,copy_ready_=false,stretched_=false;
    bool snappable_=false,vertex_key_=false;
    // Aim at cursor: whether it is on for this drag, and the point last aimed at. The point comes from the same pick as
    // surface snap's (take_surface_pick).
    bool aiming_=false;
    std::optional<Vec3> aimed_;
    std::optional<Vec3> pivot_;
    // Where a HUD object's move and rotate handles stand when its own centre would leave them off the screen (many HUDs
    // park most of themselves past the edge); a drag keeps how far that was from the centre, which it still turns about.
    std::optional<Vec3> hud_at_;
    Vec3 hud_shift_{};
    Target standing() const; // target_, with its handles where they are shown
    Transform transform() const; // the drag's, about the object's own centre
    enum class Mode : std::uint8_t {plain,surface,vertex} mode_=Mode::plain;
    // Where the dragged point (the vertex, or the box's centre) was as the drag began; the point a snap has reached
    // (drawn green); the selection's extent about its centre along the world's axes and the side last set down.
    Vec3 drag_pivot_{},low_{},high_{},contact_{};
    std::optional<Vec3> snapped_;
    std::array<float,2> pointer_{-1e6f,-1e6f},press_at_{};
    bool slop_=false;
    std::optional<std::array<int,2>> surface_wanted_;
    std::vector<Vec3> scratch_;
    Selection selection_;
    std::vector<session::ObjectEdit> outgoing_;
};

}
