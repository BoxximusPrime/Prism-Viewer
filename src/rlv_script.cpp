#include "rlv_script.h"
#include "rlv_chat.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <limits>
#include <set>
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
    host.distance=[this](const Uuid& id) {const auto it=away_.find(id);return it==away_.end() ? std::numeric_limits<double>::infinity() : it->second;};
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
std::shared_ptr<const SharedTree> ScriptRunner::shared_tree() {
    if(!tree_ && !source_.root.empty())tree_=std::make_shared<const SharedTree>(source_);
    return tree_;
}
std::string ScriptRunner::folder_id(std::string_view path) {
    if(source_.root.empty())source_.root=id_text(object("#RLV"));
    std::string parent=source_.root,full;
    if(path.starts_with('/')) {path.remove_prefix(1);parent=full="/";}
    if(!path.empty())for(const auto part:split(path,'/')) {
        full+=(full.empty() || full=="/" ? "" : "/")+std::string(part);
        auto id=id_text(object(full));
        if(std::ranges::find(source_.folders,id,&SharedSource::Folder::id)==source_.folders.end()) {
            std::string name(part);std::ranges::replace(name,'\\','/');
            source_.folders.push_back({id,parent,std::move(name)});
        }
        parent=std::move(id);
    }
    tree_.reset();return parent;
}
void ScriptRunner::dress() {
    outfit_={};
    for(const auto& worn:worn_)outfit_.add(worn);
    outfit_.item_of=[this](const Uuid& id) {
        const auto root=roots_.find(id);const auto it=worn_from_.find(root==roots_.end() ? id : root->second);
        return it!=worn_from_.end() && outfit_.find(it->second) ? it->second : std::string();
    };
}
bool ScriptRunner::shared_line(std::string_view directive,std::string_view rest) {
    const auto equals=rest.find(" = ");
    const auto left=rest.substr(0,equals),right=equals==rest.npos ? std::string_view() : rest.substr(equals+3);
    // The folder and the name a path ends with.
    const auto apart=[&](std::string_view path) {
        const auto slash=path.rfind('/');
        const auto folder=slash==path.npos ? std::string_view() : slash ? path.substr(0,slash) : path.substr(0,1);
        return std::pair(folder=="/" ? std::string("/") : folder_id(folder),std::string(slash==path.npos ? path : path.substr(slash+1)));
    };
    const auto item=[&](std::string_view name) {
        const auto it=std::ranges::find_if(source_.items,[id=id_text(object(name))](const auto& i) {return i.id==id && !i.link;});
        if(it==source_.items.end())print("  no such item");
        return it==source_.items.end() ? nullptr : &*it;
    };
    if(directive=="folder")folder_id(rest);
    else if(directive=="item") {
        const auto [kinds,path]=word(rest);const auto kind=split(kinds,',');
        SharedSource::Item made;
        if(const auto layer=clothing_layer(kind[0])) {made.layer=*layer;made.kind=*layer<4 ? ItemKind::body_part : ItemKind::clothing;}
        else if(kind[0]=="object" || kind[0]=="gesture")made.kind=kind[0]=="object" ? ItemKind::object : ItemKind::gesture;
        else {print("  no such kind");return true;}
        std::tie(made.folder,made.name)=apart(path);made.no_modify=kind.size()>1 && kind[1]=="nomod";made.id=id_text(object(made.name));
        source_.items.push_back(std::move(made));tree_.reset();
    }
    else if(directive=="link") {if(const auto* found=item(right)) {auto link=*found;link.link=true;link.folder=folder_id(left);source_.items.push_back(std::move(link));}}
    else if(directive=="folderlink") {auto [folder,name]=apart(left);source_.links.push_back({std::move(folder),folder_id(right),std::move(name)});}
    else if(directive=="wear") {
        const auto* found=item(left);if(!found)return true;
        const auto place=found->kind==ItemKind::object ? attachment_point(right) : std::optional(found->layer);
        if(!place) {print("  no such point");return true;}
        put_on(found->id,*place);
    }
    else if(directive=="remove") {std::erase_if(worn_,[id=id_text(object(rest))](const Worn& w) {return w.item==id;});dress();}
    else if(directive=="from") {const auto [who,what]=word(rest);worn_from_[object(who)]=id_text(object(what));dress();}
    else if(directive=="shared")ask_shared(rest);
    else if(directive=="locks")show_locks();
    else return false;
    return true;
}
bool ScriptRunner::put_on(const std::string& item,std::uint8_t place) {
    const auto found=std::ranges::find_if(source_.items,[&](const auto& i) {return i.id==item && !i.link;});
    if(found==source_.items.end())return false;
    const auto folder=std::ranges::find(source_.folders,found->folder,&SharedSource::Folder::id);
    // A body part takes the place of the one before.
    std::erase_if(worn_,[&](const Worn& w) {return w.item==item || (found->kind==ItemKind::body_part && w.kind==found->kind && w.place==found->layer);});
    worn_.push_back({item,found->kind,place,nostrip(found->name,folder==source_.folders.end() ? std::string_view() : std::string_view(folder->name))});dress();
    return true;
}
void ScriptRunner::change(std::string_view item,bool on,std::uint8_t place) {
    const std::string id(item);
    if(!on) {if(std::erase_if(worn_,[&](const Worn& w) {return w.item==id;})) {dress();print("  takes off "+named(id));}return;}
    if(!put_on(id,place))return;
    const auto& worn=worn_.back();
    const auto where=worn.kind==ItemKind::object ? attachment_point_name(worn.place) : clothing_layer_name(worn.place);
    print("  wears "+named(id)+", "+(where.empty() ? "no point" : std::string(where)));
}
void ScriptRunner::ask_shared(std::string_view text) {
    const auto [who,command]=word(text);
    const auto asked=expand(command);
    const auto tree=shared_tree() ? shared_tree() : std::make_shared<const SharedTree>();
    Call call;call.object=object(who);
    const auto equals=asked.rfind('='),colon=asked.find(':');
    call.name=lower(std::string_view(asked).substr(0,std::min(equals,colon)));
    call.has_option=colon<equals;
    if(call.has_option) {call.raw_option=asked.substr(colon+1,equals==asked.npos ? equals : equals-colon-1);call.option=lower(call.raw_option);}
    if(equals!=asked.npos) {
        Entry entry;entry.object=call.object;entry.name=call.name;entry.option=call.option;entry.has_option=call.has_option;
        entry.role=call.name.ends_with("_except") ? Role::exception : call.has_option ? Role::target : Role::restriction;
        print("  "+std::string(name(tree->check(entry))));return;
    }
    if(std::ranges::find(SharedTree::queries,call.name)!=std::end(SharedTree::queries)) {
        const auto answer=tree->answer(call,outfit_);
        print(answer ? answer->size()>400 ? "  ("+std::to_string(answer->size())+" bytes)" : "  \""+*answer+"\"" : "  no answer");return;
    }
    const auto action=std::ranges::find(wear_commands(),call.name,&WearCommand::name);
    if(action==wear_commands().end()) {print("  no such command");return;}
    Picked picked;
    if(const auto result=tree->select(*action,call,outfit_,picked);result!=Result::ok) {print("  "+std::string(name(result)));return;}
    const FolderLocks locks(tree,outfit_,engine_.entries());
    for(const auto& w:picked.wear) {
        const auto place=w.kind==ItemKind::object ? attachment_point_name(w.place) : clothing_layer_name(w.place);
        print("  wear "+named(w.item)+", "+(place.empty() ? "no point" : std::string(place))+", "+(w.replace ? "replace" : "add")+(w.worn ? ", worn" : "")+(locks.attach_locked(w.item) ? ", locked" : ""));
    }
    for(const auto& id:displaced(picked.wear,*tree,outfit_,[&](const Worn& w) {return !locks.detach_locked(w.item);}))print("  makes room "+named(id));
    for(const auto& id:picked.take_off)print("  take off "+named(id)+(locks.detach_locked(id) ? ", locked" : ""));
    for(const auto& id:picked.gestures)print("  gesture "+named(id));
    if(picked.wear.empty() && picked.take_off.empty() && picked.gestures.empty())print("  nothing");
}
bool ScriptRunner::chat_line(std::string_view directive,std::string_view rest) {
    using session::ChatVolume;
    const auto answer=[](Answer a) {return a==Answer::ask ? "  ask" : a==Answer::accept ? "  accept" : "  refuse";};
    if(directive=="say" || directive=="shout" || directive=="whisper") {
        const auto [channel,text]=session::chat_channel(rest);
        const auto lines=said(engine_,channel,text,directive=="say" ? ChatVolume::say : directive=="shout" ? ChatVolume::shout : ChatVolume::whisper);
        for(const auto& line:lines)
            print("  "+std::to_string(line.channel)+(line.volume==ChatVolume::say ? " say" : line.volume==ChatVolume::shout ? " shout" : " whisper")+" \""+line.text+"\"");
        if(lines.empty())print("  nothing");
    }
    else if(directive=="typing")print(shows_typing(engine_,rest) ? "  yes" : "  no");
    else if(directive=="hear") {
        const auto [kinds,more]=word(rest);const auto [who,text]=word(more);const auto kind=split(kinds,',');
        session::LocalChat chat;chat.source=object(who);chat.message=text;chat.type=1;chat.source_type=kind[0]=="object" ? 2 : 1;
        chat.owner=kind.size()>1 ? object(kind[1]) : chat.source_type==1 ? chat.source : object("somebody");
        print(hears(engine_,chat,object("me")) ? "  yes" : "  no");
    }
    else if(directive=="away") {
        const auto [who,metres]=word(rest);const auto distance=number(metres);
        if(distance)away_[object(who)]=*distance;else away_.erase(object(who));
    }
    else if(directive=="im") {
        const auto id=object(rest);
        print(std::string("  write ")+(may_send_im(engine_,id) ? "yes" : "no")+", hear "+(may_receive_im(engine_,id) ? "yes" : "no")+", start "+(may_start_im(engine_,id) ? "yes" : "no"));
    }
    else if(directive=="offer" || directive=="request") {
        session::DirectMessage message;message.peer=object(rest);
        message.kind=directive=="offer" ? session::DirectMessage::Kind::teleport_offer : session::DirectMessage::Kind::teleport_request;
        print(answer(teleport_answer(engine_,message)));
    }
    else if(directive=="permission") {
        const auto [what,own]=word(rest);
        session::Notification request;request.kind=session::Notification::Kind::script_question;
        for(const auto part:split(what,','))request.questions|=part=="debit" ? 0x2u : part=="animate" ? 0x10u : part=="controls" ? permission_controls : part=="attach" ? permission_attach : part=="teleport" ? permission_teleport : 0u;
        print(answer(permission_answer(engine_,request,own=="own")));
    }
    else return false;
    return true;
}
void ScriptRunner::show_locks() {
    const FolderLocks locks(shared_tree(),outfit_,engine_.entries());
    std::set<std::string> items;
    for(const auto& i:source_.items)items.insert(named(i.id));
    for(const auto& i:items) {
        const auto id=id_text(object(i));const bool on=locks.attach_locked(id),off=locks.detach_locked(id);
        if(on || off)print("  "+i+": "+(on && off ? "neither on nor off" : on ? "not on" : "not off"));
    }
    std::set<std::string> folders;
    for(const auto& [id,hold]:locks.folders())folders.insert(named(id)+(hold==FolderLocks::Hold::locked ? ": locked" : ": above"));
    for(const auto& f:folders)print("  folder "+f);
    if(!locks.any())print("  no folder locks");
}
void ScriptRunner::line(std::string_view text) {
    const auto told=word(text);
    const bool spoken=told.first=="say" || told.first=="shout" || told.first=="whisper" || told.first=="hear";
    if(!spoken && !told.second.starts_with('@'))while(text.ends_with(' '))text.remove_suffix(1);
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
    else if(!shared_line(first,rest) && !chat_line(first,rest)) {
        const auto told=viewer_.part ? viewer_.part(first,rest) : std::nullopt;
        if(!told) {print("  no such directive");return;}
        for(const auto part:split(*told,'\n'))if(!part.empty())print("  "+named(std::string(part)));
        if(told->empty())print("  nothing");
    }
}
}
