#pragma once

#include "session_messages.h"
#include "session_xml.h"

namespace prism::session {

struct TeleportDestination {
    std::string region;
    Vec3 position{128,128,0};
    std::optional<Uuid> landmark, lure;
    std::optional<std::uint64_t> handle; // the region, when known: nothing is looked up by name
    Vec3 look_at{1,0,0};                 // which way to face on arrival
    bool preset=false;                   // the place of a landmark or a profile's pick (RLV's @tplm)
};
struct MapRegion {
    std::string name;
    std::uint64_t handle=0;
    std::uint8_t access=255;  // 13 general, 21 moderate, 42 adult; 254 down, 255 none
    std::uint8_t agents=0;
    Uuid image{};
    std::uint16_t size_x=256,size_y=256; // variable-sized regions say so in a trailing block
};
// The world map (MapBlockRequest Low 407 by grid area in regions, MapItemRequest Low 410 for one region's items of a
// type, MapItemReply Low 411). Item positions are global metres.
inline constexpr std::uint32_t map_item_telehub=1,map_item_agents=6,map_item_land_for_sale=7;
struct MapItem { std::uint32_t x=0,y=0; Uuid id{}; std::int32_t extra=0,extra2=0; std::string name; };
struct MapItems { std::uint32_t type=0; std::vector<MapItem> items; };
Packet map_block_request(const CircuitIdentity&, std::uint16_t min_x, std::uint16_t max_x, std::uint16_t min_y, std::uint16_t max_y);
Packet map_item_request(const CircuitIdentity&, std::uint32_t type, std::uint64_t handle);
std::optional<MapItems> read_map_items(const Packet&, const CircuitIdentity&);
// FindAgent (Low 256): where a friend who lets us see them on the map is, in global metres (no height).
struct AgentFound { Uuid prey{}; double x=0,y=0; };
Packet find_agent_request(const CircuitIdentity&, const Uuid& prey);
std::optional<AgentFound> read_find_agent(const Packet&, const CircuitIdentity&);
struct TeleportFinish {
    std::string address, seed;
    std::uint16_t port=0;
    std::uint64_t handle=0;
};
std::optional<TeleportDestination> parse_slurl(std::string_view);
bool same_region_name(std::string_view, std::string_view);
Packet map_name_request(const CircuitIdentity&, const std::string& region);
std::optional<std::vector<MapRegion>> read_map_blocks(const Packet&, const CircuitIdentity&);
Packet teleport_location_request(const CircuitIdentity&, std::uint64_t handle, const Vec3& position, const Vec3& look_at={1,0,0});
Packet teleport_landmark_request(const CircuitIdentity&, const Uuid& asset);
Packet teleport_lure_request(const CircuitIdentity&, const Uuid&);
Packet teleport_cancel(const CircuitIdentity&);
std::optional<Movement> read_teleport_local(const Packet&, const CircuitIdentity&, std::uint64_t handle);
// TeleportFailed (Low 74). Second Life sends it over the event queue, not UDP; both forms give the text to show.
std::optional<std::string> read_teleport_failed(const Packet&, const CircuitIdentity&);
std::optional<std::string> read_teleport_failed(const Value& body, const Uuid& agent);
std::optional<TeleportFinish> read_teleport_finish(const Value& body, const Uuid& agent);

}
