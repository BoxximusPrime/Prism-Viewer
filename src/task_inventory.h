#pragma once
// A prim's inventory (the Build window's Contents tab) and its scripts: the messages that ask the simulator for them,
// the Xfer and Transfer downloads that bring them back, the task inventory file, and what UpdateScriptTask replies.
// Everything here is pure (TaskDownloads is given the time), so it can be tested without a simulator.
#include "session_messages.h"
#include <chrono>
#include <map>

namespace prism::session {
struct Value;

// Asset types, as numbers, that the Contents tab tells apart.
inline constexpr std::int8_t asset_texture=0,asset_sound=1,asset_callcard=2,asset_landmark=3,asset_clothing=5,asset_object=6,
    asset_notecard=7,asset_category=8,asset_lsl_text=10,asset_lsl_bytecode=11,asset_bodypart=13,asset_animation=20,
    asset_gesture=21,asset_mesh=49,asset_settings=56,asset_material=57;
// The names the task inventory file uses ("lsltext", "notecard"...); -1 when unknown.
std::int8_t asset_type_named(std::string_view);
std::int8_t inventory_type_named(std::string_view);

struct TaskItem {
    Uuid id{},parent{},asset{},creator{},owner{},last_owner{},group{};
    std::uint32_t base_mask=0,owner_mask=0,group_mask=0,everyone_mask=0,next_owner_mask=0,flags=0;
    bool group_owned=false;
    std::int8_t type=-1,inventory_type=-1;
    std::uint8_t sale_type=0;
    std::int32_t sale_price=0;
    std::string name,description;
    std::int64_t created=0; // seconds since 1970
    Uuid thumbnail{};       // only for the checksum
    bool operator==(const TaskItem&) const = default;
};
struct TaskInventory {
    Uuid root{};                 // the prim's own id
    std::vector<TaskItem> items; // in the file's order
    bool operator==(const TaskInventory&) const = default;
};
// The file ReplyTaskInventory names: an inv_object block (the root) and then inv_item blocks. A malformed item is
// skipped; nullopt when there is no root.
std::optional<TaskInventory> parse_task_inventory(std::string_view text);

// RequestTaskInventory (Low 289) and ReplyTaskInventory (Low 290). An empty filename means the prim holds nothing.
Packet request_task_inventory(const CircuitIdentity&,std::uint32_t local);
struct TaskInventoryReply {Uuid task{};std::int16_t serial=0;std::string filename;};
std::optional<TaskInventoryReply> read_task_inventory_reply(const Packet&);
// Xfer, which brings the file: RequestXfer (Low 156), SendXferPacket (High 18), ConfirmXferPacket (High 19),
// AbortXfer (Low 157). Packet 0's data starts with the file's size.
Packet request_xfer(std::uint64_t id,std::string_view filename);
struct XferPacket {std::uint64_t id=0;std::uint32_t number=0;bool last=false;std::vector<std::uint8_t> data;};
std::optional<XferPacket> read_xfer_packet(const Packet&);
Packet confirm_xfer_packet(std::uint64_t id,std::uint32_t number);
Packet abort_xfer(std::uint64_t id,std::int32_t result);
std::optional<std::pair<std::uint64_t,std::int32_t>> read_abort_xfer(const Packet&);

// Transfer, which brings a prim's script text: TransferRequest (Low 153) from a simulator inventory item,
// TransferInfo (Low 154), TransferPacket (High 17), TransferAbort (Low 155).
struct TaskAsset {
    Uuid object{},item{},owner{},asset{};
    std::int8_t type=asset_lsl_text;
    bool operator==(const TaskAsset&) const = default;
};
Packet transfer_request(const CircuitIdentity&,const Uuid& transfer,const TaskAsset&);
// The same from the agent's region's estate (LLTransferSourceParamsEstate): its covenant notecard, which the simulator
// picks itself, so the request names no asset.
Packet transfer_estate_request(const CircuitIdentity&,const Uuid& transfer);
inline constexpr std::int32_t transfer_ok=0,transfer_done=1,transfer_abort_status=3,transfer_error=-1,transfer_unknown_source=-2,
    transfer_no_permission=-3;
struct TransferInfo {Uuid id{};std::int32_t channel=0,target=0,status=0,size=0;};
std::optional<TransferInfo> read_transfer_info(const Packet&);
struct TransferData {Uuid id{};std::int32_t channel=0,number=0,status=0;std::vector<std::uint8_t> data;};
std::optional<TransferData> read_transfer_packet(const Packet&);
Packet transfer_abort(const Uuid& transfer);
std::optional<Uuid> read_transfer_abort(const Packet&);

// Scripts in a prim: GetScriptRunning (Low 243), SetScriptRunning (Low 245), ScriptReset (Low 246).
// RemoveTaskInventory (Low 287) deletes an item. RezScript (Low 304) puts a script in a prim: a new one (a null item
// id: the simulator writes its default script) or one from the agent's inventory; UpdateTaskInventory (Low 286, key 0)
// copies or moves any other item from the agent's inventory into the prim. `item.parent` is sent as the folder: the
// prim's id. Both carry the item's checksum (`inventory_crc`, a sum of its fields as the reference viewer makes it).
Packet get_script_running(const Uuid& object,const Uuid& item);
Packet set_script_running(const CircuitIdentity&,const Uuid& object,const Uuid& item,bool running);
Packet script_reset(const CircuitIdentity&,const Uuid& object,const Uuid& item);
Packet remove_task_inventory(const CircuitIdentity&,std::uint32_t local,const Uuid& item);
// MoveTaskInventory (Low 288): an item out of a prim into `folder` of the agent's inventory, copied when the agent may
// copy it and moved out of the prim otherwise (the reference viewer's LLViewerObject::moveInventory).
Packet move_task_inventory(const CircuitIdentity&,const Uuid& folder,std::uint32_t local,const Uuid& item);
std::optional<Packet> rez_script(const CircuitIdentity&,std::uint32_t local,const TaskItem& item,bool enabled);
std::optional<Packet> update_task_inventory(const CircuitIdentity&,std::uint32_t local,const TaskItem& item);
std::uint32_t inventory_crc(const TaskItem&);
// RezObject (Low 293): an object from the agent's inventory into the world, where the simulator's ray from ray_start to
// ray_end meets ray_target (or, bypassing the ray, at ray_end). The item goes as it is in the inventory (its folder in
// `parent`); remove_item takes a no-copy object out of the inventory.
struct RezRequest {
    TaskItem item;
    Vec3 ray_start{},ray_end{};
    Uuid ray_target{};
    Uuid from_task{}; // the prim whose contents hold the item, or null for the agent's inventory
    bool bypass_raycast=false,rez_selected=false,remove_item=false;
};
std::optional<Packet> rez_object(const CircuitIdentity&,const RezRequest&);
// The item RezScript sends for "New script": the agent's, full rights for the owner, next owners may move and transfer.
TaskItem new_script_item(const Uuid& agent,const Uuid& object,std::int64_t now,std::string description);
// ScriptRunningReply, which the simulator sends on the event queue.
struct ScriptRunning {
    Uuid object{},item{};
    bool running=false,mono=false,luau=false,luau_language=false;
    bool operator==(const ScriptRunning&) const = default;
};
std::vector<ScriptRunning> read_script_running(const Value& body);
// Messages built here that go out zero-coded, and messages TaskDownloads::receive reads.
bool task_zero_coded(MessageId);
bool task_message(MessageId);

// What the Build window asks of a prim, and what comes back.
struct TaskRequest {
    // create_script and add_item use `item` (add_item: a script goes by RezScript, anything else by UpdateTaskInventory).
    // update_item: an item already in the prim, with a new name or permissions (always UpdateTaskInventory, scripts too).
    // rez_object needs only object.region (the agent's) and `rez`.
    // covenant: the agent's region's estate covenant, asset.asset its notecard (as EstateCovenantReply named it).
    enum class Kind : std::uint8_t {contents,script_text,running,set_running,reset,remove,create_script,add_item,update_item,rez_object,move,covenant} kind=Kind::contents;
    CommerceObject object; // the prim; for script_text, a null prim means a script in the agent's inventory
    TaskAsset asset;       // script_text: the item; running, set_running, reset and remove use asset.item
    TaskItem item;         // create_script, add_item, update_item
    bool running=false;    // set_running; create_script and add_item: whether a script starts running
    RezRequest rez;        // rez_object
    Uuid folder{};         // move: the agent's folder asset.item goes into
};
struct TaskReply {
    enum class Kind : std::uint8_t {contents,script_text,running,covenant} kind=Kind::contents;
    Uuid object{},item{};                   // covenant: item is the notecard's asset
    bool ok=false;
    std::int32_t status=0;                  // script_text: the transfer's status when it failed (transfer_*)
    std::optional<TaskInventory> inventory; // contents, when ok
    std::int16_t serial=0;                  // contents
    std::string text;                       // script_text and covenant (the asset as it came), when ok
    ScriptRunning running;                  // running
};
// The failed reply for a contents or script_text request that cannot be sent (the prim is not in this region, say).
TaskReply refused(const TaskRequest&);

// The downloads in flight on one circuit: a prim's contents (ReplyTaskInventory, then an Xfer of the file it names)
// and scripts' text (a Transfer each). Asking again for a prim's contents restarts its download, and a prim whose
// contents were asked for recently is downloaded again when the simulator says they changed.
class TaskDownloads {
public:
    using Clock=std::chrono::steady_clock;
    static constexpr std::size_t file_limit=1024*1024,text_limit=1024*1024;
    // The packets that send a request; `transfer` is a fresh random id a script download may use.
    std::vector<Packet> request(const CircuitIdentity&,const TaskRequest&,const Uuid& transfer,Clock::time_point now);
    // A packet task_message() accepts: the packets to send back, and any finished downloads in `replies`.
    std::vector<Packet> receive(const Packet&,std::uint64_t xfer,std::vector<TaskReply>& replies,Clock::time_point now);
    // Downloads with no news for `timeout` fail; their packets abort them at the simulator.
    std::vector<Packet> expire(Clock::time_point now,std::vector<TaskReply>& replies,std::chrono::seconds timeout=std::chrono::seconds(30));
    std::size_t active() const;
private:
    struct Contents {
        Clock::time_point heard{};
        bool asked=false;
        std::optional<std::uint64_t> xfer;
        std::int16_t serial=0;
        std::uint32_t next=0;
        std::int64_t size=-1;
        std::vector<std::uint8_t> data;
    };
    struct Script {
        TaskAsset asset;
        TaskReply::Kind kind=TaskReply::Kind::script_text;
        Clock::time_point heard{};
        bool info=false;
        std::int32_t next=0;
        std::map<std::int32_t,std::pair<std::int32_t,std::vector<std::uint8_t>>> early; // number: status, data
        std::vector<std::uint8_t> data;
    };
    std::map<Uuid,Contents> contents_; // by prim
    std::map<Uuid,Script> scripts_;    // by transfer
    std::map<Uuid,Clock::time_point> watched_; // prims whose contents were asked for, and when
    void finish_contents(Uuid task,Contents&,std::vector<TaskReply>&); // a copy: the entry is erased
    static TaskReply script_reply(const Script&);
    bool feed_script(const Uuid& transfer,Script&,std::int32_t status,std::vector<std::uint8_t> data,std::vector<TaskReply>&);
};

// UpdateScriptTask: the first request's body, the uploader it returns, and the upload's result.
inline constexpr std::string_view script_target_mono="mono",script_target_lsl2="lsl2";
std::string update_script_task_body(const Uuid& object,const Uuid& item,bool running,std::string_view target);
// UpdateScriptAgent, for a script in the agent's inventory: the same two steps, with only the item and target.
std::string update_script_agent_body(const Uuid& item,std::string_view target);
// UpdateNotecardTaskInventory (a null object: UpdateNotecardAgentInventory): the first request's body; the uploader and
// the result read as a script's do.
std::string update_notecard_body(const Uuid& object,const Uuid& item);
// CreateTaskInventoryItem: a new notecard made in a prim, with the rights new_script_item gives a script; and why the
// simulator refused it (empty when it was made).
std::string create_task_notecard_body(const Uuid& object,std::string_view name,std::string_view description);
std::string read_task_item_created(std::string_view llsd);
struct UploadStart {std::string uploader,error;};
UploadStart read_upload_start(std::string_view llsd);
struct ScriptSave {
    bool saved=false,compiled=false;
    std::vector<std::string> errors; // the compiler's lines, e.g. "(12, 4) : ERROR : Syntax error"
    std::string failure;             // why it was not saved
    Uuid asset{};
};
ScriptSave read_script_save(std::string_view llsd);
// "(line, column) : ..." as the compiler writes it: 0-based line and column, and the message after them.
struct ScriptError {std::size_t line=0,column=0;std::string message;bool operator==(const ScriptError&) const = default;};
std::optional<ScriptError> parse_script_error(std::string_view);

}
