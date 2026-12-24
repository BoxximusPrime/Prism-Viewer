// The Build window's Contents tab (build_contents.h has the model and its controller) and the script editor accessor.
#include "ui.h"
#include "ui_script_editor.h"
#include "ui_notecard_editor.h"
#include "ui_code_editor.h"
#include "ui_elements.h"
#include "inventory.h"
#include "rlv.h"
#include "session_gate.h"
#include "world_protocol.h"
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
    if(auto* list=document->GetElementById("build-content-list"))for(const char* type:{"click","dblclick","mousedown","dragstart","drag","dragend","dragover","dragout","dragdrop"})list->AddEventListener(type,this);
    for(const char* id:{"build-content-script","build-content-notecard","build-permissions-all","build-permissions-none","build-permissions-apply",
                        "build-contents-menu-open","build-contents-menu-rename","build-contents-menu-delete"})
        if(auto* button=document->GetElementById(id))button->AddEventListener("click",this);
    if(auto* copy=document->GetElementById("build-permissions-copy"))copy->AddEventListener("change",this);
    if(auto* filter=document->GetElementById("build-content-filter"))filter->AddEventListener("change",this);
    // A reloaded document shows the last model again.
    render_build_contents(document);
}

void Ui::set_build_contents(const build::ContentsModel& model) {
    if(build_contents_applied_ && *build_contents_applied_==model)return;
    build_contents_applied_=model;
    // What is no longer there is not selected, dragged or renamed.
    const auto gone=[&](const session::Uuid& id){return !build_contents_row(id);};
    std::erase_if(build_contents_selection_,gone);
    if(std::erase_if(build_contents_drag_,gone) && build_contents_drag_.empty())clear_inventory_drag();
    if(build_contents_rename_!=session::Uuid{} && gone(build_contents_rename_))end_contents_rename(false);
    else render_build_contents();
}

void Ui::set_build_contents_handler(std::function<void(const build::ContentsAction&)> handler) {build_contents_=std::move(handler);}

const build::ContentsRow* Ui::build_contents_row(const session::Uuid& id) const {
    if(build_contents_applied_)for(const auto& row:build_contents_applied_->rows)if(row.item==id)return &row;
    return nullptr;
}

std::vector<session::Uuid> Ui::build_contents_targets() const {
    std::vector<session::Uuid> out;
    if(build_contents_applied_)for(const auto& row:build_contents_applied_->rows)if(build_contents_selection_.contains(row.item))out.push_back(row.item);
    return out;
}

namespace {
// The row an event was on, below the list it is in.
Rml::Element* contents_row(Rml::Event& event,Rml::Element* list) {
    for(auto* at=event.GetTargetElement();at && at!=list;at=at->GetParentNode())if(at->IsClassSet("build-content-row"))return at;
    return nullptr;
}
session::Uuid row_item(Rml::Element* row) {
    return row ? session::parse_uuid(row->GetAttribute<Rml::String>("data-item","")).value_or(session::Uuid{}) : session::Uuid{};
}
void enable(Rml::Element* button,bool on) {
    if(button && on==button->HasAttribute("disabled")){if(on)button->RemoveAttribute("disabled");else button->SetAttribute("disabled","");}
}
// The Permissions panel's kinds of item.
constexpr std::pair<const char*,std::int8_t> permission_types[]{{"build-permissions-animation",session::asset_animation},{"build-permissions-bodypart",session::asset_bodypart},
    {"build-permissions-clothing",session::asset_clothing},{"build-permissions-gesture",session::asset_gesture},{"build-permissions-material",session::asset_material},
    {"build-permissions-notecard",session::asset_notecard},{"build-permissions-object",session::asset_object},{"build-permissions-script",session::asset_lsl_text},
    {"build-permissions-settings",session::asset_settings},{"build-permissions-sound",session::asset_sound},{"build-permissions-texture",session::asset_texture}};
}

void Ui::render_build_contents(Rml::ElementDocument* document) {
    if(!document)document=document_;
    auto* list=document ? document->GetElementById("build-content-list") : nullptr;
    if(!list)return;
    const build::ContentsModel empty;
    const auto& model=build_contents_applied_ ? *build_contents_applied_ : empty;
    enable(document->GetElementById("build-content-script"),model.can_add);
    enable(document->GetElementById("build-content-notecard"),model.can_add_notecard);
    enable(document->GetElementById("build-content-permissions"),model.can_add);
    enable(document->GetElementById("build-permissions-apply"),model.can_add);
    // A name being typed keeps its row; the list is drawn again when it is done.
    if(build_contents_rename_!=session::Uuid{} && document->GetElementById("build-content-rename"))return;
    std::string filter;
    if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById("build-content-filter")))filter=field->GetValue();
    const auto lower=[](std::string text){for(auto& c:text)c=char(std::tolower(static_cast<unsigned char>(c)));return text;};
    filter=lower(filter);
    const auto encode=[](const std::string& text){return Rml::StringUtilities::EncodeRml(text);};
    std::string rml;std::size_t shown=0;
    if(!model.notice.empty())rml+="<div class=\"build-content-notice\">"+encode(model.notice)+"</div>";
    for(const auto& row:model.rows) {
        if(!filter.empty() && lower(row.name).find(filter)==std::string::npos){build_contents_selection_.erase(row.item);continue;}
        ++shown;
        rml+=std::string("<div class=\"build-content-row")+(build_contents_selection_.contains(row.item) ? " selected" : "")+"\" data-item=\""+session::inventory_uuid(row.item)+"\">";
        rml+="<img class=\"build-content-icon\" src=\""+encode(row.icon)+"\" />";
        rml+="<span class=\"build-content-name\">"+encode(row.name)+"</span>";
        if(!row.note.empty())rml+="<span class=\"build-content-note\">("+encode(row.note)+")</span>";
        rml+="</div>";
    }
    if(!shown) {
        const auto message=model.rows.empty() ? model.message : std::string("Nothing matches the filter");
        rml+="<div class=\"build-empty\">"+encode(message)+"</div>";
    }
    list->SetInnerRML(rml);
}

void Ui::mark_build_contents() {
    auto* list=document_ ? kept_element("build-content-list") : nullptr;
    if(list)for(int i=0;i<list->GetNumChildren();++i)
        if(auto* row=list->GetChild(i);row->IsClassSet("build-content-row"))row->SetClass("selected",build_contents_selection_.contains(row_item(row)));
}

void Ui::show_build_contents() {
    auto* tab=document_ && build_visible_ ? kept_element("build-tab-content") : nullptr;
    if(tab && build_tool())tab->Click();
}

bool Ui::contents_keys() const {
    if(!build_visible_ || !context_ || !document_ || !hud_visible() || build_contents_selection_.empty() || teleport_error_document_ || friend_request_document_)return false;
    if(focus_keys()==FocusKeys::typing || !kept_element("build")->IsClassSet("window-focused"))return false;
    return kept_element("build-content-list")->IsVisible(true);
}

std::string Ui::kept_item(const session::InventoryItem& item) const {
    if(attached_items_.contains(item.id) || worn_clothing_.contains(item.id))return item.name+" is being worn.";
    return may_let_go(item.id) ? std::string() : std::string(session::gate_refusal);
}

bool Ui::may_drop_into(const std::vector<std::string>& entries,std::uint32_t flags,bool attachment) {
    if(!inventory_model_ || !session_ || entries.empty())return false;
    const auto now=std::chrono::steady_clock::now();
    auto& check=drop_check_;
    if(now-check.at>std::chrono::milliseconds(300) || check.entries!=entries || check.flags!=flags || check.attachment!=attachment)
        check={entries,flags,attachment,build::plan_drop(*inventory_model_,entries,flags,attachment,session_->hover_height().avatar,
                                                          [this](const session::InventoryItem& item){return kept_item(item);}).ok(),now};
    return check.ok;
}

void Ui::open_contents_item(const session::TaskItem& item) {
    if(item.asset==session::Uuid{})return;
    switch(item.type) {
    case session::asset_texture:
        if(rlv_held(rlv::Behaviour::viewtexture)){refuse_rlv("Texture");return;}
        open_texture_viewer(item.asset,item.name,item.created,true);break;
    case session::asset_sound: if(asset_sound_)asset_sound_(item.asset);break;
    case session::asset_animation: open_animation_viewer(item.asset,item.name);break;
    case session::asset_landmark: open_landmark_info(item.asset,item.name);break;
    default: break;
    }
}

bool Ui::contents_drag_accepts(const std::string& folder) const {
    if(!inventory_model_ || build_contents_drag_.empty() || session_state_!=session::State::online)return false;
    return std::all_of(build_contents_drag_.begin(),build_contents_drag_.end(),[&](const session::Uuid& id) {
        const auto* row=build_contents_row(id);return row && row->can_take && inventory_model_->can_receive(folder,row->type);
    });
}

void Ui::drop_contents_in(const std::string& folder) {
    if(!build_contents_)return;
    build::ContentsAction action;action.kind=build::ContentsAction::Kind::take;action.items=build_contents_drag_;action.text=folder;
    build_contents_(action);
}

void Ui::build_contents_menu(Rml::Event& event) {
    auto* menu=kept_element("build-contents-menu");
    const auto targets=build_contents_targets();
    const auto* one=targets.size()==1 ? build_contents_row(targets.front()) : nullptr;
    const auto show=[&](const char* id,bool on){kept_element(id)->SetClass("gone",!on);};
    show("build-contents-menu-open",one && one->can_open);
    if(one)text("build-contents-menu-open",one->type==session::asset_sound ? "Play" : "Open");
    show("build-contents-menu-rename",one && one->can_rename);
    const bool remove=!targets.empty() && std::all_of(targets.begin(),targets.end(),[&](const session::Uuid& id){const auto* row=build_contents_row(id);return row && row->can_delete;});
    show("build-contents-menu-delete",remove);
    const bool any=remove || (one && (one->can_open || one->can_rename));
    menu->SetClass("gone",!any);
    if(!any)return;
    context_->Update();
    auto* content=menu->GetOffsetParent();
    if(!content)return;
    const auto origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content->GetBox().GetSize(Rml::BoxArea::Padding),menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    const auto x=std::clamp(float(event.GetParameter<int>("mouse_x",0))-origin.x+2.f,0.f,std::max(0.f,size.x-menu_size.x));
    const auto y=std::clamp(float(event.GetParameter<int>("mouse_y",0))-origin.y+2.f,0.f,std::max(0.f,size.y-menu_size.y));
    menu->SetProperty("left",std::to_string(x)+"px");menu->SetProperty("top",std::to_string(y)+"px");
    hold_menu("build-contents-menu",event);
}

void Ui::build_contents_menu_action(const std::string& id) {
    kept_element("build-contents-menu")->SetClass("gone",true);
    const auto targets=build_contents_targets();
    if(targets.empty() || !build_contents_)return;
    if(id=="build-contents-menu-rename") {
        if(const auto* row=targets.size()==1 ? build_contents_row(targets.front()) : nullptr;row && row->can_rename)start_contents_rename(row->item);
        return;
    }
    build::ContentsAction action;action.items=targets;
    action.kind=id=="build-contents-menu-delete" ? build::ContentsAction::Kind::remove : build::ContentsAction::Kind::open;
    build_contents_(action);
}

void Ui::start_contents_rename(const session::Uuid& item) {
    end_contents_rename(false);
    const auto* model=build_contents_row(item);
    auto* list=kept_element("build-content-list");
    Rml::Element* row=nullptr;
    for(int i=0;list && i<list->GetNumChildren() && !row;++i)if(row_item(list->GetChild(i))==item)row=list->GetChild(i);
    if(!model || !row)return;
    Rml::ElementList names;row->GetElementsByClassName(names,"build-content-name");
    if(names.empty())return;
    auto field=document_->CreateElement("input");
    field->SetId("build-content-rename");field->SetAttribute("type","text");field->SetAttribute("maxlength","63");field->SetAttribute("aria-label","Name");
    auto* input=static_cast<Rml::ElementFormControlInput*>(row->InsertBefore(std::move(field),names.front()));
    row->SetClass("renaming",true);
    input->AddEventListener("blur",this);
    const auto name=model->name;
    build_contents_rename_=item;
    input->SetValue(name);
    context_->Update(); // focus needs the field laid out first
    input->Focus();input->SetSelectionRange(0,int(name.size()));
    build_contents_blurred_=false;
}

void Ui::end_contents_rename(bool save) {
    const auto item=std::exchange(build_contents_rename_,session::Uuid{});
    if(item==session::Uuid{})return;
    std::string name;
    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(document_ ? kept_element("build-content-rename") : nullptr)) {
        name=input->GetValue();
        auto* row=input->GetParentNode();row->SetClass("renaming",false);row->RemoveChild(input);
        // The keyboard goes back to the window, so its keys still act on the selection.
        if(save)document_->Focus();
    }
    build_contents_blurred_=false;
    if(save && build_contents_) {
        build::ContentsAction action;action.kind=build::ContentsAction::Kind::rename;action.items={item};action.text=name;
        build_contents_(action);
    }
    render_build_contents();
}

bool Ui::show_contents_sample() {
    using namespace session;
    set_build_mode(true);
    if(!document_ || !build_visible_)return false;
    TaskInventory inventory;Uuid agent{};agent[0]=1;
    const auto add=[&](const char* name,std::int8_t type,std::uint32_t rights) {
        TaskItem item;item.id[0]=std::uint8_t(inventory.items.size()+1);item.asset[0]=9;item.owner=agent;item.name=name;item.type=type;
        item.base_mask=item.owner_mask=permission_move|rights;inventory.items.push_back(item);
    };
    constexpr auto all=permission_copy|permission_modify|permission_transfer;
    add("Door script",asset_lsl_text,all);add("Read me",asset_notecard,permission_copy|permission_transfer);add("Oak planks",asset_texture,all);
    add("Creak",asset_sound,permission_copy);add("Sit 1",asset_animation,permission_transfer);add("Spare key",asset_object,all);
    add("A long name for a seat controller script, version 2.14",asset_lsl_text,permission_copy);
    build::ContentsInput input;input.inventory=&inventory;input.state=build::ContentsModel::State::ready;input.agent=agent;input.can_make_notecards=true;
    input.update_flags=world::object_modify_flag|world::object_you_owner_flag;
    set_build_contents(build::describe_contents(input));
    show_build_contents();
    // Run again: the Permissions panel, then a name being edited.
    static unsigned runs=0;const auto step=runs++%3;
    kept_element("build-permissions")->SetClass("gone",step!=1);kept_element("build-content-permissions")->SetClass("selected",step==1);
    if(step==2){build_contents_selection_={inventory.items.front().id};mark_build_contents();start_contents_rename(inventory.items.front().id);}
    else end_contents_rename(false);
    return true;
}

void Ui::apply_contents_permissions() {
    const auto checked=[&](const char* id){auto* box=kept_element(id);return box && box->HasAttribute("checked");};
    build::ContentsAction action;action.kind=build::ContentsAction::Kind::permissions;
    auto& set=action.permissions;
    for(const auto& [id,type]:permission_types)if(kept_element(id)->HasAttribute("checked"))set.types|=std::uint64_t(1)<<type;
    set.group=checked("build-permissions-group");set.everyone_copy=checked("build-permissions-everyone");
    set.next_modify=checked("build-permissions-modify");set.next_copy=checked("build-permissions-copy");set.next_transfer=checked("build-permissions-transfer");
    if(set.types && build_contents_)build_contents_(action);
}

bool Ui::build_contents_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();const auto type=event.GetType();
    if(id=="build-content-filter" && type=="change"){end_contents_rename(false);render_build_contents();return true;}
    if(id=="build-content-rename"){if(type=="blur")build_contents_blurred_=true;return true;}
    if((id=="build-content-script" || id=="build-content-notecard") && type=="click") {
        if(!element->HasAttribute("disabled") && build_contents_) {
            build::ContentsAction action;action.kind=id=="build-content-script" ? build::ContentsAction::Kind::create_script : build::ContentsAction::Kind::create_notecard;
            build_contents_(action);
        }
        return true;
    }
    if((id=="build-permissions-all" || id=="build-permissions-none") && type=="click") {
        for(const auto& [box,kind]:permission_types)if(id=="build-permissions-all")kept_element(box)->SetAttribute("checked","");else kept_element(box)->RemoveAttribute("checked");
        return true;
    }
    if(id=="build-permissions-copy" && type=="change") {
        // What the next owner can't copy they can always give away.
        auto* transfer=kept_element("build-permissions-transfer");const bool copy=element->HasAttribute("checked");
        if(!copy)transfer->SetAttribute("checked","");
        enable(transfer,copy);return true;
    }
    if(id=="build-permissions-apply" && type=="click"){if(!element->HasAttribute("disabled"))apply_contents_permissions();return true;}
    if(id.compare(0,20,"build-contents-menu-")==0 && type=="click"){build_contents_menu_action(id);return true;}
    if(id!="build-content-list")return false;
    if(const auto* target=event.GetTargetElement();target && target->Closest("#build-content-rename"))return true; // clicks and drags in the field are its own
    if(type=="dragstart") {
        clear_inventory_drag();
        const auto item=row_item(contents_row(event,element));
        const auto* row=build_contents_row(item);
        if(!row || session_state_!=session::State::online)return true;
        if(build_contents_selection_.contains(item))build_contents_drag_=build_contents_targets();
        else build_contents_drag_={item};
        // The card: the dragged row, and how many.
        auto* ghost=inventory_drag_ghost();
        const auto count=build_contents_drag_.size();
        ghost->SetInnerRML("<div class=\"drag-card depth-0\"><img src=\""+Rml::StringUtilities::EncodeRml(row->icon)+"\"/><span>"+Rml::StringUtilities::EncodeRml(row->name)+"</span></div>"+
                           (count>1 ? "<div class=\"drag-count\">"+std::to_string(count)+"</div>" : std::string()));
        for(const char* state:{"can-drop","no-drop","gone","visible"})ghost->SetClass(state,false);
        move_inventory_drag_ghost(event);
        return true;
    }
    if(type=="drag"){if(!build_contents_drag_.empty())move_inventory_drag_ghost(event);return true;}
    if(type=="dragend") {
        const int x=int(event.GetParameter<float>("mouse_x",-1.f)),y=int(event.GetParameter<float>("mouse_y",-1.f));
        const auto drag=world_drag();
        const auto items=build_contents_drag_;
        clear_inventory_drag();
        if(drag && drag->rez && !items.empty())contents_rez_(items,x,y);
        return true;
    }
    // Items dragged from the inventory window: the list takes them when all of them may go into the prim.
    if(type=="dragover" || type=="dragout" || type=="dragdrop") {
        if(inventory_drag_.empty())return true;
        auto* ghost=inventory_drag_ghost();
        const std::vector<std::string> entries(inventory_drag_.begin(),inventory_drag_.end());
        const auto* model=build_contents_applied_ && build_contents_ ? &*build_contents_applied_ : nullptr;
        if(type=="dragover") {
            const bool accepts=model && model->accepts_drops && may_drop_into(entries,model->update_flags,model->attachment);
            element->SetClass("build-drop-target",accepts);ghost->SetClass("can-drop",accepts);ghost->SetClass("no-drop",!accepts);
        } else if(type=="dragout") {
            // Leaving a row inside the list is not leaving the list.
            if(event.GetTargetElement()==element){element->SetClass("build-drop-target",false);ghost->SetClass("can-drop",false);ghost->SetClass("no-drop",false);}
        } else {
            element->SetClass("build-drop-target",false);
            // Refused ones too: the tab says why.
            if(model && model->state!=build::ContentsModel::State::none) {
                build::ContentsAction action;action.kind=build::ContentsAction::Kind::drop;action.inventory=entries;
                action.running=!(GetKeyState(VK_CONTROL)&0x8000);
                build_contents_(action);
            }
            clear_inventory_drag();
            event.StopPropagation();
        }
        return true;
    }
    if(type!="click" && type!="dblclick" && type!="mousedown")return false;
    const auto button=event.GetParameter<int>("button",0);
    const auto item=row_item(contents_row(event,element));
    const auto* row=build_contents_row(item);
    if(type=="mousedown") {
        if(button!=1)return true;
        // A right press outside the selection selects that row alone; inside it, the menu acts on all of it.
        if(row && !build_contents_selection_.contains(item)){build_contents_selection_={item};build_contents_anchor_=item;}
        else if(!row)build_contents_selection_.clear();
        mark_build_contents();
        build_contents_menu(event);
        return true;
    }
    if(button!=0)return true;
    if(type=="dblclick") {
        if(row && row->can_open && build_contents_) {
            build::ContentsAction action;action.items={item};build_contents_(action);
        }
        return true;
    }
    // Ctrl adds or removes one row; Shift selects every shown row from the last clicked one (Ctrl+Shift adds them).
    const bool control=event.GetParameter<int>("ctrl_key",0)!=0,shift=event.GetParameter<int>("shift_key",0)!=0;
    if(!row){if(!control && !shift)build_contents_selection_.clear();mark_build_contents();return true;}
    int from=-1,to=-1;
    if(shift)for(int i=0;i<element->GetNumChildren();++i) {
        const auto at=row_item(element->GetChild(i));
        if(at==session::Uuid{})continue;
        if(at==build_contents_anchor_)from=i;
        if(at==item)to=i;
    }
    if(from>=0 && to>=0) {
        if(!control)build_contents_selection_.clear();
        for(int i=std::min(from,to);i<=std::max(from,to);++i)if(const auto at=row_item(element->GetChild(i));at!=session::Uuid{})build_contents_selection_.insert(at);
    } else {
        if(control){if(!build_contents_selection_.erase(item))build_contents_selection_.insert(item);}
        else build_contents_selection_={item};
        build_contents_anchor_=item;
    }
    mark_build_contents();
    return true;
}

}
