#pragma once
// <prism-day-timeline>: a day cycle track as a bar from 0 to 1 with hour ticks, its keyframes as markers above the bar
// and the scrubber's time as a line (doc/environment-ui.md). Press a marker to select it, drag it to move it (Shift:
// drag a copy), press or drag elsewhere to move the time, double-click away from the markers to add a key there.
// Left/Right step the time to the next 1% of the day (Shift 4%), Home/End go to the ends. Dispatches:
//   "keyselect"  parameters index (int)
//   "keymove"    parameters index (int), position (float), final (bool): while dragging, and once more on release
//                with final true
//   "keycopy"    parameters index (int), position (float): on release of a Shift-drag; the key stays where it is
//   "keyadd"     parameters position (float): double-click away from the markers
//   "scrub"      parameters position (float), step (bool): true from the keyboard, where every press should move
// Key positions it sends are clamped to 0..1 and snapped to 0.005, as the old viewer's editor does. A scrub is sent as
// it came: the owner settles where the time lands and sets it.
// It only draws what it is given: the owner changes the day and sets the keys again. While a key is dragged it follows
// `selected`, so the owner may re-sort the keys. RCSS: color colours the markers and ticks, image-color the selected
// marker and the time line (theme.rcss gives the defaults, drag and focus).
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Geometry.h>
#include <vector>

namespace prism {
class UiDayTimeline final : public Rml::Element, public Rml::EventListener {
public:
    explicit UiDayTimeline(const Rml::String& tag);
    ~UiDayTimeline() override;
    void SetKeys(std::vector<float> positions,int selected);
    void SetTime(float position);
    float Time() const {return time_;}
    // Off: markers still select and the time still moves, but keys can't be dragged, copied or added.
    void SetEditable(bool editable);
    void ProcessEvent(Rml::Event& event) override;
protected:
    void OnRender() override;
    void OnResize() override {dirty_=true;}
    void OnDpRatioChange() override {dirty_=true;}
    void ProcessDefaultAction(Rml::Event& event) override;
private:
    int KeyAt(Rml::Vector2f mouse);
    float PositionAt(Rml::Vector2f mouse);
    void Scrub(float position,bool always,bool step=false);
    void DropDrag();
    void EndDrag();
    std::vector<float> keys_;
    int selected_=-1,dragging_=-1,hovered_=-1;
    bool scrubbing_=false,moved_=false,copying_=false,editable_=true,focused_=false;
    float time_=0,grab_=0,press_x_=0,drag_position_=-1.f;
    Rml::Geometry geometry_;
    Rml::Colourb ink_,accent_;
    float opacity_=-1.f;
    bool dirty_=true;
};
}
