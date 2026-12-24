// The Friends window: each friend in a two-line row (picture with its presence dot; display name over user name and how
// far away they are when nearby), quick actions over the row under the pointer, the rights granted each way, a sort, a
// resident search to add friends, Ctrl / Shift selection with a menu for it, and typing to jump to a name.
#include "ui.h"
#include "rlv.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <cmath>
#include <format>

namespace prism {
namespace {
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
std::string fold(std::string value) {for(auto& c:value)c=char(std::tolower(static_cast<unsigned char>(c)));return value;}
constexpr std::uint32_t right_online=1,right_map=2,right_modify=4;
struct Right {std::uint32_t bit;const char* icon;const char* granted;const char* received;};
constexpr Right rights[]{
    {right_online,"friends/eye.png","Can see when you are online",nullptr},
    {right_map,"friends/map-pin.png","Can find you on the map","You can find them on the map"},
    {right_modify,"friends/pencil.png","Can edit, delete or take your objects","You can edit their objects"},
};
}

void Ui::bind_friends(Rml::ElementDocument* candidate)
{
    for(const char* id:{"friends-add","friends-sort","friends-confirm-grant","friends-confirm-cancel","friend-menu-message","friend-menu-profile","friend-menu-offer","friend-menu-request","friend-menu-map","friend-menu-favorite","friends-favorite-notices","friend-menu-right-1","friend-menu-right-2","friend-menu-right-4","friend-menu-remove"})
        candidate->GetElementById(id)->AddEventListener("click",this);
    candidate->GetElementById("friends-add-name")->AddEventListener("keydown",this);
    candidate->GetElementById("friends")->AddEventListener("mousedown",this);
    Rml::ElementList options;candidate->GetElementsByClassName(options,"friends-sort-option");
    for(auto* option:options)option->AddEventListener("click",this);
    friends_sort_=std::clamp(UserPrefs::Get("friends.sort",0),0,2);
}

std::string Ui::friend_username(const session::Uuid& id)
{
    auto names=session_ ? session_->avatar_names() : std::shared_ptr<session::AvatarNames>{};
    if(names)if(const auto name=names->get(id))return name->username;
    return {};
}

// Saved by account, as user ids; who is a favorite outlives them leaving the list, as unfriending can be undone.
void Ui::load_friend_favorites()
{
    friend_favorites_.clear();
    for(const auto& id:UserPrefs::GetForAccount(notifications_account_,"friends.favorites",std::vector<std::string>{}))if(const auto uuid=session::parse_uuid(id))friend_favorites_.insert(*uuid);
    friend_favorite_notices_=UserPrefs::GetForAccount(notifications_account_,"friends.favorite_notices",false);
    friends_dirty_=true;friends_refresh_={};
}

void Ui::set_favorite_friends(const std::vector<session::Uuid>& ids,bool favorite)
{
    for(const auto& id:ids)if(favorite)friend_favorites_.insert(id);else friend_favorites_.erase(id);
    std::vector<std::string> saved;for(const auto& id:friend_favorites_)saved.push_back(session::inventory_uuid(id));
    if(!notifications_account_.empty() && !UserPrefs::SaveForAccount(notifications_account_,"friends.favorites",saved))text("friends-status","Favorites could not be saved");
    friends_dirty_=true;friends_refresh_={};
}

bool Ui::is_blocked(const session::Uuid& id) const {return session_ && session_->blocked(id);}

void Ui::toggle_block(const session::Uuid& peer,const std::string& name,std::function<void(bool)> done)
{
    if(!session_ || peer==session::Uuid{})return;
    const auto changed=[this]{friends_dirty_=true;friends_refresh_={};direct_dirty_=true;};
    if(session_->blocked(peer)) {
        if(session_->unblock(peer)){changed();if(done)done(false);}
        return;
    }
    // The list keeps who they are, also when they were picked by a stand-in (RLV).
    const auto kept=real_name(peer,name.empty() ? session::inventory_uuid(peer) : name),shown=person_name(peer,kept);
    confirm_action("Block","Block "+shown+"? Their chat, messages, offers and voice won't reach you, and you won't see them.","Block",[this,peer,kept,changed,done=std::move(done)] {
        if(session_ && session_->block(peer,kept)){changed();drop_blocked_notifications();if(done)done(true);}
    });
}

void Ui::block_from_notification(const session::Notification& n)
{
    using Kind=session::Notification::Kind;
    if(!session_)return;
    if(n.kind==Kind::inventory_offer && n.dialog==4){if(!session_->blocked(n.sender))toggle_block(n.sender,n.name);return;}
    // An object's message names it in its session; a dialog, permission request or web page is from it. Its inventory
    // offer names only its owner, so every object of its name is blocked.
    const session::Uuid id=n.kind==Kind::information && n.dialog==19 ? n.transaction : n.kind==Kind::inventory_offer ? session::Uuid{} : n.sender;
    const auto type=id==session::Uuid{} ? session::block_by_name : session::block_object;
    if(type==session::block_by_name && n.name.empty())return;
    const std::string shown=n.name.empty() ? std::string("this object") : "\""+readable(n.name)+"\"";
    confirm_action("Block",type==session::block_by_name ? "Block every object named "+shown+"? Their chat, dialogs and offers won't reach you." : "Block "+shown+"? Its chat, dialogs and offers won't reach you.","Block",[this,id,name=n.name,type] {
        if(session_ && session_->block(id,name,type)){friends_dirty_=true;friends_refresh_={};drop_blocked_notifications();}
    });
}

void Ui::drop_blocked_notifications()
{
    if(!session_)return;
    using Kind=session::Notification::Kind;
    const auto blocked=[this](const NotificationEntry& entry){return !entry.pending && session_->blocked_notification(entry.notification);};
    for(const auto& entry:notifications_)if(blocked(entry) && (entry.notification.kind==Kind::inventory_offer || entry.notification.kind==Kind::friendship)) {
        session::NotificationResponse decline;decline.notification=entry.notification;decline.accept=false;decline.token=~std::uint64_t{0};
        if(entry.notification.kind==Kind::inventory_offer && entry.notification.dialog==4)if(auto inventory=session_->inventory())decline.folder=inventory->folder_for_asset(14).value_or(session::Uuid{});
        session_->respond_notification(std::move(decline));
    }
    if(std::erase_if(notifications_,blocked)){save_notifications();render_notifications();}
    keep_script_draft();
    if(std::erase_if(script_dialogs_,blocked))render_script_dialog();
}

// The Blocked tab: everyone and everything on the block list, each with Unblock.
void Ui::render_blocked()
{
    auto* list=kept_element("friends-list");
    friends_order_.clear();friends_selection_.clear();
    const auto blocks=session_ ? session_->block_list() : session::Session::BlockList{};
    const auto filter=fold(static_cast<Rml::ElementFormControlInput*>(kept_element("friends-search"))->GetValue());
    auto names=session_ ? session_->avatar_names() : std::shared_ptr<session::AvatarNames>{};
    struct Shown {const session::BlockEntry* entry;std::string name;};
    std::vector<Shown> shown;
    for(const auto& entry:blocks.entries) {
        auto name=entry.name;
        if(entry.type==session::block_agent && names)if(auto known=names->get(entry.id);known && !known->display.empty())name=known->display;
        if(name.empty())name=session::inventory_uuid(entry.id);
        const bool stranger=entry.type==session::block_agent && person_hidden(entry.id);
        if(stranger)name=person_name(entry.id,name);
        if(!filter.empty() && fold(name).find(filter)==std::string::npos && (stranger || fold(entry.name).find(filter)==std::string::npos))continue;
        shown.push_back({&entry,std::move(name)});
    }
    std::stable_sort(shown.begin(),shown.end(),[](const Shown& a,const Shown& b){return fold(a.name)<fold(b.name);});
    std::string key="b|"+filter+'|'+(blocks.loaded ? "1" : "0");
    for(const auto& item:shown)key+=session::inventory_uuid(item.entry->id)+'/'+item.name+'\n';
    if(key==friends_list_key_){update_friend_rows();return;}
    friends_list_key_=key;
    const auto scroll=list->GetScrollTop();list->SetInnerRML("");
    for(const auto& item:shown) {
        const auto& entry=*item.entry;const auto id=session::inventory_uuid(entry.id);
        auto row=document_->CreateElement("div");row->SetClass("friend-row",true);row->SetAttribute("data-id",id);
        const auto detail=friend_details_.find(entry.id);
        const std::string image=detail!=friend_details_.end() && !detail->second.image.empty() && !person_hidden(entry.id) ? detail->second.image : "dm/avatar-fallback.png";
        const char* kind=entry.type==session::block_object ? "Object" : entry.type==session::block_group ? "Group" : entry.type==session::block_by_name ? "By name" : "";
        row->SetInnerRML("<div class=\"friend-picture\"><div class=\"friend-avatar-frame\"><img class=\"friend-avatar\" src=\""+encode(image)+"\"/></div></div>"
                         "<div class=\"friend-names\"><span class=\"friend-name\">"+encode(item.name)+"</span><span class=\"friend-sub"+(*kind ? "" : " gone")+"\">"+kind+"</span></div>"
                         "<button class=\"block-unblock\">Unblock</button>");
        Rml::ElementList buttons;row->GetElementsByClassName(buttons,"block-unblock");
        for(auto* button:buttons){button->SetAttribute("data-id",id);button->SetAttribute("data-name",entry.name);button->AddEventListener("click",this);}
        list->AppendChild(std::move(row));
    }
    if(shown.empty()) {
        auto element=document_->CreateElement("div");element->SetClass("friends-empty",true);
        element->AppendChild(document_->CreateTextNode(!blocks.loaded && session_ && session_->friends().available ? "Loading..." : !filter.empty() ? "No matches" : "No one blocked"));
        list->AppendChild(std::move(element));
    }
    list->SetScrollTop(scroll);
    // Only people's rows get the user name and distance.
    Rml::ElementList rows;list->GetElementsByClassName(rows,"friend-row");
    for(std::size_t i=0;i<rows.size() && i<shown.size();++i)if(shown[i].entry->type==session::block_agent)rows[i]->SetClass("block-person",true);
}

void Ui::render_friends()
{
    if(!document_)return;
    auto* list=kept_element("friends-list");if(!list)return;
    kept_element("friends-all")->SetClass("selected",!friends_online_only_ && !friends_blocked_);
    kept_element("friends-online")->SetClass("selected",friends_online_only_ && !friends_blocked_);
    kept_element("friends-blocked")->SetClass("selected",friends_blocked_);
    if(friends_blocked_){render_blocked();return;}
    Rml::ElementList options;kept_element("friends-sort-menu")->GetElementsByClassName(options,"friends-sort-option");
    for(auto* option:options)option->SetClass("selected",option->GetAttribute<int>("data-sort",-1)==friends_sort_);
    kept_element("friends-favorite-notices")->SetClass("on",friend_favorite_notices_);
    const auto empty=[&](const std::string& message) {
        auto element=document_->CreateElement("div");element->SetClass("friends-empty",true);element->AppendChild(document_->CreateTextNode(message));list->AppendChild(std::move(element));
    };
    if(!friends_snapshot_.available) {
        friends_order_.clear();friends_selection_.clear();
        if(friends_list_key_!="unavailable"){friends_list_key_="unavailable";list->SetInnerRML("");empty("Friends unavailable");}
        return;
    }
    const auto filter=fold(static_cast<Rml::ElementFormControlInput*>(kept_element("friends-search"))->GetValue());
    struct Shown {const session::LoginReply::Friend* buddy;std::string name,user,key;};
    std::vector<Shown> shown;
    for(const auto& item:friends_snapshot_.entries) {
        auto& detail=friend_details_[item.id];if(detail.name.empty())detail.name=session::inventory_uuid(item.id);
        const bool stranger=person_hidden(item.id);
        auto user=stranger ? std::string() : friend_username(item.id);auto name=stranger ? person_name(item.id,{}) : detail.name;
        if(friends_online_only_ && !item.online)continue;
        if(!filter.empty() && fold(name).find(filter)==std::string::npos && fold(user).find(filter)==std::string::npos)continue;
        auto key=fold(friends_sort_==2 && !user.empty() ? user : name);
        shown.push_back({&item,std::move(name),std::move(user),std::move(key)});
    }
    // Sections: Favorites, then Online and Offline (sorted online first; an offline favorite is listed first under Offline)
    // or Friends (sorted by name) when there are favorites.
    const auto section_of=[&](const Shown& e){const bool online=e.buddy->online;return is_favorite_friend(e.buddy->id) && (online || friends_sort_!=0) ? 0 : friends_sort_==0 ? (online ? 1 : 2) : 3;};
    std::stable_sort(shown.begin(),shown.end(),[&](const Shown& a,const Shown& b) {
        if(const int sa=section_of(a),sb=section_of(b);sa!=sb)return sa<sb;
        if(const bool fa=is_favorite_friend(a.buddy->id),fb=is_favorite_friend(b.buddy->id);fa!=fb)return fa;
        return a.key<b.key;
    });
    friends_order_.clear();for(const auto& entry:shown)friends_order_.push_back(entry.buddy->id);
    std::erase_if(friends_selection_,[&](const auto& id){return std::find(friends_order_.begin(),friends_order_.end(),id)==friends_order_.end();});
    // Rebuilt only when what the rows show changes; the selection and distances are updated on them otherwise.
    std::string key=std::to_string(friends_sort_)+(friends_online_only_ ? "o|" : "a|")+filter+'|';
    for(const auto& entry:shown) {
        const auto& b=*entry.buddy;
        key+=session::inventory_uuid(b.id)+'/'+entry.name+'/'+entry.user+'/'+(b.online ? '1' : '0')+(is_favorite_friend(b.id) ? '*' : '-')+std::to_string(b.rights_given)+std::to_string(b.rights_has)+'\n';
    }
    if(key==friends_list_key_){update_friend_rows();return;}
    friends_list_key_=key;
    const auto scroll=list->GetScrollTop();list->SetInnerRML("");
    const bool any_favorite=std::any_of(shown.begin(),shown.end(),[&](const Shown& e){return section_of(e)==0;});
    std::optional<int> section;
    for(const auto& entry:shown) {
        const auto& b=*entry.buddy;const auto id=session::inventory_uuid(b.id);
        if(const int at=section_of(entry);section!=at && (at!=3 || any_favorite)) {
            section=at;
            static constexpr const char* titles[]{"Favorites","Online","Offline","Friends"};
            auto heading=document_->CreateElement("div");heading->SetClass("friends-heading",true);
            heading->SetInnerRML(std::string(titles[at])+"<span class=\"friends-heading-count\">"+std::to_string(std::count_if(shown.begin(),shown.end(),[&](const Shown& e){return section_of(e)==at;}))+"</span>");
            list->AppendChild(std::move(heading));
        }
        auto row=document_->CreateElement("div");row->SetClass("friend-row",true);row->SetClass("offline",!b.online);row->SetAttribute("data-id",id);
        std::string rml="<div class=\"friend-picture\"><div class=\"friend-avatar-frame\"><img class=\"friend-avatar\" src=\""+encode(person_hidden(b.id) ? std::string("dm/avatar-fallback.png") : friend_details_[b.id].image)+"\"/></div><span class=\"friend-dot"+(b.online ? " online" : "")+"\"></span>"+
                        (is_favorite_friend(b.id) ? "<span class=\"friend-star\"><img src=\"inventory-icons/star.png\"/></span>" : "")+"</div>"
                        "<div class=\"friend-names\"><span class=\"friend-name\">"+encode(entry.name)+"</span><span class=\"friend-sub\"></span></div>"
                        "<div class=\"friend-hover\">";
        struct Act {const char* act;const char* icon;const char* title;};
        std::vector<Act> acts{{"profile","friends/person.png","View profile"},{"message","chat-bubble.png","Send message"}};
        if(b.online){acts.push_back({"offer","dm/teleport-offer.png","Offer teleport"});acts.push_back({"request","dm/teleport-request.png","Request teleport"});}
        acts.push_back({"more","inventory-icons/ellipsis.png","More"});
        for(const auto& act:acts)rml+=std::string("<button class=\"flat friend-act\" data-act=\"")+act.act+"\" title=\""+act.title+"\"><img src=\""+act.icon+"\"/></button>";
        rml+="</div><div class=\"friend-rights\">";
        for(const auto& right:rights)rml+=std::format("<button class=\"flat friend-right{}\" data-bit=\"{}\" title=\"{}\"><img src=\"{}\"/></button>",(b.rights_given & right.bit) ? " on" : "",right.bit,right.granted,right.icon);
        rml+="<span class=\"friend-rights-divider\"></span>";
        for(const auto& right:rights)if(right.received)rml+=std::format("<span class=\"friend-has{}\" title=\"{}\"><img src=\"{}\"/></span>",(b.rights_has & right.bit) ? " on" : "",right.received,right.icon);
        rml+="</div>";
        row->SetInnerRML(rml);
        for(const char* type:{"mousedown","click","dblclick"})row->AddEventListener(type,this);
        Rml::ElementList buttons;row->GetElementsByClassName(buttons,"friend-act");
        for(auto* button:buttons){button->SetAttribute("data-id",id);button->AddEventListener("click",this);}
        buttons.clear();row->GetElementsByClassName(buttons,"friend-right");
        for(auto* button:buttons){button->SetAttribute("data-id",id);button->AddEventListener("click",this);}
        list->AppendChild(std::move(row));
    }
    if(shown.empty())empty(!filter.empty() ? "No matching friends" : friends_online_only_ ? "No friends online" : "No friends");
    list->SetScrollTop(scroll);
    update_friend_rows();
}

// The selection, and each row's second line: the user name when it differs from the display name, and how far away
// the friend is when they are around.
void Ui::update_friend_rows()
{
    auto* list=kept_element("friends-list");if(!list)return;
    Rml::ElementList rows;list->GetElementsByClassName(rows,"friend-row");
    const bool nobody_near=rlv_held(rlv::Behaviour::shownearby);
    for(auto* row:rows) {
        const auto id=session::parse_uuid(row->GetAttribute<Rml::String>("data-id",""));if(!id)continue;
        if(friends_blocked_ && !row->IsClassSet("block-person"))continue;
        row->SetClass("selected",friends_selection_.contains(*id));
        std::string sub=friend_username(*id);
        const auto detail=friend_details_.find(*id);
        if(detail!=friend_details_.end() && fold(sub)==fold(detail->second.name))sub.clear();
        // How far away someone behind a stand-in is would tell which avatar they are.
        const bool stranger=person_hidden(*id);if(stranger)sub.clear();
        if(!stranger && !nobody_near)for(const auto& avatar:radar_avatars_)if(avatar.id==*id) {
            const auto distance=std::hypot(avatar.x-radar_origin_[0],avatar.y-radar_origin_[1],avatar.z-radar_origin_[2]);
            sub+=(sub.empty() ? "" : " \xC2\xB7 ")+std::to_string(int(std::lround(distance)))+" m";
            break;
        }
        Rml::ElementList parts;row->GetElementsByClassName(parts,"friend-sub");
        if(!parts.empty() && parts[0]->GetAttribute<Rml::String>("data-shown","\x01")!=sub) {
            parts[0]->SetAttribute("data-shown",sub);text(parts[0],sub);parts[0]->SetClass("gone",sub.empty());
        }
    }
}

void Ui::update_friends()
{
    const auto now=std::chrono::steady_clock::now();
    if(friends_adding_)update_friend_search();
    if(now<friends_refresh_ && (!friends_visible_ || !friends_dirty_))return;
    friends_refresh_=now+std::chrono::milliseconds(500);
    auto snapshot=session_->friends();
    if(snapshot.revision!=friends_snapshot_.revision || snapshot.available!=friends_snapshot_.available) {
        if(snapshot.available && !friends_snapshot_.available)friend_toasts_quiet_until_=now+std::chrono::seconds(15);
        note_friend_presence(friends_snapshot_,snapshot);
        friends_snapshot_=std::move(snapshot);friends_dirty_=true;direct_dirty_=true;
        const auto online=std::ranges::count_if(friends_snapshot_.entries,[](const auto& b){return b.online;});
        text("dock-friends-count",online>999 ? "999+" : std::to_string(online));kept_element("dock-friends-count")->SetClass("gone",online==0);
        auto* menu=kept_element("avatar-menu");
        if(!menu->IsClassSet("gone")) {
            const auto peer=session::parse_uuid(menu->GetAttribute<Rml::String>("data-avatar",""));
            auto* action=kept_element("avatar-add-friend");
            if(!peer || is_friend(*peer))action->SetAttribute("disabled","");
            else action->RemoveAttribute("disabled");
        }
    }
    if(!friends_visible_)return;
    auto names=session_->avatar_names();unsigned requested=0,assets_requested=0;
    for(const auto& buddy:friends_snapshot_.entries) {
        auto& detail=friend_details_[buddy.id];if(detail.name.empty())detail.name=session::inventory_uuid(buddy.id);
        if(names)if(auto name=names->get(buddy.id);name && !name->display.empty() && detail.name!=name->display){detail.name=name->display;friends_dirty_=true;}
        if(requested<4 && !detail.profile_received && (!detail.requested || now>=detail.profile_retry)) {
            detail.requested=session_->request_avatar_profile(buddy.id);if(detail.requested){detail.profile_retry=now+std::chrono::seconds(30);++requested;}
        }
        if(assets_requested<4 && detail.profile_image!=session::Uuid{} && !detail.portrait && !detail.portrait_set && assets_){detail.portrait=assets_.request_texture(detail.profile_image,{15,64,texture::Sampling::srgb_mips});++assets_requested;}
        if(detail.portrait && !detail.portrait_set)if(auto image=detail.portrait.snapshot();image.state==texture::State::ready && image.image) {
            const auto filename="friend-profile-"+session::inventory_uuid(buddy.id)+".png";renderer_.set_avatar_image(filename,image.image);detail.image=filename;detail.portrait_set=true;
            // Swapped in place: rebuilding the list for each arriving picture made it flicker.
            Rml::ElementList rows;kept_element("friends-list")->GetElementsByClassName(rows,"friend-row");
            const auto key=session::inventory_uuid(buddy.id);
            if(!person_hidden(buddy.id))for(auto* row:rows)if(row->GetAttribute<Rml::String>("data-id","")==key){Rml::ElementList pictures;row->GetElementsByClassName(pictures,"friend-avatar");for(auto* picture:pictures)picture->SetAttribute("src",filename);}
        }
    }
    // Names and pictures arrive a few at a time: the list is checked each refresh, and rebuilt only when they change it.
    friends_dirty_=false;render_friends();
}

// The resident search under Add: its results, as they come.
void Ui::update_friend_search()
{
    if(!session_ || !friends_search_query_)return;
    const auto search=session_->avatar_search();
    std::string key=search.query==*friends_search_query_ ? (search.done ? "d" : "w") : "x";
    if(search.query==*friends_search_query_)for(const auto& [id,name]:search.results)key+=session::inventory_uuid(id)+name+(is_friend(id) ? "*" : "")+';';
    if(key==friends_search_shown_)return;
    friends_search_shown_=key;
    auto* results=kept_element("friends-add-results");results->SetInnerRML("");
    const auto line=[&](const std::string& message){auto element=document_->CreateElement("div");element->SetClass("friends-empty",true);element->AppendChild(document_->CreateTextNode(message));results->AppendChild(std::move(element));};
    if(key=="x")return;
    if(!search.done){line("Searching...");return;}
    if(search.results.empty()){line("No one found");return;}
    const auto self=session_->hover_height().avatar;
    for(const auto& [id,name]:search.results) {
        auto button=document_->CreateElement("button");button->SetClassNames("flat friend-add-result");
        button->SetAttribute("data-id",session::inventory_uuid(id));button->SetAttribute("data-name",name);
        const bool known=is_friend(id) || id==self;
        button->SetInnerRML("<span>"+encode(name)+"</span>"+(known ? std::string("<span class=\"friend-add-known\">")+(id==self ? "You" : "Friend")+"</span>" : ""));
        if(known)button->SetAttribute("disabled","");
        button->AddEventListener("click",this);results->AppendChild(std::move(button));
    }
}

void Ui::select_friend(const session::Uuid& id)
{
    friends_selection_={id};friends_anchor_=id;update_friend_rows();
    Rml::ElementList rows;kept_element("friends-list")->GetElementsByClassName(rows,"friend-row");
    const auto key=session::inventory_uuid(id);
    for(auto* row:rows)if(row->GetAttribute<Rml::String>("data-id","")==key) {
        Rml::ScrollIntoViewOptions options;options.behavior=Rml::ScrollBehavior::Instant;
        options.vertical=Rml::ScrollAlignment::Nearest;options.horizontal=Rml::ScrollAlignment::Nearest;
        row->ScrollIntoView(options);break;
    }
}

bool Ui::friends_keyboard_active() const
{
    if(!friends_visible_ || !hud_visible() || teleport_error_document_ || friend_request_document_ || !document_)return false;
    auto* panel=kept_element("friends");
    if(!panel->IsClassSet("window-focused"))return false;
    auto* focused=context_->GetFocusElement();
    if(!focused || focused==document_ || focused==context_->GetRootElement() || focused->GetTagName()=="body")return true;
    // A text field takes the letters, and a slider or dropdown the arrows.
    if(focus_keys()!=FocusKeys::none)return false;
    for(auto* element=focused;element;element=element->GetParentNode())if(element==panel)return true;
    return false;
}

// Typing in the list jumps to the first friend whose display or user name starts with what was typed (a pause of a
// second starts again).
void Ui::friends_type_select(wchar_t character)
{
    const auto now=std::chrono::steady_clock::now();
    if(now-friends_prefix_time_>std::chrono::seconds(1) || friends_prefix_.size()>=64)friends_prefix_.clear();
    friends_prefix_time_=now;
    if(character>=0xd800 && character<=0xdfff)return;
    friends_prefix_+=character;
    std::string prefix;
    if(const int size=WideCharToMultiByte(CP_UTF8,0,friends_prefix_.data(),int(friends_prefix_.size()),nullptr,0,nullptr,nullptr);size>0) {
        prefix.resize(std::size_t(size));WideCharToMultiByte(CP_UTF8,0,friends_prefix_.data(),int(friends_prefix_.size()),prefix.data(),size,nullptr,nullptr);
    }
    prefix=fold(prefix);if(prefix.empty())return;
    for(const auto& id:friends_order_) {
        const auto detail=friend_details_.find(id);
        if(person_hidden(id))continue;
        if((detail!=friend_details_.end() && fold(detail->second.name).starts_with(prefix)) || fold(friend_username(id)).starts_with(prefix)){select_friend(id);return;}
    }
}

void Ui::friends_step(int step)
{
    if(friends_order_.empty())return;
    const auto at=std::find(friends_order_.begin(),friends_order_.end(),friends_anchor_);
    const auto index=at==friends_order_.end() ? (step>0 ? 0 : std::ptrdiff_t(friends_order_.size())-1) :
        std::clamp<std::ptrdiff_t>(std::distance(friends_order_.begin(),at)+step,0,std::ptrdiff_t(friends_order_.size())-1);
    select_friend(friends_order_[std::size_t(index)]);
}

void Ui::place_friends_menu(Rml::Element* menu,float x,float y)
{
    menu->SetClass("gone",false);context_->Update();
    auto* content=static_cast<UiWindow*>(kept_element("friends"))->Content();
    const auto origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content->GetBox().GetSize(Rml::BoxArea::Padding),menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    menu->SetProperty("left",std::to_string(std::clamp(x-origin.x,0.f,std::max(0.f,size.x-menu_size.x)))+"px");
    menu->SetProperty("top",std::to_string(std::clamp(y-origin.y,0.f,std::max(0.f,size.y-menu_size.y)))+"px");
}

// The menu for the selection: one friend gets everything, several the teleport offer (to those online).
void Ui::open_friend_menu(float x,float y)
{
    if(friends_selection_.empty())return;
    const bool single=friends_selection_.size()==1;
    const auto online=[&](const session::Uuid& id){return std::any_of(friends_snapshot_.entries.begin(),friends_snapshot_.entries.end(),[&](const auto& b){return b.id==id && b.online;});};
    const bool any_online=std::any_of(friends_selection_.begin(),friends_selection_.end(),online);
    text("friend-menu-message",single ? "Send Message" : "Start Group Chat");
    kept_element("friend-menu-profile")->SetClass("gone",!single);
    kept_element("friend-menu-offer")->SetClass("gone",!any_online);
    kept_element("friend-menu-request")->SetClass("gone",!single || !any_online);
    const auto buddy=std::find_if(friends_snapshot_.entries.begin(),friends_snapshot_.entries.end(),[&](const auto& b){return b.id==*friends_selection_.begin();});
    const bool rights_shown=single && buddy!=friends_snapshot_.entries.end();
    // Only a friend who lets us see them on the map, and only while they're online.
    kept_element("friend-menu-map")->SetClass("gone",!rights_shown || !buddy->online || !(buddy->rights_has & right_map));
    const bool all_favorite=std::all_of(friends_selection_.begin(),friends_selection_.end(),[&](const auto& id){return is_favorite_friend(id);});
    text("friend-menu-favorite",all_favorite ? "Remove from Favorites" : "Add to Favorites");
    kept_element("friend-menu-divider")->SetClass("gone",!rights_shown);
    for(const auto& right:rights){auto* item=kept_element("friend-menu-right-"+std::to_string(right.bit));item->SetClass("gone",!rights_shown);item->SetClass("on",rights_shown && (buddy->rights_given & right.bit));}
    kept_element("friend-menu-remove-divider")->SetClass("gone",!rights_shown);
    kept_element("friend-menu-remove")->SetClass("gone",!rights_shown);
    kept_element("friends-sort-menu")->SetClass("gone",true);
    place_friends_menu(kept_element("friend-menu"),x,y);
}

void Ui::grant_friend_right(const session::Uuid& peer,std::uint32_t bit,bool confirmed)
{
    const auto buddy=std::find_if(friends_snapshot_.entries.begin(),friends_snapshot_.entries.end(),[&](const auto& b){return b.id==peer;});
    if(buddy==friends_snapshot_.entries.end() || !session_)return;
    const bool on=!(buddy->rights_given & bit);
    auto rights=buddy->rights_given ^ bit;
    // The map goes with the online status, as in Second Life's own viewer.
    if(bit==right_online && !on)rights&=~right_map;
    if(bit==right_map && on)rights|=right_online;
    if(bit==right_modify && on && !confirmed) {
        friends_confirm_peer_=peer;friends_confirm_remove_=false;
        text("friends-confirm-text","Let "+listed_name(peer,friend_details_[peer].name)+" edit, delete or take any of your objects?");
        text("friends-confirm-grant","Allow");
        kept_element("friends-confirm")->SetClass("gone",false);return;
    }
    if(!session_->grant_friend_rights(peer,rights)){text("friends-status","That can't be changed right now");return;}
    text("friends-status","");friends_dirty_=true;friends_refresh_={};
}

bool Ui::friends_event(Rml::Event& event)
{
    auto* current=event.GetCurrentElement();if(!current || !document_)return false;
    const auto& id=current->GetId();const auto type=event.GetType();
    const auto peer_of=[](Rml::Element* element){return session::parse_uuid(element->GetAttribute<Rml::String>("data-id",""));};
    const auto name_of=[&](const session::Uuid& peer){return friend_details_[peer].name;};
    const auto hide_menus=[&]{kept_element("friend-menu")->SetClass("gone",true);kept_element("friends-sort-menu")->SetClass("gone",true);};
    // A press anywhere else in the window closes its menus.
    if(id=="friends" && type=="mousedown") {
        for(auto* element=event.GetTargetElement();element;element=element->GetParentNode())
            if(element->GetId()=="friend-menu" || element->GetId()=="friends-sort-menu" || element->GetId()=="friends-sort")return true;
        hide_menus();return true;
    }
    if(current->IsClassSet("friend-row")) {
        const auto peer=peer_of(current);if(!peer)return true;
        if(type=="mousedown") {
            if(event.GetParameter<int>("button",0)!=1)return true;
            if(!friends_selection_.contains(*peer)){friends_selection_={*peer};friends_anchor_=*peer;update_friend_rows();}
            open_friend_menu(event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f));
            hold_menu("friend-menu",event);event.StopPropagation();return true;
        }
        if(type=="click") {
            if(event.GetParameter<int>("button",0)!=0)return true;
            hide_menus();
            if(event.GetParameter<int>("ctrl_key",0)) {
                if(!friends_selection_.erase(*peer))friends_selection_.insert(*peer);
                friends_anchor_=*peer;
            } else if(event.GetParameter<int>("shift_key",0) && friends_anchor_!=session::Uuid{}) {
                const auto a=std::find(friends_order_.begin(),friends_order_.end(),friends_anchor_),b=std::find(friends_order_.begin(),friends_order_.end(),*peer);
                if(a==friends_order_.end() || b==friends_order_.end()){friends_selection_={*peer};friends_anchor_=*peer;}
                else {friends_selection_.clear();for(auto it=std::min(a,b);it<=std::max(a,b);++it)friends_selection_.insert(*it);}
            } else {friends_selection_={*peer};friends_anchor_=*peer;}
            update_friend_rows();return true;
        }
        if(type=="dblclick"){open_direct_message(*peer,name_of(*peer),true);return true;}
        return true;
    }
    // A friend's online or offline card opens a conversation with them, and goes.
    if(current->IsClassSet("friend-toast") && type=="click") {
        if(const auto peer=peer_of(current)) {
            open_direct_message(*peer,name_of(*peer),true);
            for(auto& toast:friend_toasts_)if(toast.id==*peer && !toast.leaving){toast.leaving=true;toast.until=std::chrono::steady_clock::now();}
        }
        return true;
    }
    if(current->IsClassSet("friend-act") && type=="click") {
        event.StopPropagation();
        const auto peer=peer_of(current);if(!peer)return true;
        const auto act=current->GetAttribute<Rml::String>("data-act","");
        if(act=="profile")open_profile(*peer,name_of(*peer));
        else if(act=="message")open_direct_message(*peer,name_of(*peer),true);
        else if(act=="offer" || act=="request") {
            const bool request=act=="request";
            const bool sent=send_teleport_invitation(*peer,request);
            text("friends-status",sent ? (request ? "Teleport request sent" : "Teleport offer sent") : invitation_error(*peer,request));
        } else if(act=="more") {
            if(!friends_selection_.contains(*peer)){friends_selection_={*peer};friends_anchor_=*peer;update_friend_rows();}
            const auto at=current->GetAbsoluteOffset(Rml::BoxArea::Border);const auto size=current->GetBox().GetSize(Rml::BoxArea::Border);
            open_friend_menu(at.x,at.y+size.y);
        }
        return true;
    }
    if(current->IsClassSet("friend-right") && type=="click") {
        event.StopPropagation();
        if(const auto peer=peer_of(current))grant_friend_right(*peer,std::uint32_t(current->GetAttribute<int>("data-bit",0)),false);
        return true;
    }
    if(id=="friends-confirm-grant" || id=="friends-confirm-cancel") {
        kept_element("friends-confirm")->SetClass("gone",true);
        if(id=="friends-confirm-grant" && friends_confirm_peer_!=session::Uuid{}) {
            if(!friends_confirm_remove_)grant_friend_right(friends_confirm_peer_,right_modify,true);
            else if(session_ && session_->remove_friend(friends_confirm_peer_)) {
                friends_selection_.erase(friends_confirm_peer_);text("friends-status","");friends_dirty_=true;friends_refresh_={};
            } else text("friends-status","That can't be changed right now");
        }
        friends_confirm_peer_={};friends_confirm_remove_=false;return true;
    }
    if(id=="friends-sort") {
        auto* menu=kept_element("friends-sort-menu");
        if(!menu->IsClassSet("gone")){menu->SetClass("gone",true);return true;}
        kept_element("friend-menu")->SetClass("gone",true);
        const auto at=current->GetAbsoluteOffset(Rml::BoxArea::Border);const auto size=current->GetBox().GetSize(Rml::BoxArea::Border);
        menu->SetClass("gone",false);context_->Update();
        place_friends_menu(menu,at.x+size.x-menu->GetBox().GetSize(Rml::BoxArea::Border).x,at.y+size.y+4.f);
        return true;
    }
    if(current->IsClassSet("friends-sort-option")) {
        friends_sort_=std::clamp(current->GetAttribute<int>("data-sort",0),0,2);UserPrefs::Save("friends.sort",friends_sort_);
        hide_menus();friends_dirty_=true;friends_refresh_={};render_friends();return true;
    }
    if(id=="friends-favorite-notices") {
        friend_favorite_notices_=!friend_favorite_notices_;current->SetClass("on",friend_favorite_notices_);
        if(!notifications_account_.empty())UserPrefs::SaveForAccount(notifications_account_,"friends.favorite_notices",friend_favorite_notices_);
        return true;
    }
    if(id=="friends-add") {
        friends_adding_=!friends_adding_;
        kept_element("friends-add-panel")->SetClass("gone",!friends_adding_);current->SetClass("active",friends_adding_);
        auto* input=static_cast<Rml::ElementFormControlInput*>(kept_element("friends-add-name"));
        if(friends_adding_)input->Focus();
        else {input->SetValue("");friends_search_query_.reset();friends_search_shown_.clear();kept_element("friends-add-results")->SetInnerRML("");}
        return true;
    }
    if(id=="friends-add-name" && type=="keydown") {
        const auto key=event.GetParameter<int>("key_identifier",0);
        if(key==Rml::Input::KI_ESCAPE){kept_element("friends-add")->Click();return true;}
        if(key!=Rml::Input::KI_RETURN)return true;
        auto name=static_cast<Rml::ElementFormControlInput*>(current)->GetValue();
        while(!name.empty() && name.back()==' ')name.pop_back();while(!name.empty() && name.front()==' ')name.erase(name.begin());
        friends_search_shown_.clear();
        auto* results=kept_element("friends-add-results");results->SetInnerRML("");
        const auto line=[&](const std::string& message){auto element=document_->CreateElement("div");element->SetClass("friends-empty",true);element->AppendChild(document_->CreateTextNode(message));results->AppendChild(std::move(element));};
        if(name.size()<3){friends_search_query_.reset();line("Type at least three letters");return true;}
        friends_search_query_=session_ ? session_->search_avatars(name) : std::nullopt;
        if(!friends_search_query_)line("Search is unavailable right now");else update_friend_search();
        return true;
    }
    if(current->IsClassSet("friend-add-result") && type=="click") {
        if(current->HasAttribute("disabled"))return true;
        if(const auto peer=peer_of(current))open_friend_request(*peer,current->GetAttribute<Rml::String>("data-name",""));
        return true;
    }
    if(id.starts_with("friend-menu-") && type=="click") {
        hide_menus();
        const std::vector<session::Uuid> selected(friends_selection_.begin(),friends_selection_.end());
        if(selected.empty())return true;
        if(id.starts_with("friend-menu-right-"))grant_friend_right(selected.front(),std::uint32_t(current->GetAttribute<int>("data-bit",0)),false);
        else if(id=="friend-menu-message" && selected.size()>1)start_conference(selected);
        else if(id=="friend-menu-message")open_direct_message(selected.front(),name_of(selected.front()),true);
        else if(id=="friend-menu-profile")open_profile(selected.front(),name_of(selected.front()));
        else if(id=="friend-menu-map")show_friend_on_map(selected.front(),name_of(selected.front()));
        else if(id=="friend-menu-favorite")set_favorite_friends(selected,!std::all_of(selected.begin(),selected.end(),[&](const auto& peer){return is_favorite_friend(peer);}));
        else if(id=="friend-menu-remove") {
            friends_confirm_peer_=selected.front();friends_confirm_remove_=true;
            const auto name=name_of(selected.front());
            text("friends-confirm-text","Remove "+(name.empty() ? std::string("this friend") : listed_name(selected.front(),name))+" from your friends?");
            text("friends-confirm-grant","Remove");
            kept_element("friends-confirm")->SetClass("gone",false);
        }
        else {
            const bool request=id=="friend-menu-request";unsigned sent=0;std::string error="Teleport invitation could not be sent";
            for(const auto& peer:selected) {
                const bool online=std::any_of(friends_snapshot_.entries.begin(),friends_snapshot_.entries.end(),[&](const auto& b){return b.id==peer && b.online;});
                if(!online)continue;
                if(send_teleport_invitation(peer,request))++sent;else error=invitation_error(peer,request);
                if(request)break;
            }
            text("friends-status",sent==0 ? error : request ? "Teleport request sent" : sent==1 ? "Teleport offer sent" : "Teleport offers sent");
        }
        return true;
    }
    if(id=="friends-all" || id=="friends-online" || id=="friends-blocked"){friends_blocked_=id=="friends-blocked";if(!friends_blocked_)friends_online_only_=id=="friends-online";friends_dirty_=true;friends_refresh_={};return true;}
    if(current->IsClassSet("block-unblock") && type=="click") {
        if(const auto peer=peer_of(current))if(!session_ || !session_->unblock(*peer,current->GetAttribute<Rml::String>("data-name","")))text("friends-status","That can't be changed right now");
        friends_dirty_=true;friends_refresh_={};direct_dirty_=true;return true;
    }
    if(id=="friends-search" && type=="change"){friends_dirty_=true;friends_refresh_={};return true;}
    return false;
}
}
