#pragma once
// The environment the person picks for themselves, and what they do with settings items (doc/environment-ui.md):
// the edit and local layers main.cpp draws over the shared environment, settings assets fetched for the windows,
// the settings item list, and applying, saving and making items through the session. No RmlUi. Everything here
// runs on the UI thread (the main thread, where main.cpp's frame_environment also runs); fetches and saves run on
// threads of their own and come back in update().
#include "environment.h"
#include "inventory.h"
#include "lighting_preset.h"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace prism::session { class Session; }

namespace prism::environment {
enum class Kind : std::uint8_t { sky, water, day };
std::string_view kind_name(Kind); // "Sky", "Water", "Day"
// A settings item's kind: type 56 ("settings"), inventory type 25, subtype flags & 0xff (0 sky, 1 water, 2 day).
// None for any other item (a link included).
std::optional<Kind> item_kind(const session::InventoryItem&);

// A layer over the shared environment: a day cycle, or a fixed sky and water (a fixed layer always has both).
struct Layer {
    std::shared_ptr<const DayCycle> day;
    std::shared_ptr<const Sky> sky;
    std::shared_ptr<const Water> water;
    std::int32_t day_length=default_day_length,day_offset=default_day_offset;
    std::string name;          // shown as the source in the Environment window
    std::string item;          // the inventory item it came from, if any
    std::uint64_t revision=0;  // set by Control; changes with every new value, main.cpp blends when it does
    float transition=0;        // seconds to blend from what was drawn when this revision first shows
    std::optional<float> position; // a day shown at this point of it (the editor's scrubber), not at the time
    bool fixed() const {return !day;}
};

// What main.cpp drew in the last frame, for the windows.
struct Shown {
    enum class Source : std::uint8_t { none, edit, local, preset, parcel, region, default_day, midday, script } source=Source::none;
    std::string name;                    // the day's or settings' name; empty when unknown
    std::optional<Sky> sky;              // as drawn, after blending
    std::optional<Water> water;          // none when Prism's own water is drawn (presets)
    std::optional<float> day_position;   // none for a fixed sky
    std::int32_t day_length=0,day_offset=0; // of the day drawn, 0 when there is none
    std::uint64_t layer=0;               // the revision of the layer drawn, 0 for none
    bool scripted=false;                 // a script's sky (RLV), or a blend that began from one: not the person's to keep
};
std::string_view source_name(Shown::Source); // "Region", "Parcel", "Personal", "Preset", "Editing", "Default", "Object", ""

// A settings item as the windows list it. A Library item can always be copied; its other rights are everyone's.
struct Item {
    std::string id,asset,name,folder; // folder: the path below its root, as Inventory::settings_items gives it
    Kind kind=Kind::sky;
    bool library=false,modify=false,copy=false,transfer=false;
    bool operator==(const Item&) const=default;
};
struct ItemList {
    std::uint64_t revision=0; // changes whenever the list does
    bool complete=false;      // the inventory has finished loading
    std::vector<Item> items;  // inventory items first, then library, each sorted by name; trash left out
};

// A change to the shared environment of the agent's parcel or region.
struct SharedChange {
    enum class Target : std::uint8_t { parcel, region } target=Target::parcel;
    std::int32_t parcel=-1;                  // the parcel's local id; -1 the agent's parcel
    bool reset=false;                        // parcel: back to the region's; region: back to the default day
    std::optional<Item> item;                // a day, or a sky or water for one track
    int track=-1;                            // with a sky (1-4) or water (0) item, the track it fills
    std::shared_ptr<const DayCycle> day;     // or a whole day sent as it is (the editor's, saved or not)
    std::string day_name;
    std::optional<std::int32_t> day_length,day_offset; // seconds; none leaves them
    std::optional<Vec3> altitudes;           // region only: tracks 2-4
    bool no_modify=false,no_transfer=false;  // sent as flags, for a day by value too; the item's and day's own are added
};

class Control {
public:
    Control();
    ~Control();
    Control(const Control&)=delete;
    Control& operator=(const Control&)=delete;
    // The session in use; null when there is none (offline, logged out). Clears what belonged to the last one.
    void set_session(session::Session*);
    // Once a frame: takes finished fetches and saves, applies what waited for its asset, follows teleports.
    void update();

    // ---- Layers (main.cpp reads these every frame; edit wins over local)
    const std::optional<Layer>& edit() const {return edit_;}
    const std::optional<Layer>& local() const {return local_;}
    // A layer to draw now: edit, else a script's, else local (unless suppressed), else none. Locked, the edit layer waits.
    const Layer* active() const {
        return edit_ && !locked_ ? &*edit_ : scripted_ ? &*scripted_ : local_ && !local_suppressed_ ? &*local_ : nullptr;
    }
    void set_edit(Layer);
    void clear_edit(float transition=1);
    // notify false: the local listener is not called and nothing is written to the preferences (--environment-local).
    void set_local(Layer,bool notify=true);
    void clear_local(float transition=0);
    // While suppressed the local layer stays set but is not drawn: a temporary preset (photo mode's) shows instead.
    void set_local_suppressed(bool);
    bool local_suppressed() const {return local_suppressed_;}
    // ---- RLV (rlv_view.h): the sky a worn script set. It is over the person's own, which stays as it was underneath, and is
    // never saved. The person choosing an environment ends it, and so does a teleport that goes back to the shared one.
    // Locked (@setenv), neither does, the edit layer is not drawn and an asset still on its way to become the local layer
    // waits; unlocking puts back what was there before. Refusing the person's choices is up to Ui.
    const std::optional<Layer>& scripted() const {return scripted_;}
    void set_scripted(Layer);
    void clear_scripted(float transition=0);
    void lock(bool);
    bool locked() const {return locked_;}
    // What was drawn last shows the layers as they are now: false between a change and the next frame.
    bool shown_current() const {return shown_.source!=Shown::Source::none && shown_.layer==(active() ? active()->revision : 0);}
    // What was drawn last, holding still. No sky while plain midday is drawn, no water while Prism's own is.
    Layer drawn() const;
    // What was drawn last, for what the person makes of it: while a script's sky is in it, what would be drawn without one.
    // main.cpp tells that (set_beneath), for the person's own layer when there is one.
    struct Picture { std::optional<Sky> sky; std::optional<Water> water; };
    Picture own_picture() const;
    void set_beneath(std::function<Picture(const Layer* own)> beneath) {beneath_=std::move(beneath);}
    // Clearing a layer blends to the one below: a layer still set below takes a new revision with this transition;
    // with none, main.cpp blends to the shared environment over release_transition().
    float release_transition() const {return release_transition_;}
    // Applies a settings item to me: fetches it, then it becomes the local layer. A sky alone keeps the water drawn
    // now, water alone the sky (own_picture); a day keeps the shared day's length and offset. False when it can't be asked for.
    bool apply_local(const Item&);
    bool apply_local_asset(const std::string& asset,Kind kind,std::string name);
    // The last of those whose asset could not be loaded or read; serial grows with each.
    struct ApplyFailure { std::string asset,name,error; std::uint64_t serial=0; };
    const ApplyFailure& apply_failure() const {return apply_failure_;}
    // Called whenever the local layer becomes set, or is set while suppressed (Ui clears its time-of-day preset), and
    // when a teleport switched back to the shared environment (Ui clears the preset and the chosen time too).
    void set_local_listener(std::function<void()> listener) {local_listener_=std::move(listener);}
    void set_shared_listener(std::function<void()> listener) {shared_listener_=std::move(listener);}
    bool clouds_paused() const {return clouds_paused_;}
    void set_clouds_paused(bool paused) {clouds_paused_=paused;}
    // World > Environment > "Use shared after teleport" (saved, default on) and "Keep my environment after relog"
    // (saved, default off: the local layer is written to the preferences and applied again at the next login).
    bool shared_after_teleport() const {return shared_after_teleport_;}
    void set_shared_after_teleport(bool);
    bool keep_after_relog() const {return keep_after_relog_;}
    void set_keep_after_relog(bool);
    // main.cpp reports what it drew; the windows read it. Every frame: copying into the kept value reuses its storage.
    void set_shown(const Shown& shown) {shown_=shown;}
    void set_shown(Shown&& shown) {shown_=std::move(shown);}
    const Shown& shown() const {return shown_;}

    // ---- Settings assets, by asset id. The first ask starts a fetch; the entry is pending until update() takes the
    // result. Kept for the session (a few hundred small maps at most); the pointer stays valid until the login ends.
    struct Asset {
        bool pending=true,failed=false;
        std::string error;
        std::optional<Settings> settings;  // decoded and read
        std::shared_ptr<const llsd::Value> value; // the map as decoded
    };
    // Null for an id that is not a UUID, or with no session. retry fetches one that failed again.
    const Asset* asset(const std::string& asset_id,bool retry=false);
    // Asset ids of the built-in assets (environment-settings.md, section 14) that need no inventory item.
    static constexpr std::string_view legacy_midday_asset="6c83e853-e7f8-cad7-8ee6-5f31c453721c";

    // ---- Items: the settings items in the inventory and library, rebuilt when the inventory changes.
    const ItemList& items();
    const Item* item(std::string_view id);

    // ---- The shared environment as the session last had it: the agent's parcel's own (null when it uses the
    // region's) and the region's; revision changes with either.
    struct Shared { std::shared_ptr<const RegionEnvironment> parcel,region; std::string region_source; std::uint64_t revision=0; };
    Shared shared() const;

    // ---- Rights
    bool can_save() const;          // the region takes settings saves (UpdateSettingsAgentInventory)
    bool can_change_region() const; // the agent may change the region's environment (estate manager or owner)
    // The agent's parcel can be changed: answered by Ui (About Land's rule needs the parcel and group powers).
    void set_parcel_rights(std::function<bool()> rights) {parcel_rights_=std::move(rights);}
    bool can_change_parcel() const {return parcel_rights_ && parcel_rights_();}

    // ---- Saving and making items. Each runs in the background; its result comes once through take_result(), one whose
    // login ended first as a failure. Settings that carry no_transfer_flag take transfer from their item: they are not
    // saved until the server has taken it, and not at all when it can't be.
    struct Result {
        enum class Action : std::uint8_t { save, create, shared } action=Action::save;
        std::uint64_t ticket=0;
        bool ok=false;
        std::string error;  // why it failed, for the window's status line
        std::string item;   // save and create: the item
        std::string asset;  // save and create: the asset it now holds, empty when unknown
    };
    // The asset of an item the agent may modify, and its name when `name` is another. 0 when it can't be sent.
    std::uint64_t save(const std::string& item,const llsd::Value& settings,std::string name={});
    // A new item named `name` in `folder` (empty: beside source_item, else the Settings folder, else My Inventory),
    // holding `settings` when given (the server's default of that kind otherwise). source_item is the item it is saved
    // as a new one from: it gives the next owner's rights too. 0 when it can't be made.
    std::uint64_t create(Kind kind,std::string name,std::string folder={},std::optional<llsd::Value> settings={},std::string source_item={});
    // "Save as" from an item that can't be modified: the server copies it, with the creator's permissions, beside it
    // (into the Settings folder from the Library, the Marketplace listings or the trash). The result is create's.
    std::uint64_t copy(const std::string& item,std::string name);
    // A change to the parcel's or region's environment. 0 when it can't be sent.
    std::uint64_t change_shared(SharedChange change);
    std::optional<Result> take_result(std::uint64_t ticket);

private:
    struct Pending;
    // Fetches an asset to become the local layer (the latest asked wins); timing: a day's length and offset to use; sky
    // and water: what goes with water or a sky alone, in place of what is drawn.
    bool apply_asset(const std::string& asset,std::string name,std::string item,float transition,std::optional<std::pair<std::int32_t,std::int32_t>> timing={},
        std::shared_ptr<const Sky> sky={},std::shared_ptr<const Water> water={});
    void apply_waiting();
    // The login ended or the session changed: drops what belonged to it (the local layer too, after saving it).
    void forget_login();
    void notify_local();
    void persist_local();
    void restore_local();
    std::uint64_t next_revision();
    session::Session* session_=nullptr;
    std::optional<Layer> edit_,local_,scripted_,scripted_before_; // before: what unlocking puts back
    bool locked_=false;
    std::uint64_t revision_=0;
    float release_transition_=0;
    bool local_suppressed_=false,clouds_paused_=false,shared_after_teleport_=true,keep_after_relog_=false;
    Shown shown_;
    ApplyFailure apply_failure_;
    std::function<void()> local_listener_,shared_listener_;
    std::function<bool()> parcel_rights_;
    std::function<Picture(const Layer*)> beneath_;
    // Implementation state (fetch threads, results, the item list cache) lives in the .cpp.
    std::unique_ptr<Pending> pending_;
};
}
