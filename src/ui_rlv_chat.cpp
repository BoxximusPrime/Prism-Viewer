// RLV in chat and direct messages (doc/rlv.md): the interface's side of the rules in rlv_chat.h. Main thread only.
#include "rlv_chat.h"
#include "session_gate.h"
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>

namespace prism {
using rlv::Behaviour;
using Message=session::DirectMessage;
using Notice=session::Notification;

// Once, when the engine is handed over: queries, checks and change handlers that need the chat windows.
void Ui::start_rlv_chat() {
    rlv_->on_change([this](const rlv::Change& change) {
        const auto b=change.entry.behaviour;
        if(change.added && change.entry.restricts() && session_ && ((b>=Behaviour::sendchat && b<=Behaviour::share) || b==Behaviour::tprequest))session_->recheck_talk();
        if(change.added && (b==Behaviour::acceptpermission || b==Behaviour::denypermission || b==Behaviour::tploc))rlv_questions_=true;
        if(!rlv_->any()) {sync_direct_locks();update_rlv_unseen();} // the last of it is gone, or RLV was switched off: no frame comes back to this
    });
}
// Once a frame while RLV is on, after commands have run.
void Ui::update_rlv_chat() {
    sync_direct_locks();
    if(!rlv_unseen_.empty() && (rlv_questions_ || std::chrono::steady_clock::now()-rlv_unseen_checked_>=std::chrono::milliseconds(250)))update_rlv_unseen();
    if(!std::exchange(rlv_questions_,false) || script_dialogs_.empty())return;
    // Permission requests that wait are asked about again.
    keep_script_draft();
    if(std::erase_if(script_dialogs_,[this](NotificationEntry& entry) {return !entry.pending && entry.notification.kind==Notice::Kind::script_question && rlv_answers(entry.notification);}))render_script_dialog();
}

// ---- What arrives. The names of @shownames and the places of @showloc are taken care of where text is shown
// (ui_rlv_names.cpp); what goes no further here is seen by nothing: not the history, the disk, translation or the pipe.

bool Ui::rlv_hears(session::LocalChat& chat) {
    return !rlv_->any() || rlv::hears(*rlv_,chat,session_ ? session_->hover_height().avatar : session::Uuid{});
}
// One automatic reply of a kind to a person in that long; two viewers answering each other's would never end otherwise
// (nor do they: an automatic message is never answered).
bool Ui::rlv_reply_due(const session::Uuid& peer,std::uint8_t what,std::chrono::seconds each) {
    const auto now=std::chrono::steady_clock::now();
    if(rlv_replied_.size()>=256)std::erase_if(rlv_replied_,[&](const auto& entry) {return entry.second<=now;});
    if(rlv_replied_.size()>=1024)return false;
    auto& until=rlv_replied_[{peer,what}];
    if(until>now)return false;
    until=now+each;return true;
}
bool Ui::rlv_receives(Message& message) {
    using Kind=Message::Kind;
    enum : std::uint8_t {unread,offer,request,accepted,version,ended};
    constexpr auto message_each=std::chrono::seconds(60),offer_each=std::chrono::seconds(10);
    if(!rlv_->enabled() || !session_)return true;
    const auto& peer=message.peer;
    if(message.kind==Kind::typing_stop || message.kind==Kind::teleport_declined)return true;
    if(message.kind==Kind::typing_start)return rlv::may_receive_im(*rlv_,peer);
    if(message.kind==Kind::message && !message.automatic && !message.offline) {
        // What people ask of a viewer with RLV by instant message. Neither the question nor the answer shows.
        const auto asked=rlv::lower(message.message);
        if(asked=="@version") {
            if(rlv_reply_due(peer,version,offer_each))session_->send_automatic_reply(peer,rlv_->version("RestrainedLove"));
            return false;
        }
        if(asked=="@stopim" && !rlv::may_start_im(*rlv_,peer)) {
            if(const auto it=direct_messages_.find(peer);it!=direct_messages_.end()) {
                if(auto* window=it->second.window) {window->SetOpen(false);window->DispatchEvent("windowclose",{});} // which forgets the conversation
                else {direct_messages_.erase(it);direct_dirty_=true;}
            }
            if(rlv_reply_due(peer,ended,offer_each))session_->send_automatic_reply(peer,std::string(rlv::conversation_ended_reply));
            return false;
        }
    }
    if(!rlv_->any())return true;
    const bool readable=rlv::always_received(message) || rlv::may_receive_im(*rlv_,peer);
    if(message.kind==Kind::message) {
        if(!readable && !message.automatic && rlv_reply_due(peer,unread,message_each))session_->send_automatic_reply(peer,std::string(rlv::im_refused_reply));
        return readable;
    }
    const bool asks=message.kind==Kind::teleport_request;
    switch(rlv::teleport_answer(*rlv_,message)) {
        case rlv::Answer::refuse:
            if(!message.offline && rlv_reply_due(peer,asks ? request : offer,offer_each))
                session_->send_automatic_reply(peer,std::string(asks ? rlv::request_refused_reply : rlv::offer_refused_reply));
            return false;
        case rlv::Answer::accept:
            // Through the same gates as a click; what they refuse, or can't be done now, is left to the person.
            // The limit is for offers that went out: a request whose offer did not is shown, and so is the next.
            if(asks) {
                if(!rlv_reply_due(peer,accepted,offer_each) || send_teleport_invitation(peer,false))return false;
                rlv_replied_.erase({peer,accepted});
            }
            else if(session_->teleport_lure(peer,message.invitation).empty()) {add_direct_notice(peer,"Teleport offer accepted.");return false;}
            break;
        case rlv::Answer::ask: break;
    }
    if(!readable)message.message.clear(); // the offer, but not what was written with it
    return true;
}
bool Ui::rlv_notifies(Notice& notice) {
    if(!rlv_->any())return true;
    if(notice.kind==Notice::Kind::script_question) {
        if(rlv_answers(notice))return false;
        if(rlv_unseen_.size()>=16 || !rlv_unseen(notice))return true;
        rlv_unseen_.push_back({std::move(notice),std::chrono::steady_clock::now()+std::chrono::seconds(10)});
        return false;
    }
    if(notice.kind==Notice::Kind::friendship && !notice.offline && !rlv::may_receive_im(*rlv_,notice.sender))notice.message.clear();
    return true;
}
// Whether a permission request was answered for the person. Under @tploc no script is let teleport them (RLVa).
bool Ui::rlv_answers(Notice& request) {
    if(!session_)return false;
    session::NotificationResponse response;response.token=~std::uint64_t{0};
    if((request.questions&rlv::permission_teleport) && rlv_->held(Behaviour::tploc) && !(request.questions&=~rlv::permission_teleport)) {
        response.notification=request;return session_->respond_notification(std::move(response));
    }
    const bool attach=(request.questions&rlv::permission_attach)!=0;
    const auto answer=rlv::permission_answer(*rlv_,request,attach && rlv_access_.own_unworn && rlv_access_.own_unworn(request.sender).value_or(false));
    if(answer==rlv::Answer::ask)return false;
    response.notification=request;response.accept=answer==rlv::Answer::accept;
    return session_->respond_notification(std::move(response));
}
bool Ui::rlv_unseen(const Notice& request) const {
    return (request.questions&rlv::permission_attach) && rlv::permission_answer(*rlv_,request,true)==rlv::Answer::accept &&
        rlv_access_.own_unworn && !rlv_access_.own_unworn(request.sender).has_value();
}
// Asks again about the requests of objects that were not in the scene: answered, still waiting, or the person's to answer.
void Ui::update_rlv_unseen() {
    const auto now=rlv_unseen_checked_=std::chrono::steady_clock::now();
    for(auto& request:std::exchange(rlv_unseen_,{})) {
        auto& notice=request.notification;
        if(!session_ || session_->blocked_notification(notice) || rlv_answers(notice))continue;
        if(now<request.until && rlv_unseen(notice))rlv_unseen_.push_back(std::move(request));
        else queue_script_dialog(notice);
    }
}

// ---- What the person does

bool Ui::rlv_silences(const std::string& line) const {
    if(!rlv_ || !rlv_->any())return false;
    const auto [channel,text]=session::chat_channel(line);
    return !text.empty() && rlv::said(*rlv_,channel,text,session::ChatVolume::say).empty();
}
bool Ui::rlv_may_open(const session::Uuid& peer) const {
    return !rlv_ || direct_messages_.contains(peer) || rlv::may_start_im(*rlv_,peer);
}
std::string Ui::invitation_error(const session::Uuid& peer,bool request,const char* unsent) const {
    if(rlv_ && !(request ? rlv_->allowed(Behaviour::tprequest,peer) : rlv::may_offer_place(*rlv_,peer)))return std::string(session::gate_refusal);
    return unsent;
}
// The composer and the teleport buttons of each conversation, greyed for what an object forbids. Costs a few counter tests
// while nothing of the kind is held.
void Ui::sync_direct_locks() {
    const bool held=rlv_->present(Behaviour::sendim) || rlv_->present(Behaviour::sendimto) || rlv_->present(Behaviour::startim) || rlv_->present(Behaviour::startimto) ||
        rlv_->present(Behaviour::tplure) || rlv_->present(Behaviour::tprequest);
    if((!held && !rlv_direct_locked_) || !document_)return;
    bool any=false;
    for(auto& [peer,conversation]:direct_messages_) {
        auto* window=conversation.window;if(!window)continue;
        const auto suffix="-"+session::inventory_uuid(peer);
        // Whether it changed. `mark` tells what RLV greyed from what is greyed for another reason.
        const auto grey=[&](Rml::Element* control,bool off) {
            if(!control || control->IsClassSet("rlv-off")==off)return false;
            control->SetClass("rlv-off",off);
            if(off)control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");
            return true;
        };
        const auto control=[&](const char* id) {return window->GetElementById(id+suffix);};
        const bool silent=!rlv::may_send_im(*rlv_,peer) || (conversation.offer_only && !rlv::may_start_im(*rlv_,peer));
        auto* draft=control("dm-live-draft");
        if(silent && context_->GetFocusElement()==draft)document_->Focus();
        if(silent)conversation.focus_pending=false;
        if(grey(draft,silent)) {
            text(control("dm-live-status"),silent ? std::string(session::gate_refusal) : std::string());
            if(silent)stop_direct_typing(peer,conversation);
        }
        grey(control("dm-live-send"),silent);
        if(auto* emoji=control("dm-emoji"))grey(emoji->GetChild(0),silent);
        const bool no_request=!rlv_->allowed(Behaviour::tprequest,peer);
        const bool no_answer=conversation.invitation && (conversation.invitation->kind==Message::Kind::teleport_request ? no_request : !rlv_->allowed(Behaviour::tplure,peer));
        grey(control("dm-teleport-request"),no_request);
        grey(control("dm-invitation-accept"),no_answer);
        any=any || silent || no_request || no_answer;
    }
    rlv_direct_locked_=any;
}
}
