// Chat translation in the HUD: the Translation window opened from the dock, the language field beside the
// chat bar and in each DM window, and the hand-off of chat to and from translate::Service.
// Incoming chat from avatars is translated into the Windows language and shown after the original.
// Outgoing chat is replaced by its translation when a language is set; only the translation is sent.
#include "ui.h"
#include "spell_check.h"
#include "ui_elements.h"
#include "rlv_chat.h"
#include "session_gate.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <cstdio>
namespace prism {
namespace {
constexpr const char* enabled_key="translate-enabled";
constexpr const char* local_key="translate-local";
constexpr const char* people_key="translate-people";

Rml::ElementFormControlInput* input(Rml::Element* element) {return dynamic_cast<Rml::ElementFormControlInput*>(element);}
Rml::ElementFormControl* any_field(Rml::Element* element) {return text_field(element);}
std::string gigabytes(std::uint64_t bytes) {char text[32];std::snprintf(text,sizeof(text),"%.2f GB",double(bytes)/1e9);return text;}
std::string megabytes(std::uint64_t bytes) {char text[32];std::snprintf(text,sizeof(text),"%.1f MB",double(bytes)/1e6);return text;}
// "/me waves" is sent and shown as an emote: only the words after it are translated.
std::string_view emote_prefix(std::string_view text) {return text.starts_with("/me ") || text.starts_with("/me'")?text.substr(0,3):std::string_view{};}
}

void Ui::bind_translate(Rml::ElementDocument* document) {
    document->GetElementById("dock-translate")->AddEventListener("click",this);
    document->GetElementById("translate")->AddEventListener("windowclose",this);
    document->GetElementById("translate-enabled")->AddEventListener("change",this);
    for(const char* event:{"change","blur"})document->GetElementById("chat-translate")->AddEventListener(event,this);
    if(!translator_) {
        translator_=std::make_unique<translate::Service>();
        if(UserPrefs::Get(enabled_key,false))translator_->set_enabled(true);
    }
    translate_shown_.clear();
}

void Ui::bind_direct_translate(const session::Uuid& peer,UiWindow* window) {
    auto* field=input(window->GetElementById("dm-translate-"+session::inventory_uuid(peer)));
    if(!field)return;
    const auto saved=translate_peers_.find(peer);
    field->SetValue(saved==translate_peers_.end()?"":saved->second);
    field->SetClass("gone",!translator_ || !translator_->enabled());
    for(const char* event:{"change","blur"})field->AddEventListener(event,this);
}

void Ui::sync_translate_account() {
    if(!session_)return;
    const auto agent=session_->hover_height().avatar;
    if(agent==session::Uuid{})return;
    const auto account=session::inventory_uuid(agent);
    if(account==translate_account_)return;
    translate_account_=account;
    translate_local_=UserPrefs::GetForAccount(account,local_key,std::string{});
    if(!translate::find_language(translate_local_))translate_local_.clear();
    translate_peers_.clear();
    for(const auto& [id,language]:UserPrefs::GetForAccount(account,people_key,nlohmann::json::object()).items()) {
        const auto peer=session::parse_uuid(id);
        if(peer && language.is_string() && translate::find_language(language.get<std::string>()))translate_peers_[*peer]=language.get<std::string>();
    }
    apply_translate_fields();
}

void Ui::apply_translate_fields() {
    if(!document_)return;
    const bool on=translator_ && translator_->enabled();
    auto* chat=input(kept_element("chat-translate"));
    if(context_->GetFocusElement()!=chat){chat->SetValue(translate_local_);chat->SetClass("invalid",false);}
    chat->SetClass("gone",!on);
    kept_element("chat-bar")->SetClass("translating",on);
    kept_element("dm-live-chiclets")->SetClass("translating",on);
    for(auto& [peer,conversation]:direct_messages_) {
        if(!conversation.window)continue;
        auto* field=input(conversation.window->GetElementById("dm-translate-"+session::inventory_uuid(peer)));
        if(!field)continue;
        field->SetClass("gone",!on);
        if(context_->GetFocusElement()!=field) {
            const auto saved=translate_peers_.find(peer);
            field->SetValue(saved==translate_peers_.end()?"":saved->second);field->SetClass("invalid",false);
        }
    }
}

void Ui::set_translate_enabled(bool on) {
    if(!translator_ || translator_->enabled()==on)return;
    translator_->set_enabled(on);
    UserPrefs::Save(enabled_key,on);
    update_translate();
    apply_translate_fields();
}

void Ui::render_translate() {
    if(!document_ || !translator_)return;
    const auto status=translator_->status();
    const bool on=translator_->enabled();
    auto* checkbox=kept_element("translate-enabled");
    if(on!=checkbox->HasAttribute("checked")){if(on)checkbox->SetAttribute("checked","");else checkbox->RemoveAttribute("checked");}
    std::string about="Chat from other people is translated into "+std::string(translate::system_language().name)+
        ", your Windows language, and shown after the original. To send in another language, set it beside the chat bar or in a conversation window.";
    if(!translator_->model_installed())about+=" Turning this on downloads the translation model once (2.5 GB). It runs on this computer; chat is never sent anywhere to be translated.";
    else about+=" The model runs on this computer; chat is never sent anywhere to be translated.";
    text("translate-about",about);
    using translate::State;
    std::string state;
    switch(status.state) {
        case State::off: state="Off";break;
        case State::ready: state="Ready";break;
        default: state=status.message.empty()?"Starting":status.message;break;
    }
    auto* dot=kept_element("translate-dot");
    dot->SetClass("busy",status.state==State::downloading || status.state==State::verifying || status.state==State::starting);
    dot->SetClass("ready",status.state==State::ready);
    dot->SetClass("error",status.state==State::error);
    kept_element("translate-state-text")->SetClass("error",status.state==State::error);
    text("translate-state-text",state);
    const bool progress=(status.state==State::downloading || status.state==State::verifying) && status.total>0;
    kept_element("translate-progress")->SetClass("gone",!progress);
    kept_element("translate-progress-text")->SetClass("gone",!progress);
    if(progress) {
        const double fraction=std::min(1.0,double(status.received)/double(status.total));
        kept_element("translate-progress-fill")->SetProperty("width",std::to_string(fraction*100.0)+"%");
        const bool large=status.total>(1ull<<30);
        text("translate-progress-text",(large?gigabytes(status.received)+" of "+gigabytes(status.total):megabytes(status.received)+" of "+megabytes(status.total))+
             " ("+std::to_string(int(fraction*100.0))+"%)");
    }
}

void Ui::update_translate() {
    if(!translator_)return;
    sync_translate_account();
    for(const auto& result:translator_->poll())finish_translation(result);
    const auto status=translator_->status();
    auto shown=std::to_string(int(status.state))+status.message+std::to_string(status.total?status.received*1000/status.total:0)+(translator_->enabled()?"1":"0");
    if(shown!=translate_shown_){translate_shown_=std::move(shown);render_translate();apply_translate_fields();}
}

bool Ui::translate_key(UINT message,WPARAM key,LPARAM flags) {
    auto* focus=context_->GetFocusElement();
    if(!focus || (message!=WM_KEYDOWN && message!=WM_KEYUP) || (key!=VK_RETURN && key!=VK_ESCAPE))return false;
    const auto& id=focus->GetId();
    const bool chat=id=="chat-translate",direct=id.starts_with("dm-translate-");
    if(!chat && !direct)return false;
    if(message==WM_KEYDOWN && !(flags & (LPARAM(1)<<30))) {
        if(key==VK_RETURN) {
            suppress_chat_return_=true;
            // Enter returns to the message the language is for; leaving the field saves it.
            auto* draft=chat?kept_element("chat-input"):kept_element("dm-live-draft-"+id.substr(std::string_view("dm-translate-").size()));
            if(!draft || !draft->Focus(true))document_->Focus();
        } else document_->Focus();
    }
    return true;
}

bool Ui::translate_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();
    const auto& id=element->GetId();
    const auto type=event.GetType();
    if(id=="dock-translate" && type=="click"){if(restore_window("translate"))return true;translate_visible_=!translate_visible_;translate_shown_.clear();apply_settings();return true;}
    if(id=="translate" && type=="windowclose"){translate_visible_=false;apply_settings();return true;}
    if(id=="translate-enabled" && type=="change"){set_translate_enabled(element->HasAttribute("checked"));return true;}
    const bool chat=id=="chat-translate",direct=id.starts_with("dm-translate-");
    if(!chat && !direct)return false;
    auto* field=input(element);
    const auto value=field->GetValue();
    const auto language=translate::find_language(value);
    const bool empty=value.find_first_not_of(" \t")==Rml::String::npos;
    if(type=="change"){field->SetClass("invalid",!empty && !language);return true;}
    if(type!="blur")return true;
    // Leaving the field saves a known language under its name, or clears it.
    const std::string saved=language?std::string(language->name):std::string{};
    if(language)field->SetValue(saved);
    field->SetClass("invalid",!empty && !language);
    if(chat) {
        translate_local_=saved;
        if(!translate_account_.empty())UserPrefs::SaveForAccount(translate_account_,local_key,translate_local_);
        if(!empty && !language)text("chat-status","Unknown language \""+value+"\". Chat is sent as typed.");
        else text("chat-status","");
        return true;
    }
    const auto peer=session::parse_uuid(id.substr(std::string_view("dm-translate-").size()));
    if(!peer)return true;
    if(saved.empty())translate_peers_.erase(*peer);else translate_peers_[*peer]=saved;
    if(!translate_account_.empty()) {
        auto people=nlohmann::json::object();
        for(const auto& [who,name]:translate_peers_)people[session::inventory_uuid(who)]=name;
        UserPrefs::SaveForAccount(translate_account_,people_key,people);
    }
    return true;
}

bool Ui::translate_outgoing_chat(const std::string& message) {
    if(!translator_ || !translator_->enabled() || translate_local_.empty())return false;
    const auto language=translate::find_language(translate_local_);
    if(!language)return false;
    const auto prefix=emote_prefix(message);
    // A translation could lose the brackets that let a line through RLV.
    if(rlv_ && rlv_->any() && rlv::out_of_character(message))return false;
    // Other commands (channels, gestures) go out unchanged.
    if(message.starts_with('/') && prefix.empty())return false;
    const auto id=translate_next_++;
    translate_jobs_[id]={TranslateJob::Kind::chat_out,0,{},0,message,std::string(prefix)};
    translator_->submit({id,message.substr(prefix.size()),*language,translate::system_language()});
    return true;
}

bool Ui::translate_outgoing_dm(const session::Uuid& peer,const std::string& message) {
    if(!translator_ || !translator_->enabled())return false;
    const auto saved=translate_peers_.find(peer);
    if(saved==translate_peers_.end())return false;
    const auto language=translate::find_language(saved->second);
    if(!language)return false;
    const auto id=translate_next_++;
    translate_jobs_[id]={TranslateJob::Kind::dm_out,0,peer,0,message,{}};
    translator_->submit({id,message,*language,translate::system_language()});
    return true;
}

void Ui::translate_incoming_chat(ChatLine& line) {
    const auto& chat=line.chat;
    // Our own chat sent as a translation comes back from the region: show what was typed beside it.
    if(!translate_echoes_.empty() && session_ && chat.source==session_->hover_height().avatar) {
        const auto echo=std::find_if(translate_echoes_.begin(),translate_echoes_.end(),[&](const auto& entry){return entry.first==chat.message;});
        if(echo!=translate_echoes_.end()){line.original=echo->second;translate_echoes_.erase(translate_echoes_.begin(),echo+1);return;}
    }
    if(!translator_ || !translator_->enabled())return;
    // Avatars only: object chat is often machine text, and there is a lot of it. Typing notices have no text.
    if(chat.source_type!=1 || chat.type==4 || chat.type==5 || chat.message.empty())return;
    if(session_ && chat.source==session_->hover_height().avatar)return;
    const auto prefix=emote_prefix(chat.message);
    const auto id=translate_next_++;
    translate_jobs_[id]={TranslateJob::Kind::chat_in,line.serial,{},0,chat.message,std::string(prefix)};
    translator_->submit({id,chat.message.substr(prefix.size()),translate::system_language(),{}});
}

void Ui::translate_incoming_dm(const session::Uuid& peer,const DirectConversation& conversation) {
    if(!translator_ || !translator_->enabled() || conversation.messages.empty())return;
    const auto& message=conversation.messages.back().second;
    if(message.empty())return;
    const auto id=translate_next_++;
    translate_jobs_[id]={TranslateJob::Kind::dm_in,0,peer,conversation.messages.size()-1,message,{}};
    translator_->submit({id,message,translate::system_language(),{}});
}

void Ui::finish_translation(const translate::Result& result) {
    const auto found=translate_jobs_.find(result.id);
    if(found==translate_jobs_.end())return;
    const auto job=std::move(found->second);
    translate_jobs_.erase(found);
    using Kind=TranslateJob::Kind;
    if(job.kind==Kind::chat_out) {
        if(!result.ok) {
            text("chat-status","Not sent: "+result.error);
            auto* chat=input(kept_element("chat-input"));
            if(chat->GetValue().empty())chat->SetValue(job.original);
            return;
        }
        const bool sent=session_state_==session::State::online && send_chat_(job.prefix+result.text);
        // An object may have forbidden it while it was being translated: then it goes back to the chat bar.
        const bool silenced=!sent && rlv_silences(job.prefix+result.text);
        text("chat-status",sent?std::string():silenced?std::string(session::gate_refusal):std::string("Message not sent"));
        if(silenced)if(auto* chat=input(kept_element("chat-input"));chat->GetValue().empty())chat->SetValue(job.original);
        if(sent && result.translated) {
            if(translate_echoes_.size()>=16)translate_echoes_.pop_front();
            translate_echoes_.emplace_back(job.prefix+result.text,job.original.substr(job.prefix.size()));
        }
        return;
    }
    if(job.kind==Kind::chat_in) {
        if(!result.ok || !result.translated)return;
        for(auto& line:chat_history_)if(line.serial==job.chat) {
            line.translation=result.source+": "+result.text;
            render_chat();
            break;
        }
        return;
    }
    const auto conversation_it=direct_messages_.find(job.peer);
    if(conversation_it==direct_messages_.end())return;
    auto& conversation=conversation_it->second;
    if(job.kind==Kind::dm_out) {
        if(!conversation.window)return;
        auto* status=conversation.window->GetElementById("dm-live-status-"+session::inventory_uuid(job.peer));
        auto* draft=any_field(conversation.window->GetElementById("dm-live-draft-"+session::inventory_uuid(job.peer)));
        if(!result.ok || !session_ || !session_->send_direct_message(job.peer,result.text)) {
            text(status,result.ok?"Message not sent":"Not sent: "+result.error);
            if(draft && draft->GetValue().empty())draft->SetValue(job.original);
            return;
        }
        if(ui_sound_)ui_sound_(UiSound::dm_send);
        if(result.translated)conversation.originals[conversation.messages.size()]=job.original;
        conversation.messages.emplace_back(true,result.text);
        conversation.scroll_at_bottom=true;conversation.stick_until=std::chrono::steady_clock::now()+std::chrono::milliseconds(700);
        text(status,"");
        render_direct_messages();
        return;
    }
    // An incoming DM: its bubble gains the translation, if the conversation still shows that message.
    if(!result.ok || !result.translated || job.index>=conversation.messages.size() || conversation.messages[job.index].second!=job.original)return;
    // Kept beside the message, not in it: shown in its own colour, and the saved history keeps what was said.
    const auto translation="("+result.source+": "+result.text+")";
    conversation.translations[job.index]=translation;
    if(job.index<conversation.rendered_messages && conversation.window) {
        Rml::ElementList bubbles;
        if(auto* history=conversation.window->GetElementById("dm-live-history"+conversation.window->GetId().substr(std::string_view("dm-live").size())))
            history->GetElementsByClassName(bubbles,"dm-message");
        for(auto* bubble:bubbles)if(bubble->GetAttribute<int>("data-msg",-1)==int(job.index)) {
            remember_direct_scroll(conversation);
            add_direct_translation(bubble,translation);
            conversation.scroll_pending=true;
            break;
        }
    }
}

}
