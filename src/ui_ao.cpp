#include "ui.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <thread>

namespace prism {
namespace {
const session::AnimationOverrideView::Set* find_set(const session::AnimationOverrideView& view,const std::string& id) {
    for(const auto& set:view.sets)if(set.folder==id)return &set;
    return nullptr;
}
const session::AnimationOverrideView::State* find_state(const session::AnimationOverrideView::Set* set,unsigned index) {
    if(set)for(const auto& state:set->states)if(state.name==ao::notecard::STATE_NAMES[index])return &state;
    return nullptr;
}
std::string markup(std::string_view s) {
    std::string out;for(char c:s){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='\"')out+="&quot;";else out+=c;}return out;
}
}
void Ui::bind_ao(Rml::ElementDocument* document) {
    for(const char* id:{"dock-ao","dock-ao-enabled","ao-activate","ao-more","ao-new","ao-empty-new","ao-remove-set","ao-create","ao-create-cancel","ao-play","ao-up","ao-down","ao-group","ao-remove-animation","ao-previous","ao-next","ao-add","ao-empty-add","ao-import","ao-empty-import","ao-export-card","ao-sits"})
        document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("avatar-stop-animations")->AddEventListener("click",this);
    document->GetElementById("avatar-reset-skeleton")->AddEventListener("click",this);
    for(const char* id:{"dock-ao-enabled","ao-enabled","ao-sets","ao-new-name","ao-cycle","ao-seconds","ao-random","ao-entry"})document->GetElementById(id)->AddEventListener("change",this);
    document->GetElementById("ao-seconds")->AddEventListener("blur",this);
    document->GetElementById("ao")->AddEventListener("windowclose",this);
    document->GetElementById("ao-firestorm")->AddEventListener("windowclose",this);
    document->GetElementById("ao")->AddEventListener("dragdrop",this);
    ao_dirty_=true;ao_refresh_={};ao_firestorm_shown_.clear();
}
void Ui::refresh_ao() {
    if(!document_)return;
    const auto now=std::chrono::steady_clock::now();
    if(now<ao_refresh_){if(ao_dirty_ && ao_visible_)render_ao();return;}
    ao_refresh_=now+std::chrono::milliseconds(250);
    auto model=session_?session_->inventory():std::shared_ptr<session::Inventory>{};
    if(model!=ao_model_) {
        ao_model_=model;ao_view_={};ao_assets_.clear();ao_controller_=ao::Controller();ao_account_=model?model->account_id():"";
        ao_active_=UserPrefs::Get("ao-"+ao_account_+"-set",std::string{});ao_selected_=ao_active_;
        ao_controller_.enable(model && UserPrefs::Get("ao-"+ao_account_+"-enabled",false));ao_controller_.configure(nullptr);
        ao_initializing_=false;ao_dirty_=true;ao_message_.clear();
    }
    if(model) {
        if(auto result=model->poll_ao_result()) {
            ao_message_=result->message;
            if(result->success && !result->selected.empty()){ao_picked_.clear();ao_selected_=result->selected;ao_active_=result->selected;UserPrefs::Save("ao-"+ao_account_+"-set",ao_active_);}
            ao_view_.revision=UINT64_MAX;ao_dirty_=true;
        }
        if(model->revision()!=ao_view_.revision) {
            auto view=model->animation_overrides();
            if(view.ready) {
                // What an edit made is shown under an id made here until the server names it.
                std::set<std::string> picked;for(const auto& id:ao_picked_)picked.insert(model->resolve(id));ao_picked_=std::move(picked);
                ao_selected_=model->resolve(ao_selected_);
                if(auto active=model->resolve(ao_active_);active!=ao_active_){ao_active_=std::move(active);UserPrefs::Save("ao-"+ao_account_+"-set",ao_active_);}
                const bool changed=ao_view_.sets!=view.sets || ao_view_.ready!=view.ready || ao_view_.folder!=view.folder;
                ao_view_=std::move(view);
                if(!find_set(ao_view_,ao_selected_))ao_selected_=ao_view_.sets.empty()?"":ao_view_.sets[0].folder;
                if(!find_set(ao_view_,ao_active_))ao_active_=ao_view_.sets.empty()?"":ao_view_.sets[0].folder;
                if(changed){ao_controller_.configure(find_set(ao_view_,ao_active_));ao_dirty_=true;}
            }
        }
        if(ao_visible_ && ao_view_.ready && ao_view_.folder.empty() && !ao_initializing_ && !model->ao_busy()){ao_initializing_=true;submit_ao({});}
    }
    ao_rendering_=true;
    auto* toggle=kept_element("dock-ao-enabled");
    if(toggle->HasAttribute("checked")!=ao_controller_.enabled()) {
        if(ao_controller_.enabled())toggle->SetAttribute("checked","");else toggle->RemoveAttribute("checked");
    }
    ao_rendering_=false;
    if(ao_visible_ && ao_dirty_)render_ao();
    if(ao_firestorm_visible_)render_ao_firestorm();
}
void Ui::update_ao(ao::Controller::Context context) {
    refresh_ao();if(region_position_)context.below_water=(*region_position_)[2]<ao_water_;
    const auto old_state=ao_controller_.state();const auto old_asset=ao_controller_.playing();const bool old_suppressed=ao_controller_.suppressed();const auto old_changes=ao_controller_.changes();
    const auto ready=[&](const session::Uuid& id) {
        auto it=ao_assets_.find(id);
        if(it==ao_assets_.end()){if(ao_assets_.size()>64)ao_assets_.clear();it=ao_assets_.emplace(id,assets_.request_animation(id,100)).first;}
        auto asset=it->second.snapshot();
        if(asset.failure==streaming::Failure::context_reset) {
            it->second=assets_.request_animation(id,100);
            asset=it->second.snapshot();
        }
        return asset.state==animation::State::ready;
    };
    const auto request=[&](const session::Uuid& id,bool start){if(!session_)return false;return start ? session_->start_animation(id) : session_->finish_animation(id);};
    ao_controller_.update(context,std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),ready,request);
    if(old_state!=ao_controller_.state() || old_asset!=ao_controller_.playing() || old_suppressed!=ao_controller_.suppressed() || old_changes!=ao_controller_.changes()){ao_dirty_=true;if(ao_visible_)render_ao();}
}
void Ui::submit_ao(ao::Edit edit) {
    if(!ao_model_){ao_message_="Inventory is unavailable";ao_dirty_=true;return;}
    const auto kind=edit.kind;auto queued=ao_model_->edit_ao(std::move(edit));
    ao_message_=!queued.refusal.empty()?queued.refusal:kind==ao::Edit::import_folder || kind==ao::Edit::import_notecard?"Importing...":kind==ao::Edit::export_notecard?"Exporting...":"";
    if(kind==ao::Edit::create_set && !queued.created.empty()){ao_selected_=ao_active_=queued.created;ao_picked_.clear();}
    // An ordinary edit already shows in the inventory; the next refresh brings it here.
    ao_refresh_={};ao_dirty_=true;
}
std::vector<Ui::AoRow> Ui::ao_rows() const {
    std::vector<AoRow> rows;const auto* state=find_state(find_set(ao_view_,ao_selected_),ao_state_);if(!state)return rows;
    const auto add=[&](AoRow::Kind head,AoRow::Kind member,const std::string& folder,const std::string& name,const std::vector<session::AnimationOverrideView::Animation>& animations,unsigned step) {
        const auto top=rows.size();if(!folder.empty())rows.push_back({head,folder,{},name,step});
        for(const auto& animation:animations) {
            AoRow row{folder.empty()?AoRow::single:member,animation.link,folder,animation.name,step};
            if(const auto id=session::parse_uuid(animation.asset)){row.assets.push_back(*id);if(!folder.empty() && head==AoRow::group)rows[top].assets.push_back(*id);}
            rows.push_back(std::move(row));
        }
    };
    for(unsigned i=0;i<state->steps.size();++i)add(AoRow::group,AoRow::member,state->steps[i].folder,state->steps[i].name,state->steps[i].members,i);
    for(const auto& track:state->tracks)add(AoRow::track,AoRow::track_member,track.folder,track.name,track.animations,0);
    return rows;
}
void Ui::render_ao() {
    if(!document_ || ao_rendering_)return;ao_rendering_=true;
    const auto* set=find_set(ao_view_,ao_selected_);const auto* state=find_state(set,ao_state_);
    const bool busy=ao_model_ && ao_model_->ao_busy();
    const auto list=ao_rows();
    std::erase_if(ao_picked_,[&](const auto& id){return std::none_of(list.begin(),list.end(),[&](const auto& row){return row.id==id;});});
    const auto picked=std::find_if(list.begin(),list.end(),[&](const auto& row){return ao_picked_.contains(row.id);});
    const auto* one=ao_picked_.size()==1 && picked!=list.end()?&*picked:nullptr;
    // A selected track shows its own timing in place of the state's.
    const session::AnimationOverrideView::Track* track=nullptr;
    if(state && one && one->kind==AoRow::track)for(const auto& value:state->tracks)if(value.folder==one->id)track=&value;
    auto checked=[&](const char* id,bool value){auto* control=kept_element(id);if(value)control->SetAttribute("checked","");else control->RemoveAttribute("checked");};
    auto disabled=[&](const char* id,bool value){auto* control=kept_element(id);if(value)control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");};
    std::string options;
    for(const auto& value:ao_view_.sets)options+="<option value=\""+markup(value.folder)+"\">"+(value.folder==ao_active_?"<span class=\"ao-in-use\">"+markup(value.name)+"</span>":markup(value.name))+"</option>";
    if(options.empty())options="<option value=\"\"></option>"; // with none, the box would go on showing the last name
    auto* select=static_cast<Rml::ElementFormControlSelect*>(kept_element("ao-sets"));
    if(select->GetAttribute<Rml::String>("data-options","")!=options){select->SetInnerRML(options);select->SetAttribute("data-options",options);}
    select->SetValue(ao_selected_);
    const auto gone=[&](const char* id,bool value){kept_element(id)->SetClass("gone",value);};
    gone("ao-columns",!set);gone("ao-none",set);gone("ao-loading",ao_view_.ready);gone("ao-empty-new",!ao_view_.ready);gone("ao-empty-import",!ao_view_.ready);
    gone("ao-animations",list.empty());gone("ao-actions",list.empty());gone("ao-empty",!list.empty());
    gone("ao-activate",!set || ao_selected_==ao_active_);gone("ao-entry-option",track);
    text("ao-title",ao::notecard::STATE_NAMES[ao_state_]+(track?" \xE2\x80\xBA "+track->name:""));
    // Add opens the inventory when it is closed: what is selected there is out of sight.
    for(const auto* id:{"ao-add-label","ao-empty-add-label"})text(id,inventory_visible_?"Add selected":"Add from inventory");
    checked("ao-enabled",ao_controller_.enabled());kept_element("ao-sits")->SetClass("on",set && set->override_sits);checked("ao-cycle",track?track->cycle:state && state->cycle);checked("ao-random",track?track->randomize:state && state->randomize);checked("ao-entry",!state || state->randomize_on_start);
    if(context_->GetFocusElement()!=kept_element("ao-seconds")) {
        std::ostringstream value;value<<std::setprecision(6)<<(track?track->seconds:state?state->seconds:30);
        static_cast<Rml::ElementFormControlInput*>(kept_element("ao-seconds"))->SetValue(value.str());
    }
    // Preserve row elements across background refreshes so clicks and scrolling survive.
    const auto rows=[&](const char* id,std::size_t count,const char* prefix) {
        auto* parent=kept_element(id);
        while(std::size_t(parent->GetNumChildren())>count)parent->RemoveChild(parent->GetLastChild());
        while(std::size_t(parent->GetNumChildren())<count) {
            const int i=parent->GetNumChildren();auto row=document_->CreateElement("button");row->SetClassNames("flat ao-row");row->SetId(std::string(prefix)+std::to_string(i));row->SetAttribute("data-index",i);
            row->AddEventListener("click",this);row->AddEventListener("dblclick",this);parent->AppendChild(std::move(row));
        }
        return parent;
    };
    const auto label=[](Rml::Element* row,const std::string& value) {
        if(row->GetAttribute<Rml::String>("data-label","")!=value){row->SetInnerRML(value);row->SetAttribute("data-label",value);}
    };
    const bool active=ao_selected_==ao_active_;
    const auto plays=[&](const session::AnimationOverrideView::Animation& animation){const auto id=session::parse_uuid(animation.asset);return id && ao_controller_.plays(*id);};
    auto* states=rows("ao-states",ao::notecard::STATE_COUNT,"ao-state-");
    // Always leads the list: it plays beside every state below it.
    for(unsigned at=0;at<ao::notecard::STATE_COUNT;++at) {
        const unsigned i=at?at-1:unsigned(ao::notecard::ALWAYS);auto* entry=find_state(set,i);
        const bool always=i==ao::notecard::ALWAYS && entry && ao_controller_.enabled() && (std::any_of(entry->steps.begin(),entry->steps.end(),[&](const auto& step){return std::any_of(step.members.begin(),step.members.end(),plays);}) ||
            std::any_of(entry->tracks.begin(),entry->tracks.end(),[&](const auto& value){return std::any_of(value.animations.begin(),value.animations.end(),plays);}));
        auto* row=states->GetChild(int(at));if(row->GetAttribute<int>("data-state",-1)!=int(i)){row->SetId("ao-state-"+std::to_string(i));row->SetAttribute("data-state",int(i));row->SetClass("ao-always",at==0);}
        const auto count=entry?entry->steps.size()+entry->tracks.size():0;row->SetClass("ao-unset",count==0);row->SetClass("selected",i==ao_state_);row->SetClass("playing",active && (always || (int(i)==ao_controller_.state() && ao_controller_.playing()!=session::Uuid{})));
        label(row,"<span class=\"ao-row-name\">"+markup(ao::notecard::STATE_NAMES[i])+"</span>"+(count?"<span class=\"ao-count\">"+std::to_string(count)+"</span>":""));
    }
    const bool current=active && (int(ao_state_)==ao_controller_.state() || ao_state_==ao::notecard::ALWAYS) && ao_controller_.enabled() && (ao_state_==ao::notecard::ALWAYS || !ao_controller_.suppressed());
    auto* animations=rows("ao-animations",list.size(),"ao-animation-");
    for(std::size_t i=0;i<list.size();++i) {
        const auto& entry=list[i];auto* row=animations->GetChild(int(i));row->SetClass("selected",ao_picked_.contains(entry.id));
        row->SetClass("ao-head",entry.kind==AoRow::group || entry.kind==AoRow::track);row->SetClass("ao-track",entry.kind==AoRow::track);
        row->SetClass("playing",current && !entry.assets.empty() && std::all_of(entry.assets.begin(),entry.assets.end(),[&](const auto& id){return ao_controller_.plays(id);}));
        label(row,(!entry.parent.empty()?"<span class=\"ao-rail\"></span>":entry.kind==AoRow::track?"<span class=\"ao-turn\"></span>":"<span class=\"ao-turn\">"+std::to_string(entry.step+1)+"</span>")+"<span class=\"ao-row-name\">"+markup(entry.name)+"</span>");
    }
    const auto listed=std::size_t(std::count_if(list.begin(),list.end(),[&](const auto& row){return ao_picked_.contains(row.id) && row.listed();}));
    // What Up and Down move the row among: the state's list, or its track.
    const auto beside=[&](int direction) {
        if(!one || one->kind==AoRow::track || one->kind==AoRow::member)return false;
        const auto count=std::count_if(list.begin(),list.end(),[&](const auto& row){return one->listed()?row.listed():row.parent==one->parent && row.kind==one->kind;});
        const auto index=std::count_if(list.begin(),picked,[&](const auto& row){return one->listed()?row.listed():row.parent==one->parent && row.kind==one->kind;});
        return direction<0?index>0:index+1<count;
    };
    // Only what takes a while waits for the operation before it: a new set, a copy, an export.
    disabled("ao-sits",!set);disabled("ao-seconds",!(track?track->cycle:state && state->cycle));
    for(const auto* id:{"ao-remove-set","ao-export-card"})disabled(id,!set || busy);
    for(const auto* id:{"ao-new","ao-empty-new","ao-create"})disabled(id,!ao_view_.ready || busy);
    disabled("ao-import",!ao_view_.ready);
    disabled("ao-play",!current || !one || one->kind==AoRow::track || one->kind==AoRow::track_member);disabled("ao-up",!beside(-1));disabled("ao-down",!beside(1));
    const bool ungroup=one && one->kind==AoRow::group;text("ao-group",ungroup?"Ungroup":"Group");disabled("ao-group",!ungroup && (listed<2 || listed!=ao_picked_.size()));
    disabled("ao-remove-animation",!one);
    for(const auto* id:{"ao-previous","ao-next"})disabled(id,!current || !state || state->steps.size()<2);
    text("ao-status",ao_message_);gone("ao-status",ao_message_.empty());ao_rendering_=false;ao_dirty_=false;
}
// Firestorm keeps AO sets in #Firestorm/#AO, one folder per set named "name:SO:SM:**" (sit override, smart sit,
// default set). One click copies a set into #Prism/#AO as links to the same animations.
void Ui::render_ao_firestorm() {
    if(!document_)return;
    const auto sets=ao_model_?ao_model_->firestorm_ao_sets():ao_firestorm_sample_;
    const bool busy=ao_model_ && ao_model_->ao_busy(),ready=ao_view_.ready && !busy;
    const auto name=[](const std::string& folder){return folder.substr(0,folder.find(':'));};
    if(!busy)ao_importing_.clear();
    std::string signature=std::to_string(ready)+ao_importing_+'\n'+(sets?"":"loading\n");
    if(sets)for(const auto& set:*sets)signature+=set.id+'|'+set.name+'\n';
    for(const auto& set:ao_view_.sets)signature+=set.name+'/';
    if(signature!=ao_firestorm_shown_) {
        ao_firestorm_shown_=signature;
        auto* list=kept_element("ao-firestorm-list");list->SetInnerRML("");
        const auto note=[&](const char* message){auto empty=document_->CreateElement("div");empty->SetClass("ao-empty",true);empty->AppendChild(document_->CreateTextNode(message));list->AppendChild(std::move(empty));};
        if(!sets)note("Loading inventory...");
        else if(sets->empty())note("No sets in #Firestorm/#AO");
        else for(std::size_t i=0;i<sets->size();++i) {
            const auto& set=(*sets)[i];
            const auto label=name(set.name);
            const bool imported=std::any_of(ao_view_.sets.begin(),ao_view_.sets.end(),[&](const auto& own){return own.name==label;});
            auto row=document_->CreateElement("button");row->SetClassNames("flat ao-row");row->SetId("ao-fs-"+std::to_string(i));row->SetClass("imported",imported);
            row->SetAttribute("data-folder",set.id);if(!ready)row->SetAttribute("disabled","");
            row->SetInnerRML("<span class=\"ao-row-name\">"+markup(label.empty()?set.name:label)+"</span>"+(set.id==ao_importing_?"<span class=\"ao-tag\">Importing...</span>":imported?"<span class=\"ao-done\">Imported</span>":"<span class=\"ao-tag\">Import</span>"));
            row->AddEventListener("click",this);list->AppendChild(std::move(row));
        }
    }
    const auto message=busy?std::string{}:ao_message_;text("ao-firestorm-status",message);kept_element("ao-firestorm-status")->SetClass("gone",message.empty());
}
bool Ui::ao_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto id=current->GetId();
    if(id=="avatar-stop-animations") {
        // Own nameplate menu: the previous viewer's Stop Animations. The AO forgets its overrides and re-applies the current state.
        auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
        const auto self=session_ ? session_->hover_height().avatar : session::Uuid{};
        if(self!=session::Uuid{} && menu->GetAttribute<Rml::String>("data-avatar","")==session::inventory_uuid(self) && session_->stop_animations())ao_controller_.reset();
        return true;
    }
    if(id=="avatar-reset-skeleton") {
        auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
        if(const auto avatar=session::parse_uuid(menu->GetAttribute<Rml::String>("data-avatar",""));avatar && reset_skeleton_)reset_skeleton_(*avatar);
        return true;
    }
    if(id!="dock-ao-enabled" && id!="dock-ao" && id!="ao" && !id.starts_with("ao-"))return false;
    if(id=="dock-ao-enabled") {
        event.StopPropagation();
        if(ao_rendering_)return true;
        if(event.GetType()=="click") {
            // Stopping a RmlUi click also suppresses its default action, so toggle once here.
            if(!current->HasAttribute("disabled")) {
                if(current->HasAttribute("checked"))current->RemoveAttribute("checked");else current->SetAttribute("checked","");
            }
            return true;
        }
    }
    if(ao_rendering_)return true;
    if(id=="dock-ao"){if(restore_window("ao"))return true;ao_visible_=!ao_visible_;if(ao_visible_)ao_initializing_=false;ao_dirty_=true;ao_refresh_={};apply_settings();refresh_ao();return true;}
    if(id=="ao-more"){auto* menu=kept_element("ao-menu");menu->SetClass("gone",!menu->IsClassSet("gone"));return true;}
    if(current->GetParentNode()==kept_element("ao-menu"))kept_element("ao-menu")->SetClass("gone",true);
    if(id=="ao" && event.GetType()=="windowclose"){ao_visible_=false;kept_element("ao-menu")->SetClass("gone",true);apply_settings(false);return true;}
    if(id=="ao-firestorm" && event.GetType()=="windowclose"){ao_firestorm_visible_=false;apply_settings(false);return true;}
    if(id=="ao-import" || id=="ao-empty-import"){restore_window("ao-firestorm");ao_firestorm_visible_=true;ao_message_.clear();ao_firestorm_shown_.clear();apply_settings();render_ao_firestorm();return true;}
    if(current->IsClassSet("ao-row") && current->GetParentNode()==kept_element("ao-firestorm-list")) {
        if(current->HasAttribute("disabled"))return true;
        ao::Edit edit;edit.kind=ao::Edit::import_folder;edit.item=current->GetAttribute<Rml::String>("data-folder","");
        ao_importing_=edit.item;ao_firestorm_shown_.clear();submit_ao(std::move(edit));render_ao_firestorm();return true;
    }
    if(id.starts_with("ao-state-")){ao_state_=unsigned(current->GetAttribute<int>("data-state",0));ao_picked_.clear();ao_message_.clear();ao_dirty_=true;return true;}
    if(id.starts_with("ao-animation-")) {
        const auto list=ao_rows();const auto index=std::size_t(current->GetAttribute<int>("data-index",0));if(index>=list.size())return true;
        const auto& row=list[index];const bool add=event.GetParameter<int>("ctrl_key",0)!=0;
        if(!add || event.GetType()=="dblclick")ao_picked_={row.id};else if(!ao_picked_.erase(row.id))ao_picked_.insert(row.id);
        if(event.GetType()=="dblclick" && row.kind!=AoRow::track && row.kind!=AoRow::track_member && ao_selected_==ao_active_ && (int(ao_state_)==ao_controller_.state() || ao_state_==ao::notecard::ALWAYS))ao_controller_.play(int(ao_state_),row.step);
        ao_dirty_=true;return true;
    }
    if(id=="ao-enabled" || id=="dock-ao-enabled") {
        ao_controller_.enable(current->HasAttribute("checked"));UserPrefs::Save("ao-"+ao_account_+"-enabled",ao_controller_.enabled());
        ao_rendering_=true;
        auto* other=kept_element(id=="ao-enabled"?"dock-ao-enabled":"ao-enabled");
        if(ao_controller_.enabled())other->SetAttribute("checked","");else other->RemoveAttribute("checked");
        ao_rendering_=false;ao_dirty_=true;return true;
    }
    if(id=="ao-sets"){ao_selected_=static_cast<Rml::ElementFormControlSelect*>(current)->GetValue();ao_picked_.clear();ao_message_.clear();ao_dirty_=true;return true;}
    if(id=="ao-activate"){ao_active_=ao_selected_;UserPrefs::Save("ao-"+ao_account_+"-set",ao_active_);ao_controller_.configure(find_set(ao_view_,ao_active_));ao_dirty_=true;return true;}
    auto* new_name=static_cast<Rml::ElementFormControlInput*>(kept_element("ao-new-name"));
    if(id=="ao-new" || id=="ao-empty-new" || id=="ao-create-cancel"){kept_element("ao-create-row")->SetClass("gone",id=="ao-create-cancel");if(id!="ao-create-cancel"){new_name->SetValue("");new_name->Focus();}return true;}
    if((id=="ao-new-name" || id=="ao-seconds") && event.GetType()=="change" && !event.GetParameter("linebreak",false))return true;
    const bool add=id=="ao-add" || id=="ao-empty-add",create=id=="ao-create" || id=="ao-new-name";
    if(create && (new_name->GetValue().find_first_not_of(' ')==Rml::String::npos || kept_element("ao-create")->HasAttribute("disabled")))return true;
    if(add && !inventory_visible_){inventory_visible_=true;apply_settings();return true;}
    const auto list=ao_rows();const auto picked=std::find_if(list.begin(),list.end(),[&](const auto& row){return ao_picked_.contains(row.id);});
    if(id=="ao-play"){if(picked!=list.end())ao_controller_.play(int(ao_state_),picked->step);return true;}
    if(id=="ao-previous" || id=="ao-next"){ao_controller_.cycle(int(ao_state_),id=="ao-previous"?-1:1);return true;}
    ao::Edit edit;edit.set=ao_selected_;edit.state=ao::notecard::STATE_NAMES[ao_state_];
    if(picked!=list.end()){edit.item=picked->id;edit.group=picked->parent;}
    if(create){edit.kind=ao::Edit::create_set;edit.name=new_name->GetValue();kept_element("ao-create-row")->SetClass("gone",true);}
    else if(id=="ao-remove-set") {
        const auto* set=find_set(ao_view_,ao_selected_);if(!set)return true;edit.kind=ao::Edit::remove_set;
        confirm_action("Delete set","Move the set \""+set->name+"\" to Trash?","Delete",[this,edit]{submit_ao(edit);});return true;
    }
    else if(id=="ao-sits"){const auto* set=find_set(ao_view_,ao_selected_);if(!set)return true;edit.kind=ao::Edit::set_options;edit.sits=!set->override_sits;}
    else if(id=="ao-cycle" || id=="ao-seconds" || id=="ao-random" || id=="ao-entry") {
        edit.kind=ao::Edit::state_options;edit.group=ao_picked_.size()==1 && picked!=list.end() && picked->kind==AoRow::track?picked->id:std::string{};edit.cycle=kept_element("ao-cycle")->HasAttribute("checked");edit.random=kept_element("ao-random")->HasAttribute("checked");edit.random_on_start=kept_element("ao-entry")->HasAttribute("checked");
        try{const auto value=static_cast<Rml::ElementFormControlInput*>(kept_element("ao-seconds"))->GetValue();std::size_t used=0;edit.seconds=std::stof(value,&used);if(used!=value.size() || !(edit.seconds>=1 && edit.seconds<=3600))throw std::invalid_argument("seconds");}
        catch(...){ao_message_="Cycle time must be 1-3600 seconds";ao_dirty_=true;return true;}
        if(id=="ao-seconds") {
            // Committed with Enter or on leaving the field, and only if it changed.
            const auto* state=find_state(find_set(ao_view_,ao_selected_),ao_state_);float shown=state?state->seconds:30;
            if(state)for(const auto& track:state->tracks)if(track.folder==edit.group)shown=track.seconds;
            ao_dirty_=true;if(std::abs(shown-edit.seconds)<.001f)return true;
        }
    }
    else if(id=="ao-up" || id=="ao-down"){edit.kind=ao::Edit::move_animation;edit.direction=id=="ao-up"?-1:1;}
    else if(id=="ao-group"){edit.group.clear();if(ao_picked_.size()>1){edit.kind=ao::Edit::group_animations;edit.items.assign(ao_picked_.begin(),ao_picked_.end());}else edit.kind=ao::Edit::ungroup_animations;}
    else if(id=="ao-remove-animation")edit.kind=ao::Edit::remove_animation;
    else if(id=="ao-export-card")edit.kind=ao::Edit::export_notecard;
    else if(add || (id=="ao" && event.GetType()=="dragdrop")) {
        std::string kind,type;edit.item.clear();edit.group.clear();
        if(id=="ao") {
            // Dropped on a group or track, or on one of its animations, it joins that.
            for(auto* over=event.GetTargetElement();over && over!=current;over=over->GetParentNode())if(over->GetId().starts_with("ao-animation-"))
                if(const auto index=std::size_t(over->GetAttribute<int>("data-index",0));index<list.size()){const auto& row=list[index];edit.group=row.kind==AoRow::group || row.kind==AoRow::track?row.id:row.parent;}
            auto* drag=static_cast<Rml::Element*>(event.GetParameter<void*>("drag_element",nullptr));if(!drag)return true;
            edit.item=drag->GetAttribute<Rml::String>("data-id","");kind=drag->GetAttribute<Rml::String>("data-kind","");type=drag->GetAttribute<Rml::String>("data-type","");
        }
        else if(inventory_selection_.size()==1 && inventory_selection_.begin()->starts_with("f:")){kind="folder";edit.item=inventory_selection_.begin()->substr(2);}
        else for(const auto& key:inventory_selection_)if(key.starts_with("i:"))edit.items.push_back(key.substr(2));
        if(edit.item.empty() && edit.items.empty()){ao_message_="Select an animation in Inventory";restore_window("inventory");inventory_visible_=true;apply_settings();ao_dirty_=true;return true;}
        edit.kind=kind=="folder"?ao::Edit::import_folder:((type=="notecard" || type=="7")?ao::Edit::import_notecard:ao::Edit::add_animation);
    }
    else return true;
    submit_ao(std::move(edit));return true;
}
// The window filled without a login, to look at: a group, a track and the Always state. Each run shows something else:
// nothing selected, the group, two animations, the track, the Always state, a state with nothing in it, a set not in use
// with the menu open and a message, no sets at all, then the Firestorm import.
void Ui::ao_sample() {
    using View=session::AnimationOverrideView;unsigned next=1;
    const auto id=[&]{char text[40];std::snprintf(text,sizeof(text),"00000000-0000-4000-8000-%012x",next++);return std::string(text);};
    const auto animations=[&](std::initializer_list<const char*> names){std::vector<View::Animation> out;for(const char* name:names)out.push_back({name,id(),id(),id()});return out;};
    const auto one=[&](const char* name){View::Step step;step.name=name;step.members=animations({name});return step;};
    View::State stand;stand.name="Standing";stand.folder=id();stand.cycle=true;stand.steps={one("Stand A"),{"Group 1",id(),1,animations({"Stand B","Hand on hip","Smile"})},one("Stand C")};
    stand.tracks.push_back({"Expressions",id(),true,true,5,animations({"Blink","Look around"})});
    View::State walk;walk.name="Walking";walk.folder=id();walk.steps={one("Walk")};
    View::State always;always.name="Always";always.folder=id();always.steps={one("Relaxed hands")};
    View::Set set;set.name="Sample";set.folder=id();set.states={stand,walk,always};
    ao_view_={};ao_view_.ready=true;ao_view_.folder=id();ao_view_.sets={set};ao_message_.clear();ao_firestorm_visible_=false;kept_element("ao-menu")->SetClass("gone",true);ao_selected_=ao_active_=set.folder;ao_picked_.clear();ao_state_=0;
    static unsigned shown=0;const auto& steps=set.states[0].steps;
    switch(shown++%9){case 1:ao_picked_={steps[1].folder};break;case 2:ao_picked_={steps[0].members[0].link,steps[2].members[0].link};break;case 3:ao_picked_={set.states[0].tracks[0].folder};break;case 4:ao_state_=unsigned(ao::notecard::ALWAYS);break;
        case 5:ao_state_=2;break;
        case 6:{auto other=set;other.name="Another set";other.folder=id();other.override_sits=true;ao_view_.sets.push_back(other);ao_selected_=other.folder;ao_message_="Inventory request failed (400)";kept_element("ao-menu")->SetClass("gone",false);break;}
        case 7:ao_view_.sets.clear();ao_selected_=ao_active_="";break;
        case 8: {
            session::InventoryFolder folder;ao_firestorm_sample_.emplace();
            for(const char* name:{"Sample:SO","Dancer","Everyday stands:SM:**"}){folder.id=id();folder.name=name;ao_firestorm_sample_->push_back(folder);}
            ao_firestorm_visible_=true;break;
        }
        default:break;}
    ao_controller_.configure(find_set(ao_view_,ao_active_));ao_visible_=true;apply_settings();render_ao();render_ao_firestorm();
}
}
