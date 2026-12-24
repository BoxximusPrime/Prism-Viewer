#include "ui.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
// The Inventory window's Filter menu (InventoryFilter): kinds of item, who made them, how old. For this session only.
// And the Recent tab's range, beside the tabs while that tab is open, kept for each avatar.
namespace prism {
namespace {constexpr const char* recent_key="inventory.recent_seconds";}

void Ui::bind_inventory_filter(Rml::ElementDocument* document) {
    document->GetElementById("inventory-filter")->AddEventListener("click",this);
    auto* menu=document->GetElementById("inventory-filter-menu");
    menu->AddEventListener("change",this);menu->AddEventListener("click",this);
    document->GetElementById("inventory-recent-range")->AddEventListener("change",this);
    recent_model_=nullptr; // a reloaded document shows the kept range again
}

void Ui::sync_inventory_recent() {
    if(!document_ || !session_ || !inventory_model_)return;
    const auto agent=session_->hover_height().avatar;
    if(agent==session::Uuid{})return;
    const auto account=session::inventory_uuid(agent);
    if(account==recent_account_ && recent_model_==inventory_model_.get())return;
    recent_account_=account;recent_model_=inventory_model_.get();
    auto* range=static_cast<Rml::ElementFormControlSelect*>(kept_element("inventory-recent-range"));
    const auto kept=std::to_string(UserPrefs::GetForAccount<std::int64_t>(account,recent_key,0));
    int chosen=0;
    for(int n=0;n<range->GetNumOptions();++n)if(range->GetOption(n)->GetAttribute<Rml::String>("value","")==kept)chosen=n;
    inventory_filter_updating_=true;range->SetSelection(chosen);inventory_filter_updating_=false;
    inventory_model_->set_recent_range(std::atoll(range->GetValue().c_str()));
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
    if(id=="inventory-recent-range") {
        if(inventory_filter_updating_ || !inventory_model_)return true;
        const std::int64_t seconds=std::atoll(static_cast<Rml::ElementFormControlSelect*>(event.GetCurrentElement())->GetValue().c_str());
        inventory_model_->set_recent_range(seconds);
        if(!recent_account_.empty())UserPrefs::SaveForAccount(recent_account_,recent_key,seconds);
        kept_element("inventory-tree")->SetScrollTop(0);kept_element("inventory-list")->SetScrollTop(0);
        inventory_revision_=UINT64_MAX;inventory_refresh_={};
        return true;
    }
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
