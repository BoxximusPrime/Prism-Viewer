#include "rlv_world.h"
#include "inventory.h"
#include "session.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <numbers>

namespace prism::rlv {
namespace {
using B=Behaviour;
constexpr double nowhere=std::numeric_limits<double>::infinity();
constexpr auto ground_patience=std::chrono::seconds(5);  // for standing up, before a script's sit on the ground
constexpr auto stand_patience=std::chrono::seconds(5);   // a seat left this soon after a stand went out was left by it
constexpr auto sit_patience=std::chrono::seconds(8);     // a sit takes up to 5 s to go out and 3 s to be answered (Session)
constexpr auto seat_gap=std::chrono::milliseconds(1500); // a crossing loses the seat for a moment: no standing up (ui_hover_height.cpp)
constexpr auto group_patience=std::chrono::seconds(5);   // between tries to get the held group back
constexpr auto group_pause=std::chrono::seconds(60);     // between groups scripts may set (RLVa's limit)
constexpr auto title_patience=std::chrono::seconds(30);
constexpr double away_after=30*60;                       // seconds without anything done (@allowidle)
constexpr float hover_reach=3.f;                         // metres: Session::set_hover_height's
double apart(const Vec3& a,const Vec3& b) {
    double sum=0;for(unsigned i=0;i<3;++i) {const double d=double(a[i])-b[i];sum+=d*d;}
    return std::isfinite(sum) ? std::sqrt(sum) : nowhere;
}
// What can be meant by a name in lower case: one that is it, else the last that begins with it.
template<class List,class Name> auto named(List& list,const std::string& wanted,const Name& name)->decltype(&*list.begin()) {
    decltype(&*list.begin()) found=nullptr;
    for(auto& item:list) {
        const auto text=lower(name(item));
        if(text==wanted)return &item;
        if(!wanted.empty() && text.starts_with(wanted))found=&item;
    }
    return found;
}
std::string trimmed(std::string_view text) {
    while(text.starts_with(' '))text.remove_prefix(1);
    while(text.ends_with(' '))text.remove_suffix(1);
    return std::string(text);
}
}

WorldActions::WorldActions(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {
    engine_.on_force("sit",[this](const Call& call) {return force_sit(call);});
    engine_.on_force("sitground",[this](const Call& call) {return force_ground(call);});
    engine_.on_force("unsit",[this](const Call& call) {return force_stand(call);});
    engine_.on_force("tpto",[this](const Call& call) {return force_teleport(call);});
    engine_.on_force("fly",[this](const Call& call) {return force_fly(call);});
    engine_.on_force("setrot",[this](const Call& call) {return force_face(call);},false);
    engine_.on_force("adjustheight",[this](const Call& call) {return force_hover(call);});
    engine_.on_force("setgroup",[this](const Call& call) {return force_group(call);});
    engine_.on_query("getsitid",[this](const Call&) -> std::optional<std::string> {
        const auto me=place();return session::inventory_uuid(me && me->seated ? me->seat : Uuid{});
    });
    engine_.on_query("getheightoffset",[this](const Call& call) {return hover_text(call);});
    engine_.on_query("getgroup",[this](const Call&) -> std::optional<std::string> {
        const auto active=active_group();
        if(active!=Uuid{})for(const auto& group:groups())if(group.id==active)return group.name;
        if(auto* session=online();session && active!=Uuid{})if(auto name=session->agent_data().group_name;!name.empty())return name;
        return "none";
    });
    engine_.on_change([this](const Change& change) {
        const auto b=change.entry.behaviour;
        if(!((b>=B::tplm && b<=B::setgroup) || b==B::notify))return;
        changed_=true;
        if(!change.added || !change.entry.restricts())return;
        if(b==B::fly)land_=true;
        if(b==B::edit || ((b==B::rez || b==B::interact) && !may_build()))leave_build_=true;
        if(b==B::setgroup && !kept_group_ && group_known())kept_group_=active_group();
    });
    // What came of the whole message, before anything else of this frame: "@sit:<id>=force,unsit=n" sits first.
    engine_.on_message_end([this] {if(changed_)apply();});
}

// ---- What the viewer knows
std::optional<WorldActions::Thing> WorldActions::thing(const Uuid& prim) const {
    if(offline_) {
        const auto it=offline_->things.find(prim);
        return it==offline_->things.end() ? std::nullopt : std::optional(it->second);
    }
    return access_.thing ? access_.thing(prim) : std::nullopt;
}
std::optional<WorldActions::Place> WorldActions::place() const {
    if(offline_)return offline_->place;
    return access_.place ? access_.place() : std::nullopt;
}
double WorldActions::distance(const Uuid& prim,std::optional<Vec3> point) const {
    const auto me=place();if(!me)return nowhere;
    const auto it=thing(prim);
    double nearest=nowhere;
    if(point)nearest=apart(me->at,*point);
    // The place clicked counts for the whole linkset: a menu acts on the object, not on the prim under the pointer.
    else if(click_ && (click_->prim==prim || (it && it->root!=Uuid{} && engine_.host().root && engine_.host().root(click_->prim)==it->root)))nearest=apart(me->at,click_->point);
    else if(it && it->position)nearest=apart(me->at,*it->position);
    return nearest;
}
bool WorldActions::excepted(B b,const Uuid& root,const Uuid& wearer) const {
    for(const auto* entry:engine_.of(b))if(entry->role==Role::exception && entry->target!=Uuid{} && (entry->target==root || entry->target==wearer))return true;
    return false;
}

// ---- What may be done
bool WorldActions::touch_limited() const {
    if(!engine_.any())return false;
    for(const auto b:{B::fartouch,B::touchall,B::touchworld,B::touchattach,B::touchattachself,B::touchattachother,B::touchthis,B::touchhud,B::interact})
        if(engine_.present(b))return true;
    return false;
}
bool WorldActions::may_touch(const Uuid& prim,std::optional<Vec3> point) const {
    if(!touch_limited())return true;
    const auto it=thing(prim).value_or(Thing{prim}); // what is not known counts as an object in the world
    const auto root=it.root!=Uuid{} ? it.root : prim;
    const bool worn=it.wearer!=Uuid{},own=worn && it.wearer==self();
    if(engine_.held(B::interact) && !it.hud)return false;
    if(engine_.granted(B::touchme,prim))return true;
    if(engine_.targeted(B::touchthis,root))return false;
    if(it.hud)return engine_.allowed(B::touchhud,root);
    if(engine_.held(B::touchall))return false;
    if(worn) {
        // One list of exceptions for all three: @touchattach's, which name an object or an avatar.
        const bool restricted=engine_.held(B::touchattach) || engine_.held(own ? B::touchattachself : B::touchattachother);
        if(restricted && !excepted(B::touchattach,root,it.wearer))return false;
        if(!own && engine_.targeted(B::touchattachother,it.wearer))return false;
        if(own)return true;
    }
    else if(!engine_.allowed(B::touchworld,root))return false;
    const auto reach=engine_.lowest(B::fartouch);
    return !reach || distance(prim,point)<=*reach;
}
bool WorldActions::may_reach(const Uuid& prim,std::optional<Vec3> point) const {
    const auto reach=engine_.any() ? engine_.lowest(B::fartouch) : std::nullopt;
    if(!reach && !engine_.held(B::interact))return true;
    const auto it=thing(prim);
    // The agent's own: its menu takes it off, which other restrictions decide.
    if(it && (it->hud || (it->wearer!=Uuid{} && it->wearer==self())))return true;
    return !engine_.held(B::interact) && distance(prim,point)<=*reach;
}
bool WorldActions::may_edit(const Uuid& prim) const {
    if(!engine_.any())return true;
    const bool interact=engine_.held(B::interact);
    const auto reach=engine_.lowest(B::fartouch);
    if(!interact && !reach && !engine_.held(B::edit) && !engine_.present(B::editobj) && !engine_.held(B::editworld) && !engine_.held(B::editattach))return true;
    const auto it=thing(prim).value_or(Thing{prim});
    const auto root=it.root!=Uuid{} ? it.root : prim;
    if(!engine_.allowed(B::edit,root) || engine_.targeted(B::editobj,root))return false;
    if(it.hud)return true;
    if(interact)return false;
    const bool worn=it.wearer!=Uuid{};
    if(engine_.held(worn ? B::editattach : B::editworld))return false;
    if(worn && it.wearer==self())return true;
    return !reach || distance(prim,{})<=*reach;
}
bool WorldActions::may_build() const {
    return !engine_.any() || !engine_.held(B::edit) || !(engine_.held(B::rez) || engine_.held(B::interact));
}
bool WorldActions::may_rez() const {return !engine_.held(B::rez) && !engine_.held(B::interact);}
bool WorldActions::may_stand() const {
    if(!engine_.held(B::unsit))return true;
    const auto me=place();return !me || !me->seated;
}
bool WorldActions::may_sit() const {return !engine_.held(B::sit) && may_stand();}
bool WorldActions::may_sit_on(const Uuid& prim) const {
    if(!engine_.any())return true;
    if(!may_sit() || engine_.held(B::interact))return false;
    // Nearer than both, where @fartouch itself lets a touch at just its distance through.
    auto reach=engine_.lowest(B::sittp);
    if(const auto far=engine_.lowest(B::fartouch))reach=std::min(*far,reach.value_or(nowhere));
    return !reach || distance(prim,{})<*reach;
}
WorldActions::Moves WorldActions::moves() const {
    if(!engine_.any())return {};
    return {engine_.held(B::fly),engine_.held(B::jump),engine_.held(B::temprun),engine_.held(B::alwaysrun)};
}

// ---- The session's gate
void WorldActions::limits(session::TeleportLimits& out,const Place* me) const {
    out={};
    if(!engine_.any())return;
    out.none=engine_.held(B::unsit) && me && me->seated;
    out.remote=!engine_.held(B::tploc);
    out.local=engine_.lowest(B::tplocal);
    if(const auto sit=engine_.lowest(B::sittp))out.local=std::min(*sit,out.local.value_or(nowhere));
    if(me)out.from={double(me->region>>32)+me->local[0],double(me->region&0xffffffffu)+me->local[1],double(me->local[2])};
    // Nothing can be measured from nowhere.
    else if(out.local)out.local=0;
}
bool WorldActions::teleport(const session::TeleportDestination& destination,session::TeleportLimits& out) {
    Trip trip;
    if(forcing_)trip.actor=engine_.acting();
    trip.home=destination.landmark && *destination.landmark==Uuid{};
    trip.landmark=(destination.landmark && !trip.home) || destination.preset;
    trip.lure=destination.lure.has_value();trip.free=returning_;
    out={};
    if(engine_.any() && !trip.free) {
        const auto me=place();limits(out,me ? &*me : nullptr);
        if(trip.home ? engine_.held(B::tplm) && engine_.held(B::tploc) : trip.landmark && engine_.held(B::tplm))out.none=true;
        // These are not measured: they go where they go.
        if(trip.home || trip.landmark || trip.lure) {out.remote=true;out.local.reset();}
    }
    out.quiet=forcing_ || returning_;
    // The home place, a landmark's and an offer's region are not known here. A name is looked up by the circuit, which asks
    // again with what it found.
    if(!out.allows(destination.handle.value_or(0),destination.position))return false;
    // The session may still say no: the one under way stays the one, and @standtp's place stands until an arrival (watch_seat).
    if(auto* session=online();!session || !session->teleporting())trip_=trip;
    return true;
}
bool WorldActions::seat(session::SeatCommand& command) {
    if(engine_.any() && !command.forced && !may_seat(command))return false; // a script's was judged by its own rules
    asked_seat(command);
    return true;
}
void WorldActions::asked_seat(const session::SeatCommand& command) {
    if(command.stand) {stand_asked_=now_;sit_asked_.reset();return;} // the circuit drops a sit's answer then
    stand_asked_.reset();stand_.reset();
    if(!command.ground)sit_asked_=now_;
}
bool WorldActions::may_seat(session::SeatCommand& command) const {
    if(command.stand)return may_stand();
    if(!may_sit())return false;
    if(!command.ground && !may_sit_on(command.target.id))return false;
    // @standtp: whoever wants another seat stands up instead, and goes back.
    if(engine_.held(B::standtp))if(const auto me=place();me && me->seated) {
        command.stand=true;command.ground=me->seat==Uuid{};
        if(!command.ground)command.target=me->self;
    }
    return true;
}
bool WorldActions::touch(const session::Touch& touch) {return may_touch(touch.object,touch.surface.position);}
bool WorldActions::edit(const session::ObjectEdit& edit) {
    if(!engine_.any())return true;
    using Kind=session::ObjectEdit::Kind;
    // Selecting asks the simulator what an object is; what may not be edited is not kept selected (main.cpp).
    if(edit.kind==Kind::select || edit.kind==Kind::deselect)return true;
    const bool making=edit.kind==Kind::create || edit.kind==Kind::duplicate || edit.kind==Kind::duplicate_ray;
    const bool taking=edit.kind==Kind::remove && edit.destination!=session::derez_trash;
    if((making || (edit.kind==Kind::remove && !taking)) && !may_rez())return false;
    if(edit.kind==Kind::create)return true;
    const auto may=[&](const Uuid& prim) {return taking ? !engine_.held(B::interact) && may_reach(prim) : may_edit(prim);};
    if(!may(edit.object.id))return false;
    if(edit.locals.size()>1 && access_.roots)for(const auto& root:access_.roots(edit.object.region,edit.locals))if(root!=edit.object.id && !may(root))return false;
    return true;
}
bool WorldActions::task(const session::TaskRequest& request) {
    if(!engine_.any())return true;
    using Kind=session::TaskRequest::Kind;
    if(request.kind==Kind::covenant)return true;
    if(request.kind==Kind::rez_object)return may_rez();
    return change(request.object.id);
}
bool WorldActions::change(const Uuid& prim) {return prim==Uuid{} || may_edit(prim);} // a null prim: something in the inventory
bool WorldActions::commerce(const session::CommerceCommand& command) {
    using Kind=session::CommerceKind;
    if(!engine_.any())return true;
    if(command.kind==Kind::pay_avatar)return may_pay();
    if(command.kind==Kind::buy || command.kind==Kind::pay)return may_buy() && may_reach(command.object.id);
    return true; // reading its name and price
}
bool WorldActions::parcel(const session::ParcelAction& action) {return action.kind!=session::ParcelAction::Kind::return_objects || !engine_.held(B::rez);}

// ---- Sending
bool WorldActions::send(const session::SeatCommand& command) {
    if(auto* session=online())return session->request_seat(command);
    if(!offline_)return false;
    asked_seat(command);
    say(command.stand ? "sends stand" : command.ground ? "sends sit on the ground" : "sends sit on "+session::inventory_uuid(command.target.id));
    return true;
}
bool WorldActions::send(session::TeleportDestination destination,bool& refused) {
    refused=false;
    if(auto* session=online()) {
        const auto reason=session->teleport(std::move(destination));
        refused=reason==session::gate_refusal;return reason.empty();
    }
    if(!offline_)return false;
    session::TeleportLimits out;refused=!teleport(destination,out);trip_.reset();
    char text[200];
    std::snprintf(text,sizeof text," %.7g/%.7g/%.7g facing %.2f,%.2f",destination.position[0],destination.position[1],destination.position[2],destination.look_at[0],destination.look_at[1]);
    const auto where=destination.handle ? std::to_string(*destination.handle>>32)+","+std::to_string(*destination.handle&0xffffffffu) : destination.region;
    say(refused ? "refused: teleport" : "sends teleport to "+where+text);
    return !refused;
}

// ---- Forced actions
Result WorldActions::force_sit(const Call& call) {
    if(call.option.empty())return force_ground(call);
    const auto id=session::parse_uuid(call.option);if(!id)return Result::option;
    if(*id==Uuid{})return force_ground(call);
    // Whoever holds @sit, the one asking included; @sittp, @fartouch and @interact are for the person's own.
    if(engine_.held(B::sit) || engine_.held_by(B::sit,call.object))return Result::refused;
    const auto me=place();
    if(me && me->seated)for(const auto b:{B::unsit,B::standtp})if(engine_.held(b) || engine_.held_by(b,call.object))return Result::refused;
    const auto it=thing(*id);
    if(!it || it->wearer!=Uuid{} || it->hud)return Result::failed;
    session::SeatCommand command;command.target=it->part;command.forced=true;ground_.reset();
    return send(command) ? Result::ok : Result::failed;
}
Result WorldActions::force_ground(const Call& call) {
    if(engine_.held(B::sit) || (call.name=="sit" && engine_.held_by(B::sit,call.object)))return Result::refused;
    const auto me=place();
    if(!me)return Result::failed;
    if(me->seated) {
        if(engine_.held(B::unsit) || (call.name=="sit" && engine_.held_by(B::unsit,call.object)))return Result::refused;
        if(me->seat==Uuid{} && !me->unknown_seat)return Result::ok; // on the ground already
        session::SeatCommand stand;stand.stand=stand.forced=true;stand.target=me->self;
        if(!send(stand))return Result::failed;
        ground_=Pending{call.object,now_+ground_patience};
        return Result::ok;
    }
    session::SeatCommand command;command.ground=command.forced=true;
    return send(command) ? Result::ok : Result::failed;
}
Result WorldActions::force_stand(const Call& call) {
    if(engine_.held(B::unsit))return Result::refused; // another's: its own does not stop it
    const auto me=place();if(!me)return Result::failed;
    ground_.reset();
    session::SeatCommand command;command.stand=command.forced=true;command.target=me->self;
    // A sit still on its way: standing up from the ground takes its place in the session and has the circuit drop its answer.
    // One that comes through all the same is stood up from (watch_seat).
    if(!me->seated) {
        if(!sit_asked_ || now_-*sit_asked_>=sit_patience)return Result::ok;
        const auto until=*sit_asked_+sit_patience;
        command.ground=true;if(!send(command))return Result::failed;
        stand_=Pending{call.object,until};
        return Result::ok;
    }
    command.ground=me->seat==Uuid{};
    return send(command) ? Result::ok : Result::failed;
}
Result WorldActions::force_teleport(const Call& call) {
    const auto halves=split(call.raw_option,';');
    if(halves.empty() || halves.size()>2)return Result::option;
    session::TeleportDestination to;
    if(halves.size()==2) {
        const auto angle=whole_number(halves[1]);if(!angle)return Result::option;
        to.look_at={float(std::cos(*angle)),float(std::sin(*angle)),0}; // from east, anticlockwise
    }
    const auto parts=split(halves[0],'/');
    if(parts.size()!=3 && parts.size()!=4)return Result::option;
    std::array<double,3> at{};
    for(unsigned i=0;i<3;++i) {const auto value=whole_number(parts[parts.size()-3+i]);if(!value)return Result::option;at[i]=*value;}
    if(parts.size()==4) {
        to.region=trimmed(parts[0]);if(to.region.empty() || to.region.size()>63)return Result::option;
        for(unsigned i=0;i<2;++i)to.position[i]=float(std::clamp(at[i],0.,256.));
    } else {
        // Off the map, or its very first region: no grid has land there, and the message could not name it.
        for(unsigned i=0;i<2;++i)if(at[i]<256 || at[i]>=16777216)return Result::option;
        const auto x=std::uint64_t(at[0])/256*256,y=std::uint64_t(at[1])/256*256;
        to.handle=x<<32|y;to.position={float(at[0]-double(x)),float(at[1]-double(y)),0};
    }
    to.position[2]=float(std::clamp(at[2],0.,4096.));
    forcing_=true;bool refused=false;const bool sent=send(std::move(to),refused);forcing_=false;
    // The one who asked is not told that a restriction stopped it.
    return sent || refused ? Result::ok : Result::failed;
}
Result WorldActions::force_fly(const Call& call) {
    const bool on=call.option.empty() || call.option=="true" || call.option=="1";
    if(!on && call.option!="false" && call.option!="0")return Result::option;
    if(on && engine_.held(B::fly))return Result::refused;
    if(offline_) {offline_->flying=on;say(on ? "flies" : "lands");return Result::ok;}
    const auto me=place();
    if(!access_.fly || !me)return Result::failed;
    if(on && me->seated)return Result::failed;
    access_.fly(on);return Result::ok;
}
Result WorldActions::force_face(const Call& call) {
    const auto angle=whole_number(call.option);if(!angle)return Result::option;
    const auto me=place();if(!me || me->seated)return Result::failed;
    // 0 is north and it grows clockwise; the body's heading is from east, anticlockwise.
    const double yaw=std::remainder(std::numbers::pi/2-*angle,2*std::numbers::pi);
    if(offline_) {char text[48];std::snprintf(text,sizeof text,"faces %.4f",yaw);say(text);return Result::ok;}
    if(!access_.face)return Result::failed;
    access_.face(float(yaw));return Result::ok;
}
Result WorldActions::force_hover(const Call& call) {
    const auto parts=split(call.option,';');
    std::array<double,3> value{0,0,0};
    if(parts.empty() || parts.size()>3)return Result::option;
    for(std::size_t i=0;i<parts.size();++i) {const auto number=whole_number(parts[i]);if(!number)return Result::option;value[i]=*number;}
    double height=value[0]/100;
    if(parts.size()>1) {
        const auto own=offline_ ? std::optional<float>(1.f) : access_.pelvis_to_foot ? access_.pelvis_to_foot() : std::nullopt;
        if(!own)return Result::failed;
        height=(value[0]-*own)*value[1]+value[2];
    }
    if(!std::isfinite(height))return Result::option;
    const float hover=std::clamp(float(height),-hover_reach,hover_reach);
    if(offline_) {char text[48];std::snprintf(text,sizeof text,"hovers at %.3f",hover);say(text);offline_->hover=hover;return Result::ok;}
    auto* session=online();
    return session && session->set_hover_height(hover,true) ? Result::ok : Result::failed;
}
std::optional<std::string> WorldActions::hover_text(const Call& call) const {
    if(!call.option.empty())return {};
    auto* session=online();
    const float height=offline_ ? offline_->hover : session ? session->hover_height().height.value_or(0.f) : 0.f;
    // Tidied, so that nothing is told as "-0.00".
    const double centimetres=std::round(double(height)*10000)/100;
    char text[32];std::snprintf(text,sizeof text,"%.2f",centimetres==0 ? 0. : centimetres);return text;
}

// ---- The active group
Uuid WorldActions::active_group() const {
    if(offline_)return offline_->group;
    auto* session=online();return session ? session->agent_data().active_group : Uuid{};
}
bool WorldActions::group_known() const {
    if(offline_)return true;
    auto* session=online();return session && session->agent_data().known;
}
std::vector<session::AgentGroup> WorldActions::groups() const {
    if(offline_)return offline_->groups;
    auto* session=online();return session ? session->groups() : std::vector<session::AgentGroup>{};
}
bool WorldActions::activate(const Uuid& group) {
    if(offline_) {offline_->group=group;say("sends group "+session::inventory_uuid(group));return true;}
    auto* session=online();return session && session->activate_group(group);
}
Result WorldActions::force_group(const Call& call) {
    if(engine_.held(B::setgroup))return Result::refused;
    const auto halves=split(call.option,';');
    if(halves.empty() || halves.size()>2)return Result::option;
    const auto wanted=trimmed(halves[0]);const auto role=halves.size()==2 ? trimmed(halves[1]) : std::string{};
    if(wanted.empty())return Result::option;
    Uuid group{};
    if(wanted!="none") {
        const auto id=session::parse_uuid(wanted);const auto all=groups();
        if(id && *id!=Uuid{}) {if(std::none_of(all.begin(),all.end(),[&](const auto& item) {return item.id==*id;}))return Result::option;group=*id;}
        else if(!id) {
            const auto* found=named(all,wanted,[](const auto& item)->const std::string& {return item.name;});
            if(!found)return Result::option;
            group=found->id;
        }
    }
    if(group!=active_group()) {
        // Once a minute, whoever asks: a script must not send the simulator one after another. The object that holds the
        // group may set it once more, having perhaps just taken it over.
        if(group_forced_ && now_-*group_forced_<group_pause) {
            if(group_extra_ || !engine_.held_by(B::setgroup,call.object))return Result::refused;
            group_extra_=true;
        } else {group_forced_=now_;group_extra_=false;}
        if(!activate(group))return Result::failed;
        if(kept_group_)kept_group_=group;
        group_tried_=now_;
    }
    if(!role.empty() && group!=Uuid{}) {
        // The titles have to be asked for; group_reply() goes on from there.
        Title title{group,{},role,now_+title_patience};
        const auto stamp=std::uint64_t(Clock::now().time_since_epoch().count());
        for(unsigned i=0;i<8;++i)title.request[i]=std::uint8_t(stamp>>(i*8));
        title.request[8]=0x80;title.request[15]=1;
        session::GroupRequest request;request.kind=session::GroupRequest::Kind::titles;request.group=group;request.request=title.request;
        if(offline_)say("asks for the group's titles");
        else if(auto* session=online();!session || !session->group_request(request))return Result::ok; // the group itself was set
        title_=title;
    }
    return Result::ok;
}
bool WorldActions::group_reply(const session::GroupReply& reply) {
    if(!title_ || reply.kind!=session::GroupReply::Kind::titles || reply.request!=title_->request)return false;
    const auto wanted=*std::exchange(title_,std::nullopt);
    const auto* found=reply.group==wanted.group ? named(reply.titles,wanted.role,[](const auto& item)->const std::string& {return item.title;}) : nullptr;
    if(found)if(auto* session=online()) {
        session::GroupRequest request;request.kind=session::GroupRequest::Kind::set_title;request.group=wanted.group;request.id=found->role;
        session->group_request(request);
    }
    return true;
}
void WorldActions::keep_group(Clock::time_point now) {
    if(!engine_.present(B::setgroup)) {kept_group_.reset();return;}
    if(!group_known())return;
    const auto active=active_group();
    if(!kept_group_)kept_group_=active;
    // Joining a group makes it the active one: the held one comes back.
    if(active==*kept_group_ || now-group_tried_<group_patience)return;
    const auto all=groups();
    if(*kept_group_!=Uuid{} && std::none_of(all.begin(),all.end(),[&](const auto& item) {return item.id==*kept_group_;})) {kept_group_=active;return;} // left it
    group_tried_=now;
    // Past its own gate: this puts back what the restriction holds.
    if(offline_)activate(*kept_group_);
    else if(auto* session=online())session->activate_group(*kept_group_,true);
}

// ---- Each frame
void WorldActions::apply() {
    changed_=false;
    auto* session=online();
    if(session) {
        session->set_keep_seat(engine_.held(B::unsit));
        session->recheck_actions();
        // A teleport waiting for its region goes by what holds now; a script's without what that script holds itself.
        if(trip_ && !trip_->free) {
            const auto me=place();session::TeleportLimits out;
            const auto work=[&] {
                limits(out,me ? &*me : nullptr);
                if(trip_->home ? engine_.held(B::tplm) && engine_.held(B::tploc) : trip_->landmark && engine_.held(B::tplm))out.none=true;
                if(trip_->home || trip_->landmark || trip_->lure) {out.remote=true;out.local.reset();}
            };
            if(trip_->actor) {Engine::Acting acting(engine_,*trip_->actor);work();}
            else work();
            out.quiet=trip_->actor.has_value();
            session->set_teleport_limits(out);
        }
    }
    if(std::exchange(land_,false) && engine_.held(B::fly)) {
        if(offline_) {if(std::exchange(offline_->flying,false))say("lands");}
        else if(access_.fly)access_.fly(false);
    }
    if(std::exchange(leave_build_,false)) {
        if(offline_)say("leaves build mode");
        else if(access_.stop_building)access_.stop_building();
    }
}
void WorldActions::sit_on_ground() {
    session::SeatCommand command;command.ground=command.forced=true;send(command);
}
std::uint64_t WorldActions::arrivals() const {
    if(offline_)return offline_->arrivals;
    auto* session=online();return session ? session->teleport_arrivals() : 0;
}
void WorldActions::watch_seat(Clock::time_point now) {
    const bool back=engine_.held(B::standtp),told=engine_.present(B::notify);
    if(!back) {stood_.reset();return_to_.reset();going_back_=false;}
    if(!back && !told && !ground_ && !stand_) {was_seated_.reset();unseated_.reset();return;}
    // A teleport under way: whether it arrives decides what a lost seat was.
    if(auto* session=online();session && session->teleporting()) {unseated_.reset();return;}
    if(return_to_ && arrivals()!=return_arrivals_) {return_to_.reset();going_back_=false;} // it is elsewhere now
    const auto me=place();if(!me || me->unknown_seat) {unseated_.reset();return;} // between regions, or not in the scene yet
    const bool sat=was_seated_.value_or(me->seated);
    if(sat && !me->seated && was_on_!=Uuid{} && !(stand_asked_ && now-*stand_asked_<stand_patience)) {
        if(!unseated_)unseated_=now;
        if(now-*unseated_<seat_gap)return;
    }
    unseated_.reset();
    if(stand_) {
        if(now>=stand_->until)stand_.reset();
        else if(me->seated) {
            const auto actor=std::exchange(stand_,std::nullopt)->actor;
            Engine::Acting acting(engine_,actor);
            if(!engine_.held(B::unsit)) {
                session::SeatCommand command;command.stand=command.forced=true;command.ground=me->seat==Uuid{};command.target=me->self;send(command);
            }
        }
    }
    if(ground_) {
        if(now>=ground_->until)ground_.reset();
        else if(!me->seated) {
            const auto actor=std::exchange(ground_,std::nullopt)->actor;
            Engine::Acting acting(engine_,actor);
            if(!engine_.held(B::sit))sit_on_ground();
        }
    }
    if(told && (sat!=me->seated || (sat && was_seated_ && was_on_!=me->seat))) {
        const auto line=[&](bool on,const Uuid& seat,bool legal) {
            engine_.announce(std::string(on ? "/sat " : "/unsat ")+(seat==Uuid{} ? "ground" : "object")+(legal ? " legally" : " illegally")+(seat==Uuid{} ? "" : " "+session::inventory_uuid(seat)));
        };
        if(sat)line(false,was_on_,!engine_.held(B::unsit));
        if(me->seated)line(true,me->seat,!engine_.held(B::sit));
    }
    if(back) {
        if(!me->seated && !sat)stood_=me;
        else if(me->seated && !sat) {if(stood_ && !return_to_) {return_to_=stood_;return_arrivals_=arrivals();}}
        else if(!me->seated && sat) {stood_=me;going_back_=return_to_.has_value();}
        if(going_back_ && me->seated)going_back_=false;
        if(going_back_) {
            // Back to where it sat down, whatever else is held. Asked again while the session can't: a landmark is being saved.
            session::TeleportDestination there;there.handle=return_to_->region;there.position=return_to_->local;
            returning_=true;bool refused=false;const bool sent=send(std::move(there),refused);returning_=false;
            if(sent) {return_to_.reset();going_back_=false;}
        }
    }
    was_seated_=me->seated;was_on_=me->seat;
}
void WorldActions::update(Clock::time_point now) {
    now_=now;
    if(changed_)apply();
    if(trip_)if(auto* session=online();!session || !session->teleport_status())trip_.reset();
    if(title_ && now>=title_->until)title_.reset();
    if(!engine_.any()) {
        // Nothing held: a script's sit on the ground may still be waiting for it to stand up, or its standing up for the sit.
        if(ground_ || stand_)watch_seat(now);
        if(was_seated_ || return_to_ || kept_group_) {was_seated_.reset();unseated_.reset();stood_.reset();return_to_.reset();going_back_=false;kept_group_.reset();}
    } else {watch_seat(now);keep_group(now);}
    // @allowidle: away after half an hour, whatever else is set. Until the person does something, not until it is lifted.
    // What was done before it was held is not known (main.cpp): the half hour begins with it at the earliest.
    const bool idle=engine_.held(B::allowidle);
    if(!idle)idle_since_.reset();
    else if(!idle_since_)idle_since_=now;
    if(idle || away_) {
        const double quiet=offline_ ? offline_->idle : access_.idle ? access_.idle() : 0;
        const bool away=away_ ? quiet>=1 : idle && std::min(quiet,std::chrono::duration<double>(now-*idle_since_).count())>=away_after;
        if(away!=away_) {
            away_=away;
            if(offline_)say(away ? "is away" : "is back");
            else if(access_.away)access_.away(away);
        }
    }
}
void WorldActions::reset() {
    changed_=land_=leave_build_=false;
    if(auto* session=online()) {session->set_keep_seat(false);session->set_teleport_limits({});} // one waiting for its region goes on
    if(std::exchange(away_,false) && access_.away && !offline_)access_.away(false);
    trip_.reset();was_seated_.reset();unseated_.reset();stood_.reset();return_to_.reset();going_back_=false;ground_.reset();stand_.reset();stand_asked_.reset();sit_asked_.reset();idle_since_.reset();kept_group_.reset();group_forced_.reset();group_extra_=false;title_.reset();click_.reset();
}

// ---- Without a login
std::optional<std::string> WorldActions::offline(std::string_view first,std::string_view rest,const std::function<Uuid(std::string_view)>& object) {
    if(first!="me" && first!="arrived" && first!="thing" && first!="groups" && first!="idle" && first!="try")return {};
    if(!offline_) {offline_.emplace();offline_->self=object("me");}
    const auto self=offline_->self;std::string out;
    const auto say=[&](std::string text) {out+=text+"\n";};
    std::vector<std::string_view> words;
    for(const auto word:split(rest,' '))if(!word.empty())words.push_back(word);
    // Three numbers from `at` on: global metres. The scene's coordinates are the same here.
    const auto point=[&](std::size_t at) -> std::optional<Vec3> {
        if(words.size()<at+3)return {};
        Vec3 read{};
        for(unsigned i=0;i<3;++i) {const auto value=whole_number(words[at+i]);if(!value)return {};read[i]=float(*value);}
        return read;
    };
    const auto handle=[](const Vec3& at) {return std::uint64_t(at[0]/256)*256<<32|std::uint64_t(at[1]/256)*256;};
    const auto local=[](const Vec3& at) {return Vec3{std::fmod(at[0],256.f),std::fmod(at[1],256.f),at[2]};};
    if(first=="me") {
        const auto at=point(0);if(!at) {say("me <x> <y> <z> [on <object>|ground|unknown]");return out;}
        Place me;me.region=handle(*at);me.local=local(*at);me.at=*at;me.self={me.region,1,self};
        if(words.size()>=5 && words[3]=="on") {me.seated=true;me.unknown_seat=words[4]=="unknown";if(words[4]!="ground" && !me.unknown_seat)me.seat=object(words[4]);}
        offline_->place=me;
    } else if(first=="arrived")++offline_->arrivals;
    else if(first=="thing") {
        const auto at=point(1);if(!at) {say("thing <object> <x> <y> <z> [on <avatar>|mine|hud]");return out;}
        Thing it;const auto id=object(words[0]);it.root=engine_.host().root ? engine_.host().root(id) : id;it.position=*at;it.part={handle(*at),2,id};
        if(words.size()>=6 && words[4]=="on") {it.hud=words[5]=="hud";it.wearer=it.hud || words[5]=="mine" ? self : object(words[5]);}
        offline_->things[id]=it;
    } else if(first=="groups") {
        offline_->groups.clear();offline_->group={};bool active=true;
        for(const auto name:split(rest,';')) {
            const auto text=trimmed(name);
            if(text!="none") {session::AgentGroup group;group.name=text;group.id=object(text);offline_->groups.push_back(group);if(active)offline_->group=group.id;}
            active=false;
        }
    } else if(first=="idle")offline_->idle=words.empty() ? 0 : number(words[0]).value_or(0);
    else {
        if(words.empty()) {say("try <action> [<object>] [<x> <y> <z>]");return out;}
        const auto action=words[0];const auto id=words.size()>1 ? object(words[1]) : Uuid{};
        const auto answer=[&](bool may) {say(may ? "allowed" : "refused");};
        const auto edit=[&](session::ObjectEdit::Kind kind,std::uint8_t destination=session::derez_trash) {
            session::ObjectEdit change;change.kind=kind;change.object.id=id;change.destination=destination;answer(this->edit(change));
        };
        using Kind=session::ObjectEdit::Kind;
        click_.reset();
        if(action=="touch") {
            session::Touch touch;touch.object=id;const auto it=thing(id);
            touch.surface.position=point(2).value_or(it && it->position ? *it->position : Vec3{});answer(this->touch(touch));
        } else if(action=="sit" || action=="sitground" || action=="stand") {
            if(const auto at=point(2))clicked(id,*at);
            session::SeatCommand command;command.target.id=id;command.ground=action=="sitground";command.stand=action=="stand";
            if(!seat(command))say("refused");
            else say(command.stand && action!="stand" ? "allowed, standing up instead" : "allowed");
        } else if(action=="edit") {if(const auto at=point(2))clicked(id,*at);edit(Kind::transform);}
        else if(action=="delete")edit(Kind::remove);
        else if(action=="take")edit(Kind::remove,session::derez_take);
        else if(action=="copy")edit(Kind::duplicate);
        else if(action=="create")edit(Kind::create);
        else if(action=="build")answer(may_build());
        else if(action=="contents") {session::TaskRequest request;request.object.id=id;answer(task(request));}
        else if(action=="rez") {session::TaskRequest request;request.kind=session::TaskRequest::Kind::rez_object;answer(task(request));}
        else if(action=="return") {session::ParcelAction request;request.kind=session::ParcelAction::Kind::return_objects;answer(parcel(request));}
        else if(action=="menu")answer(may_reach(id,point(2)));
        else if(action=="group")answer(group());
        else if(action=="buy" || action=="payobject" || action=="pay") {
            session::CommerceCommand command;command.object.id=id;
            command.kind=action=="buy" ? session::CommerceKind::buy : action=="pay" ? session::CommerceKind::pay_avatar : session::CommerceKind::pay;answer(commerce(command));
        } else if(action=="teleport" || action=="landmark" || action=="home" || action=="offer") {
            session::TeleportDestination to;
            if(action=="teleport") {const auto at=point(1);if(!at) {say("try teleport <x> <y> <z>");return out;}to.handle=handle(*at);to.position=local(*at);}
            else if(action=="offer")to.lure=object("offer");
            else to.landmark=action=="home" ? Uuid{} : object("landmark");
            session::TeleportLimits held;const bool may=teleport(to,held);trip_.reset();answer(may);
        } else if(action=="move") {
            const auto held=moves();
            say(std::string(held.no_fly ? "no flying" : "flying")+", "+(held.no_jump ? "no jumping" : "jumping")+", "+(held.no_temporary_run ? "no running by tapping" : "running by tapping")+", "+
                (held.no_always_run ? "no always running" : "always running"));
        } else say("no such action");
    }
    return out;
}
}
