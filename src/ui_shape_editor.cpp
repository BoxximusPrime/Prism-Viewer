// Shape editor: the reference viewer's shape panels (Body, Head, Eyes, Ears, Nose, Mouth, Chin, Torso,
// Legs), each slider between pictures of the avatar at that slider's minimum and maximum. Edits show
// live on the own avatar (AvatarPreviews::set_self_parameters); pictures are taken of hidden copies of
// it (AvatarPreviews::request) once the sliders rest, a panel at a time, top to bottom. Save writes the
// edit into the worn shape (Ui::start_wearable_save in ui_physics_editor.cpp).
#include "ui.h"
#include "ui_elements.h"
#include "avatar_previews.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
// A slider end's picture is redrawn only when the shape it shows, or the camera showing it, changes.
std::uint64_t mix(std::uint64_t hash,std::uint64_t value) {for(int i=0;i<8;++i){hash^=(value>>(i*8))&0xff;hash*=1099511628211ull;}return hash;}
std::uint64_t shape_hash(std::span<const std::uint8_t> values,std::uint64_t hash) {
    for(const auto value:values){hash^=value;hash*=1099511628211ull;}
    return hash|1;
}
std::optional<int> parse_slider(std::string_view text) {
    while(!text.empty() && text.front()==' ')text.remove_prefix(1);
    while(!text.empty() && text.back()==' ')text.remove_suffix(1);
    int value=0;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if(text.empty() || parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size() || value<0 || value>100)return std::nullopt;
    return value;
}
// "50 ->" ahead of a slider that has left the value the editor opened with.
std::string original_text(std::uint8_t byte) {return std::to_string(prism::avatar::byte_slider(byte))+" \xE2\x86\x92";}
std::string hint_image(std::uint64_t key,std::uint64_t generation) {return "shape-hint-"+std::to_string(key)+"-"+std::to_string(generation)+".png";}
// Holding a picture moves its slider toward that end at this many steps a second.
constexpr double hold_rate=25;
// How long the sliders rest before the pictures are brought up to date.
constexpr auto picture_rest=std::chrono::milliseconds(400);
}
void Ui::set_avatar_previews(avatar::AvatarPreviews* previews,std::shared_ptr<const avatar::AvatarDefinition> definition) {
    shape_previews_=previews;shape_definition_=std::move(definition);
}
void Ui::bind_shape_editor(Rml::ElementDocument* document) {
    document->GetElementById("avatar-edit-shape")->AddEventListener("click",this);
    document->GetElementById("shape-editor")->AddEventListener("windowclose",this);
    for(const char* id:{"shape-female","shape-male","shape-revert","shape-save"})document->GetElementById(id)->AddEventListener("click",this);
    auto* parts=document->GetElementById("shape-parts");
    for(int i=0;i<parts->GetNumChildren();++i)parts->GetChild(i)->AddEventListener("click",this);
}
void Ui::release_shape_pictures() {
    for(auto& [key,hint]:shape_hints_)if(!hint.image.empty()) {Rml::ReleaseTexture(hint.image,&renderer_);renderer_.remove_avatar_image(hint.image);}
    shape_hints_.clear();
}
void Ui::open_shape_editor() {
    shape_visible_=true;shape_hold_.reset();
    release_shape_pictures();shape_base_.clear();shape_values_.clear();
    shape_base_=own_parameters();shape_values_=shape_base_;
    shape_changed_={};shape_message_.clear();shape_save_state_=wearable_save_state(avatar::shape_wearable);
    render_shape_editor();apply_settings();
}
void Ui::close_shape_editor() {
    shape_visible_=false;shape_hold_.reset();
    if(shape_previews_)shape_previews_->cancel_all();
    apply_self_parameters();
    release_shape_pictures();shape_base_.clear();shape_values_.clear();shape_sliders_.clear();
    if(document_)kept_element("shape-sliders")->SetInnerRML("");
    apply_settings();
}
void Ui::render_shape_header() {
    const bool known=!shape_values_.empty() && shape_definition_;
    const bool male=known && avatar::shape_male(*shape_definition_,shape_values_);
    kept_element("shape-female")->SetClass("selected",known && !male);kept_element("shape-male")->SetClass("selected",known && male);
    for(const char* id:{"shape-female","shape-male","shape-revert"}) {
        if(known)kept_element(id)->RemoveAttribute("disabled");else kept_element(id)->SetAttribute("disabled","");
    }
    std::string height;
    if(known)try {
        char value[32];const auto metres=avatar::shape_height(*shape_definition_,shape_values_);
        const auto written=std::to_chars(std::begin(value),std::end(value),metres,std::chars_format::fixed,2);
        height="Height: "+std::string(value,written.ptr)+" m";
    } catch(const std::exception&) {}
    text("shape-height",height);
    render_shape_save();
}
// Save is offered once something changed and the worn shape can take it; the status line says why not.
void Ui::render_shape_save() {
    if(!document_)return;
    const bool known=!shape_values_.empty() && shape_definition_;
    const bool changed=known && wearable_changed(avatar::shape_wearable,shape_base_,shape_values_);
    const auto state=known ? shape_save_state_ : WearableSaveState{};
    auto* save=kept_element("shape-save");
    if(changed && state.savable && !wearable_saving_)save->RemoveAttribute("disabled");else save->SetAttribute("disabled","");
    std::string status;bool error=false,warning=false;
    if(!shape_previews_ || !shape_definition_)status="The shape editor is unavailable here.";
    else if(!known)status="Waiting for your avatar's shape to arrive...";
    else if(wearable_saving_==avatar::shape_wearable)status="Saving...";
    else if(!shape_message_.empty()) {status=shape_message_;error=shape_message_error_;}
    else if(!state.reason.empty()) {status=state.reason;warning=state.known;}
    else if(changed)status="Unsaved: the changes show only in your viewer until you save.";
    auto* element=kept_element("shape-status");element->SetClass("error",error);element->SetClass("warning",warning);
    text("shape-status",status);
}
void Ui::render_shape_editor() {
    if(!document_)return;
    auto* parts=kept_element("shape-parts");
    for(int i=0;i<parts->GetNumChildren();++i)parts->GetChild(i)->SetClass("selected",unsigned(i)==shape_part_);
    render_shape_header();
    auto* list=kept_element("shape-sliders");
    shape_sliders_.clear();
    if(shape_values_.empty() || !shape_definition_) {list->SetInnerRML("");return;}
    const bool male=avatar::shape_male(*shape_definition_,shape_values_);
    shape_sliders_=avatar::shape_sliders(*shape_definition_,avatar::shape_subparts[shape_part_].edit_group,male);
    std::string rml;
    const auto hint=[&](unsigned slot,unsigned end,const std::string& label) {
        const auto key=std::uint64_t(slot)<<1|end;
        const auto found=shape_hints_.find(key);
        const auto& image=found==shape_hints_.end() ? std::string() : found->second.image;
        return "<div class=\"shape-hint\" id=\"shape-hint-"+std::to_string(key)+"\" data-slot=\""+std::to_string(slot)+"\" data-end=\""+std::to_string(end)+
            "\" title=\"Hold to move toward "+Rml::StringUtilities::EncodeRml(label)+"\"><div class=\"shape-hint-frame\" id=\"shape-frame-"+std::to_string(key)+"\">"+
            (image.empty() ? std::string() : "<img src=\""+image+"\"/>")+"</div><div class=\"shape-hint-label\">"+Rml::StringUtilities::EncodeRml(label)+"</div></div>";
    };
    for(const auto& slider:shape_sliders_) {
        const auto slot=std::to_string(slider.slot);const auto value=std::to_string(avatar::byte_slider(shape_values_[slider.slot]));
        const bool changed=slider.slot<shape_base_.size() && shape_values_[slider.slot]!=shape_base_[slider.slot];
        rml+="<div class=\"shape-row\" id=\"shape-row-"+slot+"\"><div class=\"shape-row-head\"><span class=\"shape-label"+(changed ? " changed" : "")+"\" id=\"shape-label-"+slot+"\">"+
             Rml::StringUtilities::EncodeRml(slider.label)+"</span><span class=\"shape-original\" id=\"shape-original-"+slot+"\" data-slot=\""+slot+"\""+
             (changed ? " title=\"Started at this value; click to go back to it\">"+original_text(shape_base_[slider.slot]) : ">")+
             "</span><input type=\"text\" class=\"shape-value\" id=\"shape-value-"+slot+"\" data-slot=\""+slot+"\" maxlength=\"3\" value=\""+value+"\"/></div>"
             "<div class=\"shape-row-body\">"+hint(slider.slot,0,slider.label_min)+hint(slider.slot,1,slider.label_max)+"</div>"
             // Under its two pictures, ends below the picture each end moves toward, inside the row's card.
             "<div class=\"shape-slider-line\"><input type=\"range\" class=\"shape-slider\" id=\"shape-slider-"+slot+"\" data-slot=\""+slot+"\" min=\"0\" max=\"100\" step=\"1\" value=\""+value+"\"/></div></div>";
    }
    list->SetInnerRML(rml);list->SetScrollTop(0);
    for(const auto& slider:shape_sliders_) {
        const auto slot=std::to_string(slider.slot);
        document_->GetElementById("shape-slider-"+slot)->AddEventListener("change",this);
        auto* field=document_->GetElementById("shape-value-"+slot);field->AddEventListener("change",this);field->AddEventListener("blur",this);
        document_->GetElementById("shape-original-"+slot)->AddEventListener("click",this);
        for(unsigned end=0;end<2;++end)if(auto* element=document_->GetElementById("shape-hint-"+std::to_string(std::uint64_t(slider.slot)<<1|end)))
            for(const char* type:{"mousedown","mouseup"})element->AddEventListener(type,this);
    }
    // Pictures of the panel left behind are no longer wanted.
    if(shape_previews_)for(auto& [key,state]:shape_hints_) {
        const auto slot=unsigned(key>>1);
        if(state.requested==state.shown || std::any_of(shape_sliders_.begin(),shape_sliders_.end(),[&](const auto& s){return s.slot==slot;}))continue;
        shape_previews_->cancel(state.generation<<16|key);state.requested=state.shown;
    }
}
void Ui::set_shape_value(unsigned slot,int value,bool slider) {
    if(slot>=shape_values_.size())return;
    value=std::clamp(value,0,100);
    // Back at the starting number restores the starting value exactly; received shapes need not sit on the 0-100 steps.
    const auto byte=slot<shape_base_.size() && avatar::byte_slider(shape_base_[slot])==value ? shape_base_[slot] : avatar::slider_byte(value);
    if(shape_values_[slot]!=byte) {
        shape_values_[slot]=byte;shape_changed_=Clock::now();shape_message_.clear();
        apply_self_parameters();
        render_shape_header();mark_shape_row(slot);
    }
    const auto shown=std::to_string(avatar::byte_slider(byte));
    if(!slider)if(auto* element=dynamic_cast<Rml::ElementFormControlInput*>(document_->GetElementById("shape-slider-"+std::to_string(slot))))
        if(element->GetValue()!=shown)element->SetValue(shown);
    if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(document_->GetElementById("shape-value-"+std::to_string(slot))))
        if(context_->GetFocusElement()!=field || !slider) {field->SetValue(shown);field->SetClass("invalid",false);}
}
// A slider moved away from where it started shows its name in green and its starting value beside it.
void Ui::mark_shape_row(unsigned slot) {
    if(!document_ || slot>=shape_values_.size())return;
    const auto id=std::to_string(slot);
    auto* label=document_->GetElementById("shape-label-"+id);auto* original=document_->GetElementById("shape-original-"+id);
    if(!label || !original)return;
    const bool changed=slot<shape_base_.size() && shape_values_[slot]!=shape_base_[slot];
    label->SetClass("changed",changed);
    original->SetInnerRML(changed ? original_text(shape_base_[slot]) : "");
    if(changed)original->SetAttribute("title","Started at this value; click to go back to it");else original->RemoveAttribute("title");
}
void Ui::request_shape_pictures() {
    if(!shape_previews_ || shape_values_.empty())return;
    const auto& part=avatar::shape_subparts[shape_part_];
    // Camera tuning comes from shape-editor.rml (the slider list, then the panel's button), so editing the
    // file retunes the pictures live: the UI reloads it, and pictures whose camera changed are redrawn.
    auto* list=kept_element("shape-sliders");auto* button=kept_element("shape-parts")->GetChild(int(shape_part_));
    const float zoom=std::clamp(list->GetAttribute<float>("data-picture-zoom",1.f)*(button ? button->GetAttribute<float>("data-zoom",1.f) : 1.f),.25f,8.f);
    const float lift=std::clamp(button ? button->GetAttribute<float>("data-lift",0.f) : 0.f,-2.f,2.f);
    const auto size=unsigned(std::clamp(list->GetAttribute<int>("data-picture-size",192),32,512));
    const bool orthographic=list->GetAttribute<Rml::String>("data-picture-projection","orthographic")!="perspective";
    const auto camera=mix(mix(mix(mix(1469598103934665603ull,std::bit_cast<std::uint32_t>(zoom)),std::bit_cast<std::uint32_t>(lift)),size),orthographic);
    for(const auto& slider:shape_sliders_)for(unsigned end=0;end<2;++end) {
        auto values=shape_values_;values[slider.slot]=end ? 255 : 0;
        const auto hash=shape_hash(values,camera);const auto key=std::uint64_t(slider.slot)<<1|end;
        auto& hint=shape_hints_[key];
        if(hash==hint.shown || hash==hint.requested)continue;
        if(hint.requested && hint.requested!=hint.shown)shape_previews_->cancel(hint.generation<<16|key);
        hint.generation=++shape_generation_;hint.requested=hash;
        avatar::PictureRequest request;request.parameters=std::move(values);
        auto& view=request.view;view.joint=std::string(part.joint);
        view.distance=slider.camera_distance;view.angle=slider.camera_angle;view.elevation=slider.camera_elevation+lift;
        view.fov=2*std::atan(std::tan(view.fov*.5f)/zoom);
        view.width=view.height=size;view.orthographic=orthographic;view.background={.03f,.036f,.033f,1};
        shape_previews_->request(hint.generation<<16|key,std::move(request));
    }
}
void Ui::update_shape_editor() {
    if(!shape_previews_ || !document_)return;
    for(auto& picture:shape_previews_->take()) {
        if(!shape_visible_)continue;
        const auto key=picture.key&0xffff,generation=picture.key>>16;
        const auto found=shape_hints_.find(key);
        if(found==shape_hints_.end() || found->second.generation!=generation)continue;
        auto& hint=found->second;hint.shown=hint.requested;
        if(!picture.image)continue;
        const auto previous=hint.image;hint.image=hint_image(key,generation);
        renderer_.set_avatar_image(hint.image,picture.image);
        if(auto* frame=document_->GetElementById("shape-frame-"+std::to_string(key)))frame->SetInnerRML("<img src=\""+hint.image+"\"/>");
        if(!previous.empty()) {Rml::ReleaseTexture(previous,&renderer_);renderer_.remove_avatar_image(previous);}
    }
    if(!shape_visible_)return;
    if(shape_values_.empty() && shape_definition_) {
        shape_base_=own_parameters();if(shape_base_.empty())return;
        shape_values_=shape_base_;
        render_shape_editor();
    }
    const auto now=Clock::now();
    if(shape_hold_) {
        // Held while the button stays down; it moves only while the pointer is still on the picture.
        auto& hold=*shape_hold_;
        auto* element=document_->GetElementById("shape-hint-"+std::to_string(std::uint64_t(hold.slot)<<1|(hold.direction>0)));
        if(!element || !(GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON)&0x8000))shape_hold_.reset();
        else {
            if(element->IsPseudoClassSet("hover")) {
                hold.value=std::clamp(hold.value+hold.direction*hold_rate*std::chrono::duration<double>(now-hold.last).count(),0.,100.);
                set_shape_value(hold.slot,int(std::lround(hold.value)),false);
            }
            hold.last=now;return;
        }
    }
    if(now-shape_changed_>=picture_rest)request_shape_pictures();
}
bool Ui::shape_editor_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto id=current->GetId();const auto type=event.GetType();
    if(id=="avatar-edit-shape") {
        auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
        const auto self=session_ ? session_->hover_height().avatar : session::Uuid{};
        if(self==session::Uuid{} || menu->GetAttribute<Rml::String>("data-avatar","")!=session::inventory_uuid(self))return true;
        if(shape_visible_)static_cast<UiWindow*>(kept_element("shape-editor"))->Activate();else open_shape_editor();
        return true;
    }
    if(id=="shape-editor") {if(type=="windowclose")close_shape_editor();return type=="windowclose";}
    if(id=="shape-female" || id=="shape-male") {
        if(shape_values_.empty() || !shape_definition_)return true;
        const bool male=id=="shape-male";
        if(avatar::shape_male(*shape_definition_,shape_values_)==male)return true;
        avatar::set_shape_male(*shape_definition_,shape_values_,male);shape_changed_=Clock::now();shape_message_.clear();
        apply_self_parameters();
        render_shape_editor();return true;
    }
    if(id=="shape-revert") {
        if(shape_values_.empty())return true;
        shape_values_=shape_base_;shape_changed_=Clock::now();shape_hold_.reset();shape_message_.clear();
        apply_self_parameters();
        render_shape_editor();return true;
    }
    if(id=="shape-save") {
        if(shape_values_.empty() || wearable_saving_)return true;
        shape_hold_.reset();
        if(start_wearable_save(avatar::shape_wearable,shape_base_,shape_values_))shape_message_.clear();
        else {shape_message_="The shape could not be saved right now. Try again in a moment.";shape_message_error_=true;}
        render_shape_save();return true;
    }
    if(current->IsClassSet("shape-part")) {
        const auto part=unsigned(current->GetAttribute<int>("data-part",0));
        if(part<avatar::shape_subparts.size() && part!=shape_part_) {shape_part_=part;shape_hold_.reset();render_shape_editor();}
        return true;
    }
    if(current->IsClassSet("shape-slider")) {
        if(type=="change" && !shape_hold_)if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(current))
            set_shape_value(unsigned(current->GetAttribute<int>("data-slot",-1)),int(std::lround(std::strtod(input->GetValue().c_str(),nullptr))),true);
        return true;
    }
    if(current->IsClassSet("shape-value")) {
        auto* input=dynamic_cast<Rml::ElementFormControlInput*>(current);if(!input)return true;
        const auto value=parse_slider(input->GetValue());
        if(type=="change" && value)set_shape_value(unsigned(current->GetAttribute<int>("data-slot",-1)),*value,false);
        else if(type=="blur" && !value) {
            const auto slot=unsigned(current->GetAttribute<int>("data-slot",-1));
            if(slot<shape_values_.size())input->SetValue(std::to_string(avatar::byte_slider(shape_values_[slot])));
        }
        input->SetClass("invalid",type=="change" && !value);
        return true;
    }
    if(current->IsClassSet("shape-original")) {
        const auto slot=unsigned(current->GetAttribute<int>("data-slot",-1));
        if(type=="click" && slot<shape_base_.size() && slot<shape_values_.size() && shape_values_[slot]!=shape_base_[slot]) {
            shape_hold_.reset();set_shape_value(slot,avatar::byte_slider(shape_base_[slot]),false);
        }
        return true;
    }
    if(current->IsClassSet("shape-hint")) {
        const auto slot=unsigned(current->GetAttribute<int>("data-slot",-1));
        if(type=="mousedown" && event.GetParameter<int>("button",0)==0 && slot<shape_values_.size()) {
            const int direction=current->GetAttribute<int>("data-end",0) ? 1 : -1;
            const auto start=avatar::byte_slider(shape_values_[slot]);
            shape_hold_=ShapeHold{slot,direction,double(std::clamp(start+direction,0,100)),Clock::now()};
            set_shape_value(slot,start+direction,false);
        } else if(type=="mouseup")shape_hold_.reset();
        return true;
    }
    return false;
}
}
