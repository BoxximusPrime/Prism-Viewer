#pragma once

#include "session_packet.h"
#include "view_distance.h"
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace prism::session {

using Uuid = std::array<std::uint8_t,16>;
std::optional<Uuid> parse_uuid(std::string_view text);

struct CircuitIdentity {
    Uuid agent{}, session{};
    std::uint32_t circuit = 0;
};
enum class CommerceKind { properties, prices, pay, buy, pay_avatar }; // pay_avatar: L$ to a person (object.id), as a gift
struct CommerceObject {
    std::uint64_t region=0;
    std::uint32_t local=0;
    Uuid id{};
    bool operator==(const CommerceObject&) const = default;
};
struct SeatCommand {
    CommerceObject target; // unused when `ground` is set
    bool stand=false;
    bool ground=false;     // sit on the ground where the avatar is (or, with `stand`, stand from it)
    bool forced=false;     // a script asked (RLV): it waits for a sit under way to be answered, and later restrictions leave it
};
inline constexpr std::uint8_t click_buy=2,click_pay=3;
struct CommerceTarget {
    CommerceObject part,root;
    std::uint8_t click_action=0;
    std::uint8_t part_click=0; // the part's own click action, without the root's in its place
    bool takes_money=false;
    bool operator==(const CommerceTarget&) const = default;
};
struct CommerceCommand {
    CommerceKind kind=CommerceKind::properties;
    CommerceObject object;
    std::int32_t amount=0;
    std::uint8_t sale_type=0;
    Uuid folder{};
    std::string name;
};
struct CommerceQuote {
    CommerceKind kind=CommerceKind::properties;
    std::uint64_t region=0;
    Uuid id{},owner{},group{};
    std::uint32_t owner_permissions=0,next_permissions=0;
    std::uint8_t sale_type=0;
    std::int32_t amount=0;
    std::array<std::int32_t,4> buttons{};
    std::string name;
};
std::optional<Packet> object_commerce(const CircuitIdentity&,const CommerceCommand&);
using Vec3 = std::array<float,3>;
// Build mode. MultipleObjectUpdate's Type bits; values are those of the object as the simulator
// stores it (a linkset root: region coordinates; with update_linked the whole linkset follows).
inline constexpr std::uint8_t update_position=0x1,update_rotation=0x2,update_scale=0x4,update_linked=0x8,update_uniform=0x10;
// ObjectAdd: a new prim, with its shape as the simulator stores it (world_protocol.h Shape), placed
// where the simulator's ray from ray_start to ray_end meets ray_target (or, bypassing that, at ray_end).
inline constexpr std::uint32_t create_selected_flag=0x2;
struct ObjectCreate {
    std::uint8_t pcode=9,material=3,state=0; // volume, wood
    std::uint32_t flags=create_selected_flag;
    std::uint8_t path_curve=0x10,profile_curve=0x01; // line, square
    std::uint16_t path_begin=0,path_end=0;
    std::uint8_t path_scale_x=100,path_scale_y=100,path_shear_x=0,path_shear_y=0;
    std::int8_t path_twist=0,path_twist_begin=0,path_radius_offset=0,path_taper_x=0,path_taper_y=0;
    std::uint8_t path_revolutions=0;
    std::int8_t path_skew=0;
    std::uint16_t profile_begin=0,profile_end=0,profile_hollow=0;
    bool bypass_raycast=false;
    Vec3 ray_start{},ray_end{};
    Uuid ray_target{};
    Vec3 scale{.5f,.5f,.5f};
    std::array<float,4> rotation{0,0,0,1};
};
struct Value;
// What the simulator says about a selected prim (ObjectProperties); a linkset root's describe the linkset.
struct ObjectProperties {
    Uuid id{},creator{},owner{},group{},last_owner{};
    std::uint64_t created=0; // microseconds since 1970
    std::uint32_t base_mask=0,owner_mask=0,group_mask=0,everyone_mask=0,next_owner_mask=0;
    std::int32_t ownership_cost=0,sale_price=0;
    std::uint8_t sale_type=0; // 0 not for sale, 1 original, 2 copy, 3 contents
    std::string name,description;
    bool operator==(const ObjectProperties&) const = default;
};
std::vector<ObjectProperties> read_object_properties(const Packet&);
// Permission bits within a mask, and which of an object's masks a change addresses.
inline constexpr std::uint32_t permission_transfer=0x2000,permission_modify=0x4000,permission_copy=0x8000,permission_move=0x80000;
inline constexpr std::uint8_t mask_owner=0x2,mask_group=0x4,mask_everyone=0x8,mask_next_owner=0x10;
inline constexpr std::uint8_t sale_not=0,sale_original=1,sale_copy=2,sale_contents=3;
inline constexpr std::uint8_t click_touch=0,click_sit=1,click_buy_object=2,click_pay_object=3,click_open=4,click_zoom=7,click_none=8,click_ignore=9;
// A prim's shape as ObjectShape carries it: the wire values, so what a prim reports can be sent back unchanged.
struct PrimShape {
    std::uint8_t path_curve=0x10,profile_curve=0x01;
    std::uint16_t path_begin=0,path_end=0,profile_begin=0,profile_end=0,hollow=0;
    std::uint8_t path_scale_x=100,path_scale_y=100,path_shear_x=0,path_shear_y=0,revolutions=0;
    std::int8_t twist=0,twist_begin=0,radius_offset=0,taper_x=0,taper_y=0,skew=0;
    bool operator==(const PrimShape&) const = default;
};
// Physics shape type (0 prim, 1 none, 2 convex hull) and the values the simulator keeps with it.
struct PhysicsParams {
    std::uint8_t shape_type=0;
    float density=1000,friction=.6f,restitution=.5f,gravity=1;
    bool operator==(const PhysicsParams&) const = default;
};
// ObjectPhysicsProperties, which the simulator sends (on the event queue) for prims the agent selects.
struct PhysicsProperties {std::uint32_t local=0;PhysicsParams params;};
std::vector<PhysicsProperties> read_physics_properties(const Value& body);
// Extra-parameter types of ObjectExtraParams.
inline constexpr std::uint16_t param_flexible=0x10,param_light=0x20,param_sculpt=0x30,param_projector=0x40,param_animated_mesh=0x70,param_probe=0x90;
// A change to what the General, Object and Features tabs show. Names and descriptions, permissions, sale, group,
// shape and extra parameters apply to the root prim; a click action applies to every prim in the linkset; flags,
// material and physics apply to the prim the edit names (one edit per prim of the linkset).
struct PropertyChange {
    enum class Field : std::uint8_t { name, description, permissions, sale, click_action, group, deed, search,
                                      shape, extra_param, flags, material, texture_entry } field=Field::name;
    std::string text;                 // name, description
    std::uint8_t mask_field=0;        // permissions: the mask changed (mask_group...), and whether `mask` is set or cleared
    bool set=false;
    std::uint32_t mask=0;
    std::uint8_t sale_type=0;std::int32_t price=0;
    std::uint8_t click_action=0;
    Uuid group{};                     // group (null for none) and deed
    bool include=false;               // search
    PrimShape shape;                  // shape
    std::uint16_t param_type=0;       // extra_param: one of param_*; in_use false switches it off
    bool in_use=false;
    std::vector<std::uint8_t> param_data;
    bool physical=false,temporary=false,phantom=false; // flags: all three are sent, with physics when given
    std::optional<PhysicsParams> physics;
    std::uint8_t material=0;          // material
    std::vector<std::uint8_t> texture_entry; // texture_entry: a prim's whole texture entry, as encode_texture_entry gives it
};
// UUIDNameRequest and its reply: legacy first and last names, for people the display-name service does not resolve.
struct LegacyName {Uuid id{};std::string first,last;};
Packet avatar_name_request(std::span<const Uuid> people);
std::vector<LegacyName> read_avatar_names(const Packet&);
// UUIDGroupNameRequest and its reply.
Packet group_name_request(std::span<const Uuid> groups);
std::vector<std::pair<Uuid,std::string>> read_group_names(const Packet&);
// One group the agent belongs to, from AgentGroupDataUpdate.
struct AgentGroup {Uuid id{},insignia{};std::string name;std::uint64_t powers=0;std::int64_t contribution=0;bool accept_notices=true,list_in_profile=true;bool operator==(const AgentGroup&) const = default;};
inline constexpr std::uint64_t group_power_deed=1ull<<36,group_power_manipulate=1ull<<38,group_power_set_sale=1ull<<39;
std::optional<std::vector<AgentGroup>> read_agent_groups(const Value& body);
// AgentDataUpdate: the agent's active group (null for none; `known` once one has arrived) and the title shown in it. AgentDataUpdateRequest asks for one.
struct AgentData {Uuid active_group{};std::string title,group_name;std::uint64_t powers=0;bool known=false;};
std::optional<AgentData> read_agent_data(const Packet&,const CircuitIdentity&);
Packet agent_data_request(const CircuitIdentity&);
// DeRezObject destinations (EDeRezDestination) for ObjectEdit::Kind::remove.
inline constexpr std::uint8_t derez_take_copy=1,derez_take=4,derez_trash=6;
struct ObjectEdit {
    // remove takes a linkset out of the world into `folder` (the agent's Trash); create adds `create`
    // in object.region (the object's local and id are unused); property applies `property` to the linkset.
    // link joins the linksets whose roots are `locals` (the first becomes the root); delink separates each prim in
    // `locals` from its linkset. `object` is then the first of them, which must be in the agent's region.
    // duplicate copies the linksets whose roots are `locals` (`object` the first), `position` metres away along the
    // region's axes, the copies in `group`; with create_selected_flag in `flags` they come back selected.
    // duplicate_ray copies them where the ray in `create` meets the world (the Create tool's Copy selection), not
    // selected; `copy_centers` puts each copy's centre on that point rather than its side against the surface, and
    // `copy_rotates` turns it to the surface.
    enum class Kind { select, deselect, transform, remove, create, property, link, delink, duplicate, duplicate_ray } kind=Kind::transform;
    CommerceObject object;
    std::vector<std::uint32_t> locals;
    std::uint32_t flags=0;
    Uuid group{};
    Uuid folder{};
    std::uint8_t destination=derez_trash; // remove: derez_take or derez_take_copy take it into `folder` instead
    ObjectCreate create;
    PropertyChange property;
    std::uint8_t type=0;
    Vec3 position{},scale{1,1,1};
    std::array<float,4> rotation{0,0,0,1};
    bool copy_centers=false,copy_rotates=false;
};
bool valid(const ObjectEdit&);
std::optional<Packet> object_transform(const CircuitIdentity&,const ObjectEdit&);
// Area Search: linkset roots in one region to learn the properties of. Each is selected, which has the simulator send its
// ObjectProperties, and let go again at once unless it is in `keep` (the person has it selected themselves).
struct PropertyRequest {std::uint64_t region=0;std::vector<std::uint32_t> roots,keep;};
std::optional<Packet> object_selection(const CircuitIdentity&,std::span<const std::uint32_t> locals,bool select);
std::optional<Packet> object_add(const CircuitIdentity&,const ObjectCreate&);
// The message for a property change, addressed to `locals` (the root, or every prim for a click action).
std::optional<Packet> object_property(const CircuitIdentity&,const ObjectEdit&,std::span<const std::uint32_t> locals);
// ObjectLink (Low 115) and ObjectDelink (Low 116).
std::optional<Packet> object_link(const CircuitIdentity&,std::span<const std::uint32_t> locals,bool link);
// ObjectDuplicate (Low 90): copies of the linksets whose roots are `locals`.
std::optional<Packet> object_duplicate(const CircuitIdentity&,const Uuid& group,const Vec3& offset,std::uint32_t flags,std::span<const std::uint32_t> locals);
// ObjectDuplicateOnRay (Low 91): copies of the linksets whose roots are `edit.locals`, set down where the ray meets the world.
std::optional<Packet> object_duplicate_on_ray(const CircuitIdentity&,const ObjectEdit&);
// DeRezObject: linkset roots out of the world into one of the agent's folders. Destinations (the reference viewer's
// EDeRezDestination, derez_* above ObjectEdit): Take Copy leaves the object and copies it, Take moves it, Trash deletes it.
std::optional<Packet> object_derez(const CircuitIdentity&,std::span<const std::uint32_t> roots,std::uint8_t destination,const Uuid& folder,const Uuid& transaction);
std::optional<Packet> object_trash(const CircuitIdentity&,std::span<const std::uint32_t> roots,const Uuid& trash,const Uuid& transaction);
std::optional<CommerceQuote> read_commerce_quote(const Packet&,std::uint64_t region);
struct CameraView {
    Vec3 position{}, at{1,0,0}, left{0,1,0}, up{0,0,1};
    float draw_distance=default_draw_distance;
};
inline constexpr std::uint32_t control_forward=0x1;
inline constexpr std::uint32_t control_up=0x10,control_down=0x20,control_fast_up=0x1000;
inline constexpr std::uint32_t control_finish_animation=0x8000;
inline constexpr std::uint32_t control_stand_up=0x10000,control_sit_on_ground=0x20000;
inline constexpr std::uint32_t control_fly=0x2000,control_stop=0x4000;
inline constexpr std::uint32_t control_fast_forward=0x400;
// Set while the body turns in place (the reference viewer's AGENT_CONTROL_TURN_LEFT/RIGHT): the simulator plays its turn
// animations, and an animation overrider its turn overrides, only then.
inline constexpr std::uint32_t control_turn_left=0x2000000,control_turn_right=0x4000000;
inline constexpr std::uint32_t control_away=0x8000000; // AGENT_CONTROL_AWAY: others and scripts see the agent as away
// Sent only while a script holds controls (llTakeControls), as the reference viewer's keys: back, slide left and right,
// and the turn keys (CONTROL_ROT_LEFT/RIGHT). Otherwise every walk is forward along the sent body rotation.
inline constexpr std::uint32_t control_back=0x2,control_left=0x4,control_right=0x8,control_yaw_left=0x100,control_yaw_right=0x200;
// AGENT_CONTROL_MOUSELOOK while the view is in mouselook (scripts see AGENT_MOUSELOOK), and the left button held there
// (AGENT_CONTROL_ML_LBUTTON_DOWN, a script's CONTROL_ML_LBUTTON).
inline constexpr std::uint32_t control_mouselook=0x40000,control_ml_lbutton_down=0x40000000;
inline constexpr std::uint32_t movement_controls=control_forward|control_back|control_left|control_right|control_up|control_down|control_fast_up|
    control_yaw_left|control_yaw_right|control_fly|control_stop|control_fast_forward|control_turn_left|control_turn_right;
// The controls llTakeControls asks for in a script's movement keys (CONTROL_FWD .. CONTROL_ROT_RIGHT).
inline constexpr std::uint32_t script_movement_controls=control_forward|control_back|control_left|control_right|control_up|control_down|control_yaw_left|control_yaw_right;
// ScriptControlChange (Low 189): a script took or released controls; `pass` is llTakeControls' pass_on.
struct ScriptControlChange { bool take=false,pass=false; std::uint32_t controls=0; };
std::optional<std::vector<ScriptControlChange>> read_script_control_change(const Packet&);
// ForceScriptControlRelease (Low 192): the reference viewer's Release Keys.
Packet release_script_controls(const CircuitIdentity&);
// SetFollowCamProperties (Low 159, llSetCameraParams) and ClearFollowCamProperties (Low 160, llClearCameraParams).
// Properties are (CAMERA_* rule, value) pairs; vectors come as their components.
struct FollowCamChange { Uuid source{}; bool clear=false; std::vector<std::pair<std::int32_t,float>> properties; };
std::optional<FollowCamChange> read_follow_cam(const Packet&);
// AvatarSitResponse (High 21): the prim sat on and the camera its llSetCameraEyeOffset/llSetCameraAtOffset ask for, in
// that prim's frame.
struct SitResponse { Uuid object{}; Vec3 eye{},at{}; bool mouselook=false; };
std::optional<SitResponse> read_sit_response(const Packet&);
struct AgentInput {
    CameraView camera;
    std::array<float,4> body_rotation{0,0,0,1};
    std::uint32_t controls=0;
    bool running=false;
    bool hide_title=false; // AgentUpdate's hide-title flag: others see no group title over this avatar
};
inline Vec3 region_offset(std::uint64_t region,std::uint64_t origin) {
    return {float(std::int64_t(region>>32)-std::int64_t(origin>>32)),
            float(std::int64_t(std::uint32_t(region))-std::int64_t(std::uint32_t(origin))),0};
}
struct Movement {
    Vec3 position{}, look_at{};
    std::uint64_t region_handle = 0;
    Uuid agent{};
    bool crossing = false;
};
struct TerrainSettings {
    std::array<Uuid,4> textures{};
    std::array<float,4> start_height{20,20,20,20}, height_range{60,60,60,60};
    bool operator==(const TerrainSettings&) const = default;
};
bool valid_terrain(const TerrainSettings&);
struct Region {
    std::string name;
    Uuid id{};
    float water_height = 0;
    bool water_height_known = true; // Older replays did not record the simulator level.
    TerrainSettings terrain;
    std::optional<std::uint32_t> flags; // RegionFlags; voice is allowed with region_allow_voice
    std::uint8_t access=0;               // SimAccess: 13 general, 21 moderate, 42 adult
    Uuid owner{};
    bool estate_manager=false;           // the agent manages the estate (IsEstateManager)
    std::string product;                 // ProductName, e.g. "Mainland / Full Region"
};
inline constexpr std::uint32_t region_allow_voice=1u<<28;
// Chat heard nearby. source_type: 0 system, 1 avatar, 2 object. type: 0 whisper, 1 say, 2 shout, 6 script error
// (DEBUG_CHANNEL), 7 llRegionSay, 8 llOwnerSay, 9 llRegionSayTo. `channel` is set only on the viewer's own copy of
// what it said on another channel: the simulator never passes chat on other channels to viewers.
struct LocalChat {
    std::string name, message;
    Uuid source{}, owner{};
    std::uint8_t source_type = 0, type = 0, audible = 0;
    Vec3 position{};
    std::int32_t channel = 0;
};
// "/99 stop" is "stop" on channel 99 (a negative channel too); anything else is said on channel 0 as typed.
std::pair<std::int32_t,std::string_view> chat_channel(std::string_view text);
// How far chat carries; the values are ChatFromViewer's. Dialog replies (negative channels) have none.
enum class ChatVolume : std::uint8_t { whisper=0, say=1, shout=2 };
struct OutgoingChat { std::int32_t channel=0; std::string text; ChatVolume volume=ChatVolume::say; };
// Chat on its channel: ChatFromViewer, or for a negative channel (which a viewer cannot chat on) ScriptDialogReply, cut
// to what that carries. Empty text is sent as such: an RLV answer of nothing is one a script waits for.
std::optional<Packet> chat_from_viewer(const CircuitIdentity&, const OutgoingChat&);
Packet typing_from_viewer(const CircuitIdentity&, bool typing);
std::optional<LocalChat> read_chat_from_simulator(const Packet&);
struct DirectMessage {
    enum class Kind : std::uint8_t { message=0, inventory_offered=4, teleport_offer=22, teleport_declined=24, teleport_request=26, friendship_offer=38, typing_start=41, typing_stop=42 };
    Uuid peer{}; std::string name, message;
    Kind kind=Kind::message;
    Uuid invitation{};   // inventory_offered: the offer's transaction id
    bool offline=false;
    std::vector<std::uint8_t> bucket; // inventory_offered: per entry, the asset type, then the id; a folder comes first
    bool automatic=false; // a message the other viewer sent by itself (dialog 20); never answered by itself in turn
};
struct Notification {
    enum class Category { system, transactions, invitations, group };
    Category category=Category::system;
    std::string message;
    enum class Kind { information, group_invitation, group_notice, inventory_offer, friendship, script_dialog, script_question, calling_card, friendship_ended, experience_permission, region_restart };
    Kind kind=Kind::information;
    Uuid sender{}, transaction{}, group{}, item{}, experience{};
    std::string name, subject, attachment;
    std::int32_t fee=0, asset_type=-1;
    std::uint8_t dialog=0;
    std::uint32_t timestamp=0, questions=0;
    std::uint64_t generation=0;
    std::int32_t channel=0;
    // A JoinGroupReply or LeaveGroupReply that succeeded: the group list and active group are asked for again, as the
    // dataserver sends neither by itself.
    bool membership_changed=false;
    std::vector<std::string> buttons;
    bool offline=false, has_attachment=false;
    bool from_group=false; // an object's message (dialog 19): its owner, the sender, is a group
    std::int32_t seconds=0; // region_restart: until the region restarts; name is the region
};
struct Value;
// L$ that changed hands, to or from the agent; `other` is null when it was the grid itself (an upload, a stipend).
struct MoneyTransaction {
    Uuid id{},other{};
    bool group=false,paid=false; // the other side is a group; the agent paid (else received)
    std::uint32_t type=0;
    std::int32_t amount=0,balance=0; // balance: after it
    std::string item;
};
struct MoneyBalanceReply {
    std::int32_t balance;
    std::optional<Notification> transaction;
    std::optional<MoneyTransaction> money;
};
Packet money_balance_request(const CircuitIdentity&);
std::optional<MoneyBalanceReply> read_money_balance(const Packet&, const CircuitIdentity&);
// ParcelOverlay (Low 196): one of the four pieces of a region's parcel grid, a byte per 4 m square, rows from the south-west.
// A byte's low 3 bits are its ownership (overlay_owned...), overlay_west_line and overlay_south_line its property lines.
struct ParcelOverlayChunk { std::int32_t sequence=0; std::vector<std::uint8_t> data; };
std::optional<ParcelOverlayChunk> read_parcel_overlay(const Packet&);
inline constexpr std::uint8_t overlay_public=0,overlay_owned=1,overlay_group=2,overlay_self=3,overlay_for_sale=4,overlay_auction=5,
    overlay_ownership=7,overlay_west_line=0x40,overlay_south_line=0x80;
std::optional<Notification> read_notification(const Packet&, const CircuitIdentity&);
std::optional<Notification> read_notification_event(std::string_view, const Value&, const CircuitIdentity&);
struct NotificationResponse { Notification notification; Uuid folder{}; bool accept=false; std::uint64_t token=0; std::int32_t choice=-1; std::string text; bool block_experience=false; };
std::optional<Packet> notification_response(const CircuitIdentity&, const NotificationResponse&, std::string_view name);
// GroupProfileReply: the insignia, and what Search shows about a group.
struct GroupProfileImage { Uuid group{},image{},founder{}; std::string name,charter,title; std::uint64_t powers=0; std::int32_t fee=0,members=0,roles=0; bool open=false,mature=false,listed=false; };
// The agent's own membership and settings for a group: ActivateGroup (a null group for none), SetGroupAcceptNotices,
// JoinGroupRequest (the dataserver takes any fee from the balance) and LeaveGroupRequest. Join and leave are answered
// with JoinGroupReply and LeaveGroupReply (notifications), then a new AgentGroupDataUpdate.
struct GroupSetting { enum class Kind { activate, notices, join, leave } kind=Kind::activate; Uuid group{}; bool accept_notices=true,list_in_profile=true; };
Packet group_setting(const CircuitIdentity&,const GroupSetting&);
Packet group_profile_request(const CircuitIdentity&,const Uuid&);
std::optional<GroupProfileImage> read_group_profile(const Packet&,const CircuitIdentity&);
// What a member asks of a group (GroupRoleDataRequest, GroupRoleMembersRequest, GroupTitlesRequest, GroupNoticesListRequest,
// GroupNoticeRequest) and their own changes to it (GroupTitleUpdate, EjectGroupMemberRequest, and a notice: an
// ImprovedInstantMessage to the group). id is the role (set_title), notice (notice) or member (eject); request matches
// the replies to it. A requested notice comes back as an instant message (a group notice notification, dialog 37).
struct GroupRequest {
    enum class Kind { roles, role_members, titles, notices, notice, set_title, eject, send_notice } kind=Kind::roles;
    Uuid group{},id{},request{};
    std::string subject,message,name; // send_notice; name is the sender's
};
std::optional<Packet> group_request(const CircuitIdentity&,const GroupRequest&);
struct GroupRole { Uuid id{}; std::string name,title,description; std::uint64_t powers=0; std::uint32_t members=0; };
struct GroupTitle { Uuid role{}; std::string title; bool selected=false; };
struct GroupNoticeEntry { Uuid id{}; std::uint32_t timestamp=0; std::string from,subject; bool attachment=false; std::uint8_t asset_type=0; };
// One packet of a reply to a GroupRequest: roles and role members can take several, each saying how many there are in all.
struct GroupReply {
    enum class Kind { roles, role_members, titles, notices } kind=Kind::roles;
    Uuid group{},request{}; std::uint32_t total=0;
    std::vector<GroupRole> roles; std::vector<std::pair<Uuid,Uuid>> role_members; // role, member
    std::vector<GroupTitle> titles; std::vector<GroupNoticeEntry> notices;
};
std::optional<GroupReply> read_group_reply(const Packet&,const CircuitIdentity&);
// A member from the GroupMemberData capability's reply. last_login is "Online" or a date (MM/DD/YYYY).
struct GroupMember { Uuid id{}; std::string title,last_login; std::uint64_t powers=0; bool owner=false,online=false; };
std::optional<std::vector<GroupMember>> read_group_members(std::string_view llsd);
struct AvatarProfileImage {
    Uuid avatar{}, image{}, first_life_image{}, partner{};
    std::string about,first_life,member_since;
    std::vector<std::string> groups;
    std::vector<std::pair<Uuid,std::string>> picks;
    bool extended=false;
    std::optional<bool> online; // as the grid tells this agent; none when the reply did not say
};
struct AvatarPick {
    Uuid avatar{},id{},image{};
    std::string name,description,region;
    std::array<double,3> global{};
};
std::optional<AvatarProfileImage> read_avatar_profile_llsd(std::string_view,const Uuid&);
Packet avatar_pick_request(const CircuitIdentity&,const Uuid& avatar,const Uuid& pick);
// The agent's own pick, made or changed (PickInfoUpdate) or deleted (PickDelete). A pick `here` takes the agent's position
// in its region; the circuit fills in `global` from the region it is in.
struct PickEdit {
    enum class Kind : std::uint8_t { update, remove } kind=Kind::update;
    Uuid id{},snapshot{};
    std::string name,description;
    std::array<double,3> global{};
    bool here=false;
    Vec3 local{};
};
std::optional<Packet> pick_edit(const CircuitIdentity&,const PickEdit&);
std::optional<AvatarPick> read_avatar_pick(const Packet&,const CircuitIdentity&);
// ParcelInfoReply: the name, description and snapshot of a parcel the viewer does not stand on.
struct ParcelInfo { Uuid parcel{},owner{},snapshot{}; std::string name,description,sim; std::int32_t area=0; std::uint8_t flags=0; Vec3 global{}; };
Packet parcel_info_request(const CircuitIdentity&,const Uuid& parcel);
std::optional<ParcelInfo> read_parcel_info(const Packet&,const CircuitIdentity&);
// Everything ParcelProperties says about the agent's parcel, for About Land.
struct ParcelDetails {
    std::int32_t local_id=0,claim_date=0,area=0,sim_max=0,sim_total=0,max_prims=0,total_prims=0,owner_prims=0,group_prims=0,
        other_prims=0,selected_prims=0,clean_time=0,sale_price=0,pass_price=0,media_width=0,media_height=0,environment_version=-1;
    float bonus=1,pass_hours=0;
    std::uint32_t flags=0;
    Uuid owner{},group{},buyer{},snapshot{},media_texture{};
    bool group_owned=false,see_avatars=true,any_sounds=true,group_sounds=true,media_scale=false,media_loop=false,obscure_moap=false,
        region_push=false,region_deny_age=false,region_deny_anonymous=false,region_environment_override=true,obscure_media=false,obscure_music=false,
        region_access_override=true;
    std::uint8_t category=0,landing=0,status=0;
    Vec3 landing_point{},landing_look{};
    std::string name,description,music,media_url,media_type,media_description;
};
inline constexpr std::uint32_t parcel_for_sale=1u<<2,parcel_create_objects_flag=1u<<6,parcel_sale_objects=1u<<7,parcel_access_group=1u<<8,
    parcel_access_list=1u<<9,parcel_ban_list=1u<<10,parcel_pass_list=1u<<11,parcel_show_directory=1u<<12,parcel_deed_to_group=1u<<13,
    parcel_contribute_deed=1u<<14,parcel_sound_local=1u<<15,parcel_sell_objects=1u<<16,parcel_mature_publish=1u<<18,
    parcel_deny_anonymous=1u<<22,parcel_create_group_objects=1u<<26,parcel_all_object_entry=1u<<27,parcel_group_object_entry=1u<<28,
    parcel_deny_age_unverified=1u<<31;
// A rectangle of the region's ground, in metres.
struct LandArea { float west=0,south=0,east=0,north=0; bool operator==(const LandArea&) const=default; };
inline constexpr std::uint32_t parcel_allow_terraform=1u<<4,region_block_terraform=1u<<6;
// Region flags About Land and the location bar read (RegionFlags in RegionHandshake).
inline constexpr std::uint32_t region_allow_damage=1u<<0,region_block_land_resell=1u<<7,region_skip_scripts=1u<<13,region_block_fly=1u<<19,
    region_estate_skip_scripts=1u<<21,region_restrict_push=1u<<22,region_allow_parcel_changes=1u<<26;
// About Land's own requests about the agent's parcel and its estate, and their replies. Access lists are asked with the
// AL_* flags; each list comes back in its own reply.
inline constexpr std::uint32_t access_allowed=1u<<0,access_banned=1u<<1,access_allow_experience=1u<<3,access_block_experience=1u<<4;
// select asks for the parcel at `point` (region-local) with ParcelPropertiesRequest, select_area for what `area` covers
// (the whole parcel there with `snap`), hover for the parcel at `point` without selecting it; go_here walks there (the
// simulator's autopilot, a GenericMessage), with `point` made global by the circuit.
struct ParcelRequest { enum class Kind : std::uint8_t { dwell, covenant, access, owners, select, go_here, select_area, hover } kind=Kind::dwell; std::int32_t local_id=0; std::uint32_t flags=0; Vec3 point{}; LandArea area{}; bool snap=false; };
inline constexpr std::int32_t selected_parcel_sequence=-10000,hovered_parcel_sequence=-50000;
struct ParcelDwell { std::int32_t local_id=0; float dwell=0; };
struct EstateCovenant { Uuid covenant{},owner{}; std::uint32_t timestamp=0; std::string estate; };
struct ParcelAccessEntry { Uuid id{}; std::int32_t time=0; std::uint32_t flags=0; };
struct ParcelAccessList { std::int32_t local_id=0; std::uint32_t flags=0; std::vector<ParcelAccessEntry> entries; };
struct ParcelObjectOwner { Uuid owner{}; bool group=false,online=false; std::int32_t count=0; std::uint32_t time=0; };
// ForceObjectSelect: the objects ParcelSelectObjects asked for (local ids in the agent's region), to outline.
struct ParcelHighlight { bool reset=false; std::vector<std::uint32_t> objects; };
using ParcelReply=std::variant<ParcelDwell,EstateCovenant,ParcelAccessList,ParcelHighlight>;
Packet parcel_request(const CircuitIdentity&,const ParcelRequest&);
// About Land's changes to a parcel, sent on the agent's circuit. ids: the owners to return objects of, or the entries of
// an access list (sent whole, 48 to a packet, as the reference viewer does). ReturnType bits for select and return.
inline constexpr std::uint32_t return_owner=1u<<1,return_group=1u<<2,return_other=1u<<3,return_list=1u<<4,return_sell=1u<<5;
struct ParcelAction {
    enum class Kind : std::uint8_t { clean_time, select_objects, return_objects, deed, release, reclaim, buy, buy_pass, access_list,
        modify_land, undo_land, divide, join } kind=Kind::clean_time;
    std::int32_t local_id=0,value=0,area=0; // value: auto return minutes, or a purchase's price
    std::uint32_t type=0;                   // return type, or the access list (access_*)
    Uuid group{};bool group_owned=false,remove_contribution=false;
    std::vector<Uuid> ids;
    std::vector<ParcelAccessEntry> entries;
    // The Land tool. modify_land: `area` is a parcel's or a selection's bounds, or one point for the brush (`stroke`: one of
    // the many a drag sends, so not resent when lost); local_id -1 unless it is for a whole parcel. divide and join take the area.
    LandArea area_m{};
    std::uint8_t change=0;                  // 0 flatten towards `height`, 1 raise, 2 lower, 3 smooth, 4 roughen, 5 revert
    float seconds=0,height=0,brush=0;
    bool stroke=false;
};
std::vector<Packet> parcel_action(const CircuitIdentity&,const ParcelAction&);
Packet autopilot_request(const CircuitIdentity&,double x,double y,double z); // global metres
std::optional<ParcelReply> read_parcel_reply(const Packet&,const CircuitIdentity&);
// A landmark asset names a region by id and a position inside it.
struct LandmarkAsset { Uuid region{}; Vec3 position{}; };
std::optional<LandmarkAsset> parse_landmark_asset(std::string_view);
// RemoteParcelRequest: the LLSD body asking which parcel holds a point of a region, and the parcel_id in its reply.
std::string remote_parcel_request_body(const Uuid& region,const Vec3& position);
// The same asking for a place by its region's handle (a region known by name has no id on hand), as the reference viewer does.
std::string remote_parcel_request_body(std::uint64_t region_handle,const Vec3& position);
std::optional<Uuid> read_remote_parcel_reply(std::string_view llsd);
std::optional<Packet> direct_message(const CircuitIdentity&, const DirectMessage&);
std::optional<DirectMessage> read_direct_message(const Packet&, const CircuitIdentity&);
Packet retrieve_direct_messages(const CircuitIdentity&);
Packet avatar_profile_request(const CircuitIdentity&, const Uuid&);
std::optional<AvatarProfileImage> read_avatar_profile(const Packet&, const CircuitIdentity&);
struct FriendPresence { std::vector<Uuid> avatars; bool online=false; };
Packet friend_presence_request(const CircuitIdentity&,const Uuid&);
std::optional<FriendPresence> read_friend_presence(const Packet&);
// Friend rights (online status 1, map 2, modify objects 4): what we grant a friend (GrantUserRights), and the changes the
// simulator reports (ChangeUserRights). With `agent` the own agent they are ours to each friend named, else they are
// what `agent` grants us.
Packet grant_user_rights(const CircuitIdentity&,const Uuid& peer,std::int32_t rights);
struct UserRights { Uuid agent{}; std::vector<std::pair<Uuid,std::int32_t>> rights; };
std::optional<UserRights> read_user_rights(const Packet&);
// Ending a friendship (TerminateFriendship): sent to end ours with `peer`, and received when a friend ends theirs (the
// friend's id).
Packet terminate_friendship(const CircuitIdentity&,const Uuid& peer);
std::optional<Uuid> read_terminate_friendship(const Packet&);
// A resident search by name (AvatarPickerRequest), and its reply: (avatar, "First Last").
std::optional<Packet> avatar_picker_request(const CircuitIdentity&,const Uuid& query,std::string_view name);
struct AvatarPickerReply { Uuid query{}; std::vector<std::pair<Uuid,std::string>> avatars; };
std::optional<AvatarPickerReply> read_avatar_picker_reply(const Packet&,const CircuitIdentity&);
struct LandmarkRequest { Uuid folder{}; std::uint32_t callback=0; std::string name,description; };
// A new inventory item the simulator fills with its default asset (script, notecard, gesture, material), or,
// with a transaction, with the asset uploaded under it (AssetUpload).
struct InventoryCreate { Uuid folder{}; std::uint32_t callback=0; std::int8_t type=0,inventory_type=0; std::uint8_t wearable=0; std::uint32_t next_owner=0x7fffffff; std::string name,description; Uuid transaction{}; };
struct InventoryCopy { struct Entry { Uuid owner{},item{}; }; Uuid folder{}; std::uint32_t callback=0; std::vector<Entry> items; std::string name; }; // name: the copies' new name, empty keeps each item's
using InventoryRequest=std::variant<InventoryCreate,InventoryCopy>;
std::vector<Packet> inventory_request_packets(const CircuitIdentity&,const InventoryRequest&);
// Uploading an asset the agent will own (a saved shape or physics): AssetUploadRequest (Low 333) names it by a
// transaction, from which the simulator makes its id (AssetUpload::asset), and carries the data when it fits
// the packet. Otherwise the simulator asks for the data with RequestXfer (Low 156) and the viewer sends it in
// SendXferPacket (High 18) pieces, each after ConfirmXferPacket (High 19) for the one before. AssetUploadComplete
// (Low 334) says whether it was stored.
struct AssetUpload { Uuid transaction{},asset{}; std::int8_t type=0; std::vector<std::uint8_t> data; };
// Whether the data rides in the request (LLViewerAssetStorage::storeAssetData: within 100 bytes of the MTU).
bool asset_upload_inline(const AssetUpload&);
Packet asset_upload_request(const AssetUpload&);
struct AssetUploadComplete { Uuid asset{}; std::int8_t type=0; bool success=false; };
std::optional<AssetUploadComplete> read_asset_upload_complete(const Packet&);
// The simulator's RequestXfer for a file the viewer holds: `file` is the asset id, `big` asks for 7680-byte pieces.
struct XferRequest { std::uint64_t id=0; Uuid file{}; std::int16_t type=0; bool big=false; };
std::optional<XferRequest> read_xfer_request(const Packet&);
// Piece `number` of `data` in `chunk`-byte pieces, packet 0 starting with the data's size; nullopt past the end.
std::optional<Packet> xfer_upload_packet(std::uint64_t id,std::span<const std::uint8_t> data,std::uint32_t number,std::size_t chunk);
std::optional<std::pair<std::uint64_t,std::uint32_t>> read_confirm_xfer(const Packet&);
struct InventoryMove {
    Uuid destination{};
    std::vector<Uuid> items, folders;
};
std::vector<Packet> inventory_move_packets(const CircuitIdentity&,const InventoryMove&);
struct InventoryUpdate {
    struct Folder { Uuid id{},parent{}; };
    struct Item { Uuid id{},parent{},asset{}; std::uint32_t callback=0; std::uint8_t type=0,inventory_type=0; };
    std::vector<Folder> folders;
    std::vector<Item> items;
};
std::optional<Packet> create_landmark(const CircuitIdentity&, const LandmarkRequest&);
std::optional<InventoryUpdate> read_inventory_update(const Packet&, const CircuitIdentity&);
std::optional<InventoryUpdate> read_inventory_update_event(std::string_view, const Value&, const CircuitIdentity&);
struct AttachmentItem {
    Uuid id{}, owner{};
    std::uint32_t flags=0,group_mask=0,everyone_mask=0,next_owner_mask=0;
    std::string name,description;
    std::uint8_t inventory_type=6;
    std::uint8_t point=0; // avatar_lad.xml attachment point, or 0 for the point the object was last worn on
};
std::optional<Packet> restore_attachment(const CircuitIdentity&,const AttachmentItem&,const Uuid& transaction);
// RezMultipleAttachmentsFromInv for up to 4 items (the reference viewer's OBJECTS_PER_PACKET), each added at its saved
// point; `total` is how many items the whole request (every packet with this `transaction`) holds.
std::optional<Packet> restore_attachments(const CircuitIdentity&,std::span<const AttachmentItem>,const Uuid& transaction,std::uint8_t total);
std::optional<Packet> detach_attachment(const CircuitIdentity&,const Uuid& item);
// ObjectDetach: one attached object taken off by its local id, where two on the avatar share an inventory item.
std::optional<Packet> detach_object(const CircuitIdentity&,std::uint32_t local_id);
struct AttachmentAction { AttachmentItem item; bool attach=false; };

Packet use_circuit(const CircuitIdentity& identity);
Packet complete_movement(const CircuitIdentity& identity);
// Flags bit 1: the viewer has no object cache for this region, so the simulator
// sends objects instead of ObjectUpdateCached probes.
Packet region_reply(const CircuitIdentity& identity,std::uint32_t flags=2);
Packet logout_request(const CircuitIdentity& identity);
Packet agent_update(const CircuitIdentity& identity, const Vec3& camera, bool hide_title=false);
Packet agent_update_view(const CircuitIdentity& identity, const CameraView& camera);
Packet agent_update_input(const CircuitIdentity&, const AgentInput&);
Packet set_always_run(const CircuitIdentity&,bool running);
Packet start_animation(const CircuitIdentity&,const Uuid&);
Packet stop_animation(const CircuitIdentity&,const Uuid&);
// SoundTrigger from the agent: the simulator fills in the owner and object.
Packet sound_trigger(std::uint64_t region,const Uuid& sound,const Vec3& position);
// ActivateGestures (Low 316): (item, asset) each; DeactivateGestures (Low 317): items. At most 255 a packet.
Packet activate_gestures(const CircuitIdentity&,std::span<const std::pair<Uuid,Uuid>> items);
Packet deactivate_gestures(const CircuitIdentity&,std::span<const Uuid> items);
// RevokePermissions (Low 193): script permission bits to revoke from `object` (a region ID revokes them all).
Packet revoke_permissions(const CircuitIdentity&,const Uuid& object,std::uint32_t permissions);
Packet request_sit(const CircuitIdentity&,const Uuid&);
Packet confirm_sit(const CircuitIdentity&);
bool animation_finishes_movement(const Uuid&,std::uint32_t controls,bool prejump_active);
Packet agent_throttle(const CircuitIdentity& identity);
Packet packet_ack(std::span<const std::uint32_t> sequences);
Packet complete_ping(std::uint8_t id);
Packet start_ping(std::uint8_t id,std::uint32_t oldest_unacked);
std::optional<std::vector<std::uint32_t>> read_packet_ack(const Packet& packet);
std::optional<Movement> read_movement(const Packet& packet, const CircuitIdentity& identity);
std::optional<Region> read_region(const Packet& packet, std::size_t* rejected_at = nullptr);
bool read_logout(const Packet& packet, const CircuitIdentity& identity);
// KickUser addressed to this agent: the reason text the simulator gave, empty when it gave none.
std::optional<std::string> read_kick(const Packet& packet, const CircuitIdentity& identity);
std::optional<std::uint8_t> read_ping(const Packet& packet);
std::optional<std::uint8_t> read_complete_ping(const Packet& packet);
// Stores a SimStats message in counters::region; false if the packet is not one or is malformed.
bool read_sim_stats(const Packet& packet);

}
