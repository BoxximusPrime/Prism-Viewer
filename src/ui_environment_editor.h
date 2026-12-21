#pragma once
// The environment editor (ui/environment-editor.rml, doc/environment-ui.md): one sky, water or day cycle at a time,
// shown live in the world through environment::Control's edit layer, saved to its item or a new one, or applied to
// me, the parcel or the region.
#include "ui_environment.h"
#include <RmlUi/Core/EventListener.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace Rml { class Element; class ElementDocument; }
namespace prism::environment::fields { struct Field; }

namespace prism {
class UiWindow;

class EnvironmentEditor final : public Rml::EventListener {
public:
    // False when the document lacks the window (id "environment-editor") or one of its controls.
    bool bind(Rml::ElementDocument*);
    void set_services(EnvironmentServices services) {services_=std::move(services);}
    // An item (its asset is fetched; read-only for saving when the agent can't modify it).
    void open_item(const environment::Item&);
    // A new sky, water or day, starting from what is drawn now; Save makes an item.
    void open_new(environment::Kind);
    // The parcel's or region's day as it is now; Apply commits there.
    void open_shared(environment::SharedChange::Target);
    // Settings already in hand (a file, for offline checks): kind from the map's "type".
    bool open_value(const llsd::Value& settings,std::string name);
    bool is_open() const;
    // Closes, asking first when there are unsaved changes. The edit layer goes with it.
    void request_close();
    // Once a frame: the asset arriving, playback, save results. Cheap while closed.
    void update();
    // Enter and Escape in its text fields. True when the key was the editor's.
    bool key(unsigned message,std::uintptr_t key);
    void ProcessEvent(Rml::Event&) override;
private:
    struct State;
    enum class Pick : std::uint8_t; // what the list under Load (and the day's load and clone buttons) offers
    State& state();
    Rml::Element* element(const char* id) const;
    // Opening something else: asks first when there are unsaved changes, then runs `open`.
    void replace(const std::string& what,std::function<void()> open);
    // A new document of a kind, nothing in it yet; fill() puts the settings in.
    void begin(environment::Kind,std::string name);
    void fill(const environment::Settings&);
    void prepare_day();
    void close();
    void poll();
    void result(const environment::Control::Result&);
    // What the window shows; each part touches the document only where something changed.
    void show();
    void show_rows();
    void show_day();
    void show_footer();
    void show_popup();
    void status(std::string text,int tone=0);
    // The edit layer from what is being edited.
    void preview();
    // After an edit: unsaved, previewed, shown.
    void changed();
    void resample();
    // Closes the colour and texture pickers the editor opened; what they show stays.
    void drop_color();
    // Field edits, into the fixed sky or water or the selected key.
    bool edit(bool water,const std::function<void(environment::Sky&)>& sky,const std::function<void(environment::Water&)>& water_edit);
    void set_values(const environment::fields::Field&,const std::array<float,3>& values);
    void set_axis(const environment::fields::Field&,int axis,float value);
    void commit_value(Rml::Element* field);
    void pick_color(const environment::fields::Field&);
    void pick_texture(const environment::fields::Field&);
    // The day: tracks, keys, the scrubber and playback.
    void select_track(int track);
    void select_key(int index);
    void scrub(float position,bool step=false); // step: an arrow key, which always moves
    void move_key(int index,float position,bool final);
    void copy_key(int index,float position);
    void add_key(std::optional<float> at={});
    void erase_key();
    void step_key(int direction);
    void play(bool on);
    void clear_track();
    // transfer false: what goes in can't be given away, so this day can't be either once it is in.
    void copy_track(const environment::DayCycle& from,int track,bool transfer=true);
    void insert_key(const environment::Settings&,bool transfer);
    // The list under a button.
    void open_popup(Pick,Rml::Element* anchor);
    void close_popup();
    void choose(int index);
    void fetched(Pick mode,const environment::Settings&,bool transfer);
    // Name, saving, applying.
    void commit_name();
    void show_save_as(bool on);
    void save();
    void save_as();
    void use();
    void apply(environment::SharedChange::Target);
    void import();
    llsd::Value settings_value(const std::string& name) const;
    Rml::ElementDocument* document_=nullptr;
    UiWindow* window_=nullptr;
    EnvironmentServices services_;
    std::shared_ptr<State> state_;
};
}
