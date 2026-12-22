#include "ui.h"
#include "rlv.h"
#include "ui_elements.h"
#include "layer_composites.h"
#include "compare_items.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
// Compare Items: the user selects 2 to 25 tattoos, universals, skins or eyes in the inventory and chooses Compare Items. Each is composited
// locally (layer_composites.h) and shown on the own avatar without being worn; Bake avatar (or Keep & Close) wears the one
// shown, which is what sends it to the baking service. The window shows the current skin or eyes first, as they can only be replaced.
namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr unsigned preview_size=512;
std::string encode(const std::string& text) {return Rml::StringUtilities::EncodeRml(text);}
}

void Ui::bind_compare_items(Rml::ElementDocument* document) {
    document->GetElementById("inventory-menu-compare")->AddEventListener("click",this);
    document->GetElementById("compare-items")->AddEventListener("windowclose",this);
    document->GetElementById("compare-list")->AddEventListener("click",this);
    for(const char* id:{"compare-prev","compare-next","compare-cancel","compare-bake","compare-keep"})document->GetElementById(id)->AddEventListener("click",this);
    if(compare_.open)render_compare_items();
}

// The items the inventory selection holds, when they can be compared: 2 to 25 different tattoos, or skins, or eyes.
// Empty with `why` saying so when they cannot.
std::vector<Ui::CompareEntry> Ui::compare_selection(compare::Kind& kind,std::string& why) const {
    std::vector<CompareEntry> entries;
    if(!inventory_model_){why="The inventory is not available.";return entries;}
    std::optional<compare::Kind> found;
    std::set<session::Uuid> assets;
    for(const auto& key:inventory_selection_) {
        if(!key.starts_with("i:"))continue;
        const auto item=inventory_model_->clothing(key.substr(2)); // a link is its item
        if(!item){why="Select tattoos, universals, skins or eyes from your inventory.";return {};}
        const bool body_part=item->type=="bodypart" || item->type=="13";
        const auto this_kind=compare::kind_of(body_part,item->flags&255);
        const auto asset=session::parse_uuid(item->asset);
        if(!this_kind || !asset || *asset==session::Uuid{}){why="Select tattoos, universals, skins or eyes from your inventory.";return {};}
        if(found && *found!=*this_kind){why="Compare one kind of item at a time: tattoos, universals, skins or eyes.";return {};}
        found=this_kind;
        if(!assets.insert(*asset).second)continue; // the same item twice (a link and its original)
        CompareEntry entry;entry.item=*item;entry.asset=*asset;
        if(std::none_of(entries.begin(),entries.end(),[&](const CompareEntry& e){return e.item.id==item->id;}))entries.push_back(std::move(entry));
    }
    if(!found || entries.size()<compare::min_items || entries.size()>compare::max_items){why="Select between 2 and 25 different items of the same kind, then choose Compare Items.";return {};}
    kind=*found;
    return entries;
}

void Ui::open_compare_items() {
    if(rlv_held(rlv::Behaviour::showinv)){refuse_rlv("Compare Items");return;}
    if(!composites_ || !session_ || !inventory_model_ || !shape_definition_ || !clothing_ready_)return;
    auto& state=compare_;
    if(state.open)close_compare_items(false);
    compare::Kind kind=compare::Kind::tattoo;std::string why;
    auto entries=compare_selection(kind,why);
    auto* window=static_cast<UiWindow*>(kept_element("compare-items"));
    const auto fail=[&](const std::string& message){
        text("compare-status",message);kept_element("compare-status")->SetClass("bad",true);
        kept_element("compare-list")->SetInnerRML("");text("compare-position","");
        if(!window->IsOpen())window->SetOpen(true);
    };
    if(entries.empty()){state=CompareState{};fail(why);return;}
    const unsigned type=compare::wearable_type(kind);
    const auto worn=composites_->worn();
    if(worn.empty()){state=CompareState{};fail("Wait for your outfit to finish loading, then try again.");return;}
    state=CompareState{};state.open=true;state.kind=kind;
    // Which bake slots this kind draws into.
    for(unsigned slot=0;slot<11;++slot)if(avatar::composite_wearables(*shape_definition_,avatar::BakeSlot(slot)) & (1u<<type))state.slots.push_back(slot);
    if(state.slots.empty()){state=CompareState{};fail("These items have no textures to compare.");return;}
    // What is worn now: each entry that is worn, and for skin and eyes the one worn whether it was selected or not.
    for(auto& entry:entries)entry.worn=clothing_worn(entry.item.id);
    if(compare::single(kind)) {
        const auto current=inventory_model_->worn_wearables(type);
        if(current && !current->empty()) {
            const auto& item=current->front();
            auto found=std::find_if(entries.begin(),entries.end(),[&](const CompareEntry& e){return e.item.id==item.id;});
            if(found==entries.end()) {
                CompareEntry entry;entry.item=item;
                if(const auto asset=session::parse_uuid(item.asset))entry.asset=*asset;
                entries.insert(entries.begin(),std::move(entry));found=entries.begin();
            } else std::rotate(entries.begin(),found,found+1);
            entries.front().current=true;entries.front().worn=true;
        }
    }
    state.base=worn;
    for(const auto& entry:entries)state.alternatives.push_back(entry.asset);
    // "None" heads the list: no compared tattoo, or the skin or eyes worn when comparing began.
    CompareEntry none;none.none=true;none.item.name="None";
    entries.insert(entries.begin(),std::move(none));
    for(std::size_t i=0;i<entries.size();++i)if(entries[i].worn)state.original.insert(i);
    state.entries=std::move(entries);
    // Nothing is chosen until the first item's preview is ready (update_compare_items then chooses it). What is worn now is
    // already chosen: the current skin or eyes, or for tattoos "None" when none of them is worn.
    state.selected=-1;state.committed=-1;
    for(std::size_t i=1;i<state.entries.size();++i)if(state.entries[i].current)state.committed=int(i);
    if(!compare::single(kind) && std::none_of(state.entries.begin()+1,state.entries.end(),[](const CompareEntry& e){return e.worn;}))state.committed=0;
    state.selected_at=Clock::now();
    kept_element("compare-status")->SetClass("bad",false);
    if(!window->IsOpen())window->SetOpen(true);
    window->Focus();
    render_compare_items();
}

// Shows what the user is looking at; the rows and the position, the status in words.
void Ui::render_compare_items() {
    auto* list=document_ ? document_->GetElementById("compare-list") : nullptr;
    if(!list || !compare_.open)return;
    const auto& state=compare_;
    std::string rml;
    for(std::size_t i=0;i<state.entries.size();++i) {
        const auto& entry=state.entries[i];
        const char* tag=entry.current ? "Current" : entry.worn ? "Worn" : "";
        rml+="<div class=\"compare-row"+std::string(int(i)==state.selected ? " selected" : "")+(entry.current ? " current" : "")+(entry.none ? " none" : "")+"\" data-index=\""+std::to_string(i)+"\"><span class=\"compare-name\">"+
             encode(entry.item.name)+"</span><span class=\"compare-tag\">"+tag+"</span></div>";
    }
    list->SetInnerRML(rml);
    const auto items=state.entries.size()-1; // "None" is not an item
    text("compare-position",state.selected>0 ? std::to_string(state.selected)+" of "+std::to_string(items) : state.selected==0 ? std::string("None") : std::to_string(items)+" items");
    update_compare_status();
}

void Ui::update_compare_status() {
    const auto& state=compare_;
    std::string message;bool bad=false;
    if(state.refused) {message=session::gate_refusal;bad=true;}
    else if(state.selected<0)message="Preparing the previews...";
    else if(state.selected==state.committed)message=state.wear_sent ? "Worn. Your outfit is updating and baking; you can keep comparing." : "On your avatar now.";
    else if(state.preview_failed)message="This one could not be previewed; Bake avatar still wears it.";
    else if(!state.preview_ready)message="Preparing the preview...";
    else message="Previewing. Bake avatar wears it for everyone.";
    kept_element("compare-status")->SetClass("bad",bad);
    text("compare-status",message);
}

void Ui::select_compare_item(int index) {
    auto& state=compare_;
    if(!state.open || index<0 || std::size_t(index)>=state.entries.size() || index==state.selected)return;
    state.selected=index;state.selected_at=Clock::now();state.preview_ready=state.preview_failed=state.refused=false;state.applied.clear();
    render_compare_items();
    if(auto* list=kept_element("compare-list"))if(auto* row=list->GetChild(index))row->ScrollIntoView(false);
}

// Wearing is what sends the choice to be baked: the chosen one on, and the compared tattoos that were worn and are not it, off.
void Ui::commit_compare_items(const std::set<std::size_t>& chosen) {
    auto& state=compare_;
    bool ok=true;
    std::set<std::size_t> wear;
    for(const auto index:chosen) {
        if(index>=state.entries.size())continue;
        if(!state.entries[index].none){wear.insert(index);continue;}
        if(compare::single(state.kind))for(const auto original:state.original)if(!state.entries[original].none)wear.insert(original);
    }
    if(compare::single(state.kind) && wear.empty())return; // a skin or eyes is only ever replaced
    // One change: the chosen one on, every other compared one that is worn off (tattoos; a skin or eyes is only replaced).
    InventoryManager::Change change;
    for(std::size_t i=0;i<state.entries.size();++i) {
        const auto& entry=state.entries[i];
        if(entry.none)continue;
        const bool now=clothing_worn(entry.item.id),want=wear.contains(i);
        if(want==now || (!want && compare::single(state.kind)))continue;
        if(want ? !may_wear(entry.item.id) : !may_take_off(entry.item.id)) {state.refused=true;continue;}
        (want ? change.wear : change.take_off).push_back(entry.item.id);
    }
    if(!change.wear.empty() || !change.take_off.empty())
        ok=session_ && session_state_==session::State::online && wearing_.apply(std::move(change));
    state.wear_sent=true;
    if(!ok)text("compare-status","Some changes could not be sent; check what you are wearing.");
}

// Stops comparing; `restore` puts the original items back first (Cancel).
void Ui::close_compare_items(bool restore) {
    auto& state=compare_;
    if(!state.open)return;
    if(restore && state.wear_sent)commit_compare_items(state.original);
    else if(!restore && state.selected>=0 && state.selected!=state.committed)commit_compare_items({std::size_t(state.selected)}); // closing keeps what is shown
    if(composites_)for(auto& [index,handles]:state.handles)for(auto& handle:handles)if(handle)composites_->release(handle);
    state=CompareState{};
    compare_previews_={};++compare_revision_;
    if(document_)if(auto* window=static_cast<UiWindow*>(kept_element("compare-items"));window && window->IsOpen())window->SetOpen(false,false);
}

// Per frame: keeps the previews of the rows around the one shown prepared, shows the selected one, and wears it once it has
// stayed on screen long enough.
void Ui::update_compare_items() {
    auto& state=compare_;
    if(!state.open)return;
    if(!composites_ || !session_ || session_state_!=session::State::online){close_compare_items(false);return;}
    const auto now=Clock::now();
    if(state.selected<0 && state.entries.size()>1) {
        auto& handles=state.handles[1];
        if(handles.empty()) {
            handles.assign(state.slots.size(),0);
            for(std::size_t s=0;s<state.slots.size();++s)
                handles[s]=composites_->request(compare::candidate_set(state.base,state.kind,state.entries[1].asset,state.alternatives),avatar::BakeSlot(state.slots[s]),preview_size);
        }
        bool ready=true;
        for(const auto handle:handles){const auto c=composites_->poll(handle);if(c.state!=avatar::LayerComposites::Candidate::State::failed && (!c.image || !c.final))ready=false;}
        if(ready || now-state.selected_at>=std::chrono::seconds(10))select_compare_item(1);
        return;
    }
    if(state.selected>=0) {
        // The rows within reach of Previous and Next are prepared, as many as the candidate limit allows.
        const int reach=std::max(1,int(avatar::LayerComposites::candidate_limit/state.slots.size())/2);
        for(int i=0;i<int(state.entries.size());++i) {
            auto& handles=state.handles[i];
            const bool wanted=std::abs(i-state.selected)<=reach;
            if(!wanted){for(auto& handle:handles)if(handle){composites_->release(handle);handle=0;}continue;}
            if(handles.empty())handles.assign(state.slots.size(),0);
            for(std::size_t s=0;s<state.slots.size();++s) {
                if(handles[s])continue;
                const auto& entry=state.entries[std::size_t(i)];
                std::vector<avatar::LayerComposites::WornItem> set;
                if(!entry.none)set=compare::candidate_set(state.base,state.kind,entry.asset,state.alternatives);
                else if(compare::single(state.kind))set=state.base;
                else {set=state.base;std::erase_if(set,[&](const auto& item){return item.type==compare::wearable_type(state.kind) &&
                    std::find(state.alternatives.begin(),state.alternatives.end(),item.asset)!=state.alternatives.end();});}
                handles[s]=composites_->request(std::move(set),avatar::BakeSlot(state.slots[s]),preview_size);
            }
        }
        // The selected row's composites go onto the avatar as they become ready (the previous picture stays until they do).
        auto& handles=state.handles[state.selected];
        bool all_ready=!handles.empty(),any_failed=false;
        for(std::size_t s=0;s<handles.size();++s) {
            const auto candidate=composites_->poll(handles[s]);
            if(candidate.state==avatar::LayerComposites::Candidate::State::failed){any_failed=true;continue;}
            if(!candidate.image){all_ready=false;continue;}
            if(!candidate.final)all_ready=false;
            auto& applied=state.applied[state.slots[s]];
            if(applied!=std::pair{state.selected,candidate.revision}) {
                applied={state.selected,candidate.revision};
                compare_previews_[state.slots[s]]={candidate.image,++compare_image_counter_};++compare_revision_;
            }
        }
        const bool was_ready=state.preview_ready,was_failed=state.preview_failed;
        state.preview_ready=all_ready;state.preview_failed=any_failed && !all_ready;
        if(was_ready!=state.preview_ready || was_failed!=state.preview_failed)update_compare_status();
    }
}

bool Ui::compare_items_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();
    if(id=="inventory-menu-compare") {
        kept_element("inventory-item-menu")->SetClass("gone",true);
        open_compare_items();return true;
    }
    if(id=="compare-items") {if(event.GetType()=="windowclose")close_compare_items(false);return true;}
    if(id=="compare-list") {
        for(auto* at=event.GetTargetElement();at && at!=element;at=at->GetParentNode())
            if(at->IsClassSet("compare-row")){select_compare_item(at->GetAttribute<int>("data-index",-1));break;}
        return true;
    }
    // Previous and Next go round the list.
    if(id=="compare-prev"){const int count=int(compare_.entries.size());if(count)select_compare_item(compare_.selected<=0 ? count-1 : compare_.selected-1);return true;}
    if(id=="compare-next"){const int count=int(compare_.entries.size());if(count)select_compare_item(compare_.selected<0 || compare_.selected+1>=count ? 0 : compare_.selected+1);return true;}
    if(id=="compare-cancel"){close_compare_items(true);return true;}
    // Wears what is shown, which sends it to be baked; comparing goes on.
    if(id=="compare-bake") {
        auto& state=compare_;
        if(state.open && state.selected>=0 && state.selected!=state.committed){state.committed=state.selected;commit_compare_items({std::size_t(state.selected)});update_compare_status();}
        return true;
    }
    if(id=="compare-keep"){close_compare_items(false);return true;}
    return false;
}

}
