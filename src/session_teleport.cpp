#include "session_teleport.h"
#include "session_circuit.h"
#include <charconv>
#include "session_http.h"
#include "packet_reader.h"
#include <charconv>
#include <cmath>

namespace prism::session {
namespace {
char lower(char c) { return c>='A' && c<='Z' ? char(c-'A'+'a') : c; }
int hex(char c) {
    if (c>='0' && c<='9') return c-'0';
    c=lower(c); return c>='a' && c<='f' ? c-'a'+10 : -1;
}
void u32(Packet& p,std::uint32_t value) { for (int i=0;i<4;++i) p.payload.push_back(std::uint8_t(value>>(8*i))); }
Packet request(const CircuitIdentity& id,std::uint16_t number) {
    Packet p; p.message={Frequency::low,number}; p.reliable=true;
    p.payload.insert(p.payload.end(),id.agent.begin(),id.agent.end());
    p.payload.insert(p.payload.end(),id.session.begin(),id.session.end()); return p;
}
std::optional<std::string> string(std::span<const std::uint8_t> bytes,bool multiline=false) {
    if (!bytes.empty() && bytes.back()==0) bytes=bytes.first(bytes.size()-1);
    if (std::any_of(bytes.begin(),bytes.end(),[=](auto c){return (c<32 && !(multiline && (c=='\n' || c=='\r' || c=='\t'))) || c==127;})) return {};
    return std::string(bytes.begin(),bytes.end());
}
bool valid_position(const Vec3& v) {
    return std::all_of(v.begin(),v.end(),[](float x){return std::isfinite(x) && std::abs(x)<=65536.f;});
}
}

bool same_region_name(std::string_view a,std::string_view b) {
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char x,char y){return lower(x)==lower(y);});
}
std::optional<TeleportDestination> parse_slurl(std::string_view url) {
    if (url.size()>2048) return {};
    while (!url.empty() && (url.front()==' ' || url.front()=='\t' || url.front()=='\r' || url.front()=='\n')) url.remove_prefix(1);
    while (!url.empty() && (url.back()==' ' || url.back()=='\t' || url.back()=='\r' || url.back()=='\n')) url.remove_suffix(1);
    bool found=false;
    for (std::string_view prefix:{"https://maps.secondlife.com/secondlife/","http://maps.secondlife.com/secondlife/",
                                 "https://slurl.com/secondlife/","http://slurl.com/secondlife/",
                                 "secondlife:///app/teleport/","secondlife://"}) {
        if (url.size()>=prefix.size() && same_region_name(url.substr(0,prefix.size()),prefix)) {
            url.remove_prefix(prefix.size()); found=true; break;
        }
    }
    if (!found) return {};
    url=url.substr(0,url.find_first_of("?#"));
    if (url.ends_with('/')) url.remove_suffix(1);
    const auto slash=url.find('/');
    const auto name=url.substr(0,slash);
    TeleportDestination result;
    for (std::size_t i=0;i<name.size();++i) {
        auto c=static_cast<unsigned char>(name[i]);
        if (c=='%') {
            if (i+2>=name.size() || hex(name[i+1])<0 || hex(name[i+2])<0) return {};
            c=static_cast<unsigned char>(hex(name[i+1])*16+hex(name[i+2])); i+=2;
        }
        if (c<32 || c==127 || c=='/' || c=='\\') return {};
        result.region+=char(c);
    }
    if (result.region.empty() || result.region.size()>254 || result.region.find_first_not_of(' ')==std::string::npos) return {};
    if (slash==url.npos) return result;
    url.remove_prefix(slash+1);
    for (unsigned i=0;i<3;++i) {
        const auto end=url.find('/'); const auto part=url.substr(0,end);
        float value=0; const auto parsed=std::from_chars(part.data(),part.data()+part.size(),value);
        if (part.empty() || parsed.ec!=std::errc{} || parsed.ptr!=part.data()+part.size() || !std::isfinite(value) ||
            value<0 || value>(i==2 ? 65536.f : 256.f)) return {};
        result.position[i]=value;
        if (i==2) { if (end!=url.npos) return {}; }
        else { if (end==url.npos) return {}; url.remove_prefix(end+1); }
    }
    return result;
}
Packet map_name_request(const CircuitIdentity& id,const std::string& region) {
    auto p=request(id,408); u32(p,2); u32(p,0); p.payload.push_back(0);
    p.payload.push_back(std::uint8_t(region.size()+1)); p.payload.insert(p.payload.end(),region.begin(),region.end()); p.payload.push_back(0); return p;
}
std::optional<std::vector<MapRegion>> read_map_blocks(const Packet& p,const CircuitIdentity& id) {
    if (p.message!=MessageId{Frequency::low,409}) return {};
    PacketReader r(p.payload); if (r.uuid()!=id.agent) return {};
    r.u32(); const auto count=r.u8(); std::vector<MapRegion> regions;
    for (unsigned i=0;i<count;++i) {
        const auto x=r.u16(),y=r.u16(); auto name=string(r.variable1());
        MapRegion region; region.handle=(std::uint64_t(x)*256<<32) | (std::uint64_t(y)*256);
        region.access=r.u8(); r.u32(); r.u8(); region.agents=r.u8(); region.image=r.uuid();
        if (!name) return {}; region.name=std::move(*name); regions.push_back(std::move(region));
    }
    // Newer simulators add each region's size.
    if (!r.done()) {
        const auto sizes=r.u8();
        for (unsigned i=0;i<sizes;++i) {const auto sx=r.u16(),sy=r.u16(); if (i<regions.size()) {regions[i].size_x=sx;regions[i].size_y=sy;}}
    }
    if (!r.done()) return {}; return regions;
}
Packet map_block_request(const CircuitIdentity& id,std::uint16_t min_x,std::uint16_t max_x,std::uint16_t min_y,std::uint16_t max_y) {
    auto p=request(id,407); u32(p,2); u32(p,0); p.payload.push_back(0);
    for (const auto value:{min_x,max_x,min_y,max_y}) {p.payload.push_back(std::uint8_t(value));p.payload.push_back(std::uint8_t(value>>8));}
    return p;
}
Packet map_item_request(const CircuitIdentity& id,std::uint32_t type,std::uint64_t handle) {
    auto p=request(id,410); u32(p,2); u32(p,0); p.payload.push_back(0);
    u32(p,type); u32(p,std::uint32_t(handle)); u32(p,std::uint32_t(handle>>32)); return p;
}
std::optional<MapItems> read_map_items(const Packet& p,const CircuitIdentity& id) {
    if (p.message!=MessageId{Frequency::low,411}) return {};
    PacketReader r(p.payload); if (r.uuid()!=id.agent) return {};
    r.u32(); MapItems result; result.type=r.u32(); const auto count=r.u8();
    for (unsigned i=0;i<count;++i) {
        MapItem item; item.x=r.u32(); item.y=r.u32(); item.id=r.uuid(); item.extra=std::int32_t(r.u32()); item.extra2=std::int32_t(r.u32());
        auto name=string(r.variable1()); item.name=name.value_or(std::string{}); result.items.push_back(std::move(item));
    }
    if (!r.done()) return {}; return result;
}
Packet find_agent_request(const CircuitIdentity& id,const Uuid& prey) {
    Packet p; p.message={Frequency::low,256}; p.reliable=true;
    p.payload.insert(p.payload.end(),id.agent.begin(),id.agent.end()); p.payload.insert(p.payload.end(),prey.begin(),prey.end());
    u32(p,0); p.payload.push_back(1); p.payload.insert(p.payload.end(),16,std::uint8_t(0)); return p; // the simulator fills in the place
}
std::optional<AgentFound> read_find_agent(const Packet& p,const CircuitIdentity& id) {
    if (p.message!=MessageId{Frequency::low,256}) return {};
    PacketReader r(p.payload); if (r.uuid()!=id.agent) return {};
    AgentFound found; found.prey=r.uuid(); r.u32(); const auto count=r.u8(); if (!count) return {};
    found.x=std::bit_cast<double>(r.u64()); found.y=std::bit_cast<double>(r.u64());
    for (unsigned i=1;i<count;++i) {r.u64();r.u64();}
    if (!r.done() || !std::isfinite(found.x) || !std::isfinite(found.y)) return {}; return found;
}
Packet teleport_location_request(const CircuitIdentity& id,std::uint64_t handle,const Vec3& position,const Vec3& look_at) {
    auto p=request(id,63); u32(p,std::uint32_t(handle)); u32(p,std::uint32_t(handle>>32));
    for (float value:position) u32(p,std::bit_cast<std::uint32_t>(value));
    for (float value:look_at) u32(p,std::bit_cast<std::uint32_t>(value)); return p;
}
Packet teleport_landmark_request(const CircuitIdentity& id,const Uuid& asset) {auto p=request(id,65);p.payload.insert(p.payload.end(),asset.begin(),asset.end());return p;}
Packet teleport_lure_request(const CircuitIdentity& id,const Uuid& lure) {auto p=request(id,71);p.payload.insert(p.payload.end(),lure.begin(),lure.end());u32(p,1u<<2);return p;}
Packet teleport_cancel(const CircuitIdentity& id) { return request(id,72); }
std::optional<Movement> read_teleport_local(const Packet& p,const CircuitIdentity& id,std::uint64_t handle) {
    if (p.message!=MessageId{Frequency::low,64}) return {};
    PacketReader r(p.payload); Movement result; result.agent=r.uuid(); r.u32();
    result.position=r.vec3(); result.look_at=r.vec3(); r.u32(); result.region_handle=handle;
    if (!r.done() || result.agent!=id.agent || !valid_position(result.position) || !valid_position(result.look_at)) return {};
    return result;
}
static std::string teleport_failure_text(const std::string& reason,const std::vector<std::string>& alerts) {
    // An alert key says more than the reason, and the reference viewer prefers it: maturity blocks come only this way.
    for (const auto& key:alerts) {
        if (!key.starts_with("RegionEntryAccessBlocked") && !key.starts_with("TeleportEntryAccessBlocked")) continue;
        if (key.find("AdultsOnly")!=std::string::npos) return std::string("That region is rated Adult, and only adults may enter it.");
        if (key.find("PreferencesOutOfSync")!=std::string::npos) return std::string("Your maturity preference is out of step with the server. Try the teleport again.");
        return std::string("That region is rated above your maturity preference, so you can't enter it.");
    }
    static constexpr std::pair<std::string_view,std::string_view> messages[]{
        {"invalid_tport","Too many teleport attempts. Wait a minute and try again."},
        {"invalid_region_handoff","The region transfer failed. Please log in again."},
        {"blocked_tport","Teleporting is temporarily blocked. Please try again shortly."},
        {"nolandmark_tport","The landmark destination could not be found."},
        {"timeout_tport","The teleport connection timed out. Please try again."},
        {"NoHelpIslandTP","You cannot teleport back to Welcome Island."},
        {"noaccess_tport","You do not have access to this destination."},
        {"missing_attach_tport","Your attachments have not arrived yet. Please wait and try again."},
        {"too_many_uploads_tport","The region's asset queue is busy. Please try again in a few minutes."},
        {"expired_tport","The teleport request expired. Please try again."},
        {"expired_region_handoff","The region transfer timed out. Please try again."},
        {"preexisting_tport","Another teleport is already being processed. Please try again shortly."},
        {"no_host","The destination is unavailable or no longer exists."},
        {"no_inventory_host","The inventory service is unavailable."},
        {"MustGetAgeRegion","You must be at least 18 to enter this region."},
        {"RegionTPSpecialUsageBlocked","You do not meet the entry requirements for this Skill Gaming region."}
    };
    for (const auto& key:alerts) for (const auto& [code,message]:messages) if (key==code) return std::string(message);
    for (const auto& [code,message]:messages) if (reason==code) return std::string(message);
    // A full region is reported in words, not a code.
    std::string lower(reason); for (auto& c:lower) c=char(std::tolower(static_cast<unsigned char>(c)));
    if (lower.find("full")!=std::string::npos && (lower.find("region")!=std::string::npos || lower.find("sim")!=std::string::npos))
        return "The destination region is full. Try again in a little while.";
    return reason.empty() ? "The simulator could not complete the teleport." : reason;
}
std::optional<std::string> read_teleport_failed(const Packet& p,const CircuitIdentity& id) {
    if (p.message!=MessageId{Frequency::low,74}) return {};
    PacketReader r(p.payload); if (r.uuid()!=id.agent) return {};
    auto reason=string(r.variable1(),true); const auto count=r.u8();
    std::vector<std::string> alerts;
    for (unsigned i=0;i<count;++i) { if (auto key=string(r.variable1())) alerts.push_back(std::move(*key)); r.variable1(); }
    if (!r.done() || !reason) return {};
    return teleport_failure_text(*reason,alerts);
}
std::optional<std::string> read_teleport_failed(const Value& body,const Uuid& agent) {
    // Lenient on purpose: anything but another agent's failure must end the teleport, or it waits out the timeout.
    const auto* map=std::get_if<Value::Object>(&body.data); if (!map) return {};
    const auto block=[&](std::string_view key)->const Value::Array* {
        const auto it=map->find(key); return it==map->end() ? nullptr : std::get_if<Value::Array>(&it->second.data);
    };
    const auto text=[](const Value& item,std::string_view key)->std::optional<std::string> {
        const auto* fields=std::get_if<Value::Object>(&item.data); if (!fields) return {};
        const auto it=fields->find(key); const auto* value=it==fields->end() ? nullptr : std::get_if<std::string>(&it->second.data);
        if (!value) return {};
        return string(std::span(reinterpret_cast<const std::uint8_t*>(value->data()),value->size()),true);
    };
    std::string reason;
    if (const auto* info=block("Info"); info && !info->empty()) {
        if (const auto id=text(info->front(),"AgentID"); id && parse_uuid(*id)!=agent) return {};
        reason=text(info->front(),"Reason").value_or(std::string{});
    }
    std::vector<std::string> alerts;
    if (const auto* list=block("AlertInfo")) for (const auto& item:*list) if (auto key=text(item,"Message"); key && !key->empty()) alerts.push_back(std::move(*key));
    return teleport_failure_text(reason,alerts);
}
std::optional<TeleportFinish> read_teleport_finish(const Value& body,const Uuid& agent) {
    const auto* map=std::get_if<Value::Object>(&body.data); if (!map) return {};
    const auto info=map->find("Info"); if (info==map->end()) return {};
    const auto* list=std::get_if<Value::Array>(&info->second.data); if (!list || list->size()!=1) return {};
    const auto* block=std::get_if<Value::Object>(&list->front().data); if (!block) return {};
    auto text=[&](const char* key)->const std::string* {
        const auto it=block->find(key); return it==block->end() ? nullptr : std::get_if<std::string>(&it->second.data);
    };
    const auto* id=text("AgentID"),*ip=text("SimIP"),*handle=text("RegionHandle"),*seed=text("SeedCapability");
    const auto port_entry=block->find("SimPort");
    const auto* port=port_entry==block->end() ? nullptr : std::get_if<std::int64_t>(&port_entry->second.data);
    if (!id || parse_uuid(*id)!=agent || !ip || !handle || !seed || !port || *port<=0 || *port>65535 ||
        seed->size()>2048 || !parse_https_url_utf8(*seed)) return {};
    auto ip_bytes=decode_base64(*ip,4),handle_bytes=decode_base64(*handle,8);
    if (!ip_bytes || ip_bytes->size()!=4 || !handle_bytes || handle_bytes->size()!=8) return {};
    TeleportFinish result; result.seed=*seed; result.port=std::uint16_t(*port);
    for (unsigned i=0;i<4;++i) { if (i) result.address+='.'; result.address+=std::to_string((*ip_bytes)[i]); }
    for (auto byte:*handle_bytes) result.handle=(result.handle<<8)|byte;
    return result;
}

std::optional<SimulatorNotice> read_simulator_notice(std::string_view name,const Value& body,const CircuitIdentity& identity) {
    using Kind=SimulatorNotice::Kind;
    const auto field=[](const Value& value,std::string_view key) -> const Value* {
        const auto* map=std::get_if<Value::Object>(&value.data);
        if (!map) return nullptr;
        const auto it=map->find(key);
        return it==map->end() ? nullptr : &it->second;
    };
    const auto block=[&](std::string_view name) -> const Value* {
        const auto* value=field(body,name);
        const auto* list=value ? std::get_if<Value::Array>(&value->data) : nullptr;
        return list && list->size()==1 ? &list->front() : nullptr;
    };
    const auto str=[&](const Value& value,std::string_view key) -> const std::string* {
        const auto* item=field(value,key);
        return item ? std::get_if<std::string>(&item->data) : nullptr;
    };
    const auto seed=[&](const Value& value,std::string_view key) -> const std::string* {
        const auto* url=str(value,key);
        return url && url->size()<=2048 && parse_https_url_utf8(*url) ? url : nullptr;
    };
    if (name=="EstablishAgentCommunication") {
        const auto* agent=str(body,"agent-id");
        const auto* host=str(body,"sim-ip-and-port");
        const auto* url=seed(body,"seed-capability");
        if (!agent || parse_uuid(*agent)!=identity.agent || !host || !url || host->size()>21) return {};
        const auto colon=host->find(':');
        if (colon==std::string::npos || colon==0 || colon>15) return {};
        unsigned port=0;
        const auto end=host->data()+host->size();
        const auto [parsed,error]=std::from_chars(host->data()+colon+1,end,port);
        if (parsed!=end || error!=std::errc{} || !port || port>65535) return {};
        return SimulatorNotice{Kind::seed,{host->substr(0,colon),*url,std::uint16_t(port),0}};
    }
    const bool crossing=name=="CrossedRegion";
    if (!crossing && name!="EnableSimulator") return {};
    const auto* data=block(crossing ? "RegionData" : "SimulatorInfo");
    if (!data) return {};
    TeleportFinish endpoint;
    if (crossing) {
        const auto* agent_data=block("AgentData");
        if (!agent_data) return {};
        const auto* agent=str(*agent_data,"AgentID");
        const auto* session=str(*agent_data,"SessionID");
        const auto* url=seed(*data,"SeedCapability");
        if (!agent || !session || parse_uuid(*agent)!=identity.agent || parse_uuid(*session)!=identity.session || !url) return {};
        endpoint.seed=*url;
    }
    const auto* ip=str(*data,crossing ? "SimIP" : "IP");
    const auto* handle=str(*data,crossing ? "RegionHandle" : "Handle");
    const auto* port_field=field(*data,crossing ? "SimPort" : "Port");
    const auto* port=port_field ? std::get_if<std::int64_t>(&port_field->data) : nullptr;
    if (!ip || !handle || !port || *port<=0 || *port>65535) return {};
    const auto ip_bytes=decode_base64(*ip,4), handle_bytes=decode_base64(*handle,8);
    if (!ip_bytes || ip_bytes->size()!=4 || !handle_bytes || handle_bytes->size()!=8) return {};
    endpoint.port=std::uint16_t(*port);
    for (const auto byte:*ip_bytes) {
        if (!endpoint.address.empty()) endpoint.address+='.';
        endpoint.address+=std::to_string(byte);
    }
    for (const auto byte:*handle_bytes) endpoint.handle=(endpoint.handle<<8)|byte;
    return SimulatorNotice{crossing ? Kind::cross : Kind::enable,std::move(endpoint)};
}

}
