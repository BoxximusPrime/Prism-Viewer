// The RLV engine (rlv.h). The table below is every restriction with what its option may be; everything a command means to
// the viewer is in the parts that ask the engine.
#include "rlv.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>
#include <set>
#include <system_error>
#include <utility>

namespace prism::rlv {
namespace {
constexpr auto seen_grace=std::chrono::seconds(10);     // out of sight this long, a seen object is gone
constexpr auto unseen_grace=std::chrono::minutes(3);    // attachments can take this long to arrive at login
constexpr auto collect_every=std::chrono::milliseconds(500);
constexpr unsigned max_depth=8;                         // messages given from inside a message
constexpr std::int64_t debug_channel=2147483647;
constexpr std::string_view secure_suffix="_sec";

// What the form without an option is.
enum class Plain : std::uint8_t {
    refused,     // it needs an option
    restriction,
    value,       // a restriction by a default number
    exception,   // allows everyone (@accepttp), or the object itself (@touchme)
    nothing      // accepted, and blocks nothing by itself (@startimto=n)
};
// What an option may be, and so the entry's role.
enum class Option : std::uint8_t {
    refused,
    excepted,    // an id: an exception
    blocked,     // an id: a target
    person,      // an id, or a group's name or "allgroups": a target
    im,          // an id: an exception; "<min>[;<max>]" metres: a value; any other text, a group's name: an exception
    tag,         // an id: an exception; metres: a value
    metres,      // a number, not negative
    amount,      // any number
    angle,       // radians, above 0
    zoom,        // a multiplier above 0, kept as its view angle
    triple,      // x/y/z
    colour,      // r;g;b (RLV) or r/g/b
    texture,     // an id: a value
    answer,      // a channel that can be answered on: a value
    channel_out, // the same, as an exception
    channel_blocked, // the same, as a target
    point,       // an attachment point or a group of them: a target
    layer,       // a clothing layer or body part: a target
    folder,      // a layer, a point or a path below #RLV (empty: all of it): a target
    folder_except, // a path: an exception
    listener     // @notify's "<channel>[;<filter>]": a value
};
struct Rule { std::string_view name; Behaviour behaviour; Plain plain; Option option; bool secure=false; double number=0; };
using B=Behaviour;
using P=Plain;
using O=Option;
constexpr bool sec=true;
// Present names in the order of Behaviour, then the older names of some.
constexpr Rule rules[]={
    {"detach",B::detach,P::restriction,O::point},
    {"addattach",B::addattach,P::restriction,O::point},
    {"remattach",B::remattach,P::restriction,O::point},
    {"addoutfit",B::addoutfit,P::restriction,O::layer},
    {"remoutfit",B::remoutfit,P::restriction,O::layer},
    {"defaultwear",B::defaultwear,P::restriction,O::refused},
    {"unsharedwear",B::unsharedwear,P::restriction,O::refused},
    {"unsharedunwear",B::unsharedunwear,P::restriction,O::refused},
    {"sharedwear",B::sharedwear,P::restriction,O::refused},
    {"sharedunwear",B::sharedunwear,P::restriction,O::refused},
    {"attachthis",B::attachthis,P::restriction,O::folder},
    {"attachallthis",B::attachallthis,P::restriction,O::folder},
    {"detachthis",B::detachthis,P::restriction,O::folder},
    {"detachallthis",B::detachallthis,P::restriction,O::folder},
    {"attachthis_except",B::attachthis_except,P::refused,O::folder_except},
    {"attachallthis_except",B::attachallthis_except,P::refused,O::folder_except},
    {"detachthis_except",B::detachthis_except,P::refused,O::folder_except},
    {"detachallthis_except",B::detachallthis_except,P::refused,O::folder_except},
    {"acceptpermission",B::acceptpermission,P::restriction,O::refused},
    {"denypermission",B::denypermission,P::restriction,O::refused},

    {"sendchat",B::sendchat,P::restriction,O::refused},
    {"chatshout",B::chatshout,P::restriction,O::refused},
    {"chatnormal",B::chatnormal,P::restriction,O::refused},
    {"chatwhisper",B::chatwhisper,P::restriction,O::refused},
    {"redirchat",B::redirchat,P::refused,O::answer},
    {"rediremote",B::rediremote,P::refused,O::answer},
    {"emote",B::emote,P::restriction,O::refused},
    {"recvchat",B::recvchat,P::restriction,O::excepted,sec},
    {"recvchatfrom",B::recvchatfrom,P::refused,O::blocked,sec},
    {"recvemote",B::recvemote,P::restriction,O::excepted,sec},
    {"recvemotefrom",B::recvemotefrom,P::refused,O::blocked,sec},
    {"sendgesture",B::sendgesture,P::restriction,O::refused},
    {"sendchannel",B::sendchannel,P::restriction,O::channel_out,sec},
    {"sendchannel_except",B::sendchannel_except,P::nothing,O::channel_blocked,sec},
    {"sendim",B::sendim,P::restriction,O::im,sec},
    {"sendimto",B::sendimto,P::nothing,O::person,sec},
    {"recvim",B::recvim,P::restriction,O::im,sec},
    {"recvimfrom",B::recvimfrom,P::refused,O::person,sec},
    {"startim",B::startim,P::restriction,O::im,sec},
    {"startimto",B::startimto,P::nothing,O::person,sec},
    {"share",B::share,P::restriction,O::excepted,sec},

    {"tplm",B::tplm,P::restriction,O::refused},
    {"tploc",B::tploc,P::restriction,O::refused},
    {"tplocal",B::tplocal,P::value,O::metres,false,default_reach},
    {"tplure",B::tplure,P::restriction,O::excepted,sec},
    {"accepttp",B::accepttp,P::exception,O::excepted,sec},
    {"tprequest",B::tprequest,P::restriction,O::excepted,sec},
    {"accepttprequest",B::accepttprequest,P::exception,O::excepted,sec},
    {"sittp",B::sittp,P::value,O::metres,false,default_reach},
    {"standtp",B::standtp,P::restriction,O::refused},
    {"sit",B::sit,P::restriction,O::refused},
    {"unsit",B::unsit,P::restriction,O::refused},
    {"fly",B::fly,P::restriction,O::refused},
    {"jump",B::jump,P::restriction,O::refused},
    {"temprun",B::temprun,P::restriction,O::refused},
    {"alwaysrun",B::alwaysrun,P::restriction,O::refused},
    {"allowidle",B::allowidle,P::restriction,O::refused},
    {"edit",B::edit,P::restriction,O::excepted},
    {"editobj",B::editobj,P::refused,O::blocked},
    {"editworld",B::editworld,P::restriction,O::refused},
    {"editattach",B::editattach,P::restriction,O::refused},
    {"rez",B::rez,P::restriction,O::refused},
    {"buy",B::buy,P::restriction,O::refused},
    {"pay",B::pay,P::restriction,O::refused},
    {"fartouch",B::fartouch,P::value,O::metres,false,default_reach},
    {"touchall",B::touchall,P::restriction,O::refused},
    {"touchworld",B::touchworld,P::restriction,O::excepted},
    {"touchattach",B::touchattach,P::restriction,O::excepted},
    {"touchattachself",B::touchattachself,P::restriction,O::refused},
    {"touchattachother",B::touchattachother,P::restriction,O::blocked},
    {"touchthis",B::touchthis,P::nothing,O::blocked},
    {"touchhud",B::touchhud,P::restriction,O::excepted},
    {"touchme",B::touchme,P::exception,O::refused},
    {"interact",B::interact,P::restriction,O::refused},
    {"setgroup",B::setgroup,P::restriction,O::refused},

    {"showinv",B::showinv,P::restriction,O::refused},
    {"viewnote",B::viewnote,P::restriction,O::refused},
    {"viewscript",B::viewscript,P::restriction,O::refused},
    {"viewtexture",B::viewtexture,P::restriction,O::refused},
    {"showworldmap",B::showworldmap,P::restriction,O::refused},
    {"showminimap",B::showminimap,P::restriction,O::refused},
    {"showloc",B::showloc,P::restriction,O::refused},
    {"shownames",B::shownames,P::restriction,O::excepted,sec},
    {"shownametags",B::shownametags,P::value,O::tag,sec,0},
    {"shownearby",B::shownearby,P::restriction,O::refused},
    {"showhovertextall",B::showhovertextall,P::restriction,O::refused},
    {"showhovertext",B::showhovertext,P::refused,O::blocked},
    {"showhovertexthud",B::showhovertexthud,P::restriction,O::refused},
    {"showhovertextworld",B::showhovertextworld,P::restriction,O::refused},

    {"showself",B::showself,P::restriction,O::refused},
    {"showselfhead",B::showselfhead,P::restriction,O::refused},
    {"setdebug",B::setdebug,P::restriction,O::refused},
    {"setenv",B::setenv,P::restriction,O::refused},
    {"setcam",B::setcam,P::restriction,O::refused},
    {"setcam_avdistmin",B::setcam_avdistmin,P::refused,O::metres},
    {"setcam_avdistmax",B::setcam_avdistmax,P::refused,O::metres},
    {"setcam_origindistmin",B::setcam_origindistmin,P::refused,O::metres},
    {"setcam_origindistmax",B::setcam_origindistmax,P::refused,O::metres},
    {"setcam_fovmin",B::setcam_fovmin,P::refused,O::angle},
    {"setcam_fovmax",B::setcam_fovmax,P::refused,O::angle},
    {"setcam_avdist",B::setcam_avdist,P::refused,O::metres},
    {"setcam_textures",B::setcam_textures,P::restriction,O::texture},
    {"setcam_unlock",B::setcam_unlock,P::restriction,O::refused},
    {"setcam_mouselook",B::setcam_mouselook,P::restriction,O::refused},
    {"setcam_eyeoffset",B::setcam_eyeoffset,P::refused,O::triple},
    {"setcam_eyeoffsetscale",B::setcam_eyeoffsetscale,P::refused,O::amount},
    {"setcam_focusoffset",B::setcam_focusoffset,P::refused,O::triple},
    {"camdrawmin",B::camdrawmin,P::refused,O::metres},
    {"camdrawmax",B::camdrawmax,P::refused,O::metres},
    {"camdrawalphamin",B::camdrawalphamin,P::refused,O::amount},
    {"camdrawalphamax",B::camdrawalphamax,P::refused,O::amount},
    {"camdrawcolor",B::camdrawcolor,P::refused,O::colour},
    {"viewtransparent",B::viewtransparent,P::restriction,O::refused},
    {"viewwireframe",B::viewwireframe,P::restriction,O::refused},
    {"setoverlay",B::setoverlay,P::restriction,O::refused},
    {"setoverlay_touch",B::setoverlay_touch,P::restriction,O::refused},
    {"setsphere",B::setsphere,P::restriction,O::refused},

    {"notify",B::notify,P::refused,O::listener},
    {"permissive",B::permissive,P::restriction,O::refused},

    {"touchfar",B::fartouch,P::value,O::metres,false,default_reach},
    {"camdistmin",B::setcam_avdistmin,P::refused,O::metres},
    {"camdistmax",B::setcam_avdistmax,P::refused,O::metres},
    {"camavdist",B::setcam_avdist,P::refused,O::metres},
    {"camtextures",B::setcam_textures,P::restriction,O::texture},
    {"camunlock",B::setcam_unlock,P::restriction,O::refused},
    // The wiki's directions (doc/rlv.md): the most zoom is the smallest view angle.
    {"camzoommin",B::setcam_fovmax,P::value,O::zoom,false,default_view_angle},
    {"camzoommax",B::setcam_fovmin,P::value,O::zoom,false,default_view_angle},
};
// The first rows are the present names, in the enum's order, so that a behaviour finds its row by number.
constexpr bool in_order() {
    if(std::size(rules)<std::size_t(B::count))return false;
    for(std::size_t i=0;i<std::size_t(B::count);++i)if(rules[i].behaviour!=B(i))return false;
    return true;
}
static_assert(in_order(),"rules[] must list every Behaviour, in order");
const Rule& rule_of(Behaviour behaviour) {return rules[std::size_t(behaviour)];}
// The rule a name reads as; `secure` for its _sec form.
const Rule* find_rule(std::string_view name,bool& secure) {
    secure=name.size()>secure_suffix.size() && name.ends_with(secure_suffix);
    if(secure)name.remove_suffix(secure_suffix.size());
    for(const auto& rule:rules)if(rule.name==name)return secure && !rule.secure ? nullptr : &rule;
    return nullptr;
}
// A channel a script can be answered on, from the number the text begins with; not 0 (the avatar would be made to speak)
// and not DEBUG_CHANNEL.
std::optional<std::int32_t> channel(std::string_view text) {
    std::int64_t value=0;const auto read=std::from_chars(text.data(),text.data()+text.size(),value);
    if(read.ec!=std::errc{} || value==0 || value>=debug_channel || value<std::numeric_limits<std::int32_t>::min())return {};
    return std::int32_t(value);
}
bool keeps_empty(Option option) {return option==O::folder || option==O::folder_except;} // the whole of #RLV
// Reads the command's option into the entry: its role, target and values. False when it can't be read.
bool read_option(const Rule& rule,Entry& e) {
    if(!e.has_option) {
        switch(rule.plain) {
            case P::refused: return false;
            case P::restriction: e.role=Role::restriction;break;
            case P::value: e.role=Role::value;e.value=rule.number;break;
            case P::exception: e.role=Role::exception;break;
            case P::nothing: e.role=Role::target;break;
        }
        return true;
    }
    const std::string_view text=e.option;
    const auto id=session::parse_uuid(text);
    const auto target=[&](Role role) {if(!id || *id==Uuid{})return false;e.role=role;e.target=*id;return true;};
    const auto value=[&](std::optional<double> v,double least) {if(!v || *v<least)return false;e.role=Role::value;e.value=v;return true;};
    const auto on_channel=[&](std::string_view from,Role role) {
        const auto c=channel(from);if(!c || *c<0)return false;
        e.role=role;e.value=*c;return true;
    };
    constexpr double any_number=std::numeric_limits<double>::lowest();
    switch(rule.option) {
        case O::refused: return false;
        case O::excepted: return target(Role::exception);
        case O::blocked: return target(Role::target);
        case O::person: if(id)return target(Role::target);e.role=Role::target;return true;
        case O::im: {
            if(id)return target(Role::exception);
            const auto fields=split(text,';');
            if(const auto least=number(fields[0])) {
                if(fields.size()>2 || !value(least,0))return false;
                if(fields.size()==2 && !fields[1].empty()) {e.value2=number(fields[1]);if(!e.value2 || *e.value2<0)return false;}
                return true;
            }
            // RLV names a group by its name, or all of them by "allgroups"; one that begins with a number was read as metres.
            e.role=Role::exception;return true;
        }
        case O::tag: return id ? target(Role::exception) : value(number(text),0);
        case O::metres: return value(number(text),0);
        case O::amount: return value(number(text),any_number);
        case O::angle: return value(number(text),0) && *e.value>0;
        case O::zoom: {
            const auto zoom=number(text);if(!zoom || *zoom<=0)return false;
            const double angle=default_view_angle/ *zoom;
            return std::isfinite(angle) && value(angle,0);
        }
        case O::triple: e.role=Role::value;return vector(text).has_value();
        case O::colour: e.role=Role::value;return vector(text,';').has_value() || vector(text,'/').has_value();
        case O::texture: return target(Role::value);
        case O::answer: return on_channel(text,Role::value);
        case O::channel_out: return on_channel(text,Role::exception);
        case O::channel_blocked: return on_channel(text,Role::target);
        case O::point: e.role=Role::target;return attachment_point(text) || !attachment_group(text).empty();
        case O::layer: e.role=Role::target;return clothing_layer(text).has_value();
        case O::folder: e.role=Role::target;return !id;
        case O::folder_except: e.role=Role::exception;return !id;
        case O::listener: {const auto fields=split(text,';');return fields.size()<=2 && on_channel(fields[0],Role::value);}
    }
    return false;
}
// An entry's option is this one: the same text, or the same number ("5" and "05").
bool same_option(const Entry& e,std::string_view option) {
    if(!e.has_option)return false;
    if(e.option==option)return true;
    const auto wanted=e.value ? whole_number(option) : std::nullopt;
    return wanted && *wanted==*e.value;
}
bool restricts_alone(const Entry& e) {return e.role==Role::restriction || e.role==Role::value;}
bool camera_value(Behaviour b) {return b>=B::setcam_avdistmin && b<=B::setcam_focusoffset;}
std::string id_text(const Uuid& id) {
    constexpr char hex[]="0123456789abcdef";std::string out;
    for(std::size_t i=0;i<id.size();++i) {if(i==4 || i==6 || i==8 || i==10)out+='-';out+=hex[id[i]>>4];out+=hex[id[i]&15];}
    return out;
}
// Counts how deep a message is inside others, whatever way it is left.
struct Deeper { unsigned& depth; explicit Deeper(unsigned& d):depth(d) {++depth;} ~Deeper() {--depth;} };
}

std::string_view name(Behaviour behaviour) {return behaviour<B::count ? rule_of(behaviour).name : std::string_view{};}
std::string_view name(Result result) {
    switch(result) {
        case Result::ok: return "ok";case Result::unknown: return "unknown";case Result::option: return "option";
        case Result::parameter: return "parameter";case Result::refused: return "refused";case Result::unheld: return "unheld";
        case Result::failed: return "failed";
    }
    return {};
}

Engine::Engine() {
    // Only one object may hold these, and a second time fails even for its holder.
    for(const auto single:{B::setcam,B::setenv,B::setdebug})
        on_add(single,[this,single](const Entry&) {return index_[std::size_t(single)].empty() ? Result::ok : Result::refused;});
    on_add(B::setsphere,[this](const Entry& e) {
        return held_by(B::setsphere,e.object) || index_[std::size_t(B::setsphere)].size()<max_spheres ? Result::ok : Result::refused;
    });
    // Every command is told to every listener, so listeners are few.
    on_add(B::notify,[this](const Entry& e) {
        const auto& all=index_[std::size_t(B::notify)];std::size_t own=0;
        for(const auto i:all)if(entries_[i].object==e.object) {if(entries_[i].option==e.option)return Result::ok;++own;}
        return all.size()<max_notify && own<max_notify_each ? Result::ok : Result::refused;
    });
}
void Engine::on_force(std::string_view name,ForceHandler handler,bool listed) {force_.insert_or_assign(std::string(name),Force{std::move(handler),listed});}
void Engine::on_query(std::string_view name,QueryHandler handler,bool listed) {query_.insert_or_assign(std::string(name),Query{std::move(handler),listed});}
void Engine::on_force_family(std::string_view prefix,ForceHandler handler) {force_families_.insert_or_assign(std::string(prefix),Force{std::move(handler),false});}
void Engine::on_query_family(std::string_view prefix,QueryHandler handler) {query_families_.insert_or_assign(std::string(prefix),Query{std::move(handler),false});}
void Engine::on_add(Behaviour behaviour,AddCheck check) {checks_.emplace(behaviour,std::move(check));}
void Engine::on_change(ChangeHandler handler) {listeners_.push_back(std::move(handler));}
void Engine::on_message_end(std::function<void()> handler) {message_ends_.push_back(std::move(handler));}
void Engine::on_gone(std::function<void(const Uuid&)> handler) {gone_.push_back(std::move(handler));}
void Engine::keep(const Uuid& object,bool kept) {
    std::erase(kept_,object);
    if(kept)kept_.push_back(object);
    else {spoke_.push_back(object);forget_silent();}
}

void Engine::set_enabled(bool enabled) {
    if(enabled==enabled_)return;
    enabled_=enabled;++revision_;
    if(enabled)return;
    ++epoch_;waiting_.clear();
    drop([](const Entry&) {return true;},false);
    speakers_.clear();kept_.clear();
}
void Engine::reset() {
    ++epoch_;waiting_.clear();ready_=false;presence_paused_=true;
    drop([](const Entry&) {return true;},false);
    speakers_.clear();kept_.clear();
}
void Engine::set_ready(bool ready,Clock::duration limit) {
    ready_=ready;
    if(!ready || waiting_.empty())return;
    auto waiting=std::exchange(waiting_,{});const auto epoch=epoch_;const auto began=Clock::now();
    for(std::size_t i=0;i<waiting.size() && epoch==epoch_;++i) {
        if(i && Clock::now()-began>=limit)ready_=false;
        if(!ready_) {waiting_.insert(waiting_.begin(),std::make_move_iterator(waiting.begin()+std::ptrdiff_t(i)),std::make_move_iterator(waiting.end()));return;}
        speakers_[waiting[i].object].name=waiting[i].name;
        run_message(waiting[i].object,waiting[i].text);
    }
}

// ---- Commands

// "name[:option][=parameter]". An option may hold '=' (a folder's name can), so the parameter begins at the last one, but
// for @clear, whose parameter is any text. "getstatus;<separator>" without its colon is read as RLVa does.
Engine::Command Engine::parse(std::string_view text) {
    Command c;
    const auto first=text.find('=');
    const bool clear=lower(text.substr(0,text.find_first_of(":=")))=="clear";
    const auto equals=clear ? first : text.rfind('=');
    if(equals!=text.npos) {c.has_parameter=true;c.parameter=lower(text.substr(equals+1));text=text.substr(0,equals);}
    auto option=text.find(':');
    if(const auto semi=text.find(';');semi<option) if(const auto name=lower(text.substr(0,semi));name=="getstatus" || name=="getstatusall")option=semi;
    c.name=lower(text.substr(0,option));
    if(option!=text.npos) {
        c.has_option=true;c.raw_option=std::string(text.substr(text[option]==':' ? option+1 : option));c.option=lower(c.raw_option);
    }
    return c;
}
bool Engine::early(const Command& c) {
    constexpr std::string_view names[]={"version","versionnew","versionnum","versionnumbl","getblacklist","getcommand"};
    return std::ranges::find(names,std::string_view(c.name))!=std::end(names);
}
bool Engine::message(const Uuid& object,std::string_view name,std::string_view text) {
    if(!enabled_)return false;
    if(!is_command(text))return false;
    std::string line(text);
    if(line.size()>max_message) {log(id_text(object)+" sent too long a message");return true;}
    if(depth_>=max_depth) {log(id_text(object)+" sent messages too deep inside others");return true;}
    speakers_[object].name=std::string(cut_utf8(name,255));
    speakers_[object].heard=now_;
    if(!ready_) {
        // What a script asks first, to see that a viewer with RLV is there, is not kept waiting by the login.
        std::string asked="@",later="@";
        for(const auto part:split(std::string_view(line).substr(1),',')) if(!part.empty()) {auto& to=early(parse(part)) ? asked : later;to+=part;to+=',';}
        if(later.size()>1) {
            const auto own=std::ranges::count(waiting_,object,&Waiting::object);
            if(waiting_.size()>=max_waiting || std::size_t(own)>=max_waiting_each)log(id_text(object)+" has too much waiting: dropped "+later);
            else waiting_.push_back({object,std::string(cut_utf8(name,255)),std::move(later)});
        }
        line=std::move(asked);
    }
    if(line.size()>1)run_message(object,line);
    else {spoke_.push_back(object);forget_silent();}
    return true;
}
void Engine::run_message(const Uuid& object,const std::string& text) {
    const auto epoch=epoch_;
    if(!depth_)announced_=0;
    spoke_.push_back(object);
    {
        const Deeper deeper(depth_);
        for(const auto part:split(std::string_view(text).substr(1),',')) {
            if(part.empty())continue;
            const auto result=run(object,parse(part));
            if(host_.log)log(id_text(object)+" "+std::string(part)+" -> "+std::string(rlv::name(result)));
            if(epoch!=epoch_)break; // switched off or reset by what it did
        }
    }
    if(depth_)return;
    for(std::size_t i=0;i<message_ends_.size();++i)message_ends_[i]();
    forget_silent();
}
Result Engine::run(const Uuid& object,const Command& c) {
    const auto& p=c.parameter;
    if(c.name=="clear") {
        if(c.has_option && !c.has_parameter)return Result::parameter;
        drop([&](const Entry& e) {return e.object==object && (p.empty() || e.text().find(p)!=std::string::npos);},false);
        const auto line=p.empty() ? std::string("/clear") : "/clear:"+p;
        announce(line,std::string_view(line).substr(1));
        return Result::ok;
    }
    if(!c.has_parameter)return Result::parameter;
    if(p=="n" || p=="add")return add(object,c);
    if(p=="y" || p=="rem")return remove(object,c);
    const Call call{object,c.name,c.option,c.has_option,c.raw_option};
    // The longest prefix registered that the name goes on from.
    const auto family=[&](const auto& families) {
        auto best=families.end();
        for(auto it=families.begin();it!=families.end();++it)
            if(c.name.size()>it->first.size() && c.name.starts_with(it->first) && (best==families.end() || it->first.size()>best->first.size()))best=it;
        return best;
    };
    if(p=="force") {
        ForceHandler handler;
        if(const auto it=force_.find(c.name);it!=force_.end())handler=it->second.handler;
        else if(const auto f=family(force_families_);f!=force_families_.end())handler=f->second.handler;
        if(!handler)return Result::unknown;
        const Acting acting(*this,object);
        return handler(call);
    }
    const auto to=channel(p);
    if(!to)return Result::parameter;
    bool known=false;auto answer=own_query(call,known);
    if(!known) {
        QueryHandler handler;
        if(const auto it=query_.find(c.name);it!=query_.end())handler=it->second.handler;
        else if(const auto f=family(query_families_);f!=query_families_.end())handler=f->second.handler;
        if(!handler)return Result::unknown;
        answer=handler(call);
    }
    if(answer && *answer==silent)return Result::option;
    reply(*to,answer.value_or(std::string()));
    return answer ? Result::ok : Result::option;
}
Result Engine::add(const Uuid& object,const Command& c) {
    bool secure=false;const auto* rule=find_rule(c.name,secure);
    if(!rule)return Result::unknown;
    Entry e;e.object=object;e.behaviour=rule->behaviour;e.secure=secure;e.name=c.name;e.option=c.option;
    e.has_option=c.has_option && (!c.option.empty() || keeps_empty(rule->option));
    auto result=read_option(*rule,e) ? Result::ok : Result::option;
    const auto [from,to]=checks_.equal_range(e.behaviour);
    for(auto check=from;check!=to && result==Result::ok;++check)result=check->second(e);
    const auto text=e.text();
    if(result==Result::ok) {
        const auto own=std::ranges::count(entries_,object,&Entry::object);
        const bool twice=std::ranges::any_of(index_[std::size_t(e.behaviour)],[&](std::uint32_t i) {
            const auto& held=entries_[i];return held.object==object && held.name==e.name && held.has_option==e.has_option && held.option==e.option;});
        if(!twice) {
            if(entries_.size()>=max_entries || std::size_t(own)>=max_entries_each || (!own && speakers_.size()>max_objects))result=Result::refused;
            else {
                e.serial=next_serial_++;
                index_[std::size_t(e.behaviour)].push_back(std::uint32_t(entries_.size()));
                entries_.push_back(e);
                changed(e,true);
            }
        }
    }
    // Every listener hears of it as it was sent, also when it failed or was held already (RLVa).
    if(enabled_)announce("/"+text+"="+c.parameter,text);
    return result;
}
Result Engine::remove(const Uuid& object,const Command& c) {
    bool secure=false;const auto* rule=find_rule(c.name,secure);
    if(!rule)return Result::unknown;
    Entry wanted;wanted.name=c.name;wanted.option=c.option;wanted.has_option=c.has_option && (!c.option.empty() || keeps_empty(rule->option));
    const auto before=entries_.size();
    const auto text=wanted.text();
    drop([&](const Entry& e) {return e.object==object && e.name==wanted.name && e.has_option==wanted.has_option && e.option==wanted.option;},false);
    const bool gone=entries_.size()<before;
    if(enabled_)announce("/"+text+"="+c.parameter,text);
    return gone ? Result::ok : Result::unheld;
}
// Takes out every entry `gone` names, then tells of each: a listener may give commands or clear others, so nothing here
// is walked while one is told.
void Engine::drop(const std::function<bool(const Entry&)>& gone,bool tell_scripts) {
    std::vector<Entry> removed;
    std::size_t kept=0;
    for(std::size_t i=0;i<entries_.size();++i) {
        if(gone(entries_[i]))removed.push_back(std::move(entries_[i]));
        else {if(kept!=i)entries_[kept]=std::move(entries_[i]);++kept;}
    }
    if(removed.empty())return;
    entries_.resize(kept);index();
    for(const auto& e:removed) {
        changed(e,false);
        if(tell_scripts && enabled_) {const auto text=e.text();announce("/"+text+"=y",text);}
    }
}
void Engine::changed(const Entry& entry,bool added) {
    ++revision_;
    const Change change{entry,added};
    for(std::size_t i=0;i<listeners_.size();++i)listeners_[i](change);
}
void Engine::index() {
    for(auto& places:index_)places.clear();
    for(std::size_t i=0;i<entries_.size();++i)index_[std::size_t(entries_[i].behaviour)].push_back(std::uint32_t(i));
}
void Engine::forget_silent() {
    if(depth_)return;
    for(const auto& object:std::exchange(spoke_,{}))
        if(std::ranges::find(kept_,object)==kept_.end() && std::ranges::none_of(entries_,[&](const Entry& e) {return e.object==object;}))speakers_.erase(object);
}
// Their scripts are not told, but those that listen hear each entry lifted, as if it had been.
void Engine::leave(const std::vector<Uuid>& objects,std::string_view why) {
    const auto epoch=epoch_;
    for(const auto& id:objects) {
        if(epoch!=epoch_)return;
        log(id_text(id)+" "+std::string(why));
        drop([&](const Entry& e) {return e.object==id;},true);
        for(std::size_t i=0;i<gone_.size();++i)gone_[i](id);
        keep(id,false);
    }
}
void Engine::forget(const std::function<bool(const Uuid&,const std::string&)>& which) {
    std::set<Uuid> out;
    for(const auto& [id,speaker]:speakers_)if(which(id,speaker.name))out.insert(id);
    for(const auto& waiting:waiting_)if(!out.contains(waiting.object) && which(waiting.object,waiting.name))out.insert(waiting.object);
    if(out.empty())return;
    std::erase_if(waiting_,[&](const Waiting& waiting) {return out.contains(waiting.object);});
    leave({out.begin(),out.end()},"is blocked");
}
void Engine::update(Clock::time_point now) {
    now_=now;announced_=0;
    if(!enabled_ || speakers_.empty())return;
    if(presence_paused_ || !host_.presence) {
        // Time spent travelling or arriving counts against nobody. What is worn has to arrive again, which can take as long
        // as at login: it is given as long. A rezzed object left behind goes as soon as any.
        for(auto& [id,speaker]:speakers_) {speaker.missing.reset();speaker.heard=now;if(speaker.worn)speaker.seen=false;}
        next_collect_=now;return;
    }
    if(now<next_collect_)return;
    next_collect_=now+collect_every;
    std::vector<Uuid> asked,gone;
    for(const auto& [id,speaker]:speakers_)asked.push_back(id);
    const auto found=host_.presence(asked);
    for(std::size_t i=0;i<asked.size();++i) {
        auto& speaker=speakers_[asked[i]];
        const auto presence=i<found.size() ? found[i] : Presence::unknown;
        if(!speaker.heard)speaker.heard=now;
        if(presence==Presence::present || presence==Presence::worn) {speaker.seen=true;speaker.worn=presence==Presence::worn;}
        if(presence!=Presence::absent) {speaker.missing.reset();continue;}
        if(!speaker.missing)speaker.missing=now;
        // Its last word shows it was there, whatever the scene has of it.
        if(speaker.seen ? now-std::max(*speaker.missing,*speaker.heard)>=seen_grace : now-*speaker.heard>=unseen_grace)gone.push_back(asked[i]);
    }
    leave(gone,"is gone");
}

// ---- Answers

void Engine::reply(std::int32_t to,std::string text) {
    if(host_.reply)host_.reply(to,std::string(cut_utf8(text,to<0 ? negative_reply_bytes : reply_bytes)));
}
void Engine::announce(std::string_view text,std::string_view matched) {
    if(!enabled_ || !present(B::notify))return;
    if(matched.starts_with('/'))matched.remove_prefix(1);
    const auto within=lower(matched);
    std::vector<std::int32_t> to; // first who, then the telling: a reply reaches into the viewer
    for(const auto i:index_[std::size_t(B::notify)]) {
        const auto fields=split(entries_[i].option,';');
        if(fields.size()<2 || within.find(fields[1])!=std::string::npos)to.push_back(std::int32_t(*entries_[i].value));
    }
    const std::string line(text);
    for(const auto c:to) {
        if(announced_==max_announced) {++announced_;log("too much for @notify at once: the rest is dropped");}
        if(announced_>max_announced)return;
        ++announced_;reply(c,line);
    }
}
std::string Engine::version(std::string_view brand) const {
    return std::string(brand)+" viewer v"+std::string(protocol_version)+" (RLVa "+std::string(rlva_version)+"; Prism "+
        (host_.viewer_version ? host_.viewer_version() : std::string("0"))+")";
}
std::optional<std::string> Engine::own_query(const Call& call,bool& known) const {
    known=true;
    if(call.name=="version")return version("RestrainedLife"); // the old word, on purpose
    if(call.name=="versionnew")return version("RestrainedLove");
    if(call.name=="versionnum") {
        if(call.option.empty())return std::to_string(protocol_number);
        if(call.option=="impl")return std::to_string(rlva_number);
        return {};
    }
    if(call.name=="versionnumbl")return std::to_string(protocol_number)+","; // the number, then the blacklist: Prism has none
    if(call.name=="getblacklist")return std::string();
    if(call.name=="getcommand") {bool read=true;auto text=commands(call.option,read);if(read)return text;return {};}
    if(call.name=="getstatus")return status(&call.object,call.option);
    if(call.name=="getstatusall")return status(nullptr,call.option);
    known=false;return {};
}
std::string Engine::commands(std::string_view option,bool& read) const {
    const auto fields=split(option,';');
    const auto type=fields.size()>1 ? fields[1] : std::string_view{};
    const bool all=type.empty() || type=="any";
    if(fields.size()>3 || (!all && type!="add" && type!="force" && type!="reply")) {read=false;return {};}
    const auto separator=fields.size()>2 ? fields[2] : std::string_view(";");
    std::string out;bool first=true;
    const auto list=[&](std::string_view name) {
        if(name.find(fields[0])==name.npos)return;
        if(!first)out+=separator;
        out+=name;first=false;
    };
    if(all || type=="add")for(const auto& rule:rules) {list(rule.name);if(rule.secure)list(std::string(rule.name)+std::string(secure_suffix));}
    if(all || type=="force")for(const auto& [name,force]:force_)if(force.listed)list(name);
    if(all || type=="reply") {
        for(const std::string_view name:{"version","versionnew","versionnum","versionnumbl","getblacklist","getcommand","getstatus","getstatusall"})list(name);
        for(const auto& [name,query]:query_)if(query.listed)list(name);
    }
    return out;
}
std::string Engine::status(const Uuid* object,std::string_view option) const {
    const auto at=option.find(';');
    const auto filter=option.substr(0,at);
    auto separator=at==option.npos ? std::string_view{} : option.substr(at+1);
    if(separator.empty())separator="/";
    std::vector<std::string> parts;std::map<Uuid,std::size_t> places; // each object's, in the order they first gave one
    for(const auto& e:entries_) {
        if(object && e.object!=*object)continue;
        const auto text=e.text();
        if(text.find(filter)==std::string::npos)continue;
        const auto place=places.try_emplace(e.object,parts.size());if(place.second)parts.emplace_back();
        auto& part=parts[place.first->second];part+=separator;part+=text;
    }
    std::string out;
    for(const auto& part:parts)out+=part;
    return out;
}

// ---- What is restricted

bool Engine::counts(const Entry& e) const {
    if(!e.restricts())return true;
    if(acting_ && e.object==*acting_)return false;
    const auto& camera=index_[std::size_t(B::setcam)];
    return camera.empty() || !camera_value(e.behaviour) || e.object==entries_[camera.front()].object;
}
bool Engine::strict(const Entry& e) const {return e.secure || (rule_of(e.behaviour).secure && held(B::permissive));}
bool Engine::held(Behaviour behaviour) const {
    return present(behaviour) && std::ranges::any_of(index_[std::size_t(behaviour)],[&](std::uint32_t i) {return restricts_alone(entries_[i]) && counts(entries_[i]);});
}
bool Engine::held_by(Behaviour behaviour,const Uuid& object) const {
    return present(behaviour) && std::ranges::any_of(index_[std::size_t(behaviour)],[&](std::uint32_t i) {return restricts_alone(entries_[i]) && entries_[i].object==object;});
}
bool Engine::held_by_other(Behaviour behaviour,const Uuid& object) const {
    return present(behaviour) && std::ranges::any_of(index_[std::size_t(behaviour)],[&](std::uint32_t i) {return restricts_alone(entries_[i]) && entries_[i].object!=object;});
}
// Whether the plain restriction, if there is one, has an exception that counts. `names` tells whether an entry names what
// is asked about.
template<class Names> bool Engine::excepted(Behaviour behaviour,const Names& names) const {
    if(!present(behaviour))return true;
    const auto& places=index_[std::size_t(behaviour)];
    const auto exception=[&](const Uuid* from) {
        return std::ranges::any_of(places,[&](std::uint32_t i) {
            const auto& e=entries_[i];return e.role==Role::exception && (!from || e.object==*from) && names(e);});
    };
    bool plain=false;
    for(const auto i:places) {
        const auto& e=entries_[i];
        if(e.has_option || !restricts_alone(e) || !counts(e))continue;
        plain=true;
        if(strict(e) && !exception(&e.object))return false;
    }
    return !plain || exception(nullptr);
}
// Whether a target entry names it. For @sendimto and @sendchannel_except, an object that holds the strict form without an
// option (@sendimto_sec=n) narrows the block to what it lists too; the other lists block whatever anyone names (RLVa).
template<class Names> bool Engine::blocked(Behaviour behaviour,const Names& names) const {
    if(!present(behaviour))return false;
    const auto& places=index_[std::size_t(behaviour)];
    const auto listed=[&](const Uuid* by) {
        return std::ranges::any_of(places,[&](std::uint32_t i) {
            const auto& e=entries_[i];return e.role==Role::target && (!by || e.object==*by) && counts(e) && names(e);});
    };
    if(!listed(nullptr))return false;
    if(behaviour!=B::sendimto && behaviour!=B::sendchannel_except)return true;
    for(const auto i:places) {const auto& e=entries_[i];if(e.role==Role::target && !e.has_option && counts(e) && strict(e) && !listed(&e.object))return false;}
    return true;
}
bool Engine::allowed(Behaviour behaviour,const Uuid& target) const {
    return excepted(behaviour,[&](const Entry& e) {return target!=Uuid{} && e.target==target;});
}
bool Engine::allowed(Behaviour behaviour,std::string_view option) const {
    return excepted(behaviour,[&](const Entry& e) {return same_option(e,option);});
}
bool Engine::targeted(Behaviour behaviour,const Uuid& target) const {
    return blocked(behaviour,[&](const Entry& e) {return target!=Uuid{} && e.target==target;});
}
bool Engine::targeted(Behaviour behaviour,std::string_view option) const {
    return blocked(behaviour,[&](const Entry& e) {return same_option(e,option);});
}
bool Engine::granted(Behaviour behaviour,const Uuid& target) const {
    if(!present(behaviour))return false;
    const auto root=[&](const Uuid& id) {return host_.root ? host_.root(id) : id;};
    std::optional<Uuid> whole; // the target's linkset, looked up once
    return std::ranges::any_of(index_[std::size_t(behaviour)],[&](std::uint32_t i) {
        const auto& e=entries_[i];
        if(e.role!=Role::exception)return false;
        if(behaviour==B::touchme)return target!=Uuid{} && (e.object==target || root(e.object)==(whole ? *whole : whole.emplace(root(target))));
        return !e.has_option || (target!=Uuid{} && e.target==target);
    });
}
std::optional<double> Engine::lowest(Behaviour behaviour) const {
    std::optional<double> best;
    if(present(behaviour))for(const auto i:index_[std::size_t(behaviour)]) {
        const auto& e=entries_[i];if(e.role==Role::value && e.value && counts(e) && (!best || *e.value<*best))best=e.value;
    }
    return best;
}
std::optional<double> Engine::highest(Behaviour behaviour) const {
    std::optional<double> best;
    if(present(behaviour))for(const auto i:index_[std::size_t(behaviour)]) {
        const auto& e=entries_[i];if(e.role==Role::value && e.value && counts(e) && (!best || *e.value>*best))best=e.value;
    }
    return best;
}
std::vector<const Entry*> Engine::of(Behaviour behaviour) const {
    std::vector<const Entry*> out;
    if(present(behaviour))for(const auto i:index_[std::size_t(behaviour)])if(counts(entries_[i]))out.push_back(&entries_[i]);
    return out;
}
std::vector<Uuid> Engine::objects() const {
    std::vector<Uuid> out;std::set<Uuid> seen;
    for(const auto& e:entries_)if(seen.insert(e.object).second)out.push_back(e.object);
    return out;
}
std::string Engine::object_name(const Uuid& object) const {
    const auto it=speakers_.find(object);return it==speakers_.end() ? std::string() : it->second.name;
}

// ---- Reading options

std::string lower(std::string_view text) {
    std::string out(text);
    for(auto& c:out)if(c>='A' && c<='Z')c=char(c+32);
    return out;
}
std::vector<std::string_view> split(std::string_view text,char separator) {
    std::vector<std::string_view> out;
    for(;;) {
        const auto at=text.find(separator);
        out.push_back(text.substr(0,at));
        if(at==text.npos)return out;
        text.remove_prefix(at+1);
    }
}
namespace {
std::optional<double> read_number(std::string_view text,bool whole) {
    if(text.starts_with('+'))text.remove_prefix(1);
    if(text.starts_with('+') || text.empty())return {};
    double value=0;const auto* end=text.data()+text.size();
    const auto read=std::from_chars(text.data(),end,value);
    if(read.ec!=std::errc{} || !std::isfinite(value) || (whole && read.ptr!=end))return {};
    return value;
}
constexpr std::string_view point_names[]={"","chest","skull","left shoulder","right shoulder","left hand","right hand","left foot","right foot",
    "spine","pelvis","mouth","chin","left ear","right ear","left eyeball","right eyeball","nose","r upper arm","r forearm","l upper arm",
    "l forearm","right hip","r upper leg","r lower leg","left hip","l upper leg","l lower leg","stomach","left pec","right pec","center 2",
    "top right","top","top left","center","bottom left","bottom","bottom right","neck","root","left ring finger","right ring finger",
    "tail base","tail tip","left wing","right wing","jaw","alt left ear","alt right ear","alt left eye","alt right eye","tongue","groin",
    "left hind foot","right hind foot"};
static_assert(std::size(point_names)==56);
constexpr std::uint8_t head_points[]={2,11,12,13,14,15,16,17,47,48,49,50,51,52},torso_points[]={1,9,10,28,29,30,39,40,43,44,45,46,53},
    arm_points[]={3,4,5,6,18,19,20,21,41,42},leg_points[]={7,8,22,23,24,25,26,27,54,55},hud_points[]={31,32,33,34,35,36,37,38};
constexpr std::string_view layer_names[]={"shape","skin","hair","eyes","shirt","pants","shoes","socks","jacket","gloves","undershirt","underpants",
    "skirt","alpha","tattoo","physics","universal"}; // by wearable type
}
std::optional<double> number(std::string_view text) {return read_number(text,false);}
std::optional<double> whole_number(std::string_view text) {return read_number(text,true);}
std::optional<Vec3> vector(std::string_view text,char separator) {
    const auto fields=split(text,separator);
    if(fields.size()!=3)return {};
    Vec3 out{};
    for(std::size_t i=0;i<3;++i) {
        const auto value=number(fields[i]);
        if(!value || std::abs(*value)>std::numeric_limits<float>::max())return {};
        out[i]=float(*value);
    }
    return out;
}
std::string_view cut_utf8(std::string_view text,std::size_t bytes) {
    if(text.size()<=bytes)return text;
    while(bytes && (static_cast<unsigned char>(text[bytes])&0xc0)==0x80)--bytes;
    return text.substr(0,bytes);
}
std::optional<std::uint8_t> attachment_point(std::string_view name) {
    const auto wanted=lower(name);
    for(std::size_t i=1;i<std::size(point_names);++i)if(point_names[i]==wanted)return std::uint8_t(i);
    return {};
}
std::string_view attachment_point_name(std::uint8_t point) {return point<std::size(point_names) ? point_names[point] : std::string_view{};}
std::span<const std::uint8_t> attachment_group(std::string_view name) {
    const auto wanted=lower(name);
    if(wanted=="head")return head_points;
    if(wanted=="torso")return torso_points;
    if(wanted=="arms")return arm_points;
    if(wanted=="legs")return leg_points;
    if(wanted=="hud")return hud_points;
    return {};
}
std::optional<std::uint8_t> clothing_layer(std::string_view name) {
    const auto wanted=lower(name);
    for(std::size_t i=0;i<std::size(layer_names);++i)if(layer_names[i]==wanted)return std::uint8_t(i);
    return {};
}
std::string_view clothing_layer_name(std::uint8_t wearable) {return wearable<std::size(layer_names) ? layer_names[wearable] : std::string_view{};}
}
