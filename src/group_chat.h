#pragma once
// Group chats: a group's own chat, and conferences between a few people. Both are Second Life "sessions": what is said goes
// as instant messages with the session's id, and who is in it, invitations and changes come over the event queue and the
// region's ChatSessionRequest capability (doc/group-chat.md). A group's session has the group's id; a conference gets a
// new one from the server, told in the reply to starting it. No I/O here.
#include "session_messages.h"
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace prism::session {
struct Value;
struct GroupChatMember {
    Uuid id{};
    bool left=false;
    std::optional<bool> moderator, muted; // muted: a moderator stopped their text. Unset: not said
};
struct GroupChatEvent {
    enum class Kind : std::uint8_t {
        message,  // from, name, text, title
        started,  // session; `previous` is the id a conference was started with. title when known
        members,  // who came, left or changed; `whole` when it is everyone
        history,  // what was said before, oldest first
        failed,   // text says why; the session never started or is no longer there when `closed`
        closed    // the server ended it; text says why
    };
    Kind kind=Kind::message;
    Uuid session{},previous{},from{};
    std::string name,text,title;
    bool invited=false; // a message that came with an invitation: the session may be new here
    bool whole=false,closed=false;
    std::uint32_t timestamp=0;
    std::vector<GroupChatMember> members;
    struct Line {Uuid from{};std::string name,text;std::int64_t time=0;};
    std::vector<Line> lines;
};
// The event queue's ChatterBox messages; nothing for others, and for invitations to a voice call.
std::optional<GroupChatEvent> read_group_chat_event(std::string_view name,const Value& body);
// A line said in a session that is open.
std::optional<GroupChatEvent> read_group_chat_message(const Packet&);

// What goes to the region as an instant message.
struct GroupChatCommand {
    enum class Kind : std::uint8_t { start_group,start_conference,say,leave };
    Kind kind=Kind::say;
    Uuid session{},to{};      // to: the group, or someone in the conference
    std::string text;
    std::vector<Uuid> people; // start_conference, on regions whose capability cannot
};
std::optional<Packet> group_chat_packet(const CircuitIdentity&,std::string_view sender,const GroupChatCommand&);

// What goes to ChatSessionRequest.
struct GroupChatRequest {
    enum class Kind : std::uint8_t { start_conference,accept,invite,history,mute };
    Kind kind=Kind::accept;
    Uuid session{};
    std::vector<Uuid> people; // whom to start with or invite; the one to mute
    bool on=false;
};
std::string group_chat_body(const GroupChatRequest&);
// The reply to `accept` (who is there) or `history`; nothing when it says nothing of use.
std::optional<GroupChatEvent> read_group_chat_reply(const GroupChatRequest&,std::string_view llsd);
}
