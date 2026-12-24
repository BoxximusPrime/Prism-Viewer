#include "voice_protocol.h"
#include "session_xml.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>

namespace prism::voice {
namespace {
std::string escape(std::string_view text) {
    std::string out;out.reserve(text.size()+16);
    for (char c:text) switch (c) {
        case '&': out+="&amp;"; break;
        case '<': out+="&lt;"; break;
        case '>': out+="&gt;"; break;
        default: out+=c;
    }
    return out;
}
const std::string server_type="<key>voice_server_type</key><string>webrtc</string>";
std::string session_key(std::string_view session) { return "<key>viewer_session</key><uuid>"+escape(session)+"</uuid>"; }
std::optional<AgentId> parse_agent(std::string_view text) {
    AgentId id{};std::size_t digits=0;
    for (char c:text) {
        if (c=='-') continue;
        int v=c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : c>='A' && c<='F' ? c-'A'+10 : -1;
        if (v<0 || digits>=32) return {};
        id[digits/2]=std::uint8_t(digits%2 ? id[digits/2]|v : v<<4);++digits;
    }
    if (digits!=32) return {};
    return id;
}
const session::Value* member(const session::Value& value,std::string_view key) {
    const auto* object=std::get_if<session::Value::Object>(&value.data);
    if (!object) return nullptr;
    const auto found=object->find(key);
    return found==object->end() ? nullptr : &found->second;
}
const std::string* text(const session::Value* value) { return value ? std::get_if<std::string>(&value->data) : nullptr; }
// Whole centimetres and hundredths, cut toward zero as the reference viewer does.
nlohmann::json vector_json(const std::array<double,3>& p) {
    return {{"x",std::int64_t(p[0]*100)},{"y",std::int64_t(p[1]*100)},{"z",std::int64_t(p[2]*100)}};
}
nlohmann::json rotation_json(const std::array<float,4>& q) {
    return {{"x",int(q[0]*100)},{"y",int(q[1]*100)},{"z",int(q[2]*100)},{"w",int(q[3]*100)}};
}
}

std::string provision_request(std::string_view offer_sdp, std::optional<std::int32_t> parcel_local_id) {
    return "<llsd><map><key>jsep</key><map><key>type</key><string>offer</string><key>sdp</key><string>"+escape(offer_sdp)+"</string></map>"+
        (parcel_local_id ? "<key>parcel_local_id</key><integer>"+std::to_string(*parcel_local_id)+"</integer>" : std::string())+
        "<key>channel_type</key><string>local</string>"+server_type+"</map></llsd>";
}
std::string logout_request(std::string_view viewer_session) {
    return "<llsd><map><key>logout</key><boolean>true</boolean>"+session_key(viewer_session)+server_type+"</map></llsd>";
}
std::string candidates_request(std::span<const Candidate> candidates, std::string_view viewer_session) {
    std::string body="<llsd><map><key>candidates</key><array>";
    for (const auto& c:candidates)
        body+="<map><key>sdpMid</key><string>"+escape(c.mid)+"</string><key>sdpMLineIndex</key><integer>"+std::to_string(c.mline)+
              "</integer><key>candidate</key><string>"+escape(c.text)+"</string></map>";
    return body+"</array>"+session_key(viewer_session)+server_type+"</map></llsd>";
}
std::string candidates_done_request(std::string_view viewer_session) {
    return "<llsd><map><key>candidate</key><map><key>completed</key><boolean>true</boolean></map>"+session_key(viewer_session)+server_type+"</map></llsd>";
}
std::optional<Answer> read_provision_reply(std::string_view llsd) {
    const auto value=session::parse_llsd(llsd);
    if (!value) return {};
    const auto* jsep=member(*value,"jsep");
    const auto* type=jsep ? text(member(*jsep,"type")) : nullptr;
    const auto* sdp=jsep ? text(member(*jsep,"sdp")) : nullptr;
    const auto* session=text(member(*value,"viewer_session"));
    if (!type || *type!="answer" || !sdp || sdp->empty() || !session || session->empty()) return {};
    return Answer{*sdp,*session};
}

namespace {
std::string agent_text(const AgentId& agent) {
    constexpr char hex[]="0123456789abcdef";std::string id;
    for (unsigned i=0;i<16;++i) {if (i==4 || i==6 || i==8 || i==10) id+='-';id+=hex[agent[i]>>4];id+=hex[agent[i]&15];}
    return id;
}
}
std::string mute_message(std::span<const std::pair<AgentId,bool>> changes) {
    nlohmann::json people=nlohmann::json::object();
    for (const auto& [agent,mute]:changes) people[agent_text(agent)]=mute;
    return nlohmann::json{{"m",people}}.dump();
}
std::string gain_message(std::span<const std::pair<AgentId,float>> changes) {
    // The server's scale has normal at 110 and the loudest at 220.
    nlohmann::json people=nlohmann::json::object();
    for (const auto& [agent,gain]:changes) people[agent_text(agent)]=unsigned(std::clamp(gain,0.f,2.f)*110.f+.5f);
    return nlohmann::json{{"ug",people}}.dump();
}
std::string join_message(bool primary) {
    return primary ? R"({"j":{"p":true}})" : R"({"j":{}})";
}
std::string position_message(const Pose& speaker, const Pose& listener) {
    // The server ignores a listener further than 50 m from the speaker; keep it on the line between them.
    auto ear=listener.position;
    const double dx=ear[0]-speaker.position[0], dy=ear[1]-speaker.position[1], dz=ear[2]-speaker.position[2];
    const double distance=std::sqrt(dx*dx+dy*dy+dz*dz);
    if (distance>50.0) {const double k=50.0/distance;ear={speaker.position[0]+dx*k,speaker.position[1]+dy*k,speaker.position[2]+dz*k};}
    const nlohmann::json message{{"sp",vector_json(speaker.position)},{"sh",rotation_json(speaker.rotation)},{"lp",vector_json(ear)},{"lh",rotation_json(listener.rotation)}};
    return message.dump();
}
std::vector<ParticipantUpdate> read_server_message(std::string_view json) {
    std::vector<ParticipantUpdate> updates;
    const auto message=nlohmann::json::parse(json,nullptr,false);
    if (!message.is_object()) return updates;
    for (const auto& [key,value]:message.items()) {
        const auto agent=parse_agent(key);
        if (!agent || !value.is_object()) continue;
        ParticipantUpdate update;update.agent=*agent;
        if (const auto j=value.find("j");j!=value.end() && j->is_object()) {
            update.joined=true;
            if (const auto p=j->find("p");p!=j->end() && p->is_boolean()) update.primary=p->get<bool>();
        }
        if (const auto l=value.find("l");l!=value.end() && l->is_boolean()) update.left=l->get<bool>();
        if (const auto p=value.find("p");p!=value.end() && p->is_number()) update.power=std::clamp(p->get<float>()/128.f,0.f,1.f);
        if (const auto v=value.find("v");v!=value.end() && v->is_boolean()) update.speaking=v->get<bool>();
        updates.push_back(update);
    }
    return updates;
}

bool region_contains(RegionHandle region, double x, double y) {
    const double left=double(region>>32), bottom=double(std::uint32_t(region));
    return x>=left && x<left+256.0 && y>=bottom && y<bottom+256.0;
}
std::vector<RegionHandle> voice_regions(const std::array<double,3>& speaker, std::span<const RegionHandle> known) {
    std::vector<RegionHandle> regions;
    const auto add=[&](double x,double y) {
        for (const auto handle:known) if (region_contains(handle,x,y) && std::find(regions.begin(),regions.end(),handle)==regions.end()) {regions.push_back(handle);return;}
    };
    add(speaker[0],speaker[1]);
    constexpr double reach=100.0, diagonal=reach*0.70710678;
    for (const auto& [x,y]:std::initializer_list<std::pair<double,double>>{{0,reach},{diagonal,diagonal},{reach,0},{diagonal,-diagonal},{0,-reach},{-diagonal,-diagonal},{-reach,0},{-diagonal,diagonal}})
        add(speaker[0]+x,speaker[1]+y);
    return regions;
}
std::string stun_servers(std::string_view grid) {
    const std::string name=grid.empty() ? std::string("agni") : std::string(grid);
    std::string list="stun:stun1."+name+".secondlife.io:3478\nstun:stun2."+name+".secondlife.io:3478";
    if (name=="agni") list+="\nstun:stun3.agni.secondlife.io:3478";
    return list;
}
}
