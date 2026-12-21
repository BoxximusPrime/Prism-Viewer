#include "rlv_script.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <tuple>

namespace prism::rlv {
namespace {
std::string id_text(const Uuid& id) {
    constexpr char hex[]="0123456789abcdef";std::string out;
    for(std::size_t i=0;i<id.size();++i) {if(i==4 || i==6 || i==8 || i==10)out+='-';out+=hex[id[i]>>4];out+=hex[id[i]&15];}
    return out;
}
// The first word, and what follows it.
std::pair<std::string_view,std::string_view> word(std::string_view text) {
    while(text.starts_with(' '))text.remove_prefix(1);
    const auto end=text.find(' ');
    if(end==text.npos)return {text,{}};
    auto rest=text.substr(end+1);while(rest.starts_with(' '))rest.remove_prefix(1);
    return {text.substr(0,end),rest};
}
std::optional<Behaviour> behaviour(std::string_view text) {
    for(std::size_t i=0;i<std::size_t(Behaviour::count);++i)if(name(Behaviour(i))==text)return Behaviour(i);
    return {};
}
std::string_view role_name(Role role) {
    switch(role) {case Role::restriction: return "restriction";case Role::value: return "value";case Role::target: return "target";case Role::exception: return "exception";}
    return {};
}
}
ScriptRunner::ScriptRunner(Engine& engine,Host host,Viewer viewer):engine_(engine),viewer_(std::move(viewer)) {
    host.reply=[this](std::int32_t channel,const std::string& text) {
        // A long answer is told by its ends and its length, so that a cut one shows.
        const auto shown=text.size()>400 ? text.substr(0,60)+"..."+text.substr(text.size()-20)+" ("+std::to_string(text.size())+" bytes)" : text;
        print("  "+std::to_string(channel)+" <- \""+named(shown)+"\"");
    };
    host.presence=[this](std::span<const Uuid> ids) {
        std::vector<Presence> out;
        for(const auto& id:ids) {const auto it=presence_.find(id);out.push_back(it==presence_.end() ? Presence::present : it->second);}
        return out;
    };
    host.worn=[this](const Uuid& id) {const auto it=presence_.find(id);return it!=presence_.end() && it->second==Presence::worn;};
    host.root=[this,root=std::move(host.root)](const Uuid& id) {const auto it=roots_.find(id);return it!=roots_.end() ? it->second : root ? root(id) : id;};
    host.viewer_version=[] {return std::string("0.0.0");}; // so that a new release changes no expected output
    host.log=[this](const std::string& line) {print("  "+named(line));};
    engine_.set_host(std::move(host));
    engine_.on_change([this](const Change& change) {print("  "+named(id_text(change.entry.object))+(change.added ? " + " : " - ")+named(change.entry.text()));});
}
Uuid ScriptRunner::object(std::string_view name) {
    if(const auto id=session::parse_uuid(name))return *id;
    const auto known=std::ranges::find(names_,name,&std::pair<const Uuid,std::string>::second);
    if(known!=names_.end())return known->first;
    // The same name is the same id in every run: two FNV-1a hashes of it.
    Uuid id{};
    for(unsigned half=0;half<2;++half) {
        std::uint64_t hash=14695981039346656037ull+half;
        for(const char c:name)hash=(hash^std::uint8_t(c))*1099511628211ull;
        for(unsigned i=0;i<8;++i)id[half*8+i]=std::uint8_t(hash>>(i*8));
    }
    names_.emplace(id,std::string(name));return id;
}
bool ScriptRunner::load(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary);if(!in)return false;
    lines_.clear();next_=0;frames_=0;
    for(std::string text;std::getline(in,text);) {if(text.ends_with('\r'))text.pop_back();lines_.push_back(std::move(text));}
    return true;
}
bool ScriptRunner::step() {
    if(frames_ && --frames_)return true;
    while(next_<lines_.size()) {
        const auto text=lines_[next_++];
        line(text);
        if(frames_)return true;
    }
    return false;
}
void ScriptRunner::print(std::string text) {output_+=text;output_+='\n';}
std::string ScriptRunner::named(std::string text) const {
    for(const auto& [id,name]:names_) {
        const auto from=id_text(id);
        for(auto at=text.find(from);at!=text.npos;at=text.find(from,at+name.size()))text.replace(at,from.size(),name);
    }
    return text;
}
std::string ScriptRunner::expand(std::string_view text) {
    std::string out;
    for(;;) {
        const auto open=text.find('{'),close=text.find('}',open==text.npos ? 0 : open);
        if(open==text.npos || close==text.npos)return out+=text;
        out+=text.substr(0,open);out+=id_text(object(text.substr(open+1,close-open-1)));text.remove_prefix(close+1);
    }
}
void ScriptRunner::ask(std::string_view text) {
    auto [question,rest]=word(text);
    std::optional<Engine::Acting> acting;
    if(question=="as") {const auto [who,more]=word(rest);acting.emplace(engine_,object(who));std::tie(question,rest)=word(more);}
    const auto [which,option]=word(rest);
    const auto b=behaviour(which);
    if(!b) {print("  no such behaviour");return;}
    // A word that is a known object asks of that object; anything else is an option as text.
    std::optional<Uuid> id;
    if(!option.empty() && option.front()=='{')id=object(option.substr(1,option.size()-2));
    else id=session::parse_uuid(option);
    const auto yes=[&](bool answer) {print(answer ? "  yes" : "  no");};
    const auto value=[&](std::optional<double> v) {char number[32];if(v)std::snprintf(number,sizeof number,"  %.4g",*v);print(v ? number : "  none");};
    if(question=="held")yes(engine_.held(*b));
    else if(question=="present")yes(engine_.present(*b));
    else if(question=="allowed")yes(id ? engine_.allowed(*b,*id) : engine_.allowed(*b,option));
    else if(question=="targeted")yes(id ? engine_.targeted(*b,*id) : engine_.targeted(*b,option));
    else if(question=="granted")yes(engine_.granted(*b,id.value_or(Uuid{})));
    else if(question=="lowest")value(engine_.lowest(*b));
    else if(question=="highest")value(engine_.highest(*b));
    else if(question=="count")print("  "+std::to_string(engine_.of(*b).size()));
    else print("  no such question");
}
void ScriptRunner::line(std::string_view text) {
    if(!word(text).second.starts_with('@'))while(text.ends_with(' '))text.remove_suffix(1);
    const auto [first,rest]=word(text);
    if(first.empty() || first.front()=='#')return;
    if(first=="print") {print(std::string(rest));return;}
    print("> "+std::string(text));
    const bool on=rest=="on";
    if(rest.starts_with('@')) {if(!engine_.message(object(first),first,expand(rest)))print("  not taken");}
    else if(first=="wait") {
        const auto seconds=number(rest);
        for(double left=std::min(seconds.value_or(0),36000.);left>1e-6;left-=.1)viewer_.pass(std::chrono::milliseconds(100));
    }
    else if(first=="frames")frames_=unsigned(std::clamp(number(rest).value_or(1),1.,100000.));
    else if(first=="absent")presence_[object(rest)]=Presence::absent;
    else if(first=="present")presence_[object(rest)]=Presence::present;
    else if(first=="worn")presence_[object(rest)]=Presence::worn;
    else if(first=="forgotten")presence_[object(rest)]=Presence::unknown;
    else if(first=="root") {const auto [prim,root]=word(rest);roots_[object(prim)]=object(root);}
    else if(first=="ready")engine_.set_ready(on);
    else if(first=="block")engine_.forget([id=object(rest)](const Uuid& other,const std::string&) {return other==id;});
    else if(first=="enabled")viewer_.enable(on);
    else if(first=="paused")engine_.set_presence_paused(on);
    else if(first=="reset")viewer_.reset();
    else if(first=="ask")ask(rest);
    else if(first=="announce")engine_.announce(rest);
    else if(first=="state") {
        for(const auto& e:engine_.entries())print("  "+named(id_text(e.object))+" "+named(e.text())+" ["+std::string(role_name(e.role))+(e.secure ? ", strict" : "")+"]");
        if(engine_.entries().empty())print("  nothing held");
    }
    else print("  no such directive");
}
}
