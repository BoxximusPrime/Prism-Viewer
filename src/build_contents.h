#pragma once
// The Build window's Contents tab: what a prim holds, as the agent may see and use it (pure, so it can be tested),
// and the controller that asks the simulator for it and carries the script editor's requests.
#include "task_inventory.h"
#include "inventory.h"
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>

namespace prism { class Ui; class ScriptEditor; class NotecardEditor; }
namespace prism::session { class Session; }

namespace prism::build {

struct ContentsRow {
    session::Uuid item{};
    std::string name,kind,icon,note; // note: what the agent may not do with it, e.g. "no modify"
    bool script=false,notecard=false,can_open=false,can_delete=false;
    std::string open_hint;           // why it cannot be opened, when it is a script that cannot
    bool operator==(const ContentsRow&) const = default;
};
struct ContentsModel {
    enum class State : std::uint8_t {none,loading,ready,failed} state=State::none;
    std::vector<ContentsRow> rows; // by name, ignoring case
    std::string message;           // shown in place of rows when there are none
    std::string notice;            // the last thing done or refused (a new script, a drop)
    bool can_add=false;            // New script: the agent may modify the prim
    bool accepts_drops=false;      // inventory may be dropped in: modifiable, or the owner allows drops
    bool operator==(const ContentsModel&) const = default;
};
struct ContentsInput {
    const session::TaskInventory* inventory=nullptr;
    ContentsModel::State state=ContentsModel::State::none;
    std::uint32_t update_flags=0; // the prim's, from the simulator
    session::Uuid agent{};
};
// As in the reference viewer: a script opens when the agent may modify the prim and may copy and modify the script;
// any item can be deleted when the agent may modify the prim.
ContentsModel describe_contents(const ContentsInput&);
// An item from the agent's inventory as RezScript and UpdateTaskInventory send it (types named or numbered); none when
// a field cannot be read.
std::optional<session::TaskItem> task_item(const session::InventoryItem&);
// Why an inventory item may not go into a prim with these update flags, or empty when it may, as the reference viewer
// decides (the simulator decides again): no folders, links or calling cards; the prim must be modifiable or allow drops;
// the item must be transferable unless the agent owns both; scripts only into a prim the agent may modify.
std::string drop_refusal(const session::TaskItem&,std::uint32_t update_flags,const session::Uuid& agent);
// The agent's rights to an item: its owner's mask when the agent owns it, otherwise everyone's.
std::uint32_t item_rights(const session::TaskItem&,const session::Uuid& agent);
const char* item_icon(const session::TaskItem&);
const char* item_kind(const session::TaskItem&);

// What the tab asks for.
struct ContentsAction {
    enum class Kind : std::uint8_t {open,remove,refresh,create_script,drop} kind=Kind::open;
    session::Uuid item{};
    std::vector<std::string> inventory; // drop: the agent's inventory items dropped on the tab
    bool running=true;                  // drop: scripts start running (Ctrl held: not)
};

// Keeps the Contents tab and the script editor in step with the simulator. Call update() once a frame; it binds the
// tab's and the editor's handlers to the Ui it is given. Destroy it before the Session it is given.
class ContentsController {
public:
    struct Target {session::CommerceObject root;std::uint32_t flags=0;};
    ContentsController()=default;
    ContentsController(const ContentsController&)=delete;
    ContentsController& operator=(const ContentsController&)=delete;
    ~ContentsController();
    // The prim the Build window is editing (none when it edits nothing, or nothing it can ask about), and the agent.
    void update(session::Session*,const std::optional<Target>&,const session::Uuid& agent,Ui&);
private:
    using Clock=std::chrono::steady_clock;
    void action(const ContentsAction&);
    void open_script(const session::TaskItem&);
    void open_inventory_script(const session::InventoryItem&);
    void open_notecard(const session::TaskItem&);
    void open_inventory_notecard(const session::InventoryItem&);
    void show_notecard(const session::CommerceObject&,const session::TaskItem&,bool editable,const std::string& refusal);
    void drop(const ContentsAction&);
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
