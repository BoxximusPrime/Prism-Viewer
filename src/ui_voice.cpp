// Voice in the interface (doc/voice.md): Settings > Voice, the chat bar's microphone, and the dot and waves above
// the name of someone in voice.
#include "ui.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <charconv>
#include <cmath>
namespace prism {
namespace {
constexpr const char* voice_enabled_key="voice.enabled";
constexpr const char* voice_input_key="voice.input_device";
constexpr const char* voice_output_key="voice.output_device";
constexpr const char* voice_gain_key="voice.input_gain_db";
constexpr const char* voice_volumes_key="voice.volumes";
std::string two_places(float value) {char text[32];std::snprintf(text,sizeof text,"%.2f",value);return text;}
std::string decibels(float value) {char text[32];std::snprintf(text,sizeof text,"%+.0f dB",value);return value==0 ? std::string("0 dB") : std::string(text);}
// Sets an element's opacity when it moves by more than a step, so a steady level restyles nothing.
void set_opacity(Rml::Element* element,float value) {
    const int step=int(std::lround(std::clamp(value,0.f,1.f)*20.f));
    if (element->GetAttribute<int>("data-opacity",-1)==step) return;
    element->SetAttribute("data-opacity",step);element->SetProperty("opacity",two_places(float(step)/20.f));
}
// The waves beside a voice dot: the first lights with any speech, the rest as the level rises.
void set_waves(Rml::Element* parent,float level,bool shown) {
    const float count=shown ? voice::wave_count(level) : 0.f;
    int wave=0;
    for (int i=0;i<parent->GetNumChildren();++i) if (auto* child=parent->GetChild(i);child->IsClassSet("voice-wave")) set_opacity(child,std::clamp(count-float(wave++),0.f,1.f));
}
}

void Ui::bind_voice(Rml::ElementDocument* document) {
    for (const char* id:{"voice-enabled","voice-input-device","voice-output-device","voice-input-gain","avatar-voice-volume"}) document->GetElementById(id)->AddEventListener("change",this);
    for (const char* id:{"chat-voice","avatar-voice-mute"}) document->GetElementById(id)->AddEventListener("click",this);
    voice_settings_.enabled=UserPrefs::Get(voice_enabled_key,true);
    voice_settings_.input=UserPrefs::Get(voice_input_key,std::string{});
    voice_settings_.output=UserPrefs::Get(voice_output_key,std::string{});
    const float gain=UserPrefs::Get(voice_gain_key,0.f);
    voice_settings_.input_gain_db=std::isfinite(gain) ? std::clamp(std::round(gain),-12.f,24.f) : 0.f;
    voice_syncing_=true;
    auto* enabled=document->GetElementById("voice-enabled");
    if (voice_settings_.enabled) enabled->SetAttribute("checked",""); else enabled->RemoveAttribute("checked");
    static_cast<Rml::ElementFormControlInput*>(document->GetElementById("voice-input-gain"))->SetValue(std::to_string(int(voice_settings_.input_gain_db)));
    voice_syncing_=false;
    document->GetElementById("voice-input-gain-value")->SetInnerRML(decibels(voice_settings_.input_gain_db));
    // The device lists are filled again for the new document.
    voice_devices_revision_=UINT32_MAX;chat_nearby_.shown.clear();
}

void Ui::update_voice_devices() {
    const auto& devices=voice_status_.devices;
    const auto revision=devices ? devices->revision : 0u;
    if (revision==voice_devices_revision_) return;
    voice_devices_revision_=revision;
    voice_syncing_=true;
    for (const bool input:{true,false}) {
        auto* select=static_cast<Rml::ElementFormControlSelect*>(kept_element(input ? "voice-input-device" : "voice-output-device"));
        const auto& chosen=input ? voice_settings_.input : voice_settings_.output;
        select->RemoveAll();
        select->Add("Windows default","");
        bool listed=chosen.empty();
        if (devices) for (const auto& device:input ? devices->inputs : devices->outputs) {
            select->Add(Rml::StringUtilities::EncodeRml(device.name),device.id);listed|=device.id==chosen;
        }
        // A device that is unplugged stays chosen, so it is used again when it comes back; Windows' default is used meanwhile.
        if (!listed) select->Add(input ? "Saved microphone (not connected)" : "Saved speakers (not connected)",chosen);
        select->SetValue(chosen);
    }
    voice_syncing_=false;
}

bool Ui::voice_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();
    if (!element) return false;
    // A click on the chat bar's microphone mutes it, and push-to-talk with it, until it is clicked again.
    if (event.GetType()=="click" && element->GetId()=="chat-voice") {
        voice_muted_=!voice_muted_;
        element->SetClass("muted",voice_muted_);
        element->SetAttribute("title",voice_muted_ ? "Microphone muted: click to unmute" : "Mute your microphone");
        return true;
    }
    const auto& id=element->GetId();
    // The avatar menu's slider, and its speaker: silent, and back to normal.
    if (id=="avatar-voice-mute" || id=="avatar-voice-volume") {
        const auto person=session::parse_uuid(kept_element("avatar-menu")->GetAttribute<Rml::String>("data-avatar",""));
        if (!person || voice_syncing_) return true;
        const auto known=voice_volumes_.find(*person);
        int percent=known==voice_volumes_.end() ? 100 : known->second;
        if (id=="avatar-voice-mute") percent=percent ? 0 : 100;
        else {
            float value=100;const auto written=static_cast<Rml::ElementFormControlInput*>(element)->GetValue();
            if (std::from_chars(written.data(),written.data()+written.size(),value).ec!=std::errc{} || !std::isfinite(value)) return true;
            percent=int(std::lround(value));
        }
        set_voice_volume(*person,percent);
        return true;
    }
    if (event.GetType()!="change") return false;
    if (id!="voice-enabled" && id!="voice-input-device" && id!="voice-output-device" && id!="voice-input-gain") return false;
    if (voice_syncing_) return true;
    if (id=="voice-enabled") {
        voice_settings_.enabled=element->HasAttribute("checked");UserPrefs::Save(voice_enabled_key,voice_settings_.enabled);
    } else if (id=="voice-input-device" || id=="voice-output-device") {
        const bool input=id=="voice-input-device";
        auto& chosen=input ? voice_settings_.input : voice_settings_.output;
        chosen=static_cast<Rml::ElementFormControlSelect*>(element)->GetValue();
        UserPrefs::Save(input ? voice_input_key : voice_output_key,chosen);
    } else {
        const auto value=static_cast<Rml::ElementFormControlInput*>(element)->GetValue();
        float gain=0;const auto parsed=std::from_chars(value.data(),value.data()+value.size(),gain);
        if (parsed.ec==std::errc{} && std::isfinite(gain)) {
            voice_settings_.input_gain_db=std::clamp(std::round(gain),-12.f,24.f);UserPrefs::Save(voice_gain_key,voice_settings_.input_gain_db);
            kept_element("voice-input-gain-value")->SetInnerRML(decibels(voice_settings_.input_gain_db));
        }
    }
    return true;
}

std::map<session::Uuid,float> Ui::voice_gains() {
    if (voice_volumes_account_!=notifications_account_) {
        save_voice_volumes();
        voice_volumes_account_=notifications_account_;voice_volumes_.clear();
        for (const auto& [id,percent]:UserPrefs::GetForAccount(voice_volumes_account_,voice_volumes_key,std::map<std::string,int>{}))
            if (const auto uuid=session::parse_uuid(id)) voice_volumes_[*uuid]=std::clamp(percent,0,200);
    }
    std::map<session::Uuid,float> gains;
    for (const auto& [id,percent]:voice_volumes_) gains.emplace(id,float(percent)/100.f);
    return gains;
}
void Ui::set_voice_volume(const session::Uuid& id,int percent) {
    percent=std::clamp(percent,0,200);
    if (percent==100) voice_volumes_.erase(id);else voice_volumes_[id]=percent;
    voice_volumes_changed_=std::chrono::steady_clock::now();
    show_avatar_voice();
}
void Ui::save_voice_volumes() {
    if (voice_volumes_changed_==std::chrono::steady_clock::time_point{}) return;
    voice_volumes_changed_={};
    if (voice_volumes_account_.empty()) return;
    std::map<std::string,int> saved;for (const auto& [id,percent]:voice_volumes_) saved.emplace(session::inventory_uuid(id),percent);
    UserPrefs::SaveForAccount(voice_volumes_account_,voice_volumes_key,saved);
}
// The slider at the foot of an open avatar menu shows when the person's voice dot would, and never on your own.
void Ui::show_avatar_voice() {
    auto* menu=kept_element("avatar-menu");
    if (menu->IsClassSet("gone")) return;
    const auto person=session::parse_uuid(menu->GetAttribute<Rml::String>("data-avatar",""));
    const bool shown=person && *person!=voice_self_ && voice_status_.available && voice_status_.enabled && voice_status_.participants.contains(*person);
    auto* row=kept_element("avatar-voice");
    if (row->IsClassSet("gone")==shown) row->SetClass("gone",!shown);
    if (!shown) return;
    const auto known=voice_volumes_.find(*person);
    const int percent=known==voice_volumes_.end() ? 100 : known->second;
    const auto label=std::to_string(percent)+"%";
    kept_element("avatar-voice-mute")->SetClass("muted",percent==0);
    auto* slider=static_cast<Rml::ElementFormControlInput*>(kept_element("avatar-voice-volume"));
    float held=0;const auto value=slider->GetValue();std::from_chars(value.data(),value.data()+value.size(),held);
    if (int(std::lround(held))!=percent) {voice_syncing_=true;slider->SetValue(std::to_string(percent));voice_syncing_=false;}
    text("avatar-voice-value",label);
}

void Ui::set_voice(const voice::Status& status,const session::Uuid& self) {
    voice_status_=voice_sample_ ? *voice_sample_ : status;voice_self_=self;
    if (!document_) return;
    if (voice_volumes_changed_!=std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now()-voice_volumes_changed_>std::chrono::milliseconds(600)) save_voice_volumes();
    show_avatar_voice();
    if (chat_nearby_shown()) update_people_voice(chat_nearby_);
    for (auto& [id,room]:group_chats_) if (room.window && room.window->IsOpen() && room.people_shown) update_people_voice(room.people);
    update_voice_devices();
    const bool on=status.available && status.enabled;
    const bool here=status.not_allowed.empty(); // the region and parcel allow voice
    const bool talking=on && here && status.talking && status.capturing;
    // The chat bar: shown while voice is on; green while talking, red while the microphone clips, waves for the level.
    auto* bar=kept_element("chat-voice");
    bar->SetClass("gone",!on);bar->SetClass("muted",voice_muted_);bar->SetClass("unavailable",!here);
    const char* title=!here ? "Voice is turned off here" : voice_muted_ ? "Microphone muted: click to unmute" : "Mute your microphone";
    if (bar->GetAttribute<Rml::String>("title","")!=title) bar->SetAttribute("title",title);
    bar->SetClass("talking",talking);bar->SetClass("clipping",talking && status.input.clipping);
    set_waves(bar,status.input.level,talking);
    // Settings: the level whether or not push-to-talk is held, so the microphone can be tried there.
    // The bar is coloured by the zone it reaches (see settings.rcss): yellow from 0.8 (-12 dBFS), red from 0.9 or when clipping.
    // Only while its page shows: the fill's width is a layout property, and a change of it lays out the whole HUD. With the
    // microphone open it changed on a quarter to six in ten of all frames, Settings closed, 2.5 ms each (2026-12-06).
    const bool metering=on && status.capturing && settings_visible_ && settings_page_=="voice";
    const float level=metering ? status.input.level : 0.f;
    const bool clipping=metering && (status.input.clipping || level>=.9f), warning=!clipping && level>=.8f;
    auto* meter=kept_element("voice-meter");
    const auto set_percent=[](Rml::Element* element,const char* property,float value) {
        const int percent=int(std::lround(std::clamp(value,0.f,1.f)*100.f));
        if (element->GetAttribute<int>("data-percent",-1)!=percent) {element->SetAttribute("data-percent",percent);element->SetProperty(property,std::to_string(percent)+"%");}
    };
    set_percent(kept_element("voice-meter-fill"),"width",level);
    meter->SetClass("clipping",clipping);meter->SetClass("warning",warning);
    // A mark at the highest level of the last second and a half, so the loudest syllables can be read off the bar.
    const auto now=std::chrono::steady_clock::now();
    const float dt=voice_meter_time_==std::chrono::steady_clock::time_point{} ? 0.f : std::min(1.f,std::chrono::duration<float>(now-voice_meter_time_).count());
    voice_meter_time_=now;
    if (level>=voice_peak_hold_) {voice_peak_hold_=level;voice_peak_time_=now;}
    else if (now-voice_peak_time_>std::chrono::milliseconds(1500)) voice_peak_hold_=std::max(level,voice_peak_hold_-dt*.5f);
    auto* peak=kept_element("voice-meter-peak");
    set_percent(peak,"left",voice_peak_hold_);
    const bool peak_shown=metering && voice_peak_hold_>.02f;
    if (peak->IsClassSet("shown")!=peak_shown) {peak->SetClass("shown",peak_shown);peak->SetProperty("opacity",peak_shown ? "0.9" : "0");}
    auto* state=kept_element("voice-meter-state");
    state->SetClass("clipping",clipping);
    text(state,clipping ? "Too loud" : warning ? "Loud" : "");
    std::string message;
    if (status.starting) message="Starting voice...";
    else if (!status.available || !status.error.empty()) message=status.error.empty() ? "Voice is unavailable." : status.error;
    else if (!status.enabled) message="Voice chat is off.";
    else if (!status.not_allowed.empty()) message=status.not_allowed;
    else if (!status.capturing) message="Waiting for the microphone...";
    else if (status.connected) message="Connected to voice.";
    text("voice-status",message);
}

void Ui::update_nameplate_voice(Rml::Element* panel,const session::Uuid& id) {
    // Your own dot follows your microphone (it shows while your microphone is open, connected or not); everyone
    // else's follows what the voice server reports.
    const bool on=voice_status_.available && voice_status_.enabled;
    // Where voice is off, no one is in voice: your own dot goes too.
    const bool self=id==voice_self_ && on && voice_status_.capturing && voice_status_.not_allowed.empty();
    const auto other=on && !self ? voice_status_.participants.find(id) : voice_status_.participants.end();
    const bool shown=self || other!=voice_status_.participants.end();
    Rml::Element* indicator=nullptr;
    for (int i=panel->GetNumChildren()-1;i>=0 && !indicator;--i) if (panel->GetChild(i)->IsClassSet("nameplate-voice")) indicator=panel->GetChild(i);
    if (!shown) {if (indicator) indicator->SetClass("gone",true);return;}
    if (!indicator) {
        auto element=document_->CreateElement("div");element->SetClass("nameplate-voice",true);
        for (const char* source:{"voice-dot.png","voice-wave-1.png","voice-wave-2.png","voice-wave-3.png"}) {
            auto image=document_->CreateElement("img");image->SetAttribute("src",source);
            image->SetClass(std::string_view(source).starts_with("voice-dot") ? "voice-dot" : "voice-wave",true);element->AppendChild(std::move(image));
        }
        indicator=panel->AppendChild(std::move(element));
    }
    const bool talking=self ? voice_status_.talking : other->second.speaking;
    const auto& speech=self ? voice_status_.input : other->second.speech;
    indicator->SetClass("gone",false);
    indicator->SetClass("clipping",talking && speech.clipping);
    set_waves(indicator,speech.level,talking);
}
}
