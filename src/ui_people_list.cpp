// Lists of people beside a conversation: those nearby, in the Chat History window, and those in a group chat
// (ui_group_chat.cpp). A row is a name and a voice mark (the nameplate's dot and waves, ui_voice.cpp), and does what the
// person's nameplate does: a right press opens its menu. A click opens their profile, as on a name in chat.
#include "ui.h"
#include "ui_elements.h"
#include "rlv.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
namespace prism {
namespace {
void set_opacity(Rml::Element* element,float value) {
    const int step=int(std::lround(std::clamp(value,0.f,1.f)*20.f));
    if(element->GetAttribute<int>("data-opacity",-1)==step)return;
    element->SetAttribute("data-opacity",step);element->SetProperty("opacity",std::to_string(float(step)/20.f));
}
std::string fold(std::string text) {
    std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return c<128 ? char(std::tolower(c)) : char(c);});
    return text;
}
}

// Made again only when who is in it, or how a name is shown, changes: any change of rows lays out their window.
void Ui::fill_people(Rml::Element* list,PeopleList& people,const std::vector<PeopleList::Person>& entries) {
    std::string signature="x";std::vector<std::string> keys;keys.reserve(entries.size());std::set<std::string> wanted;
    for(const auto& person:entries) {
        keys.push_back(session::inventory_uuid(person.id)+(person.moderator ? "m" : "-")+(is_friend(person.id) ? "f" : "-")+(person_hidden(person.id,false) ? "h" : "-")+person.name);
        signature+=keys.back()+"\n";
    }
    if(signature==people.shown)return;
    people.shown=std::move(signature);people.marks.clear();wanted.insert(keys.begin(),keys.end());
    const auto scroll=list->GetScrollTop();
    // Rows that say the same stay: someone coming or going in a group of hundreds makes or drops one.
    for(int i=list->GetNumChildren()-1;i>=0;--i)if(auto* child=list->GetChild(i);!wanted.contains(child->GetAttribute<Rml::String>("data-key","")))list->RemoveChild(child);
    for(std::size_t i=0;i<entries.size();++i) {
        const auto& person=entries[i];auto* place=int(i)<list->GetNumChildren() ? list->GetChild(int(i)) : nullptr;
        if(place && place->GetAttribute<Rml::String>("data-key","")==keys[i]){people.marks.emplace_back(person.id,place->GetLastChild()->GetObserverPtr());continue;}
        auto row=document_->CreateElement("div");row->SetClass("person-row",true);row->SetAttribute("data-key",keys[i]);
        row->SetClass("friend",is_friend(person.id) && !person_hidden(person.id,false));row->SetClass("moderator",person.moderator);
        row->SetAttribute("data-id",session::inventory_uuid(person.id));row->SetAttribute("data-name",person.name);
        row->SetAttribute("title",person.moderator ? person.name+" (moderator)" : person.name);
        auto name=document_->CreateElement("span");name->SetClass("person-name",true);name->AppendChild(document_->CreateTextNode(person.name));row->AppendChild(std::move(name));
        auto mark=document_->CreateElement("div");mark->SetClass("person-voice",true);
        for(const char* source:{"voice-dot.png","voice-wave-1.png","voice-wave-2.png","voice-wave-3.png"}) {
            auto image=document_->CreateElement("img");image->SetAttribute("src",source);
            image->SetClass(std::string_view(source).starts_with("voice-dot") ? "voice-dot" : "voice-wave",true);mark->AppendChild(std::move(image));
        }
        people.marks.emplace_back(person.id,row->AppendChild(std::move(mark))->GetObserverPtr());
        for(const char* type:{"click","dblclick","mousedown"})row->AddEventListener(type,this);
        if(place)list->InsertBefore(std::move(row),place);else list->AppendChild(std::move(row));
    }
    while(list->GetNumChildren()>int(entries.size()))list->RemoveChild(list->GetLastChild()); // rows whose order changed
    list->SetScrollTop(scroll);
    update_people_voice(people);
}

// Opacity and colour only, so a voice coming and going lays out nothing.
void Ui::update_people_voice(PeopleList& people) {
    const bool on=voice_status_.available && voice_status_.enabled;
    const bool self_in=on && voice_status_.capturing && voice_status_.not_allowed.empty();
    for(auto& [id,kept]:people.marks) {
        auto* mark=kept.get();if(!mark)continue;
        const bool self=id==voice_self_;
        const auto found=on && !self ? voice_status_.participants.find(id) : voice_status_.participants.end();
        const bool in_voice=self ? self_in : found!=voice_status_.participants.end();
        set_opacity(mark,in_voice ? 1.f : 0.f);
        if(!in_voice)continue;
        const bool talking=self ? voice_status_.talking : found->second.speaking;
        const auto& speech=self ? voice_status_.input : found->second.speech;
        const bool clipping=talking && speech.clipping;
        if(mark->IsClassSet("clipping")!=clipping)mark->SetClass("clipping",clipping);
        const float count=talking ? voice::wave_count(speech.level) : 0.f;
        for(int i=1;i<mark->GetNumChildren();++i)set_opacity(mark->GetChild(i),std::clamp(count-float(i-1),0.f,1.f));
    }
}

bool Ui::people_list_event(Rml::Event& event) {
    auto* row=event.GetCurrentElement();
    if(!row || !(row->IsClassSet("person-row") || row->IsClassSet("person-link")))return false; // person-link: a name over what they said in a group chat
    const auto id=row->GetAttribute<Rml::String>("data-id",""),name=row->GetAttribute<Rml::String>("data-name","");
    const auto type=event.GetType();const int button=event.GetParameter<int>("button",0);
    const auto person=session::parse_uuid(id);if(!person)return true;
    if(type=="mousedown" && button==1) {
        // Held, it can be released on an option, as on a nameplate; it stays open though the nameplate is not in view.
        const float x=event.GetParameter<float>("mouse_x",0.f),y=event.GetParameter<float>("mouse_y",0.f);
        if(const auto* room=room_of(row))avatar_menu_room_=room->id;
        open_avatar_menu(id,name,x,y);kept_element("avatar-menu")->SetAttribute("data-pinned","1");
        avatar_menu_held_=true;avatar_menu_press_={x,y};
        event.StopPropagation();
    } else if(type=="click" && button==0 && !person_hidden(*person,false))open_profile(*person,name);
    return true;
}

bool Ui::chat_nearby_shown() const {
    return document_ && static_cast<UiWindow*>(kept_element("chat-history-window"))->IsShown();
}

// Everyone drawn nearby, by name: an order that holds still while people walk about, unlike the radar's.
void Ui::update_chat_nearby() {
    const auto now=std::chrono::steady_clock::now();
    if(now<chat_nearby_refresh_ || !chat_nearby_shown())return;
    chat_nearby_refresh_=now+std::chrono::milliseconds(500);
    std::vector<PeopleList::Person> entries;
    if(!rlv_held(rlv::Behaviour::shownearby))for(const auto& avatar:radar_avatars_)entries.push_back({avatar.id,radar_name(avatar),false});
    std::ranges::sort(entries,[](const auto& a,const auto& b){const auto fa=fold(a.name),fb=fold(b.name);return fa!=fb ? fa<fb : a.id<b.id;});
    fill_people(kept_element("chat-nearby"),chat_nearby_,entries);
}
}
