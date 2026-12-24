#include "group_chat.h"
#include "packet_reader.h"
#include "inventory.h"
#include "session_xml.h"
#include <algorithm>
#include <cmath>

namespace prism::session {
namespace {
using Kind=GroupChatEvent::Kind;
constexpr MessageId instant_message{Frequency::low,254};
constexpr std::uint8_t dialog_group_start=15,dialog_conference_start=16,dialog_say=17,dialog_leave=18;
constexpr std::size_t most_people=2000,most_lines=200,most_text=4096;

const Value* field(const Value::Object& map,std::string_view key) {const auto it=map.find(key);return it==map.end() ? nullptr : &it->second;}
const Value::Object* object(const Value* value) {return value ? std::get_if<Value::Object>(&value->data) : nullptr;}
std::string text(const Value* value,std::size_t most=most_text) {
    const auto* string=value ? std::get_if<std::string>(&value->data) : nullptr;if(!string)return {};
    auto result=string->substr(0,most);std::erase(result,'\0');return result;
}
Uuid uuid(const Value* value) {return parse_uuid(text(value,64)).value_or(Uuid{});}
std::int64_t number(const Value* value) {
    if(!value)return 0;
    if(const auto* integer=std::get_if<std::int64_t>(&value->data))return *integer;
    if(const auto* real=std::get_if<double>(&value->data))return std::isfinite(*real) && std::abs(*real)<1e15 ? std::int64_t(*real) : 0;
    return 0;
}
std::optional<bool> flag(const Value* value) {
    if(!value)return {};
    if(const auto* on=std::get_if<bool>(&value->data))return *on;
    if(const auto* integer=std::get_if<std::int64_t>(&value->data))return *integer!=0;
    return {};
}
// A session's name comes as the bytes of a C string.
std::string title_of(std::span<const std::uint8_t> bytes) {
    std::string name;for(const auto byte:bytes) {if(!byte || name.size()>=255)break;name+=char(byte);}
    return name;
}
void details(const Value::Object& info,GroupChatMember& member) {
    member.moderator=flag(field(info,"is_moderator"));
    if(const auto* mutes=object(field(info,"mutes")))member.muted=flag(field(*mutes,"text"));
}
// Everyone in the session: agent_info, or the older list of ids alone.
bool everyone(const Value::Object& body,std::vector<GroupChatMember>& members) {
    if(const auto* people=object(field(body,"agent_info"))) {
        for(const auto& [key,value]:*people) {
            const auto id=parse_uuid(key);if(!id || members.size()>=most_people)continue;
            GroupChatMember member;member.id=*id;if(const auto* info=object(&value))details(*info,member);
            members.push_back(member);
        }
        return true;
    }
    if(const auto* list=field(body,"agents"))if(const auto* ids=std::get_if<Value::Array>(&list->data)) {
        for(const auto& value:*ids)if(const auto id=uuid(&value);id!=Uuid{} && members.size()<most_people)members.push_back({id});
        return true;
    }
    return false;
}
// The server's error codes in words.
std::string reason(std::string_view code) {
    if(code=="insufficient_perms_error")return "You do not have permission to do that.";
    if(code=="session_does_not_exist_error")return "This chat no longer exists.";
    if(code=="no_ability_error" || code=="no_ability" || code=="close_on_no_ability")return "Your role in the group does not allow this chat.";
    if(code=="not_a_mod_error")return "Only a moderator can do that.";
    if(code=="muted" || code=="muted_error")return "A moderator turned off your text chat.";
    if(code=="removed" || code=="removed_from_group")return "You are no longer in the group.";
    return {};
}
struct Writer {
    std::vector<std::uint8_t> bytes;
    void u8(std::uint8_t value) {bytes.push_back(value);}
    void u16(std::size_t value) {u8(std::uint8_t(value));u8(std::uint8_t(value>>8));}
    void zeros(std::size_t count) {bytes.insert(bytes.end(),count,0);}
    void uuid(const Uuid& value) {bytes.insert(bytes.end(),value.begin(),value.end());}
    void add(std::string_view value) {bytes.insert(bytes.end(),value.begin(),value.end());u8(0);}
};
}

std::optional<GroupChatEvent> read_group_chat_event(std::string_view name,const Value& value) {
    const auto* body=object(&value);if(!body)return {};
    GroupChatEvent event;
    if(name=="ChatterBoxInvitation") {
        if(const auto* message=object(field(*body,"instantmessage"))) {
            const auto* params=object(field(*message,"message_params"));if(!params)return {};
            event.kind=Kind::message;event.invited=true;
            event.session=uuid(field(*params,"id"));event.from=uuid(field(*params,"from_id"));
            event.name=text(field(*params,"from_name"),255);event.text=text(field(*params,"message"));
            event.timestamp=std::uint32_t(std::clamp<std::int64_t>(number(field(*params,"timestamp")),0,0xffffffffll));
            if(const auto* data=object(field(*params,"data")))
                if(const auto bucket=decode_base64(text(field(*data,"binary_bucket")),most_text))event.title=title_of(*bucket);
            return event.session!=Uuid{} && event.from!=Uuid{} ? std::optional(std::move(event)) : std::nullopt;
        }
        if(!field(*body,"immediate"))return {};
        event.kind=Kind::started;event.invited=true;event.session=uuid(field(*body,"session_id"));event.title=text(field(*body,"session_name"),255);
        event.from=uuid(field(*body,"from_id"));event.name=text(field(*body,"from_name"),255);
    } else if(name=="ChatterBoxSessionStartReply") {
        event.previous=uuid(field(*body,"temp_session_id"));event.session=uuid(field(*body,"session_id"));
        if(!flag(field(*body,"success")).value_or(false)) {
            event.kind=Kind::failed;event.closed=true;event.session=event.previous;
            event.text=reason(text(field(*body,"error"),64));if(event.text.empty())event.text="The chat could not be started.";
        } else {
            event.kind=Kind::started;event.whole=everyone(*body,event.members);
            if(const auto* info=object(field(*body,"session_info")))event.title=text(field(*info,"session_name"),255);
        }
    } else if(name=="ChatterBoxSessionAgentListUpdates") {
        event.kind=Kind::members;event.session=uuid(field(*body,"session_id"));
        if(const auto* updates=object(field(*body,"agent_updates"))) {
            for(const auto& [key,change]:*updates) {
                const auto id=parse_uuid(key);const auto* map=object(&change);if(!id || !map || event.members.size()>=most_people)continue;
                GroupChatMember member;member.id=*id;member.left=text(field(*map,"transition"),16)=="LEAVE";
                if(const auto* info=object(field(*map,"info")))details(*info,member);
                event.members.push_back(member);
            }
        } else if(const auto* older=object(field(*body,"updates")))
            for(const auto& [key,change]:*older)if(const auto id=parse_uuid(key);id && event.members.size()<most_people)event.members.push_back({*id,text(&change,16)=="LEAVE"});
        if(event.members.empty())return {};
    } else if(name=="ChatterBoxSessionEventReply") {
        if(flag(field(*body,"success")).value_or(true))return {};
        event.kind=Kind::failed;event.session=uuid(field(*body,"session_id"));
        const auto code=text(field(*body,"error"),64),what=text(field(*body,"event"),64);
        event.text=reason(code);event.closed=code=="session_does_not_exist_error";
        if(event.text.empty())event.text=what=="message" ? "Message not sent." : what=="add" ? "They could not be added." : "That could not be done.";
    } else if(name=="ForceCloseChatterBoxSession") {
        event.kind=Kind::closed;event.session=uuid(field(*body,"session_id"));
        event.text=reason(text(field(*body,"reason"),64));if(event.text.empty())event.text="This chat has ended.";
    } else return {};
    return event.session!=Uuid{} ? std::optional(std::move(event)) : std::nullopt;
}

std::optional<GroupChatEvent> read_group_chat_message(const Packet& packet) {
    if(packet.message!=instant_message)return {};
    PacketReader r(packet.payload);GroupChatEvent event;
    event.from=r.uuid();r.uuid();r.u8();r.uuid();r.u32();r.uuid();r.vec3();r.u8();
    const auto dialog=r.u8();event.session=r.uuid();event.timestamp=r.u32();
    const auto name=r.variable1(),message=r.variable2(),bucket=r.variable2();
    if(!r.ok() || dialog!=dialog_say || event.session==Uuid{} || message.size()>most_text)return {};
    event.name=title_of(name);event.title=title_of(bucket);
    event.text.assign(message.begin(),std::ranges::find(message,std::uint8_t(0)));
    return event.text.empty() ? std::nullopt : std::optional(std::move(event));
}

std::optional<Packet> group_chat_packet(const CircuitIdentity& id,std::string_view sender,const GroupChatCommand& command) {
    using What=GroupChatCommand::Kind;
    const bool says=command.kind==What::say;
    if(command.session==Uuid{} || sender.size()>254 || sender.find('\0')!=sender.npos || command.text.size()>1023 || command.text.find('\0')!=std::string::npos ||
       says==command.text.empty() || (command.kind==What::start_conference && (command.people.empty() || command.people.size()>40)))return {};
    Writer w;w.uuid(id.agent);w.uuid(id.session);
    w.u8(0);w.uuid(command.to);w.zeros(4+16+12);
    w.u8(0);w.u8(command.kind==What::start_group ? dialog_group_start : command.kind==What::start_conference ? dialog_conference_start : says ? dialog_say : dialog_leave);
    w.uuid(command.session);w.zeros(4);
    w.u8(std::uint8_t(sender.size()+1));w.add(sender);
    w.u16(command.text.size()+1);w.add(command.text);
    if(command.kind==What::start_conference) {w.u16(command.people.size()*16);for(const auto& person:command.people)w.uuid(person);}
    else {w.u16(1);w.u8(0);}
    w.zeros(5);
    Packet packet;packet.message=instant_message;packet.reliable=true;packet.payload=std::move(w.bytes);return packet;
}

std::string group_chat_body(const GroupChatRequest& request) {
    using What=GroupChatRequest::Kind;
    static constexpr const char* methods[]{"start conference","accept invitation","invite","fetch history","mute update"};
    std::string body=std::string("<llsd><map><key>method</key><string>")+methods[std::size_t(request.kind)]+"</string><key>session-id</key><uuid>"+inventory_uuid(request.session)+"</uuid>";
    if(request.kind==What::start_conference || request.kind==What::invite) {
        body+="<key>params</key><array>";for(const auto& person:request.people)body+="<uuid>"+inventory_uuid(person)+"</uuid>";body+="</array>";
        if(request.kind==What::start_conference)body+="<key>alt_params</key><map><key>voice_server_type</key><string>webrtc</string></map>";
    } else if(request.kind==What::mute)
        body+="<key>params</key><map><key>agent_id</key><uuid>"+inventory_uuid(request.people.empty() ? Uuid{} : request.people.front())+
            "</uuid><key>mute_info</key><map><key>text</key><boolean>"+(request.on ? "true" : "false")+"</boolean></map></map>";
    return body+"</map></llsd>";
}

std::optional<GroupChatEvent> read_group_chat_reply(const GroupChatRequest& request,std::string_view llsd) {
    const auto parsed=parse_llsd(llsd);if(!parsed)return {};
    GroupChatEvent event;event.session=request.session;
    if(request.kind==GroupChatRequest::Kind::accept) {
        const auto* body=object(&*parsed);event.kind=Kind::members;event.whole=true;
        return body && everyone(*body,event.members) && !event.members.empty() ? std::optional(std::move(event)) : std::nullopt;
    }
    if(request.kind!=GroupChatRequest::Kind::history)return {};
    const auto* lines=std::get_if<Value::Array>(&parsed->data);if(!lines)return {};
    event.kind=Kind::history;
    for(std::size_t i=lines->size()>most_lines ? lines->size()-most_lines : 0;i<lines->size();++i) {
        const auto* line=object(&(*lines)[i]);if(!line)continue;
        GroupChatEvent::Line said{uuid(field(*line,"from_id")),text(field(*line,"from"),255),text(field(*line,"message")),number(field(*line,"time"))};
        if(!said.text.empty())event.lines.push_back(std::move(said));
    }
    return event.lines.empty() ? std::nullopt : std::optional(std::move(event));
}
}
