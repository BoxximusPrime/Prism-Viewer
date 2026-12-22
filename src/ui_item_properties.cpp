#include "ui.h"
#include "rlv.h"
#include "ui_elements.h"
#include "inventory.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <charconv>
#include <ctime>
// Properties (the inventory's right-click menu): an item's name, description, creator, owner, date, permissions and sale
// terms, or a folder's name, date and contents. Edits are kept in the window until Save sends them in one request.
// What can be changed follows Second Life's rules: only your own items in your own folders; next-owner permissions within
// the item's base permissions; anyone-copy needs copy and transfer; sale needs transfer (and copy, to sell copies).
namespace prism {
namespace {
constexpr std::uint32_t share_mask=session::permission_modify|session::permission_copy|session::permission_move;
Rml::ElementFormControlInput* field(Rml::Element* element) {return dynamic_cast<Rml::ElementFormControlInput*>(element);}
bool checked(Rml::Element* element) {return element && element->HasAttribute("checked");}
void set_checked(Rml::Element* element,bool on) {if(on)element->SetAttribute("checked","");else element->RemoveAttribute("checked");}
void set_enabled(Rml::Element* element,bool on) {if(on)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");}
// The server sends a sale type by name or number.
std::string sale_name(const std::string& type) {
    if(type=="1" || type=="orig")return "orig";
    if(type=="2" || type=="copy")return "copy";
    if(type=="3" || type=="cntn")return "cntn";
    return "not";
}
std::string date_time(std::int64_t seconds) {
    const auto time=static_cast<std::time_t>(seconds);std::tm local{};char text[32];
    return seconds>0 && localtime_s(&local,&time)==0 && std::strftime(text,sizeof text,"%m/%d/%y %H:%M",&local) ? std::string(text) : std::string{};
}
std::string counted(std::size_t n,const char* one,const char* many) {return std::to_string(n)+" "+(n==1?one:many);}
}

void Ui::bind_item_properties(Rml::ElementDocument* document) {
    document->GetElementById("inventory-menu-properties")->AddEventListener("click",this);
    document->GetElementById("item-properties")->AddEventListener("windowclose",this);
    for(const char* id:{"ip-save","ip-close","ip-creator","ip-owner"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("ip-sale")->AddEventListener("change",this);
    for(const char* id:{"ip-name","ip-description","ip-sale-price"})document->GetElementById(id)->AddEventListener("keydown",this);
}

void Ui::open_item_properties(const std::string& id) {
    if(!inventory_model_)return;
    if(rlv_held(rlv::Behaviour::showinv)){refuse_rlv("Properties");return;}
    auto item=inventory_model_->item_record(id);
    const auto folder=item ? std::nullopt : inventory_model_->folder_record(id);
    if(!item && !folder)return;
    item_properties_id_=id;item_properties_item_=item;
    auto* window=static_cast<UiWindow*>(kept_element("item-properties"));
    window->SetClass("item",item.has_value());window->SetClass("folder",!item);
    const bool editable=inventory_model_->can_rename(id);
    auto* name=field(kept_element("ip-name"));name->SetValue(item?item->name:folder->name);set_enabled(name,editable);
    kept_element("ip-icon")->SetAttribute("src",Rml::String(item?inventory_icon(*item):inventory_icon(folder->preferred_type)));
    text("ip-created",date_time(item?item->created_at:folder->created_at));
    text("ip-status","");
    kept_element("ip-save")->SetClass("gone",!editable);
    text("ip-close",editable?"Cancel":"Close");
    if(folder) {
        const auto [folders,items]=inventory_model_->folder_counts(id);
        text("ip-contents",counted(folders,"folder","folders")+", "+counted(items,"item","items"));
    } else {
        auto* description=field(kept_element("ip-description"));description->SetValue(item->description);set_enabled(description,editable);
        const auto base=item->base_mask,owner=item->owner_mask;
        using namespace session;
        set_checked(kept_element("ip-you-modify"),owner&permission_modify);set_checked(kept_element("ip-you-copy"),owner&permission_copy);set_checked(kept_element("ip-you-transfer"),owner&permission_transfer);
        for(const auto& [control,bit]:{std::pair{"ip-next-modify",permission_modify},std::pair{"ip-next-copy",permission_copy},std::pair{"ip-next-transfer",permission_transfer}}) {
            auto* box=kept_element(control);set_checked(box,item->next_owner_mask&bit);set_enabled(box,editable && (base&bit));
        }
        auto* group=kept_element("ip-group-share");set_checked(group,item->group_mask&share_mask);set_enabled(group,editable);
        auto* everyone=kept_element("ip-everyone-copy");set_checked(everyone,item->everyone_mask&permission_copy);
        set_enabled(everyone,editable && (owner&permission_copy) && (owner&permission_transfer));
        const auto sale=sale_name(item->sale_type);
        auto* sale_box=kept_element("ip-sale");set_checked(sale_box,sale!="not");set_enabled(sale_box,editable && (owner&permission_transfer));
        static_cast<Rml::ElementFormControlSelect*>(kept_element("ip-sale-type"))->SetValue(sale=="copy"?"copy":"orig");
        field(kept_element("ip-sale-price"))->SetValue(std::to_string(std::max<std::int64_t>(0,item->sale_price)));
        sync_item_properties_sale();
        item_properties_names_=true;
    }
    // Open first: the names are only looked up while the window is open, and then every frame until they arrive.
    if(!window->IsOpen())window->SetOpen(true);
    update_item_properties();
    window->Focus();
}

// The sale type and price follow the For sale box; selling copies needs copy permission.
void Ui::sync_item_properties_sale() {
    const bool on=checked(kept_element("ip-sale")) && !kept_element("ip-sale")->HasAttribute("disabled");
    const bool copies=item_properties_item_ && (item_properties_item_->owner_mask&session::permission_copy);
    auto* type=static_cast<Rml::ElementFormControlSelect*>(kept_element("ip-sale-type"));
    if(!copies && type->GetValue()=="copy")type->SetValue("orig");
    set_enabled(type,on && copies);set_enabled(kept_element("ip-sale-price"),on);
}

// Creator and owner names arrive from the name service after the window opens.
void Ui::update_item_properties() {
    if(!item_properties_names_ || !item_properties_item_)return;
    if(!static_cast<UiWindow*>(kept_element("item-properties"))->IsOpen()) {item_properties_names_=false;return;}
    auto names=session_?session_->avatar_names():std::shared_ptr<session::AvatarNames>{};
    const bool object=item_properties_item_->type=="object" || item_properties_item_->type=="6";
    bool pending=false;
    for(const auto& [control,person]:{std::pair{"ip-creator",item_properties_item_->creator},std::pair{"ip-owner",item_properties_item_->owner}}) {
        const auto id=session::parse_uuid(person);const bool known=id && *id!=session::Uuid{};
        auto* element=kept_element(control);element->SetAttribute("data-person",known?person:std::string{});element->SetClass("ip-link",known);
        // Second Life sends no creator for an object whose linked parts were made by different people.
        if(!known) {text(control,std::string(object && element->GetId()=="ip-creator"?"Multiple":"Unknown"));continue;}
        const auto name=names?names->get(*id):std::nullopt;
        if(!name || (name->display.empty() && name->username.empty())) {
            if(names && names->unresolved(*id)) {text(control,"Unknown");continue;}
            pending=true;text(control,"Loading…");continue;
        }
        text(control,listed_name(*id,name->display.empty()?name->username:name->display));
    }
    item_properties_names_=pending;
}

void Ui::save_item_properties() {
    auto* window=static_cast<UiWindow*>(kept_element("item-properties"));
    if(!inventory_model_ || item_properties_id_.empty()) {window->SetOpen(false);return;}
    const auto name=field(kept_element("ip-name"))->GetValue();
    bool queued=true,changed=false;
    if(!item_properties_item_) {
        changed=name!=inventory_model_->name(item_properties_id_).value_or("");
        if(changed)queued=inventory_model_->rename(item_properties_id_,name);
    } else {
        using namespace session;
        const auto& item=*item_properties_item_;
        Inventory::ItemProperties edit;
        edit.name=name;edit.description=field(kept_element("ip-description"))->GetValue();
        edit.next_owner_mask=item.next_owner_mask|permission_move;
        for(const auto& [control,bit]:{std::pair{"ip-next-modify",permission_modify},std::pair{"ip-next-copy",permission_copy},std::pair{"ip-next-transfer",permission_transfer}})
            edit.next_owner_mask=checked(kept_element(control)) ? edit.next_owner_mask|bit : edit.next_owner_mask&~bit;
        edit.group_mask=checked(kept_element("ip-group-share")) ? item.group_mask|(item.owner_mask&share_mask) : item.group_mask&~share_mask;
        edit.everyone_mask=checked(kept_element("ip-everyone-copy")) ? item.everyone_mask|permission_copy : item.everyone_mask&~permission_copy;
        edit.sale_type=checked(kept_element("ip-sale")) ? static_cast<Rml::ElementFormControlSelect*>(kept_element("ip-sale-type"))->GetValue() : "not";
        const auto price_text=field(kept_element("ip-sale-price"))->GetValue();
        std::int64_t price=0;const auto parsed=std::from_chars(price_text.data(),price_text.data()+price_text.size(),price);
        if(edit.sale_type!="not" && (parsed.ec!=std::errc{} || parsed.ptr!=price_text.data()+price_text.size() || price<0 || price>999999)) {
            text("ip-status","Enter a price from 0 to 999999");return;
        }
        edit.sale_price=edit.sale_type=="not" ? item.sale_price : price;
        changed=edit.name!=item.name || edit.description!=item.description || edit.next_owner_mask!=(item.next_owner_mask|permission_move) ||
                edit.group_mask!=item.group_mask || edit.everyone_mask!=item.everyone_mask || edit.sale_type!=sale_name(item.sale_type) ||
                edit.sale_price!=item.sale_price;
        if(changed)queued=inventory_model_->set_properties(item_properties_id_,std::move(edit));
    }
    if(!queued) {text("ip-status","This cannot be changed");return;}
    window->SetOpen(false);
    if(changed) {inventory_revision_=UINT64_MAX;inventory_refresh_={};}
}

bool Ui::item_properties_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();const auto& type=event.GetType();
    if(id=="inventory-menu-properties") {
        if(type!="click" || element->HasAttribute("disabled"))return true;
        kept_element("inventory-item-menu")->SetClass("gone",true);
        const auto targets=inventory_context_targets();
        if(targets.size()==1)open_item_properties(*targets.begin());
        return true;
    }
    if(id=="item-properties") {
        if(type=="windowclose") {item_properties_id_.clear();item_properties_item_.reset();item_properties_names_=false;}
        return true;
    }
    if(id=="ip-save") {save_item_properties();return true;}
    if(id=="ip-close") {static_cast<UiWindow*>(kept_element("item-properties"))->SetOpen(false);return true;}
    if(id=="ip-sale") {sync_item_properties_sale();return true;}
    if(id=="ip-creator" || id=="ip-owner") {
        const auto person=session::parse_uuid(element->GetAttribute<Rml::String>("data-person",""));
        if(person)open_profile(*person,element->GetInnerRML());
        return true;
    }
    if(id=="ip-name" || id=="ip-description" || id=="ip-sale-price") {
        if(type=="keydown" && event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN)save_item_properties();
        return true;
    }
    return false;
}

}
