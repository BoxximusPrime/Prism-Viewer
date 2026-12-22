#include "ui.h"
#include "ui_elements.h"
#include "avatar_frame.h"
#include "shoe_height.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <stdexcept>
namespace prism {
namespace {
std::optional<float> parse_height(std::string_view text,float limit=3.f) {
    const auto first=text.find_first_not_of(" \t\r\n");if(first==text.npos)return {};
    text=text.substr(first,text.find_last_not_of(" \t\r\n")-first+1);if(text.starts_with('+'))text.remove_prefix(1);
    float value=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if(parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || !std::isfinite(value) || value< -limit || value>limit)return {};
    return std::round(value*1000.f)/1000.f;
}
// The extra offset added to a height from shoes, as the reference viewer allows it: up to 5 cm either way.
constexpr float shoe_extra_limit=.05f;
std::string shoe_failure(avatar::SoleMeasurement::Error error) {
    using Error=avatar::SoleMeasurement::Error;
    switch(error) {
    case Error::unavailable: return "Your avatar is not loaded yet. Try again in a moment.";
    case Error::seated: return "Stand up first: the height is measured standing.";
    case Error::moving: return "Stand still on the ground first. Your standing animation can keep playing.";
    case Error::detached: return "That attachment is no longer worn.";
    case Error::not_loaded: return "The attachment has not finished loading. Wait for it to appear and try again.";
    case Error::no_geometry: return "This attachment shows nothing to stand on. Show the foot or shoe style you want and try again.";
    case Error::no_ground: return "No level ground under your avatar. Stand on a level surface and try again.";
    case Error::none: break;
    }
    return {};
}
std::string format_height(float value) {
    char text[32];const auto encoded=std::to_chars(std::begin(text),std::end(text),value,std::chars_format::fixed,3);return {text,encoded.ptr};
}
}
void Ui::bind_hover_height(Rml::ElementDocument* document) {
    document->GetElementById("avatar-hover-height")->AddEventListener("click",this);
    document->GetElementById("hover-height")->AddEventListener("windowclose",this);
    for(const char* id:{"hover-height-slider","hover-height-value"})document->GetElementById(id)->AddEventListener("change",this);
    document->GetElementById("hover-height-value")->AddEventListener("blur",this);
    document->GetElementById("hover-shoes-apply")->AddEventListener("click",this);
    document->GetElementById("hover-sit-zero")->AddEventListener("change",this);
    if(sit_hover_zero_)document->GetElementById("hover-sit-zero")->SetAttribute("checked","");else document->GetElementById("hover-sit-zero")->RemoveAttribute("checked");
    for(const char* id:{"hover-shoes-list","hover-shoes-extra"})document->GetElementById(id)->AddEventListener("change",this);
}
void Ui::load_sit_hover() {
    sit_hover_zero_=UserPrefs::Get("avatar.hover_zero_when_sitting",true);
    sit_hover_restore_.reset();
    if(const auto saved=UserPrefs::GetForAccount(notifications_account_,"hover.restore_after_sit",nlohmann::json());saved.is_number())sit_hover_restore_=saved.get<float>();
    if(document_)if(auto* box=kept_element("hover-sit-zero")){if(sit_hover_zero_)box->SetAttribute("checked","");else box->RemoveAttribute("checked");}
}
void Ui::save_sit_hover_restore() {
    if(notifications_account_.empty())return;
    UserPrefs::SaveForAccount(notifications_account_,"hover.restore_after_sit",sit_hover_restore_ ? nlohmann::json(*sit_hover_restore_) : nlohmann::json());
}
// Seated on an object: hover height goes to 0 once it is known; standing (for over a second, so a region crossing that
// loses the seat for a moment does not count) puts the saved height back.
void Ui::update_sit_hover() {
    if(!session_)return;
    const auto now=std::chrono::steady_clock::now();
    const bool seated=stand_target_.has_value();
    if(seated){sit_hover_stood_={};if(!sit_hover_seated_){sit_hover_seated_=true;sit_hover_pending_=sit_hover_zero_;}}
    else if(sit_hover_seated_) {
        if(sit_hover_stood_==std::chrono::steady_clock::time_point{})sit_hover_stood_=now;
        if(now-sit_hover_stood_>std::chrono::milliseconds(1500)){sit_hover_seated_=false;sit_hover_pending_=false;}
    }
    const auto state=session_->hover_height();
    if(!state.available || !state.height)return;
    if(sit_hover_seated_ && sit_hover_pending_) {
        sit_hover_pending_=false;
        // The standing height is kept even when it is 0, as a seat's height may be adjusted while sitting.
        if(!sit_hover_restore_) {
            sit_hover_restore_=*state.height;save_sit_hover_restore();
            if(*state.height==0.f || session_->set_hover_height(0.f)){if(hover_visible_)sync_hover_height(0.f);}
            else {sit_hover_restore_.reset();save_sit_hover_restore();}
        }
    } else if(!sit_hover_seated_ && sit_hover_restore_) {
        if(session_->set_hover_height(*sit_hover_restore_)){if(hover_visible_)sync_hover_height(*sit_hover_restore_);sit_hover_restore_.reset();save_sit_hover_restore();}
    }
}
void Ui::shoe_status(const std::string& value,bool error) {
    if(!document_)return;
    text("hover-shoes-status",value);kept_element("hover-shoes-status")->SetClass("error",error);
}
void Ui::update_shoe_controls() {
    if(!document_)return;
    const bool available=session_ && session_->hover_height().available;
    auto* list=static_cast<Rml::ElementFormControlSelect*>(kept_element("hover-shoes-list"));
    auto* apply=kept_element("hover-shoes-apply");
    const bool ready=available && !shoe_measuring_ && !shoe_request_ && !list->GetValue().empty();
    if(ready)apply->RemoveAttribute("disabled");else apply->SetAttribute("disabled","");
    for(auto* element:{static_cast<Rml::Element*>(list),kept_element("hover-shoes-extra")}) {
        if(available && !shoe_choices_.empty())element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");
    }
}
void Ui::set_worn_attachments(std::span<const avatar::WornAttachment> worn) {
    if(!document_)return;
    std::vector<ShoeChoice> choices;choices.reserve(worn.size());
    for(const auto& item:worn) {
        ShoeChoice choice;choice.local_id=item.local_id;choice.point=item.point;
        if(item.item!=session::Uuid{} && inventory_model_)
            if(const auto found=inventory_model_->attachment(session::inventory_uuid(item.item)))choice.name=found->name;
        choice.footwear=avatar::likely_footwear(choice.name);
        choices.push_back(std::move(choice));
    }
    // Likely footwear first, then by name, as the reference viewer lists them.
    std::stable_sort(choices.begin(),choices.end(),[](const ShoeChoice& a,const ShoeChoice& b) {
        if(a.footwear!=b.footwear)return a.footwear;
        return std::lexicographical_compare(a.name.begin(),a.name.end(),b.name.begin(),b.name.end(),
            [](char x,char y){return std::tolower(static_cast<unsigned char>(x))<std::tolower(static_cast<unsigned char>(y));});
    });
    if(choices==shoe_choices_)return;
    auto* list=static_cast<Rml::ElementFormControlSelect*>(kept_element("hover-shoes-list"));
    const auto previous=list->GetValue();
    list->RemoveAll();
    if(choices.empty())list->Add("No attachments worn","");
    else if(!choices.front().footwear)list->Add("Choose your shoes","");
    bool kept=false;
    for(const auto& choice:choices) {
        const auto value=std::to_string(choice.local_id);kept=kept || value==previous;
        const auto name=choice.name.empty() ? std::string("Unnamed attachment") : choice.name;
        list->Add("<span class=\""+std::string(choice.footwear ? "shoe-footwear" : "shoe-other")+"\">"+Rml::StringUtilities::EncodeRml(name)+
                  "</span> <span class=\"shoe-point\">("+Rml::StringUtilities::EncodeRml(choice.point)+")</span>",value);
    }
    // Keep the choice made; otherwise the first likely footwear, or nothing.
    list->SetValue(kept ? previous : !choices.empty() && choices.front().footwear ? std::to_string(choices.front().local_id) : std::string());
    shoe_choices_=std::move(choices);
    update_shoe_controls();
}
void Ui::finish_shoe_height(const avatar::SoleMeasurement& measured) {
    if(!shoe_measuring_)return;
    shoe_measuring_=0;update_shoe_controls();
    if(measured.error!=avatar::SoleMeasurement::Error::none) {shoe_status(shoe_failure(measured.error),true);return;}
    const float height=std::round((measured.hover()+shoe_extra_)*1000.f)/1000.f;
    if(!std::isfinite(height) || height< -3.f || height>3.f) {
        shoe_status("The height needed is outside -3 to 3 m. Check that you chose your shoes and stand on a level surface.",true);return;
    }
    if(!session_ || !session_->set_hover_height(height)) {shoe_status("Hover height is unavailable on this connection",true);return;}
    sync_hover_height(height);shoe_status("Hover height set to "+format_height(height)+" m");
}
void Ui::sync_hover_height(float value,bool field) {
    if(!document_)return;
    hover_syncing_=true;hover_value_=value;
    static_cast<Rml::ElementFormControlInput*>(kept_element("hover-height-slider"))->SetValue(format_height(value));
    if(field){static_cast<Rml::ElementFormControlInput*>(kept_element("hover-height-value"))->SetValue(format_height(value));kept_element("hover-height-value")->SetClass("invalid",false);}
    hover_syncing_=false;
}
bool Ui::commit_hover_height(bool format) {
    auto* field=static_cast<Rml::ElementFormControlInput*>(kept_element("hover-height-value"));
    const auto value=parse_height(field->GetValue());field->SetClass("invalid",!value);
    if(!value)return false;
    sync_hover_height(*value,format);
    // Adjusting a seat's height while sitting still puts the standing height back on standing.
    const bool saved=session_ && session_->set_hover_height(*value);
    text("hover-height-status",saved?session_->hover_height().error:"Hover height is unavailable on this connection");return true;
}
void Ui::update_hover_height() {
    if(!hover_visible_ || !session_)return;
    const auto state=session_->hover_height();
    for(const char* id:{"hover-height-slider","hover-height-value"}) {
        auto* element=kept_element(id);if(state.available)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");
    }
    if(context_->GetFocusElement()!=kept_element("hover-height-value") && state.height && *state.height!=hover_value_)sync_hover_height(*state.height);
    text("hover-height-status",state.available?state.error:"Hover height is unavailable on this connection");
    update_shoe_controls();
}
bool Ui::hover_height_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();
    if(id=="avatar-hover-height") {
        auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
        const auto state=session_?session_->hover_height():session::Session::HoverHeight{};
        if(state.avatar==session::Uuid{} || menu->GetAttribute<Rml::String>("data-avatar","")!=session::inventory_uuid(state.avatar))return true;
        restore_window("hover-height");hover_visible_=true;sync_hover_height(state.height.value_or(0));
        // A fresh status, and a list rebuilt from the next listing even when nothing was worn before.
        shoe_status("");shoe_choices_.assign(1,{});update_hover_height();apply_settings();return true;
    }
    if(id=="hover-height" && event.GetType()=="windowclose"){hover_visible_=false;shoe_request_.reset();shoe_measuring_=0;return true;}
    if(id=="hover-shoes-list"){update_shoe_controls();return true;}
    if(id=="hover-sit-zero") {
        sit_hover_zero_=element->HasAttribute("checked");UserPrefs::Save("avatar.hover_zero_when_sitting",sit_hover_zero_);
        // Turned on while seated: zero now; off: leave the height as it is until standing puts it back.
        if(sit_hover_zero_ && sit_hover_seated_)sit_hover_pending_=true;
        return true;
    }
    if(id=="hover-shoes-extra") {
        auto* field=static_cast<Rml::ElementFormControlInput*>(element);field->SetClass("invalid",!parse_height(field->GetValue(),shoe_extra_limit));return true;
    }
    if(id=="hover-shoes-apply") {
        if(element->HasAttribute("disabled"))return true;
        auto* field=static_cast<Rml::ElementFormControlInput*>(kept_element("hover-shoes-extra"));
        const auto extra=parse_height(field->GetValue(),shoe_extra_limit);field->SetClass("invalid",!extra);
        if(!extra) {shoe_status("Extra offset must be between -0.050 and 0.050 m",true);return true;}
        const auto value=static_cast<Rml::ElementFormControlSelect*>(kept_element("hover-shoes-list"))->GetValue();
        std::uint32_t local_id=0;
        if(std::from_chars(value.data(),value.data()+value.size(),local_id).ec!=std::errc{} || !local_id)return true;
        shoe_extra_=*extra;shoe_request_=local_id;shoe_measuring_=local_id;
        field->SetValue(format_height(*extra));shoe_status("Measuring...");update_shoe_controls();return true;
    }
    if(hover_syncing_)return id=="hover-height-slider" || id=="hover-height-value";
    if(id!="hover-height-slider" && id!="hover-height-value")return false;
    const auto value_text=static_cast<Rml::ElementFormControlInput*>(element)->GetValue();
    // A closed window takes no edits: whatever reaches its controls now did not come from the player.
    if(!hover_visible_) {
        if(event.GetType()!="blur")sync_hover_height(hover_value_);
        return true;
    }
    if(id=="hover-height-slider") {
        if(event.GetType()!="change")return true;
        const auto value=parse_height(value_text);if(!value)return true;
        sync_hover_height(*value);commit_hover_height(true);return true;
    }
    if(event.GetType()=="change")commit_hover_height(false);
    // Typing already saved each valid value; leaving the box only tidies what it shows. It never saves.
    else if(event.GetType()=="blur")sync_hover_height(hover_value_);
    return true;
}
}
