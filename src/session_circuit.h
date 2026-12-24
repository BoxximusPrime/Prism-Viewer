#pragma once

#include "replay.h"
#include "session_messages.h"
#include "session_directory.h"
#include "world_protocol.h"
#include "material.h"
#include "avatar_protocol.h"
#include "session_teleport.h"
#include "session_touch.h"
#include "object_cache.h"
#include "task_inventory.h"
#include "block_list.h"
#include "group_chat.h"
#include <atomic>
#include <functional>
#include <deque>
#include <stop_token>
#include <variant>

namespace prism::session {

struct Traffic {
    std::uint64_t packets_in = 0, packets_out = 0, malformed = 0, retries = 0;
    std::uint64_t terrain_patches = 0, object_messages = 0, removed_objects = 0, logout_replies = 0, material_overrides = 0, avatar_appearances = 0, avatar_animations = 0, object_animations = 0;
    std::uint64_t object_cache_hits = 0, object_cache_misses = 0;
    unsigned attachment_requests=0,attachment_existing=0,attachment_unidentified=0;
    unsigned attachment_retried=0,attachment_missing=0; // asked for a second time; given up on
    unsigned attachment_twins=0,attachment_detached=0;  // second objects from one item taken off; detaches told to the session
    unsigned entry_flags=0; // circuit acknowledged, region handshake, movement complete
    std::size_t region_packet_bytes=0, region_rejected_at=0;
    // Objects the simulator has named that are still being asked for, objects it has described, and
    // the source line that ended the circuit with CircuitResult::protocol (0 if none did).
    std::uint32_t pending_misses=0, known_objects=0, protocol_site=0;
};
struct SimulatorLeft {};
struct RemovedObject { std::uint32_t local_id = 0; };
using WorldEvent = std::variant<Region,Movement,prism::TerrainPatch,RemovedObject,world::FullObject,world::Motion,material::OverrideUpdate,material::TerrainOverrides,avatar::Appearance,avatar::Animations,avatar::LookAt,SimulatorLeft>;
struct CircuitCallbacks {
    std::function<void(WorldEvent,std::uint32_t)> world;
    // How many more world events the receiver takes before they start to queue. When set, object cache hits are
    // replayed at this pace instead of all at once.
    std::function<std::size_t()> world_room;
    std::function<bool()> primary;
    std::function<bool()> crossing_requested;
    std::function<bool()> accept_crossing;
    std::function<void()> entered;
    std::function<void()> logging_out;
    // The primary simulator sent KickUser; the argument is its reason text (may be empty).
    std::function<void(std::string)> kicked;
    std::function<void(const Traffic&)> counters;
    std::function<std::optional<CameraView>()> camera;
    std::function<std::optional<AgentInput>()> input;
    std::function<bool()> hide_group_title;
    std::function<std::optional<Uuid>()> outgoing_animation_stop;
    std::function<std::optional<Uuid>()> outgoing_animation_start;
    std::function<bool()> outgoing_stop_all;
    std::function<std::optional<Touch>()> outgoing_touch;
    // The seat command for a circuit (its region handle, whether it is the agent's): a sit on a prim goes to the prim's
    // region, ground sits and stands to the agent's.
    std::function<std::optional<SeatCommand>(std::uint64_t,bool primary,bool ready)> outgoing_seat; // ready: no sit is being answered
    std::function<std::optional<CommerceCommand>()> outgoing_commerce;
    std::function<std::optional<ObjectEdit>()> outgoing_edit;
    // Area Search's property requests for the circuit's region (by handle).
    std::function<std::optional<PropertyRequest>(std::uint64_t)> outgoing_properties;
    // ObjectProperties for selected prims, group names asked for and answered.
    std::function<void(std::vector<ObjectProperties>)> incoming_properties;
    // The Build window's Contents tab: requests about a prim's inventory and scripts, and what comes back.
    std::function<std::optional<TaskRequest>()> outgoing_task;
    std::function<void(TaskReply)> incoming_task;
    std::function<std::vector<Uuid>()> outgoing_group_names;
    std::function<void(std::vector<std::pair<Uuid,std::string>>)> incoming_group_names;
    std::function<std::vector<Uuid>()> outgoing_avatar_names;
    std::function<void(std::vector<LegacyName>)> incoming_avatar_names;
    std::function<void(AgentData)> incoming_agent_data;
    std::function<void(CommerceQuote)> incoming_commerce;
    std::function<void(std::uint64_t,ParcelOverlayChunk)> incoming_parcel_overlay; // any simulator's, by its region handle
    std::function<void(std::int32_t)> money_balance;
    std::function<void(MoneyTransaction)> money_transaction;
    std::function<void()> received;
    std::function<std::deque<material::OverrideUpdate>()> material_overrides;
    std::function<std::optional<std::vector<AttachmentItem>>()> outfit_attachments;
    // The login pass over that list has settled every item: on the avatar, taken off by the person, or given up on.
    std::function<void()> outfit_restored;
    std::function<std::optional<AttachmentAction>()> outgoing_attachment;
    std::function<void(AttachmentAction)> attachment_confirmed;
    std::function<void()> attachment_failed;
    // Attachments the simulator took off the agent's avatar (asked for here or by a script), by inventory item.
    std::function<void(std::vector<Uuid>)> attachments_detached;
    std::function<std::optional<OutgoingChat>()> outgoing_chat;
    // RLV's answers to scripts: chat with a queue of its own, which outlives a teleport.
    std::function<std::optional<OutgoingChat>()> outgoing_script_reply;
    std::function<void(LocalChat)> incoming_chat;
    std::function<std::optional<bool>()> outgoing_typing;
    std::function<void(LocalChat)> incoming_typing;
    // SoundTrigger, AttachedSound and AttachedSoundGainChange, from every simulator.
    std::function<void(world::Sound)> incoming_sound;
    // A sound the agent plays (a gesture's): sound and place in the agent's region.
    std::function<std::optional<std::pair<Uuid,Vec3>>()> outgoing_sound;
    // Gestures activated (item, asset) and deactivated, for ActivateGestures and DeactivateGestures.
    std::function<std::optional<std::pair<std::vector<std::pair<Uuid,Uuid>>,std::vector<Uuid>>>()> outgoing_gestures;
    std::function<std::optional<DirectMessage>()> outgoing_dm;
    std::function<void(DirectMessage)> incoming_dm;
    std::function<std::optional<GroupChatCommand>()> outgoing_group_chat;
    std::function<void(GroupChatEvent)> incoming_group_chat;
    std::function<void(Notification)> incoming_notification;
    std::function<std::optional<NotificationResponse>()> outgoing_notification;
    std::function<void(std::uint64_t,bool)> notification_sent;
    std::string notification_sender_name;
    std::function<std::optional<Uuid>()> outgoing_group_profile;
    std::function<std::optional<GroupSetting>()> outgoing_group_setting;
    std::function<bool()> outgoing_agent_data; // true: send an AgentDataUpdateRequest
    std::function<std::optional<GroupRequest>()> outgoing_group_request;
    std::function<void(GroupReply)> incoming_group_reply;
    std::function<std::optional<std::string>()> outgoing_region_name;      // a region to look up by name (place details)
    std::function<void(const std::vector<MapRegion>&)> incoming_regions;   // every map block reply
    struct MapRequest { bool items=false; std::uint32_t type=0; std::uint64_t handle=0; std::uint16_t min_x=0,max_x=0,min_y=0,max_y=0; std::string name; }; // name: a MapNameRequest
    std::function<std::optional<MapRequest>()> outgoing_map;               // the world map's block and item requests
    std::function<void(MapItems)> incoming_map_items;
    std::function<std::optional<Uuid>()> outgoing_find_agent;              // a friend to find on the map (FindAgent)
    std::function<void(AgentFound)> incoming_find_agent;
    std::function<void(bool)> self_ground_sitting; // whether the simulator says the avatar sits on the ground
    // Scripted controls and camera from the agent's simulator: llTakeControls, llSetCameraParams, a seat's camera offsets,
    // and Release Keys (true: send ForceScriptControlRelease).
    std::function<void(std::vector<ScriptControlChange>)> incoming_script_controls;
    std::function<void(FollowCamChange)> incoming_follow_cam;
    std::function<void(SitResponse)> incoming_sit_response;
    std::function<bool()> outgoing_control_release;
    std::function<void(GroupProfileImage)> incoming_group_profile;
    std::function<std::optional<Uuid>()> outgoing_profile;
    std::function<void(AvatarProfileImage)> incoming_profile;
    std::function<std::optional<std::pair<Uuid,Uuid>>()> outgoing_pick;
    std::function<std::optional<PickEdit>()> outgoing_pick_edit;
    std::function<void(AvatarPick)> incoming_pick;
    std::function<std::optional<Uuid>()> outgoing_parcel_info;
    std::function<void(ParcelInfo)> incoming_parcel_info;
    // About Land's requests about the agent's parcel and estate, and their replies.
    std::function<std::optional<ParcelRequest>()> outgoing_parcel_request;
    std::function<void(ParcelReply)> incoming_parcel_reply;
    std::function<std::optional<ParcelAction>()> outgoing_parcel_action; // its changes to the parcel
    std::function<void(FriendPresence)> friend_presence;
    std::function<std::optional<Uuid>()> outgoing_friend_presence;
    std::function<std::optional<std::pair<Uuid,std::int32_t>>()> outgoing_friend_rights;
    std::function<void(UserRights)> friend_rights;
    std::function<std::optional<Uuid>()> outgoing_unfriend;
    std::function<void(Uuid)> unfriended;
    // The block list (block_list.h): its request and edits, and the list once it arrives (nothing when its download failed).
    std::function<std::optional<BlockEdit>()> outgoing_block;
    std::function<void(std::optional<std::vector<BlockEntry>>)> block_list;
    std::function<std::optional<std::pair<Uuid,std::string>>()> outgoing_avatar_search;
    std::function<void(AvatarPickerReply)> avatar_search_reply;
    // Search: directory queries and the replies to them, and requests for a result's details.
    std::function<std::optional<DirectoryQuery>()> outgoing_directory_query;
    std::function<void(DirectoryReply)> directory_reply;
    std::function<std::optional<DirectoryDetailRequest>()> outgoing_directory_detail;
    std::function<void(DirectoryDetail)> incoming_directory_detail; // events and classifieds; places come as ParcelInfo
    std::function<std::optional<LandmarkRequest>()> outgoing_landmark;
    std::function<void(const LandmarkRequest&,bool)> landmark_result;
    std::function<void(const InventoryUpdate&)> inventory_updated;
    std::function<std::optional<InventoryMove>()> outgoing_inventory_move;
    std::function<void(bool)> inventory_move_sent;
    std::function<std::optional<InventoryRequest>()> outgoing_inventory_request;
    // An asset to upload (one at a time, on the agent's region), and its result: the stored asset's id, or nothing
    // when the simulator refused it, the Xfer was aborted or a minute passed.
    std::function<std::optional<AssetUpload>()> outgoing_asset_upload;
    std::function<void(const AssetUpload&,std::optional<Uuid>)> asset_uploaded;
    std::function<std::optional<TeleportDestination>()> outgoing_teleport;
    // Why the teleport under way may not go to a region (0: not known yet, or a landmark's or an offer's); empty when it may.
    std::function<std::string(std::uint64_t handle,const Vec3& position)> teleport_refused;
    std::function<bool()> away; // the agent is shown as away
    std::function<bool()> keep_seat; // Stop Animations does not stand the avatar up
    std::function<std::optional<TeleportFinish>()> teleport_finish;
    // A TeleportFailed reason that arrived on the event queue.
    std::function<std::optional<std::string>()> teleport_failed;
    std::function<void(TeleportFinish)> handoff;
    std::function<void(std::string)> teleport_result;
    // Optional persistent object cache shared by all circuits of a session.
    std::shared_ptr<world::ObjectCache> object_cache;
};
struct CircuitTiming {
    std::chrono::milliseconds entry_timeout{30000}, idle_timeout{30000}, logout_timeout{5000};
    std::chrono::milliseconds lookup_timeout{10000}, teleport_timeout{60000};
};
enum class CircuitResult { cancelled, logged_out, disconnected, simulator_disabled, network, timeout, protocol, teleported };

CircuitResult run_circuit(const CircuitIdentity& identity, std::string_view address, std::uint16_t port,
                          std::stop_token stop, const std::atomic_bool& logout, const CircuitCallbacks& callbacks,
                          CircuitTiming timing = {});

struct SimulatorNotice {
    enum class Kind { enable, seed, cross } kind;
    TeleportFinish endpoint;
    std::uint64_t source=0;
};
std::optional<SimulatorNotice> read_simulator_notice(std::string_view,const Value&,const CircuitIdentity&);
struct SimulatorCallbacks {
    std::function<std::deque<SimulatorNotice>()> notices;
    std::function<void(std::uint64_t,const TeleportFinish&)> seed;
    std::function<void(std::uint64_t)> left;
    std::function<void(std::uint64_t)> promoted;
    std::function<void(WorldEvent,std::uint32_t,std::optional<std::uint64_t>,bool)> world;
    std::function<std::deque<material::OverrideUpdate>(std::uint64_t)> overrides;
    // The agent's circuit ended without a logout or teleport: what the socket and every circuit last saw, for the failure record.
    std::function<void(std::string)> ended;
};
CircuitResult run_simulators(const CircuitIdentity&,std::string_view,std::uint16_t,std::stop_token,
                            const std::atomic_bool&,const CircuitCallbacks&,const SimulatorCallbacks&,
                            CircuitTiming timing = {});

}
