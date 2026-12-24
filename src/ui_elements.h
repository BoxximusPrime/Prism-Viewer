#pragma once

#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/XMLNodeHandler.h>
#include <RmlUi/Core/Geometry.h>
#include "frame_stats.h"

#include <array>
#include <chrono>
#include <functional>
#include <vector>

namespace Rml { class ElementText; }

namespace prism {

// RmlUi has no built-in <button>; use its form-control behavior for disabled/focus states.
class UiButton final : public Rml::ElementFormControl {
public:
    explicit UiButton(const Rml::String& tag) : ElementFormControl(tag) {}
    Rml::String GetValue() const override { return GetAttribute<Rml::String>("value",""); }
    void SetValue(const Rml::String& value) override { SetAttribute("value",value); }
    bool IsSubmitted() override { return false; }
};

// RmlUi moves a slider only for a press on its track, a few pixels tall. Listening on the context, this takes a press
// or a drag anywhere on a horizontal range input's own box (its full height) as one on the track.
class UiSliderReach final : public Rml::EventListener {
public:
    void ProcessEvent(Rml::Event&) override;
};

class UiChatBubble final : public Rml::Element {
public:
    explicit UiChatBubble(const Rml::String& tag) : Element(tag) {}
protected:
    void OnUpdate() override;
private:
    Rml::String measured_text_;
    Rml::FontFaceHandle measured_font_ = 0;
    float measured_padding_ = -1.f;
};

class UiWindow final : public Rml::Element, public Rml::EventListener {
public:
    explicit UiWindow(const Rml::String& tag);
    ~UiWindow() override;
    struct State {
        Rml::Dictionary placement;
        bool open = true;
        bool minimized = false;
        bool focused = false;
        float scroll = 0.f;
        int stack_order = 0;
    };
    Rml::Element* Content() const { return content_; }
    using Rml::Element::GetInnerRML;
    // Open, and so still owned and kept up to date by its feature, though perhaps minimized; IsShown is on screen.
    bool IsOpen() const { return !IsClassSet("hidden"); }
    bool IsMinimized() const { return IsOpen() && IsClassSet("minimized"); }
    bool IsShown() const { return IsOpen() && !IsMinimized(); }
    // Opening a minimized window brings it back, as focusing or activating it does; closing one forgets it was minimized.
    void SetOpen(bool open, bool animate = true) { Show(open,false,animate); }
    // Off the screen with a button for it along the top (ui_window_tray.cpp). Windows with the class no-minimize have no
    // button for this and ignore it.
    void Minimize(bool animate = true);
    // Goes up when any window is minimized or brought back, or a minimized one's title or icon changes.
    static unsigned MinimizeSerial() { return minimize_serial_; }
    unsigned MinimizeOrder() const { return minimize_order_; }
    void SetSoundCallback(std::function<void(bool)> callback) { sound_callback_ = std::move(callback); }
    static void ClearFocus(Rml::ElementDocument* document);
    // Raises the window to the top and marks it focused, as a click on it does.
    void Activate() { if (IsMinimized()) SetOpen(true); else if (IsOpen()) BringToFront(); }
    State SaveState();
    void RestoreState(const State& state);
    // Left, top, width and height in density-independent pixels.
    std::array<float,4> Geometry();
    void RestoreGeometry(const std::array<float,4>& geometry);
    // Back to where and how big its style sheet puts it.
    void ResetGeometry();
    // Goes up each time the window is laid out. What is placed over a layout (a selection's boxes over the text) is
    // placed again when this has moved, and not otherwise.
    unsigned LayoutSerial() const { return layout_serial_; }
    void SetInnerRML(const Rml::String& rml) override;
    void GetInnerRML(Rml::String& rml) const override;
    void ProcessEvent(Rml::Event& event) override;
protected:
    void OnAttributeChange(const Rml::ElementAttributes& attributes) override;
    void OnLayout() override;
    void OnUpdate() override;
private:
    void Show(bool open, bool minimized, bool animate);
    void BringToFront();
    static inline unsigned minimize_serial_ = 0;
    unsigned minimize_order_ = 0;
    unsigned layout_serial_ = 0;
    std::function<void(bool)> sound_callback_;
    Rml::Element *content_ = nullptr, *move_ = nullptr, *close_ = nullptr, *minimize_ = nullptr, *resize_ = nullptr, *entrance_ = nullptr, *title_icon_ = nullptr, *action_ = nullptr, *action_icon_ = nullptr;
    Rml::ElementText* title_ = nullptr;
    bool placed_ = false;
    float pending_scroll_ = -1.f;
    std::chrono::steady_clock::time_point entrance_started_{};
};

// A history chart for the resource monitor (ui_resource_monitor.cpp): lines, or areas stacked on one another,
// across the content box with the newest value at the right. Its colour sets the grid's.
class UiChart final : public Rml::Element {
public:
    explicit UiChart(const Rml::String& tag) : Element(tag) {}
    enum class Mode { lines, stacked };
    struct Series { std::vector<float> values; Rml::Colourb color; bool fill=false; };
    // slots: how many values span the width. ceiling: the top of the scale; 0 picks a round one above the data.
    // marker: a level drawn as a faint line (0 for none).
    void Set(Mode mode,std::vector<Series> series,std::size_t slots,float ceiling=0.f,float marker=0.f);
    float Ceiling() const { return ceiling_; }
    // Draws one series at full strength and dims the rest; -1 draws them all alike.
    void SetHighlight(int series) { if (series!=highlight_) { highlight_=series; dirty_=true; } }
protected:
    void OnRender() override;
    void OnResize() override { dirty_ = true; }
    void OnDpRatioChange() override { dirty_ = true; }
private:
    int highlight_ = -1;
    Mode mode_ = Mode::lines;
    std::vector<Series> series_;
    std::size_t slots_ = 2;
    float ceiling_ = 1.f, marker_ = 0.f, opacity_ = -1.f;
    Rml::Colourb grid_{};
    Rml::Geometry geometry_;
    bool dirty_ = true;
};

// Routes authored children into the content area, leaving generated chrome intact.
class UiWindowNodeHandler final : public Rml::XMLNodeHandler {
public:
    Rml::Element* ElementStart(Rml::XMLParser*, const Rml::String&, const Rml::XMLAttributes&) override;
    bool ElementEnd(Rml::XMLParser*, const Rml::String&) override { return true; }
    bool ElementData(Rml::XMLParser*, const Rml::String&, Rml::XMLDataType) override;
};

class UiFrameGraph final : public Rml::Element {
public:
    explicit UiFrameGraph(const Rml::String& tag);
    void Sample(double interval_ms);
    void Clear();
    const FrameStats& Stats() const { return stats_; }
    void SetStats(const FrameStats& stats);
    const RenderStats& Rendering() const { return rendering_; }
    void SetRendering(const RenderStats& stats) { rendering_=stats; }
protected:
    void OnRender() override;
    void OnResize() override { dirty_ = true; }
    void OnDpRatioChange() override { dirty_ = true; }
private:
    void Refresh();
    FrameStats stats_;
    RenderStats rendering_;
    std::array<Rml::ElementText*,4> render_labels_{},render_values_{};
    std::array<Rml::Element*,3> metrics_{};
    std::array<Rml::ElementText*,3> values_{};
    std::array<Rml::Colourb,3> colors_{};
    Rml::Element* plot_ = nullptr;
    Rml::Element* fast_plot_ = nullptr;
    Rml::ElementText* ceiling_ = nullptr;
    Rml::ElementText* fast_ceiling_ = nullptr;
    Rml::Geometry geometry_;
    float scale_ = 60.f, fast_scale_ = 60.f, opacity_ = -1.f;
    bool dirty_ = true;
};

// Number fields: an <input type="text" data-step="0.01"> (optionally data-min, data-max) takes the mouse wheel over it,
// a step a notch (Shift ten, Ctrl a tenth), and commits as Enter would: its handlers see a keydown of KI_RETURN.
// Commits are at most one each 150 ms while the wheel turns, and one when it stops (update_number_fields, each frame).
void bind_number_fields(Rml::Element* root);
void update_number_fields();

// For a readout that changes on every frame. Any change of text has RmlUi lay the whole interface out again (it has
// no partial layout) and the draw waits for that: 10 ms of every frame while an animation played in a busy region
// (2026-12-19). This puts the new text where the line laid out last stands, keeping the edge its alignment holds,
// and nothing is laid out; the next real layout places it as it would have. Only for one line in a box that does
// not take its size from its text. False when the text has no line yet: the caller sets it the ordinary way.
bool live_text(Rml::Element* element,const std::string& value);
}
