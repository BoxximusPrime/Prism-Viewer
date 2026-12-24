#include "rlv_chat.h"
#include <algorithm>
#include <limits>

namespace prism::rlv {
namespace {
using B=Behaviour;
using session::ChatVolume;
constexpr std::int32_t debug_channel=2147483647;
constexpr std::size_t emote_cut=20,slash_cut=7;   // characters, "/me " and the slash included
constexpr std::size_t max_redirects=16;           // channels one line may go to
std::size_t characters(std::string_view text) {return std::size_t(std::ranges::count_if(text,[](char c) {return (static_cast<unsigned char>(c)&0xc0)!=0x80;}));}
std::string_view first_characters(std::string_view text,std::size_t count) {
    for(std::size_t i=0;i<text.size();++i)if((static_cast<unsigned char>(text[i])&0xc0)!=0x80 && !count--)return text.substr(0,i);
    return text;
}
bool emote(std::string_view text) {return text.starts_with("/me ") || text.starts_with("/me'");}
// The signs people talk around a gag with.
bool forbidden_signs(std::string_view text) {
    return text.find_first_of("\"()*=^_~?")!=text.npos || text.find(" -")!=text.npos || text.find("- ")!=text.npos || text.find("''")!=text.npos;
}
// What is left of an emote under @sendchat; empty for nothing.
std::string_view gagged_emote(const Engine& engine,std::string_view text) {
    if(forbidden_signs(text))return {};
    if(!engine.held(B::emote)) {text=text.substr(0,text.find('.'));text=first_characters(text,emote_cut);}
    while(text.ends_with(' '))text.remove_suffix(1);
    return text.size()>std::string_view("/me").size() ? text : std::string_view{};
}
// A person against a behaviour's distance forms: in between the largest minimum and the smallest maximum, or named by an
// exception. Someone out of sight is infinitely far.
bool in_range(const Engine& engine,Behaviour behaviour,const Uuid& person) {
    double least=0,most=std::numeric_limits<double>::infinity();bool any=false;
    for(const auto* e:engine.of(behaviour)) {
        if(e->role==Role::exception && person!=Uuid{} && e->target==person)return true;
        if(e->role!=Role::value || !e->value)continue;
        any=true;least=std::max(least,*e->value);if(e->value2)most=std::min(most,*e->value2);
    }
    if(!any)return true;
    const double away=engine.host().distance ? engine.host().distance(person) : std::numeric_limits<double>::infinity();
    return least<most && away>=least && away<=most;
}
bool reachable(const Engine& engine,Behaviour general,Behaviour listed,const Uuid& person) {
    return !engine.targeted(listed,person) && engine.allowed(general,person) && in_range(engine,general,person);
}
bool group_reachable(const Engine& engine,Behaviour general,Behaviour listed,const Uuid& group,std::string_view name) {
    if(!engine.present(general) && !engine.present(listed))return true;
    const auto called=lower(name);constexpr std::string_view all="allgroups";
    const bool named=!called.empty();
    if(engine.targeted(listed,group) || engine.targeted(listed,all) || (named && engine.targeted(listed,called)))return false;
    // An exception for it, or no restriction. The distance forms bar groups, which are nowhere, unless one is for them.
    const auto let=[&](std::string_view option) {return std::ranges::any_of(engine.of(general),[&](const Entry* e) {return e->role==Role::exception && e->option==option;}) && engine.allowed(general,option);};
    return reachable(engine,general,listed,group) || let(all) || (named && let(called));
}
}
void register_chat(Engine&) {} // every command here is a restriction the engine knows; none has a query or a forced action

bool out_of_character(std::string_view text) {
    constexpr std::string_view blanks=" \t\r\n"; // a blank typed after the brackets must not hold a safeword back
    if(const auto first=text.find_first_not_of(blanks);first!=text.npos)text=text.substr(first,text.find_last_not_of(blanks)-first+1);
    return text.size()>=4 && text.starts_with("((") && text.ends_with("))");
}
bool channel_open(const Engine& engine,std::int32_t channel) {
    if(!engine.present(B::sendchannel) && !engine.present(B::sendchannel_except))return true;
    const auto number=std::to_string(channel);
    return engine.allowed(B::sendchannel,number) && !engine.targeted(B::sendchannel_except,number);
}
std::vector<session::OutgoingChat> said(const Engine& engine,std::int32_t channel,std::string_view text,ChatVolume volume) {
    std::vector<session::OutgoingChat> out;
    if(text.empty())return out;
    const auto as=[&](std::string_view what) {if(!what.empty())out.push_back({channel,std::string(what),volume});return out;};
    if(!engine.any())return as(text);
    // All three volumes held leave a whisper.
    if(engine.held(B::chatnormal))volume=ChatVolume::whisper;
    else if((volume==ChatVolume::shout && engine.held(B::chatshout)) || (volume==ChatVolume::whisper && engine.held(B::chatwhisper)))volume=ChatVolume::say;
    const bool gagged=engine.held(B::sendchat);
    if(channel!=0)return channel_open(engine,channel) && !(gagged && channel==debug_channel) ? as(text) : out;
    // To each channel once, shouted and whole. One @sendchannel closes stays closed.
    const auto redirect=[&](Behaviour behaviour) {
        for(const auto* e:engine.of(behaviour)) {
            const auto to=std::int32_t(e->value.value_or(0));
            if(!to || out.size()>=max_redirects || !channel_open(engine,to) || std::ranges::find(out,to,&session::OutgoingChat::channel)!=out.end())continue;
            out.push_back({to,std::string(text),ChatVolume::shout});
        }
        return out;
    };
    if(out_of_character(text))return as(text);
    if(emote(text))return engine.held(B::rediremote) ? redirect(B::rediremote) : gagged ? as(gagged_emote(engine,text)) : as(text);
    const bool redirected=engine.held(B::redirchat);
    if(!gagged && !redirected)return as(text);
    if(text.starts_with('/') && characters(text)<=slash_cut && !forbidden_signs(text))return as(text);
    return redirected ? redirect(B::redirchat) : out;
}
bool shows_typing(const Engine& engine,std::string_view typed) {
    if(!engine.any())return true;
    if(typed.empty())return !engine.held(B::sendchat) && !engine.held(B::redirchat); // emptied by hand: nobody hears what was there
    const auto [channel,text]=session::chat_channel(typed);
    const auto lines=said(engine,channel,text,ChatVolume::say);
    return !lines.empty() && lines.front().channel==channel;
}

bool hears(const Engine& engine,const session::LocalChat& chat,const Uuid& self) {
    if(!engine.any())return true;
    constexpr std::uint8_t person=1,object=2;
    // What is said to the agent alone (llOwnerSay, llRegionSayTo), script errors and the grid's own lines are no local chat.
    if((chat.source_type!=person && chat.source_type!=object) || chat.type>2 || chat.source==self)return true;
    const bool acts=emote(chat.message);
    if(!acts && out_of_character(chat.message))return true;
    const auto general=acts ? B::recvemote : B::recvchat,listed=acts ? B::recvemotefrom : B::recvchatfrom;
    if(!engine.present(general) && !engine.present(listed))return true;
    if(chat.source_type==object && chat.owner==self && self!=Uuid{} && engine.host().worn && engine.host().worn(chat.source))return true;
    if(engine.targeted(listed,chat.source))return false;
    return engine.allowed(general,chat.source) || (chat.source_type==object && engine.allowed(general,chat.owner));
}

bool may_send_im(const Engine& engine,const Uuid& person) {return reachable(engine,B::sendim,B::sendimto,person);}
bool may_receive_im(const Engine& engine,const Uuid& person) {return reachable(engine,B::recvim,B::recvimfrom,person);}
bool may_start_im(const Engine& engine,const Uuid& person) {return reachable(engine,B::startim,B::startimto,person);}
bool may_send_group(const Engine& engine,const Uuid& group,std::string_view name) {return group_reachable(engine,B::sendim,B::sendimto,group,name);}
bool may_receive_group(const Engine& engine,const Uuid& group,std::string_view name) {return group_reachable(engine,B::recvim,B::recvimfrom,group,name);}
bool may_start_group(const Engine& engine,const Uuid& group,std::string_view name) {return group_reachable(engine,B::startim,B::startimto,group,name);}
bool always_received(const session::DirectMessage& message) {return message.offline || message.name.ends_with(" Linden");}

Answer teleport_answer(const Engine& engine,const session::DirectMessage& message) {
    const bool request=message.kind==session::DirectMessage::Kind::teleport_request;
    if(!request && message.kind!=session::DirectMessage::Kind::teleport_offer)return Answer::ask;
    if(!engine.allowed(request ? B::tprequest : B::tplure,message.peer))return Answer::refuse;
    // One kept while the agent was offline is stale: nobody is taken to where someone was yesterday.
    return !message.offline && engine.granted(request ? B::accepttprequest : B::accepttp,message.peer) ? Answer::accept : Answer::ask;
}
bool may_offer_place(const Engine& engine,const Uuid& person) {
    return !engine.held(B::showloc) || std::ranges::any_of(engine.of(B::tplure),[&](const Entry* e) {return e->role==Role::exception && person!=Uuid{} && e->target==person;});
}
Answer permission_answer(const Engine& engine,const session::Notification& request,bool own_unworn) {
    // An experience is always the person's to allow.
    if(request.kind!=session::Notification::Kind::script_question || request.experience!=Uuid{})return Answer::ask;
    constexpr auto both=permission_controls|permission_attach;
    if(engine.held(B::denypermission))return request.questions&both ? Answer::refuse : Answer::ask;
    if(!engine.held(B::acceptpermission) || !request.questions || (request.questions&~both))return Answer::ask;
    return own_unworn ? Answer::accept : Answer::ask;
}
}
