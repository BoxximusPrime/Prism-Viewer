#pragma once

#include "session_circuit.h"
#include "outfit_sync.h"
#include "session_capabilities.h"
#include "session_gate.h"
#include "session_login.h"
#include "appearance_bootstrap.h"
#include "avatar_names.h"
#include "wearable_save.h"
#include <array>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

namespace prism::environment { struct RegionEnvironment; }
namespace prism::rlv { class Engine; }
namespace prism::llsd { struct Value; }

namespace prism::session {

enum class State { authenticating, mfa, tos, critical, connecting, online, logging_out, offline, failed };
enum class Failure { none, invalid_input, rejected, secure_connection, network, timeout, protocol, disconnected, capability, world_overflow };
struct Event {
    std::uint64_t generation = 0;
    State state = State::offline;
    Failure failure = Failure::none;
    std::string challenge;
    std::optional<WorldEvent> world;
    Traffic traffic;
    std::uint64_t capability_events = 0, capability_polls_started = 0, capability_polls_completed = 0, dropped_world = 0;
    std::uint64_t material_overrides = 0, malformed_overrides = 0;
    std::uint64_t capability_poll_ms = 0;
    std::uint32_t capability_http_error = 0, capability_http_status = 0, capability_native_error = 0;
    bool counters = false, capability_update = false, capability_ready = false;
    std::uint32_t sequence = 0;
    std::optional<std::uint64_t> region;
    bool primary_region = true;
    std::optional<std::uint64_t> time_us;
    std::chrono::steady_clock::time_point observed{};
    unsigned appearance_service_flags = 0;
    AppearanceBootstrapResult appearance_bootstrap;
    std::optional<std::string> teleport_error;
    // On a failed state: the simulator kicked the agent, with this reason text (may be empty).
    std::optional<std::string> disconnect_reason;
    std::uint64_t asset_context_revision=0;
    // On a failed state: what the session thread threw, for the evidence file. Not shown to the user.
    std::string failure_detail;
};

class Session {
public:
    explicit Session(const std::filesystem::path& evidence, HttpTransport transport = https_post,
                     std::function<bool(LoginInput&)> device_identifiers = load_device_identifiers);
    ~Session();
    // Logs out now and waits at most `wait` for it to finish: Windows is ending its session and will end the process.
    void logout_now(std::chrono::milliseconds wait);
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    // Enables the persistent simulator object cache for later logins; call before start().
    void set_object_cache(std::shared_ptr<world::ObjectCache> cache);
    // Where each account's multi-factor token is kept between logins (load_mfa_token, save_mfa_token); before start().
    void set_mfa_tokens(std::function<std::string(std::string_view)> load,std::function<void(std::string_view,std::string_view)> save) {
        mfa_load_=std::move(load);mfa_save_=std::move(save);
    }
    bool start(LoginInput input);
    void answer(bool accept, std::string token = {});
    void logout();
    void cancel();
    void set_camera(const CameraView& camera);
    void set_agent_input(const AgentInput&);
    // False when the request cannot be queued; callers that own the animation retry the stop.
    bool finish_animation(const Uuid&);
    bool start_animation(const Uuid&);
    // Stop Animations: stop every signaled animation except ground sit and do-not-disturb, clear scripted
    // animation overrides, revoke animation permissions (standing up if seated) and re-assert standing.
    bool stop_animations();
    bool touch(const Touch&);
    bool click_touch(Touch);
    bool request_seat(SeatCommand);
    // Sit on the ground where the avatar is, or stand from the ground (a seat stands through request_seat).
    bool request_ground_seat(bool stand);
    bool ground_sitting() const {return ground_sitting_;}
    // The controls scripts hold through llTakeControls, counted per control as the reference viewer does: `taken` ones no
    // longer move the avatar, `passed` (pass_on) ones still do.
    struct ScriptControls { std::uint32_t taken=0,passed=0; std::uint32_t held() const {return taken|passed;} };
    ScriptControls script_controls();
    // Release Keys: the simulator takes every control back from the scripts holding them.
    bool release_script_controls();
    // llSetCameraParams and llClearCameraParams as they arrive; a new login starts with a clear whose source is null (all).
    std::deque<FollowCamChange> poll_follow_cams();
    // Each seat's camera offsets (AvatarSitResponse), as they arrive.
    std::deque<SitResponse> poll_sit_responses();
    bool object_commerce(CommerceCommand);
    // Build mode: select, deselect or place an object in the agent's region. False when not sent.
    bool edit_object(ObjectEdit);
    // What the simulator says about the prims this agent has selected, as it arrives.
    std::deque<ObjectProperties> poll_properties();
    // Area Search: asks for the ObjectProperties of linkset roots in any region the agent has a circuit to (false when not
    // queued). The replies come through poll_properties.
    bool request_properties(PropertyRequest);
    // ObjectPhysicsProperties for selected prims, as it arrives.
    std::deque<PhysicsProperties> poll_physics();
    // The Contents tab: asks about a prim's inventory and scripts in the agent's region (false when not queued),
    // and what has come back.
    bool task_request(TaskRequest);
    std::deque<TaskReply> poll_task_replies();
    // Only the replies `wanted` accepts; the rest stay for poll_task_replies.
    std::deque<TaskReply> take_task_replies(const std::function<bool(const TaskReply&)>& wanted);
    // Saves a script in a prim through UpdateScriptTask (or, with a null object, one in the agent's inventory through
    // UpdateScriptAgent) and has the simulator compile it for `target` ("mono", "lsl2", "lsl-luau" or "luau"). Blocks
    // for the two HTTP requests: call it off the UI thread.
    ScriptSave save_task_script(const Uuid& object,const Uuid& item,std::string_view text,bool running,std::string_view target,std::stop_token stop);
    // Saves a notecard's asset (notecard_text.h) in a prim through UpdateNotecardTaskInventory, or with a null object one in
    // the agent's inventory through UpdateNotecardAgentInventory. Blocks for the two HTTP requests: call it off the UI thread.
    ScriptSave save_notecard(const Uuid& object,const Uuid& item,std::string_view asset,std::stop_token stop);
    // A new asset in the agent's inventory through NewFileAgentInventory: `body` asks (texture_upload::new_file_body), then
    // `bytes` go to the uploader it names. With `send` false it only asks, to learn the price. With `price` set, nothing is
    // sent when the simulator wants a different one (that is the error). Blocks for the HTTP requests: not on the UI thread.
    struct NewFileResult { bool ok=false; std::string error; std::int32_t price=-1; Uuid item{},asset{}; };
    NewFileResult upload_new_file(std::string_view body,std::span<const std::uint8_t> bytes,bool send,std::optional<std::int32_t> price,std::stop_token stop);
    // The groups the agent belongs to, and the name of any group (asked of the simulator when not yet known).
    std::vector<AgentGroup> groups();
    // The active group (null for none) and the title the agent wears in it, from the last AgentDataUpdate.
    AgentData agent_data();
    std::optional<std::string> group_name(const Uuid&);
    std::deque<CommerceQuote> poll_commerce();
    bool send_local_chat(std::string message,ChatVolume volume=ChatVolume::say);
    // RLV (rlv.h). The engine is the main thread's: a public method called from there may ask rlv() before it takes mutex_,
    // never while holding it; circuit callbacks and workers never ask. Null when there is none.
    void set_rlv(rlv::Engine* engine) {rlv_=engine;}
    rlv::Engine* rlv() const {return rlv_;}
    // RLV's hold on going places and acting on the world (session_gate.h). Main thread, as every method that asks it.
    void set_gate(ActionGate* gate) {gate_=gate;}
    // A restriction arrived: what waits to be sent is asked about again, and what is refused now is dropped.
    void recheck_actions();
    void set_away(bool away) {away_=away;} // others and scripts see the agent as away, also while the window is minimised
    void set_keep_seat(bool keep) {keep_seat_=keep;} // Stop Animations then leaves the avatar in its seat
    bool may_change(const Uuid& prim) const {return !gate_ || gate_->change(prim);} // for saves made on another thread
    // The limits of the teleport under way changed. Nothing when there is none.
    void set_teleport_limits(const TeleportLimits&);
    // While on, owner-say lines that are commands (rlv::Engine::is_command) wait in a queue of their own for poll_script_commands, in order, and are
    // never local chat. A blocked object's are dropped with the rest of what it says.
    void set_script_commands(bool on) {script_commands_=on;}
    std::deque<LocalChat> poll_script_commands();
    // Says text to scripts on a channel other than 0, as an RLV answer is: shouted, or a dialog reply on a negative
    // channel; no trace in the person's chat. Text may be empty. It waits through a teleport and a region crossing.
    bool send_script_reply(std::int32_t channel,std::string text);
    bool set_typing(bool typing);
    struct HoverHeight {Uuid avatar{};std::optional<float> height;bool available=false;std::string error;};
    HoverHeight hover_height();
    // `later`: a script's (RLV), which may come by the hundred. It counts at once and is saved a few seconds after the last.
    bool set_hover_height(float height,bool later=false);
    std::deque<LocalChat> poll_typing();
    // Sounds the simulators asked to play since the last call, oldest first.
    std::deque<world::Sound> poll_sounds();
    // `preset`: the place of a landmark or a profile's pick, which RLV can forbid by itself.
    std::string teleport(std::string_view slurl,bool preset=false);
    std::string teleport(TeleportDestination);
    std::string teleport_landmark(const Uuid& asset);
    std::string teleport_home();
    std::string create_favorite_landmark(std::string name,std::string description);
    struct LandmarkResult { bool saved=false; std::string message; };
    std::optional<LandmarkResult> poll_landmark_result();
    std::deque<LocalChat> poll_local_chat();
    bool send_teleport_offer(const Uuid& peer,bool request=false);
    // The name the agent logged in with ("First Last").
    std::string agent_name() {std::lock_guard lock(mutex_);return session_name_;}
    // The agent's region's SimulatorFeatures and ScriptDefinitions capabilities (script_definitions.h), new with each region.
    struct ScriptDefinitionEndpoints {std::shared_ptr<const HttpsUrl> features,definitions;};
    ScriptDefinitionEndpoints script_definition_endpoints() {std::lock_guard lock(mutex_);return {simulator_features_endpoint_,script_definitions_endpoint_};}
    bool decline_teleport(const Uuid& peer,const Uuid& invitation);
    std::string teleport_lure(const Uuid& peer,const Uuid& invitation); // the offer `peer` sent
    bool set_direct_typing(const Uuid& peer,bool typing);
    bool send_direct_message(const Uuid& peer, std::string message);
    // What is typed, written, offered and given that still waits to be sent, asked about again: RLV forbids something new.
    void recheck_talk();
    // What the viewer tells someone by itself (rlv_chat.h), whether or not the person may write to them.
    bool send_automatic_reply(const Uuid& peer,std::string message);
    // Offers an inventory item to a person (the "inventory offered" instant message); a no-copy item leaves the inventory
    // once they take it. `asset_type` is the item's asset type number.
    bool give_inventory(const Uuid& peer,const Uuid& item,std::int8_t asset_type,std::string name);
    // A folder: `entries` are the folder first (type 8), then the folders and items below it, at most 42 in all.
    bool give_inventory(const Uuid& peer,const std::vector<std::pair<std::int8_t,Uuid>>& entries,std::string name);
    bool send_friend_request(const Uuid& peer,std::string message);
    std::optional<std::int32_t> money_balance();
    std::deque<MoneyTransaction> poll_money_transactions();
    std::string parcel_music_url();
    // The world map: regions by grid area (in regions) and a region's items of a type (map_item_*). Replies are kept;
    // map_revision() changes whenever they do. Requests the circuit has not sent yet are dropped beyond a few dozen.
    bool request_map_blocks(std::uint16_t min_x,std::uint16_t max_x,std::uint16_t min_y,std::uint16_t max_y);
    bool request_map_items(std::uint32_t type,std::uint64_t handle);
    bool request_map_name(const std::string& name); // regions whose names start with it
    std::uint64_t map_revision();
    std::map<std::uint64_t,MapRegion> map_regions();
    std::map<std::uint64_t,std::vector<MapItem>> map_items(std::uint32_t type); // by region handle
    // Where a friend who lets us see them on the map is (FindAgent): false unless they do. The answer is kept in
    // friend_locations(), and map_revision() moves on.
    bool find_friend(const Uuid& peer);
    struct FriendLocation { double x=0,y=0; std::chrono::steady_clock::time_point when{}; };
    std::map<Uuid,FriendLocation> friend_locations();
    // The name of the parcel the agent stands in, once the simulator has said; empty while teleporting.
    std::string parcel_name();
    // What that parcel allows, once its flags are known; none while teleporting.
    std::optional<ParcelRules> parcel_rules();
    // About Land: everything known about that parcel, with what request_about_land() asked for it (traffic, the estate
    // covenant, access and experience lists, object owners). The revision changes with each reply.
    struct AboutLand {
        std::shared_ptr<const ParcelDetails> parcel;
        std::optional<float> dwell;
        std::optional<EstateCovenant> covenant;
        // The covenant notecard's asset as the estate's Transfer brought it, or the transfer's status (transfer_*) when it
        // failed; neither while it loads.
        std::optional<std::string> covenant_asset;
        std::int32_t covenant_status=0;
        std::optional<std::vector<ParcelAccessEntry>> allowed,banned,experiences_allowed,experiences_blocked;
        std::optional<std::vector<ParcelObjectOwner>> owners;
        std::uint64_t revision=0;
    };
    // `selected`: the parcel selected with select_parcel rather than the one the agent stands in.
    AboutLand about_land(bool selected=false);
    bool request_about_land(bool selected=false);
    // Script Info: the scripts on the parcel at `point` (region-local in the agent's region `region`): RemoteParcelRequest
    // gives its id, LandResources the ScriptResourceSummary and ScriptResourceDetails to read. Memory is in bytes.
    struct ScriptObject { Uuid id{},owner{}; bool group_owned=false; std::string name,owner_name,parcel; std::int64_t memory=0,urls=0; std::optional<Vec3> location; };
    struct ScriptInfo {
        std::uint64_t query=0; bool done=false; std::string error;
        std::optional<std::int64_t> memory_used,memory_max,urls_used,urls_max;
        std::shared_ptr<const std::vector<ScriptObject>> objects; // once the details came
    };
    bool can_show_script_info();
    std::uint64_t request_script_info(const Uuid& region,const Vec3& point); // 0 when it can't be asked
    ScriptInfo script_info();
    // Land impact, as the reference viewer reads it: GetObjectCost for linkset roots in the agent's region, their
    // linked_set_resource_cost added up. No total when the region would not say for every one of them.
    struct LandImpact { std::uint64_t query=0; bool done=false; std::optional<double> total; };
    std::uint64_t request_land_impact(std::vector<Uuid> roots); // 0 when it can't be asked
    LandImpact land_impact();
    // A new notecard in a prim (CreateTaskInventoryItem, which not every region offers). `error` is empty when it was made.
    struct TaskItemMade { std::uint64_t query=0; bool done=false; std::string error; };
    bool can_create_task_notecard();
    std::uint64_t create_task_notecard(const Uuid& object,std::string description); // 0 when it can't be asked
    TaskItemMade task_item_made();
    // About Land's changes: messages on the agent's circuit (deed, abandon, buy, return objects, access lists...).
    bool parcel_action(ParcelAction);
    // Asks again for the object owners of the parcel About Land shows.
    bool refresh_parcel_owners();
    // The objects Show asked the simulator for (ForceObjectSelect: local ids in the agent's region), until cleared.
    struct ParcelHighlightState { std::vector<std::uint32_t> objects; std::uint64_t revision=0; };
    ParcelHighlightState parcel_highlight();
    void clear_parcel_highlight();
    // ParcelPropertiesUpdate: the parcel (of the agent's region) as it should be, every field; the simulator answers with
    // its ParcelProperties. False when it can't be sent. The reply's error, if any, comes from parcel_update_error().
    bool update_parcel(const ParcelDetails&);
    std::string parcel_update_error();
    // The parcel's own environment (ExtEnvironment ?parcelid=): a day cycle from an inventory item (asset, name and
    // whether the agent may modify and transfer it), day length and offset in seconds, or back to the region's.
    struct ParcelEnvironmentChange { std::int32_t local_id=0; bool reset=false; Uuid day_asset{}; std::string day_name; bool no_modify=false,no_transfer=false; std::int32_t day_length=0,day_offset=0; };
    bool change_parcel_environment(ParcelEnvironmentChange);
    bool can_change_parcel_environment();
    // Environment settings items and the shared environment (doc/environment-ui.md). Whether the region takes settings
    // saves (UpdateSettingsAgentInventory).
    bool can_save_settings();
    // Saves a settings asset (environment::format_asset) for an item in the agent's inventory (null object), or one in a
    // prim (UpdateSettingsTaskInventory). Sent as the old viewer sends it: notation after its "<? llsd/notation ?>" line,
    // and a closing NUL (each added when `asset` lacks it). A failed upload is tried twice more. On success the item's
    // folder is fetched again so its new asset shows. Blocks for the HTTP requests: call it off the UI thread.
    ScriptSave save_settings(const Uuid& object,const Uuid& item,std::string_view asset,std::stop_token stop);
    // A change to the shared environment through ExtEnvironment: a parcel's (parcel >= 0) or the region's (-1). Runs in
    // the background and asks for the environment again when it is made; the result comes once through
    // environment_change_result. It is for the region the agent is in now: when that changes before it is sent, it fails.
    // 0 when it can't be sent.
    struct EnvironmentChange {
        std::int32_t parcel=-1;
        int track=-1;                   // with a sky or water asset, the track it fills (0 water, 1-4 sky); -1 a whole day
        bool reset=false;               // DELETE: a parcel goes back to the region's, the region to the default day
        Uuid asset{}; std::string name; // a settings item's asset and name
        std::shared_ptr<const llsd::Value> day_cycle; // or a day sent inline (environment::write_day)
        bool no_modify=false,no_transfer=false;
        std::optional<std::int32_t> day_length,day_offset; // whole days only; an offset of 0 is sent, a negative one plus 24 h
        std::optional<std::array<float,3>> altitudes; // region only, whole days only
    };
    std::uint64_t change_environment(EnvironmentChange);
    // Nothing while it runs; then an empty string when it was made, else why not. Answered once.
    std::optional<std::string> environment_change_result(std::uint64_t ticket);
    // The agent may change the region's environment: an estate manager or the region's owner.
    bool can_change_region_environment();
    // The local id of the parcel the agent is in, -1 while unknown.
    std::int32_t agent_parcel();
    // Experience names (GetExperienceInfo), asked for the first time one is wanted; none until known.
    std::optional<std::string> experience_name(const Uuid&);
    // Experience search by name (FindExperienceByName): the last search's results. 0 when it can't search.
    struct ExperienceSearch { std::uint64_t query=0; bool done=false; std::string error; std::vector<std::pair<Uuid,std::string>> results; };
    std::uint64_t search_experiences(std::string text);
    ExperienceSearch experience_search();
    // Land selection (a right-click on the ground): asks for the parcel at a point of the agent's region; it shows in
    // selected_parcel() once the simulator answers, until deselect_parcel() or the agent changes region.
    bool select_parcel(const Vec3& point);
    // The Land tool's rectangle (on the 4 m grid): what it covers, or with `snap` the whole parcel there.
    bool select_land(const LandArea&,bool snap=false);
    void deselect_parcel();
    // The parcel at a point, asked for without selecting it; none until the simulator answers.
    bool request_hovered_parcel(const Vec3& point);
    std::shared_ptr<const ParcelDetails> hovered_parcel();
    std::shared_ptr<const ParcelSelection> selected_parcel();
    // Every region's parcel grid the simulators sent (ParcelOverlay), the agent's and its neighbours'.
    std::vector<std::shared_ptr<const ParcelOverlay>> parcel_overlays();
    // The ban lines the agent's simulator last sent; no_flyover from `region`'s flags (the agent's region).
    std::optional<BanLines> ban_lines(std::uint64_t region);
    // Walks the avatar to a point of its region (the simulator's autopilot).
    bool go_here(const Vec3& point);
    // A change to the Current Outfit folder (InventoryManager): applied on the outfit worker, then the outfit is baked once
    // the changes stop coming. Each answer is its ticket and, when it failed, why.
    bool outfit_links(OutfitLinkEdit);
    std::vector<std::pair<std::uint64_t,std::string>> poll_outfit_links();
    // What comes off the avatar loses its links in the outfit folder. While this is on (rlv_wardrobe.h: something worn is
    // locked) the items are told here first and keep them: who took them takes the links out, or puts the item back on.
    // Switched off, those not taken yet lose theirs.
    void hold_detached(bool on);
    std::vector<Uuid> take_detached();
    std::deque<DirectMessage> poll_direct_messages();
    // Group chats (group_chat.h). A group's session has the group's id; a conference's id here is a temporary one until
    // its `started` event gives the real one. Nothing said by the agent shows until the server sends it back.
    bool start_group_chat(const Uuid& group);
    std::optional<Uuid> start_conference(std::vector<Uuid> people);
    bool say_group_chat(const Uuid& session,const Uuid& to,std::string message); // to: the group, or someone in the conference
    bool leave_group_chat(const Uuid& session,const Uuid& to);
    bool request_group_chat(GroupChatRequest request); // invite, history or mute
    std::deque<GroupChatEvent> poll_group_chat();
    // Groups whose chat the person has muted: what comes of it is dropped, and a chat the server opens is left.
    void set_muted_groups(std::set<Uuid> groups);
    std::deque<Notification> poll_notifications();
    bool respond_notification(NotificationResponse response);
    void friendship_accepted(const Uuid& peer);
    std::deque<std::pair<std::uint64_t,bool>> poll_notification_responses();
    bool request_group_profile(const Uuid& group);
    // Makes a group the active one (null for none); the simulator answers with an AgentDataUpdate.
    bool activate_group(const Uuid& group,bool restore=false); // restore: RLV puts back the one it holds
    // Every AgentUpdate carries it, so a change reaches others within one update beat.
    void set_hide_group_title(bool hide) {hide_group_title_=hide;}
    // Whether the agent gets a group's notices and shows it in their profile; the group list changes at once.
    bool set_group_notices(const Uuid& group,bool accept_notices,bool list_in_profile);
    // Asks to join a group the agent is not in, or to leave one they are in.
    bool join_group(const Uuid& group);
    bool leave_group(const Uuid& group);
    // How many groups the account may belong to (account_level_benefits at login); none when the grid did not say.
    std::optional<std::uint32_t> group_limit();
    // L$ to upload a texture of this many pixels, as the login said; none when it did not.
    std::optional<std::uint32_t> texture_upload_price(std::uint64_t pixels);
    std::deque<GroupProfileImage> poll_group_profiles();
    // A group's roles, titles and notices, a notice's text, and the agent's own changes to the group (their title,
    // ejecting a member, sending a notice). Replies come from poll_group_replies; a notice's text as a notification.
    bool group_request(GroupRequest request);
    std::deque<GroupReply> poll_group_replies();
    Uuid agent_id() {std::lock_guard lock(mutex_);return session_agent_;}
    // The group's members (GroupMemberData). Blocks for the request: not on the UI thread. error is empty on success.
    struct GroupMembers { std::vector<GroupMember> members; std::string error; };
    GroupMembers group_members(const Uuid& group,std::stop_token stop);
    bool request_avatar_profile(const Uuid& avatar);
    std::deque<AvatarProfileImage> poll_avatar_profiles();
    bool request_avatar_pick(const Uuid& avatar,const Uuid& pick);
    // The agent's own profile (AgentProfile): writes the given fields (sl_about_text, fl_about_text: text; sl_image_id,
    // fl_image_id: an image id), one request each, as the reference viewer does. Empty when all were saved, else why not.
    // Blocks for the requests: not on the UI thread.
    struct ProfileField { std::string key,text; bool image=false; Uuid id{}; };
    std::string save_profile(const std::vector<ProfileField>& fields,std::stop_token stop);
    // The agent's own picks: made, changed or deleted; sent on the circuit.
    bool edit_pick(PickEdit edit);
    std::deque<AvatarPick> poll_avatar_picks();
    // A landmark's place details. The landmark asset names a region and position, RemoteParcelRequest turns that into a
    // parcel, and ParcelInfoRequest/Reply gives its name, description and snapshot. Every request gets one reply, ok or not.
    struct LandmarkInfo { Uuid asset{}; bool ok=false; std::string error; ParcelInfo parcel; Vec3 position{}; };
    bool request_landmark_info(const Uuid& asset);
    // The same for a place named by region and position (a SLURL): the key it is answered under (`LandmarkInfo::asset`) is made
    // from them, place_key(). The region's handle comes from a map name request, then the parcel as for a landmark.
    static Uuid place_key(std::string_view region,const Vec3& position);
    bool request_place_info(const std::string& region,const Vec3& position);
    std::deque<LandmarkInfo> poll_landmark_info();
    HttpResult landmark_get(const Uuid& id, std::stop_token stop);
    // A shape, skin, hair or eyes (bodypart) or clothing asset through ViewerAsset.
    HttpResult wearable_get(const Uuid& id, bool bodypart, std::stop_token stop);
    // Saves the shape or physics the agent wears (wearable_save.h). False when a save is already running or the
    // agent is not in a region; the result comes once through poll_wearable_save.
    bool save_wearable(WearableSave save);
    std::optional<WearableSaveResult> poll_wearable_save();
    // Makes a new wearable in a folder (wearable_save.h); false while another is being made. One result each.
    bool create_wearable(WearableCreate create);
    std::optional<WearableSaveResult> poll_wearable_create();
    std::shared_ptr<Inventory> inventory();
    std::shared_ptr<AvatarNames> avatar_names();
    struct FriendsSnapshot { bool available=false; std::uint64_t revision=0; std::vector<LoginReply::Friend> entries; };
    FriendsSnapshot friends();
    // Rights we grant a friend (online status 1, map 2, modify objects 4); the friends list has them at once.
    bool grant_friend_rights(const Uuid& peer,std::uint32_t rights);
    // Ends the friendship: the friend leaves the list at once, and the simulator is told (TerminateFriendship).
    bool remove_friend(const Uuid& peer);
    // The block list (block_list.h). What a blocked person or object sends is dropped here: chat, messages, typing,
    // teleport offers and requests, dialogs, permission requests, inventory offers and friend requests (offers are
    // declined). A blocked person's voice is silenced and they are not drawn. block() and unblock() apply at once and are
    // sent to the simulator, which keeps the list; false while offline. An object is blocked by its id (block_object), or
    // by its name (block_by_name, with a null id) where its id is not known, as in an object's inventory offer.
    bool block(const Uuid& id,std::string name,std::int32_t type=block_agent);
    bool unblock(const Uuid& id,std::string_view name={});
    bool blocked(const Uuid& person);
    // Whether this comes from someone or something blocked (for notifications shown before the block).
    bool blocked_notification(const Notification&);
    // Whether what this object says is dropped: blocked by its id, or by the name it goes by.
    bool blocked_object(const Uuid& object,std::string_view name);
    std::uint64_t block_revision();
    // Blocked people, sorted: not drawn.
    std::vector<Uuid> blocked_avatars();
    struct BlockList { bool loaded=false; std::uint64_t revision=0; std::vector<BlockEntry> entries; };
    BlockList block_list();
    // The people whose voices are blocked, for voice::World.
    std::vector<Uuid> blocked_voices();
    // A resident search by name: the results come back with `query`, replacing the last search's.
    struct AvatarSearch { Uuid query{}; bool done=false; std::vector<std::pair<Uuid,std::string>> results; };
    std::optional<Uuid> search_avatars(std::string name);
    AvatarSearch avatar_search();
    // Search (session_directory.h): each kind keeps its last search, which a new one replaces. Replies add to its results
    // as they come. directory_revision() changes with every search and reply.
    struct DirectorySearch { Uuid query{}; bool replied=false; std::uint32_t status=0; std::vector<DirectoryResult> results; };
    std::optional<Uuid> search_directory(DirectoryQuery query);
    DirectorySearch directory_search(DirectoryKind);
    std::uint64_t directory_revision();
    // A result's details: one reply each, when the simulator answers.
    bool request_directory_detail(DirectoryDetailRequest);
    std::deque<DirectoryDetail> poll_directory_details();
    // The gestures active at login, as (inventory item, asset); `revision` changes with each login.
    struct ActiveGestures { std::uint64_t revision=0; std::vector<std::pair<Uuid,Uuid>> items; };
    ActiveGestures active_gestures();
    // A gesture asset through ViewerAsset.
    HttpResult gesture_get(const Uuid& id, std::stop_token stop);
    // Plays a sound for everyone near the agent (SoundTrigger), as a gesture's sound step; `position` is in the
    // agent's region.
    bool send_sound_trigger(const Uuid& sound, const Vec3& position);
    // Tells the simulator (and so the next login's gesture list) which gestures are active.
    bool activate_gesture(const Uuid& item, const Uuid& asset);
    bool deactivate_gestures(const std::vector<Uuid>& items);
    bool attachment_action(AttachmentItem item,bool attach);
    bool reorder_outfit(std::vector<std::string> outer_to_inner,std::vector<std::string> all_clothing);
    std::optional<bool> poll_outfit_reorder();
    void cancel_outfit_reorder();
    bool attachment_actions(std::vector<AttachmentAction> actions);
    std::string poll_attachment_notice();
    std::chrono::steady_clock::time_point last_packet() const;
    HttpResult mesh_range(const Uuid& id, std::uint64_t offset, std::size_t length, std::stop_token stop);
    HttpResult texture_range(const Uuid& id, std::uint64_t offset, std::size_t length, std::stop_token stop);
    std::optional<BakedTextureSource> baked_source(const Uuid& avatar,const Uuid& image,avatar::BakeSlot);
    HttpResult baked_texture_range(const BakedTextureSource&,std::uint64_t offset,std::size_t length,std::stop_token);
    HttpResult material_get(const Uuid& id, std::stop_token stop);
    HttpResult animation_get(const Uuid& id, std::stop_token stop);
    // A sound asset (Ogg Vorbis) through ViewerAsset.
    HttpResult sound_get(const Uuid& id, std::stop_token stop);
    HttpResult settings_get(const Uuid& id, std::stop_token stop);
    // The shared environment (doc/environment-settings.md, section 8): the agent's parcel's own when it has one
    // (source "parcel") and `with_parcel`, otherwise the region's. The value stays until the next one arrives;
    // revision changes with each new value of either.
    struct RegionEnvironment { std::uint64_t revision=0; std::shared_ptr<const environment::RegionEnvironment> value; std::string source; };
    RegionEnvironment region_environment(bool with_parcel=true);
    // region: the handle of the region whose objects carry the materials asked for. Each region
    // answers only for materials on its own objects, so one in a neighbouring region is asked of
    // that region (not_ready until its capabilities arrive). 0 asks the agent's region.
    HttpResult legacy_material_post(std::span<const std::uint8_t> body,std::stop_token stop,std::uint64_t region=0);
    // Legacy materials set on faces of the agent's region (RenderMaterials PUT; legacy::make_put builds the body), sent
    // in order on a thread of their own. False when the region has no such capability or too many wait. The faces' new
    // material ids arrive in ObjectUpdate like any other change.
    bool put_legacy_materials(std::string body);
    // PBR materials on faces (ModifyMaterialParams, at most 255 a request): each face of an object, by the object's id,
    // gets the material asset (a zero id takes it off; its overrides go). False when the region has no such capability.
    struct PbrApply { Uuid object{}; std::int32_t side=0; Uuid asset{}; };
    bool apply_pbr_materials(std::vector<PbrApply> faces);
    bool can_apply_pbr();
    // Media on faces (ObjectMedia). object_media reads an object's media once (and again after set_object_media): each
    // face's home URL and auto-play, by face, empty where a face has none; none until it has arrived. set_object_media
    // gives the faces listed `url` as their home and current URL, keeping the rest of the object's media; the faces'
    // media bits go by ObjectImage, which the caller sends.
    struct ObjectMediaFaces { std::vector<std::string> home; std::vector<bool> auto_play; };
    std::optional<ObjectMediaFaces> object_media(const Uuid& object);
    bool set_object_media(const Uuid& object,std::vector<std::uint32_t> faces,std::uint32_t face_count,std::string url,bool auto_play);
    bool can_set_media();
    std::uint32_t mesh_capability_flags() const { return mesh_capability_flags_.load(); }
    std::uint32_t legacy_material_capability_flags() const { return legacy_material_capability_flags_.load(); }
    std::vector<Event> poll(std::size_t world_limit = SIZE_MAX);
    // Voice: the regions this session has capabilities for (the agent's and its neighbours), each with its voice
    // capabilities once they have arrived. The revision changes whenever the list does.
    struct VoiceRegion { std::uint64_t handle=0; std::shared_ptr<const VoiceCapabilities> caps; };
    std::pair<std::uint64_t,std::vector<VoiceRegion>> voice_regions();
    bool teleporting();
    // Teleports that ended with the agent arriving, within the region too (a script's included). Not the ones that failed
    // or timed out, and not walking into another region. Never goes back; it counts across logins.
    std::uint64_t teleport_arrivals();
    // While a teleport is under way: what to call where it goes ("Cedar Cove", "home"; empty when unknown).
    std::optional<std::string> teleport_status();
    // Whether a region (by handle) and the agent's parcel allow voice; true while either is not yet known.
    // parcel_channel: the agent's parcel keeps voice to itself (its own channel, by local id) rather than the region's.
    struct VoicePermission { bool region=true, parcel=true; std::optional<std::int32_t> parcel_channel; };
    VoicePermission voice_permission(std::uint64_t region);
private:
    std::map<std::uint64_t,std::uint32_t> region_flags_; // by region handle, from each RegionHandshake; guarded by mutex_
    std::map<std::uint64_t,VoiceRegion> voice_regions_; // by simulator; guarded by mutex_
    std::uint64_t voice_revision_=0;
    std::string teleport_landmark_destination(const Uuid& asset);
    std::uint64_t asset_context_revision_=0;
    std::mutex mutex_;
    std::mutex evidence_mutex_;
    std::condition_variable_any changed_;
    // Control events and world events, each with the order it was queued in; poll() merges the two by it.
    std::deque<std::pair<std::uint64_t,Event>> events_, world_events_;
    std::uint64_t event_serial_ = 0;
    std::jthread worker_;
    std::atomic_bool logout_ = false;
    std::atomic_bool hide_group_title_ = false;
    std::atomic_bool script_commands_ = false;
    rlv::Engine* rlv_ = nullptr; // main thread
    ActionGate* gate_ = nullptr; // main thread
    std::atomic_bool keep_seat_ = false, away_ = false;
    TeleportLimits teleport_limits_; // of the teleport under way
    std::string ask_teleport(const TeleportDestination&,TeleportLimits&); // why not, or nothing
    std::atomic_bool ground_sitting_ = false, ground_sit_seen_ = false;
    std::atomic<std::int64_t> ground_sit_grace_ = 0; // steady-clock ms until which a client-side guess outlives animation updates that lack a ground sit
    std::uint64_t generation_ = 0, dropped_ = 0;
    std::uint64_t login_serial_ = 0; // one per login; generation_ also counts teleports
    bool awaiting_ = false, answered_ = false, accepted_ = false, circuit_active_ = false;
    bool chat_ready_ = false;
    bool teleporting_ = false;
    std::uint64_t teleport_arrivals_ = 0;
    std::string teleport_label_;
    std::deque<CircuitCallbacks::MapRequest> map_out_;
    std::map<std::uint64_t,MapRegion> map_regions_;
    std::map<std::uint32_t,std::map<std::uint64_t,std::vector<MapItem>>> map_items_;
    std::uint64_t map_revision_=0;
    std::deque<Uuid> find_out_;
    std::map<Uuid,FriendLocation> friend_locations_;
    std::optional<TeleportDestination> teleport_out_;
    std::optional<LandmarkRequest> landmark_out_;
    std::optional<LandmarkResult> landmark_result_;
    bool landmark_busy_=false;
    std::uint32_t landmark_callback_=0;
    std::deque<OutgoingChat> chat_out_;
    std::deque<OutgoingChat> script_replies_out_; // cleared at login and logout only
    std::atomic_bool script_replies_waiting_ = false; // may hold any: the circuit takes no lock for them while RLV is off
    std::deque<LocalChat> script_commands_in_;
    std::deque<Uuid> animations_out_, animations_start_out_;
    bool stop_all_out_=false;
    std::array<std::uint16_t,32> controls_taken_{},controls_passed_{};
    bool control_release_out_=false;
    std::deque<FollowCamChange> follow_cams_in_;
    std::deque<SitResponse> sit_responses_in_;
    std::deque<Touch> touches_out_;
    std::deque<ObjectEdit> edits_out_;
    std::deque<ObjectProperties> properties_in_;
    std::deque<PropertyRequest> property_requests_out_;
    std::deque<PhysicsProperties> physics_in_;
    std::deque<TaskRequest> tasks_out_;
    std::deque<TaskReply> tasks_in_;
    std::shared_ptr<const HttpsUrl> update_script_endpoint_,update_agent_script_endpoint_,update_notecard_task_endpoint_,update_notecard_agent_endpoint_,new_file_endpoint_;
    std::shared_ptr<const HttpsUrl> update_settings_task_endpoint_,update_settings_agent_endpoint_; // UpdateSettings{Task,Agent}Inventory
    std::shared_ptr<const HttpsUrl> modify_material_endpoint_,object_media_endpoint_,parcel_properties_endpoint_,experience_info_endpoint_,find_experience_endpoint_;
    std::shared_ptr<const HttpsUrl> remote_parcel_endpoint_,land_resources_endpoint_; // the agent's region's
    std::shared_ptr<const HttpsUrl> simulator_features_endpoint_,script_definitions_endpoint_; // likewise
    ScriptInfo script_info_;std::uint64_t script_info_queries_=0;
    std::shared_ptr<const HttpsUrl> object_cost_endpoint_; // likewise
    std::shared_ptr<const HttpsUrl> create_task_item_endpoint_; // likewise
    TaskItemMade task_item_made_;std::uint64_t task_item_queries_=0;
    LandImpact land_impact_;std::uint64_t land_impact_queries_=0;
    std::shared_ptr<const EnvironmentCapabilities> environment_endpoints_; // the agent's region's
    std::vector<AgentGroup> groups_;
    AgentData agent_data_;
    std::map<Uuid,std::string> group_names_;
    std::map<Uuid,std::chrono::steady_clock::time_point> group_names_asked_;
    std::deque<Uuid> group_names_out_;
    std::optional<SeatCommand> seat_out_;
    std::chrono::steady_clock::time_point seat_out_time_{}; // a sit no circuit takes within 5 s is dropped
    std::deque<AttachmentAction> attachments_out_;
    std::deque<OutfitLinkEdit> link_edits_;
    bool hold_detached_=false;
    std::vector<Uuid> detached_in_;
    std::vector<std::pair<std::uint64_t,std::string>> link_results_;
    std::optional<std::pair<std::vector<std::string>,std::vector<std::string>>> outfit_reorder_request_;
    std::optional<bool> outfit_reorder_result_;
    bool outfit_reorder_busy_=false;
    Uuid session_agent_{};
    std::deque<CommerceCommand> commerce_out_;
    std::deque<CommerceQuote> commerce_in_;
    std::optional<std::int32_t> money_balance_;
    std::deque<MoneyTransaction> money_transactions_;
    std::optional<ParcelMusicUpdate> parcel_music_;
    std::deque<ParcelRequest> parcel_requests_out_;
    std::optional<LandArea> selection_area_; // the rectangle asked for, unless a whole parcel was
    std::shared_ptr<const ParcelDetails> hovered_parcel_;
    AboutLand about_land_; // the replies, for the parcel request_about_land() last asked about; guarded by mutex_
    std::int32_t about_land_parcel_=0;
    bool about_land_selected_=false,selection_wanted_=false;
    std::deque<ParcelAction> parcel_actions_out_;
    ParcelHighlightState parcel_highlight_;bool parcel_highlight_wanted_=false;
    std::string parcel_update_error_;
    std::map<Uuid,std::string> experience_names_;std::set<Uuid> experience_asked_;
    ExperienceSearch experience_search_;std::uint64_t experience_queries_=0;
    // Refused entry to a parcel ("Cannot enter parcel", RegionEntryAccessBlocked): ban lines show for a while. mutex_ held.
    void note_entry_refused(const Notification& item) {
        if (item.message.find("Cannot enter parcel")==item.message.npos && item.message.find("EntryAccessBlocked")==item.message.npos) return;
        if (!ban_lines_) ban_lines_.emplace();
        ban_lines_->blocked=std::chrono::steady_clock::now();ban_lines_->revision=++parcel_overlay_revision_;
    }
    std::shared_ptr<const ParcelSelection> selection_;
    std::map<std::uint64_t,std::shared_ptr<const ParcelOverlay>> parcel_overlays_; std::optional<BanLines> ban_lines_; std::uint64_t parcel_overlay_revision_=0;
    std::uint64_t selection_revision_=0;
    std::shared_ptr<const ParcelDetails> about_land_parcel(bool selected) const; // mutex_ held
    std::optional<Vec3> hover_;
    bool hover_capable_=false;
    std::uint64_t hover_revision_=0;
    std::chrono::steady_clock::time_point hover_changed_{};
    std::string hover_error_,hover_save_error_;
    std::optional<float> hover_saved_; // what the preferences hold
    struct HoverSave { std::string account; float height=0; std::chrono::steady_clock::time_point due{}; };
    std::optional<HoverSave> hover_save_; // a script's height, still to be saved; main thread
    void save_hover_height(); // writes it, without the mutex
    void load_hover_height();
    std::string attachment_notice_;
    std::deque<LocalChat> chat_in_;
    std::deque<LocalChat> typing_in_;
    std::deque<world::Sound> sound_in_;
    std::deque<bool> typing_out_;
    std::deque<DirectMessage> dm_in_,dm_out_;
    std::deque<GroupChatEvent> group_chat_in_;
    std::deque<GroupChatCommand> group_chat_out_;
    std::deque<GroupChatRequest> group_chat_http_;
    std::set<Uuid> muted_groups_;
    bool group_chat_muted(const GroupChatEvent& event); // mutex_ held; leaves the chat when it has to
    std::shared_ptr<const HttpsUrl> group_chat_endpoint_;
    void clear_group_chat() {group_chat_in_.clear();group_chat_out_.clear();group_chat_http_.clear();group_chat_endpoint_.reset();} // mutex_ held
    void group_chat_arrived(GroupChatEvent event); // mutex_ held
    std::deque<Notification> notifications_in_;
    std::deque<NotificationResponse> notifications_out_, notification_http_out_;
    bool notification_accept_cap_=false, notification_decline_cap_=false, friendship_accept_cap_=false, friendship_decline_cap_=false, experience_cap_=false;
    std::deque<std::pair<std::uint64_t,bool>> notification_results_;
    std::deque<Uuid> groups_out_;
    std::deque<GroupSetting> group_settings_out_;
    std::optional<std::uint32_t> group_limit_,texture_cost_,large_texture_cost_;
    bool agent_data_wanted_=false; // a join or leave went through: ask for the group list and active group again
    std::deque<GroupRequest> group_requests_out_;
    std::deque<GroupReply> group_replies_in_;
    std::shared_ptr<const HttpsUrl> group_members_endpoint_;
    std::deque<GroupProfileImage> groups_in_;
    std::deque<Uuid> profiles_out_;
    std::deque<AvatarProfileImage> profiles_in_;
    std::deque<std::pair<Uuid,Uuid>> picks_out_;
    std::deque<PickEdit> pick_edits_out_;
    std::shared_ptr<const HttpsUrl> profile_endpoint_;
    std::deque<AvatarPick> picks_in_;
    std::string session_name_;
    std::shared_ptr<Inventory> inventory_;
    std::shared_ptr<world::ObjectCache> object_cache_;
    std::shared_ptr<AvatarNames> avatar_names_;
    FriendsSnapshot friends_;
    ActiveGestures gestures_;
    std::deque<std::pair<Uuid,Vec3>> sounds_out_;
    std::vector<std::pair<Uuid,Uuid>> gestures_on_out_;
    std::vector<Uuid> gestures_off_out_;
    std::deque<Uuid> friend_presence_out_;
    std::deque<std::pair<Uuid,std::int32_t>> friend_rights_out_;
    std::deque<Uuid> unfriend_out_;
    BlockList blocks_;                  // guarded by mutex_
    std::deque<BlockEdit> block_out_;
    std::vector<BlockEdit> block_early_; // edits made before the list arrived, applied again over it
    unsigned block_requests_=0;
    bool blocks_text(const Uuid& source,std::string_view name={}) const; // mutex_ held
    bool blocks_notification(const Notification&) const; // mutex_ held
    std::optional<std::pair<Uuid,std::string>> avatar_search_out_;
    AvatarSearch avatar_search_;
    std::deque<DirectoryQuery> directory_out_;
    std::array<DirectorySearch,directory_kinds> directory_;
    std::uint64_t directory_revision_=0;
    std::deque<DirectoryDetailRequest> directory_details_out_;
    std::deque<DirectoryDetail> directory_details_in_;
    std::set<Uuid> directory_parcels_; // parcels whose ParcelInfoReply goes to Search
    void directory_arrived(DirectoryReply); // mutex_ held
    void reset_directory();                 // mutex_ held
    std::string answer_token_;
    std::optional<CameraView> camera_;
    std::optional<AgentInput> input_;
    std::chrono::steady_clock::time_point input_observed_{};
    std::atomic<std::chrono::steady_clock::duration::rep> last_packet_ticks_=0;
    std::optional<AgentInput> agent_input(std::chrono::steady_clock::time_point);
    std::shared_ptr<const MeshEndpoint> mesh_endpoint_;
    std::shared_ptr<const MeshEndpoint> texture_endpoint_;
    std::shared_ptr<const HttpsUrl> legacy_material_endpoint_;
    // By region handle, for every region whose capabilities have arrived; null where it has none.
    std::map<std::uint64_t,std::shared_ptr<const HttpsUrl>> legacy_material_regions_;
    std::shared_ptr<const MeshEndpoint> appearance_endpoint_;
    Uuid appearance_context_{};
    unsigned appearance_service_flags_ = 0;
    std::stop_source asset_stop_;
    std::atomic_uint32_t mesh_capability_flags_ = 0;
    std::atomic_uint32_t legacy_material_capability_flags_ = 0;
    std::ofstream evidence_;
    HttpTransport transport_;
    std::function<bool(LoginInput&)> device_identifiers_;
    std::function<std::string(std::string_view)> mfa_load_;std::function<void(std::string_view,std::string_view)> mfa_save_;
    std::size_t evidence_bytes_ = 0;
    std::filesystem::path disconnect_log_;
    std::chrono::steady_clock::time_point started_;
    enum class AssetKind { mesh, texture, material, animation, settings, sound, landmark, gesture, bodypart, clothing };
    struct ParcelLookup { Uuid asset{}; Vec3 position{}; };
    std::deque<Uuid> landmark_info_out_, parcel_info_out_;
    struct PlaceRequest { Uuid key{}; std::string region; Vec3 position{}; std::uint64_t handle=0; };
    std::deque<std::string> place_names_out_;       // regions to ask the map about
    std::vector<PlaceRequest> place_pending_;       // waiting for the map's answer
    std::deque<PlaceRequest> place_handles_;        // handle known: ask for the parcel
    std::map<Uuid,ParcelLookup> parcel_lookups_;
    std::deque<LandmarkInfo> landmark_info_in_;
    // A wearable save: the request, its result, and the upload and item creation it waits on from the circuit.
    std::optional<WearableSave> wearable_save_out_;
    std::optional<WearableSaveResult> wearable_save_result_;
    bool wearable_save_busy_=false;
    std::optional<WearableCreate> wearable_new_out_;
    std::optional<WearableSaveResult> wearable_new_result_;
    bool wearable_new_busy_=false;
    std::optional<AssetUpload> asset_upload_out_;
    std::optional<std::pair<Uuid,std::optional<Uuid>>> asset_upload_in_; // transaction, stored asset
    std::optional<InventoryCreate> wearable_create_out_;
    std::uint32_t wearable_create_serial_=0,wearable_create_pending_=0;
    std::optional<Uuid> wearable_created_;
    void wearable_item_created(const InventoryUpdate&);
    std::shared_ptr<const environment::RegionEnvironment> region_environment_,parcel_environment_;
    std::string region_environment_source_;
    std::uint64_t region_environment_revision_=0;
    // The agent's region's owner and whether the agent manages its estate, from its RegionHandshake; mutex_ held.
    struct RegionRights { Uuid owner{}; bool manager=false; };
    std::optional<RegionRights> region_rights_;
    // ExtEnvironment changes: results by ticket until environment_change_result takes them (About Land's go to
    // parcel_update_error_ instead). environment_refresh_ is set by run() while its environment worker lives and asks
    // it for the region's and parcel's environment again. All guarded by mutex_.
    std::map<std::uint64_t,std::string> environment_results_;
    std::uint64_t environment_tickets_=0;
    std::function<void()> environment_refresh_;
    std::uint64_t queue_environment_change(EnvironmentChange change,bool about_land);
    HttpResult asset_range(const Uuid& id, std::uint64_t offset, std::size_t length, std::stop_token stop, AssetKind kind);
    bool emit(Event event, std::stop_token stop = {});
    void run(std::stop_token stop, LoginInput input, std::uint64_t generation);
    // The Texture tab's HTTP edits (RenderMaterials, ModifyMaterialParams, ObjectMedia), run in order on a thread of their
    // own (started on first use, stopped first on destruction); object_media_ is what ObjectMedia last said, by object.
    bool object_job(std::function<void(std::stop_token)> job);
    void read_object_media(const Uuid& object,std::stop_token stop);
    std::mutex object_job_mutex_;
    std::condition_variable_any object_job_changed_;
    std::deque<std::function<void(std::stop_token)>> object_jobs_;
    std::map<Uuid,std::optional<ObjectMediaFaces>> object_media_;
    std::jthread object_job_thread_;
};

}
