// Teleport History (World menu): every place the agent arrived at, by teleport or at login, newest first in sections
// by how long ago (teleport_history.h). Double-click a place to go back to it; its menu teleports, shows the place,
// copies its SLurl or takes it out of the history. Kept per account in the user's preferences.
#include "ui.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <cctype>
#include <cmath>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr const char* history_key="PrismTeleportHistory";
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
std::string lower(std::string_view text) {std::string out(text);for(auto& c:out)c=char(std::tolower(static_cast<unsigned char>(c)));return out;}
std::int64_t unix_now() {return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
}

void Ui::bind_teleport_history(Rml::ElementDocument* document) {
    document->GetElementById("menu-teleport-history")->AddEventListener("click",this);
    document->GetElementById("teleport-history")->AddEventListener("windowclose",this);
    auto* search=document->GetElementById("th-search");search->AddEventListener("change",this);
    for(const char* id:{"th-menu-teleport","th-menu-view","th-menu-map","th-menu-copy","th-menu-remove"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("th-list")->AddEventListener("scroll",this);
}

void Ui::save_teleport_history() {
    auto& h=teleport_history_;
    if(!h.account.empty())UserPrefs::SaveForAccount(h.account,history_key,history::to_json(h.places));
}

void Ui::render_teleport_history() {
    auto& h=teleport_history_;
    if(!document_ || !h.open)return;
    const auto now=unix_now();h.rendered=now;
    const auto filter=lower(h.filter);
    std::array<std::string,history::section_count> sections;std::array<unsigned,history::section_count> counts{};
    for(int i=int(h.places.size())-1;i>=0;--i) {
        const auto& place=h.places[std::size_t(i)];
        if(!filter.empty() && lower(place.title).find(filter)==std::string::npos)continue;
        const auto section=history::section(place.time,now);++counts[section];
        const auto time=history::time_of_day(place.time,now);
        sections[section]+="<div class=\"th-row"+std::string(i==h.selected ? " selected" : "")+"\" data-index=\""+std::to_string(i)+"\" title=\""+encode(place.title)+"\">"
            "<img src=\"inventory-icons/prism/Inv_Landmark.png\"/><span class=\"th-title\">"+encode(place.title)+"</span>"+
            (time.empty() ? std::string() : "<span class=\"th-time\">"+time+"</span>")+
            "<button class=\"th-info flat\" data-index=\""+std::to_string(i)+"\" title=\"About this place\">i</button></div>";
    }
    std::string rml;
    for(unsigned s=0;s<history::section_count;++s) {
        if(!counts[s])continue;
        const bool closed=!filter.empty() ? false : h.collapsed.contains(s);
        rml+="<div class=\"th-section\"><button class=\"th-group flat"+std::string(closed ? " closed" : "")+"\" data-section=\""+std::to_string(s)+"\">"
             "<img src=\"inventory-icons/chevron-"+(closed ? "right" : "down")+".png\"/><span>"+history::section_names[s]+"</span></button>"+
             (closed ? std::string() : "<div class=\"th-rows\">"+sections[s]+"</div>")+"</div>";
    }
    auto* list=kept_element("th-list");const auto scroll=list->GetScrollTop();
    list->SetInnerRML(rml);list->SetScrollTop(scroll);
    Rml::ElementList elements;
    list->GetElementsByClassName(elements,"th-group");for(auto* e:elements)e->AddEventListener("click",this);
    elements.clear();list->GetElementsByClassName(elements,"th-row");
    for(auto* e:elements)for(const char* type:{"click","dblclick","mousedown"})e->AddEventListener(type,this);
    elements.clear();list->GetElementsByClassName(elements,"th-info");for(auto* e:elements)e->AddEventListener("click",this);
    const bool any=std::any_of(counts.begin(),counts.end(),[](unsigned c){return c>0;});
    text("th-empty",any ? std::string() : h.places.empty() ? std::string("Teleport history is empty.") : std::string("No places match."));
    kept_element("th-empty")->SetClass("gone",any);
    text("th-status",h.status);
}

void Ui::open_teleport_history() {
    auto& h=teleport_history_;
    if(place_hidden()){refuse_rlv("Teleport History");return;}
    h.open=true;h.status.clear();
    auto* window=static_cast<UiWindow*>(kept_element("teleport-history"));
    window->SetOpen(true);window->Activate();
    render_teleport_history();
}

void Ui::teleport_from_history(int index) {
    auto& h=teleport_history_;
    if(index<0 || std::size_t(index)>=h.places.size() || !session_)return;
    const auto error=session_->teleport(history::slurl(h.places[std::size_t(index)]));
    h.status=error;render_teleport_history();
}

// Arrivals: after a teleport that went somewhere, and at login. The place is taken once the agent has a position
// and the simulator has named the parcel (or a few seconds have passed without a name).
void Ui::update_teleport_history() {
    auto& h=teleport_history_;
    const auto now=Clock::now();
    const auto agent=session_ ? session_->hover_height().avatar : session::Uuid{};
    const auto account=agent==session::Uuid{} ? std::string{} : session::inventory_uuid(agent);
    if(account!=h.account) {
        h.account=account;h.places.clear();h.selected=-1;h.arrival.reset();h.was_teleporting=false;
        if(!account.empty()) {
            try {h.places=history::from_json(UserPrefs::GetForAccount(account,history_key,nlohmann::json::array()));} catch(const nlohmann::json::exception&) {}
            h.arrival=now;h.arrival_teleport=false;
        }
        render_teleport_history();
    }
    if(account.empty() || !session_)return;
    const bool teleporting=session_->teleporting();
    if(teleporting && !h.was_teleporting){h.before_region=region_name_;h.before_position=region_position_;h.arrival.reset();}
    if(!teleporting && h.was_teleporting){h.arrival=now;h.arrival_teleport=true;}
    h.was_teleporting=teleporting;
    if(place_hidden())h.arrival.reset(); // the history would tell afterwards where they were (RLV)
    if(h.arrival && !teleporting && !region_name_.empty() && region_position_ && now-*h.arrival>=std::chrono::seconds(1)) {
        const auto parcel=session_->parcel_name();
        if(!parcel.empty() || now-*h.arrival>=std::chrono::seconds(5)) {
            const auto& p=*region_position_;
            // A teleport that failed leaves the agent where it was: nothing to add.
            const bool moved=!h.arrival_teleport || region_name_!=h.before_region || !h.before_position ||
                std::hypot(p[0]-(*h.before_position)[0],p[1]-(*h.before_position)[1],p[2]-(*h.before_position)[2])>=5.f;
            h.arrival.reset();
            if(moved) {
                history::Place place;place.region=region_name_;place.title=parcel.empty() ? region_name_ : parcel+", "+region_name_;
                place.x=p[0];place.y=p[1];place.z=p[2];place.time=unix_now();
                history::add(h.places,std::move(place));h.selected=-1;
                save_teleport_history();render_teleport_history();
            }
        }
    }
    // "Today" moves on at midnight: redraw now and then while the window shows.
    if(h.open && unix_now()-h.rendered>=60)render_teleport_history();
}

bool Ui::teleport_history_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    auto& h=teleport_history_;
    if(id=="menu-teleport-history") {if(type=="click"){kept_element("menu-world-popup")->SetClass("gone",true);open_teleport_history();}return true;}
    if(id=="teleport-history") {if(type=="windowclose"){h.open=false;kept_element("th-menu")->SetClass("gone",true);}return type=="windowclose";}
    if(id=="th-search") {if(type=="change"){h.filter=static_cast<Rml::ElementFormControlInput*>(current)->GetValue();render_teleport_history();}return true;}
    if(id=="th-list" && type=="scroll"){kept_element("th-menu")->SetClass("gone",true);return true;}
    if(current->IsClassSet("th-group")) {
        if(type=="click") {const auto s=unsigned(current->GetAttribute<int>("data-section",0));if(!h.collapsed.erase(s))h.collapsed.insert(s);render_teleport_history();}
        return true;
    }
    if(current->IsClassSet("th-info")) {
        if(type=="click") {
            const auto index=current->GetAttribute<int>("data-index",-1);
            if(index>=0 && std::size_t(index)<h.places.size())open_place_info(history::slurl(h.places[std::size_t(index)]));
            event.StopPropagation();
        }
        return true;
    }
    if(current->IsClassSet("th-row")) {
        const auto index=current->GetAttribute<int>("data-index",-1);
        const int button=event.GetParameter<int>("button",0);
        if(type=="dblclick" && button==0){teleport_from_history(index);return true;}
        if(type=="click" && button==0 && index!=h.selected){h.selected=index;kept_element("th-menu")->SetClass("gone",true);render_teleport_history();return true;}
        if(type=="mousedown" && button==1) {
            h.selected=index;h.menu_index=index;render_teleport_history();
            auto* menu=kept_element("th-menu");menu->SetClass("gone",false);context_->Update();
            auto* content=static_cast<UiWindow*>(kept_element("teleport-history"))->Content();
            const auto origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content->GetBox().GetSize(Rml::BoxArea::Padding),menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
            const auto x=std::clamp(float(event.GetParameter<int>("mouse_x",0))-origin.x,0.f,std::max(0.f,size.x-menu_size.x));
            const auto y=std::clamp(float(event.GetParameter<int>("mouse_y",0))-origin.y,0.f,std::max(0.f,size.y-menu_size.y));
            menu->SetProperty("left",std::to_string(x)+"px");menu->SetProperty("top",std::to_string(y)+"px");
            hold_menu("th-menu",event);
        }
        return true;
    }
    if(id.starts_with("th-menu-") && type=="click") {
        kept_element("th-menu")->SetClass("gone",true);
        const auto index=h.menu_index;
        if(index<0 || std::size_t(index)>=h.places.size())return true;
        const auto& place=h.places[std::size_t(index)];
        if(id=="th-menu-teleport")teleport_from_history(index);
        else if(id=="th-menu-view")open_place_info(history::slurl(place));
        else if(id=="th-menu-map")find_on_world_map(place.region,std::array<float,3>{place.x,place.y,place.z});
        else if(id=="th-menu-copy"){Rml::GetSystemInterface()->SetClipboardText(history::slurl(place));h.status="SLurl copied.";render_teleport_history();}
        else if(id=="th-menu-remove"){h.places.erase(h.places.begin()+index);h.selected=h.menu_index=-1;save_teleport_history();render_teleport_history();}
        return true;
    }
    return false;
}
}
