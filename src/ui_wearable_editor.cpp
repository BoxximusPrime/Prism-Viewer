// Wearable editor: skin, hair, eyes, clothing, alpha, tattoo and universal wearables the agent wears. The
// reference viewer's panels of sliders (wearable_editor.h), the type's colour through the colour picker and its
// textures through the texture picker. Edits show on the own avatar before they are saved: sliders that change the
// avatar's shape through AvatarPreviews (as the shape editor does), colours, textures and the rest of the skin
// through a local composite of the bakes (LayerComposites::set_edit). Save writes them into the worn item
// (session::save_wearable), which then asks the server to bake the outfit again.
#include "ui.h"
#include "ui_elements.h"
#include "ui_color_picker.h"
#include "wearable_editor.h"
#include "wearable_save.h"
#include "avatar_previews.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
// Slider drags recomposite the bakes at most this often.
constexpr auto preview_interval=std::chrono::milliseconds(120);
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
std::string title_case(std::string_view key) {std::string out(key);if(!out.empty())out[0]=char(std::toupper(static_cast<unsigned char>(out[0])));return out;}
std::string type_noun(unsigned type) {
    if(type==13)return "alpha";
    const auto* kind=session::wearable_kind(type);return kind ? std::string(kind->key) : "wearable";
}
std::string thumbnail_name(const session::Uuid& id) {return "wearable-texture-"+session::inventory_uuid(id)+".png";}
std::string percent(double value) {return std::to_string(int(std::lround(value)));}
}

void Ui::bind_wearable_editor(Rml::ElementDocument* document) {
    document->GetElementById("wearable-editor")->AddEventListener("windowclose",this);
    document->GetElementById("we-item")->AddEventListener("change",this);
    for(const char* id:{"we-revert","we-save"})document->GetElementById(id)->AddEventListener("click",this);
}

void Ui::open_generic_wearable_editor(const std::string& item_id) {
    if(!document_ || !session_ || !inventory_model_)return;
    const auto item=inventory_model_->clothing(item_id);if(!item)return;
    const unsigned type=item->flags&255;
    if(type==avatar::shape_wearable || type==avatar::physics_wearable || type>16)return;
    auto& e=wearable_editor_;
    if(e.open && e.item==item->id){static_cast<UiWindow*>(kept_element("wearable-editor"))->Activate();return;}
    if(e.open)close_generic_wearable_editor();
    e={};e.open=true;e.item=item->id;e.name=item->name;e.type=type;
    e.asset=session::parse_uuid(item->asset).value_or(session::Uuid{});
    e.savable=session::wearable_savable(*item,inventory_model_->account_id());
    if(!e.savable)e.save_reason="This "+type_noun(type)+" is no-modify, so changes to it can't be saved.";
    if(!shape_definition_ || !composites_){e.failed=true;e.message="The wearable editor is unavailable here.";e.message_error=true;}
    static_cast<UiWindow*>(kept_element("wearable-editor"))->SetOpen(true);
    render_wearable_editor();
}

void Ui::close_generic_wearable_editor() {
    auto& e=wearable_editor_;
    if(!e.open)return;
    if(texture_picker_.open && (texture_picker_.target==picker::Target::wearable || texture_picker_.target==picker::Target::wearable_alpha))close_texture_picker(false);
    if(e.coloring && color_picker().is_open())color_picker().cancel();
    if(composites_)composites_->end_edit(false);
    for(const auto& id:e.thumbnails_ready){const auto name=thumbnail_name(id);Rml::ReleaseTexture(name,&renderer_);renderer_.remove_avatar_image(name);}
    e={};
    apply_self_parameters();
    if(document_)if(auto* window=static_cast<UiWindow*>(kept_element("wearable-editor"));window->IsOpen())window->SetOpen(false);
}

bool Ui::wearable_edit_dirty() const {
    const auto& e=wearable_editor_;
    return e.loaded && (e.weights!=e.base || e.textures!=e.base_textures);
}

std::map<unsigned,std::uint8_t> Ui::wearable_edit_bytes() const {
    std::map<unsigned,std::uint8_t> bytes;
    const auto& e=wearable_editor_;
    if(!e.open || !e.loaded || !shape_definition_ || e.weights==e.base)return bytes;
    const auto key=type_noun(e.type);const auto& d=*shape_definition_;
    for(const auto& [id,weight]:avatar::changed_wearable_weights(d,e.type==13 ? "alpha" : key,e.base,e.weights)) {
        const auto slot=avatar::transmitted_slot(d,id);const auto index=d.parameter_ids.find(id);
        if(slot && index!=d.parameter_ids.end())bytes[*slot]=avatar::weight_byte(d.parameters[index->second],weight);
    }
    return bytes;
}

// The edit as the compositor draws it, or the preview ended when nothing differs from the item.
void Ui::preview_wearable_edit() {
    auto& e=wearable_editor_;
    e.preview_due=false;e.previewed=Clock::now();
    if(composites_ && e.loaded && shape_definition_) {
        if(!wearable_edit_dirty())composites_->end_edit(false);
        else {
            avatar::LayerComposites::Edit edit;edit.asset=e.asset;edit.type=e.type;edit.value.type=e.type;
            edit.value.parameters=e.asset_parameters;
            for(const auto& [id,weight]:avatar::with_driven(*shape_definition_,type_noun(e.type),e.weights))edit.value.parameters[id]=weight;
            edit.value.textures=e.textures;
            composites_->set_edit(std::move(edit));
        }
    }
    apply_self_parameters();
}

void Ui::render_wearable_status() {
    if(!document_)return;
    const auto& e=wearable_editor_;
    const bool dirty=wearable_edit_dirty();
    auto* save=kept_element("we-save");
    if(dirty && e.savable && !wearable_saving_)save->RemoveAttribute("disabled");else save->SetAttribute("disabled","");
    auto* revert=kept_element("we-revert");
    if(dirty)revert->RemoveAttribute("disabled");else revert->SetAttribute("disabled","");
    std::string status;bool error=false,warning=false;
    if(!e.message.empty()){status=e.message;error=e.message_error;}
    else if(wearable_saving_ && *wearable_saving_==e.type)status="Saving...";
    else if(!e.loaded)status="Loading...";
    else if(!e.save_reason.empty()){status=e.save_reason;warning=true;}
    else if(dirty)status="Unsaved: the changes show only in your viewer until you save.";
    auto* element=kept_element("we-status");element->SetClass("error",error);element->SetClass("warning",warning);
    text("we-status",status);
}

void Ui::render_wearable_items() {
    if(!document_)return;
    auto& e=wearable_editor_;
    auto* window=kept_element("wearable-editor");
    if(!e.open)return;
    const auto title="Edit "+title_case(type_noun(e.type));
    if(window->GetAttribute<Rml::String>("title","")!=title)window->SetAttribute("title",title);
    // The worn wearables to switch between; shape and physics have their own editors.
    auto* select=static_cast<Rml::ElementFormControlSelect*>(kept_element("we-item"));
    std::vector<std::pair<std::string,std::string>> worn;
    if(inventory_model_)for(unsigned type=1;type<=16;++type) {
        if(type==avatar::physics_wearable)continue;
        if(const auto items=inventory_model_->worn_wearables(type))for(const auto& item:*items)worn.emplace_back(item.id,title_case(type_noun(type))+": "+item.name);
    }
    if(std::none_of(worn.begin(),worn.end(),[&](const auto& entry){return entry.first==e.item;}))worn.emplace(worn.begin(),e.item,title_case(type_noun(e.type))+": "+e.name);
    std::string listed;for(const auto& [id,label]:worn)listed+=id+'\n'+label+'\n';
    if(listed!=e.items_shown){e.items_shown=listed;select->RemoveAll();for(const auto& [id,label]:worn)select->Add(encode(label),id);}
    if(select->GetValue()!=e.item)select->SetValue(e.item);
}

void Ui::render_wearable_editor() {
    if(!document_)return;
    auto& e=wearable_editor_;
    if(!e.open)return;
    render_wearable_items();
    // Panels, when there is more than one.
    const auto panels=avatar::wearable_panels(e.type);
    if(e.panel>=panels.size())e.panel=0;
    std::string tabs;
    if(panels.size()>1)for(unsigned i=0;i<panels.size();++i)
        tabs+="<button class=\"we-panel"+std::string(i==e.panel ? " selected" : "")+"\" data-panel=\""+std::to_string(i)+"\">"+encode(panels[i].label)+"</button>";
    auto* tab_row=kept_element("we-panels");tab_row->SetInnerRML(tabs);tab_row->SetClass("gone",tabs.empty());
    for(int i=0;i<tab_row->GetNumChildren();++i)tab_row->GetChild(i)->AddEventListener("click",this);
    auto* body=kept_element("we-body");
    if(!e.loaded || !shape_definition_){body->SetInnerRML("");render_wearable_status();return;}
    const auto& d=*shape_definition_;const auto key=type_noun(e.type);
    std::string rml;
    const auto card=[&](std::string_view heading,const std::string& rows){if(!rows.empty())rml+="<div class=\"we-section\">"+(heading.empty() ? std::string() : "<h2>"+encode(heading)+"</h2>")+"<div class=\"we-card\">"+rows+"</div></div>";};
    // Colour and textures come first: they are what most edits are about.
    std::string top;
    if(const auto color=avatar::wearable_color(d,key)) {
        const auto channel=[&](unsigned id){const auto found=e.weights.find(id);return int(std::lround(std::clamp(found==e.weights.end() ? 1.f : found->second,0.f,1.f)*255.f));};
        char swatch[64];std::snprintf(swatch,sizeof swatch,"rgb(%d,%d,%d)",channel((*color)[0]),channel((*color)[1]),channel((*color)[2]));
        top+="<div class=\"we-row\"><span class=\"we-label\">Color</span><button id=\"we-color\" class=\"we-color\"><span class=\"we-swatch\" style=\"background-color: "+std::string(swatch)+";\"></span></button></div>";
    }
    for(const auto& [entry,image]:e.textures) {
        const auto ready=e.thumbnails_ready.contains(image);const bool changed=e.base_textures.contains(entry) && e.base_textures.at(entry)!=image;
        top+="<div class=\"we-row\"><span class=\"we-label"+std::string(changed ? " changed" : "")+"\">"+encode(avatar::texture_entry_label(entry))+"</span>"
             "<button class=\"we-texture\" data-entry=\""+std::to_string(entry)+"\" title=\"Choose a texture\"><img src=\""+(ready ? thumbnail_name(image) : std::string("outfits-default.png"))+"\" data-texture=\""+session::inventory_uuid(image)+"\"/></button></div>";
    }
    card("",top);
    const bool male=avatar::shape_male(d,own_parameters());e.male_shown=male;
    if(!panels.empty()) {
        std::string rows;
        for(const auto& slider:avatar::wearable_sliders(d,key,panels[e.panel].edit_group,male)) {
            const auto& p=d.parameters[slider.parameter];
            const auto found=e.weights.find(slider.id);if(found==e.weights.end())continue;
            const auto base=e.base.find(slider.id);const bool changed=base!=e.base.end() && std::abs(base->second-found->second)>1e-4f;
            const auto value=percent(avatar::weight_slider(p,found->second));const auto id=std::to_string(slider.id);
            rows+="<div class=\"we-row\" title=\""+encode(slider.label_min.empty() ? slider.label : slider.label_min+" to "+slider.label_max)+"\"><span class=\"we-label"+(changed ? " changed" : "")+"\" id=\"we-label-"+id+"\">"+encode(slider.label)+"</span>"
                  "<input type=\"range\" class=\"we-slider\" id=\"we-slider-"+id+"\" data-id=\""+id+"\" min=\"0\" max=\"100\" step=\"1\" value=\""+value+"\"/><span class=\"we-value\" id=\"we-value-"+id+"\">"+value+"</span></div>";
        }
        card(panels.size()>1 ? std::string_view{} : panels[e.panel].label,rows);
    }
    const auto scroll=body->GetScrollTop();
    body->SetInnerRML(rml);body->SetScrollTop(scroll);
    Rml::ElementList controls;
    body->GetElementsByClassName(controls,"we-slider");for(auto* control:controls)control->AddEventListener("change",this);
    controls.clear();body->GetElementsByClassName(controls,"we-texture");for(auto* control:controls)control->AddEventListener("click",this);
    if(auto* color=document_->GetElementById("we-color"))color->AddEventListener("click",this);
    render_wearable_status();
}

// Wearing another shape changes the own avatar only when the simulator's appearance, baked from the new outfit, comes
// back, seconds later. The reference viewer shows the shape at once; here its parameters go into the override of the
// own avatar's parameters (self_saved_, as after a shape edit is saved) until that appearance shows them.
void Ui::update_worn_shape() {
    if(!inventory_model_ || !composites_ || !shape_definition_)return;
    const auto now=Clock::now();
    if(!worn_shape_pending_ && now-worn_shape_checked_<std::chrono::milliseconds(250))return;
    worn_shape_checked_=now;
    if(inventory_model_.get()!=worn_shape_model_) {worn_shape_model_=inventory_model_.get();worn_shape_={};worn_shape_pending_=false;}
    const auto worn=inventory_model_->worn_wearables(avatar::shape_wearable);
    if(!worn || worn->empty())return;
    const auto asset=session::parse_uuid(worn->front().asset);
    if(!asset || *asset==session::Uuid{})return;
    // The shape worn when the outfit first loads is the one already baked.
    if(worn_shape_==session::Uuid{}) {worn_shape_=*asset;return;}
    if(*asset!=worn_shape_) {worn_shape_=*asset;worn_shape_pending_=true;}
    if(!worn_shape_pending_)return;
    const auto found=composites_->wearable({*asset,avatar::shape_wearable});
    if(found.state==avatar::LayerComposites::Lookup::State::pending)return;
    worn_shape_pending_=false;
    if(found.state==avatar::LayerComposites::Lookup::State::failed)return;
    const auto& d=*shape_definition_;const auto key=type_noun(avatar::shape_wearable);
    for(const auto& [id,weight]:avatar::with_driven(d,key,avatar::wearable_weights(d,key,found.value.parameters))) {
        const auto slot=avatar::transmitted_slot(d,id);const auto index=d.parameter_ids.find(id);
        if(slot && index!=d.parameter_ids.end())self_saved_[*slot]=avatar::weight_byte(d.parameters[index->second],weight);
    }
    // Baking a changed outfit can take a while; the override goes as soon as the baked appearance matches it.
    self_saved_until_=now+std::chrono::minutes(2);
    apply_self_parameters();
}

void Ui::update_wearable_editor() {
    auto& e=wearable_editor_;
    if(!e.open || !document_)return;
    const auto now=Clock::now();
    if(!e.loaded && !e.failed && composites_ && shape_definition_) {
        const auto found=composites_->wearable({e.asset,e.type});
        if(found.state==avatar::LayerComposites::Lookup::State::ready) {
            e.asset_parameters=found.value.parameters;
            e.base=avatar::wearable_weights(*shape_definition_,type_noun(e.type),found.value.parameters);e.weights=e.base;
            e.base_textures=found.value.textures;e.textures=e.base_textures;e.loaded=true;
            render_wearable_editor();
        } else if(found.state==avatar::LayerComposites::Lookup::State::failed) {
            e.failed=true;e.message="This "+type_noun(e.type)+" could not be loaded.";e.message_error=true;render_wearable_status();
        }
    }
    // Texture thumbnails, as they arrive.
    if(e.loaded && assets_)for(const auto& [entry,image]:e.textures) {
        if(image==session::Uuid{} || e.thumbnails_ready.contains(image))continue;
        auto& handle=e.thumbnails[image];if(!handle)handle=assets_.request_texture(image,{25,128,texture::Sampling::srgb_mips});
        const auto picture=handle.snapshot();if(picture.state!=texture::State::ready || !picture.image)continue;
        renderer_.set_avatar_image(thumbnail_name(image),picture.image);e.thumbnails_ready.insert(image);e.thumbnails.erase(image);
        Rml::ElementList images;kept_element("we-body")->GetElementsByTagName(images,"img");
        for(auto* img:images)if(img->GetAttribute<Rml::String>("data-texture","")==session::inventory_uuid(image))img->SetAttribute("src",thumbnail_name(image));
    }
    if(e.preview_due && now-e.previewed>=preview_interval)preview_wearable_edit();
    // The item: still worn, and its asset (a save points it at a new one).
    if(now-e.checked>=std::chrono::seconds(1) && inventory_model_) {
        e.checked=now;
        if(!worn_clothing_.contains(e.item)){close_generic_wearable_editor();return;}
        if(const auto item=inventory_model_->clothing(e.item)) {
            if(const auto asset=session::parse_uuid(item->asset);asset && *asset!=e.asset && !wearable_saving_){e.asset=*asset;if(wearable_edit_dirty())e.preview_due=true;}
        }
        // Rebuilding the sliders ends a drag in progress (they are new elements), so they are rebuilt only when what they
        // show can have changed: the sex of the shape picks some of them.
        render_wearable_items();
        if(e.loaded && shape_definition_ && avatar::shape_male(*shape_definition_,own_parameters())!=e.male_shown)render_wearable_editor();
        else render_wearable_status();
    }
}

picker::Reply Ui::wearable_editor_picker(picker::Request::Action action,const session::Uuid& texture) {
    auto& e=wearable_editor_;picker::Reply reply;
    if(!e.open || e.picking<0)return {"There is no texture to change."};
    const auto entry=unsigned(e.picking);
    switch(action) {
    case picker::Request::Action::open:
        reply.current=e.picking_was;reply.subject=e.name+": "+std::string(avatar::texture_entry_label(entry));break;
    case picker::Request::Action::apply: {
        // "Default" is the type's own default image for this entry.
        auto image=texture;
        if(image==session::Uuid{})for(const auto& [te,id]:session::default_wearable_textures(e.type))if(te==entry)image=session::parse_uuid(id).value_or(session::Uuid{});
        e.textures[entry]=image;e.message.clear();preview_wearable_edit();render_wearable_editor();break;
    }
    case picker::Request::Action::revert: e.textures[entry]=e.picking_was;preview_wearable_edit();render_wearable_editor();break;
    case picker::Request::Action::close: e.picking=-1;break;
    }
    return reply;
}

void Ui::wearable_editor_saved(const session::WearableSaveResult& result) {
    auto& e=wearable_editor_;
    if(!e.open)return;
    e.message=result.message;e.message_error=!result.saved;
    if(result.saved) {
        // The avatar keeps the saved shape until the simulator sends it back.
        for(const auto& [slot,byte]:wearable_edit_bytes())self_saved_[slot]=byte;
        self_saved_until_=Clock::now()+std::chrono::minutes(1);
        e.base=e.weights;e.base_textures=e.textures;
        if(composites_)composites_->end_edit(true);
        apply_self_parameters();
    }
    render_wearable_editor();
}

bool Ui::wearable_editor_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    auto& e=wearable_editor_;
    if(id=="wearable-editor"){if(type=="windowclose")close_generic_wearable_editor();return type=="windowclose";}
    if(id=="we-item" && type=="change") {
        const auto chosen=static_cast<Rml::ElementFormControlSelect*>(current)->GetValue();
        if(e.open && !chosen.empty() && chosen!=e.item){const std::string item=chosen;close_generic_wearable_editor();open_generic_wearable_editor(item);}
        return true;
    }
    if(!e.open)return false;
    if(id=="we-revert") {
        if(!e.loaded)return true;
        e.weights=e.base;e.textures=e.base_textures;e.message.clear();
        preview_wearable_edit();render_wearable_editor();return true;
    }
    if(id=="we-save") {
        if(!e.loaded || !wearable_edit_dirty() || !e.savable || wearable_saving_ || !session_ || !shape_definition_)return true;
        session::WearableSave save;save.wearable=e.type;save.item=e.item;
        save.weights=avatar::changed_wearable_weights(*shape_definition_,type_noun(e.type),e.base,e.weights);
        for(const auto& [entry,image]:e.textures){const auto base=e.base_textures.find(entry);if(base==e.base_textures.end() || base->second!=image)save.textures[entry]=session::inventory_uuid(image);}
        if(session_->save_wearable(std::move(save))){wearable_saving_=e.type;e.message.clear();}
        else {e.message="The "+type_noun(e.type)+" could not be saved right now. Try again in a moment.";e.message_error=true;}
        render_wearable_status();return true;
    }
    if(current->IsClassSet("we-panel")) {
        const auto panel=unsigned(current->GetAttribute<int>("data-panel",0));
        if(panel!=e.panel){e.panel=panel;kept_element("we-body")->SetScrollTop(0);render_wearable_editor();}
        return true;
    }
    if(current->IsClassSet("we-slider")) {
        if(type!="change" || !shape_definition_)return true;
        const auto parameter=unsigned(current->GetAttribute<int>("data-id",0));
        const auto index=shape_definition_->parameter_ids.find(parameter);if(index==shape_definition_->parameter_ids.end())return true;
        const auto& p=shape_definition_->parameters[index->second];
        const auto value=std::strtod(static_cast<Rml::ElementFormControlInput*>(current)->GetValue().c_str(),nullptr);
        const auto weight=avatar::slider_weight(p,value);
        if(const auto found=e.weights.find(parameter);found==e.weights.end() || found->second==weight)return true;
        e.weights[parameter]=weight;e.message.clear();e.preview_due=true;
        const auto key=std::to_string(parameter);
        if(auto* shown=document_->GetElementById("we-value-"+key))text(shown,percent(value));
        const auto base=e.base.find(parameter);
        if(auto* label=document_->GetElementById("we-label-"+key))label->SetClass("changed",base!=e.base.end() && std::abs(base->second-weight)>1e-4f);
        render_wearable_status();return true;
    }
    if(current->IsClassSet("we-texture")) {
        if(type!="click" || !e.loaded)return true;
        const auto entry=unsigned(current->GetAttribute<int>("data-entry",0));
        const auto found=e.textures.find(entry);if(found==e.textures.end())return true;
        e.picking=int(entry);e.picking_was=found->second;
        open_texture_picker(e.type==13 ? picker::Target::wearable_alpha : picker::Target::wearable);
        return true;
    }
    if(id=="we-color") {
        if(type!="click" || !e.loaded || !shape_definition_)return true;
        const auto color=avatar::wearable_color(*shape_definition_,type_noun(e.type));if(!color)return true;
        const auto weight=[&](unsigned parameter){const auto found=e.weights.find(parameter);return found==e.weights.end() ? 1.f : std::clamp(found->second,0.f,1.f);};
        const auto set=[this,ids=*color,item=e.item](const color::Rgb& rgb) {
            auto& state=wearable_editor_;if(!state.open || state.item!=item)return;
            state.weights[ids[0]]=std::clamp(rgb.r,0.f,1.f);state.weights[ids[1]]=std::clamp(rgb.g,0.f,1.f);state.weights[ids[2]]=std::clamp(rgb.b,0.f,1.f);
            state.message.clear();state.preview_due=true;render_wearable_editor();
        };
        ColorPickerRequest request;request.title=e.name+": Color";request.initial={weight((*color)[0]),weight((*color)[1]),weight((*color)[2])};
        request.changed=set;request.accepted=[this,set](const color::Rgb& rgb){set(rgb);wearable_editor_.coloring=false;};
        request.cancelled=[this]{wearable_editor_.coloring=false;};
        e.coloring=true;color_picker().open(std::move(request));
        return true;
    }
    return false;
}
}
