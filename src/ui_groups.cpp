// Groups: the window opened from the dock. Its list shows the groups the agent belongs to, each with its insignia, the
// active group first and marked (AgentGroupDataUpdate and AgentDataUpdate). Clicking one, or a group link or a group
// in a notification, turns the window to that group's page: its profile (GroupProfileReply) and, for a group the agent
// is in, their own settings for it (title, notices, showing it in their profile, making it the active group). Open
// groups can be joined (any fee shown first and checked against the balance and the account's group limit) and any
// group left, each after a question. A group the agent is in has three more tabs: its members (GroupMemberData, which
// those allowed can eject from), its roles with who holds them, and its notices, which those allowed can add to.
#include "ui.h"
#include "rlv_parts.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <random>
namespace prism {
namespace {
constexpr std::uint64_t power_eject=1ull<<2,power_send_notices=1ull<<42;
constexpr const char* tab_names[]{"general","members","roles","notices"};
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
std::string fold(std::string value) {for(auto& c:value)c=char(std::tolower(static_cast<unsigned char>(c)));return value;}
std::string insignia_file(const session::Uuid& id) {return "group-"+session::inventory_uuid(id)+".png";}
void set_checked(Rml::Element* box,bool on) {if(on!=box->HasAttribute("checked")){if(on)box->SetAttribute("checked","");else box->RemoveAttribute("checked");}}
std::string value_of(Rml::Element* control) {return static_cast<Rml::ElementFormControl*>(control)->GetValue();}
session::Uuid random_id() {session::Uuid id{};std::random_device random;for(auto& byte:id)byte=std::uint8_t(random());return id;}
// GroupMemberData's last login, "MM/DD/YYYY": as YYYYMMDD for sorting, and as words for showing.
int login_day(const std::string& text) {unsigned m=0,d=0,y=0;return std::sscanf(text.c_str(),"%u/%u/%u",&m,&d,&y)==3 ? int(y*10000+m*100+d) : 0;}
std::string login_words(const std::string& text) {
    static constexpr const char* months[]{"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    unsigned m=0,d=0,y=0;if(std::sscanf(text.c_str(),"%u/%u/%u",&m,&d,&y)!=3 || m<1 || m>12)return text;
    return std::string(months[m-1])+" "+std::to_string(d)+", "+std::to_string(y);
}
std::string notice_date(std::uint32_t timestamp) {
    std::time_t time=timestamp;std::tm local{};if(localtime_s(&local,&time))return {};
    char text[32];return std::strftime(text,sizeof text,"%b %d, %Y",&local) ? std::string(text) : std::string();
}
}

void Ui::bind_groups(Rml::ElementDocument* document) {
    for(const char* id:{"dock-groups","group-back","group-page-activate","group-page-chat","group-page-leave","group-page-join-button","group-confirm-ok","group-confirm-cancel",
                        "group-tab-general","group-tab-members","group-tab-roles","group-tab-notices","group-notices-new","group-notice-send","group-notice-cancel"})
        document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:{"groups-search","group-page-notices","group-page-mute","group-page-listed","group-page-title","group-members-search"})document->GetElementById(id)->AddEventListener("change",this);
    document->GetElementById("groups")->AddEventListener("windowclose",this);
    groups_key_.clear();groups_page_key_.clear();groups_members_.key.clear();groups_roles_.key.clear();groups_roles_.titles_key.clear();groups_notices_.key.clear();
}

void Ui::clear_groups() {
    for(auto& [id,insignia]:groups_insignia_)if(insignia.set)renderer_.remove_avatar_image(insignia_file(id));
    groups_insignia_.clear();groups_key_.clear();groups_page_key_.clear();groups_page_={};groups_page_data_.reset();groups_page_pending_=false;
    groups_confirm_=groups_waiting_=GroupMembership::none;
    groups_tab_=0;groups_members_={};groups_roles_={};groups_notices_={};
    groups_members_thread_.request_stop();
    std::lock_guard lock(groups_members_mutex_);groups_members_result_.reset();
}

// Why the agent can't join the page's group right now; empty when they can. Groups that need an invitation have no
// Join at all, so this covers the group limit and a fee the balance can't pay.
std::string Ui::group_join_blocker(std::size_t member_of) {
    if(!session_ || !groups_page_data_)return "Unavailable";
    if(const auto limit=session_->group_limit();limit && member_of>=*limit)
        return "You're in "+std::to_string(member_of)+" of "+std::to_string(*limit)+" groups. Leave one to join another.";
    const auto fee=groups_page_data_->fee;
    if(const auto balance=session_->money_balance();fee>0 && balance && *balance<fee)
        return "Joining costs L$"+std::to_string(fee)+". Your balance is L$"+std::to_string(*balance)+".";
    return {};
}

// The window turns to a group's page; its profile is asked for each time, so the page is never stale for long.
void Ui::open_group_profile(const session::Uuid& group,const std::string& name) {
    if(group==session::Uuid{})return;
    if(group!=groups_page_)groups_tab_=0;
    groups_visible_=true;groups_page_=group;groups_page_name_=name;groups_page_data_.reset();groups_page_key_.clear();
    groups_confirm_=groups_waiting_=GroupMembership::none;
    groups_page_pending_=session_ && session_->request_group_profile(group);
    groups_page_deadline_=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    kept_element("group-page-charter")->SetScrollTop(0);
    apply_settings();update_groups();
    static_cast<UiWindow*>(kept_element("groups"))->Focus();
}

void Ui::group_page_profile(const session::GroupProfileImage& profile) {
    if(profile.group!=groups_page_)return;
    groups_page_data_=profile;groups_page_pending_=false;groups_page_key_.clear();
}

// A part of a reply to one of the page's requests; anything for an older request or another group is dropped.
void Ui::group_reply(session::GroupReply& reply) {
    using Kind=session::GroupReply::Kind;
    auto& roles=groups_roles_;
    if(reply.group!=roles.group && reply.group!=groups_notices_.group)return;
    if(reply.kind==Kind::roles && reply.request==roles.request && reply.group==roles.group) {
        roles.total=reply.total;std::ranges::move(reply.roles,std::back_inserter(roles.roles));roles.key.clear();
    } else if(reply.kind==Kind::role_members && reply.request==roles.pairs_request && reply.group==roles.group) {
        roles.pairs_total=reply.total;std::ranges::move(reply.role_members,std::back_inserter(roles.pairs));roles.key.clear();
    } else if(reply.kind==Kind::titles && reply.request==roles.titles_request && reply.group==roles.group) {
        std::ranges::move(reply.titles,std::back_inserter(roles.titles));roles.titles_key.clear();
    } else if(reply.kind==Kind::notices && reply.group==groups_notices_.group) {
        auto& notices=groups_notices_.notices;
        for(auto& notice:reply.notices)if(std::ranges::find(notices,notice.id,&session::GroupNoticeEntry::id)==notices.end())notices.push_back(std::move(notice));
        std::ranges::sort(notices,std::ranges::greater{},&session::GroupNoticeEntry::timestamp);
        groups_notices_.loading=false;groups_notices_.key.clear();
    }
}

// A notice's text, asked for by opening it on the page, arrives as a group notice; true when it was the one asked for.
bool Ui::group_notice_arrived(const session::Notification& notification) {
    auto& view=groups_notices_;
    if(notification.kind!=session::Notification::Kind::group_notice || notification.dialog!=37 || !view.body_pending || notification.group!=view.group)return false;
    view.body=notification.message;view.subject=notification.subject;view.from=notification.name;view.timestamp=notification.timestamp;
    view.body_pending=false;view.key.clear();return true;
}

// A group's insignia, loaded in the background; true once it can be shown.
bool Ui::group_insignia(const session::Uuid& group,const session::Uuid& asset,bool& changed) {
    if(asset==session::Uuid{} || !assets_)return false;
    auto& insignia=groups_insignia_[group];
    if(insignia.asset!=asset){if(insignia.set)renderer_.remove_avatar_image(insignia_file(group));insignia={};insignia.asset=asset;}
    if(insignia.set)return true;
    if(!insignia.texture)insignia.texture=assets_.request_texture(asset,{20,256,texture::Sampling::srgb_mips});
    if(auto image=insignia.texture.snapshot();image.state==texture::State::ready && image.image) {
        renderer_.set_avatar_image(insignia_file(group),image.image);insignia.set=true;insignia.texture={};changed=true;return true;
    }
    return false;
}

void Ui::group_tab(int tab) {
    groups_tab_=tab;groups_page_key_.clear();
    // A member list that failed to load is tried again when its tab is chosen again.
    if(tab==1 && !groups_members_.error.empty() && !groups_members_.loading)groups_members_.group={};
    update_groups();
}

void Ui::update_groups() {
    if(session_)for(auto& reply:session_->poll_group_replies())if(!rlv_parts_ || !rlv_parts_->world.group_reply(reply))group_reply(reply);
    {
        std::lock_guard lock(groups_members_mutex_);
        if(groups_members_result_) {
            auto& view=groups_members_;
            if(groups_members_result_->first==view.group && view.loading) {
                auto& result=groups_members_result_->second;
                view.members=std::move(result.members);view.error=result.error=="cancelled" ? std::string() : std::move(result.error);
                view.loading=false;view.loaded=view.error.empty();view.key.clear();
                // Online first, then the most recently seen.
                std::ranges::stable_sort(view.members,[](const auto& a,const auto& b) {
                    if(a.online!=b.online)return a.online;
                    return login_day(a.last_login)>login_day(b.last_login);
                });
            }
            groups_members_result_.reset();
        }
    }
    if(!groups_visible_ || !document_ || !kept_element("groups"))return;
    const auto groups=session_ ? session_->groups() : std::vector<session::AgentGroup>{};
    const auto active=session_ ? session_->agent_data().active_group : session::Uuid{};
    kept_element("groups-list-view")->SetClass("gone",groups_page_!=session::Uuid{});
    kept_element("groups-page")->SetClass("gone",groups_page_==session::Uuid{});
    if(groups_page_!=session::Uuid{}){render_group_page(groups,active);return;}
    bool pictures=false;
    for(const auto& group:groups)group_insignia(group.id,group.insignia,pictures);
    const auto filter=fold(value_of(kept_element("groups-search")));
    std::string key=filter+'|'+session::inventory_uuid(active)+'|'+(session_ ? "1" : "0");
    for(const auto& group:groups) {
        key+=session::inventory_uuid(group.id)+group.name;
        const auto found=groups_insignia_.find(group.id);key+=found!=groups_insignia_.end() && found->second.set ? "i" : "-";
    }
    if(key==groups_key_ && !pictures)return;
    groups_key_=key;
    std::vector<const session::AgentGroup*> shown;
    for(const auto& group:groups)if(filter.empty() || fold(group.name).find(filter)!=std::string::npos)shown.push_back(&group);
    std::ranges::stable_sort(shown,[&](const auto* a,const auto* b) {
        if((a->id==active)!=(b->id==active))return a->id==active;
        return fold(a->name)<fold(b->name);
    });
    auto* list=kept_element("groups-list");const auto scroll=list->GetScrollTop();
    std::string rml;
    for(const auto* group:shown) {
        const auto found=groups_insignia_.find(group->id);
        const auto picture=found!=groups_insignia_.end() && found->second.set ? insignia_file(group->id) : std::string("groups/fallback.png");
        rml+="<div class=\"group-row"+std::string(group->id==active ? " active" : "")+"\" data-id=\""+session::inventory_uuid(group->id)+"\">"
             "<div class=\"group-insignia\"><img src=\""+encode(picture)+"\"/></div>"
             "<div class=\"group-names\"><span class=\"group-name\">"+encode(group->name)+"</span>"+
             (group->id==active ? "<span class=\"group-sub\">Active</span>" : "")+"</div></div>";
    }
    if(shown.empty())rml="<div class=\"groups-empty\">"+std::string(!session_ ? "Groups unavailable while offline" : !filter.empty() ? "No matching groups" : "You are not in any groups")+"</div>";
    list->SetInnerRML(rml);list->SetScrollTop(scroll);
    Rml::ElementList rows;list->GetElementsByClassName(rows,"group-row");
    for(auto* row:rows)row->AddEventListener("click",this);
    text("groups-count",groups.empty() ? std::string() : std::to_string(groups.size())+(groups.size()==1 ? " group" : " groups"));
}

void Ui::render_group_page(const std::vector<session::AgentGroup>& groups,const session::Uuid& active) {
    if(groups_page_pending_ && std::chrono::steady_clock::now()>groups_page_deadline_){groups_page_pending_=false;groups_page_key_.clear();}
    const auto mine=std::ranges::find(groups,groups_page_,&session::AgentGroup::id);
    const bool member=mine!=groups.end();
    // A join or leave is done when the group list says so; the profile is asked again for the new member count.
    if((groups_waiting_==GroupMembership::join && member) || (groups_waiting_==GroupMembership::leave && !member)) {
        groups_waiting_=GroupMembership::none;groups_page_key_.clear();
        if(session_ && session_->request_group_profile(groups_page_)){groups_page_pending_=true;groups_page_deadline_=std::chrono::steady_clock::now()+std::chrono::seconds(15);}
    } else if(groups_waiting_!=GroupMembership::none && std::chrono::steady_clock::now()>groups_waiting_until_){groups_waiting_=GroupMembership::none;groups_page_key_.clear();}
    // The tabs past General are for members. The titles they may wear are asked for with the page.
    if(!member)groups_tab_=0;
    if(member && session_ && groups_roles_.group!=groups_page_) {
        groups_roles_={};groups_roles_.group=groups_page_;groups_roles_.titles_request=random_id();
        session::GroupRequest request;request.kind=session::GroupRequest::Kind::titles;request.group=groups_page_;request.request=groups_roles_.titles_request;
        session_->group_request(std::move(request));
    }
    kept_element("group-tabs")->SetClass("gone",!member);
    for(int i=0;i<4;++i) {
        kept_element(std::string("group-tab-")+tab_names[i])->SetClass("selected",groups_tab_==i);
        kept_element(std::string("group-view-")+tab_names[i])->SetClass("gone",groups_tab_!=i);
    }
    if(member) {
        render_group_titles();
        if(groups_tab_==1)render_group_members(*mine);
        else if(groups_tab_==2)render_group_roles();
        else if(groups_tab_==3)render_group_notices(*mine);
    }
    const auto* data=groups_page_data_ ? &*groups_page_data_ : nullptr;
    bool pictures=false;
    const auto asset=data ? data->image : member ? mine->insignia : session::Uuid{};
    const bool picture=group_insignia(groups_page_,asset,pictures);
    std::string key=session::inventory_uuid(groups_page_)+(data ? "d" : "-")+(groups_page_pending_ ? "p" : "-")+(picture ? "i" : "-")+(groups_page_==active ? "a" : "-");
    if(member)key+=std::string(mine->accept_notices ? "n" : "-")+(mine->list_in_profile ? "l" : "-")+(muted_groups_.contains(groups_page_) ? "m" : "-")+mine->name;
    const auto blocker=member ? std::string() : group_join_blocker(groups.size());
    key+='|'+std::to_string(int(groups_confirm_))+std::to_string(int(groups_waiting_))+blocker;
    if(key==groups_page_key_ && !pictures)return;
    groups_page_key_=key;
    const auto name=data && !data->name.empty() ? data->name : member ? mine->name : groups_page_name_;
    text("group-page-name",name.empty() ? std::string("Group") : name);
    kept_element("group-page-insignia")->SetAttribute("src",picture ? insignia_file(groups_page_) : std::string("groups/fallback.png"));
    // The founder's name comes from the same lookup as other avatar links, filled in when it arrives.
    if(data && data->founder!=session::Uuid{})linked_text(kept_element("group-page-founder"),"Founded by secondlife:///app/agent/"+session::inventory_uuid(data->founder)+"/about");
    else text("group-page-founder","");
    text("group-page-members",data ? std::to_string(data->members)+(data->members==1 ? " member" : " members") : std::string());
    linked_text(kept_element("group-page-charter"),data ? data->charter : std::string());
    kept_element("group-page-charter")->SetClass("gone",!data || data->charter.empty());
    text("group-page-enrollment",!data ? std::string() : data->open ? (data->fee>0 ? "Open, L$"+std::to_string(data->fee) : std::string("Open")) : std::string("By invitation"));
    text("group-page-content",!data ? std::string() : data->mature ? "Moderate" : "General");
    kept_element("group-page-mine")->SetClass("gone",!member);
    if(member) {
        set_checked(kept_element("group-page-notices"),mine->accept_notices);
        set_checked(kept_element("group-page-listed"),mine->list_in_profile);
        const bool muted=muted_groups_.contains(groups_page_);auto* chat=kept_element("group-page-chat");
        set_checked(kept_element("group-page-mute"),muted);
        if(muted)chat->SetAttribute("disabled","");else chat->RemoveAttribute("disabled");
        text("group-page-activate",groups_page_==active ? "Deactivate" : "Activate");
    }
    const auto enable=[&](const char* id,bool on){auto* e=kept_element(id);if(on)e->RemoveAttribute("disabled");else e->SetAttribute("disabled","");};
    enable("group-page-leave",groups_waiting_==GroupMembership::none);
    // Join: only for an open group, with its fee on the button; the group limit or a short balance say why it can't.
    const bool joinable=!member && data && data->open;
    kept_element("group-page-join")->SetClass("gone",!joinable);
    if(joinable) {
        text("group-page-join-note",blocker);
        kept_element("group-page-join-note")->SetClass("gone",blocker.empty());kept_element("group-page-join-note")->SetClass("short",!blocker.empty());
        text("group-page-join-button",data->fee>0 ? "Join for L$"+std::to_string(data->fee) : std::string("Join"));
        enable("group-page-join-button",blocker.empty() && groups_waiting_==GroupMembership::none && groups_confirm_==GroupMembership::none);
    }
    kept_element("group-page-confirm")->SetClass("gone",groups_confirm_==GroupMembership::none);
    if(groups_confirm_==GroupMembership::join && data) {
        text("group-confirm-text","Join "+name+"?"+(data->fee>0 ? " L$"+std::to_string(data->fee)+" will be taken from your balance." : std::string()));
        text("group-confirm-ok",data->fee>0 ? "Pay L$"+std::to_string(data->fee)+" and join" : std::string("Join"));
    } else if(groups_confirm_==GroupMembership::leave) {
        const auto rejoin=!data ? std::string() : !data->open ? " You'll need an invitation to rejoin." : data->fee>0 ? " Rejoining costs L$"+std::to_string(data->fee)+"." : std::string();
        text("group-confirm-text","Leave "+name+"?"+rejoin);
        text("group-confirm-ok","Leave");
    }
    text("group-page-status",groups_waiting_==GroupMembership::join ? "Joining..." : groups_waiting_==GroupMembership::leave ? "Leaving..." :
         data ? std::string() : groups_page_pending_ ? "Loading..." : session_ ? "The group's details did not arrive." : "Groups unavailable while offline");
}

// The titles the agent may wear in the group, the one worn selected.
void Ui::render_group_titles() {
    auto& view=groups_roles_;
    std::string key="t";for(const auto& title:view.titles)key+=session::inventory_uuid(title.role)+title.title+(title.selected ? "*" : "|");
    if(key==view.titles_key)return;
    view.titles_key=key;
    auto* select=static_cast<Rml::ElementFormControlSelect*>(kept_element("group-page-title"));
    select->RemoveAll();
    int chosen=-1;
    for(std::size_t i=0;i<view.titles.size();++i) {
        select->Add(encode(view.titles[i].title.empty() ? "None" : view.titles[i].title),session::inventory_uuid(view.titles[i].role));
        if(view.titles[i].selected)chosen=int(i);
    }
    if(view.titles.empty()){select->Add("Loading...","",-1,false);chosen=0;}
    select->SetSelection(chosen);
    if(view.titles.size()>1)select->RemoveAttribute("disabled");else select->SetAttribute("disabled","");
}

void Ui::render_group_members(const session::AgentGroup& mine) {
    auto& view=groups_members_;
    if(view.group!=groups_page_ || (!view.loading && !view.loaded && view.error.empty())) {
        // Loaded on a thread: a large group's list runs to megabytes.
        view={};view.group=groups_page_;
        if(groups_members_thread_.joinable()){groups_members_thread_.request_stop();groups_members_thread_.join();}
        {std::lock_guard lock(groups_members_mutex_);groups_members_result_.reset();}
        if(session_) {
            view.loading=true;
            groups_members_thread_=std::jthread([this,session=session_,group=groups_page_](std::stop_token stop) {
                auto result=session->group_members(group,stop);
                std::lock_guard lock(groups_members_mutex_);groups_members_result_.emplace(group,std::move(result));
            });
        } else view.error="Groups unavailable while offline";
    }
    // Only the rows in view are built (with spacers for the rest), so a group of thousands costs what a screenful does:
    // the interface lays out the whole window whenever anything in it changes. The list is looked at a few times a
    // second, and at once when it scrolls or anything that changes it clears its key.
    auto* list=kept_element("group-members-list");
    const auto now=std::chrono::steady_clock::now();const auto scroll=list->GetScrollTop();
    if(!view.key.empty() && scroll==view.scroll && now-view.rendered<std::chrono::milliseconds(250))return;
    view.rendered=now;view.scroll=scroll;
    const auto filter=fold(value_of(kept_element("group-members-search")));
    std::vector<const session::GroupMember*> rows;
    const auto collect=[&] {
        rows.clear();
        for(const auto& member:view.members) {
            if(!filter.empty()) {
                // Finding somebody by their name would tell who is behind the stand-in.
                const auto found=person_hidden(member.id) ? view.folded.end() : view.folded.find(member.id);
                if((found==view.folded.end() || found->second.find(filter)==std::string::npos) && fold(member.title).find(filter)==std::string::npos)continue;
            }
            rows.push_back(&member);
        }
    };
    collect();
    constexpr float row_dp=40.f;constexpr std::size_t margin=6;
    const float dp=std::max(.5f,context_->GetDensityIndependentPixelRatio());
    const auto first_seen=std::size_t(std::max(0.f,scroll/(row_dp*dp)));
    const auto first=first_seen>margin ? first_seen-margin : 0;
    const auto last=std::min(rows.size(),first_seen+std::size_t(std::max(0.f,list->GetClientHeight())/(row_dp*dp))+1+margin);
    // Names are asked for the rows in view, and for everyone while searching a group small enough to name in full.
    if(now-view.names_checked>std::chrono::milliseconds(300))if(auto names=session_ ? session_->avatar_names() : nullptr) {
        view.names_checked=now;bool named=false;
        const auto ask=[&](const session::Uuid& id) {
            if(view.names.contains(id))return;
            if(auto name=names->get(id);name && !name->display.empty()){view.names.emplace(id,name->display);view.folded.emplace(id,fold(name->display));named=true;}
        };
        for(auto i=first;i<last;++i)ask(rows[i]->id);
        if(!filter.empty() && view.members.size()<=2000)for(const auto& member:view.members)ask(member.id);
        if(named && !filter.empty())collect();
    }
    const auto matched=rows.size();
    const auto end=std::min(last,rows.size());
    const bool can_eject=(mine.powers&power_eject)!=0;
    std::string key=filter+'|'+(view.loading ? "l" : "-")+view.error+'|'+std::to_string(matched)+(can_eject ? "e" : "-")+(groups_page_data_ ? "p" : "-")+
                    std::to_string(first)+'-'+std::to_string(end)+'|';
    for(auto i=first;i<end;++i)key+=session::inventory_uuid(rows[i]->id);
    if(key==view.key) {
        // The same rows: names that have arrived are written into them.
        Rml::ElementList shown;list->GetElementsByClassName(shown,"group-member");
        for(auto* element:shown) {
            if(!element->GetAttribute<Rml::String>("data-name","").empty())continue;
            const auto id=session::parse_uuid(element->GetAttribute<Rml::String>("data-id",""));if(!id)continue;
            const auto found=view.names.find(*id);if(found==view.names.end())continue;
            const auto name=listed_name(*id,found->second);element->SetAttribute("data-name",name);
            Rml::ElementList parts;element->GetElementsByClassName(parts,"group-member-name");if(!parts.empty())text(parts[0],name);
        }
        return;
    }
    view.key=key;
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    const auto spacer=[&](std::size_t count){return count ? "<div class=\"group-spacer\" style=\"height: "+std::to_string(int(count)*int(row_dp))+"dp;\"></div>" : std::string();};
    std::string rml=spacer(first);
    for(auto i=first;i<end;++i) {
        const auto* row=rows[i];
        const auto found=view.names.find(row->id);
        const auto name=found!=view.names.end() ? listed_name(row->id,found->second) : std::string();
        std::string sub=row->title;
        if(!row->online && !row->last_login.empty())sub+=(sub.empty() ? "" : " \xC2\xB7 ")+login_words(row->last_login);
        rml+="<div class=\"group-member"+std::string(row->online ? " online" : "")+"\" data-id=\""+session::inventory_uuid(row->id)+"\" data-name=\""+encode(name)+"\">"
             "<div class=\"group-member-dot\"></div><div class=\"group-member-text\"><span class=\"group-member-name\">"+encode(name.empty() ? "Loading..." : name)+"</span>"
             "<span class=\"group-member-sub\">"+encode(sub)+"</span></div>";
        if(can_eject && !row->owner && row->id!=self)rml+="<button class=\"group-member-eject flat\" title=\"Eject from group\"><img src=\"inventory-icons/x.png\"/></button>";
        rml+="</div>";
    }
    rml+=spacer(matched-end);
    // Roles without "Reveal members" keep their members out of the list the simulator sends to others: a group with
    // members and none listed hides them.
    const bool hidden=view.loaded && view.members.empty() && groups_page_data_ && groups_page_data_->members>0;
    if(rows.empty() && !view.loading && view.error.empty())rml="<div class=\"group-empty\">"+std::string(hidden ? "This group's member list is hidden" : filter.empty() ? "No members" : "No matching members")+"</div>";
    list->SetInnerRML(rml);list->SetScrollTop(scroll);
    for(const char* name:{"group-member","group-member-eject"}) {
        Rml::ElementList elements;list->GetElementsByClassName(elements,name);
        for(auto* element:elements)element->AddEventListener("click",this);
    }
    text("group-members-count",view.loading ? std::string("Loading...") : !view.error.empty() ? view.error : hidden ? std::string() :
         matched==view.members.size() ? std::to_string(matched)+(matched==1 ? " member" : " members") :
         std::to_string(matched)+" of "+std::to_string(view.members.size())+" members");
}

void Ui::render_group_roles() {
    auto& view=groups_roles_;
    if(!view.asked && session_) {
        view.asked=true;view.request=random_id();view.pairs_request=random_id();
        session::GroupRequest roles;roles.kind=session::GroupRequest::Kind::roles;roles.group=groups_page_;roles.request=view.request;
        session::GroupRequest pairs=roles;pairs.kind=session::GroupRequest::Kind::role_members;pairs.request=view.pairs_request;
        session_->group_request(std::move(roles));session_->group_request(std::move(pairs));
    }
    std::string key=std::to_string(view.roles.size())+'/'+std::to_string(view.total)+'|'+std::to_string(view.pairs.size());
    for(const auto& id:view.open)key+=session::inventory_uuid(id);
    if(key==view.key)return;
    view.key=key;
    auto* list=kept_element("group-roles-list");const auto scroll=list->GetScrollTop();
    std::string rml;
    for(const auto& role:view.roles) {
        const bool open=view.open.contains(role.id);const auto id=session::inventory_uuid(role.id);
        rml+="<div class=\"group-role-head\" data-id=\""+id+"\"><img src=\"inventory-icons/chevron-"+std::string(open ? "down" : "right")+".png\"/>"
             "<span class=\"group-role-name\">"+encode(role.name)+"</span><span class=\"group-role-count\">"+std::to_string(role.members)+"</span></div>";
        if(!open)continue;
        rml+="<div class=\"group-role-body\">";
        if(!role.title.empty())rml+="<div class=\"group-role-title\">Title: "+encode(role.title)+"</div>";
        if(!role.description.empty())rml+="<div class=\"group-role-description\">"+encode(role.description)+"</div>";
        // Everyone (the null role) is every member: its holders aren't listed.
        if(role.id!=session::Uuid{})rml+="<div class=\"group-role-members\" data-role=\""+id+"\"></div>";
        rml+="</div>";
    }
    if(view.roles.empty())rml="<div class=\"group-empty\">"+std::string(view.asked && session_ ? "Loading..." : "Roles unavailable")+"</div>";
    list->SetInnerRML(rml);
    // Holders as avatar links: named by the same lookup as other links, each opening a profile.
    Rml::ElementList holders;list->GetElementsByClassName(holders,"group-role-members");
    for(auto* element:holders) {
        const auto role=session::parse_uuid(element->GetAttribute<Rml::String>("data-role",""));if(!role)continue;
        std::string links;std::size_t count=0,total=0;
        for(const auto& [holder_role,member]:view.pairs)if(holder_role==*role) {
            ++total;if(count>=100)continue;
            links+=(links.empty() ? "" : ", ")+std::string("secondlife:///app/agent/")+session::inventory_uuid(member)+"/about";++count;
        }
        if(total>count)links+=" and "+std::to_string(total-count)+" more";
        if(links.empty())links=view.pairs.size()<view.pairs_total ? "Loading..." : "No one";
        linked_text(element,links);
    }
    Rml::ElementList heads;list->GetElementsByClassName(heads,"group-role-head");
    for(auto* head:heads)head->AddEventListener("click",this);
    list->SetScrollTop(scroll);
}

void Ui::render_group_notices(const session::AgentGroup& mine) {
    auto& view=groups_notices_;
    const auto now=std::chrono::steady_clock::now();
    const auto ask=[&] {
        session::GroupRequest request;request.kind=session::GroupRequest::Kind::notices;request.group=groups_page_;
        view.loading=session_ && session_->group_request(std::move(request));view.key.clear();
    };
    if(view.group!=groups_page_){view={};view.group=groups_page_;ask();}
    // A notice just sent is listed once the group has it.
    if(view.refresh!=std::chrono::steady_clock::time_point{} && now>=view.refresh){view.refresh={};ask();}
    const bool can_send=(mine.powers&power_send_notices)!=0;
    kept_element("group-notices-new")->SetClass("gone",!can_send || view.composing);
    kept_element("group-notice-compose")->SetClass("gone",!can_send || !view.composing);
    std::string key=std::to_string(view.notices.size())+(view.loading ? "l" : "-")+session::inventory_uuid(view.open)+(view.body_pending ? "p" : "-")+view.body;
    if(key==view.key)return;
    view.key=key;
    auto* list=kept_element("group-notices-list");const auto scroll=list->GetScrollTop();
    std::string rml;
    for(const auto& notice:view.notices) {
        const bool open=notice.id==view.open;
        rml+="<div class=\"group-notice"+std::string(open ? " open" : "")+"\" data-id=\""+session::inventory_uuid(notice.id)+"\">"
             "<div class=\"group-notice-subject\"><span>"+encode(notice.subject.empty() ? "(No subject)" : notice.subject)+"</span>"+
             (notice.attachment ? "<img src=\"groups/clip.png\"/>" : "")+"</div>"
             "<div class=\"group-notice-sub\">"+encode(readable(notice.from)+(notice.timestamp ? " \xC2\xB7 "+notice_date(notice.timestamp) : std::string()))+"</div></div>";
        if(open)rml+="<div id=\"group-notice-body\" class=\"group-notice-body\"></div>";
    }
    if(view.notices.empty())rml="<div class=\"group-empty\">"+std::string(view.loading ? "Loading..." : "No notices")+"</div>";
    list->SetInnerRML(rml);
    if(auto* body=list->GetElementById("group-notice-body"))linked_text(body,view.body_pending ? std::string("Loading...") : readable(view.body));
    Rml::ElementList rows;list->GetElementsByClassName(rows,"group-notice");
    for(auto* row:rows)row->AddEventListener("click",this);
    list->SetScrollTop(scroll);
}

bool Ui::groups_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();if(!current)return false;
    const auto& id=current->GetId();const auto type=event.GetType();
    if(id=="dock-groups" && type=="click") {
        if(restore_window("groups"))return true;
        groups_visible_=!groups_visible_;groups_page_={};groups_page_data_.reset();groups_key_.clear();
        apply_settings();update_groups();return true;
    }
    if(id=="groups" && type=="windowclose"){groups_visible_=false;apply_settings();return true;}
    if(id=="groups-search" && type=="change"){update_groups();return true;}
    if(id=="group-back" && type=="click"){groups_page_={};groups_page_data_.reset();groups_key_.clear();update_groups();return true;}
    for(int i=0;i<4;++i)if(id==std::string("group-tab-")+tab_names[i] && type=="click"){group_tab(i);return true;}
    const auto mine=[&]()->std::optional<session::AgentGroup> {
        if(session_)for(auto& group:session_->groups())if(group.id==groups_page_)return group;
        return std::nullopt;
    };
    if(id=="group-page-mute" && type=="change") {
        if(mine())mute_group(groups_page_,current->HasAttribute("checked"));
        groups_page_key_.clear();update_groups();return true;
    }
    if((id=="group-page-notices" || id=="group-page-listed") && type=="change") {
        const auto group=mine();if(!group || !session_)return true;
        const bool notices=kept_element("group-page-notices")->HasAttribute("checked"),listed=kept_element("group-page-listed")->HasAttribute("checked");
        if(notices==group->accept_notices && listed==group->list_in_profile)return true;
        if(!session_->set_group_notices(groups_page_,notices,listed))text("group-page-status","That can't be changed right now");
        groups_page_key_.clear();update_groups();return true;
    }
    if(id=="group-page-title" && type=="change") {
        // Filling the list selects the title worn, which comes here too: only a different one is sent.
        auto& titles=groups_roles_.titles;
        const auto role=session::parse_uuid(value_of(current));if(!role || !session_ || !mine())return true;
        const auto chosen=std::ranges::find(titles,*role,&session::GroupTitle::role);
        if(chosen==titles.end() || chosen->selected)return true;
        session::GroupRequest request;request.kind=session::GroupRequest::Kind::set_title;request.group=groups_page_;request.id=*role;
        if(!session_->group_request(std::move(request))){groups_roles_.titles_key.clear();text("group-page-status","That can't be changed right now");return true;}
        for(auto& title:titles)title.selected=&title==&*chosen;
        groups_roles_.titles_key.clear();return true;
    }
    if(id=="group-members-search" && type=="change"){groups_members_.key.clear();kept_element("group-members-list")->SetScrollTop(0.f);update_groups();return true;}
    if(id=="group-page-chat" && type=="click") {if(const auto group=mine())open_group_chat(groups_page_,group->name);return true;}
    if(id=="group-page-activate" && type=="click") {
        if(!mine() || !session_)return true;
        const bool active=session_->agent_data().active_group==groups_page_;
        text("group-page-status",session_->activate_group(active ? session::Uuid{} : groups_page_) ? std::string() : rlv_held(rlv::Behaviour::setgroup) ? std::string(session::gate_refusal) : std::string("That can't be changed right now"));
        return true;
    }
    if((id=="group-page-join-button" || id=="group-page-leave") && type=="click") {
        if(current->HasAttribute("disabled"))return true;
        groups_confirm_=id=="group-page-leave" ? GroupMembership::leave : GroupMembership::join;groups_page_key_.clear();update_groups();return true;
    }
    if(id=="group-confirm-cancel" && type=="click"){groups_confirm_=GroupMembership::none;groups_page_key_.clear();update_groups();return true;}
    if(id=="group-confirm-ok" && type=="click") {
        const auto asked=groups_confirm_;groups_confirm_=GroupMembership::none;groups_page_key_.clear();
        if(!session_){update_groups();return true;}
        bool sent=false;
        if(asked==GroupMembership::join) {
            // Checked again: the balance or the group list may have changed while the question was open.
            const auto blocker=group_join_blocker(session_->groups().size());
            if(!blocker.empty()){update_groups();text("group-page-status",blocker);return true;}
            sent=session_->join_group(groups_page_);
        } else if(asked==GroupMembership::leave)sent=session_->leave_group(groups_page_);
        if(sent){groups_waiting_=asked;groups_waiting_until_=std::chrono::steady_clock::now()+std::chrono::seconds(30);}
        update_groups();
        if(!sent && asked!=GroupMembership::none)text("group-page-status","That can't be done right now");
        return true;
    }
    if(id=="group-notices-new" && type=="click"){groups_notices_.composing=true;groups_notices_.key.clear();update_groups();kept_element("group-notice-subject")->Focus();return true;}
    if(id=="group-notice-cancel" && type=="click"){groups_notices_.composing=false;groups_notices_.key.clear();update_groups();return true;}
    if(id=="group-notice-send" && type=="click") {
        auto* subject=static_cast<Rml::ElementFormControlInput*>(kept_element("group-notice-subject"));
        auto* message=static_cast<Rml::ElementFormControlTextArea*>(kept_element("group-notice-message"));
        session::GroupRequest request;request.kind=session::GroupRequest::Kind::send_notice;request.group=groups_page_;
        request.subject=subject->GetValue();request.message=message->GetValue();
        if(request.subject.empty()){subject->Focus();return true;}
        if(!session_ || !session_->group_request(std::move(request))){text("group-page-status","The notice can't be sent right now");return true;}
        subject->SetValue("");message->SetValue("");
        groups_notices_.composing=false;groups_notices_.refresh=std::chrono::steady_clock::now()+std::chrono::seconds(3);groups_notices_.key.clear();
        text("group-page-status","Notice sent");update_groups();return true;
    }
    if(type!="click")return false;
    if(current->IsClassSet("group-member-eject")) {
        event.StopPropagation();
        auto* row=current->GetParentNode();if(!row || !session_)return true;
        const auto member=session::parse_uuid(row->GetAttribute<Rml::String>("data-id",""));if(!member)return true;
        auto name=row->GetAttribute<Rml::String>("data-name","");if(name.empty())name="this member";
        const auto group=groups_page_;
        const auto group_name=groups_page_data_ && !groups_page_data_->name.empty() ? groups_page_data_->name : std::string("the group");
        confirm_action("Eject member","Eject "+name+" from "+group_name+"?","Eject",[this,group,member=*member] {
            session::GroupRequest request;request.kind=session::GroupRequest::Kind::eject;request.group=group;request.id=member;
            if(!session_ || !session_->group_request(std::move(request)))return;
            if(groups_members_.group==group){std::erase_if(groups_members_.members,[&](const auto& entry){return entry.id==member;});groups_members_.key.clear();}
        });
        return true;
    }
    if(current->IsClassSet("group-member")) {
        if(const auto member=session::parse_uuid(current->GetAttribute<Rml::String>("data-id","")))open_profile(*member,current->GetAttribute<Rml::String>("data-name",""));
        return true;
    }
    if(current->IsClassSet("group-role-head")) {
        if(const auto role=session::parse_uuid(current->GetAttribute<Rml::String>("data-id",""))) {
            if(!groups_roles_.open.erase(*role))groups_roles_.open.insert(*role);
            groups_roles_.key.clear();update_groups();
        }
        return true;
    }
    if(current->IsClassSet("group-notice")) {
        auto& view=groups_notices_;
        const auto notice=session::parse_uuid(current->GetAttribute<Rml::String>("data-id",""));if(!notice)return true;
        if(view.open==*notice){view.open={};view.body_pending=false;}
        else {
            view.open=*notice;view.body.clear();
            session::GroupRequest request;request.kind=session::GroupRequest::Kind::notice;request.group=groups_page_;request.id=*notice;
            view.body_pending=session_ && session_->group_request(std::move(request));
            if(!view.body_pending)view.body="The notice can't be opened right now.";
        }
        view.key.clear();update_groups();return true;
    }
    if(current->IsClassSet("group-row")) {
        if(const auto group=session::parse_uuid(current->GetAttribute<Rml::String>("data-id",""))) {
            std::string name;if(session_)for(const auto& entry:session_->groups())if(entry.id==*group)name=entry.name;
            open_group_profile(*group,name);
        }
        return true;
    }
    return false;
}
}
