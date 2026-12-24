// Radar: the window opened from the dock listing the avatars around you by distance, with a VIP watch list
// (saved per account in UserPrefs), and the mini radar: two columns of names over the world, near (20 m or less)
// and further, VIPs and friends first, then closest to furthest, and a total under each. Its grip moves it
// (where it was left is remembered); the grip's right-click menu locks it in place. Only the grip takes the pointer.
// Positions come from the avatar nameplate anchors each frame; names from the session's name cache.
#include "ui.h"
#include "ui_elements.h"
#include "rlv.h"
#include "radar.h"
#include "camera.h"
#include "avatar_frame.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <format>
namespace prism {
namespace {
constexpr const char* vip_key="RadarVipNames";
constexpr const char* mini_key="RadarMini";
constexpr const char* mini_place_key="RadarMiniPlace"; // left and bottom, dp
constexpr const char* mini_locked_key="RadarMiniLocked";
constexpr std::size_t mini_limit=10; // per column

struct Entry {
    session::Uuid id{};
    std::string name;
    double meters=0;
    radar::Category category=radar::Category::distant;
    bool matched=true; // by the Radar window's search
    bool typing=false; // in local chat: the mini radar marks the line
};
std::string meters_text(double meters) {char text[24];std::snprintf(text,sizeof(text),meters<100?"%.1f m":"%.0f m",meters);return text;}
std::string mini_meters(double meters) {return std::to_string(int(std::lround(meters)))+"m";}
Rml::ElementFormControlInput* input(Rml::Element* element) {return dynamic_cast<Rml::ElementFormControlInput*>(element);}
const char* category_class(radar::Category c) {
    switch(c){case radar::Category::vip:return "vip";case radar::Category::friends:return "friends";case radar::Category::nearby:return "near";default:return "far";}
}
const char* category_title(radar::Category c) {
    switch(c){case radar::Category::vip:return "VIP";case radar::Category::friends:return "Friends";case radar::Category::nearby:return "Near";default:return "Far";}
}
}

void Ui::bind_radar(Rml::ElementDocument* document) {
    for(const char* id:{"dock-radar","radar-vip-toggle","radar-vip-add"})document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:{"radar-search","radar-vip-input","radar-mini-enabled"})document->GetElementById(id)->AddEventListener("change",this);
    document->GetElementById("radar")->AddEventListener("windowclose",this);
    for(const char* type:{"dragstart","drag","dragend","mousedown"})document->GetElementById("radar-mini-grip")->AddEventListener(type,this);
    document->GetElementById("radar-mini-lock")->AddEventListener("click",this);
    radar_mini_visible_=UserPrefs::Get(mini_key,false);
    radar_mini_locked_=UserPrefs::Get(mini_locked_key,false);
    document->GetElementById("radar-mini")->SetClass("locked",radar_mini_locked_);
    const float ratio=context_->GetDensityIndependentPixelRatio();
    const auto place=UserPrefs::Get(mini_place_key,std::array<float,2>{context_->GetDimensions().x/ratio-420.f,240.f});
    radar_mini_place_=place;
    auto* mini=document->GetElementById("radar-mini");
    mini->SetProperty("left",std::format("{:.0f}dp",std::max(0.f,place[0])));mini->SetProperty("bottom",std::format("{:.0f}dp",std::max(0.f,place[1])));
    radar_shown_.clear();radar_mini_shown_.clear();radar_vip_shown_=false;
}

void Ui::place_radar_mini(float left,float bottom) {
    auto* mini=kept_element("radar-mini");
    if(!mini || !context_)return;
    const float ratio=context_->GetDensityIndependentPixelRatio();
    const auto screen=context_->GetDimensions();
    const float width=std::max(mini->GetOffsetWidth(),360.f*ratio)/ratio,height=mini->GetOffsetHeight()/ratio;
    left=std::clamp(left,0.f,std::max(0.f,screen.x/ratio-width));
    bottom=std::clamp(bottom,0.f,std::max(0.f,screen.y/ratio-std::max(height,16.f)));
    radar_mini_place_={left,bottom};
    mini->SetProperty("left",std::format("{:.0f}dp",left));mini->SetProperty("bottom",std::format("{:.0f}dp",bottom));
}

void Ui::set_radar(std::span<const avatar::NameplateAnchor> anchors,const Camera& camera,const session::Uuid& self,std::span<const session::Uuid> typing) {
    meet_avatars(anchors,self); // whose names an object hides (RLV)
    radar_avatars_.clear();
    radar_yaw_=camera.yaw;radar_camera_={camera.position.x,-camera.position.z};
    if(!radar_visible_ && !radar_mini_visible_ && !friends_visible_ && !minimap_.open && !chat_nearby_shown() && !share_picker_open())return; // the Friends window shows how far friends are
    // The own avatar's anchor is the origin; the camera stands in until it exists.
    radar_origin_={camera.position.x,-camera.position.z,camera.position.y};
    for(const auto& anchor:anchors) {
        if(anchor.id==self){radar_origin_={anchor.position.x,anchor.position.y,anchor.position.z};continue;}
        radar_avatars_.push_back({anchor.id,anchor.position.x,anchor.position.y,anchor.position.z,anchor.first,anchor.last,std::ranges::find(typing,anchor.id)!=typing.end()});
    }
    // The Share picker lists who is nearby: looked at twice a second while it is open.
    if(static std::chrono::steady_clock::time_point next{};share_picker_open() && std::chrono::steady_clock::now()>=next){next=std::chrono::steady_clock::now()+std::chrono::milliseconds(500);render_share_picker();}
}

std::string Ui::radar_name(const RadarAvatar& avatar,std::string* username) const {
    if(person_hidden(avatar.id,false))return person_name(avatar.id,{});
    std::string display;
    if(auto names=session_?session_->avatar_names():std::shared_ptr<session::AvatarNames>{})
        if(auto resolved=names->get(avatar.id)){display=resolved->display;if(username)*username=resolved->username;}
    if(display.empty()) {
        display=avatar.first;
        if(!avatar.last.empty() && avatar.last!="Resident")display+=(display.empty()?"":" ")+avatar.last;
    }
    return display.empty()?std::string("(loading...)"):display;
}

void Ui::save_radar_vip() {
    if(radar_account_.empty())return;
    UserPrefs::SaveForAccount(radar_account_,vip_key,nlohmann::json(radar_vip_));
    radar_shown_.clear();radar_mini_shown_.clear();radar_vip_shown_=false;radar_refresh_={};
}

void Ui::update_radar() {
    if(!document_ || !session_)return;
    const auto agent=session_->hover_height().avatar;
    if(agent!=session::Uuid{}) {
        const auto account=session::inventory_uuid(agent);
        if(account!=radar_account_) {
            radar_account_=account;
            radar_vip_=UserPrefs::GetForAccount(account,vip_key,std::vector<std::string>{});
            radar_shown_.clear();radar_mini_shown_.clear();radar_vip_shown_=false;
        }
    }
    const auto now=std::chrono::steady_clock::now();
    if(now<radar_refresh_ || (!radar_visible_ && !radar_mini_visible_))return;
    radar_refresh_=now+std::chrono::milliseconds(500);
    render_radar();
}

void Ui::render_radar() {
    std::vector<Entry> entries;
    const bool nobody=rlv_held(rlv::Behaviour::shownearby); // the avatars stay known: the minimap goes on showing them
    if(!nobody)for(const auto& avatar:radar_avatars_) {
        const double dx=avatar.x-radar_origin_[0],dy=avatar.y-radar_origin_[1],dz=avatar.z-radar_origin_[2];
        Entry entry;entry.id=avatar.id;entry.meters=std::sqrt(dx*dx+dy*dy+dz*dz);entry.typing=avatar.typing;
        std::string username;
        entry.name=radar_name(avatar,&username);
        entry.matched=radar_query_.empty() || radar::matches_search(entry.name,username,radar_query_);
        // Being a VIP or a friend would give away who is behind a stand-in.
        const bool stranger=person_hidden(avatar.id,false);
        entry.category=radar::categorize(!stranger && radar::matches_vip(entry.name,username,radar_vip_),!stranger && is_friend(avatar.id),entry.meters);
        entries.push_back(std::move(entry));
    }
    // Whole metres in the ordering keeps rows from reshuffling under the pointer as people shift a little.
    std::sort(entries.begin(),entries.end(),[](const Entry& a,const Entry& b) {
        if(a.category!=b.category)return a.category<b.category;
        const double ma=std::floor(a.meters),mb=std::floor(b.meters);
        return ma!=mb?ma<mb:a.name<b.name;
    });
    const std::size_t total=nobody ? 0 : radar_avatars_.size();
    if(radar_visible_) {
        std::vector<const Entry*> shown;
        for(const auto& entry:entries)if(entry.matched)shown.push_back(&entry);
        text("radar-summary",radar_query_.empty()?std::to_string(total)+(total==1?" avatar nearby":" avatars nearby")
            :std::to_string(shown.size())+(shown.size()==1?" match / ":" matches / ")+std::to_string(total)+" nearby");
        auto* list=kept_element("radar-list");
        std::string signature;
        for(const auto* entry:shown)signature+=session::inventory_uuid(entry->id)+'|'+entry->name+'|'+category_class(entry->category)+'\n';
        if(signature!=radar_shown_) {
            radar_shown_=signature;
            const auto scroll=list->GetScrollTop();list->SetInnerRML("");
            bool have=false;radar::Category current=radar::Category::distant;
            for(const auto* entry:shown) {
                if(!have || entry->category!=current) {
                    have=true;current=entry->category;
                    std::size_t count=0;for(const auto* other:shown)if(other->category==current)++count;
                    auto heading=document_->CreateElement("div");heading->SetClass("radar-heading",true);heading->SetClass(category_class(current),true);
                    auto label=document_->CreateElement("span");label->AppendChild(document_->CreateTextNode(category_title(current)));heading->AppendChild(std::move(label));
                    auto number=document_->CreateElement("span");number->SetClass("count",true);number->AppendChild(document_->CreateTextNode(std::to_string(count)));heading->AppendChild(std::move(number));
                    list->AppendChild(std::move(heading));
                }
                auto row=document_->CreateElement("div");row->SetClass("radar-row",true);row->SetAttribute("data-id",session::inventory_uuid(entry->id));
                const bool stranger=person_hidden(entry->id,false);
                row->SetAttribute("data-name",entry->name);row->SetAttribute("title",stranger ? entry->name : entry->name+"\nDouble-click to message");
                auto name=document_->CreateElement("span");name->SetClass("radar-name",true);name->AppendChild(document_->CreateTextNode(entry->name));row->AppendChild(std::move(name));
                auto distance=document_->CreateElement("span");distance->SetClass("radar-distance",true);distance->AppendChild(document_->CreateTextNode(meters_text(entry->meters)));row->AppendChild(std::move(distance));
                auto star=document_->CreateElement("button");star->SetClassNames("flat radar-star");star->SetAttribute("data-id",session::inventory_uuid(entry->id));
                star->SetAttribute("data-name",entry->name);
                star->SetAttribute("title",entry->category==radar::Category::vip?"Remove from the VIP list":"Add to the VIP list");
                auto image=document_->CreateElement("img");image->SetAttribute("src",entry->category==radar::Category::vip?"inventory-icons/star-accent.png":"inventory-icons/star.png");star->AppendChild(std::move(image));
                star->AddEventListener("click",this);
                for(const char* type:{"dblclick","mousedown"})row->AddEventListener(type,this);
                if(!stranger)row->AppendChild(std::move(star));
                list->AppendChild(std::move(row));
            }
            if(shown.empty()) {
                auto empty=document_->CreateElement("div");empty->SetClass("radar-empty",true);
                empty->AppendChild(document_->CreateTextNode(total==0?"No avatars detected":"No avatars match this search"));list->AppendChild(std::move(empty));
            }
            list->SetScrollTop(scroll);
        } else {
            Rml::ElementList cells;list->GetElementsByClassName(cells,"radar-distance");
            for(std::size_t i=0;i<cells.size() && i<shown.size();++i)text(cells[i],meters_text(shown[i]->meters));
        }
        if(radar_vip_open_ && !radar_vip_shown_) {
            radar_vip_shown_=true;
            auto* vips=kept_element("radar-vip-list");vips->SetInnerRML("");
            for(std::size_t i=0;i<radar_vip_.size();++i) {
                auto row=document_->CreateElement("div");row->SetClass("radar-vip-row",true);
                auto label=document_->CreateElement("span");label->AppendChild(document_->CreateTextNode(radar_vip_[i]));row->AppendChild(std::move(label));
                auto remove=document_->CreateElement("button");remove->SetClassNames("flat radar-vip-remove");remove->SetAttribute("data-index",int(i));remove->SetAttribute("title","Remove");
                auto image=document_->CreateElement("img");image->SetAttribute("src","inventory-icons/x.png");remove->AppendChild(std::move(image));
                remove->AddEventListener("click",this);row->AppendChild(std::move(remove));
                vips->AppendChild(std::move(row));
            }
            if(radar_vip_.empty()) {auto empty=document_->CreateElement("div");empty->SetClass("radar-empty",true);empty->AppendChild(document_->CreateTextNode("No one yet"));vips->AppendChild(std::move(empty));}
        }
    }
    if(radar_mini_visible_) {
        // Everyone, whatever the Radar window's search: near and further, VIPs and friends first, each closest first.
        std::vector<const Entry*> closer_by,further;
        for(const auto& entry:entries)(entry.meters<=radar::near_meters?closer_by:further).push_back(&entry);
        const auto known=[](const Entry* e){return e->category==radar::Category::vip || e->category==radar::Category::friends;};
        const auto closer=[&](const Entry* a,const Entry* b){
            if(known(a)!=known(b))return known(a);
            const double ma=std::floor(a->meters),mb=std::floor(b->meters);return ma!=mb?ma<mb:a->name<b->name;
        };
        std::sort(closer_by.begin(),closer_by.end(),closer);std::sort(further.begin(),further.end(),closer);
        std::string signature;
        for(const auto* column:{&closer_by,&further}) {
            for(std::size_t i=0;i<column->size() && i<mini_limit;++i)signature+=(*column)[i]->name+'|'+category_class((*column)[i]->category)+'|'+mini_meters((*column)[i]->meters)+((*column)[i]->typing ? "|t\n" : "\n");
            signature+=std::to_string(column->size())+"/\n";
        }
        if(signature!=radar_mini_shown_) {
            radar_mini_shown_=signature;
            const auto fill=[&](const char* id,const std::vector<const Entry*>& column) {
                auto* element=kept_element(id);element->SetInnerRML("");
                // VIPs and friends on top, then the rest, each closest to furthest going down; the column's total last.
                for(std::size_t i=0;i<std::min(column.size(),mini_limit);++i) {
                    const auto* entry=column[i];
                    auto row=document_->CreateElement("div");row->SetClass("radar-mini-row",true);row->SetClass(category_class(entry->category),true);
                    auto name=document_->CreateElement("span");name->SetClass("radar-mini-name",true);name->AppendChild(document_->CreateTextNode(entry->name));row->AppendChild(std::move(name));
                    if(entry->typing){auto bubble=document_->CreateElement("img");bubble->SetClass("radar-mini-typing",true);bubble->SetAttribute("src","chat-bubble.png");row->AppendChild(std::move(bubble));}
                    auto distance=document_->CreateElement("span");distance->SetClass("radar-mini-distance",true);distance->AppendChild(document_->CreateTextNode(mini_meters(entry->meters)));row->AppendChild(std::move(distance));
                    element->AppendChild(std::move(row));
                }
                if(!column.empty()) {
                    auto total=document_->CreateElement("div");total->SetClassNames("radar-mini-row radar-mini-more");
                    total->AppendChild(document_->CreateTextNode("Total: "+std::to_string(column.size())));element->AppendChild(std::move(total));
                }
            };
            fill("radar-mini-near",closer_by);fill("radar-mini-far",further);
        }
    }
}

bool Ui::radar_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();
    const auto& id=element->GetId();
    const auto type=event.GetType();
    const auto refresh=[&]{radar_shown_.clear();radar_mini_shown_.clear();radar_refresh_={};};
    if(id=="dock-radar" && type=="click"){if(restore_window("radar"))return true;radar_visible_=!radar_visible_;refresh();apply_settings();return true;}
    if(id=="radar" && type=="windowclose"){radar_visible_=false;apply_settings();return true;}
    if(id=="radar-mini-grip") {
        const float ratio=context_->GetDensityIndependentPixelRatio();
        const float mx=event.GetParameter<float>("mouse_x",0.f)/ratio,my=event.GetParameter<float>("mouse_y",0.f)/ratio;
        if(type=="mousedown") {
            if(event.GetParameter<int>("button",0)==1) {
                auto* menu=kept_element("radar-mini-menu");
                text("radar-mini-lock",radar_mini_locked_ ? "Unlock Position" : "Lock Position");
                menu->SetClass("gone",false);context_->Update();
                const auto screen=context_->GetDimensions();const auto size=menu->GetBox().GetSize(Rml::BoxArea::Border);
                menu->SetProperty("left",std::format("{:.0f}px",std::clamp(mx*ratio,0.f,std::max(0.f,screen.x-size.x))));
                menu->SetProperty("top",std::format("{:.0f}px",std::clamp(my*ratio-size.y,0.f,std::max(0.f,screen.y-size.y))));
            }
            return true;
        }
        if(radar_mini_locked_)return true;
        auto& drag=radar_mini_drag_;
        if(type=="dragstart")drag={mx,my,radar_mini_place_[0],radar_mini_place_[1]};
        else if(type=="drag")place_radar_mini(drag[2]+mx-drag[0],drag[3]-(my-drag[1]));
        else if(type=="dragend")UserPrefs::Save(mini_place_key,radar_mini_place_);
        return true;
    }
    if(id=="radar-mini-lock" && type=="click") {
        radar_mini_locked_=!radar_mini_locked_;UserPrefs::Save(mini_locked_key,radar_mini_locked_);
        kept_element("radar-mini")->SetClass("locked",radar_mini_locked_);kept_element("radar-mini-menu")->SetClass("gone",true);
        return true;
    }
    if(id=="radar-mini-enabled" && type=="change") {
        radar_mini_visible_=element->HasAttribute("checked");UserPrefs::Save(mini_key,radar_mini_visible_);refresh();apply_settings();return true;
    }
    if(id=="radar-search" && type=="change"){
        const auto value=input(element)->GetValue();
        const auto first=value.find_first_not_of(" \t"),last=value.find_last_not_of(" \t");
        radar_query_=first==std::string::npos?std::string{}:value.substr(first,last-first+1);
        refresh();render_radar();return true;
    }
    if(id=="radar-vip-toggle" && type=="click"){
        radar_vip_open_=!radar_vip_open_;radar_vip_shown_=false;
        kept_element("radar-vip-editor")->SetClass("gone",!radar_vip_open_);element->SetClass("selected",radar_vip_open_);
        radar_refresh_={};return true;
    }
    if((id=="radar-vip-add" && type=="click") || (id=="radar-vip-input" && type=="change" && event.GetParameter("linebreak",false))) {
        auto* field=input(kept_element("radar-vip-input"));
        if(radar::add_term(radar_vip_,field->GetValue()))save_radar_vip();
        field->SetValue("");return true;
    }
    if(id=="radar-vip-input" || id=="radar-vip-add")return true;
    if(element->IsClassSet("radar-vip-remove") && type=="click") {
        const auto index=element->GetAttribute<int>("data-index",-1);
        if(index>=0 && std::size_t(index)<radar_vip_.size()){radar_vip_.erase(radar_vip_.begin()+index);save_radar_vip();}
        return true;
    }
    if(element->IsClassSet("radar-star") && type=="click") {
        const auto name=element->GetAttribute<Rml::String>("data-name","");
        const auto avatar=session::parse_uuid(element->GetAttribute<Rml::String>("data-id",""));
        if(!avatar || person_hidden(*avatar,false))return true;
        std::string username;
        if(auto names=session_?session_->avatar_names():std::shared_ptr<session::AvatarNames>{})if(auto resolved=names->get(*avatar))username=resolved->username;
        if(radar::matches_vip(name,username,radar_vip_)) {
            std::erase_if(radar_vip_,[&](const std::string& term){return radar::matches_vip(name,username,{term});});
        } else radar::add_term(radar_vip_,name);
        save_radar_vip();render_radar();event.StopPropagation();return true;
    }
    if(element->IsClassSet("radar-row") && type=="mousedown") {
        // A right press opens their nameplate's menu, held and released on an option as on a nameplate.
        if(event.GetParameter<int>("button",0)!=1)return true;
        const float x=event.GetParameter<float>("mouse_x",0.f),y=event.GetParameter<float>("mouse_y",0.f);
        open_avatar_menu(element->GetAttribute<Rml::String>("data-id",""),element->GetAttribute<Rml::String>("data-name",""),x,y);
        kept_element("avatar-menu")->SetAttribute("data-pinned","1");avatar_menu_held_=true;avatar_menu_press_={x,y};
        event.StopPropagation();return true;
    }
    if(element->IsClassSet("radar-row") && type=="dblclick") {
        if(auto avatar=session::parse_uuid(element->GetAttribute<Rml::String>("data-id",""));avatar && !person_hidden(*avatar,false))
            open_direct_message(*avatar,element->GetAttribute<Rml::String>("data-name",""),true);
        return true;
    }
    return false;
}
}
