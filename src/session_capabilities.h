#pragma once

#include "session_http.h"
#include "material.h"
#include "session_xml.h"
#include <atomic>
#include <functional>
#include <memory>

namespace prism::session {

struct CapabilityProgress {
    std::atomic_bool ready = false;
    std::atomic_uint64_t polls_started = 0, polls_completed = 0, events = 0;
    std::atomic_uint64_t material_overrides = 0, malformed_overrides = 0;
    std::atomic_uint32_t http_error = 0, http_status = 0, native_error = 0;
    std::atomic_uint64_t poll_ms = 0;
    // For each requested mesh cap: present, HTTP, accepted endpoint (three bits).
    std::atomic_uint32_t mesh_flags = 0;
    // RenderMaterials: present, accepted HTTPS, seed inspected.
    std::atomic_uint32_t legacy_material_flags = 0;
};
using HttpTransport = std::function<HttpResult(const HttpsUrl&,std::span<const std::uint8_t>,HttpContent,
                                               std::stop_token,std::chrono::milliseconds)>;
struct AppearanceCapabilities {
    std::optional<HttpsUrl> inventory, update, items, preferences;
};
// Group and friendship answers, experience permissions, and a group's member list (GroupMemberData).
struct NotificationCapabilities { std::optional<HttpsUrl> accept_group, decline_group, accept_friend, decline_friend, experience, group_members, group_chat; };
// ExtEnvironment, or the pre-2020 EnvironmentSettings on regions without it.
struct EnvironmentCapabilities { std::optional<HttpsUrl> extended, legacy; };
// Saving scripts: in a prim (UpdateScriptTask) and in the agent's inventory (UpdateScriptAgent).
// Saving notecards likewise: UpdateNotecardTaskInventory and UpdateNotecardAgentInventory.
// Scripts and notecards in objects and inventory, and the Texture tab's PBR materials (ModifyMaterialParams) and media
// (ObjectMedia).
// About Land: parcel changes (ParcelPropertiesUpdate) and experience names and search (GetExperienceInfo, FindExperienceByName);
// Script Info's parcel id (RemoteParcelRequest) and its scripts (LandResources); the region's script definitions for the VS
// Code link (SimulatorFeatures for their id, ScriptDefinitions for the files; script_definitions.h). Saving environment
// settings assets: UpdateSettingsTaskInventory and UpdateSettingsAgentInventory. Land impact: GetObjectCost. A new notecard in a prim:
// CreateTaskInventoryItem.
struct ScriptCapabilities { std::optional<HttpsUrl> task, agent, notecard_task, notecard_agent, modify_material, object_media, parcel_properties, experience_info, find_experience, remote_parcel, land_resources, simulator_features, script_definitions, settings_task, settings_agent, object_cost, create_task_item; };
// Voice (doc/voice-protocol.md): the SDP offer and logout go to ProvisionVoiceAccountRequest, ICE candidates to VoiceSignalingRequest.
struct VoiceCapabilities { std::optional<HttpsUrl> provision, signaling; };
struct InventoryCapabilities { std::optional<HttpsUrl> personal, library, personal_v3, library_v3, upload; std::optional<MeshEndpoint> assets; };
// The agent's parcel, from ParcelProperties: its music and its flags.
struct ParcelMusicUpdate {
    std::int32_t parcel_id=0, sequence=0;
    std::string url;
    std::optional<std::uint32_t> flags; // ParcelFlags; voice is allowed with parcel_allow_voice
    std::string name;                   // the parcel's name
    bool see_avatars=true;              // SeeAVs: avatars on other parcels can see and chat with avatars here
    std::shared_ptr<const ParcelDetails> details; // everything else it said, for About Land
};
inline constexpr std::uint32_t parcel_allow_voice=1u<<29, parcel_estate_voice=1u<<30;
inline constexpr std::uint32_t parcel_allow_fly=1u<<0, parcel_allow_other_scripts=1u<<1, parcel_allow_damage=1u<<5,
    parcel_create_objects=1u<<6, parcel_restrict_push=1u<<21, parcel_allow_group_scripts=1u<<25;
// What the agent's parcel allows, for the location bar.
struct ParcelRules { std::uint32_t flags=0; bool see_avatars=true, owner=false; }; // owner: the agent owns it
std::optional<ParcelMusicUpdate> read_parcel_music(const Value&);
// The parcel a right-click on the ground selected (ParcelProperties answering selected_parcel_sequence), with which of
// its 4 m squares it covers: a bit per square, the region's 64 x 64 squares row by row from the south-west, the
// lowest bit first. `whole`: that parcel, else only `area` of it (then the bitmap is the area's); `multiple`: the area
// reaches over more than one parcel, and `parcel` is one of them.
struct ParcelSelection { std::shared_ptr<const ParcelDetails> parcel; std::vector<std::uint8_t> bitmap; std::uint64_t revision=0;
    bool multiple=false; std::optional<bool> whole; LandArea area{};
    bool covers(int x,int y) const {const auto bit=std::size_t(y)*64+std::size_t(x);return x>=0 && y>=0 && x<64 && y<64 && bit/8<bitmap.size() && (bitmap[bit/8]>>(bit%8)&1);} };
std::optional<ParcelSelection> read_parcel_selection(const Value&,std::int32_t sequence=selected_parcel_sequence);
std::vector<std::uint8_t> area_bitmap(const LandArea&); // the squares an area on the 4 m grid covers
LandArea bitmap_area(const std::vector<std::uint8_t>&);  // the bounds of a bitmap's squares
// Ban lines: ParcelProperties with a collision sequence, which the simulator sends as the agent nears a parcel it may not
// enter, with that parcel's squares (as ParcelSelection's). `banned`: on its ban list (else not on its access list or
// group); `pass`: it sells passes. `seen` is when it last came, `blocked` when entering one was last refused.
struct BanLines { std::vector<std::uint8_t> bitmap; bool banned=false,pass=false,no_flyover=false;
    std::chrono::steady_clock::time_point seen{},blocked{}; std::uint64_t revision=0;
    bool covers(int x,int y) const {const auto bit=std::size_t(y)*64+std::size_t(x);return x>=0 && y>=0 && x<64 && y<64 && bit/8<bitmap.size() && (bitmap[bit/8]>>(bit%8)&1);} };
std::optional<BanLines> read_ban_lines(const Value&);
// A region's parcel grid, from its four ParcelOverlay pieces: `grids` squares of 4 m a side, a byte each (overlay_owned...),
// row by row from the south-west. revision changes with every piece.
struct ParcelOverlay { std::uint64_t region=0,revision=0; int grids=0; std::vector<std::uint8_t> cells;
    std::uint8_t at(int x,int y) const {return x>=0 && y>=0 && x<grids && y<grids ? cells[std::size_t(y)*std::size_t(grids)+std::size_t(x)] : 0;} };
// ParcelObjectOwnersReply (event queue): who owns how many objects on the parcel.
std::optional<std::vector<ParcelObjectOwner>> read_parcel_object_owners(const Value&);
bool event_queue_idle(const HttpResult& result, std::chrono::milliseconds elapsed);
bool run_capabilities(HttpsUrl seed, std::stop_token stop, CapabilityProgress& progress,
                      const std::function<void()>& on_ready, const HttpTransport& transport = https_post,
                      const std::function<void(MeshEndpoint)>& on_mesh = {},
                      const std::function<void(MeshEndpoint)>& on_texture = {},
                      const std::function<void(HttpsUrl)>& on_legacy_material = {},
                      const std::function<bool(material::OverrideUpdate)>& on_override = {},
                      const std::function<void(AppearanceCapabilities)>& on_appearance = {},
                      const std::function<void(const Value&)>& on_teleport = {},
                      const std::function<void(HttpsUrl)>& on_terrain = {},
                      const std::function<void(InventoryCapabilities)>& on_inventory = {},
                      const std::function<void(HttpsUrl)>& on_avatar_names = {},
                      const std::function<void(HttpsUrl)>& on_avatar_profile = {},
                      const std::function<void(NotificationCapabilities)>& on_notifications = {},
                      const std::function<void(std::string_view,const Value&)>& on_notification_event = {},
                      const std::function<void(EnvironmentCapabilities)>& on_environment = {},
                      const std::function<void(ScriptCapabilities)>& on_scripts = {},
                      const std::function<void(HttpsUrl)>& on_remote_parcel = {},
                      const std::function<void(VoiceCapabilities)>& on_voice = {});

std::optional<material::TerrainOverrides> parse_terrain_overrides(std::string_view xml);
}
