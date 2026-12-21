#pragma once
// The Environment window (ui/environment.rml, doc/environment-ui.md): what is drawn and where it comes from, the
// presets and time, quick picks, the settings items (the old My Environments), Personal Lighting and the land's
// environment. It shows what environment::Control holds and asks Control (and Ui, through the services) for changes.
#include "environment_control.h"
#include "lighting_preset.h"
#include <RmlUi/Core/EventListener.h>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Rml { class Element; class ElementDocument; }

namespace prism {
class UiWindow;
class ColorPicker;

// The land the agent stands on: the region's handle (0 offline) and the parcel's local id (-1 while it is not known).
struct EnvironmentLand {
    std::uint64_t region=0;std::int32_t parcel=-1;
    // Whether a change asked for here still goes to the same land now.
    bool holds(bool whole_region,const EnvironmentLand& now) const {
        return region==now.region && (whole_region || parcel<0 || now.parcel<0 || parcel==now.parcel);
    }
};

// What the Environment window and editor need from the rest of the interface, set by Ui.
struct EnvironmentServices {
    environment::Control* control=nullptr;
    ColorPicker* colors=nullptr;
    void* owner=nullptr; // the main window (HWND), for file dialogs
    // The texture picker: `chosen` runs with each texture picked, and with the first again on Revert and Cancel. `quick`:
    // buttons beside None, a label and a texture each ("Default").
    std::function<void(std::string title,session::Uuid current,std::function<void(const session::Uuid&)> chosen,
        std::vector<std::pair<std::string,session::Uuid>> quick)> pick_texture;
    // Closes it when it is open for one of them, keeping what was picked: nothing more is sent.
    std::function<void()> close_texture;
    std::function<EnvironmentLand()> land;
    // Asks before `confirm` runs (Ui::confirm_action).
    std::function<void(const std::string& title,const std::string& message,const std::string& label,std::function<void()> confirm)> confirm;
    // A time-of-day preset (none: no preset). Ui keeps the preset and clears the local layer.
    std::function<void(std::optional<lighting::Preset>)> preset;
    // Back to the shared environment: no preset, no local layer, the real time.
    std::function<void()> use_shared;
    // The time sliders back to the real time (the preset or shared day keeps going).
    std::function<void()> real_time;
    // The editor: an item, a new settings of a kind (from what is drawn now), or the parcel's or region's day.
    std::function<void(const environment::Item&)> edit_item;
    std::function<void(environment::Kind)> edit_new;
    std::function<void(environment::SharedChange::Target)> edit_shared;
    // Moves a settings item (an inventory id) to the trash; the window has already asked.
    std::function<void(const std::string& item)> trash_item;
};

class EnvironmentWindow final : public Rml::EventListener {
public:
    enum class Tab : std::uint8_t { now, inventory, adjust, land };
    // What Ui holds that the window shows: the preset in use and whether a time of its own is chosen.
    struct State { std::optional<lighting::Preset> preset; bool custom_time=false; };
    // False when the document lacks the window (id "environment") or one of its controls; it then stays closed.
    bool bind(Rml::ElementDocument*);
    void set_services(EnvironmentServices services) {services_=std::move(services);}
    void open(std::optional<Tab> tab={});
    void close();
    bool is_open() const;
    bool showing_time() const; // the time sliders are in sight
    void show_tab(Tab);
    // The Inventory tab with only one kind listed (the quick picks' names, World menu entries).
    void show_items(std::optional<environment::Kind> kind);
    // Once a frame. Cheap while closed or when nothing it shows has changed.
    void update(const State&);
    // An asset applied to me could not be had (Control::apply_failure). True when the window asked for it and says so.
    bool apply_failed(const std::string& asset,const std::string& error);
    // The Now tab's quick picks, for photo mode: the item of a kind shown now (empty for none), and the next or previous
    // item of that kind applied to me.
    std::string pick_name(environment::Kind);
    void step_pick(environment::Kind,int direction);
    // Enter and Escape in its text fields. True when the key was the window's.
    bool key(unsigned message,std::uintptr_t key);
    void ProcessEvent(Rml::Event&) override;
private:
    struct View;
    View& state(); // view_, made on first use
    Rml::Element* element(const char* id) const;
    Rml::ElementDocument* document_=nullptr;
    UiWindow* window_=nullptr;
    EnvironmentServices services_;
    std::shared_ptr<View> view_; // what the window last showed, and its own state (selection, filters, folds)
};
}
