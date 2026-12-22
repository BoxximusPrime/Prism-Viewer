// The Build window's Contents tab (build_contents.h has the model and its controller) and the script editor accessor.
#include "ui.h"
#include "ui_script_editor.h"
#include "ui_notecard_editor.h"
#include "ui_code_editor.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <windows.h>

namespace prism {

ScriptEditor& Ui::script_editor() {return *script_editor_;}
NotecardEditor& Ui::notecard_editor() {return *notecard_editor_;}

void Ui::bind_build_contents(Rml::ElementDocument* document) {
    if(auto* list=document->GetElementById("build-content-list"))for(const char* type:{"click","dblclick","dragover","dragout","dragdrop"})list->AddEventListener(type,this);
    if(auto* create=document->GetElementById("build-content-script"))create->AddEventListener("click",this);
    if(auto* filter=document->GetElementById("build-content-filter"))filter->AddEventListener("change",this);
    // A reloaded document shows the last model again.
    render_build_contents(document);
}

void Ui::set_build_contents(const build::ContentsModel& model) {
    if(build_contents_applied_ && *build_contents_applied_==model)return;
    build_contents_applied_=model;
    render_build_contents();
}

void Ui::set_build_contents_handler(std::function<void(const build::ContentsAction&)> handler) {build_contents_=std::move(handler);}

void Ui::render_build_contents(Rml::ElementDocument* document) {
    if(!document)document=document_;
    auto* list=document ? document->GetElementById("build-content-list") : nullptr;
    if(!list)return;
    const build::ContentsModel empty;
    const auto& model=build_contents_applied_ ? *build_contents_applied_ : empty;
    std::string filter;
    if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("build-content-filter")))filter=field->GetValue();
    const auto lower=[](std::string text){for(auto& c:text)c=char(std::tolower(static_cast<unsigned char>(c)));return text;};
    filter=lower(filter);
    const auto encode=[](const std::string& text){return Rml::StringUtilities::EncodeRml(text);};
    if(auto* create=document->GetElementById("build-content-script")) {
        if(model.can_add)create->RemoveAttribute("disabled");else create->SetAttribute("disabled","");
        create->SetAttribute("title",model.can_add ? std::string("Add a new script to this object") : std::string("You can't modify this object"));
    }
    std::string rml;std::size_t shown=0;
    if(!model.notice.empty())rml+="<div class=\"build-content-notice\">"+encode(model.notice)+"</div>";
    for(std::size_t i=0;i<model.rows.size();++i) {
        const auto& row=model.rows[i];
        if(!filter.empty() && lower(row.name).find(filter)==std::string::npos)continue;
        ++shown;
        const auto index=std::to_string(i);
        rml+="<div class=\"build-content-row\" data-row=\""+index+"\" title=\""+encode(row.kind)+"\">";
        rml+="<img class=\"build-content-icon\" src=\""+encode(row.icon)+"\" />";
        rml+="<span class=\"build-content-name\">"+encode(row.name)+"</span>";
        if(!row.note.empty())rml+="<span class=\"build-content-note\">("+encode(row.note)+")</span>";
        rml+="<div class=\"build-spacer\"></div>";
        if(row.script || row.notecard) {
            rml+="<button class=\"build-content-open\" data-row=\""+index+"\"";
            rml+=row.can_open ? std::string(row.notecard ? " title=\"Open in the notecard window\"" : " title=\"Open in the script editor\"") : " disabled=\"disabled\" title=\""+encode(row.open_hint)+"\"";
            rml+=">Edit</button>";
        }
        rml+="<button class=\"build-content-delete\" data-row=\""+index+"\"";
        rml+=row.can_delete ? std::string(" title=\"Delete from this object\"") : std::string(" disabled=\"disabled\" title=\"You can't modify this object\"");
        rml+=">Delete</button></div>";
    }
    if(!shown) {
        const auto message=model.rows.empty() ? model.message : std::string("Nothing matches the filter");
        rml+="<div class=\"build-empty\">"+encode(message)+"</div>";
    }
    list->SetInnerRML(rml);
}

bool Ui::build_contents_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();const auto type=event.GetType();
    if(id=="build-content-filter" && type=="change"){render_build_contents();return true;}
    if(id=="build-content-script" && type=="click") {
        if(!element->HasAttribute("disabled") && build_contents_) {build::ContentsAction action;action.kind=build::ContentsAction::Kind::create_script;build_contents_(action);}
        return true;
    }
    if(id!="build-content-list")return false;
    // Items dragged from the inventory window: the list takes them when the prim accepts drops.
    if(type=="dragover" || type=="dragout" || type=="dragdrop") {
        if(inventory_drag_.empty())return true;
        auto* ghost=inventory_drag_ghost();
        const bool accepts=build_contents_applied_ && build_contents_applied_->accepts_drops && build_contents_;
        if(type=="dragover") {
            element->SetClass("build-drop-target",accepts);ghost->SetClass("can-drop",accepts);ghost->SetClass("no-drop",!accepts);
        } else if(type=="dragout") {
            // Leaving a row inside the list is not leaving the list.
            if(event.GetTargetElement()==element){element->SetClass("build-drop-target",false);ghost->SetClass("can-drop",false);ghost->SetClass("no-drop",false);}
        } else {
            element->SetClass("build-drop-target",false);
            if(accepts) {
                build::ContentsAction action;action.kind=build::ContentsAction::Kind::drop;
                // Worn attachments stay out, as in the reference viewer.
                for(const auto& entry:inventory_drag_)if(!attached_items_.contains(entry) && may_let_go(entry))action.inventory.push_back(entry);
                action.running=!(GetKeyState(VK_CONTROL)&0x8000);
                if(!action.inventory.empty())build_contents_(action);
            }
            clear_inventory_drag();
            event.StopPropagation();
        }
        return true;
    }
    if(type!="click" && type!="dblclick")return false;
    if(!build_contents_applied_ || !build_contents_)return true;
    const auto& rows=build_contents_applied_->rows;
    // The row (and button, if any) the click was on.
    Rml::Element* button=nullptr;int index=-1;
    for(auto* at=event.GetTargetElement();at && at!=element;at=at->GetParentNode()) {
        if(!button && (at->IsClassSet("build-content-open") || at->IsClassSet("build-content-delete")))button=at;
        if(at->IsClassSet("build-content-row")){index=at->GetAttribute<int>("data-row",-1);break;}
    }
    if(index<0 || std::size_t(index)>=rows.size())return true;
    const auto& row=rows[std::size_t(index)];
    build::ContentsAction action;action.item=row.item;
    if(button) {
        if(type!="click" || button->HasAttribute("disabled"))return true;
        action.kind=button->IsClassSet("build-content-delete") ? build::ContentsAction::Kind::remove : build::ContentsAction::Kind::open;
    } else {
        // A double click opens what can be opened.
        if(type!="dblclick" || !row.can_open)return true;
        action.kind=build::ContentsAction::Kind::open;
    }
    build_contents_(action);
    return true;
}


}
