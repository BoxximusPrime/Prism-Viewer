// Group chats (session side: group_chat.h, doc/group-chat.md): a group's own chat and conferences between a few people.
// One window each, a direct message's with a list of who is in it (ui_people_list.cpp), and a chiclet in the dock with
// the pictures of up to three of them. Its scrolling, folding and text selection are the direct messages' (ChatView).
// The window's id is "dm-room-<id>", as long as "dm-live-<id>", so that code finds the controls the same way.
#include "ui.h"
#include "ui_elements.h"
#include "rlv_chat.h"
#include "session_gate.h"
#include "spell_check.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <ctime>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
using Kind=session::GroupChatEvent::Kind;
constexpr std::uint64_t power_moderate=1ull<<37; // the group ability "Moderate group chat"
constexpr std::size_t most_listed=500;           // members taken from the group's own list
constexpr std::size_t most_cards=3;
constexpr const char* muted_groups_key="groups.muted_chats";
std::string fold(std::string text) {
    std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return c<128 ? char(std::tolower(c)) : char(c);});
    return text;
}
std::int64_t wall_clock() {return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
std::string stamp_of(std::int64_t when) {
    if(when<1000000000)return {};
    const std::time_t seconds=std::time_t(when),today=std::time(nullptr);std::tm at{},now{};
    if(localtime_s(&at,&seconds) || localtime_s(&now,&today))return {};
    char buffer[32];std::strftime(buffer,sizeof(buffer),at.tm_year==now.tm_year && at.tm_yday==now.tm_yday ? "%H:%M" : "%b %d, %H:%M",&at);
    return buffer;
}
void enable(Rml::Element* control,bool on) {
    if(!control || control->HasAttribute("disabled")!=on)return;
    if(on)control->RemoveAttribute("disabled");else control->SetAttribute("disabled","");
}
}

Ui::GroupConversation* Ui::room_of(const Rml::Element* element) {
    for(;element;element=element->GetParentNode())if(element->HasAttribute("data-room")) {
        const auto id=session::parse_uuid(element->GetAttribute<Rml::String>("data-room",""));
        const auto found=id ? group_chats_.find(*id) : group_chats_.end();
        return found==group_chats_.end() ? nullptr : &found->second;
    }
    return nullptr;
}
// Whom what is said is addressed to: the group, or for a conference one of the others in it.
session::Uuid Ui::room_target(const GroupConversation& room) const {
    if(room.group)return room.id;
    if(room.other!=session::Uuid{})return room.other;
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    for(const auto& [id,member]:room.members)if(id!=self)return id;
    return {};
}
std::string Ui::room_title(const GroupConversation& room) const {
    if(room.group || !room.name.empty())return room.name.empty() ? std::string("Group chat") : room.name;
    // A conference has no name of its own: who is in it, as many as fit.
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    std::vector<std::string> names;
    for(const auto& [id,member]:room.members)if(id!=self)names.push_back(room_person(room,id));
    std::ranges::sort(names,{},fold);
    std::string title;
    for(std::size_t i=0;i<names.size() && i<3;++i)title+=(i ? ", " : "")+names[i];
    if(names.size()>3)title+=" +"+std::to_string(names.size()-3);
    return title.empty() ? std::string("Group chat") : title;
}
std::string Ui::room_person(const GroupConversation& room,const session::Uuid& id) const {
    std::string name;
    if(session_)if(auto names=session_->avatar_names())if(const auto known=names->get(id))name=known->display.empty() ? known->username : known->display;
    if(name.empty())if(const auto told=room.names.find(id);told!=room.names.end())name=told->second;
    name=listed_name(id,name);
    return name.empty() ? std::string("(loading...)") : name;
}
bool Ui::room_may_talk(const GroupConversation& room) const {
    if(!rlv_ || !rlv_->any())return true;
    if(room.group)return rlv::may_send_group(*rlv_,room.id,room.name);
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    return std::ranges::all_of(room.members,[&](const auto& member){return member.first==self || rlv::may_send_im(*rlv_,member.first);});
}

void Ui::create_room_window(GroupConversation& room) {
    const auto id=session::inventory_uuid(room.id),suffix="-"+id;
    auto* host=kept_element("dm-live-windows");
    if(auto* closed=host->GetElementById("dm-room"+suffix))host->RemoveChild(closed);
    auto clone=kept_element("dm-room")->Clone();
    auto* window=static_cast<UiWindow*>(clone.get());
    window->SetId("dm-room"+suffix);window->SetAttribute("data-room",id);
    // The controls shared with direct messages take their names.
    const auto take=[&](const char* control,const char* name){auto* found=window->GetElementById(control);found->SetId(name+suffix);return found;};
    room.history_element=take("dm-room-history","dm-live-history");room.status_element=take("dm-room-status","dm-live-status");
    room.draft_element=take("dm-room-draft","dm-live-draft");room.emoji_element=take("dm-room-emoji","dm-emoji");room.send_element=take("dm-room-send","dm-live-send");
    room.people_element=take("dm-room-people","dm-room-people");room.count_element=take("dm-room-count","dm-room-count");
    room.add_element=take("dm-room-add","dm-room-add");auto* info=take("dm-room-info","dm-room-info");auto* toggle=take("dm-room-toggle","dm-room-toggle");
    host->AppendChild(std::move(clone));
    room.window=window;room.people={};
    room.add_element->SetClass("gone",room.group);info->SetClass("gone",!room.group);
    window->SetClass("people-hidden",!room.people_shown);toggle->SetClass("selected",room.people_shown);
    auto* draft=text_field(room.draft_element);draft->SetValue(room.draft);fit_direct_draft(draft);
    draft->SetAttribute("data-placeholder",draft->GetAttribute<Rml::String>("placeholder",""));
    for(const char* event:{"change","focus","blur"})draft->AddEventListener(event,this);
    room.emoji_element->SetAttribute("data-input",draft->GetId());bind_emoji(room.emoji_element);
    for(auto* control:{room.send_element,room.add_element,info,toggle})control->AddEventListener("click",this);
    for(const char* event:{"windowclose","windowaction","mousedown"})window->AddEventListener(event,this);
    for(const char* event:{"mousedown","dragstart","drag","dragend","mouseup"})room.history_element->AddEventListener(event,this);
    room.history_element->AddEventListener("click",this,true);
    window->SetSoundCallback([this](bool open){if(ui_sound_)ui_sound_(open ? UiSound::window_open : UiSound::window_close);});
    if(!room.opened)room.cascade_offset=24*unsigned(std::ranges::count_if(group_chats_,[](const auto& item){return item.second.opened;})%5);
    const float dp=context_->GetDensityIndependentPixelRatio();const auto offset=float(48+room.cascade_offset);
    window->SetProperty("top",std::to_string(std::clamp(float(height_)/dp-550.f,100.f,100.f+offset))+"dp");
    if(width_/dp>760.f)window->SetProperty("left",std::to_string(24.f+offset)+"dp");
}

// After the interface is loaded again: the windows are new, and get everything again.
void Ui::rebind_group_chats() {
    for(auto& [id,room]:group_chats_) {
        room.window=nullptr;room.rendered=0;room.folded=0;room.reveal_height=-1.f;
        room.history_element=room.status_element=room.draft_element=room.emoji_element=room.send_element=room.people_element=room.count_element=room.add_element=nullptr;
        if(room.opened)create_room_window(room);
    }
}
void Ui::keep_group_drafts() {
    for(auto& [id,room]:group_chats_)if(room.window){room.draft=text_field(room.draft_element)->GetValue();remember_direct_scroll(room);}
}
// The names or the words shown have changed (RLV): every line is made again.
void Ui::redraw_group_chats() {
    for(auto& [id,room]:group_chats_)if(room.window) {
        remember_direct_scroll(room);room.sel_anchor=room.sel_caret=std::nullopt;
        while(auto* child=room.history_element->GetFirstChild())room.history_element->RemoveChild(child);
        room.rendered=0;room.folded=0;room.reveal_height=-1.f;room.people_refresh={};
    }
    direct_dirty_=true;
}

void Ui::open_room(GroupConversation& room,bool focus_input) {
    if(!room.window)create_room_window(room);
    auto* window=room.window;const bool animate=!room.opened;
    if(!window->IsOpen() && !animate && ui_sound_)ui_sound_(UiSound::window_open);
    if(window->IsOpen())window->Focus();
    else {window->SetOpen(true,animate);room.scroll_pending=true;}
    room.opened=true;room.unread=0;room.people_refresh={};
    if(focus_input) {
        for(auto& [id,other]:direct_messages_)other.focus_pending=false;
        for(auto& [id,other]:group_chats_)other.focus_pending=false;
    }
    room.focus_pending=focus_input;direct_dirty_=true;
}
void Ui::open_group_chat(const session::Uuid& group,const std::string& name) {
    if(group==session::Uuid{} || !session_ || muted_groups_.contains(group))return;
    auto found=group_chats_.find(group);
    if(found==group_chats_.end() || found->second.ended) {
        if(rlv_ && !rlv::may_start_group(*rlv_,group,name)){refuse_rlv("Group chat");return;}
        if(!session_->start_group_chat(group))return;
        if(found==group_chats_.end())found=group_chats_.try_emplace(group).first;
        auto& room=found->second;
        room.id=group;room.group=true;room.name=name;room.ended=room.started=false;room.asked=Clock::now();room.status.clear();
    }
    open_room(found->second,true);
}
void Ui::start_conference(std::vector<session::Uuid> people) {
    if(!session_ || people.empty())return;
    if(rlv_ && !std::ranges::all_of(people,[&](const auto& person){return rlv::may_start_im(*rlv_,person);})){refuse_rlv("Group chat");return;}
    const auto id=session_->start_conference(people);if(!id)return;
    auto& room=group_chats_[*id];room.id=*id;room.asked=Clock::now();room.other=people.front();
    for(const auto& person:people)room.members.try_emplace(person,session::GroupChatMember{person});
    open_room(room,true);
}

void Ui::receive_group_chat(session::GroupChatEvent event) {
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    auto found=group_chats_.find(event.session);
    if(event.kind==Kind::started && event.previous!=session::Uuid{} && event.previous!=event.session) {
        // A conference under way has its real id now.
        if(auto node=group_chats_.extract(event.previous);!node.empty()) {
            node.key()=event.session;node.mapped().id=event.session;
            if(auto* window=node.mapped().window)window->SetAttribute("data-room",session::inventory_uuid(event.session));
            found=group_chats_.insert(std::move(node)).position;
        } else if(found==group_chats_.end()) { // closed before it had started
            if(session_)session_->leave_group_chat(event.session,event.session);
            return;
        }
    }
    if(event.kind==Kind::failed && found==group_chats_.end())return;
    if(found==group_chats_.end()) {
        if(!event.invited || event.kind!=Kind::message)return;
        found=group_chats_.try_emplace(event.session).first;
        auto& room=found->second;room.id=event.session;
        const auto name=session_ ? session_->groups() : std::vector<session::AgentGroup>{};
        const auto mine=std::ranges::find(name,event.session,&session::AgentGroup::id);
        room.group=mine!=name.end();room.name=room.group ? mine->name : std::string{};
        room.started=true;room.fresh=true;
    }
    auto& room=found->second;
    const auto merge=[&] {
        if(event.whole)room.members.clear();
        for(const auto& member:event.members) {
            if(member.left){room.members.erase(member.id);continue;}
            auto& entry=room.members[member.id];entry.id=member.id;
            if(member.moderator)entry.moderator=member.moderator;
            if(member.muted)entry.muted=member.muted;
        }
        room.people_refresh={};
    };
    const auto begin=[&] {
        room.started=true;room.ended=false;room.status.clear();
        if(!room.history_asked && session_)room.history_asked=session_->request_group_chat({session::GroupChatRequest::Kind::history,room.id});
        for(auto& waiting:std::exchange(room.waiting,{}))if(session_)session_->say_group_chat(room.id,room_target(room),std::move(waiting));
    };
    switch(event.kind) {
        case Kind::message: {
            const bool own=event.from==self;
            // What an object forbids to be read is seen by nothing, as with direct messages.
            if(!own && rlv_ && rlv_->any() && !(room.group ? rlv::may_receive_group(*rlv_,room.id,room.name) && !rlv_->targeted(rlv::Behaviour::recvimfrom,event.from) : rlv::may_receive_im(*rlv_,event.from))) {
                if(std::exchange(room.fresh,false) && room.lines.empty()){if(session_)session_->leave_group_chat(room.id,room.group ? room.id : event.from);group_chats_.erase(found);}
                return;
            }
            const bool first=std::exchange(room.fresh,false);
            if(!event.name.empty())room.names[event.from]=event.name;
            if(!own && !room.group && room.other==session::Uuid{})room.other=event.from;
            if(!own)room.members.try_emplace(event.from,session::GroupChatMember{event.from});
            if(!own && (room.spoke.empty() || room.spoke.front()!=event.from)) {
                std::erase(room.spoke,event.from);room.spoke.insert(room.spoke.begin(),event.from);if(room.spoke.size()>most_cards)room.spoke.pop_back();
            }
            room.lines.push_back({event.from,std::move(event.text),wall_clock(),own});
            if(!own) {
                const bool away=!room.window || !room.window->IsOpen() || !room.window->IsClassSet("window-focused");
                // A busy group sounds once until it is looked at; a few people talking sound as direct messages do.
                if(ui_sound_ && kept_element("message-sounds")->HasAttribute("checked") && (!room.group || (away && !room.unread)))ui_sound_(first ? UiSound::dm_new : UiSound::dm_reply);
                if(away)++room.unread;
                if(!room.group && window_ && GetForegroundWindow()!=window_){FLASHWINFO flash{sizeof(FLASHWINFO),window_,FLASHW_TRAY | FLASHW_TIMERNOFG,0,0};FlashWindowEx(&flash);}
            }
            break;
        }
        case Kind::started: if(event.whole)merge();if(room.group && !event.title.empty() && room.name.empty())room.name=event.title;begin();break;
        case Kind::members: merge();if(event.whole && !room.ended)begin();break;
        case Kind::history: {
            // The server keeps what was just said too: the end of it that is here already is left out.
            std::vector<GroupConversation::Line> before;
            for(auto& line:event.lines) {
                if(!line.name.empty())room.names.try_emplace(line.from,line.name);
                before.push_back({line.from,std::move(line.text),line.time,line.from==self,true});
            }
            while(!before.empty() && std::ranges::any_of(room.lines,[&](const auto& line){return !line.past && line.from==before.back().from && line.text==before.back().text;}))before.pop_back();
            if(before.empty() || (rlv_ && rlv_->any()))break;
            std::erase_if(room.lines,[](const auto& line){return line.past;});
            room.lines.insert(room.lines.begin(),std::make_move_iterator(before.begin()),std::make_move_iterator(before.end()));
            if(room.window) {
                remember_direct_scroll(room);room.sel_anchor=room.sel_caret=std::nullopt;
                while(auto* child=room.history_element->GetFirstChild())room.history_element->RemoveChild(child);
                room.rendered=0;room.folded=0;room.reveal_height=-1.f;
            }
            break;
        }
        case Kind::failed: room.status=event.text;if(event.closed)room.ended=true;break;
        case Kind::closed: room.status=event.text;room.ended=true;break;
    }
    direct_dirty_=true;
}

void Ui::send_room_message(GroupConversation& room) {
    if(!room.window || room.draft_element->HasAttribute("disabled"))return;
    auto* input=text_field(room.draft_element);auto value=input->GetValue();
    while(!value.empty() && (value.back()=='\n' || value.back()==' '))value.pop_back();
    while(!value.empty() && value.front()=='\n')value.erase(value.begin());
    if(value.empty())return;
    if(!room_may_talk(room)){room.status=std::string(session::gate_refusal);return;}
    // It shows once the server sends it back, which is also when the others see it. Before the chat has started it waits.
    if(!room.started) {if(room.waiting.size()>=8)return;room.waiting.push_back(value);}
    else if(!session_ || !session_->say_group_chat(room.id,room_target(room),value)){room.status="Message not sent.";return;}
    room.status.clear();
    if(ui_sound_)ui_sound_(UiSound::dm_send);
    room.scroll_at_bottom=true;room.stick_until=Clock::now()+std::chrono::milliseconds(700);
    input->SetValue("");fit_direct_draft(input);
}

bool Ui::group_chat_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();
    auto* room=room_of(current);
    if(!room || !room->window || current->GetOwnerDocument()!=document_)return false;
    if(current==room->history_element)return direct_selection_event(event,*room,room->history_element);
    const auto type=event.GetType();auto* window=room->window;
    if(current==window) {
        if(type=="mousedown") {
            for(auto& [id,other]:direct_messages_)other.focus_pending=false;
            for(auto& [id,other]:group_chats_)if(&other!=room)other.focus_pending=false;
            if(room->unread){room->unread=0;direct_dirty_=true;}
        } else if(type=="windowaction") {
            remember_direct_scroll(*room);window->SetOpen(false);room->focus_pending=false;direct_dirty_=true;
        } else if(type=="windowclose") {
            // Closing ends it: nothing more of it comes until it is opened again.
            if(session_)session_->leave_group_chat(room->id,room_target(*room));
            window->SetClass("dm-closed",true); // removed after dispatch (finish_direct_layout)
            group_chats_.erase(room->id);direct_dirty_=true;
        }
        return true;
    }
    const auto& id=current->GetId();
    if(current==room->draft_element) {
        if(type=="focus")current->RemoveAttribute("placeholder");
        if(type=="blur")current->SetAttribute("placeholder",current->GetAttribute<Rml::String>("data-placeholder",""));
        if(type=="change")fit_direct_draft(current);
        return true;
    }
    if(type!="click" || current->HasAttribute("disabled"))return true;
    if(current==room->send_element)send_room_message(*room);
    else if(id.starts_with("dm-room-info-"))open_group_profile(room->id,room->name);
    else if(id.starts_with("dm-room-toggle-")) {
        room->people_shown=!room->people_shown;current->SetClass("selected",room->people_shown);window->SetClass("people-hidden",!room->people_shown);
        remember_direct_scroll(*room);room->scroll_pending=true;
    } else if(current==room->add_element)open_person_picker("Add person",[this,session=room->id](const session::Uuid& person,const std::string&) {
        const auto found=group_chats_.find(session);if(found==group_chats_.end() || !session_)return;
        if(rlv_ && !rlv::may_start_im(*rlv_,person)){refuse_rlv("Group chat");return;}
        found->second.status=session_->request_group_chat({session::GroupChatRequest::Kind::invite,session,{person}}) ? std::string{} : "They could not be added.";
    });
    return true;
}

// The dock's pictures: who spoke last, then others who are in it.
std::vector<session::Uuid> Ui::room_faces(const GroupConversation& room) const {
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    auto faces=room.spoke;
    for(const auto& [id,member]:room.members) {
        if(faces.size()>=most_cards)break;
        if(id!=self && std::ranges::find(faces,id)==faces.end())faces.push_back(id);
    }
    return faces;
}
void Ui::group_chat_profile(const session::AvatarProfileImage& profile) {
    if(const auto found=room_faces_.find(profile.avatar);found!=room_faces_.end()){found->second.received=true;found->second.image=profile.image;}
}
bool Ui::update_room_faces() {
    bool changed=false;const auto now=Clock::now();
    if(!session_)return false;
    for(const auto& [session,room]:group_chats_)for(const auto& id:room_faces(room)) {
        auto& face=room_faces_[id];
        if(face.set)continue;
        if(!face.received && now>=face.retry){session_->request_avatar_profile(id);face.retry=now+std::chrono::seconds(30);}
        if(face.image!=session::Uuid{} && !face.portrait && assets_)face.portrait=assets_.request_texture(face.image,{30,128,texture::Sampling::srgb_mips});
        if(!face.portrait)continue;
        if(auto image=face.portrait.snapshot();image.state==texture::State::ready && image.image) {
            renderer_.set_avatar_image("room-face-"+session::inventory_uuid(id)+".png",image.image);face.portrait={};face.set=changed=true;
        }
    }
    return changed;
}

void Ui::update_room_people(GroupConversation& room) {
    const auto now=Clock::now();
    if(now<room.people_refresh)return;
    room.people_refresh=now+std::chrono::seconds(1);
    std::vector<PeopleList::Person> entries;entries.reserve(room.members.size());
    for(const auto& [id,member]:room.members)entries.push_back({id,room_person(room,id),member.moderator.value_or(false)});
    std::vector<std::pair<std::string,std::size_t>> order;order.reserve(entries.size());
    for(std::size_t i=0;i<entries.size();++i)order.emplace_back((entries[i].moderator ? "0" : "1")+fold(entries[i].name),i);
    std::ranges::sort(order);
    std::vector<PeopleList::Person> sorted;sorted.reserve(entries.size());
    for(const auto& [key,i]:order)sorted.push_back(std::move(entries[i]));
    if(room.people_shown)fill_people(room.people_element,room.people,sorted);
    if(const auto count=std::to_string(sorted.size());room.count_shown!=count || room.count_element->GetNumChildren()==0){room.count_shown=count;text(room.count_element,count);}
}
// The group's own member list, for when the chat does not say who is in it (as the reference viewer does): who is online.
void Ui::ask_room_members(GroupConversation& room) {
    if(!room.group || room.members_asked || !room.started || room.members.size()>1 || room_members_busy_ || !session_)return;
    if(room.began==Clock::time_point{}){room.began=Clock::now();return;}
    if(Clock::now()-room.began<std::chrono::seconds(5))return;
    room.members_asked=room_members_busy_=true;
    room_members_thread_=std::jthread([this,session=session_,group=room.id](std::stop_token stop) {
        auto result=session->group_members(group,stop);
        std::lock_guard lock(room_members_mutex_);room_members_result_.emplace(group,std::move(result));
    });
}

void Ui::load_muted_groups() {
    if(!session_ || notifications_account_.empty() || muted_groups_account_==notifications_account_)return;
    muted_groups_account_=notifications_account_;muted_groups_.clear();
    for(const auto& text:UserPrefs::GetForAccount(muted_groups_account_,muted_groups_key,std::vector<std::string>{}))if(const auto id=session::parse_uuid(text))muted_groups_.insert(*id);
    session_->set_muted_groups(muted_groups_);groups_page_key_.clear();
}
void Ui::mute_group(const session::Uuid& group,bool on) {
    if(!session_ || muted_groups_account_.empty() || muted_groups_.contains(group)==on)return;
    if(on)muted_groups_.insert(group);else muted_groups_.erase(group);
    std::vector<std::string> saved;for(const auto& id:muted_groups_)saved.push_back(session::inventory_uuid(id));
    UserPrefs::SaveForAccount(muted_groups_account_,muted_groups_key,saved);
    // A chat of it that is open ends as if it had been closed.
    if(const auto found=group_chats_.find(group);on && found!=group_chats_.end()) {
        if(auto* window=found->second.window){window->SetOpen(false);window->DispatchEvent("windowclose",{});}
        else {session_->leave_group_chat(group,group);group_chats_.erase(found);direct_dirty_=true;}
    }
    session_->set_muted_groups(muted_groups_);
}

void Ui::update_group_chats() {
    load_muted_groups();
    if(session_)for(auto& event:session_->poll_group_chat())receive_group_chat(std::move(event));
    if(room_members_busy_) {
        std::optional<std::pair<session::Uuid,session::Session::GroupMembers>> result;
        {std::lock_guard lock(room_members_mutex_);result=std::move(room_members_result_);room_members_result_.reset();}
        if(result) {
            room_members_busy_=false;
            if(const auto found=group_chats_.find(result->first);found!=group_chats_.end() && found->second.members.size()<=1) {
                for(const auto& member:result->second.members) {
                    if(!member.online || found->second.members.size()>=most_listed)continue;
                    auto& entry=found->second.members[member.id];entry.id=member.id;entry.moderator=member.owner || (member.powers&power_moderate);
                }
                found->second.people_refresh={};direct_dirty_=true;
            }
        }
    }
    if(group_chats_.empty())return;
    if(!direct_dirty_ && Clock::now()<room_look_)return;
    room_look_=Clock::now()+std::chrono::milliseconds(200);
    if(update_room_faces())direct_dirty_=true;
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    const auto groups=session_ ? session_->groups() : std::vector<session::AgentGroup>{};
    for(auto& [id,room]:group_chats_) {
        if(self!=session::Uuid{})room.members.try_emplace(self,session::GroupChatMember{self});
        if(!room.started && !room.ended && Clock::now()-room.asked>std::chrono::seconds(45)){room.ended=true;room.status="The chat could not be started.";}
        ask_room_members(room);
        if(!room.window)continue;
        // The window's own things change only when what they show does.
        std::string icon="groups/fallback.png";
        if(room.group)if(const auto mine=std::ranges::find(groups,id,&session::AgentGroup::id);mine!=groups.end()) {
            if(!mine->name.empty())room.name=mine->name;
            bool pictures=false;if(group_insignia(id,mine->insignia,pictures))icon="group-"+session::inventory_uuid(id)+".png";
        }
        if(!room.window->IsOpen())continue;
        if(const auto title=room_title(room);room.window->GetAttribute<Rml::String>("title","")!=title)room.window->SetAttribute("title",title);
        if(room.window->GetAttribute<Rml::String>("icon","")!=icon)room.window->SetAttribute("icon",icon);
        update_room_people(room);
        const auto me=room.members.find(self);
        const bool muted=me!=room.members.end() && me->second.muted.value_or(false),forbidden=!room_may_talk(room);
        const bool open=!room.ended && !muted && !forbidden;
        if(!open){room.focus_pending=false;if(context_->GetFocusElement()==room.draft_element)document_->Focus();}
        for(auto* control:{room.draft_element,room.send_element,room.emoji_element->GetChild(0)})enable(control,open);
        enable(room.add_element,room.started && !room.ended);
        const auto status=forbidden ? std::string(session::gate_refusal) : muted ? std::string("A moderator turned off your text chat.") : room.status;
        if(room.status_shown!=status || !room.status_element->HasAttribute("data-set")) {
            room.status_shown=status;room.status_element->SetAttribute("data-set","1");text(room.status_element,status);room.status_element->SetClass("gone",status.empty());
        }
    }
}

// The lines not shown yet, at the end of the history.
void Ui::render_room(GroupConversation& room) {
    if(!room.window || room.rendered==room.lines.size())return;
    remember_direct_scroll(room);
    auto* history=room.history_element;
    for(;room.rendered<room.lines.size();++room.rendered) {
        const auto index=room.rendered;const auto& line=room.lines[index];
        const auto* before=index ? &room.lines[index-1] : nullptr;
        if(before && before->past && !line.past){auto rule=document_->CreateElement("div");rule->SetClass("dm-history-rule",true);history->AppendChild(std::move(rule));}
        const auto who=room_person(room,line.from);
        if(!line.own && (!before || before->from!=line.from || before->past!=line.past)) {
            auto label=document_->CreateElement("div");label->SetClass("room-name",true);label->SetClass("past",line.past);
            auto name=document_->CreateElement("span");name->SetClass("person-link",true);
            name->SetAttribute("data-id",session::inventory_uuid(line.from));name->SetAttribute("data-name",who);
            name->AppendChild(document_->CreateTextNode(who));
            for(const char* type:{"click","mousedown"})name->AddEventListener(type,this);
            label->AppendChild(std::move(name));history->AppendChild(std::move(label));
        }
        auto row=document_->CreateElement("div");row->SetClass("dm-row",true);row->SetClass(line.own ? "outgoing" : "incoming",true);row->SetClass("past",line.past);
        auto bubble=document_->CreateElement("prism-chat-bubble");bubble->SetClass("dm-message",true);bubble->SetClass(line.own ? "outgoing" : "incoming",true);
        bubble->SetAttribute("data-msg",int(index));bubble->SetAttribute("data-name",who);
        const bool emote=line.text.starts_with("/me ") || line.text.starts_with("/me'");
        linked_text(bubble.get(),emote ? who+line.text.substr(3) : line.text);
        auto stamp=document_->CreateElement("span");stamp->SetClass("dm-time",true);stamp->AppendChild(document_->CreateTextNode(stamp_of(line.time)));
        if(line.own)row->AppendChild(std::move(stamp));
        row->AppendChild(std::move(bubble));
        if(!line.own)row->AppendChild(std::move(stamp));
        history->AppendChild(std::move(row));
    }
    if(room.scroll_at_bottom)for(constexpr int kept=60;room.folded<history->GetNumChildren()-kept;++room.folded)history->GetChild(room.folded)->SetClass("dm-folded",true);
    room.scroll_pending=true;
}
void Ui::render_room_chiclets(Rml::Element* chips) {
    for(auto& [id,room]:group_chats_) {
        render_room(room);
        auto button=document_->CreateElement("button");button->SetClassNames("dm-chiclet room");
        button->SetClass("active",room.window && room.window->IsOpen());
        button->SetAttribute("data-id",session::inventory_uuid(id));button->SetAttribute("title",room_title(room));
        const auto faces=room_faces(room);const auto count=std::max<std::size_t>(1,faces.size());
        button->SetClass("cards-"+std::to_string(count),true);
        // The last to have spoken is in front, at the left.
        for(std::size_t i=count;i--;) {
            std::string source=faces.empty() ? "groups/fallback.png" : "dm/avatar-fallback.png";
            if(i<faces.size() && !person_hidden(faces[i]))if(const auto face=room_faces_.find(faces[i]);face!=room_faces_.end() && face->second.set)source="room-face-"+session::inventory_uuid(faces[i])+".png";
            auto card=document_->CreateElement("span");card->SetClass("room-card",true);card->SetClass("at-"+std::to_string(i),true);
            auto image=document_->CreateElement("img");image->SetAttribute("src",source);card->AppendChild(std::move(image));button->AppendChild(std::move(card));
        }
        if(room.unread) {
            auto badge=document_->CreateElement("span");badge->SetClass("dm-unread",true);
            badge->AppendChild(document_->CreateTextNode(room.unread>99 ? "99+" : std::to_string(room.unread)));button->AppendChild(std::move(badge));
        }
        chips->AppendChild(std::move(button))->AddEventListener("click",this);
    }
}
void Ui::clear_group_chats() {
    group_chats_.clear();room_faces_.clear();
    muted_groups_.clear();muted_groups_account_.clear(); // the next login loads its own
    if(room_members_thread_.joinable()){room_members_thread_.request_stop();room_members_thread_.join();}
    room_members_busy_=false;room_members_result_.reset();
}

// A moderator turning someone's text in the group off or on, from the menu of a person in the list.
void Ui::show_room_mute(const session::Uuid& person) {
    auto* item=kept_element("avatar-group-mute");
    const auto found=group_chats_.find(std::exchange(avatar_menu_room_,{}));
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    bool shown=false;
    if(found!=group_chats_.end() && found->second.group && person!=self) {
        const auto& members=found->second.members;const auto me=members.find(self),them=members.find(person);
        shown=me!=members.end() && me->second.moderator.value_or(false) && them!=members.end();
        if(shown) {
            const bool muted=them->second.muted.value_or(false);
            item->SetAttribute("data-session",session::inventory_uuid(found->first));item->SetAttribute("data-on",muted ? "0" : "1");
            text(item,muted ? "Allow Group Text" : "Mute Group Text");
        }
    }
    item->SetClass("gone",!shown);
}
void Ui::mute_in_room(Rml::Element* item) {
    auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
    const auto id=session::parse_uuid(item->GetAttribute<Rml::String>("data-session","")),person=session::parse_uuid(menu->GetAttribute<Rml::String>("data-avatar",""));
    const auto found=id ? group_chats_.find(*id) : group_chats_.end();
    if(!person || !session_ || found==group_chats_.end())return;
    if(!session_->request_group_chat({session::GroupChatRequest::Kind::mute,*id,{*person},item->GetAttribute<Rml::String>("data-on","")=="1"}))found->second.status="That could not be done.";
}

// Dev (dev_run "group_chat_sample"): a group and a conference without a login, with people in voice; a line more each run.
void Ui::group_chat_sample() {
    const auto person=[](int n) {session::Uuid id{};id[0]=0x5b;id[6]=0x4e;id[8]=0x9b;id[15]=std::uint8_t(n);return id;};
    static constexpr const char* names[]{"Juniper Vale","Rowan Ashdown","Tamsin Oriel","Bexley Fenn","Isolde Marrow","Caspian Wick","Odette Larkspur","Ferris Quill"};
    const auto open=[&](int key,bool group,const char* name,int people) {
        auto& room=group_chats_[person(key)];const bool made=room.id==session::Uuid{};
        room.id=person(key);room.group=group;room.name=name;room.started=true;room.members_asked=true;
        for(int i=0;i<people;++i){auto& member=room.members[person(i+1)];member.id=person(i+1);member.moderator=group && i<2;room.names[person(i+1)]=names[i];}
        static constexpr const char* said[]{"Evening, everyone.","The build night starts in ten minutes at the harbour.","Is there still room on the east pier? I have a lighthouse that needs a home, and it is rather a tall one.","/me waves from the dock.","Plenty of room.","See https://example.com/harbour for the plan."};
        for(int left=made ? 6 : 1;left;--left) {
            const int n=int(room.lines.size());const int who=n%people;
            room.lines.push_back({n%4==3 ? session::Uuid{} : person(who+1),said[n%6],wall_clock(),n%4==3,made && n<2});
            if(n%4!=3){std::erase(room.spoke,person(who+1));room.spoke.insert(room.spoke.begin(),person(who+1));if(room.spoke.size()>most_cards)room.spoke.pop_back();}
        }
        open_room(room,false);
    };
    open(200,true,"Harbour Builders Guild",8);open(201,false,"",2);
    voice_sample_.emplace();voice_sample_->available=voice_sample_->enabled=voice_sample_->connected=true;
    auto& talking=voice_sample_->participants[person(1)];talking.speaking=true;talking.speech.level=.7f;
    voice_sample_->participants[person(3)];
    direct_dirty_=true;update_group_chats();render_direct_messages();
    set_voice(*voice_sample_,voice_self_); // the lists have their rows now
}
}
