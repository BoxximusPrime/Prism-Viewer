// RLV in the interface (doc/rlv.md): the setting, the scripts' commands taken from the session to the engine, and the
// Restrictions window. Main thread only.
#include "rlv_parts.h"
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/StringUtilities.h>

namespace prism {
namespace {
// After a teleport, a crossing or a login, objects take a while to arrive: none is missed until then.
constexpr auto arriving=std::chrono::seconds(10);
// What scripts may take of a frame. A query over a large #RLV takes milliseconds, and a script can send thousands: the
// rest waits, in order, so that the person can always switch it off.
constexpr auto frame_share=std::chrono::milliseconds(4);
constexpr auto redraw_every=std::chrono::milliseconds(250);
}

void Ui::set_rlv(rlv::Engine* engine,rlv::Parts* parts,RlvAccess access) {
    rlv_=engine;rlv_parts_=parts;rlv_access_=std::move(access);
    if(session_) {session_->set_rlv(rlv_);session_->set_gate(rlv_parts_ ? &rlv_parts_->world : nullptr);}
    wearing_.set_gate(rlv_parts_ ? &rlv_parts_->wardrobe : nullptr);
    if(!rlv_)return;
    start_rlv_chat();
    apply_rlv();
}

void Ui::hold_rlv(bool on) {rlv_held_=on;apply_rlv();}

bool Ui::may_wear(const std::string& item,std::uint8_t point,bool plain) const {return !rlv_parts_ || rlv_parts_->wardrobe.may_wear(item,point,plain);}
bool Ui::may_take_off(const std::string& item) const {return !rlv_parts_ || rlv_parts_->wardrobe.may_take_off(item);}
bool Ui::may_let_go(const std::string& item) const {return !rlv_parts_ || rlv_parts_->wardrobe.may_let_go(item);}
const rlv::WorldActions* Ui::rlv_world() const {return rlv_parts_ ? &rlv_parts_->world : nullptr;}

void Ui::bind_restrictions(Rml::ElementDocument* document) {
    document->GetElementById("menu-restrictions")->AddEventListener("click",this);
    document->GetElementById("restrictions")->AddEventListener("windowclose",this);
}

// The setting's effect (apply_settings), and the menu item that shows only while it is on.
void Ui::apply_rlv() {
    const bool on=rlv_ && rlv_held_.value_or(kept_element("rlv-enabled")->HasAttribute("checked"));
    kept_element("menu-restrictions")->SetClass("gone",!on);
    if(!on && restrictions_open_) {restrictions_open_=false;static_cast<UiWindow*>(kept_element("restrictions"))->SetOpen(false);}
    if(!rlv_ || on==rlv_->enabled())return;
    if(session_) {
        session_->set_script_commands(on);
        // What still waits is dropped: everything is let go of now, however much a script had to say.
        if(!on)session_->poll_script_commands();
    }
    rlv_lines_.clear();
    rlv_->set_enabled(on);
    if(!on && rlv_parts_)rlv_parts_->reset();
    if(!on){update_rlv_names(std::chrono::steady_clock::now());update_rlv_view();} // nothing asks for them again while it is off
}

// A logout, a lost connection or a new login. Not a teleport: what is held stays held.
void Ui::reset_rlv() {
    if(!rlv_)return;
    rlv_unseen_.clear();rlv_lines_.clear();
    rlv_->reset();
    if(rlv_parts_)rlv_parts_->reset();
}

// What objects said since, to the engine. A line it hands back (a command before it switched RLV off) is chat, shown as
// service_session shows any.
void Ui::feed_rlv(std::chrono::steady_clock::time_point now) {
    bool chat=false;
    if(rlv_lines_.empty())rlv_lines_=session_->poll_script_commands();
    const auto began=std::chrono::steady_clock::now();
    while(!rlv_lines_.empty() && std::chrono::steady_clock::now()-began<frame_share) {
        const auto line=std::move(rlv_lines_.front());rlv_lines_.pop_front(); // out first: running it may clear them
        if(rlv_->message(line.source,line.name,line.message))continue;
        if(chat_observer_)chat_observer_(line);
        append_chat(line,now);chat=true;
    }
    if(chat)render_chat();
}

// Once a frame, also minimised and without a session (service_session).
void Ui::update_rlv(std::chrono::steady_clock::time_point real_now) {
    if(!rlv_ || !rlv_->enabled())return;
    const auto now=rlv_access_.now ? rlv_access_.now() : real_now;
    if(session_) {
        const bool here=session_state_==session::State::online && rlv_access_.arrived && rlv_access_.arrived();
        if(!here || session_->teleporting())rlv_paused_until_=now+arriving;
        rlv_->set_presence_paused(now<rlv_paused_until_);
        // Once #RLV and the outfit are loaded (or have taken too long), what objects said at login is acted on.
        if(!rlv_->ready() && here && (!rlv_parts_ || rlv_parts_->wardrobe.folders_ready(now)))rlv_->set_ready(true,frame_share);
        feed_rlv(real_now);
        // What the person blocked can no longer let go of anything itself, so what it holds goes with it.
        if(const auto blocks=session_->block_revision();blocks!=rlv_blocks_) {
            rlv_blocks_=blocks;
            std::erase_if(rlv_lines_,[this](const session::LocalChat& line) {return session_->blocked_object(line.source,line.name);});
            rlv_->forget([this](const session::Uuid& object,const std::string& name) {return session_->blocked_object(object,name);});
        }
    }
    rlv_->update(now);
    if(rlv_parts_)rlv_parts_->update(now);
    update_rlv_chat();
    update_rlv_names(real_now);
    update_rlv_view();
    if(restrictions_open_ && restrictions_shown_!=rlv_->revision() && real_now-restrictions_drawn_>=redraw_every)render_restrictions();
}

void Ui::open_restrictions() {
    if(!rlv_ || !rlv_->enabled())return;
    auto* window=static_cast<UiWindow*>(kept_element("restrictions"));
    restrictions_open_=true;window->SetOpen(true);window->Activate();
    render_restrictions();
}

void Ui::render_restrictions() {
    const auto encode=[](const std::string& text) {return Rml::StringUtilities::EncodeRml(text);};
    restrictions_shown_=rlv_ ? rlv_->revision() : 0;restrictions_drawn_=std::chrono::steady_clock::now();
    std::map<session::Uuid,std::string> entries;
    if(rlv_)for(const auto& entry:rlv_->entries())entries[entry.object]+="<div class=\"restrictions-entry\">"+encode(entry.text())+"</div>";
    std::string rml;
    if(rlv_)for(const auto& object:rlv_->objects()) {
        const auto name=rlv_->object_name(object);
        rml+="<div class=\"restrictions-object\"><div class=\"restrictions-name\">"+encode(name.empty() ? "Object" : name)+"</div>"+entries[object]+"</div>";
    }
    auto* list=kept_element("restrictions-list");
    const float scroll=list->GetScrollTop();
    list->SetClass("gone",rml.empty());kept_element("restrictions-empty")->SetClass("gone",!rml.empty());
    list->SetInnerRML(rml);list->SetScrollTop(scroll);
}

bool Ui::restrictions_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();
    if(id=="menu-restrictions") {
        if(event.GetType()=="click") {kept_element("menu-me-popup")->SetClass("gone",true);sync_top_menus();open_restrictions();}
        return true;
    }
    if(id=="restrictions" && event.GetType()=="windowclose") {restrictions_open_=false;return true;}
    return false;
}
}
