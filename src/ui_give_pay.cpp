#include "ui.h"
#include "ui_elements.h"
#include "rlv_chat.h"
#include "session_gate.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <cctype>
// Giving and paying from a DM window, as Second Life does: inventory dropped on the window is offered to the person after an
// "are you sure", and the "..." menu's Pay opens the pay window (ui_object_commerce.cpp) for them. What happens shows in the
// conversation as notices: the offer, and the transaction and the person's answer when they come back.
namespace prism {
namespace {
constexpr std::uint32_t permission_transfer=0x2000,permission_copy=0x8000;
}

void Ui::add_direct_notice(const session::Uuid& peer,const std::string& text) {
    const auto it=direct_messages_.find(peer);
    if(it==direct_messages_.end() || text.empty())return;
    auto& conversation=it->second;
    conversation.notices.insert(conversation.messages.size());
    conversation.messages.emplace_back(false,text);
    direct_dirty_=true;
}

bool Ui::send_teleport_invitation(const session::Uuid& peer,bool request) {
    if(!session_ || !session_->send_teleport_offer(peer,request))return false;
    add_direct_notice(peer,request ? "You asked to teleport to them." : "You offered them a teleport.");
    return true;
}

// Inventory dragged from the inventory window over a DM window: it can be dropped there to be offered to the person.
bool Ui::direct_drop_event(Rml::Event& event,const session::Uuid& peer,DirectConversation& conversation) {
    if(inventory_drag_.empty())return false;
    const auto type=event.GetType();
    auto* window=conversation.window;auto* ghost=inventory_drag_ghost();
    if(type=="dragover"){window->SetClass("dm-drop-target",true);ghost->SetClass("can-drop",true);ghost->SetClass("no-drop",false);return true;}
    if(type=="dragout") {
        // Leaving a control inside the window is not leaving the window.
        if(event.GetTargetElement()==window){window->SetClass("dm-drop-target",false);ghost->SetClass("can-drop",false);}
        return true;
    }
    window->SetClass("dm-drop-target",false);
    auto* status=window->GetElementById("dm-live-status"+window->GetId().substr(std::string_view("dm-live").size()));
    const std::vector<std::string> ids(inventory_drag_.begin(),inventory_drag_.end());
    clear_inventory_drag();
    event.StopPropagation();
    text(status,offer_inventory(peer,conversation.name,ids));
    return true;
}


// Inventory offered to a person: what can be given goes after an "are you sure"; the first reason something can't is returned.
// A folder goes whole, with everything below it (links left out), as Second Life gives folders.
std::string Ui::offer_inventory(const session::Uuid& peer,std::string who,const std::vector<std::string>& ids) {
    if(rlv_ && !rlv_->allowed(rlv::Behaviour::share,peer))return std::string(session::gate_refusal);
    struct Gift {std::vector<std::pair<std::int8_t,session::Uuid>> entries;std::string name;unsigned no_copy=0;};
    std::vector<Gift> gifts;std::string refused;unsigned total=0;
    const auto agent=session_ ? session_->hover_height().avatar : session::Uuid{};
    const auto refuse=[&](std::string why){if(refused.empty())refused=std::move(why);};
    // Why an item can't be given, or empty; no_copy counts what leaves the inventory.
    const auto check=[&](const session::InventoryItem& item,std::optional<session::TaskItem>& task) -> std::string {
        task=build::task_item(item);
        if(!task || task->type<0)return item.name+" can't be given.";
        if(task->owner!=agent && task->owner!=session::Uuid{})return item.name+" is not yours to give.";
        if(!(task->owner_mask&permission_transfer))return item.name+" is not transferable.";
        if(attached_items_.contains(item.id) || worn_clothing_.contains(item.id))return item.name+" is being worn.";
        if(!may_let_go(item.id))return std::string(session::gate_refusal);
        return {};
    };
    for(const auto& id:ids) {
        if(!inventory_model_)break;
        if(const auto tree=inventory_model_->folder_record(id) ? inventory_model_->give_tree(id) : std::nullopt) {
            const auto name=inventory_model_->name(id).value_or("Folder");
            if(!tree->complete){refuse(name+" is still loading. Try again in a moment.");continue;}
            if(tree->folders.size()+tree->items.size()+1>42){refuse(name+" holds too many things to give at once.");continue;}
            if(tree->items.empty()){refuse(name+" has nothing in it to give.");continue;}
            const auto folder=session::parse_uuid(id);if(!folder){refuse(name+" can't be given.");continue;}
            Gift gift;gift.name=name;gift.entries.push_back({8,*folder});
            for(const auto& sub:tree->folders)if(const auto u=session::parse_uuid(sub))gift.entries.push_back({8,*u});
            std::string why;
            for(const auto& item:tree->items) {
                std::optional<session::TaskItem> task;why=check(item,task);if(!why.empty())break;
                gift.entries.push_back({task->type,task->id});gift.no_copy+=!(task->owner_mask&permission_copy);
            }
            if(!why.empty()){refuse(why);continue;}
            total+=unsigned(tree->items.size());gifts.push_back(std::move(gift));continue;
        }
        // A link gives what it points to, as in the reference viewer.
        const auto item=inventory_model_->resolve_item(id);
        if(!item){refuse("That can't be given.");continue;}
        std::optional<session::TaskItem> task;
        if(auto why=check(*item,task);!why.empty()){refuse(std::move(why));continue;}
        if(gifts.size()<42){Gift gift;gift.name=item->name;gift.entries.push_back({task->type,task->id});gift.no_copy=!(task->owner_mask&permission_copy);gifts.push_back(std::move(gift));++total;}
    }
    if(gifts.empty())return refused;
    if(who.empty())who=session::inventory_uuid(peer);
    who=listed_name(peer,who);
    std::string message=gifts.size()==1 ? "Give "+gifts.front().name+" to "+who+"?" : "Give "+std::to_string(gifts.size())+" items to "+who+"?";
    if(std::any_of(gifts.begin(),gifts.end(),[](const Gift& g){return g.no_copy>0;}))message+=" No-copy items leave your inventory when taken.";
    confirm_action("Give inventory",message,"Give",[this,peer,gifts] {
        unsigned sent=0;
        for(const auto& gift:gifts)if(session_ && session_->give_inventory(peer,gift.entries,gift.name)){++sent;add_direct_notice(peer,"You offered "+gift.name+".");}
        if(sent<gifts.size())add_direct_notice(peer,sent ? "Some items could not be offered." : "The offer could not be sent.");
    });
    return refused;
}

// Share (the inventory's right-click menu): people nearby, nearest first, then friends, online first; a search narrows both.
void Ui::bind_share_picker(Rml::ElementDocument* document) {
    document->GetElementById("share-picker")->AddEventListener("windowclose",this);
    document->GetElementById("share-search")->AddEventListener("change",this);
    document->GetElementById("share-list")->AddEventListener("click",this);
}

void Ui::open_share_picker(std::vector<std::string> ids) {
    if(ids.empty() || !document_)return;
    if(rlv_held(rlv::Behaviour::showinv)){refuse_rlv("Share");return;}
    close_share_picker();share_items_=std::move(ids);
    std::string what=share_items_.size()==1 ? std::string{} : std::to_string(share_items_.size())+" items";
    if(what.empty() && inventory_model_)what=inventory_model_->name(share_items_.front()).value_or(std::string{});
    auto* window=static_cast<UiWindow*>(kept_element("share-picker"));
    window->SetAttribute("title",what.empty() ? std::string("Share") : "Share "+what);
    static_cast<Rml::ElementFormControlInput*>(kept_element("share-search"))->SetValue("");
    render_share_picker();
    window->SetOpen(true);window->Focus();kept_element("share-search")->Focus();
}

void Ui::open_person_picker(const std::string& title,std::function<void(const session::Uuid&,const std::string&)> picked) {
    if(!document_)return;
    close_share_picker();share_pick_=std::move(picked);
    auto* window=static_cast<UiWindow*>(kept_element("share-picker"));window->SetAttribute("title",title);
    static_cast<Rml::ElementFormControlInput*>(kept_element("share-search"))->SetValue("");
    render_share_picker();
    window->SetOpen(true);window->Focus();kept_element("share-search")->Focus();
}

void Ui::render_share_picker() {
    if(!share_picker_open() || !document_)return;
    const auto fold=[](std::string text){for(auto& c:text)c=char(std::tolower(static_cast<unsigned char>(c)));return text;};
    const auto query=fold(static_cast<Rml::ElementFormControlInput*>(kept_element("share-search"))->GetValue());
    struct Person {session::Uuid id;std::string name,username;bool online=true;};
    std::vector<Person> nearby,friends;std::set<session::Uuid> seen;
    const auto self=session_ ? session_->hover_height().avatar : session::Uuid{};
    const auto matches=[&](const Person& p){return query.empty() || fold(p.name).find(query)!=std::string::npos || fold(p.username).find(query)!=std::string::npos;};
    {
        std::vector<std::pair<float,const RadarAvatar*>> close;
        if(!rlv_held(rlv::Behaviour::shownearby))for(const auto& other:radar_avatars_)if(other.id!=self)
            close.emplace_back(std::hypot(other.x-radar_origin_[0],other.y-radar_origin_[1],other.z-radar_origin_[2]),&other);
        std::sort(close.begin(),close.end(),[](const auto& a,const auto& b){return a.first<b.first;});
        for(const auto& [distance,other]:close) {
            Person p{other->id};p.name=radar_name(*other,&p.username);
            if(seen.insert(p.id).second && matches(p))nearby.push_back(std::move(p));
        }
    }
    if(session_) {
        auto names=session_->avatar_names();
        for(const auto& entry:session_->friends().entries) {
            if(entry.id==self || seen.contains(entry.id))continue;
            Person p{entry.id};p.online=entry.online;
            if(names)if(const auto found=names->get(entry.id)){p.name=found->display.empty() ? found->username : found->display;p.username=found->username;}
            if(person_hidden(p.id)){p.name=person_name(p.id,p.name);p.username.clear();}
            if(p.name.empty())p.name="(loading...)";
            if(seen.insert(p.id).second && matches(p))friends.push_back(std::move(p));
        }
        std::stable_sort(friends.begin(),friends.end(),[&](const Person& a,const Person& b){
            if(a.online!=b.online)return a.online;
            return fold(a.name)<fold(b.name);
        });
    }
    // Rebuilt only when what it shows changes (it is looked at every frame while open).
    std::string key=query+"|";
    for(const auto* list:{&nearby,&friends}) {key+="#";for(const auto& p:*list)key+=session::inventory_uuid(p.id)+p.name+(p.online?"1":"0");}
    if(key==share_shown_)return;
    share_shown_=std::move(key);
    auto* list=kept_element("share-list");
    while(list->GetNumChildren())list->RemoveChild(list->GetFirstChild());
    const auto heading=[&](const char* label){auto element=document_->CreateElement("div");element->SetClass("share-heading",true);element->AppendChild(document_->CreateTextNode(label));list->AppendChild(std::move(element));};
    const auto row=[&](const Person& p) {
        auto button=document_->CreateElement("button");button->SetClass("flat",true);button->SetClass("share-person",true);button->SetClass("offline",!p.online);
        button->SetAttribute("data-id",session::inventory_uuid(p.id));button->SetAttribute("data-name",p.name);
        auto name=document_->CreateElement("span");name->AppendChild(document_->CreateTextNode(p.name));button->AppendChild(std::move(name));
        if(!p.username.empty() && fold(p.username)!=fold(p.name)) {auto sub=document_->CreateElement("span");sub->SetClass("share-sub",true);sub->AppendChild(document_->CreateTextNode(p.username));button->AppendChild(std::move(sub));}
        list->AppendChild(std::move(button));
    };
    if(!nearby.empty()){heading("Nearby");for(const auto& p:nearby)row(p);}
    if(!friends.empty()){heading("Friends");for(const auto& p:friends)row(p);}
    if(nearby.empty() && friends.empty()) {
        auto empty=document_->CreateElement("div");empty->SetClass("share-empty",true);
        empty->AppendChild(document_->CreateTextNode(query.empty() ? "No one nearby or on your friends list" : "No one matches"));list->AppendChild(std::move(empty));
    }
}

bool Ui::share_picker_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();
    if(id=="share-picker") {if(event.GetType()=="windowclose")close_share_picker();return true;}
    if(id=="share-search"){render_share_picker();return true;}
    if(id!="share-list" || event.GetType()!="click")return false;
    Rml::Element* person=event.GetTargetElement();
    while(person && person!=event.GetCurrentElement() && !person->IsClassSet("share-person"))person=person->GetParentNode();
    if(!person || person==event.GetCurrentElement())return true;
    const auto peer=session::parse_uuid(person->GetAttribute<Rml::String>("data-id",""));
    if(!peer || !share_picker_open())return true;
    const auto items=share_items_;const auto who=person->GetAttribute<Rml::String>("data-name","");
    const auto picked=std::move(share_pick_);close_share_picker();
    static_cast<UiWindow*>(kept_element("share-picker"))->SetOpen(false);
    if(picked){picked(*peer,who);return true;}
    if(const auto refused=offer_inventory(*peer,who,items);!refused.empty() && !static_cast<UiWindow*>(kept_element("object-delete"))->IsOpen())
        confirm_action("Give inventory",refused,"OK",[]{});
    return true;
}
}
