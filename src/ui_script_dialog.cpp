#include "ui.h"
#include "ui_elements.h"
#include "rlv.h"
#include "session_gate.h"
#include "spell_check.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <stdexcept>
// Script dialogs (llDialog, llTextBox) and permission requests (llRequestPermissions,
// llRequestExperiencePermissions) are shown one at a time in their own window, in the order they
// came, not in the notification list. Answering, ignoring or closing one shows the next.
//
// The one shown stays until the person deals with it, and the buttons of one that has just come up
// wait a moment before they take a click. Otherwise a script could put a permission request (to take
// money, say) under the pointer as the person clicks a button of some harmless menu.
namespace prism {
namespace {
using Kind=session::Notification::Kind;
constexpr std::string_view text_box_button="!!llTextBox!!";
constexpr std::size_t script_dialog_limit=64;
constexpr auto script_dialog_arming=std::chrono::milliseconds(750); // longer than a double click
constexpr auto script_dialog_follow=std::chrono::seconds(10); // how long after an answer an object's next dialog counts as its menu's next page
bool script_kind(const session::Notification& n) {return n.kind==Kind::script_dialog || n.kind==Kind::script_question;}
std::string permission_text(const session::Notification& n) {
    static const char* permissions[]={"Take money from you","Take your controls","Remap your controls","Animate your avatar","Attach to your avatar","Release ownership",
        "Link or unlink objects","Add or remove joints","Change object permissions","Track your camera","Control your camera","Teleport you","Join an experience",
        "Manage estate access","Override animations","Return objects","Force you to sit","Change environment settings","Access restricted land"};
    std::string content="Requests permission to:";
    if(n.experience!=session::Uuid{})content+="\nExperience: "+session::inventory_uuid(n.experience);
    for(unsigned bit=1;bit<=19;++bit)if(n.questions & (1u<<bit))content+="\n• "+std::string(permissions[bit-1]);
    if(n.questions & ~0xffffeu)content+="\nUnknown permissions will not be granted";
    return content;
}
}
void Ui::bind_script_dialog(Rml::ElementDocument* document) {
    document->GetElementById("script-dialog")->AddEventListener("windowclose",this);
    document->GetElementById("script-dialog-ignore")->AddEventListener("click",this);
    document->GetElementById("script-dialog-block")->AddEventListener("click",this);
}
// The typed reply of the dialog shown, kept while its buttons are made again.
void Ui::keep_script_draft() {
    if(!document_ || script_dialogs_.empty() || script_dialogs_.back().serial!=script_dialog_shown_)return;
    if(auto* input=kept_element("script-dialog-actions")->GetElementById("script-dialog-text"))
        script_dialogs_.back().draft=static_cast<Rml::ElementFormControlInput*>(input)->GetValue();
}
// Whether a dialog is the next page of a menu the person is working through: a plain dialog from the object they last answered.
bool Ui::script_dialog_follows(const session::Notification& n) const {
    return n.kind==Kind::script_dialog && n.sender!=session::Uuid{} && n.sender==script_dialog_answered_ &&
           std::chrono::steady_clock::now()-script_dialog_answered_at_<script_dialog_follow;
}
// The dialog shown is the back of the list; the ones waiting come up from there, so the front is the last in line.
bool Ui::queue_script_dialog(session::Notification& notification) {
    if(!script_kind(notification))return false;
    // As in Second Life, an object's new dialog takes the place of its last one that has not been answered.
    if(notification.kind==Kind::script_dialog)for(auto& entry:script_dialogs_)
        if(!entry.pending && entry.notification.kind==Kind::script_dialog && entry.notification.sender==notification.sender) {
            entry=NotificationEntry{std::move(notification),true};entry.serial=++script_dialog_serial_;
            if(&entry==&script_dialogs_.back())render_script_dialog();
            return true;
        }
    NotificationEntry entry{std::move(notification),true};entry.serial=++script_dialog_serial_;
    const bool first=script_dialogs_.empty();
    // Full: the one that has waited longest goes, never the one on screen.
    if(script_dialogs_.size()>=script_dialog_limit)script_dialogs_.erase(script_dialogs_.end()-2);
    // A new one waits behind the rest. Only a menu's next page goes to the head of the line, and even that does not
    // replace what is on screen.
    script_dialogs_.insert(!first && script_dialog_follows(entry.notification) ? script_dialogs_.end()-1 : script_dialogs_.begin(),std::move(entry));
    if(first)render_script_dialog();
    else if(document_)text("script-dialog-queue",std::to_string(script_dialogs_.size()-1)+" more waiting");
    return true;
}
void Ui::clear_script_dialogs() {script_dialogs_.clear();render_script_dialog();}
// Lets the shown dialog's buttons take clicks once it has been up long enough.
void Ui::update_script_dialog() {
    if(!script_dialog_arming_ || !document_ || std::chrono::steady_clock::now()<script_dialog_armed_)return;
    script_dialog_arming_=false;
    for(const auto* id:{"script-dialog-ignore","script-dialog-block"})kept_element(id)->RemoveAttribute("disabled");
    if(script_dialogs_.empty() || script_dialogs_.back().pending)return;
    auto* actions=kept_element("script-dialog-actions");
    for(int i=0;i<actions->GetNumChildren();++i)if(auto* child=actions->GetChild(i);child->IsClassSet("script-dialog-response"))child->RemoveAttribute("disabled");
}
void Ui::render_script_dialog() {
    if(!document_)return;
    auto* window=static_cast<UiWindow*>(kept_element("script-dialog"));
    if(script_dialogs_.empty()) {script_dialog_shown_=0;script_dialog_arming_=false;if(window->IsOpen())window->SetOpen(false);return;}
    keep_script_draft();
    const auto& entry=script_dialogs_.back();const auto& n=entry.notification;
    const auto now=std::chrono::steady_clock::now();
    // The same one again, since another that waited behind it went: whoever types in it goes on typing.
    auto* typing=entry.serial==script_dialog_shown_ ? context_->GetFocusElement() : nullptr;
    int from=0,to=0;
    if(typing && typing->GetId()=="script-dialog-text")text_field_selection(typing,&from,&to);else typing=nullptr;
    if(entry.serial!=script_dialog_shown_) {
        script_dialog_shown_=entry.serial;
        script_dialog_armed_=script_dialog_follows(n) ? now : now+script_dialog_arming;
    }
    script_dialog_arming_=now<script_dialog_armed_;
    for(const auto* id:{"script-dialog-ignore","script-dialog-block"}) {
        if(script_dialog_arming_)kept_element(id)->SetAttribute("disabled","");else kept_element(id)->RemoveAttribute("disabled");
    }
    const bool question=n.kind==Kind::script_question;
    auto* actions=kept_element("script-dialog-actions");actions->SetInnerRML("");
    const auto add=[&](const std::string& label,auto&& attributes) {
        auto button=document_->CreateElement("button");button->SetClass("script-dialog-response",true);
        attributes(button.get());if(entry.pending || script_dialog_arming_)button->SetAttribute("disabled","");
        button->AppendChild(document_->CreateTextNode(label));actions->AppendChild(std::move(button))->AddEventListener("click",this);
    };
    if(question) {
        add(n.experience==session::Uuid{} ? "Grant" : "Allow experience",[](Rml::Element* b){b->SetAttribute("data-accept",true);b->SetClass("notification-primary",true);});
        add("Decline",[](Rml::Element* b){b->SetAttribute("data-accept",false);});
        if(n.experience!=session::Uuid{})add("Block experience",[](Rml::Element* b){b->SetAttribute("data-block-experience",true);});
    } else {
        const auto& buttons=n.buttons;
        // As in Second Life: buttons fill rows of three from the bottom left upwards.
        const std::size_t rows=(buttons.size()+2)/3;
        for(std::size_t row=rows;row-->0;)for(std::size_t choice=row*3;choice<std::min(buttons.size(),row*3+3);++choice) {
            const int index=int(choice);
            if(buttons[choice]==text_box_button) {
                auto input=document_->CreateElement("input");input->SetId("script-dialog-text");input->SetAttribute("type","text");
                input->SetAttribute("maxlength","254");input->SetAttribute("value",entry.draft);input->SetClass("script-dialog-text",true);
                actions->AppendChild(std::move(input));
                add("Send",[index](Rml::Element* b){b->SetAttribute("data-choice",index);b->SetClass("notification-primary",true);});
            } else add({},[index](Rml::Element* b){b->SetAttribute("data-choice",index);b->SetClass("script-dialog-choice",true);});
        }
    }
    name_script_dialog();
    text("script-dialog-status",entry.status);
    const auto waiting=script_dialogs_.size()-1;
    text("script-dialog-queue",waiting ? std::to_string(waiting)+" more waiting" : std::string());
    // As tall as its text and buttons: a height left from resizing or a saved layout would squeeze the text.
    window->RemoveProperty("height");
    if(!window->IsOpen())window->SetOpen(true);
    if(typing)if(auto* input=actions->GetElementById("script-dialog-text")){input->Focus();text_field_select(input,from,to);}
}
void Ui::name_script_dialog() {
    if(!document_ || script_dialogs_.empty() || script_dialogs_.back().serial!=script_dialog_shown_)return;
    const auto& n=script_dialogs_.back().notification;
    const bool question=n.kind==Kind::script_question;
    kept_element("script-dialog")->SetAttribute("title",question ? std::string("Permission request") : n.name.empty() ? std::string("Object") : readable(n.name));
    text("script-dialog-from",readable(question ? "'"+n.name+"', an object owned by "+n.subject : n.subject.empty() ? std::string() : "Owned by "+n.subject));
    linked_text(kept_element("script-dialog-body"),question ? permission_text(n) : readable(n.message));
    auto* actions=kept_element("script-dialog-actions");
    for(int i=0;i<actions->GetNumChildren();++i)if(auto* button=actions->GetChild(i);button->IsClassSet("script-dialog-choice"))
        if(const auto choice=std::size_t(button->GetAttribute<int>("data-choice",-1));choice<n.buttons.size())text(button,readable(n.buttons[choice]));
}
// Removes the dialog shown and shows the one that has waited longest.
void Ui::dismiss_script_dialog() {
    if(script_dialogs_.empty())return;
    script_dialogs_.pop_back();render_script_dialog();
}
bool Ui::script_dialog_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();
    if(id=="script-dialog" && event.GetType()=="windowclose") {dismiss_script_dialog();return true;}
    // A disabled button still gets its clicks, so the wait is checked here too.
    const bool armed=std::chrono::steady_clock::now()>=script_dialog_armed_;
    if(id=="script-dialog-ignore") {if(event.GetType()=="click" && armed)dismiss_script_dialog();return true;}
    if(id=="script-dialog-block") {if(event.GetType()=="click" && armed && !script_dialogs_.empty())block_from_notification(script_dialogs_.back().notification);return true;}
    if(!current->IsClassSet("script-dialog-response"))return false;
    if(event.GetType()!="click" || !armed || current->HasAttribute("disabled") || script_dialogs_.empty())return true;
    auto& entry=script_dialogs_.back();if(entry.pending)return true;
    session::NotificationResponse response;
    response.accept=current->GetAttribute<bool>("data-accept",false);response.choice=current->GetAttribute<int>("data-choice",-1);
    response.block_experience=current->GetAttribute<bool>("data-block-experience",false);
    const auto& buttons=entry.notification.buttons;
    if(entry.notification.kind==Kind::script_dialog && response.choice>=0 && std::size_t(response.choice)<buttons.size() && buttons[response.choice]==text_box_button)
        if(auto* input=kept_element("script-dialog-actions")->GetElementById("script-dialog-text"))
            response.text=entry.draft=static_cast<Rml::ElementFormControlInput*>(input)->GetValue();
    script_dialog_answered_=entry.notification.sender;script_dialog_answered_at_=std::chrono::steady_clock::now();
    respond_to_notification(entry,std::move(response));
    // An answer on channel 0 is said in local chat, so RLV may keep it back (Session::respond_notification).
    if(!entry.pending && rlv_ && entry.notification.kind==Kind::script_dialog && entry.notification.channel==0 && (rlv_->held(rlv::Behaviour::sendchat) || rlv_->held(rlv::Behaviour::redirchat)))
        entry.status=session::gate_refusal;
    render_script_dialog();return true;
}
bool Ui::script_dialog_response(std::uint64_t token,bool sent) {
    const auto it=std::find_if(script_dialogs_.begin(),script_dialogs_.end(),[&](const auto& entry){return entry.pending==token;});
    if(it==script_dialogs_.end())return false;
    if(!sent) {it->pending=0;it->status="Response could not be sent";render_script_dialog();return true;}
    // An experience allowed or blocked is remembered in the notification list, as the list's own decisions are.
    if(it->notification.experience!=session::Uuid{} && (it->pending_accept || it->pending_block)) {
        auto decision=std::move(*it);auto& n=decision.notification;
        n.kind=Kind::experience_permission;n.subject.clear();n.name.clear();
        n.message=std::string(decision.pending_block ? "Experience blocked" : "Experience allowed")+"\n"+session::inventory_uuid(n.experience);
        decision.pending=0;decision.status.clear();decision.draft.clear();
        notifications_.push_back(std::move(decision));save_notifications();render_notifications();
    }
    script_dialogs_.erase(it);render_script_dialog();return true;
}
}
