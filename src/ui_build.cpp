#include "ui.h"
#include "rlv_parts.h"
#include "ui_elements.h"
#include "inventory.h"
#include "ui_color_picker.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Input.h>
#include <cmath>
#include <cstdio>
#include <format>
#include <optional>
#include <sstream>
#include <stdexcept>
namespace prism {
namespace {
bool lists(const Rml::String& names,const Rml::String& name) {
    std::istringstream words(names);for(std::string word;words>>word;)if(word==name)return true;
    return false;
}
// One choice per data-group: its switch button is marked, and only the pages whose data-page lists the choice show.
void choose(Rml::Element* window,const Rml::String& group,const Rml::String& choice) {
    Rml::ElementList elements;
    window->GetElementsByClassName(elements,"build-switch");
    for(auto* element:elements)if(element->GetAttribute<Rml::String>("data-group","")==group)
        element->SetClass("selected",element->GetAttribute<Rml::String>("data-page","")==choice);
    elements.clear();window->GetElementsByClassName(elements,"build-page");
    for(auto* element:elements)if(element->GetAttribute<Rml::String>("data-group","")==group)
        element->SetClass("gone",!lists(element->GetAttribute<Rml::String>("data-page",""),choice));
}
// The Build window's options kept in the preferences, with their defaults. As in the previous viewer, Edit linked parts and
// the Create tool's copy options are not: each session starts with them off.
struct SavedOption {const char* id;const char* key;bool fallback;};
constexpr SavedOption saved_options[]{{"build-snap","build.snap",true},{"build-stretch-both","build.stretch_both",true},
    {"build-stretch-textures","build.stretch_textures",true},{"build-create-keep","build.keep_tool",false},{"build-lock-repeat","build.lock_layers",false}};
constexpr auto grid_units_key="build.grid_units";
std::optional<float> grid_units(const Rml::Element* field) {
    float value=0;
    if(std::sscanf(field->GetAttribute<Rml::String>("value","").c_str(),"%f",&value)==1 && std::isfinite(value) && value>=.01f && value<=256)return value;
    return std::nullopt;
}
}
void Ui::bind_build(Rml::ElementDocument* document) {
    auto* window=document->GetElementById("build");
    window->AddEventListener("windowclose",this);
    // The shortcuts hang from the title bar's Prism button, so they stay while the pointer is on either.
    Rml::ElementList extra;window->GetElementsByClassName(extra,"window-extra");
    if(auto* tips=document->GetElementById("build-tips");tips && !extra.empty())extra[0]->AppendChild(tips->GetParentNode()->RemoveChild(tips));
    for(const char* id:{"object-menu-edit","dock-build","object-menu-delete","object-delete-confirm","object-delete-cancel",
                        "build-diffuse-texture","build-sculpt-texture","build-light-texture","build-normal-texture","build-specular-texture","build-pbr-material","build-pbr-choose",
                        "build-link","build-unlink","build-part-previous","build-part-next"})
        document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("build-create-copy")->AddEventListener("change",this);
    for(const auto& option:saved_options)if(auto* box=document->GetElementById(option.id)) {
        if(UserPrefs::Get(option.key,option.fallback))box->SetAttribute("checked","");else box->RemoveAttribute("checked");
        box->AddEventListener("change",this);
    }
    if(auto* units=document->GetElementById("build-grid-units")) {
        units->SetAttribute("value",std::format("{:.3f}",UserPrefs::Get(grid_units_key,1.f)));
        for(const char* event:{"blur","keydown"})units->AddEventListener(event,this);
    }
    dim_build_rows(document->GetElementById("build-create-page"));
    document->GetElementById("object-delete")->AddEventListener("windowclose",this);
    bind_build_general(document);
    bind_build_object(document);
    bind_build_contents(document);
    bind_build_land(document);
    Rml::ElementList elements;
    for(const char* name:{"build-switch","build-toggle"}) {
        elements.clear();window->GetElementsByClassName(elements,name);
        for(auto* element:elements)element->AddEventListener("click",this);
    }
    elements.clear();window->GetElementsByClassName(elements,"build-choice");
    for(auto* element:elements)element->AddEventListener("change",this);
}
void Ui::set_build_mode(bool on,const char* tool) {
    if(!document_ || (on && !hud_visible()))return;
    if(on && !build_visible_ && rlv_world() && !rlv_world()->may_build()) {refuse_rlv("Build");return;}
    if(on)restore_window("build");
    if(on && !build_visible_)choose(kept_element("build"),"tool",tool);
    if(build_visible_==on)return;
    // Leaving build mode cancels a texture being chosen: what it previewed is put back.
    if(!on)close_texture_picker(false);
    if(!on && build_color_preview_.open && color_picker().is_open())color_picker().cancel();
    build_visible_=on;apply_settings();
}
bool Ui::build_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();const auto type=event.GetType();
    if(id=="build" && type=="windowclose"){set_build_mode(false);return true;}
    if(id=="object-menu-edit" && type=="click"){
        hide_object_menu();set_build_mode(true);
        if(std::exchange(edit_part_next_,false) && build_visible_)edit_linked_part();
        return true;
    }
    if(id=="dock-build" && type=="click"){if(!restore_window("build"))set_build_mode(!build_visible_,"create");return true;}
    if(type=="change")for(const auto& option:saved_options)if(id==option.id){UserPrefs::Save(option.key,element->HasAttribute("checked"));return true;}
    if(id=="build-grid-units" && (type=="blur" || type=="keydown")) {
        if(type=="blur" || event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN)
            if(const auto value=grid_units(element);value && *value!=UserPrefs::Get(grid_units_key,1.f))UserPrefs::Save(grid_units_key,*value);
        return true;
    }
    if((id=="build-link" || id=="build-unlink") && type=="click"){if(build_link_)build_link_(id=="build-unlink");return true;}
    if((id=="build-part-previous" || id=="build-part-next") && type=="click"){if(!element->HasAttribute("disabled") && build_part_)build_part_(id=="build-part-next");return true;}
    // Center copy and Rotate copy only mean something while Copy selection is ticked.
    if(id=="build-create-copy" && type=="change") {
        const bool on=element->HasAttribute("checked");
        for(const char* other:{"build-create-center","build-create-rotate"})
            if(auto* box=kept_element(other)){if(on)box->RemoveAttribute("disabled");else box->SetAttribute("disabled","");}
        dim_build_rows(kept_element("build-create-page"));
        return true;
    }
    if(id=="object-menu-delete" && type=="click") {
        auto action=std::move(delete_action_);hide_object_menu();
        if(action)action();
        return true;
    }
    if(id=="object-delete-confirm" && type=="click") {
        auto confirm=std::move(delete_confirmed_);delete_declined_={};close_object_delete();
        if(confirm)confirm();
        return true;
    }
    if((id=="object-delete-cancel" && type=="click") || (id=="object-delete" && type=="windowclose")){close_object_delete();return true;}
    auto* window=document_ ? kept_element("build") : nullptr;
    if(!window || !element->Closest("#build"))return false;
    if(type=="click" && (id=="build-diffuse-texture" || id=="build-sculpt-texture" || id=="build-light-texture" || id=="build-normal-texture" || id=="build-specular-texture" ||
                         id=="build-pbr-material" || id=="build-pbr-choose")) {
        if(!element->HasAttribute("disabled"))
            open_texture_picker(id=="build-diffuse-texture" ? picker::Target::diffuse : id=="build-sculpt-texture" ? picker::Target::sculpt :
                                id=="build-normal-texture" ? picker::Target::normal : id=="build-specular-texture" ? picker::Target::specular :
                                id=="build-pbr-material" || id=="build-pbr-choose" ? picker::Target::material : picker::Target::projector);
        return true;
    }
    if(build_general_event(event))return true;
    if(build_object_event(event))return true;
    if(build_contents_event(event))return true;
    if(build_land_event(event))return true;
    if(type=="click" && element->IsClassSet("build-switch") && !element->HasAttribute("disabled")) {
        choose(window,element->GetAttribute<Rml::String>("data-group",""),element->GetAttribute<Rml::String>("data-page",""));return true;
    }
    if(type=="click" && element->IsClassSet("build-toggle")) {
        auto* target=kept_element(element->GetAttribute<Rml::String>("data-target",""));
        if(target){target->SetClass("gone",!target->IsClassSet("gone"));element->SetClass("selected",!target->IsClassSet("gone"));}
        return true;
    }
    if(type=="change" && element->IsClassSet("build-choice")) {
        choose(window,element->GetAttribute<Rml::String>("data-group",""),static_cast<Rml::ElementFormControlSelect*>(element)->GetValue());return true;
    }
    return false;
}
void Ui::show_build_choice(const char* id) {
    auto* window=document_ ? kept_element("build") : nullptr;
    auto* select=document_ ? kept_element(id) : nullptr;
    if(!window || !select)return;
    choose(window,select->GetAttribute<Rml::String>("data-group",""),static_cast<Rml::ElementFormControlSelect*>(select)->GetValue());
}
void Ui::dim_build_rows(Rml::Element* page) {
    if(!page)return;
    Rml::ElementList rows;
    for(const char* name:{"build-row","build-check"}) {
        rows.clear();page->GetElementsByClassName(rows,name);
        for(auto* row:rows) {
            bool any=false,all_off=true;
            for(const char* tag:{"input","select","button"}) {
                Rml::ElementList controls;row->GetElementsByTagName(controls,tag);
                for(auto* control:controls){any=true;all_off=all_off && control->HasAttribute("disabled");}
            }
            row->SetClass("build-off",any && all_off);
        }
    }
}
namespace {
Rml::String selected_page(Rml::Element* window,const char* group) {
    Rml::ElementList switches;window->GetElementsByClassName(switches,"build-switch");
    for(auto* element:switches)
        if(element->IsClassSet("selected") && element->GetAttribute<Rml::String>("data-group","")==group)return element->GetAttribute<Rml::String>("data-page","");
    return {};
}
}
std::optional<build::Tool> Ui::build_tool() const {
    auto* window=build_visible_ && document_ ? kept_element("build") : nullptr;
    if(!window || selected_page(window,"tool")!="edit")return {};
    const auto mode=selected_page(window,"edit-mode");
    if(mode=="move")return build::Tool::move;
    if(mode=="rotate")return build::Tool::rotate;
    if(mode=="stretch")return build::Tool::stretch;
    return {};
}
void Ui::edit_linked_part() {
    edit_part_next_=!build_visible_;
    if(build_visible_ && document_)kept_element("build-edit-linked")->SetAttribute("checked","");
}
bool Ui::build_edit_parts() const {
    auto* element=build_visible_ && document_ ? kept_element("build-edit-linked") : nullptr;
    return element && element->HasAttribute("checked");
}
bool Ui::build_face_mode() const {
    auto* window=build_visible_ && document_ ? kept_element("build") : nullptr;
    return window && selected_page(window,"tool")=="edit" && selected_page(window,"edit-mode")=="face";
}
build::Settings Ui::build_settings() const {
    build::Settings settings;
    if(!document_)return settings;
    const auto checked=[&](const char* id){auto* element=kept_element(id);return element && element->HasAttribute("checked");};
    settings.snap=checked("build-snap");settings.both_sides=checked("build-stretch-both");
    if(auto* grid=dynamic_cast<Rml::ElementFormControlSelect*>(kept_element("build-grid-mode")))settings.local=grid->GetValue()=="local";
    if(auto* units=kept_element("build-grid-units"))if(const auto value=grid_units(units))settings.grid=*value;
    return settings;
}
void Ui::set_build_selection(const build::Selection& selection) {
    if(!document_)return;
    using State=build::Selection::State;
    if(selection.state!=State::none) {
        const bool attachment=selection.worn || selection.hud;
        if(build_reference_attachment_!=attachment) {
            build_reference_attachment_=attachment;
            if(auto* grid=dynamic_cast<Rml::ElementFormControlSelect*>(kept_element("build-grid-mode")))grid->SetValue(attachment ? "local" : "world");
        }
    }
    std::string status;
    switch(selection.state) {
    case State::none: status="Nothing selected";break;
    case State::editable:
        status=build_faces_ ? (build_faces_==1 ? std::string("1 face selected") : std::to_string(build_faces_)+" faces selected") :
               selection.child ? std::string("Child prim selected") : build_part_number_==1 ? std::string("Root prim selected") :
               selection.parts==1 ? std::string("1 prim selected") : "Linkset of "+std::to_string(selection.parts)+" prims selected";
        if(selection.hud)status+=" (HUD)";else if(selection.worn)status+=" (worn)";
        if(build_selected_>1 && !build_faces_)status=std::to_string(build_selected_)+" objects selected";
        break;
    case State::locked: status="This object is locked";break;
    case State::no_move: status="You can't move this object";break;
    case State::no_modify: status="You can't modify this object";break;
    case State::attachment: status="This attachment can't be moved (rigged, or not yours)";break;
    case State::other_region: status="This object is in another region";break;
    }
    if(selection.several)status=selection.state==State::no_modify ? "You can't modify all of these objects" : "You can't move all of these objects";
    const bool message=std::chrono::steady_clock::now()<build_message_until_;
    if(message)status=build_message_;
    if(status!=build_status_) {
        build_status_=status;
        if(auto* element=kept_element("build-selection-status")) {
            element->SetInnerRML(Rml::StringUtilities::EncodeRml(status));
            element->SetClass("build-refused",message || (selection.state!=State::none && selection.state!=State::editable));
        }
    }
    static constexpr const char* ids[9]{"build-position-x","build-position-y","build-position-z","build-size-x","build-size-y","build-size-z",
                                       "build-rotation-x","build-rotation-y","build-rotation-z"};
    auto* focus=context_ ? context_->GetFocusElement() : nullptr;
    const auto now=std::chrono::steady_clock::now();
    for(unsigned i=0;i<9;++i) {
        auto* field=kept_element(ids[i]);
        const bool allowed=i>=3 && i<6 ? selection.can_stretch : selection.can_move;
        if(field && allowed==field->HasAttribute("disabled")) {if(allowed)field->RemoveAttribute("disabled");else field->SetAttribute("disabled","");}
        // Just after typing a value, what was typed stays until the simulator has had time to answer.
        if(now<build_field_hold_[i])continue;
        std::string text;
        if(selection.state!=State::none) {
            const float value=i<3 ? selection.position[i] : i<6 ? selection.size[i-3] : selection.rotation[i-6];
            char buffer[32];std::snprintf(buffer,sizeof buffer,i<6 ? "%.3f" : "%.2f",value==0 ? 0.f : value);text=buffer;
        }
        if(text==build_fields_[i])continue;
        auto* element=kept_element(ids[i]);
        // A field being typed in keeps what is typed.
        if(!element || element==focus)continue;
        build_fields_[i]=text;element->SetAttribute("value",text);
    }
    // Transform Copy takes the rows as shown; Paste, and each of its choices, what may be changed.
    const auto enable=[&](const char* id,bool on){auto* e=kept_element(id);if(e && on==e->HasAttribute("disabled")){if(on)e->RemoveAttribute("disabled");else e->SetAttribute("disabled","");}};
    const bool clip=build_clipboard_.transform.has_value() && selection.state!=State::none;
    enable("build-transform-copy",selection.state!=State::none);
    enable("build-transform-paste",clip && (selection.can_move || selection.can_stretch));
    enable("build-paste-position",clip && selection.can_move);enable("build-paste-rotation",clip && selection.can_move);
    enable("build-paste-size",clip && selection.can_stretch);enable("build-paste-all",clip && selection.can_move && selection.can_stretch);
    if(!clip || !(selection.can_move || selection.can_stretch))
        if(auto* panel=kept_element("build-transform-paste-panel");panel && !panel->IsClassSet("gone")) {
            panel->SetClass("gone",true);
            if(auto* paste=kept_element("build-transform-paste"))paste->SetClass("selected",false);
        }
}
void Ui::set_delete_action(std::function<void()> action) {
    delete_action_=std::move(action);
    kept_element("object-menu-delete")->SetClass("gone",!delete_action_);
    place_object_menu();
}
void Ui::set_build_transform_handler(std::function<void(build::TransformField,const build::Vec3&)> handler) {build_transform_=std::move(handler);}
void Ui::confirm_object_delete(const std::string& message,std::function<void()> confirm) {
    confirm_action("Delete object",message,"Delete",std::move(confirm));
}
void Ui::close_object_delete() {
    delete_confirmed_={};
    const auto declined=std::exchange(delete_declined_,{});
    if(document_)static_cast<UiWindow*>(kept_element("object-delete"))->SetOpen(false);
    if(declined)declined();
}
std::optional<build::LandSettings> Ui::build_land() const {
    auto* window=build_visible_ && document_ ? kept_element("build") : nullptr;
    if(!window || selected_page(window,"tool")!="land")return {};
    using Mode=build::LandMode;
    build::LandSettings settings;
    const auto mode=selected_page(window,"land-mode");
    settings.mode=mode=="flatten" ? Mode::flatten : mode=="raise" ? Mode::raise : mode=="lower" ? Mode::lower : mode=="smooth" ? Mode::smooth :
        mode=="roughen" ? Mode::roughen : mode=="revert" ? Mode::revert : Mode::select;
    const auto value=[&](const char* id,float fallback) {
        auto* field=dynamic_cast<Rml::ElementFormControl*>(kept_element(id));float number=0;
        return field && std::sscanf(field->GetValue().c_str(),"%f",&number)==1 && std::isfinite(number) ? number : fallback;
    };
    settings.size=std::clamp(value("build-land-size",2),1.f,11.f);
    settings.strength=std::pow(10.f,std::clamp(value("build-land-strength",0),-1.f,2.f)); // the slider is its power of ten
    return settings;
}
void Ui::use_land_tool() {
    if(!document_ || !hud_visible())return;
    set_build_mode(true,"land");
    if(!build_visible_)return;
    auto* window=kept_element("build");choose(window,"tool","land");choose(window,"land-mode","select");
}
std::optional<std::string> Ui::build_create_shape() const {
    auto* window=build_visible_ && document_ ? kept_element("build") : nullptr;
    if(!window || selected_page(window,"tool")!="create")return {};
    return std::string(selected_page(window,"create-shape"));
}
bool Ui::build_keep_create() const {
    auto* keep=document_ ? kept_element("build-create-keep") : nullptr;
    return keep && keep->HasAttribute("checked");
}
std::optional<Ui::CreateCopy> Ui::build_create_copy() const {
    const auto checked=[&](const char* id){auto* box=document_ ? kept_element(id) : nullptr;return box && box->HasAttribute("checked");};
    if(!checked("build-create-copy"))return std::nullopt;
    return CreateCopy{checked("build-create-center"),checked("build-create-rotate")};
}
bool Ui::build_stretch_textures() const {
    auto* box=document_ ? kept_element("build-stretch-textures") : nullptr;
    return box && box->HasAttribute("checked");
}
void Ui::set_build_part(std::optional<int> number,std::size_t count,bool cycle) {
    if(!document_)return;
    const int shown=number ? *number : -1;
    if(shown==build_part_number_ && count==build_part_count_ && cycle==build_part_cycle_)return;
    build_part_number_=shown;build_part_count_=count;build_part_cycle_=cycle;
    for(const char* id:{"build-part-previous","build-part","build-part-next"})if(auto* element=kept_element(id))element->SetClass("gone",!number);
    if(auto* label=kept_element("build-part"))label->SetInnerRML(!number ? std::string() : *number ? "Link "+std::to_string(*number)+" of "+std::to_string(count) : std::string("Link 0"));
    for(const char* id:{"build-part-previous","build-part-next"})
        if(auto* button=kept_element(id)){if(cycle)button->RemoveAttribute("disabled");else button->SetAttribute("disabled","");}
}
void Ui::set_build_land_impact(std::optional<int> impact) {
    if(!document_)return;
    const int shown=impact ? *impact : -1;
    if(shown==build_land_impact_)return;
    build_land_impact_=shown;
    if(auto* label=kept_element("build-land-impact")){label->SetClass("gone",!impact);label->SetInnerRML(impact ? "Land impact "+std::to_string(*impact) : std::string());}
}
void Ui::start_create() {
    if(!document_ || !hud_visible())return;
    auto* window=kept_element("build");
    set_build_mode(true,"create");
    choose(window,"tool","create");choose(window,"create-shape","cube");
}
void Ui::use_edit_tool() {
    if(!document_)return;
    auto* window=kept_element("build");
    choose(window,"tool","edit");choose(window,"edit-mode","move");
}
// Escape leaves a field being typed in first, then leaves build mode. Create, link and duplicate are keymap actions (Ui::bind_keys).
bool Ui::build_key(UINT message,WPARAM key) {
    if(!build_visible_ || key!=VK_ESCAPE || (message!=WM_KEYDOWN && message!=WM_KEYUP))return false;
    auto* focus=context_->GetFocusElement();
    // The script editor's fields (and its code) are its own: Escape there does not leave build mode.
    const bool field=focus_keys()==FocusKeys::typing || (focus && (focus->Closest("#script-editor") || focus->Closest("#notecard-editor")));
    const bool inside=focus && focus->Closest("#build");
    if(field && !inside)return false;
    if(message==WM_KEYDOWN) {
        if(field)document_->Focus();
        else set_build_mode(false);
    }
    return true;
}
}
