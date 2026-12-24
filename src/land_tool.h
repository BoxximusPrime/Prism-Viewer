#pragma once
// The Build window's Land tool in the world: a drag selects ground on the 4 m parcel grid (a double-click the whole parcel),
// or brushes the ground, as the previous viewer's LLToolSelectLand and LLToolBrushLand did. It finds the ground under the
// pointer on the viewer's own heights, through anything standing on it. The ground changes when the simulator sends its new heights.
#include "manipulator.h"
#include "session_messages.h"
#include "terrain_geometry.h"
#include <chrono>
#include <memory>

namespace prism::session {class Session;struct ParcelSelection;}
namespace prism::build {

enum class LandMode : std::uint8_t { flatten, raise, lower, smooth, roughen, revert, select }; // the brushes as the simulator numbers them
struct LandSettings {LandMode mode=LandMode::select;float size=2,strength=1;}; // size: metres from the middle to the edge

class LandTool {
public:
    struct Frame {
        std::shared_ptr<const world::Terrain> ground; // the agent's region's
        Vec3 offset{};                                // where that region is in the scene
        View view;
        std::optional<LandSettings> settings;         // none while another tool is in use
    };
    // Once a frame: sends what the pointer has done (with a session) and draws the brush.
    void update(const Frame&,session::Session*,std::vector<OverlayVertex>&);
    // The window's messages. While the tool is in use a press never reaches the world. `again`: the second of a double-click.
    bool press(float x,float y,bool again);
    void move(float x,float y) {x_=x;y_=y;}
    void release();
    void cancel();
    bool active() const {return frame_.settings.has_value();}
    bool dragging() const {return dragging_;}
    bool brushing() const {return dragging_ && active() && frame_.settings->mode!=LandMode::select;}
    void undo() {undo_=true;}
    // The rectangle being dragged, or just asked for and not answered yet.
    std::optional<session::LandArea> area() const;
    // Where a brush stroke has begun (region-local), once.
    std::optional<Vec3> take_stroke() {return std::exchange(stroke_,std::nullopt);}
private:
    std::optional<Vec3> ground_at(float x,float y) const; // region-local
    void brush(session::Session&,const Vec3& at,float seconds) const;
    Frame frame_;
    float x_=-1e6f,y_=-1e6f,height_=0;
    bool dragging_=false,ended_=false,undo_=false,deselect_=false;
    std::optional<Vec3> stroke_,parcel_,start_,end_;
    std::optional<session::LandArea> wanted_;bool send_wanted_=false;
    std::chrono::steady_clock::time_point sent_{},asked_{};
};
// Apply: the change made once to everything selected.
bool change_selected_land(session::Session&,const session::ParcelSelection&,const LandSettings&,const world::Terrain& ground);

}
