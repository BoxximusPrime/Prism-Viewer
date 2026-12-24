#pragma once
// RLV's rules for what is said and heard (doc/rlv.md): what a line of chat becomes under @sendchat, which channels may be
// used, who may be heard or written to. Pure: text and ids in, an answer out; the glue is ui_rlv_chat.cpp, and
// Session's gates. Main thread only, as the engine is.
#include "rlv.h"

namespace prism::rlv {
// The engine's side of it: checks and queries of the chat behaviours. Once, at start (Parts).
void register_chat(Engine&);

// ---- Said. The lines to send for one said on a channel (0: local chat), none of them empty: the line as it is, cut, or
// one for each channel it is redirected to, and none when it may not be said. The text is without its "/5 ".
std::vector<session::OutgoingChat> said(const Engine&,std::int32_t channel,std::string_view text,session::ChatVolume);
// Whether others may see that `typed` (as it stands in the chat bar) is being typed: only what they would then hear.
bool shows_typing(const Engine&,std::string_view typed);
bool channel_open(const Engine&,std::int32_t channel); // @sendchannel, @sendchannel_except
bool out_of_character(std::string_view text);          // "((...))", blanks around it aside: how people safeword, so it always passes

// ---- Heard. Whether a line of local chat reaches the person. `self` is the agent.
bool hears(const Engine&,const session::LocalChat&,const Uuid& self);

// ---- Written to and by a person. The distance forms ask Host::distance.
bool may_send_im(const Engine&,const Uuid& person);
bool may_receive_im(const Engine&,const Uuid& person);
bool may_start_im(const Engine&,const Uuid& person); // a conversation that is not open yet
// The same for a group's chat. Scripts name a group by its id or its name, or all of them by "allgroups".
bool may_send_group(const Engine&,const Uuid& group,std::string_view name);
bool may_receive_group(const Engine&,const Uuid& group,std::string_view name);
bool may_start_group(const Engine&,const Uuid& group,std::string_view name);
// An instant message that is always let in: one kept while the agent was offline, or from Linden staff.
bool always_received(const session::DirectMessage&);

// ---- Offers. What becomes of a teleport offer or request that arrives.
enum class Answer : std::uint8_t { ask, accept, refuse };
Answer teleport_answer(const Engine&,const session::DirectMessage&);
// Whether a teleport may be offered to someone whoever they are: not under @showloc, but for the exceptions of @tplure. A
// friend who lets the agent see them on the map may be offered one anyway, which Session knows.
bool may_offer_place(const Engine&,const Uuid& person);
// What becomes of a script's permission request. `own_unworn`: the object is the agent's and is not worn.
Answer permission_answer(const Engine&,const session::Notification&,bool own_unworn);
inline constexpr std::uint32_t permission_controls=0x4,permission_attach=0x20,permission_teleport=0x1000;

// ---- What the other person is told in place of the agent, as an automatic reply.
inline constexpr std::string_view im_refused_reply="The Resident you messaged is prevented from reading your instant messages at the moment, please try again later.",
    offer_refused_reply="The Resident you invited is prevented from accepting teleport offers at the moment, please try again later.",
    request_refused_reply="The Resident you asked is prevented from accepting teleport requests at the moment, please try again later.",
    conversation_ended_reply="The Resident you messaged is prevented from starting conversations. This one was ended.";
}
