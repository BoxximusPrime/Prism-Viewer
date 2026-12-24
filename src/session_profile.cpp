#include "session_messages.h"
#include "session_xml.h"
#include "packet_reader.h"
#include "inventory.h"
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <initializer_list>

namespace prism::session {
std::optional<AvatarProfileImage> read_avatar_profile_llsd(std::string_view xml,const Uuid& expected) {
    auto root=parse_llsd(xml);const auto* object=root?std::get_if<Value::Object>(&root->data):nullptr;if(!object)return {};
    const auto string=[](const Value::Object& o,const char* key) {
        auto it=o.find(key);const auto* s=it==o.end()?nullptr:std::get_if<std::string>(&it->second.data);return s?*s:std::string{};
    };
    auto id=parse_uuid(string(*object,"id"));if(!id || *id!=expected || expected==Uuid{})return {};
    AvatarProfileImage result;result.avatar=*id;result.extended=true;
    result.image=parse_uuid(string(*object,"sl_image_id")).value_or(Uuid{});
    result.first_life_image=parse_uuid(string(*object,"fl_image_id")).value_or(Uuid{});
    result.partner=parse_uuid(string(*object,"partner_id")).value_or(Uuid{});
    result.about=string(*object,"sl_about_text");result.first_life=string(*object,"fl_about_text");
    if(const auto online=object->find("online");online!=object->end())if(const auto* on=std::get_if<bool>(&online->second.data))result.online=*on;
    const auto hidden=object->find("hide_age");
    if(hidden==object->end() || !std::holds_alternative<bool>(hidden->second.data) || !std::get<bool>(hidden->second.data))result.member_since=string(*object,"member_since");
    for(const auto* key:{"groups","picks"}) {
        auto it=object->find(key);const auto* entries=it==object->end()?nullptr:std::get_if<Value::Array>(&it->second.data);
        if(!entries)continue;if(entries->size()>1024)return {};
        for(const auto& entry:*entries)if(const auto* item=std::get_if<Value::Object>(&entry.data)) {
            auto name=string(*item,"name");
            if(std::string_view(key)=="groups")result.groups.push_back(std::move(name));
            else if(auto pick=parse_uuid(string(*item,"id"));pick && *pick!=Uuid{})result.picks.emplace_back(*pick,std::move(name));
        }
    }
    return result;
}
std::optional<LandmarkAsset> parse_landmark_asset(std::string_view text) {
    // "Landmark version 2", then "region_id <uuid>" and "local_pos <x> <y> <z>", one per line.
    if (text.size()>4096 || !text.starts_with("Landmark version ")) return {};
    LandmarkAsset result;bool region=false,position=false;
    for (std::size_t at=0;at<text.size();) {
        auto end=text.find('\n',at);if (end==text.npos) end=text.size();
        auto line=text.substr(at,end-at);at=end+1;
        while (!line.empty() && (line.back()=='\r' || line.back()==' ')) line.remove_suffix(1);
        if (line.starts_with("region_id ")) {auto id=parse_uuid(line.substr(10));if (!id) return {};result.region=*id;region=*id!=Uuid{};}
        else if (line.starts_with("local_pos ")) {
            auto rest=line.substr(10);
            for (auto& value:result.position) {
                while (!rest.empty() && rest.front()==' ') rest.remove_prefix(1);
                float v=0;const auto [stop,error]=std::from_chars(rest.data(),rest.data()+rest.size(),v);
                if (error!=std::errc{} || !std::isfinite(v) || std::abs(v)>1048576.f) return {};
                value=v;rest.remove_prefix(std::size_t(stop-rest.data()));
            }
            position=true;
        }
    }
    if (!region || !position) return {};
    return result;
}
std::string remote_parcel_request_body(const Uuid& region,const Vec3& position) {
    std::string result="<llsd><map><key>location</key><array>";
    for (const auto value:position) {char text[48];std::snprintf(text,sizeof(text),"%.3f",double(value));result+="<real>";result+=text;result+="</real>";}
    result+="</array><key>region_id</key><uuid>"+inventory_uuid(region)+"</uuid></map></llsd>";
    return result;
}
std::string remote_parcel_request_body(std::uint64_t region_handle,const Vec3& position) {
    std::string result="<llsd><map><key>location</key><array>";
    for (const auto value:position) {char text[48];std::snprintf(text,sizeof(text),"%.3f",double(value));result+="<real>";result+=text;result+="</real>";}
    // The handle is an LLSD binary: eight bytes, most significant first, in base64.
    static constexpr char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::uint8_t bytes[9]{};for (int i=0;i<8;++i)bytes[i]=std::uint8_t(region_handle>>(56-8*i));
    std::string encoded;
    for (int i=0;i<9;i+=3) {
        const unsigned group=(unsigned(bytes[i])<<16)|(unsigned(bytes[i+1])<<8)|bytes[i+2];
        encoded+=alphabet[(group>>18)&63];encoded+=alphabet[(group>>12)&63];encoded+=i<6 ? alphabet[(group>>6)&63] : '=';encoded+=i<6 ? alphabet[group&63] : '=';
    }
    result+="</array><key>region_handle</key><binary encoding=\"base64\">"+encoded+"</binary></map></llsd>";
    return result;
}
std::optional<Uuid> read_remote_parcel_reply(std::string_view llsd) {
    auto root=parse_llsd(llsd);const auto* object=root?std::get_if<Value::Object>(&root->data):nullptr;if (!object) return {};
    const auto found=object->find("parcel_id");const auto* text=found==object->end()?nullptr:std::get_if<std::string>(&found->second.data);
    auto id=text?parse_uuid(*text):std::nullopt;if (!id || *id==Uuid{}) return {};
    return id;
}
namespace {
Packet generic_message(const CircuitIdentity& identity,std::string_view method,std::initializer_list<std::string> parameters) {
    Packet p;p.message={Frequency::low,261};p.reliable=true;
    auto uuid=[&](const Uuid& id){p.payload.insert(p.payload.end(),id.begin(),id.end());};
    auto string=[&](std::string_view s){p.payload.push_back(std::uint8_t(s.size()+1));p.payload.insert(p.payload.end(),s.begin(),s.end());p.payload.push_back(0);};
    uuid(identity.agent);uuid(identity.session);uuid({});string(method);uuid({});
    p.payload.push_back(std::uint8_t(parameters.size()));
    for (const auto& parameter:parameters) string(parameter);
    return p;
}
}
Packet avatar_pick_request(const CircuitIdentity& identity,const Uuid& avatar,const Uuid& pick) {
    return generic_message(identity,"pickinforequest",{inventory_uuid(avatar),inventory_uuid(pick)});
}
std::optional<Packet> pick_edit(const CircuitIdentity& identity,const PickEdit& edit) {
    if(edit.id==Uuid{} || edit.name.size()>254 || edit.description.size()>1022 || edit.name.find('\0')!=std::string::npos || edit.description.find('\0')!=std::string::npos)return {};
    Packet p;p.reliable=true;
    auto uuid=[&](const Uuid& id){p.payload.insert(p.payload.end(),id.begin(),id.end());};
    uuid(identity.agent);uuid(identity.session);uuid(edit.id);
    if(edit.kind==PickEdit::Kind::remove){p.message={Frequency::low,186};return p;}
    p.message={Frequency::low,185};
    uuid(identity.agent);p.payload.push_back(0);uuid({}); // creator; not a top pick; the parcel is found from the position
    p.payload.push_back(std::uint8_t(edit.name.size()+1));p.payload.insert(p.payload.end(),edit.name.begin(),edit.name.end());p.payload.push_back(0);
    const auto length=std::uint16_t(edit.description.size()+1);p.payload.push_back(std::uint8_t(length));p.payload.push_back(std::uint8_t(length>>8));
    p.payload.insert(p.payload.end(),edit.description.begin(),edit.description.end());p.payload.push_back(0);
    uuid(edit.snapshot);
    for(const double v:edit.global){const auto bits=std::bit_cast<std::uint64_t>(v);for(int i=0;i<8;++i)p.payload.push_back(std::uint8_t(bits>>(8*i)));}
    for(int i=0;i<4;++i)p.payload.push_back(0); // sort order
    p.payload.push_back(1);                     // enabled
    return p;
}
Packet friend_presence_request(const CircuitIdentity& identity,const Uuid& peer) {
    return generic_message(identity,"requestonlinenotification",{inventory_uuid(peer)});
}
Packet grant_user_rights(const CircuitIdentity& identity,const Uuid& peer,std::int32_t rights) {
    Packet p;p.message={Frequency::low,320};p.reliable=true;
    auto uuid=[&](const Uuid& id){p.payload.insert(p.payload.end(),id.begin(),id.end());};
    uuid(identity.agent);uuid(identity.session);p.payload.push_back(1);uuid(peer);
    for(int i=0;i<4;++i)p.payload.push_back(std::uint8_t(std::uint32_t(rights)>>(8*i)));
    return p;
}
Packet terminate_friendship(const CircuitIdentity& identity,const Uuid& peer) {
    Packet p;p.message={Frequency::low,300};p.reliable=true;
    for(const auto* id:{&identity.agent,&identity.session,&peer})p.payload.insert(p.payload.end(),id->begin(),id->end());
    return p;
}
std::optional<Uuid> read_terminate_friendship(const Packet& p) {
    if(p.message!=MessageId{Frequency::low,300})return {};
    PacketReader r(p.payload);r.uuid();r.uuid();const auto other=r.uuid();
    if(!r.done() || other==Uuid{})return {};
    return other;
}
std::optional<UserRights> read_user_rights(const Packet& p) {
    if(p.message!=MessageId{Frequency::low,321})return {};
    PacketReader r(p.payload);UserRights result;result.agent=r.uuid();
    const auto count=r.u8();
    for(unsigned i=0;i<count;++i){const auto related=r.uuid();const auto rights=std::int32_t(r.u32());result.rights.emplace_back(related,rights);}
    if(!r.done() || result.agent==Uuid{})return {};
    return result;
}
std::optional<Packet> avatar_picker_request(const CircuitIdentity& identity,const Uuid& query,std::string_view name) {
    if(name.size()<3 || name.size()>254 || name.find('\0')!=std::string_view::npos)return {};
    Packet p;p.message={Frequency::low,26};p.reliable=true;
    auto uuid=[&](const Uuid& id){p.payload.insert(p.payload.end(),id.begin(),id.end());};
    uuid(identity.agent);uuid(identity.session);uuid(query);
    p.payload.push_back(std::uint8_t(name.size()+1));p.payload.insert(p.payload.end(),name.begin(),name.end());p.payload.push_back(0);
    return p;
}
std::optional<AvatarPickerReply> read_avatar_picker_reply(const Packet& p,const CircuitIdentity& identity) {
    if(p.message!=MessageId{Frequency::low,28})return {};
    PacketReader r(p.payload);const auto agent=r.uuid();AvatarPickerReply result;result.query=r.uuid();
    const auto string=[](auto bytes){if(!bytes.empty() && bytes.back()==0)bytes=bytes.first(bytes.size()-1);return std::string(bytes.begin(),bytes.end());};
    const auto count=r.u8();
    for(unsigned i=0;i<count;++i) {
        const auto id=r.uuid();auto first=string(r.variable1());const auto last=string(r.variable1());
        if(id==Uuid{})continue; // "no one found"
        if(!last.empty() && last!="Resident")first+=' '+last;
        result.avatars.emplace_back(id,std::move(first));
    }
    if(!r.done() || agent!=identity.agent)return {};
    return result;
}
std::optional<AvatarPick> read_avatar_pick(const Packet& p,const CircuitIdentity& identity) {
    if(p.message!=MessageId{Frequency::low,184})return {};
    PacketReader r(p.payload);const auto agent=r.uuid();AvatarPick result;result.id=r.uuid();result.avatar=r.uuid();r.u8();r.uuid();
    const auto string=[](auto bytes){if(!bytes.empty() && bytes.back()==0)bytes=bytes.first(bytes.size()-1);return std::string(bytes.begin(),bytes.end());};
    result.name=string(r.variable1());result.description=string(r.variable2());result.image=r.uuid();
    r.variable1();r.variable1();result.region=string(r.variable1());
    for(auto& value:result.global)value=std::bit_cast<double>(r.u64());r.u32();r.u8();
    if(!r.done() || agent!=identity.agent || result.avatar==Uuid{} || result.id==Uuid{})return {};
    for(unsigned i=0;i<3;++i)if(!std::isfinite(result.global[i]) || result.global[i]<(i==2?-65536.:0.) || result.global[i]>(i==2?65536.:4294967295.))return {};
    return result;
}
}
