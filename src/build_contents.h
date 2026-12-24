#pragma once
// The Build window's Contents tab: what a prim holds, as the agent may see and use it (pure, so it can be tested),
// and the controller that asks the simulator for it and carries the script editor's requests.
#include "task_inventory.h"
#include "inventory.h"
#include <chrono>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

namespace prism { class Ui; class ScriptEditor; class NotecardEditor; }
namespace prism::session { class Session; }

namespace prism::build {

struct ContentsRow {
    session::Uuid item{};
    std::string name,kind,icon,note; // note: what the agent may not do with it, e.g. "no modify"
    bool script=false,notecard=false,can_open=false,can_delete=false,can_rename=false;
    bool can_take=false;             // may be dragged into the agent's inventory
    bool can_rez=false;              // an object that may be dragged into the world, leaving this one here
    std::int8_t type=-1;             // session::asset_*
    std::string open_hint;           // why it cannot be opened, when it is a script that cannot
    bool operator==(const ContentsRow&) const = default;
};
struct ContentsModel {
    enum class State : std::uint8_t {none,loading,ready,failed} state=State::none;
    std::vector<ContentsRow> rows; // by name, ignoring case
    std::string message;           // shown in place of rows when there are none
    std::string notice;            // the last thing done or refused (a new script, a drop)
    bool can_add=false;            // New script: the agent may modify the prim
    bool can_add_notecard=false;   // New notecard: the region makes them too
    bool accepts_drops=false;      // inventory may be dropped in: modifiable, or the owner allows drops
    std::uint32_t update_flags=0;  // the prim's, for what a drop would do
    bool attachment=false;         // it is worn
    session::Uuid agent{};
    bool operator==(const ContentsModel&) const = default;
};
struct ContentsInput {
    const session::TaskInventory* inventory=nullptr;
    ContentsModel::State state=ContentsModel::State::none;
    std::uint32_t update_flags=0; // the prim's, from the simulator
    session::Uuid agent{};
    bool attachment=false,can_make_notecards=false;
};
// As in the reference viewer: a script opens when the agent may modify the prim and may copy and modify the script;
// any item can be deleted when the agent may modify the prim, and renamed when the item is modifiable too. An item may
// be taken when the agent owns the prim, or may copy the item and be given it; a no-copy item not from a worn object.
ContentsModel describe_contents(const ContentsInput&);
// An item from the agent's inventory as RezScript and UpdateTaskInventory send it (types named or numbered); none when
// a field cannot be read.
std::optional<session::TaskItem> task_item(const session::InventoryItem&);
// Why an inventory item may not go into a prim with these update flags, or empty when it may, as the reference viewer
// decides (the simulator decides again): no folders, links or calling cards; the prim must be modifiable or allow drops;
// the item must be transferable unless the agent owns both; scripts only into a prim the agent may modify; into a worn
// object only what has no restrictions.
std::string drop_refusal(const session::TaskItem&,std::uint32_t update_flags,const session::Uuid& agent,bool attachment=false);
// What dropping these inventory entries on a prim would put in it: all of them or, with `refused` saying why, none. A
// folder stands for every item below it that may be given away, once all of it has loaded (asked for here).
struct DropPlan {
    struct Entry {std::string id;session::TaskItem item;};
    std::vector<Entry> items;
    std::string refused;
    bool ok() const {return refused.empty() && !items.empty();}
};
// `kept` says why the agent keeps an item (it is worn, or held), or nothing.
DropPlan plan_drop(session::Inventory&,const std::vector<std::string>& entries,std::uint32_t update_flags,bool attachment,
                   const session::Uuid& agent,const std::function<std::string(const session::InventoryItem&)>& kept);
// The agent's rights to an item: its owner's mask when the agent owns it, otherwise everyone's.
std::uint32_t item_rights(const session::TaskItem&,const session::Uuid& agent);
const char* item_icon(const session::TaskItem&);
const char* item_kind(const session::TaskItem&);

// Rights set on many items at once (the tab's Permissions): on every item of these asset types.
struct ContentsPermissions {
    std::uint64_t types=0; // bit per asset type
    bool group=false,everyone_copy=false,next_modify=false,next_copy=false,next_transfer=true;
};
// The item with them set. The next owner of an item that can't be copied can always give it away.
session::TaskItem with_permissions(session::TaskItem,const ContentsPermissions&);
// What the tab asks for.
struct ContentsAction {
    enum class Kind : std::uint8_t {open,remove,refresh,create_script,create_notecard,drop,take,rename,permissions} kind=Kind::open;
    std::vector<session::Uuid> items;   // open and rename: the first
    std::vector<std::string> inventory; // drop: the agent's inventory entries dropped on the tab
    bool running=true;                  // drop: scripts start running (Ctrl held: not)
    std::string text;                   // take: the inventory folder; rename: the new name
    ContentsPermissions permissions;
};

// Keeps the Contents tab and the script editor in step with the simulator. Call update() once a frame; it binds the
// tab's and the editor's handlers to the Ui it is given. Destroy it before the Session it is given.
class ContentsController {
public:
    struct Target {session::CommerceObject root;std::uint32_t flags=0;bool attachment=false;};
    ContentsController()=default;
    ContentsController(const ContentsController&)=delete;
    ContentsController& operator=(const ContentsController&)=delete;
    ~ContentsController();
    // The prim the Build window is editing (none when it edits nothing, or nothing it can ask about), and the agent.
    void update(session::Session*,const std::optional<Target>&,const session::Uuid& agent,Ui&);
    // Inventory entries dropped on a prim, in the tab or in the world. False when they may not go in.
    bool drop(const Target&,const std::vector<std::string>& entries,bool running);
    // Every prim being edited with its update flags, for Permissions.
    using Prims=std::vector<std::pair<session::CommerceObject,std::uint32_t>>;
    void set_prims(std::function<Prims()> prims) {prims_=std::move(prims);}
    // The objects among these items of the tab's prim that may be rezzed from it, and the prim.
    std::pair<session::Uuid,std::vector<session::TaskItem>> rezzable(const std::vector<session::Uuid>& items) const;
private:
    using Clock=std::chrono::steady_clock;
    void action(const ContentsAction&);
    void open_script(const session::TaskItem&);
    void open_inventory_script(const session::InventoryItem&);
    void open_notecard(const session::TaskItem&);
    void open_inventory_notecard(const session::InventoryItem&);
    void show_notecard(const session::CommerceObject&,const session::TaskItem&,bool editable,const std::string& refusal);
    void take(const ContentsAction&);
    void remove(const std::vector<session::TaskItem>&);
    void rename(const session::TaskItem&,std::string name);
    void start_permissions(const ContentsPermissions&);
    void permissions_reply(const session::TaskReply&);
    void send(session::TaskRequest,std::string leaves={}); // through the outbox
    void pump(Clock::time_point now);
    const session::TaskItem* find(const session::Uuid&) const;
    void show(const std::string& notice);
    void ask_contents();
    void bind(Ui&);
    session::Session* session_=nullptr;
    Ui* ui_=nullptr;
    std::optional<Target> target_;
    session::Uuid agent_{};
    ContentsModel::State state_=ContentsModel::State::none;
    std::optional<session::TaskInventory> inventory_;
    std::optional<Clock::time_point> refresh_at_;
    Clock::time_point asked_{};
    bool dirty_=true; // the tab needs the model again
    std::string notice_;
    // Requests go out a few at a time: a folder of a hundred textures is a hundred messages. `leaves` is the inventory
    // item the simulator takes from the agent when it gets one.
    struct Out {session::TaskRequest request;std::string leaves;};
    std::deque<Out> outbox_;
    Clock::time_point next_send_{},blocked_since_{};
    bool outbox_target_=false; // something in it changes the tab's prim
    std::optional<std::pair<Clock::time_point,std::string>> folder_refresh_; // the folder items were taken to
    std::uint64_t notecard_query_=0;
    std::function<Prims()> prims_;
    // Permissions at work: each prim's contents are asked for, a few at a time, and its items sent back changed.
    struct Bulk {ContentsPermissions set;std::deque<session::CommerceObject> todo;std::map<session::Uuid,session::CommerceObject> waiting;unsigned items=0,failed=0;};
    std::optional<Bulk> bulk_;
    // The script in the editor, and the prim it is in.
    struct Script {session::CommerceObject object;session::TaskItem item;};
    std::optional<Script> script_;
    std::mutex save_mutex_;
    std::optional<std::pair<session::Uuid,session::ScriptSave>> save_result_; // item, result
    std::jthread save_thread_;
    // The notecard in its window, the prim it is in (none for one in the agent's inventory), and the embedded items it
    // was read with, written back on every save.
    struct Note {session::CommerceObject object;session::TaskItem item;std::string embedded;};
    std::optional<Note> note_;
    std::optional<std::pair<session::Uuid,session::ScriptSave>> note_result_; // item, result; under save_mutex_
    std::jthread note_thread_;
};

}
