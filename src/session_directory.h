#pragma once

// Search: the legacy directory (the reference viewer's Find window). Each tab asks the simulator with one query
// message (DirFindQuery for people, groups and events; DirPlacesQuery, DirLandQuery, DirClassifiedQuery) and the
// answers come back in one or more replies carrying the query's id. A result's details are asked for separately:
// ParcelInfoRequest for a place or land sale, EventInfoRequest, ClassifiedInfoRequest, GroupProfileRequest.
#include "session_messages.h"

namespace prism::session {

enum class DirectoryKind : std::uint8_t { people, groups, places, land, events, classifieds };
inline constexpr std::size_t directory_kinds=6;
// DirFindQuery and kin QueryFlags (the reference viewer's DFQ_*).
inline constexpr std::uint32_t dfq_people=1u<<0,dfq_groups=1u<<4,dfq_date_events=1u<<5,dfq_dwell_sort=1u<<10,dfq_pg_sims_only=1u<<11,
    dfq_mature_sims_only=1u<<14,dfq_sort_asc=1u<<15,dfq_price_sort=1u<<16,dfq_per_meter_sort=1u<<17,dfq_area_sort=1u<<18,dfq_name_sort=1u<<19,
    dfq_limit_price=1u<<20,dfq_limit_area=1u<<21,dfq_filter_mature=1u<<22,dfq_inc_pg=1u<<24,dfq_inc_mature=1u<<25,dfq_inc_adult=1u<<26;
// DirLandQuery SearchType.
inline constexpr std::uint32_t land_auction=1u<<1,land_mainland=1u<<3,land_estate=1u<<4,land_all=0xffffffffu;
// StatusData bit the places, events and classifieds replies set when a word of the query is not allowed.
inline constexpr std::uint32_t directory_banned_word=1u<<0;
// Event flags (DirEventsReply, EventInfoReply).
inline constexpr std::uint32_t event_mature=1u<<0,event_adult=1u<<1;
// Results a page holds; one more comes back when there are further pages.
inline constexpr std::int32_t directory_page=100,directory_event_page=200;
// DirClassifiedQuery's QueryFlags for the ratings wanted (pack_classified_flags_request, without auto renew).
std::uint32_t classified_query_flags(bool pg,bool mature,bool adult);

struct DirectoryQuery {
    DirectoryKind kind=DirectoryKind::people;
    Uuid id{};
    // people, groups, places, classifieds: the words. events: "u|<category>|<words>" (in progress and upcoming)
    // or "<day offset>|<category>|<words>".
    std::string text;
    std::uint32_t flags=0;         // dfq_*; classifieds: classified_query_flags
    std::int32_t category=0;       // places: parcel category (-1 any); classifieds: category (0 any)
    std::uint32_t land_type=land_all;
    std::int32_t price=0,area=0;   // land: limits, with dfq_limit_price / dfq_limit_area
    std::int32_t start=0;          // the first result wanted
};
std::optional<Packet> directory_query(const CircuitIdentity&,const DirectoryQuery&);

struct DirectoryResult {
    Uuid id{};                     // person, group, parcel or classified; null for an event
    std::uint32_t event=0;
    std::string name,date;         // date: an event's, as the server words it (Pacific time)
    bool for_sale=false,auction=false;
    float score=0;                 // places: traffic; groups: search order
    std::int32_t members=0,price=0,area=0; // price: a land sale's, or what a classified paid to be listed
    std::uint32_t time=0,flags=0;  // events: unix start and event_*; classifieds: classified flags
    std::string sku;               // land: the product SKU, when the event queue gives one
};
struct DirectoryReply { DirectoryKind kind=DirectoryKind::people; Uuid query{}; std::vector<DirectoryResult> results; std::uint32_t status=0; };
std::optional<DirectoryReply> read_directory_reply(const Packet&,const CircuitIdentity&);
// The same replies as the event queue carries them (DirLandReply comes no other way on Second Life).
std::optional<DirectoryReply> read_directory_reply_event(std::string_view name,const Value& body,const CircuitIdentity&);

struct EventInfo {
    std::uint32_t id=0,date_utc=0,duration=0,cover=0,amount=0,flags=0; // duration in minutes; cover: whether there is one
    Uuid creator{};
    std::string name,category,description,date,sim;
    std::array<double,3> global{};
};
struct ClassifiedInfo {
    Uuid id{},creator{},parcel{},snapshot{};
    std::uint32_t created=0,expires=0,category=0,estate=0;
    std::string name,description,sim,parcel_name;
    std::array<double,3> global{};
    std::uint8_t flags=0;
    std::int32_t price=0;
};
struct DirectoryDetailRequest { enum class Kind : std::uint8_t { parcel, event, classified } kind=Kind::parcel; Uuid id{}; std::uint32_t event=0; };
Packet directory_detail_request(const CircuitIdentity&,const DirectoryDetailRequest&);
std::optional<EventInfo> read_event_info(const Packet&,const CircuitIdentity&);
std::optional<ClassifiedInfo> read_classified_info(const Packet&,const CircuitIdentity&);
using DirectoryDetail=std::variant<ParcelInfo,EventInfo,ClassifiedInfo>;

}
