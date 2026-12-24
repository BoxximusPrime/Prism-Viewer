#pragma once

#include "session_capabilities.h"
#include "session_messages.h"
#include "ao_inventory.h"

#include <functional>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_set>
#include <variant>

namespace prism::rlv { struct SharedSource; }
namespace prism::session {

enum class InventoryLoad { unknown, loading, complete, stale, failed };
enum class InventorySort { name_ascending, name_descending, date_ascending, date_descending };
enum class InventoryTab { all, recent, worn, favorites };
struct InventoryFolder {
    std::string id, parent, owner, name;
    std::int64_t version = -1, preferred_type = -1;
    InventoryLoad state = InventoryLoad::unknown;
    std::string sort_key;
    std::string thumbnail;
    bool favorite=false;
    std::int64_t created_at = 0;
    // Worn items and links to worn items in this folder and every folder below it. Filled in views only.
    unsigned worn = 0;
};
struct InventoryItem {
    std::string id, parent, name, description, type, inventory_type, asset, linked, thumbnail;
    std::string creator, owner, last_owner, group, runtime;
    std::uint32_t base_mask=0, owner_mask=0, group_mask=0, everyone_mask=0, next_owner_mask=0, flags=0;
    std::string sale_type;
    std::int64_t sale_price=0, created_at=0;
    bool favorite=false;
    std::string sort_key;
};
struct InventoryBootstrap {
    std::string root, library_root, library_owner;
    std::vector<InventoryFolder> folders;
};
bool protected_inventory_folder(std::int64_t type);
inline constexpr std::int64_t received_items_type=50; // the Received Items folder's type (52 is the basic root)
struct InventoryPrefix { std::string_view text; bool contents=false; };
// Inventory search text: terms joined by + (all of them) or | (either side; | binds loosest), and a - at the start of a word excluding the word or phrase after it ("red -hat").
// A query without operators is one literal phrase. Text and names are case-folded by the caller.
struct InventorySearch {
    struct Term { std::string text; bool exclude=false; };
    std::vector<std::vector<Term>> any_of;
    bool empty() const { return any_of.empty(); }
    bool matches(std::string_view name) const;
};
InventorySearch parse_inventory_search(std::string_view query);
// The Inventory window's Filter: which kinds of item show (a link counts as what it points at), who made them and how old
// they are. Folders are not filtered themselves: they show when something in them or below them does, or always with
// always_folders (when not searching).
struct InventoryFilter {
    enum Kind : unsigned { animation, calling_card, clothing, body_part, gesture, landmark, material, notecard, object, script, sound, texture, snapshot, settings, kind_count };
    static constexpr std::uint32_t every_kind=(1u<<kind_count)-1;
    std::uint32_t kinds=every_kind;
    bool always_folders=false, mine=true, others=true;
    int age=0; // 1 newer than `seconds`, -1 older than it, 0 any age
    std::int64_t seconds=0;
    bool restricts() const {return kinds!=every_kind || !mine || !others || (age && seconds>0);}
    bool operator==(const InventoryFilter&) const=default;
};
struct InventoryView {
    std::uint64_t revision=0;
    std::string selected, selected_name, status;
    std::size_t folder_total=0, item_total=0, loaded_items=0;
    std::optional<std::size_t> selected_folder_index;
    struct Match { std::string id,parent; std::size_t index=0; bool folder=false; };
    std::optional<Match> match;
    struct FolderRow { InventoryFolder folder; unsigned depth=0; bool expanded=false, selected=false, has_children=false; };
    std::vector<FolderRow> folders;
    std::vector<std::pair<std::string,FolderRow>> pinned_folders;
    std::vector<std::variant<InventoryFolder,InventoryItem>> contents;
};
struct AnimationOverrideView {
    struct Animation { std::string name, link, item, asset; int order=-1; bool operator==(const Animation&) const=default; };
    // One turn in a state's list: a single animation, or a group (its own `folder`) whose members play together.
    struct Step { std::string name, folder; int order=-1; std::vector<Animation> members; bool operator==(const Step&) const=default; };
    // A second list of a state that plays beside its steps, on its own timer.
    struct Track { std::string name, folder; bool cycle=false, randomize=false; float seconds=30; std::vector<Animation> animations; bool operator==(const Track&) const=default; };
    struct State { std::string name, folder; bool cycle=false, randomize=false, randomize_on_start=true; float seconds=30; std::vector<Step> steps; std::vector<Track> tracks; bool operator==(const State&) const=default; };
    struct Set { std::string name, folder; bool override_sits=false; std::vector<State> states; bool operator==(const Set&) const=default; };
    std::uint64_t revision=0; bool ready=false; std::string folder; std::vector<Set> sets;
};
struct OutfitWearSnapshot { std::vector<InventoryItem> desired, current; };
std::vector<InventoryItem> merge_outfit_items(const std::vector<InventoryItem>& current,const std::vector<InventoryItem>& selected,bool remove);
struct CollectionsView { std::uint64_t revision=0; bool selected_ready=false; std::string root; std::vector<InventoryFolder> categories,sets; std::vector<InventoryItem> items; };
struct OutfitsView {
    std::uint64_t revision=0;bool selected_ready=false;
    std::vector<InventoryFolder> outfits;
    std::vector<InventoryItem> items;
    std::string active_outfit;
};
// Something new in Received Items (Marketplace deliveries land there): the folder or item, its name, and who it came
// from (the previous owner, else the creator; for a folder, of the first item in it).
// A folder and everything below it, for giving (Inventory::give_tree). `complete` is false while some of it is still loading.
struct InventoryGiveTree { std::vector<std::string> folders; std::vector<InventoryItem> items; bool complete=true; };
struct InventoryDelivery { std::string id, name, from; bool folder=false; };
struct FavoritesView {
    std::uint64_t revision=0;
    std::string folder;
    InventoryLoad state=InventoryLoad::unknown;
    struct Entry { std::string id,name,asset; };
    std::vector<Entry> entries;
};

// Inventory records are separate from asset bytes and stay owned by the session.
class Inventory {
public:
    Inventory(InventoryBootstrap bootstrap, std::string agent, std::filesystem::path cache);
    void run(std::optional<HttpsUrl> personal, std::optional<HttpsUrl> library,
             std::stop_token stop, const HttpTransport& transport,
             std::optional<HttpsUrl> personal_v3 = {}, std::optional<HttpsUrl> library_v3 = {},
             const std::function<HttpResult(const HttpsUrl&,std::stop_token,std::chrono::milliseconds)>& get = https_get_inventory,
             std::optional<HttpsUrl> upload = {},std::optional<MeshEndpoint> assets = {},
             const HttpTransport& patch = https_patch,
             const std::function<HttpResult(const HttpsUrl&, std::stop_token, std::chrono::milliseconds)>& remove = https_delete);
    // A line for inventory-errors.log, beside the inventory cache. Any thread.
    void log_error(const std::string& text) const;
    void select(std::string id, InventoryTab tab=InventoryTab::all);
    void enter(std::string id, InventoryTab tab=InventoryTab::all);
    void toggle(std::string id, InventoryTab tab=InventoryTab::all);
    // Closes an open folder and every folder below it; false when it was already closed.
    bool roll_up(std::string id, InventoryTab tab=InventoryTab::all);
    // Closes every folder below the inventory and Library roots.
    void roll_up_all(InventoryTab tab=InventoryTab::all);
    void toggle_pin(std::string id);
    void search(std::string text);
    void set_filter(InventoryFilter filter);
    // How far back the Recent tab goes: this many seconds, or 0 for since the last logout.
    void set_recent_range(std::int64_t seconds);
    // On (Second Life's default, "folders always by name"), folders and items sort by name; off, by their newest activity,
    // newest first. Either way the system folders lead by name, and their own contents are newest first (sort_in_locked).
    void set_folders_by_name(bool on);
    // Item names holding any of these keywords (inventory_keywords.h) come first in their folder, whatever the sort; not in
    // the system Objects and Clothing folders. Empty turns it off.
    void set_priority_keywords(std::vector<std::string> keywords);
    // A folder's preferred type (the kind of a system folder, -1 for an ordinary one or an unknown id).
    std::int64_t folder_type(std::string_view id) const;
    void retry();
    std::optional<InventoryItem> resolve_item(std::string_view id) const;
    // Position of an item or folder in its folder's contents list (folders first), in the current sort order.
    std::optional<std::size_t> content_index(std::string_view item) const;
    std::optional<InventoryItem> attachment(std::string_view id) const;
    std::optional<InventoryItem> clothing(std::string_view id) const;
    std::optional<std::set<std::string>> worn_clothing() const;
    // As worn_clothing, but while the Current Outfit folder is fetched again (after every outfit change), what it held when
    // last seen loaded: for showing what is worn without it blinking off. Not for deciding what to wear or take off.
    std::optional<std::set<std::string>> shown_worn_clothing() const;
    std::optional<std::pair<std::int64_t,std::vector<std::string>>> bodypart_replacements(std::string_view id) const;
    // The items worn of one wearable type (0 shape ... 15 physics), links resolved, outermost layer first;
    // nothing while the Current Outfit folder has not loaded.
    std::optional<std::vector<InventoryItem>> worn_wearables(unsigned wearable) const;
    // The Current Outfit folder's version, which the baking service names in the appearance it made from it; nothing while it has not loaded.
    std::optional<std::int64_t> current_outfit_version() const;
    // What the Current Outfit folder's links point at; nothing while it has not loaded.
    std::optional<std::set<std::string>> outfit_link_targets() const;
    std::optional<std::vector<InventoryItem>> outfit(std::string_view folder) const;
    // Objects and clothing in a folder and every loaded folder below it, links resolved. Body parts are left out.
    std::vector<InventoryItem> folder_wearables(std::string_view folder) const;
    // `any_folder`: any folder of the agent's (Open's "Copy and add to outfit"), not only outfits and collection sets.
    std::optional<OutfitWearSnapshot> outfit_wear_snapshot(std::string_view folder,bool any_folder=false) const;
    void set_equipped(const std::set<std::string>& ids);
    // Edits made in the Inventory and Outfits windows (moves, copies, links, new entries, renames, properties, favorites,
    // deletions, outfit and collection edits) change the inventory shown at once, then go to the server one at a time, in
    // the order made. While a folder has an edit waiting, what the server sends for it is held back, so an older answer
    // cannot undo the edit on screen; once the server has taken the edit the folder is fetched again. An edit the server
    // refuses is undone and the folders it touched are fetched again; why comes out of take_notice() (Inventory window)
    // or poll_outfit_result() (Outfits window). Edits made after it that could not stand without it are undone too.
    //
    // New folders and outfits show at once under an id made here, which becomes the server's id when it answers
    // (resolve()); edits on them wait for that. New items, copies and links show as placeholders that cannot be edited
    // until the server's own entries replace them. Wearing does not go through here (InventoryManager).
    // The new folder's id (made here), or empty when refused.
    std::string create_folder(std::string_view parent);
    // A folder named `name` in `parent`, made on the server before it shows (Open's "Copy to inventory"): a ticket (0 when
    // refused) that created_folder() answers once the server has.
    std::uint64_t create_named_folder(std::string_view parent,std::string name);
    // Nothing while pending; then the new folder's id, or an empty string when it failed. Answered once.
    std::optional<std::string> created_folder(std::uint64_t ticket);
    bool can_move(const std::set<std::string>& ids,std::string_view destination) const;
    bool move(const std::set<std::string>& ids,std::string_view destination);
    // A new folder beside these, holding them: they must share a folder. Its id (made here), or empty when refused.
    bool can_group(const std::set<std::string>& ids) const;
    std::string group(const std::set<std::string>& ids);
    // What a folder holds moved out beside it, and the folder, now empty, to Trash. Refused until all it holds is known.
    bool can_ungroup(std::string_view folder) const;
    bool ungroup(std::string_view folder);
    // What a folder holds directly; nothing until that is known.
    std::optional<std::set<std::string>> children(std::string_view folder) const;
    // Below the agent's system folder of this type (14 Trash, received_items_type).
    bool under(std::string_view id,std::int64_t type) const;
    // The system folder for an entry's kind, else My Inventory: where one goes back to from Trash.
    std::string default_folder(std::string_view id) const;
    // The circuit sends the oldest edit when it is a move, and says whether the region took every packet.
    std::optional<InventoryMove> take_move();
    void move_sent(bool delivered);
    // Basic edits. Each returns false when the targets cannot take the operation; checks never touch the network.
    // sky, water and day are environment settings items (type 56, inventory type 25, the kind in the flags' low byte).
    enum class NewItem { script, notecard, gesture, material, sky, water, day };
    bool can_create(std::string_view parent) const;
    bool create_item(std::string_view parent, NewItem kind);
    // The same with a name of its own (empty: the kind's usual one); created_item() answers once the server has. 0 when refused.
    // An empty parent is the kind's system folder (Settings for sky, water and day), else My Inventory. next_owner_mask:
    // the next owner's rights, 0 for the kind's usual ones.
    std::uint64_t create_named_item(std::string_view parent, NewItem kind, std::string name, std::uint32_t next_owner_mask=0);
    // A copy of one item, the Library's too, made by the server under a new name (empty: its own): it keeps the creator and
    // the permissions. An empty destination is the item's system folder. Answered by created_item(); 0 when refused.
    std::uint64_t copy_named_item(std::string_view id, std::string_view destination, std::string name);
    // Nothing while pending; then the new item's id, or an empty string when it failed. Answered once, and not before the
    // item is in the inventory here (unless its folder can't be fetched), so it can be changed at once.
    std::optional<std::string> created_item(std::uint64_t ticket);
    std::size_t copyable(const std::set<std::string>& ids, std::string_view destination) const;
    std::size_t copy(const std::set<std::string>& ids, std::string_view destination);
    // The circuit sends the oldest edit when it is a copy or a new item.
    std::optional<InventoryRequest> take_request();
    // Why an Inventory window edit was undone, or what a copy came to when not all of it arrived. Each once.
    std::optional<std::string> take_notice();
    // The server's id for a folder made here, once it has answered; any other id as it is.
    std::string resolve(std::string_view id) const;
    // Shown here and not yet on the server (a new folder, outfit, item, copy or link).
    bool placeholder(std::string_view id) const;
    bool can_rename(std::string_view id) const;
    std::optional<std::string> name(std::string_view id) const;
    bool rename(std::string_view id, std::string name);
    bool can_link(const std::set<std::string>& ids, std::string_view destination) const;
    bool link(const std::set<std::string>& ids, std::string_view destination);
    bool in_trash(std::string_view id) const;
    // The folder an item or folder is in, as stored (links are not followed).
    std::optional<std::string> parent_of(std::string_view id) const;
    // An item as stored (links not followed), or a folder (its date filled as in views when the server sent none).
    std::optional<InventoryItem> item_record(std::string_view id) const;
    std::optional<InventoryFolder> folder_record(std::string_view id) const;
    // How many folders and items a folder holds directly.
    std::pair<std::size_t,std::size_t> folder_counts(std::string_view id) const;
    // What the Properties window edits on an item; sale_type is "not", "orig", "copy" or "cntn".
    struct ItemProperties { std::string name, description, sale_type="not"; std::uint32_t group_mask=0, everyone_mask=0, next_owner_mask=0; std::int64_t sale_price=0; };
    // Saves them in one request. False when the item cannot be edited.
    bool set_properties(std::string_view id, ItemProperties properties);
    // Takes these bits from the agent's own rights to an item for good (its base and owner masks), and from the other masks
    // where they must follow. Everything else is kept. Nothing when it cannot be edited, 0 when there is nothing to take,
    // else a ticket for rights_taken().
    std::optional<std::uint64_t> restrict_item(std::string_view id, std::uint32_t clear_mask);
    // Nothing while the server has not answered; then whether it took them.
    std::optional<bool> rights_taken(std::uint64_t ticket) const;
    // What everyone may do with an item, within what its owner may. The other masks and fields are kept. False when it
    // cannot be edited.
    bool set_everyone_mask(std::string_view id, std::uint32_t mask);
    std::optional<std::string> trash_folder() const;
    bool purge(const std::set<std::string>& ids);
    bool empty_trash();
    std::optional<std::string> current_outfit() const;
    std::optional<Uuid> folder_for_asset(std::int32_t type) const;
    FavoritesView favorites() const;
    std::optional<bool> favorite_state(const std::set<std::string>& ids) const;
    bool toggle_favorites(const std::set<std::string>& ids);
    OutfitsView outfits(std::string_view selected, bool wearing) const;
    CollectionsView collections(std::string_view category, std::string_view set) const;
    AnimationOverrideView animation_overrides() const;
    // The set folders in Firestorm's #Firestorm/#AO, by name; nullopt until the inventory skeleton has loaded.
    std::optional<std::vector<InventoryFolder>> firestorm_ao_sets() const;
    // An Outfits window edit: shown at once (except outfit_set_base and collection_initialize, which change nothing
    // shown), with the new outfit, category or set in `created`. Refused (ticket 0) with the reason in `refusal`.
    struct Queued { std::uint64_t ticket=0; std::string created, refusal; explicit operator bool() const {return ticket!=0;} };
    Queued edit_outfit(ao::Edit);
    // What the server made of each Outfits window edit, oldest first; `selected` is the new folder's id.
    struct OutfitResult { std::uint64_t ticket=0; ao::Edit::Kind kind=ao::Edit::initialize; bool success=false; std::string message, selected; };
    std::optional<OutfitResult> poll_outfit_result();
    // An outfit_set_base or collection_initialize has not been answered.
    bool outfit_busy() const;
    // An AO window edit: shown at once, with a new set in `created`; undone, with the reason in poll_ao_result(), when the
    // server refuses it. Setting up the folder, imports and exports change nothing shown until they are done: one runs at
    // a time (ao_busy()) and is answered through poll_ao_result().
    Queued edit_ao(ao::Edit);
    std::optional<ao::EditResult> poll_ao_result();
    bool ao_busy() const;
    const std::string& account_id() const {return agent_;}
    const std::string& root_id() const {return root_;}
    // ---- For RLV (rlv_wardrobe.h, doc/rlv.md); copies, each made under one lock.
    // The #RLV folder and what is linked from it, for scripts. False while a folder of it is still to load; those are then
    // asked for before others. A person without one has it empty and true.
    bool shared_folder(rlv::SharedSource&);
    // What the outfit folder links to, and the items `also` names (the attachments): the record and its folder's name.
    // Items not in the inventory are left out. `outfit` is false while the outfit folder is loading.
    struct WornRecord { InventoryItem item; std::string folder; bool linked=false; };
    struct WornRecords { std::vector<WornRecord> items; std::set<std::string> links; bool outfit=false; };
    WornRecords worn_records(const std::set<std::string>& also) const;
    // Folders an object holds: not renamed, moved or deleted, and where true, neither is what is in them, nor does anything
    // come in but from another such folder. `fence`: nothing crosses the edge of #RLV either.
    void set_held(std::map<std::string,bool,std::less<>> folders,bool fence);
    bool item_held(std::string_view id) const; // it is in a folder held with what is in it
    bool folder_loaded(std::string_view id) const; // what is in it is known; cheaper than folder_record
    // The folder of that name directly in `parent`, but none of `except`; empty for none.
    std::string child_folder(std::string_view parent,std::string_view name,const std::set<std::string>& except={}) const;
    bool edit_pending(std::string_view id) const; // the server has not answered yet for an edit made to it here
    void refresh(std::string_view id);
    void refresh_item_parent(const Uuid& item);
    // An item the simulator has just been asked to take out (a no-copy item dropped into an object): gone from here at once.
    void item_left(std::string_view id);
    // Whether a new item of this asset type may go in the folder from outside the inventory (an object's contents).
    bool can_receive(std::string_view folder,std::int64_t asset_type) const;
    // Fetches the folder an item is in again (after its asset changed); an item create_named_item or copy_named_item made
    // counts as in the folder it arrived in before the fetch that shows it is written.
    void refresh_item_folder(std::string_view id);
    void observe_update(const InventoryUpdate& update);
    // An upload made this item in this folder. The simulator sends no inventory update for one: its reply is all that says so.
    void item_arrived(const Uuid& item,const Uuid& folder);
    // Arrivals in Received Items since the last call, once their names are known.
    std::vector<InventoryDelivery> take_deliveries();
    // The folder's subfolders and items, links left out; folders not yet loaded are asked for.
    std::optional<InventoryGiveTree> give_tree(std::string_view folder,std::size_t limit=64);
    InventoryView view(std::size_t folder_offset, std::size_t item_offset, std::size_t count,
                       InventoryTab tab=InventoryTab::all, InventoryPrefix prefix={}) const;
    std::uint64_t revision() const;
    // Every texture item loaded so far (links left out), with the path of the folder it is in below its root; with
    // `materials`, every material item instead.
    struct TextureItem { InventoryItem item; std::string folder; bool library=false, trash=false; };
    struct TextureItems { std::vector<TextureItem> items; bool complete=false; };
    TextureItems texture_items(bool materials=false) const;
    TextureItems settings_items() const; // environment settings items (sky, water, day cycle), the same way
private:
    TextureItems typed_items(const std::function<bool(const InventoryItem&)>& wanted) const;
public:
private:
    struct FilteredTree { std::string selected; std::set<std::string> collapsed; };
    const FilteredTree& filtered_tree_locked(InventoryTab tab) const;
    FilteredTree& filtered_tree_locked(InventoryTab tab);
    void pinned_folders_locked(InventoryView& view, InventoryTab tab) const;
    InventoryView filtered_view_locked(std::size_t fo, std::size_t io, std::size_t count, InventoryTab tab, InventoryPrefix prefix) const;
    struct FavoriteChange { std::string id; bool folder=false, favorite=false; };
    std::vector<FavoriteChange> favorite_targets_locked(const std::set<std::string>& ids) const;
    void index_favorite_locked(const std::string& id, bool favorite);
    void refresh_locked(std::string_view id);
    void sort_folders_locked(std::vector<std::string>& ids) const;
    void sort_items_locked(std::vector<const InventoryItem*>& items,std::string_view parent) const;
    std::vector<std::string> priority_keywords_;
    InventorySort sort_in_locked(std::string_view folder) const;
    void fill_worn_locked(InventoryView& view) const;
    // Folder rows the server gave no date take the oldest date found inside them.
    void fill_folder_dates_locked(InventoryView& view) const;
    // The newest and oldest dates of everything in a folder and below it (0 when none has one). Cached until invalidated.
    struct FolderDates { std::int64_t newest=0, oldest=0; };
    FolderDates folder_dates_locked(const std::string& id, unsigned depth=0) const;
    void invalidate_folder_date_locked(std::string_view id);
    // A folder's activity: its own creation date or its newest contents', whichever is later, as the reference viewer.
    std::int64_t folder_date_locked(const std::string& id) const;
    void rebuild_locked();
    void queue_locked(const std::string& id, bool priority);
    void load_cache();
    // False when it could not be written now (edits pending, or one made while writing); try again later.
    bool save_cache() const;
    mutable std::mutex mutex_;
    std::condition_variable_any changed_;
    std::string agent_, root_, library_root_, selected_, query_;
    std::filesystem::path cache_;
    std::map<std::string,InventoryFolder,std::less<>> folders_;
    std::map<std::string,InventoryItem,std::less<>> items_;
    std::map<std::string,std::vector<std::string>,std::less<>> child_folders_, child_items_;
    std::set<std::string,std::less<>> expanded_, queued_;
    std::set<std::string,std::less<>> invalidated_;
    std::deque<std::string> queue_;
    // New or changed items to fetch by themselves, ahead of their folders: a folder of thousands takes seconds.
    std::deque<std::string> arrived_;
    void show_arrived_locked(InventoryItem item);
    std::vector<InventoryView::FolderRow> tree_;
    std::optional<std::size_t> selected_folder_index_;
    std::unordered_set<std::string> search_paths_, search_collapsed_, expanded_pins_;
    std::unordered_set<std::string> search_items_; // items whose names match the search
    InventorySearch search_;
    InventoryFilter filter_;
    bool filter_passes_locked(const InventoryItem& item,std::int64_t now) const;
    // Searching or filtering: the tree keeps only the folders on the way to what matched (search_paths_).
    bool pruned_locked() const {return !query_.empty() || (filter_.restricts() && !filter_.always_folders);}
    std::set<std::string> equipped_;
    mutable std::optional<std::set<std::string>> shown_worn_;
    std::optional<std::set<std::string>> worn_clothing_locked() const;
    std::set<std::string> recent_items_, recent_folders_; // what arrived this session, whatever date it carries
    std::int64_t recent_seconds_=0, last_logout_=0;
    mutable std::vector<std::string> recent_ids_; // the Recent tab's items, found again when the inventory or the range changes
    mutable std::uint64_t recent_revision_=UINT64_MAX;
    const std::vector<std::string>& recent_ids_locked(std::int64_t now) const;
    std::filesystem::path logout_path() const;
    struct PendingDelivery { bool folder=false, fetched=false; std::chrono::steady_clock::time_point since{}; };
    std::map<std::string,PendingDelivery,std::less<>> deliveries_;
    std::set<std::string,std::less<>> delivered_; // shown already, whichever way it was noticed, or put there by this viewer
    std::set<std::string,std::less<>> away_; // folders in Received Items at login that the cache did not hold: may have come since the last logout
    bool inbox_loaded_=false; // what is directly in Received Items is known (cached or fetched): anything new in it after is a delivery
    bool folders_listed_=false; // the login named the agent's folders: one it did not name is new since
    std::string inbox_locked() const; // the Received Items folder; empty when there is none
    void note_delivery_locked(const std::string& id,bool folder,const char* how);
    std::set<std::string> favorite_ids_;
    const std::int64_t session_started_;
    InventorySort sort_ = InventorySort::name_ascending;
    bool folders_by_name_ = true;
    mutable std::map<std::string,FolderDates,std::less<>> folder_dates_;
    std::array<FilteredTree,3> filtered_trees_;
    mutable std::vector<std::string> sorted_items_;
    mutable std::vector<std::string> sorted_content_folders_;
    mutable std::uint64_t sorted_revision_ = UINT64_MAX;
    mutable std::map<std::string,unsigned,std::less<>> worn_counts_;
    mutable std::uint64_t worn_revision_ = UINT64_MAX;
    // What outfits() works out once a revision: the outfits in order, the active one and the Current Outfit's id.
    mutable std::vector<InventoryFolder> outfits_cached_;
    mutable std::string outfits_active_,outfits_cof_;
    mutable std::uint64_t outfits_revision_ = UINT64_MAX;
    // What a move would do: each entry with the folder it leaves. Empty when it cannot go ahead.
    struct MoveEntry { std::string id, from; bool folder=false; };
    std::vector<MoveEntry> plan_move_locked(const std::set<std::string>& ids,std::string_view destination) const;
    struct FolderCreate {std::string parent,name="New Folder";std::uint64_t ticket=0;};
    std::deque<FolderCreate> create_folders_;
    std::map<std::uint64_t,std::string> created_folders_;
    std::uint64_t next_folder_ticket_=1;
    std::uint32_t next_callback_=1;
    // Names an answer to a copy or a new item. A range of its own: the session's landmarks count from 1 and its wearables
    // from 0x40000000, and every answer comes here.
    std::uint32_t make_callback_locked() {return 0x20000000u|(next_callback_++&0x0fffffffu);}
    bool owned_folder_locked(std::string_view id) const;
    bool in_trash_locked(std::string_view id) const {return under_locked(id,14);}
    bool under_locked(std::string_view id,std::int64_t type) const;
    bool can_group_locked(const std::set<std::string>& ids) const;
    std::optional<std::set<std::string>> children_locked(std::string_view folder) const;
    // The moves an ungroup makes, at most 256 entries each; empty when it cannot be done.
    std::vector<std::set<std::string>> ungroup_plan_locked(std::string_view folder) const;
    std::uint64_t queue_move_locked(const std::set<std::string>& ids,std::string_view destination,bool follows=false);
    std::string create_folder_locked(std::string_view parent);
    bool can_create_locked(std::string_view parent) const;
    std::string system_folder_locked(std::int64_t type) const; // My Inventory when there is none
    bool editable_locked(std::string_view id) const;
    std::vector<std::string> copy_plan_locked(const std::set<std::string>& ids, std::string_view destination) const;
    std::optional<ao::Edit> link_plan_locked(const std::set<std::string>& ids, std::string_view destination) const;

    // One step of an edit as shown here, with what it replaced: undone only where the entry still shows this step, so an
    // edit made after it on the same entry is kept.
    struct Change {
        enum Kind : std::uint8_t { parent, name, description, thumbnail, favorite, terms, remove_item, remove_folder, add_item, add_folder } kind=parent;
        std::string id; bool folder=false;
        std::string before, after;       // parent, name, description, thumbnail
        bool was=false, now=false;       // favorite
        InventoryItem item, terms_after; // remove_item/add_item: the record; terms: masks and sale before (item) and after
        InventoryFolder record;          // remove_folder/add_folder
    };
    struct Op {
        // masks: one item's permissions (its first change, terms, holds them before and after).
        enum class Kind : std::uint8_t { move, edit, favorites, copy, create_item, create_folder, masks } kind=Kind::edit;
        // queued: not sent. sent: with the server. verifying: the server took it; its folders are being fetched again.
        enum class Phase : std::uint8_t { queued, sent, verifying } phase=Phase::queued;
        std::uint64_t ticket=0;
        bool outfit=false;       // answered through poll_outfit_result()
        bool ao=false;           // a failure is told through poll_ao_result()
        bool follows=false;      // the second half of the edit before it: dropped with it
        bool destructive=false;  // purge or empty trash: dropped when an edit it rests on (`watch`) failed
        std::vector<Change> changes;
        std::set<std::string> folders;  // held while it is pending
        std::set<std::string> uses;     // what it acts on; a new folder among them must exist on the server first
        std::set<std::string> watch;
        std::set<std::string> verify;   // still to be fetched and checked
        std::map<std::string,unsigned> misses;
        std::uint64_t verify_after=0;   // fetches started before this cannot confirm it
        std::chrono::steady_clock::time_point deadline{};
        std::string created;            // the new folder it shows, under the id made here
        std::string failure;            // what it was, for the message when it fails
        ao::Edit edit;                  // edit: the request
        std::vector<FavoriteChange> favorites;
        std::string destination, name;  // move, copy (the new name, empty for the originals'), create_item, create_folder
        std::vector<std::string> items; // copy: the originals
        std::string owner;              // copy: whose they are, when not the agent's (the Library's)
        std::int8_t type=0, inventory_type=0;
        std::uint8_t subtype=0;         // create_item: CreateInventoryItem's WearableType byte (a settings item's kind)
        std::uint32_t next_owner=0x82000u; // create_item: the next owner's rights
        std::uint32_t clear=0;          // masks: the bits taken from the base and owner masks
        std::uint32_t callback=0;       // copy, create_item: how the region names its answers
        std::size_t expected=0;
        std::set<std::string> arrived;
    };
    std::deque<Op> ops_;
    std::uint64_t next_ticket_=1, op_epoch_=0, fetch_started_=0;
    // create_named_item and copy_named_item: tickets whose new item has not arrived, and the ids that did, until
    // created_item() takes them (it waits for the fetch that shows the item, at most `until`).
    struct CreatedItem { std::string id; std::chrono::steady_clock::time_point until{}; };
    std::set<std::uint64_t> named_items_;
    std::map<std::uint64_t,CreatedItem> created_items_;
    std::map<std::string,std::string,std::less<>> created_parents_; // those new items: the folder each arrived in
    std::set<std::string> shared_items_; // new settings items to give their everyone-copy right once they are here
    std::uint64_t queue_create_locked(std::string_view parent, NewItem kind, std::string name, std::uint32_t next_owner);
    std::uint64_t name_ticket_locked(std::uint64_t ticket);
    std::optional<std::uint64_t> queue_masks_locked(std::string_view id, std::uint32_t clear, std::optional<std::uint32_t> everyone);
    std::set<std::uint64_t> taken_rights_; // restrict_item tickets the server took, the latest ones
    std::set<std::string,std::less<>> placeholders_; // shown here, not on the server
    std::map<std::string,std::string,std::less<>> resolved_; // ids made here -> the server's
    std::set<std::string,std::less<>> deferred_;     // held folders to fetch once nothing holds them
    std::set<std::string,std::less<>> forced_;       // fetch even though complete (checking an edit)
    std::deque<std::string> notices_;
    std::deque<OutfitResult> outfit_results_;
    std::string make_id() const;
    bool held_locked(std::string_view folder) const;
    void apply_change_locked(const Change&);
    void undo_change_locked(const Change&);
    void place_folder_locked(const std::string& id, const std::string& parent);
    void place_item_locked(const std::string& id, const std::string& parent);
    void erase_folder_locked(const std::string& id);
    void erase_item_locked(const std::string& id);
    void remove_subtree_locked(Op&, const std::string& folder, bool include_self);
    std::vector<std::string> descendants_locked(std::string_view folder) const;
    std::uint64_t queue_op_locked(Op op);
    bool prepare_head_locked();
    void enter_verify_locked(Op&, std::set<std::string> folders, std::chrono::seconds wait);
    void finish_head_locked();
    void fail_head_locked(std::string reason);
    void release_locked(const std::set<std::string>& folders);
    void rekey_locked(std::string from, std::string to);
    void reapply_ops_locked();
    void expire_ops_locked(std::chrono::steady_clock::time_point now);
    void count_arrival_locked(const std::string& item, const std::string& parent, std::uint32_t callback, bool known);
    enum class Held { merge, keep, retry };
    Held held_batch_locked(const std::string& folder, std::uint64_t seq, bool ok, const std::set<std::string>& received);
    // Outfits window edits: the steps each would take, worked out as the server will (ao_inventory.cpp).
    struct LinkEntry { std::string target, inventory_type, name, description; };
    Change link_change_locked(const std::string& parent, const LinkEntry&) const;
    std::optional<std::vector<std::string>> folder_tree_locked(const std::string& folder, bool follow_links) const;
    const InventoryItem* link_end_locked(const InventoryItem& link) const;
    std::vector<std::string> trash_chain_locked(std::string_view folder) const;
    void plan_rewrite_locked(Op&, const std::vector<std::string>& tree, const std::vector<LinkEntry>& desired, bool outfit) const;
    std::string plan_outfit_locked(Op&, const ao::Edit&);
    // An AO window edit: the steps of `op`, and those of `trash`, a move to Trash that follows it (the inventory service
    // does not move folders). Either may be left without steps. `edit` may be changed to what the server is asked for.
    std::string plan_ao_locked(Op& op, Op& trash, ao::Edit& edit);
    std::string ao_folder_locked() const;
    std::string child_named_locked(std::string_view parent, std::string_view name) const;
    std::map<std::string,bool,std::less<>> held_folders_;
    bool fenced_=false;
    std::set<std::string,std::less<>> shared_asked_; // folders shared_folder() put first in the queue, each once
    bool held_inside_locked(std::string_view folder) const {const auto it=held_folders_.find(folder);return it!=held_folders_.end() && it->second;}
    bool free_locked(std::string_view id) const; // no object holds it: it may be renamed or changed
    bool changes_free_locked(const Op&) const; // none of its steps changes what an object holds
    bool shared_locked(std::string_view folder) const; // it is #RLV or in it
    std::optional<ao::Edit> ao_edit_;
    std::optional<ao::EditResult> ao_result_;
    bool ao_busy_=false;
    std::string status_ = "Loading", operation_error_;
    std::uint64_t revision_ = 0;
};

std::string inventory_uuid(const Uuid& id);
// Text case-folded as names are sorted and searched.
std::string inventory_folded(std::string text);
InventoryBootstrap inventory_bootstrap(const Value::Object& login, const Uuid& agent);
}
