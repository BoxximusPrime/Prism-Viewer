// RLV and what the person may read (doc/rlv.md): the interface's side of rlv_names.h. Names, places and text go through
// the few functions here where they are drawn; what the viewer keeps (chat, messages, saved files) stays as it came, so
// that everything is back the moment the restriction ends. Also the windows a restriction closes. Main thread only.
#include "avatar_frame.h"
#include "rlv_parts.h"
#include "session_gate.h"
#include "ui.h"
#include "ui_elements.h"
#include "ui_notecard_editor.h"
#include "ui_script_editor.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

namespace prism {
namespace {
using B=rlv::Behaviour;
// People and places that became known since are looked for in what is already shown this often: a crowd walking by would
// otherwise draw the chat again with every step.
constexpr auto newly_known=std::chrono::seconds(2);
constexpr auto look_around=std::chrono::seconds(1);
constexpr std::size_t most_map_names=2048;
}

bool Ui::rlv_held(rlv::Behaviour behaviour) const {return rlv_ && rlv_->held(behaviour);}
bool Ui::place_hidden() const {return rlv_held(B::showloc);}
bool Ui::person_hidden(const session::Uuid& person,bool listed) const {
    if(!rlv_parts_)return false;
    return listed ? rlv_parts_->names.hidden_elsewhere(person) : rlv_parts_->names.hidden(person);
}
std::string Ui::person_name(const session::Uuid& person,const std::string& real) const {return rlv_parts_ ? rlv_parts_->names.shown(person,real) : real;}
std::string Ui::listed_name(const session::Uuid& person,const std::string& real) const {return rlv_parts_ ? rlv_parts_->names.shown_elsewhere(person,real) : real;}
std::string Ui::readable(const std::string& text) const {return rlv_parts_ && rlv_parts_->names.filters() ? rlv_parts_->names.filter(text) : text;}
bool Ui::tag_shown(const session::Uuid& person,double metres) const {return !rlv_parts_ || rlv_parts_->names.tag_shown(person,metres);}
bool Ui::hides_hover_texts() const {return rlv_parts_ && rlv_parts_->names.hides_hover();}
bool Ui::hover_text_shown(const session::Uuid& prim,bool hud) const {return !rlv_parts_ || rlv_parts_->names.hover_shown(prim,hud);}
int Ui::hover_text_reading() const {
    if(!rlv_parts_ || (!rlv_parts_->names.filters() && !rlv_parts_->names.nearby_hidden()))return 0;
    return int(rlv_parts_->names.revision()&0x3fffffff)+1;
}
std::string Ui::readable_hover_text(const std::string& text) const {return rlv_parts_ ? rlv_parts_->names.filter_hover(text) : text;}
void Ui::refuse_rlv(const char* title) {show_teleport_error(std::string(session::gate_refusal),title);}

// The name behind a stand-in that went into a menu or a window: what is kept or sent goes by the name.
std::string Ui::real_name(const session::Uuid& person,const std::string& shown) const {
    if(!person_hidden(person,false))return shown;
    if(auto names=session_ ? session_->avatar_names() : std::shared_ptr<session::AvatarNames>{})
        if(const auto known=names->get(person))return known->display.empty() ? known->username : known->display;
    return session::inventory_uuid(person);
}

// The parcel's or the region's owner may still read about their own land.
bool Ui::land_readable(bool selected) const {
    if(!place_hidden())return true;
    const auto self=session_ ? session_->agent_id() : session::Uuid{};
    if(self==session::Uuid{})return false;
    if(agent_region_.owner==self)return true;
    const auto land=session_->about_land(selected);
    return land.parcel && land.parcel->owner==self;
}

// Everyone the scene has, once a second while names are hidden; at once when the restriction has just come.
void Ui::meet_avatars(std::span<const avatar::NameplateAnchor> anchors,const session::Uuid& self) {
    if(!rlv_parts_ || !rlv_parts_->names.wants_people()) {rlv_people_next_={};return;}
    const auto now=std::chrono::steady_clock::now();
    if(now<rlv_people_next_)return;
    rlv_people_next_=now+look_around;
    for(const auto& anchor:anchors)meet_person(anchor.id,anchor.first.empty() ? anchor.last : anchor.last.empty() ? anchor.first : anchor.first+" "+anchor.last);
    if(self!=session::Uuid{})meet_person(self,{});
}
void Ui::meet_person(const session::Uuid& person,const std::string& name) {
    if(!rlv_parts_ || !rlv_parts_->names.wants_people())return;
    std::string display,username=name;
    if(auto names=session_ ? session_->avatar_names() : std::shared_ptr<session::AvatarNames>{})
        if(const auto known=names->get(person)) {display=known->display;if(!known->username.empty())username=known->username;}
    rlv_parts_->names.meet(person,display,username);
}
// Where the person is, and what the map has read: a name they know of no other way stays readable.
void Ui::visit_places() {
    auto& names=rlv_parts_->names;
    if(!names.wants_places())return;
    using Place=rlv::Names::Place;
    names.visit(Place::region,region_name_);names.visit(Place::region,agent_region_.name);
    if(session_)names.visit(Place::parcel,session_->parcel_name());
    if(world_map_.regions.size()<=most_map_names)for(const auto& [handle,region]:world_map_.regions)names.visit(Place::region,region.name,false);
}

// Once a frame while RLV is on, after commands have run, and once when it is switched off.
void Ui::update_rlv_names(std::chrono::steady_clock::time_point now) {
    if(!rlv_ || !rlv_parts_ || !document_)return;
    const auto& names=rlv_parts_->names;
    if(rlv_names_held_!=rlv_->revision()){rlv_names_held_=rlv_->revision();close_rlv_windows();}
    if(rlv_names_rules_!=names.rules()) {
        rlv_names_rules_=names.rules();visit_places();
        // Those who have spoken count as having been around.
        if(names.wants_people())for(const auto& line:chat_history_)if(line.chat.source_type==1)meet_person(line.chat.source,line.chat.name);
        rlv_names_shown_=names.revision();rlv_people_next_={};
        redraw_names(true);
    }
    if(names.wants_places()) {
        if(now>=rlv_places_next_){rlv_places_next_=now+look_around;visit_places();}
        // Their own land's window follows them onto someone else's.
        if(parcel_info_.open && !land_readable(parcel_info_.selected)) {
            static_cast<UiWindow*>(kept_element("parcel-info"))->SetOpen(false);
            parcel_info_.open=false;close_parcel_picker();land_menu_closed();if(session_)session_->clear_parcel_highlight();
        }
    }
    if(rlv_names_shown_!=names.revision() && now>=rlv_names_next_) {
        rlv_names_next_=now+newly_known;rlv_names_shown_=names.revision();
        if(names.filters())redraw_names(false);
    }
}

// Windows a restriction forbids close, and what opens them is greyed. That they stay closed is up to what opens them:
// open_world_map, update_minimap, apply_settings (inventory and outfits), open_landmark and the rest ask again.
void Ui::close_rlv_windows() {
    const auto grey=[&](B behaviour,std::initializer_list<const char*> controls) {
        const bool held=rlv_held(behaviour);
        for(const char* id:controls)if(auto* control=kept_element(id);control && control->IsClassSet("rlv-off")!=held) {
            control->SetClass("rlv-off",held);
            if(held)control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");
        }
        return held;
    };
    const auto close=[&](const char* id) {if(auto* window=dynamic_cast<UiWindow*>(kept_element(id));window && window->IsOpen())window->SetOpen(false);};
    if(grey(B::showinv,{"dock-inventory","dock-outfits"})) {
        if(inventory_visible_ || outfits_visible_)apply_settings(); // which puts them out
        clear_inventory_drag();
        close("item-properties");close("share-picker");share_items_.clear();share_shown_.clear();
        if(auto* window=dynamic_cast<UiWindow*>(kept_element("compare-items"));window && window->IsOpen()){close_compare_items(true);window->SetOpen(false);}
    }
    if(grey(B::showworldmap,{"dock-map","menu-world-map"}) && world_map_.open){close_world_map();close("world-map");}
    if(grey(B::showminimap,{"menu-minimap"}))update_minimap();
    // An editor with changes nobody has saved stays until it is closed: a script must not cost the person their work.
    if(rlv_held(B::viewnote) && !notecard_editor().modified())notecard_editor().close();
    if(rlv_held(B::viewscript) && !script_editor().modified())script_editor().close();
    if(rlv_held(B::viewtexture) && texture_viewer_.inventory){close("texture-viewer");clear_texture_viewer();}
    if(grey(B::showloc,{"menu-teleport-history","menu-landmark","location-favorite"})) {
        if(teleport_history_.open){teleport_history_.open=false;close("teleport-history");}
        if(landmark_visible_){landmark_visible_=false;apply_settings();}
        if(parcel_scripts_.open && !land_readable(parcel_info_.selected)){parcel_scripts_.open=false;close("parcel-scripts");kept_element("ps-rows")->SetInnerRML("");}
    }
}

// The chat, the notifications, the script's dialog and an open profile, as they read now. Hardly any newcomer is named in
// them: while this stays the same they are left alone, with their links, buttons and place.
std::size_t Ui::names_said() const {
    const auto links=link_names();std::size_t all=0;
    const auto add=[&](std::size_t part) {all=(all^part)*1099511628211u;};
    const auto say=[&](const std::string& text,bool residents) {
        auto said=residents ? text : readable(text);
        if(said.contains("://"))said=strings::linkify_slurls(said,links); // a link to a person shows their name
        add(std::hash<std::string>{}(said));
    };
    const auto notice=[&](const session::Notification& n) {
        for(const auto* part:{&n.name,&n.subject,&n.message,&n.attachment})say(*part,false);
        add(person_hidden(n.sender));
    };
    for(const auto& line:chat_history_) {
        const bool person=line.chat.source_type==1 && line.chat.source!=session::Uuid{};
        say(line.chat.name,person);
        for(const auto* part:{&line.chat.message,&line.original,&line.translation})say(*part,person);
    }
    for(const auto& entry:notifications_)notice(entry.notification);
    if(!script_dialogs_.empty()) {
        const auto& shown=script_dialogs_.back().notification;
        notice(shown);for(const auto& button:shown.buttons)say(button,false);
    }
    if(profile_visible_) {
        say(profile_data_.about,true);say(profile_data_.first_life,true);
        for(const auto& [id,name]:profile_data_.picks)say(name,false);
        for(const auto* part:{&profile_pick_.name,&profile_pick_.description,&profile_pick_.region})say(*part,false);
    }
    return all;
}

// Everything that shows a name, a place or a text that may hold one, drawn again from what is kept. In a crowd this comes
// every two seconds: what the person has open, types in or has the focus on must live through it.
void Ui::redraw_names(bool rules) {
    const auto said=names_said();const bool reads_anew=std::exchange(rlv_names_said_,said)!=said || rules;
    if(reads_anew) {render_chat();render_notifications();name_script_dialog();}
    direct_dirty_=true;
    // Conversations are only added to: the status lines in them ("... is online") are written again here.
    for(auto& [peer,conversation]:direct_messages_)if(conversation.window && !conversation.notices.empty()) {
        Rml::ElementList lines;conversation.window->GetElementsByClassName(lines,"dm-notice");
        for(auto* line:lines)if(const int at=line->GetAttribute<int>("data-msg",-1);at>=0 && std::size_t(at)<conversation.messages.size())
            text(line,readable(conversation.messages[std::size_t(at)].second));
    }
    // These are made again when a name or a person in them changes. Who else is around changes nothing in the last two.
    friends_dirty_=true;friends_refresh_={};
    if(rules) {
        friends_list_key_.clear();share_shown_.clear();
        radar_shown_.clear();radar_mini_shown_.clear();radar_vip_shown_=false;radar_refresh_={};
        minimap_.shown.clear();minimap_.rendered={};
    }
    if(!share_items_.empty())render_share_picker();
    if(area_search_.open){set_area_owner(area_search_.owner,area_search_.owner_name);}
    if(search_.open){render_search_results();render_search_detail();}
    worn_dirty_=true;
    if(worn_avatar_)if(auto names=session_ ? session_->avatar_names() : std::shared_ptr<session::AvatarNames>{})if(const auto known=names->get(*worn_avatar_))
        kept_element("worn-attachments")->SetAttribute("title","Worn attachments: "+person_name(*worn_avatar_,known->display.empty() ? known->username : known->display));
    item_properties_names_=true; // update_item_properties asks whether its window is open
    groups_members_.key.clear();
    parcel_info_.revision.reset();parcel_scripts_.shown.reset();
    if(world_map_.open){world_map_.dirty=true;world_map_.friends_key.clear();render_world_map_footer();}
    if(landmark_info_.visible)render_landmark_info();
    if(about_open_)render_about();
    teleport_status_shown_.reset();
    show_location_name();
    if(profile_visible_) {
        if(person_hidden(profile_avatar_)){profile_visible_=false;apply_settings();}
        else if(reads_anew)render_profile();
    }
    // An open avatar menu stays, unless it is about somebody whose name has just been hidden or shown.
    if(auto* menu=kept_element("avatar-menu");menu && !menu->IsClassSet("gone"))
        if(const auto who=session::parse_uuid(menu->GetAttribute<Rml::String>("data-avatar",""));!who || person_hidden(*who,false)!=menu->GetAttribute<bool>("data-stranger",false))
            menu->SetClass("gone",true);
}

// The location bar at rest.
void Ui::show_location_name(bool leaving) {
    auto* input=dynamic_cast<Rml::ElementFormControlInput*>(kept_element("location-input"));
    if(!input || (!leaving && context_ && context_->GetFocusElement()==input))return;
    input->SetValue(region_name_.empty() ? std::string("Location unavailable") : place_hidden() ? std::string(rlv::Names::hidden_region) : region_name_);
}
}
