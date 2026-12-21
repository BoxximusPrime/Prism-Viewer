#pragma once
// The texture picker's rules. One rule covers every texture that comes from outside the agent's own inventory
// (a face in the scene, the eyedropper, a typed UUID, the recent list): it may be offered only when the agent
// already holds it, as a built-in texture, a library texture, or a texture item in their inventory that they may
// copy. Everything else is left out without showing its id or a picture of it. Pure, so the rule is testable; the
// window shows entries and the viewer applies them (and checks the rule again before sending anything).
#include "inventory.h"
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace prism::picker {
using session::Uuid;

// Textures every viewer has.
inline constexpr char default_texture[]="89556747-24cb-43ed-920b-47caed15465f";     // plywood
inline constexpr char blank_texture[]="5748decc-f629-461c-9a36-a35a221fe21f";       // white
inline constexpr char transparent_texture[]="8dcd4a48-2d37-4909-9f78-f7a9eb4ef903";
inline constexpr char default_sculpt_texture[]="be293869-d0d9-0a69-5989-ad27f1946fd4";
// The name of a built-in texture, or empty.
std::string builtin_name(const Uuid&);

// How the agent holds a texture.
enum class Access : std::uint8_t { none, builtin, library, owned, owned_no_copy };
inline bool usable(Access a) {return a==Access::builtin || a==Access::library || a==Access::owned;}

// One texture item the agent has, by its asset.
struct Held {
    Uuid asset{};
    std::string item,name,folder;
    bool library=false,copy=false,full=false,trash=false;
    std::int64_t created=0;
    bool operator==(const Held&) const = default;
};
// A texture item as the inventory lists it: owned by `agent`, or in the library.
std::optional<Held> held_item(const session::InventoryItem&,std::string folder,bool library,bool trash,const Uuid& agent,bool material=false);
inline constexpr char blank_material[]="968cbad0-4dad-d64e-71b5-72bf13ad051a"; // the reference viewer's BLANK_MATERIAL_ASSET_ID

class Holdings {
public:
    Holdings()=default;
    explicit Holdings(std::vector<Held> items);
    Access access(const Uuid&) const;
    // The item that grants the most: copyable before not, full permission before not, outside the trash first.
    const Held* find(const Uuid&) const;
    std::span<const Held> items() const {return items_;}
private:
    std::vector<Held> items_;
    std::map<Uuid,std::size_t> best_;
};

enum class Source : std::uint8_t { recent, inventory, library, local, scene };
enum class Target : std::uint8_t { diffuse, sculpt, projector, profile, outfit_photo, wearable, wearable_alpha, normal, specular, material, parcel_snapshot, parcel_media, environment }; // profile: a picture in Edit Profile; outfit_photo: an outfit or collection set; wearable: a texture of a worn wearable (wearable_alpha: of an alpha); normal, specular: a face's legacy material maps; material: a face's PBR material (material items instead of textures); parcel_snapshot, parcel_media: About Land's snapshot and media texture; environment: a sky's or water's texture in the Environment window or editor

// One texture the window offers.
struct Entry {
    Source source=Source::inventory;
    Uuid asset{};          // what is applied; for a local file, the id it is known by in the world
    std::string key;       // unique within its source: the item id, the local id, or the asset
    std::string name,detail;
    bool usable=true;      // shown but not usable: a no-copy item
    bool full=false;       // full permission: the UUID may be shown and copied
    bool alpha=false;
    bool operator==(const Entry&) const = default;
};
std::vector<Entry> inventory_entries(const Holdings&,bool library);
// An entry for a texture from outside the inventory, or none when the agent does not hold it.
std::optional<Entry> held_entry(const Holdings&,const Uuid&,Source);

// The scene source: textures on faces near the agent, the selected object's first.
struct SceneFace {Uuid texture{};bool selected=false;};
struct SceneTextures {std::vector<Entry> entries;std::size_t hidden=0;};
SceneTextures scene_entries(const Holdings&,std::span<const SceneFace>);

// Recent picks, newest first. Entries are kept as picked; recent_entries re-applies the rule each time.
void remember(std::vector<Entry>& recent,const Entry&,std::size_t limit=24);
std::vector<Entry> recent_entries(const Holdings&,std::span<const Entry> recent,std::span<const Entry> local);

// Search: every word of the query in the name or detail, any case. A query that is a UUID matches by asset.
bool matches(const Entry&,std::string_view query);
std::optional<Uuid> query_uuid(std::string_view query);

// What the build window shows for a texture in use.
std::string texture_label(const Holdings&,const Uuid&);

// The quick picks a target offers: name and texture (an empty texture is "None").
struct QuickPick {const char* name;const char* texture;};
std::vector<QuickPick> quick_picks(Target);
bool allows_local(Target);

// What the window asks the viewer to do. Open starts a session on the selected object and remembers what the
// target shows now; apply sends a texture (local: one of this computer's files); revert puts back what open
// remembered; close ends the session.
struct Request {
    enum class Action : std::uint8_t { open, apply, revert, close } action=Action::open;
    Target target=Target::diffuse;
    Uuid texture{};
    bool local=false;
};
struct Reply {
    std::string error;            // shown in the window; empty when it worked
    std::optional<Uuid> current;  // open: what the target shows now (none when the faces differ)
    std::string subject;          // open: what is being textured, for the heading
};
}
