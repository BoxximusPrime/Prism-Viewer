// Physics editor: the reference viewer's physics panels (Breasts Bounce, Cleavage and Sway, Belly Bounce,
// Butt Bounce and Sway, Advanced), each a list of 0-100 sliders for the Physics wearable's parameters.
// Edits show live on the own avatar through the same override as the shape editor
// (Ui::apply_self_parameters), so both can be open at once. Saving for both editors is here too.
#include "rlv_parts.h"
#include "ui.h"
#include "wearable_save.h"
#include "ui_elements.h"
#include "physics_editor.h"
#include "avatar_previews.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
namespace prism {
namespace {
std::optional<int> parse_percent(std::string_view text) {
    while(!text.empty() && text.front()==' ')text.remove_prefix(1);
    while(!text.empty() && text.back()==' ')text.remove_suffix(1);
    int value=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if(text.empty() || parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || value<0 || value>100)return std::nullopt;
    return value;
}
std::string started_text(std::uint8_t byte) {return std::to_string(avatar::byte_slider(byte))+" \xE2\x86\x92";}
}
// The own avatar's override: what was just saved, the shape editor's edit over it, and the physics editor's
// physics parameters over that. Nothing is overridden while neither has changed or saved anything.
void Ui::apply_self_parameters() {
    if(!shape_previews_)return;
    const bool shape=shape_visible_ && !shape_values_.empty() && shape_values_!=shape_base_;
    const bool physics=physics_visible_ && !physics_values_.empty() && physics_values_!=physics_base_ && shape_definition_;
    const auto edited=wearable_edit_bytes();
    const auto received=shape || physics || (self_saved_.empty() && edited.empty()) ? std::vector<std::uint8_t>{} : shape_previews_->received_parameters();
    if(!shape && !physics && (received.empty() || !shape_definition_)) {shape_previews_->set_self_parameters(std::nullopt);return;}
    auto values=shape ? shape_values_ : physics ? physics_values_ : avatar::complete_parameters(*shape_definition_,received);
    for(const auto& [slot,byte]:self_saved_) {
        if(slot>=values.size())continue;
        const bool physics_parameter=shape_definition_ && avatar::physics_slot(*shape_definition_,slot);
        if((shape && !physics_parameter) || (physics && physics_parameter))continue;
        values[slot]=byte;
    }
    if(shape && physics)for(unsigned slot=0;slot<values.size() && slot<physics_values_.size();++slot)
        if(avatar::physics_slot(*shape_definition_,slot))values[slot]=physics_values_[slot];
    for(const auto& [slot,byte]:edited)if(slot<values.size())values[slot]=byte;
    shape_previews_->set_self_parameters(std::move(values));
}
std::vector<std::uint8_t> Ui::own_parameters() const {
    if(!shape_previews_ || !shape_definition_)return {};
    const auto received=shape_previews_->received_parameters();if(received.empty())return {};
    auto values=avatar::complete_parameters(*shape_definition_,received);
    for(const auto& [slot,byte]:self_saved_)if(slot<values.size())values[slot]=byte;
    return values;
}
std::optional<unsigned> Ui::worn_wearable_editor(std::string_view item) const {
    const auto wearable=inventory_model_ && !item.empty() ? inventory_model_->clothing(item) : std::nullopt;
    if(!wearable || !worn_clothing_.contains(wearable->id))return std::nullopt;
    const auto type=wearable->flags & 255;
    if(type<=16)return type;
    return std::nullopt;
}
bool Ui::open_wearable_editor(std::string_view item) {
    const auto type=worn_wearable_editor(item);if(!type)return false;
    if(*type==avatar::shape_wearable) {if(shape_visible_)static_cast<UiWindow*>(kept_element("shape-editor"))->Activate();else open_shape_editor();}
    else if(*type!=avatar::physics_wearable) {if(const auto wearable=inventory_model_->clothing(item))open_generic_wearable_editor(wearable->id);}
    else if(physics_visible_)static_cast<UiWindow*>(kept_element("physics-editor"))->Activate();else open_physics_editor();
    return true;
}
Ui::WearableSaveState Ui::wearable_save_state(unsigned wearable) const {
    WearableSaveState state;
    const std::string noun=wearable==avatar::shape_wearable ? "shape" : "physics";
    const auto inventory=session_ ? session_->inventory() : nullptr;
    if(!inventory) {state.reason="Saving needs you to be logged in.";return state;}
    const auto worn=inventory->worn_wearables(wearable);
    if(!worn) {state.reason="Your outfit is still loading, so the "+noun+" can't be saved yet.";return state;}
    state.known=true;
    if(worn->empty()) {
        // The reference viewer makes a new physics wearable for someone who wears none.
        if(wearable==avatar::shape_wearable)state.reason="You are not wearing a shape, so there is nothing to save to.";
        else {
            session::InventoryItem made;made.type="clothing";made.flags=wearable;
            state.none=true;state.savable=!rlv_parts_ || rlv_parts_->wardrobe.may_wear(made,0,WearGate::Asker{});
            if(!state.savable)state.reason=session::gate_refusal;
        }
        return state;
    }
    if(!session::wearable_savable(worn->front(),inventory->account_id())) {state.reason="This "+noun+" is no-modify, so changes to it can't be saved.";return state;}
    state.savable=true;return state;
}
bool Ui::wearable_changed(unsigned wearable,const std::vector<std::uint8_t>& base,const std::vector<std::uint8_t>& values) const {
    if(!shape_definition_)return false;
    const std::string_view name=wearable==avatar::shape_wearable ? "shape" : "physics";
    for(unsigned slot=0;slot<base.size() && slot<values.size();++slot)
        if(base[slot]!=values[slot] && avatar::wearable_slot(*shape_definition_,slot,name))return true;
    return false;
}
bool Ui::start_wearable_save(unsigned wearable,const std::vector<std::uint8_t>& base,const std::vector<std::uint8_t>& values) {
    if(!session_ || !shape_definition_ || wearable_saving_)return false;
    const std::string_view name=wearable==avatar::shape_wearable ? "shape" : "physics";
    session::WearableSave save;save.wearable=wearable;
    save.weights=avatar::changed_weights(*shape_definition_,name,base,values);
    if(save.weights.empty())return false;
    if(wearable==avatar::physics_wearable)save.defaults=avatar::default_weights(*shape_definition_,name);
    // Without a physics on, saving makes one and wears it.
    if(const auto inventory=session_->inventory();rlv_parts_ && inventory)if(const auto worn=inventory->worn_wearables(wearable);worn && worn->empty()) {
        session::InventoryItem made;made.type="clothing";made.flags=wearable;
        if(!rlv_parts_->wardrobe.may_wear(made,0,WearGate::Asker{}))return false;
    }
    if(!session_->save_wearable(std::move(save)))return false;
    wearable_saving_=wearable;wearable_saving_base_=base;wearable_saving_values_=values;
    wearable_saved_values_=avatar::saved_values(*shape_definition_,name,base,values);
    return true;
}
void Ui::update_wearable_save() {
    const auto now=std::chrono::steady_clock::now();
    if(inventory_creating_ && session_)if(auto result=session_->poll_wearable_create()) {
        inventory_creating_=false;inventory_notice_=result->message;inventory_notice_until_=now+std::chrono::seconds(8);
        inventory_revision_=UINT64_MAX;inventory_refresh_={};
    }
    if(wearable_saving_ && session_)if(auto result=session_->poll_wearable_save()) {
      if(*wearable_saving_!=avatar::shape_wearable && *wearable_saving_!=avatar::physics_wearable) {wearable_saving_.reset();wearable_editor_saved(*result);}
      else {
        const bool shape=*wearable_saving_==avatar::shape_wearable;wearable_saving_.reset();
        const std::string_view name=shape ? "shape" : "physics";
        if(result->saved && shape_definition_) {
            // The editor now starts from what was saved, as the simulator will send it back; sliders moved
            // during the save keep their new values.
            auto& base=shape ? shape_base_ : physics_base_;auto& values=shape ? shape_values_ : physics_values_;
            const bool same=base.size()==wearable_saved_values_.size() && values.size()==wearable_saved_values_.size();
            for(unsigned slot=0;slot<wearable_saved_values_.size() && slot<wearable_saving_base_.size();++slot) {
                if(!avatar::wearable_slot(*shape_definition_,slot,name))continue;
                if(wearable_saving_base_[slot]!=wearable_saving_values_[slot])self_saved_[slot]=wearable_saved_values_[slot];
                if(!same)continue;
                if(values[slot]==wearable_saving_values_[slot])values[slot]=wearable_saved_values_[slot];
                base[slot]=wearable_saved_values_[slot];
            }
            self_saved_until_=now+std::chrono::minutes(1);
        }
        (shape ? shape_message_ : physics_message_)=result->message;(shape ? shape_message_error_ : physics_message_error_)=!result->saved;
        apply_self_parameters();
        // The rows on show take the saved values; the list stays where it was scrolled.
        const auto refresh=[&](const std::vector<avatar::ShapeSlider>& sliders,const std::vector<std::uint8_t>& values,const char* prefix,auto mark) {
            if(!document_)return;
            for(const auto& slider:sliders) {
                if(slider.slot>=values.size())continue;
                const auto shown=std::to_string(avatar::byte_slider(values[slider.slot])),slot=std::to_string(slider.slot);
                for(const char* kind:{"-slider-","-value-"})
                    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(document_->GetElementById(prefix+std::string(kind)+slot)))input->SetValue(shown);
                (this->*mark)(slider.slot);
            }
        };
        if(shape_visible_ && !shape_values_.empty()) {if(shape)refresh(shape_sliders_,shape_values_,"shape",&Ui::mark_shape_row);render_shape_header();}
        if(physics_visible_ && !physics_values_.empty()) {if(!shape)refresh(physics_sliders_,physics_values_,"physics",&Ui::mark_physics_row);render_physics_status();}
      }
    }
    if(!self_saved_.empty() && shape_previews_) {
        const auto received=shape_previews_->received_parameters();
        bool arrived=!received.empty();
        for(const auto& [slot,byte]:self_saved_)if(slot>=received.size() || std::abs(int(received[slot])-int(byte))>1) {arrived=false;break;}
        if(arrived || now>=self_saved_until_) {self_saved_.clear();apply_self_parameters();}
    }
    // The Save buttons follow the inventory (the outfit loading, a wearable changing) once a second.
    if((shape_visible_ || physics_visible_) && now-wearable_state_checked_>=std::chrono::seconds(1)) {
        wearable_state_checked_=now;
        if(shape_visible_) {shape_save_state_=wearable_save_state(avatar::shape_wearable);render_shape_save();}
        if(physics_visible_ && document_) {physics_save_state_=wearable_save_state(avatar::physics_wearable);render_physics_status();}
    }
}
void Ui::bind_physics_editor(Rml::ElementDocument* document) {
    document->GetElementById("physics-editor")->AddEventListener("windowclose",this);
    for(const char* id:{"physics-revert","physics-save"})document->GetElementById(id)->AddEventListener("click",this);
    auto* parts=document->GetElementById("physics-parts");
    for(int i=0;i<parts->GetNumChildren();++i)parts->GetChild(i)->AddEventListener("click",this);
}
void Ui::open_physics_editor() {
    physics_visible_=true;physics_base_.clear();physics_values_.clear();physics_message_.clear();
    physics_save_state_=wearable_save_state(avatar::physics_wearable);
    physics_base_=own_parameters();physics_values_=physics_base_;
    render_physics_editor();apply_settings();
}
void Ui::close_physics_editor() {
    physics_visible_=false;physics_base_.clear();physics_values_.clear();physics_sliders_.clear();
    apply_self_parameters();
    if(document_)kept_element("physics-sliders")->SetInnerRML("");
    apply_settings();
}
void Ui::render_physics_status() {
    auto* status=kept_element("physics-status");
    const bool known=!physics_values_.empty() && shape_definition_;
    const bool still=known && avatar::physics_still(*shape_definition_,physics_values_);
    const bool off=!graphics_settings().avatar_physics.enabled;
    const bool changed=known && wearable_changed(avatar::physics_wearable,physics_base_,physics_values_);
    const auto state=known ? physics_save_state_ : WearableSaveState{};
    std::string message;bool warning=false,error=false;
    if(!shape_previews_ || !shape_definition_)message="The physics editor is unavailable here.";
    else if(!known)message="Waiting for your avatar's appearance to arrive...";
    else if(wearable_saving_==avatar::physics_wearable)message="Saving...";
    else if(!physics_message_.empty()) {message=physics_message_;error=physics_message_error_;}
    else if(off) {message="Avatar physics is turned off in Settings > Graphics > Avatar physics.";warning=true;}
    else if(still) {message="Every Max Effect is 0, so nothing moves. Raise Max Effect in a section to start.";warning=true;}
    else if(!state.reason.empty()) {message=state.reason;warning=state.known;}
    else if(state.none)message=changed ? "You wear no physics: Save creates New Physics in your Clothing folder and wears it." :
        "You wear no physics. Changes show only in your viewer until you save them as a new one.";
    else if(changed)message="Unsaved: the changes show only in your viewer until you save.";
    status->SetClass("warning",warning);status->SetClass("error",error);
    text("physics-status",message);
    if(known)kept_element("physics-revert")->RemoveAttribute("disabled");else kept_element("physics-revert")->SetAttribute("disabled","");
    if(changed && state.savable && !wearable_saving_)kept_element("physics-save")->RemoveAttribute("disabled");
    else kept_element("physics-save")->SetAttribute("disabled","");
}
void Ui::render_physics_editor() {
    if(!document_)return;
    const bool known=!physics_values_.empty() && shape_definition_;
    const bool male=known && avatar::shape_male(*shape_definition_,physics_values_);
    auto* parts=kept_element("physics-parts");
    for(int i=0;i<parts->GetNumChildren();++i) {
        auto* button=parts->GetChild(i);button->SetClass("selected",unsigned(i)==physics_part_);
        button->SetClass("unavailable",unsigned(i)<avatar::physics_subparts.size() && avatar::physics_subparts[i].female && male);
    }
    const auto& part=avatar::physics_subparts[physics_part_];
    text("physics-help",std::string(part.help)+(part.edit_group=="physics_advanced" ? std::string() : " "+std::string(avatar::physics_direction_help)));
    render_physics_status();
    auto* list=kept_element("physics-sliders");
    physics_sliders_.clear();
    if(!known) {list->SetInnerRML("");return;}
    physics_sliders_=avatar::physics_sliders(*shape_definition_,part,male);
    std::string rml;
    if(physics_sliders_.empty())rml="<div class=\"physics-empty\">Breast physics apply to female shapes only.</div>";
    for(const auto& slider:physics_sliders_) {
        const auto slot=std::to_string(slider.slot);const auto value=std::to_string(avatar::byte_slider(physics_values_[slider.slot]));
        const bool changed=slider.slot<physics_base_.size() && physics_values_[slider.slot]!=physics_base_[slider.slot];
        rml+="<div class=\"physics-row\"><span class=\"physics-label"+std::string(changed ? " changed" : "")+"\" id=\"physics-label-"+slot+"\">"+
             Rml::StringUtilities::EncodeRml(slider.label)+"</span><span class=\"physics-original\" id=\"physics-original-"+slot+"\" data-slot=\""+slot+"\""+
             (changed ? " title=\"Started at this value; click to go back to it\">"+started_text(physics_base_[slider.slot]) : std::string(">"))+
             "</span><input type=\"range\" class=\"physics-slider\" id=\"physics-slider-"+slot+"\" data-slot=\""+slot+"\" min=\"0\" max=\"100\" step=\"1\" value=\""+value+"\"/>"
             "<input type=\"text\" class=\"physics-value\" id=\"physics-value-"+slot+"\" data-slot=\""+slot+"\" maxlength=\"3\" value=\""+value+"\"/></div>";
    }
    list->SetInnerRML(rml);list->SetScrollTop(0);
    for(const auto& slider:physics_sliders_) {
        const auto slot=std::to_string(slider.slot);
        document_->GetElementById("physics-slider-"+slot)->AddEventListener("change",this);
        auto* field=document_->GetElementById("physics-value-"+slot);field->AddEventListener("change",this);field->AddEventListener("blur",this);
        document_->GetElementById("physics-original-"+slot)->AddEventListener("click",this);
    }
}
void Ui::mark_physics_row(unsigned slot) {
    if(!document_ || slot>=physics_values_.size())return;
    const auto id=std::to_string(slot);
    auto* label=document_->GetElementById("physics-label-"+id);auto* original=document_->GetElementById("physics-original-"+id);
    if(!label || !original)return;
    const bool changed=slot<physics_base_.size() && physics_values_[slot]!=physics_base_[slot];
    label->SetClass("changed",changed);
    original->SetInnerRML(changed ? started_text(physics_base_[slot]) : "");
    if(changed)original->SetAttribute("title","Started at this value; click to go back to it");else original->RemoveAttribute("title");
}
void Ui::set_physics_value(unsigned slot,int value,bool slider) {
    if(slot>=physics_values_.size())return;
    value=std::clamp(value,0,100);
    // Back at the starting number restores the starting value exactly; received values need not sit on the 0-100 steps.
    const auto byte=slot<physics_base_.size() && avatar::byte_slider(physics_base_[slot])==value ? physics_base_[slot] : avatar::slider_byte(value);
    if(physics_values_[slot]!=byte) {physics_values_[slot]=byte;physics_message_.clear();apply_self_parameters();mark_physics_row(slot);render_physics_status();}
    const auto shown=std::to_string(avatar::byte_slider(byte));
    if(!slider)if(auto* element=dynamic_cast<Rml::ElementFormControlInput*>(document_->GetElementById("physics-slider-"+std::to_string(slot))))
        if(element->GetValue()!=shown)element->SetValue(shown);
    if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(document_->GetElementById("physics-value-"+std::to_string(slot))))
        if(context_->GetFocusElement()!=field || !slider) {field->SetValue(shown);field->SetClass("invalid",false);}
}
void Ui::update_physics_editor() {
    if(!physics_visible_ || !shape_previews_ || !shape_definition_ || !physics_values_.empty())return;
    physics_base_=own_parameters();if(physics_base_.empty())return;
    physics_values_=physics_base_;
    render_physics_editor();
}
bool Ui::physics_editor_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto id=current->GetId();const auto type=event.GetType();
    if(id=="physics-editor") {if(type=="windowclose")close_physics_editor();return type=="windowclose";}
    if(id=="physics-revert") {
        if(physics_values_.empty())return true;
        physics_values_=physics_base_;physics_message_.clear();apply_self_parameters();render_physics_editor();return true;
    }
    if(id=="physics-save") {
        if(physics_values_.empty() || wearable_saving_)return true;
        if(start_wearable_save(avatar::physics_wearable,physics_base_,physics_values_))physics_message_.clear();
        else {physics_message_="The physics could not be saved right now. Try again in a moment.";physics_message_error_=true;}
        render_physics_status();return true;
    }
    if(current->IsClassSet("physics-part")) {
        const auto part=unsigned(current->GetAttribute<int>("data-part",0));
        if(part<avatar::physics_subparts.size() && part!=physics_part_) {physics_part_=part;render_physics_editor();}
        return true;
    }
    if(current->IsClassSet("physics-slider")) {
        if(type=="change")if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(current))
            set_physics_value(unsigned(current->GetAttribute<int>("data-slot",-1)),int(std::lround(std::strtod(input->GetValue().c_str(),nullptr))),true);
        return true;
    }
    if(current->IsClassSet("physics-value")) {
        auto* input=dynamic_cast<Rml::ElementFormControlInput*>(current);if(!input)return true;
        const auto value=parse_percent(input->GetValue());
        if(type=="change" && value)set_physics_value(unsigned(current->GetAttribute<int>("data-slot",-1)),*value,false);
        else if(type=="blur" && !value) {
            const auto slot=unsigned(current->GetAttribute<int>("data-slot",-1));
            if(slot<physics_values_.size())input->SetValue(std::to_string(avatar::byte_slider(physics_values_[slot])));
        }
        input->SetClass("invalid",type=="change" && !value);
        return true;
    }
    if(current->IsClassSet("physics-original")) {
        const auto slot=unsigned(current->GetAttribute<int>("data-slot",-1));
        if(type=="click" && slot<physics_base_.size() && slot<physics_values_.size() && physics_values_[slot]!=physics_base_[slot])
            set_physics_value(slot,avatar::byte_slider(physics_base_[slot]),false);
        return true;
    }
    return false;
}
}
