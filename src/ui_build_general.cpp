// The Build window's General tab: showing a GeneralModel and turning edits into property changes.
#include "ui.h"
#include "ui_elements.h"
#include "inventory.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <charconv>

namespace prism {
namespace {
constexpr const char* text_fields[]{"build-name","build-description","build-sale-price"};
constexpr const char* checks[]{"build-group-share","build-everyone-move","build-everyone-copy","build-next-modify","build-next-copy",
                               "build-next-transfer","build-for-sale","build-search"};
constexpr const char* selects[]{"build-click-action","build-sale-type","build-group-choice"};

void set_text(Rml::Element* element,const std::string& text) {
    while(auto* child=element->GetFirstChild())element->RemoveChild(child);
    element->AppendChild(element->GetOwnerDocument()->CreateTextNode(text));
}
void enable(Rml::Element* element,bool on) {if(on)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");}
void check(Rml::Element* element,const build::GeneralModel::Check& state) {
    if(state.checked)element->SetAttribute("checked","");else element->RemoveAttribute("checked");
    enable(element,state.enabled);
}
std::string value_of(Rml::Element* element) {return static_cast<Rml::ElementFormControlInput*>(element)->GetValue();}
}

void Ui::bind_build_general(Rml::ElementDocument* document) {
    for(const char* id:text_fields)for(const char* event:{"blur","keydown"})document->GetElementById(id)->AddEventListener(event,this);
    for(const char* id:checks)document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:selects)document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:{"build-uuid-copy","build-group-deed","build-creator","build-owner","build-group"})document->GetElementById(id)->AddEventListener("click",this);
}

void Ui::set_build_change_handler(std::function<void(const session::PropertyChange&)> handler) {build_change_=std::move(handler);}

void Ui::set_build_general(const build::GeneralModel& model,bool force) {
    if(!document_)return;
    if(force)build_general_applied_.reset();
    if(build_general_applied_ && *build_general_applied_==model)return;
    // Setting a control can raise its change event; those are not the user's.
    struct Applying {bool& flag;Applying(bool& f):flag(f){flag=true;}~Applying(){flag=false;}} applying{build_applying_};
    const auto get=[&](const char* id){return kept_element(id);};
    const auto* focus=context_ ? context_->GetFocusElement() : nullptr;
    const auto& old=build_general_applied_;
    const auto put=[&](const char* id,const std::string& text,const std::string* previous) {
        auto* element=get(id);
        // A field being typed in keeps what is typed.
        if(element==focus || (previous && *previous==text))return;
        static_cast<Rml::ElementFormControlInput*>(element)->SetValue(text);
    };
    put("build-name",model.name,old ? &old->name : nullptr);
    put("build-description",model.description,old ? &old->description : nullptr);
    put("build-sale-price",model.price,old ? &old->price : nullptr);
    for(const char* id:{"build-name","build-description"})enable(get(id),model.text_enabled);
    enable(get("build-sale-price"),model.price_enabled);
    set_text(get("build-uuid"),model.present ? model.uuid : std::string("\xE2\x80\x94"));
    enable(get("build-uuid-copy"),model.present);
    const std::string dash="\xE2\x80\x94";
    set_text(get("build-creator"),model.present ? model.creator : dash);
    set_text(get("build-owner"),model.present ? model.owner : dash);
    set_text(get("build-group"),model.present ? model.group : dash);
    // Creator and owner open the person's profile (a group-owned object's owner, the group's); the group opens the group.
    get("build-creator")->SetClass("build-link",model.present && model.creator_id!=session::Uuid{});
    get("build-owner")->SetClass("build-link",model.present && model.owner_id!=session::Uuid{});
    get("build-group")->SetClass("build-link",model.present && model.group_id!=session::Uuid{});
    enable(get("build-group-set"),model.set_group_enabled);
    enable(get("build-group-deed"),model.deed_enabled);
    if(!model.set_group_enabled)if(auto* panel=get("build-group-panel")){panel->SetClass("gone",true);get("build-group-set")->SetClass("selected",false);}
    check(get("build-group-share"),model.share_group);
    check(get("build-everyone-move"),model.everyone_move);check(get("build-everyone-copy"),model.everyone_copy);
    check(get("build-next-modify"),model.next_modify);check(get("build-next-copy"),model.next_copy);check(get("build-next-transfer"),model.next_transfer);
    check(get("build-for-sale"),model.for_sale);check(get("build-search"),model.search);
    enable(get("build-sale-type"),model.sale_type_enabled);
    enable(get("build-click-action"),model.click_enabled);
    set_text(get("build-permission-status"),model.present ? model.permission_status : std::string("Select an object to see its permissions"));
    static_cast<Rml::ElementFormControlSelect*>(get("build-click-action"))->SetValue(model.click_action);
    static_cast<Rml::ElementFormControlSelect*>(get("build-sale-type"))->SetValue(model.sale_type);
    // The group list: none, then the agent's groups; the object's own group first if it is not one of them.
    auto* list=static_cast<Rml::ElementFormControlSelect*>(get("build-group-choice"));
    list->RemoveAll();
    const auto uuid=[](const session::Uuid& id){return session::inventory_uuid(id);};
    list->Add("None","");
    bool listed=model.group_id==session::Uuid{};
    for(const auto& group:model.choices) {
        list->Add(Rml::StringUtilities::EncodeRml(group.name),uuid(group.id));
        listed=listed || group.id==model.group_id;
    }
    if(!listed)list->Add(Rml::StringUtilities::EncodeRml(model.group),uuid(model.group_id));
    list->SetValue(model.group_id==session::Uuid{} ? std::string() : uuid(model.group_id));
    build_general_applied_=model;
}

bool Ui::confirm_action(const std::string& title,const std::string& message,const std::string& label,std::function<void()> confirm,std::function<void()> decline) {
    if(!document_ || !hud_visible() || !confirm)return false;
    if(const auto declined=std::exchange(delete_declined_,{}))declined();
    delete_confirmed_=std::move(confirm);delete_declined_=std::move(decline);
    auto* window=static_cast<UiWindow*>(kept_element("object-delete"));
    window->SetAttribute("title",title);
    kept_element("object-delete-confirm")->SetInnerRML(Rml::StringUtilities::EncodeRml(label));
    set_text(kept_element("object-delete-message"),message);
    window->SetOpen(true);
    return true;
}

bool Ui::build_general_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();const auto type=event.GetType();
    if(type=="click" && (id=="build-creator" || id=="build-owner" || id=="build-group")) {
        if(!build_general_applied_ || !element->IsClassSet("build-link"))return true;
        const auto& shown=*build_general_applied_;
        if(id=="build-creator")open_profile(shown.creator_id,shown.creator);
        else if(id=="build-group" || shown.group_owned)open_group_profile(shown.group_id,shown.group);
        else open_profile(shown.owner_id,shown.owner);
        return true;
    }
    if(!document_ || !build_general_applied_ || !build_change_)return false;
    using Field=session::PropertyChange::Field;
    auto& shown=*build_general_applied_;
    const auto send=[&](session::PropertyChange change){build_change_(change);};
    const auto checked=[&](const char* name){return kept_element(name)->HasAttribute("checked");};
    // A control can raise its change event more than once; only a change from what is shown is sent.
    const auto permission=[&](std::uint8_t mask_field,std::uint32_t bit,const char* box,build::GeneralModel::Check& state) {
        const bool on=checked(box);
        if(on==state.checked)return;
        state.checked=on;
        session::PropertyChange change;change.field=Field::permissions;change.mask_field=mask_field;change.mask=bit;change.set=on;
        send(change);
    };
    const auto sale=[&] {
        session::PropertyChange change;change.field=Field::sale;
        const auto price=value_of(kept_element("build-sale-price"));
        std::int32_t cents=0;
        const auto parsed=std::from_chars(price.data(),price.data()+price.size(),cents);
        if(parsed.ec!=std::errc{} || parsed.ptr!=price.data()+price.size() || cents<0) {
            // A price that isn't a whole number of L$ is put back.
            static_cast<Rml::ElementFormControlInput*>(kept_element("build-sale-price"))->SetValue(shown.price);return;
        }
        const auto type_name=static_cast<Rml::ElementFormControlSelect*>(kept_element("build-sale-type"))->GetValue();
        const auto type=build::sale_type_code(type_name);
        const bool on=checked("build-for-sale");
        if(on==shown.for_sale.checked && price==shown.price && type_name==shown.sale_type)return;
        change.sale_type=on ? type.value_or(session::sale_copy) : session::sale_not;
        change.price=cents;
        send(change);
        shown.for_sale.checked=on;shown.price=price;shown.sale_type=type_name;
    };
    // Text is committed with Enter or when the field loses focus, and only if it changed.
    const bool commit=type=="blur" || (type=="keydown" && event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN);
    if(id=="build-name" || id=="build-description") {
        if(!commit)return false;
        const auto text=value_of(element);
        auto& last=id=="build-name" ? shown.name : shown.description;
        if(text==last || element->HasAttribute("disabled"))return true;
        session::PropertyChange change;change.field=id=="build-name" ? Field::name : Field::description;change.text=text;
        // An empty name is not allowed; the old one comes back.
        if(change.field==Field::name && text.empty()) {static_cast<Rml::ElementFormControlInput*>(element)->SetValue(last);return true;}
        last=text;send(change);return true;
    }
    if(id=="build-sale-price") {
        if(!commit)return false;
        if(value_of(element)!=shown.price)sale();
        return true;
    }
    if(build_applying_)return type=="change";
    if(type=="change") {
        if(id=="build-group-share")permission(session::mask_group,session::permission_modify|session::permission_move|session::permission_copy,"build-group-share",shown.share_group);
        else if(id=="build-everyone-move")permission(session::mask_everyone,session::permission_move,"build-everyone-move",shown.everyone_move);
        else if(id=="build-everyone-copy")permission(session::mask_everyone,session::permission_copy,"build-everyone-copy",shown.everyone_copy);
        else if(id=="build-next-modify")permission(session::mask_next_owner,session::permission_modify,"build-next-modify",shown.next_modify);
        else if(id=="build-next-copy")permission(session::mask_next_owner,session::permission_copy,"build-next-copy",shown.next_copy);
        else if(id=="build-next-transfer")permission(session::mask_next_owner,session::permission_transfer,"build-next-transfer",shown.next_transfer);
        else if(id=="build-for-sale" || id=="build-sale-type")sale();
        else if(id=="build-search") {
            const bool on=checked("build-search");
            if(on==shown.search.checked)return true;
            shown.search.checked=on;
            session::PropertyChange change;change.field=Field::search;change.include=on;send(change);
        } else if(id=="build-click-action") {
            const auto name=static_cast<Rml::ElementFormControlSelect*>(element)->GetValue();
            if(name==shown.click_action)return true;
            if(const auto code=build::click_action_code(name)) {
                shown.click_action=name;
                session::PropertyChange change;change.field=Field::click_action;change.click_action=*code;send(change);
            }
        } else if(id=="build-group-choice") {
            session::PropertyChange change;change.field=Field::group;
            const auto chosen=static_cast<Rml::ElementFormControlSelect*>(element)->GetValue();
            if(!chosen.empty()) {
                const auto parsed=session::parse_uuid(chosen);if(!parsed)return true;
                change.group=*parsed;
            }
            if(change.group==shown.group_id)return true;
            shown.group_id=change.group;
            send(change);
            if(auto* panel=kept_element("build-group-panel")){panel->SetClass("gone",true);kept_element("build-group-set")->SetClass("selected",false);}
        } else return false;
        return true;
    }
    if(type=="click" && id=="build-uuid-copy") {
        Rml::GetSystemInterface()->SetClipboardText(shown.uuid);return true;
    }
    if(type=="click" && id=="build-group-deed") {
        if(!element->HasAttribute("disabled") && shown.deed_group!=session::Uuid{}) {
            const auto group=shown.deed_group;
            confirm_action("Deed object","Deed this object to "+shown.group+"? The group will own it, and you will no longer be able to change it.","Deed",
                [this,group]{
                    if(!build_change_)return;
                    session::PropertyChange change;change.field=Field::deed;change.group=group;build_change_(change);
                });
        }
        return true;
    }
    return false;
}

}
