#include "ui.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
// The Inventory window's Filter menu (InventoryFilter): kinds of item, who made them, how old. For this session only.
namespace prism {

void Ui::bind_inventory_filter(Rml::ElementDocument* document) {
    document->GetElementById("inventory-filter")->AddEventListener("click",this);
    auto* menu=document->GetElementById("inventory-filter-menu");
    menu->AddEventListener("change",this);menu->AddEventListener("click",this);
}

void Ui::apply_inventory_filter() {
    if(!document_ || inventory_filter_updating_)return;
    session::InventoryFilter filter;filter.kinds=0;
    Rml::ElementList boxes;kept_element("inventory-filter-kinds")->GetElementsByTagName(boxes,"input");
    for(auto* box:boxes)if(box->HasAttribute("checked"))filter.kinds|=1u<<box->GetAttribute<int>("data-kind",0);
    const auto checked=[&](const char* id){return kept_element(id)->HasAttribute("checked");};
    filter.always_folders=checked("inventory-filter-folders");filter.mine=checked("inventory-filter-mine");filter.others=checked("inventory-filter-others");
    const auto value=[&](const char* id){return std::atoll(static_cast<Rml::ElementFormControlSelect*>(kept_element(id))->GetValue().c_str());};
    filter.age=int(value("inventory-filter-age"));filter.seconds=value("inventory-filter-span");
    auto* span=kept_element("inventory-filter-span");
    if(filter.age)span->RemoveAttribute("disabled"); else if(!span->HasAttribute("disabled"))span->SetAttribute("disabled","");
    kept_element("inventory-filter")->SetClass("filtering",filter.restricts());
    if(filter==inventory_filter_)return;
    inventory_filter_=filter;
    if(inventory_model_)inventory_model_->set_filter(filter);
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

bool Ui::inventory_filter_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();
    if(id=="inventory-filter") {auto* menu=kept_element("inventory-filter-menu");menu->SetClass("gone",!menu->IsClassSet("gone"));return true;}
    if(id!="inventory-filter-menu")return false;
    if(event.GetType()=="change") {apply_inventory_filter();return true;}
    if(event.GetType()!="click")return true;
    // All and None tick or clear every kind, then filter once.
    std::string pressed;
    for(auto* element=event.GetTargetElement();element && element!=event.GetCurrentElement();element=element->GetParentNode())
        if(const auto& own=element->GetId();own=="inventory-filter-all" || own=="inventory-filter-none") {pressed=own;break;}
    if(pressed.empty())return true;
    inventory_filter_updating_=true;
    Rml::ElementList boxes;kept_element("inventory-filter-kinds")->GetElementsByTagName(boxes,"input");
    for(auto* box:boxes) {
        if(pressed=="inventory-filter-all") {if(!box->HasAttribute("checked"))box->SetAttribute("checked","");}
        else if(box->HasAttribute("checked"))box->RemoveAttribute("checked");
    }
    inventory_filter_updating_=false;
    apply_inventory_filter();
    return true;
}

}
