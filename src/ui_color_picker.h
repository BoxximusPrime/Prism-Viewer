#pragma once
#include "color_model.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/Geometry.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Rml { class ElementDocument; }

namespace prism {
class UiWindow;

// <prism-color-surface axis="xy|x|y">: a gradient drawn from a colour function, with a marker the user drags or
// nudges with the arrow keys (Shift for bigger steps). "xy" is a field, "x" a horizontal track, "y" a vertical strip.
// Dispatches "change" with parameters u (left to right) and v (top to bottom), both 0..1.
class UiColorSurface final : public Rml::Element {
public:
    explicit UiColorSurface(const Rml::String& tag) : Element(tag) {}
    using Shade = std::function<color::Rgb(float u,float v)>;
    // `columns` by `rows` cells, each corner evaluated exactly; the UI blends vertex colours in linear light, so
    // cells are kept small enough that the blend matches the function closely.
    void SetShade(Shade shade,int columns,int rows);
    // Re-evaluates the shade, for when what it reads has changed.
    void Refresh() {shade_dirty_=true;}
    void SetMarker(float u,float v);
    Rml::Vector2f Marker() const {return marker_;}
protected:
    void OnRender() override;
    void OnResize() override {shade_dirty_=marker_dirty_=true;}
    void OnDpRatioChange() override {shade_dirty_=marker_dirty_=true;}
    void ProcessDefaultAction(Rml::Event& event) override;
private:
    void Pick(Rml::Vector2f mouse);
    void Move(Rml::Vector2f marker);
    Shade shade_;
    int columns_=1,rows_=1;
    Rml::Vector2f marker_{.5f,.5f};
    Rml::Geometry shade_geometry_,marker_geometry_;
    float opacity_=-1.f;
    bool shade_dirty_=true,marker_dirty_=true;
};

// What asks for a colour. `changed` runs on every edit while the picker is open (live preview); `accepted` on OK;
// `cancelled` on Cancel, the close button, or when another request replaces this one, after `changed` has been
// called once more with the initial colour.
struct ColorPickerRequest {
    std::string title="Color";
    color::Rgb initial{1,1,1};
    std::function<void(const color::Rgb&)> changed;
    std::function<void(const color::Rgb&)> accepted;
    std::function<void()> cancelled;
};

// The colour picker window (ui/color-picker.rml). It listens to its own controls; the owner binds it to each
// loaded document and forwards Enter/Escape for its text fields.
class ColorPicker final : public Rml::EventListener {
public:
    // False when the document lacks the window or one of its controls; the picker then stays closed.
    bool bind(Rml::ElementDocument*);
    void open(ColorPickerRequest);
    void accept();
    void cancel();
    bool is_open() const {return open_;}
    const color::State& state() const {return state_;}
    void set_color(const color::Rgb&);
    // Enter commits and Escape restores a focused picker field. True when the key was the picker's.
    bool key(unsigned message,std::uintptr_t key);
    void ProcessEvent(Rml::Event&) override;
private:
    enum class Mode {spectrum,square,sliders};
    void surface_changed(Rml::Element*,float u,float v);
    bool field_changed(Rml::Element*);
    // After any edit: shows the colour everywhere except the control being typed into, and tells the requester.
    void changed(Rml::Element* except=nullptr);
    void show(Rml::Element* except=nullptr);
    void show_mode();
    void show_recent();
    void close(bool notify_cancel);
    void copy(const std::string& format);
    void paste();
    void status(const std::string&);
    Rml::Element* element(const char* id) const;
    void set_field(const char* id,const std::string& value,Rml::Element* except);
    Rml::ElementDocument* document_=nullptr;
    UiWindow* window_=nullptr;
    ColorPickerRequest request_;
    color::State state_{color::Rgb{1,1,1}};
    color::Rgb original_{1,1,1};
    std::vector<color::Rgb> recent_;
    Mode mode_=Mode::spectrum;
    bool open_=false,syncing_=false;
};
}
