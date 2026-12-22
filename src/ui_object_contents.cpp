// Open (the object menu): what an object holds, and copying it into the agent's inventory, as the reference viewer's
// LLFloaterOpenObject does. Copy To Inventory makes a folder named after the object at the top of the inventory and
// moves every item into it (MoveTaskInventory: copied when the agent may copy it); Copy And Add To Outfit puts that
// folder in Clothing instead and, once the items have arrived, adds them to what the agent wears.
#include "ui.h"
#include "rlv_parts.h"
#include "ui_elements.h"
#include "build_contents.h"
#include <RmlUi/Core.h>
#include <algorithm>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
}

void Ui::set_take_actions(std::function<void()> take,std::function<void()> take_copy) {
    take_action_=std::move(take);take_copy_action_=std::move(take_copy);
    kept_element("object-menu-take")->SetClass("gone",!take_action_);
    kept_element("object-menu-take-copy")->SetClass("gone",!take_copy_action_);
    place_object_menu();
}

void Ui::bind_object_contents(Rml::ElementDocument* document) {
    document->GetElementById("object-contents")->AddEventListener("windowclose",this);
    for(const char* id:{"object-menu-open","object-menu-take","object-menu-take-copy","object-contents-copy","object-contents-wear"})document->GetElementById(id)->AddEventListener("click",this);
}

void Ui::set_open_action(std::function<std::optional<OpenTarget>()> action) {
    open_action_=std::move(action);
    kept_element("object-menu-open")->SetClass("gone",!open_action_);
    place_object_menu();
}

void Ui::open_object_contents(const OpenTarget& target,std::string name) {
    if(!session_ || !document_)return;
    auto& c=object_contents_;
    c={};c.open=true;c.root=target.root;c.flags=target.flags;c.name=name.empty() ? "Object" : std::move(name);
    session::TaskRequest request;request.kind=session::TaskRequest::Kind::contents;request.object=c.root;
    if(!session_->task_request(request)){c.phase=ObjectContents::Phase::failed;c.status="Not connected.";c.error=true;}
    c.deadline=Clock::now()+std::chrono::seconds(30);
    auto* window=static_cast<UiWindow*>(kept_element("object-contents"));
    window->SetOpen(true);window->Activate();
    render_object_contents();
}

void Ui::close_object_contents() {
    object_contents_={};
    if(document_)if(auto* window=static_cast<UiWindow*>(kept_element("object-contents"));window->IsOpen())window->SetOpen(false);
}

session::Uuid Ui::object_contents_object() const {return object_contents_.open ? object_contents_.root.id : session::Uuid{};}

void Ui::render_object_contents() {
    if(!document_)return;
    auto& c=object_contents_;
    if(!c.open)return;
    text("object-contents-name",c.name);
    auto* list=kept_element("object-contents-list");
    std::string rml;
    if(c.inventory) {
        build::ContentsInput input;input.inventory=&*c.inventory;input.state=build::ContentsModel::State::ready;input.update_flags=c.flags;
        input.agent=session_ ? session_->hover_height().avatar : session::Uuid{};
        const auto model=build::describe_contents(input);
        for(const auto& row:model.rows)
            rml+="<div class=\"object-contents-row\"><img src=\""+encode(row.icon)+"\"/><span class=\"object-contents-item\">"+encode(row.name)+"</span>"+
                 (row.note.empty() ? std::string() : "<span class=\"object-contents-note\">"+encode(row.note)+"</span>")+"</div>";
        if(model.rows.empty())rml="<div class=\"object-contents-empty\">"+encode(model.message.empty() ? "This object holds nothing." : model.message)+"</div>";
    } else if(c.phase==ObjectContents::Phase::loading)rml="<div class=\"object-contents-empty\">Loading...</div>";
    list->SetInnerRML(rml);
    const bool can_copy=c.inventory && !c.inventory->items.empty() && c.phase==ObjectContents::Phase::ready;
    for(const char* id:{"object-contents-copy","object-contents-wear"}) {
        auto* button=kept_element(id);
        if(can_copy)button->RemoveAttribute("disabled");else button->SetAttribute("disabled","");
    }
    auto* status=kept_element("object-contents-status");status->SetClass("error",c.error);
    text("object-contents-status",c.status);
}

// After the folder is made: every item is asked for, into it.
void Ui::copy_object_contents(const std::string& folder) {
    auto& c=object_contents_;
    const auto folder_id=session::parse_uuid(folder);
    if(!folder_id || !c.inventory || !session_){c.phase=ObjectContents::Phase::ready;c.status="The folder could not be made.";c.error=true;render_object_contents();return;}
    c.folder=folder;std::size_t sent=0;
    for(const auto& item:c.inventory->items) {
        session::TaskRequest move;move.kind=session::TaskRequest::Kind::move;move.object=c.root;move.asset.item=item.id;move.folder=*folder_id;
        if(session_->task_request(move))++sent;
    }
    c.expected=sent;
    if(!sent){c.phase=ObjectContents::Phase::ready;c.status="Not connected; nothing was copied.";c.error=true;render_object_contents();return;}
    if(inventory_model_)inventory_model_->refresh(folder);
    if(c.wear) {
        // Wearing waits until the copies show in the folder (or long enough that they never will).
        c.phase=ObjectContents::Phase::waiting;c.deadline=Clock::now()+std::chrono::seconds(20);c.checked={};
        c.status="Copying "+std::to_string(sent)+(sent==1 ? " item" : " items")+"...";
    } else {
        c.phase=ObjectContents::Phase::ready;
        c.status="Copied "+std::to_string(sent)+(sent==1 ? " item" : " items")+" to the folder \""+c.name+"\" in your inventory.";
    }
    c.error=false;render_object_contents();
}

void Ui::update_object_contents() {
    auto& c=object_contents_;
    if(!c.open || !session_)return;
    if(rlv_world() && !rlv_world()->may_edit(c.root.id)) {close_object_contents();return;} // what is in it is part of editing it
    const auto now=Clock::now();
    for(auto& reply:session_->take_task_replies([&](const session::TaskReply& r){return r.kind==session::TaskReply::Kind::contents && r.object==c.root.id;})) {
        if(c.phase!=ObjectContents::Phase::loading && c.phase!=ObjectContents::Phase::ready)continue;
        if(reply.ok && reply.inventory) {
            c.inventory=std::move(reply.inventory);c.phase=ObjectContents::Phase::ready;
            if(c.status.empty() || c.error){c.status.clear();c.error=false;}
        } else if(c.phase==ObjectContents::Phase::loading) {c.phase=ObjectContents::Phase::failed;c.status="The object's contents could not be loaded.";c.error=true;}
        render_object_contents();
    }
    if(c.phase==ObjectContents::Phase::loading && now>=c.deadline){c.phase=ObjectContents::Phase::failed;c.status="The object's contents did not arrive.";c.error=true;render_object_contents();}
    if(c.phase==ObjectContents::Phase::making && inventory_model_) {
        if(const auto folder=inventory_model_->created_folder(c.ticket)) {
            c.ticket=0;
            if(folder->empty()){c.phase=ObjectContents::Phase::ready;c.status="The folder could not be made.";c.error=true;render_object_contents();}
            else copy_object_contents(*folder);
        }
    }
    if(c.phase==ObjectContents::Phase::waiting && inventory_model_ && now-c.checked>=std::chrono::milliseconds(500)) {
        c.checked=now;
        // Not every item is something to wear: wear once the wearable ones stop arriving (a second without a new one).
        std::size_t arrived=0;
        if(const auto snapshot=inventory_model_->outfit_wear_snapshot(c.folder,true))arrived=snapshot->desired.size();
        if(arrived!=c.arrived){c.arrived=arrived;c.settled=0;}else ++c.settled;
        if(now<c.deadline && (arrived==0 || c.settled<2)) {if(++c.polls%4==0)inventory_model_->refresh(c.folder);return;}
        // Into what is worn, as "Add to outfit" does.
        wear_folder_override_=c.folder;wear_outfit(false,false,true);wear_folder_override_.clear();
        c.phase=ObjectContents::Phase::ready;c.error=false;
        c.status=arrived ? "Copied to Clothing and added to your outfit." : "Copied to Clothing; the items had not arrived to be worn. Wear the folder from your inventory.";
        render_object_contents();
    }
}

// The teleport pill (hud.rml #teleport-status): shown while the session teleports, faded out after.
void Ui::update_teleport_status() {
    if(!document_)return;
    const auto status=session_ ? session_->teleport_status() : std::nullopt;
    if(status==teleport_status_shown_)return;
    teleport_status_shown_=status;
    kept_element("teleport-status")->SetClass("shown",status.has_value());
    if(status)text("teleport-status-text",status->empty() || (*status!="home" && place_hidden()) ? std::string("Teleporting...") : *status=="home" ? std::string("Teleporting home...") : "Teleporting to "+*status+"...");
}

bool Ui::object_contents_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    if(id=="object-menu-open") {
        if(type!="click")return true;
        const auto target=open_action_ ? open_action_() : std::nullopt;
        const auto name=commerce_properties_ ? commerce_properties_->name : std::string{};
        hide_object_menu();
        if(target)open_object_contents(*target,name);
        return true;
    }
    if((id=="object-menu-take" || id=="object-menu-take-copy") && type=="click") {
        auto action=std::move(id=="object-menu-take" ? take_action_ : take_copy_action_);hide_object_menu();
        if(action)action();
        return true;
    }
    if(id=="object-contents"){if(type=="windowclose")close_object_contents();return type=="windowclose";}
    auto& c=object_contents_;
    if((id=="object-contents-copy" || id=="object-contents-wear") && type=="click") {
        if(!c.open || c.phase!=ObjectContents::Phase::ready || !c.inventory || c.inventory->items.empty() || !inventory_model_ || current->HasAttribute("disabled"))return true;
        c.wear=id=="object-contents-wear";
        std::string parent=inventory_model_->root_id();
        if(c.wear)if(const auto clothing=inventory_model_->folder_for_asset(5))parent=session::inventory_uuid(*clothing);
        c.ticket=inventory_model_->create_named_folder(parent,c.name);
        if(!c.ticket){c.status="The folder could not be made.";c.error=true;}
        else {c.phase=ObjectContents::Phase::making;c.status="Making a folder for the copies...";c.error=false;}
        render_object_contents();return true;
    }
    return false;
}
}
