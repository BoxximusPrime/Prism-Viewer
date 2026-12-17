#include "ui.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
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
bool same_sets(const session::AnimationOverrideView& a,const session::AnimationOverrideView& b) {
    return std::equal(a.sets.begin(),a.sets.end(),b.sets.begin(),b.sets.end(),[](const auto& x,const auto& y) {
        return std::tie(x.name,x.folder,x.override_sits)==std::tie(y.name,y.folder,y.override_sits) &&
            std::equal(x.states.begin(),x.states.end(),y.states.begin(),y.states.end(),[](const auto& x,const auto& y) {
                return std::tie(x.name,x.folder,x.cycle,x.randomize,x.randomize_on_start,x.seconds)==std::tie(y.name,y.folder,y.cycle,y.randomize,y.randomize_on_start,y.seconds) &&
                    std::equal(x.animations.begin(),x.animations.end(),y.animations.begin(),y.animations.end(),[](const auto& x,const auto& y) {
                        return std::tie(x.name,x.link,x.item,x.asset,x.order)==std::tie(y.name,y.link,y.item,y.asset,y.order);
                    });
            });
    });
}
std::string markup(std::string_view s) {
    std::string out;for(char c:s){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='\"')out+="&quot;";else out+=c;}return out;
}
}
void Ui::bind_ao(Rml::ElementDocument* document) {
    for(const char* id:{"dock-ao","dock-ao-enabled","ao-activate","ao-new","ao-remove-set","ao-create","ao-create-cancel","ao-play","ao-up","ao-down","ao-remove-animation","ao-previous","ao-next","ao-add","ao-inventory","ao-import","ao-export-card"})
        document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("avatar-stop-animations")->AddEventListener("click",this);
    document->GetElementById("avatar-reset-skeleton")->AddEventListener("click",this);
    for(const char* id:{"dock-ao-enabled","ao-enabled","ao-sets","ao-sits","ao-cycle","ao-seconds","ao-random","ao-entry"})document->GetElementById(id)->AddEventListener("change",this);
    document->GetElementById("ao")->AddEventListener("windowclose",this);
    document->GetElementById("ao-firestorm")->AddEventListener("windowclose",this);
    document->GetElementById("ao")->AddEventListener("dragdrop",this);
    ao_dirty_=true;ao_refresh_={};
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
            if(result->success && !result->selected.empty()){ao_selected_=result->selected;ao_active_=result->selected;UserPrefs::Save("ao-"+ao_account_+"-set",ao_active_);}
            ao_view_.revision=UINT64_MAX;ao_dirty_=true;
        }
        if(model->revision()!=ao_view_.revision) {
            auto view=model->animation_overrides();
            if(view.ready) {
                const bool changed=!same_sets(ao_view_,view) || ao_view_.ready!=view.ready || ao_view_.folder!=view.folder;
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
    const auto old_state=ao_controller_.state();const auto old_asset=ao_controller_.playing();const bool old_suppressed=ao_controller_.suppressed();
    const auto ready=[&](const session::Uuid& id) {
        auto it=ao_assets_.find(id);
        if(it==ao_assets_.end()){if(ao_assets_.size()>16)ao_assets_.clear();it=ao_assets_.emplace(id,assets_.request_animation(id,100)).first;}
        auto asset=it->second.snapshot();
        if(asset.failure==streaming::Failure::context_reset) {
            it->second=assets_.request_animation(id,100);
            asset=it->second.snapshot();
        }
        return asset.state==animation::State::ready;
    };
    const auto request=[&](const session::Uuid& id,bool start){if(!session_)return false;return start ? session_->start_animation(id) : session_->finish_animation(id);};
    ao_controller_.update(context,std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),ready,request);
    if(old_state!=ao_controller_.state() || old_asset!=ao_controller_.playing() || old_suppressed!=ao_controller_.suppressed()){ao_dirty_=true;if(ao_visible_)render_ao();}
}
void Ui::submit_ao(ao::Edit edit) {
    if(!ao_model_ || !ao_model_->edit_ao(std::move(edit)))ao_message_="Inventory is unavailable or an AO operation is already running";
    else ao_message_="Updating inventory...";
    ao_dirty_=true;
}
void Ui::render_ao() {
    if(!document_ || ao_rendering_)return;ao_rendering_=true;
    const auto* set=find_set(ao_view_,ao_selected_);const auto* state=find_state(set,ao_state_);
    const bool busy=ao_model_ && ao_model_->ao_busy(),editable=set && !busy;
    auto checked=[&](const char* id,bool value){auto* control=kept_element(id);if(value)control->SetAttribute("checked","");else control->RemoveAttribute("checked");};
    auto disabled=[&](const char* id,bool value){auto* control=kept_element(id);if(value)control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");};
    std::string options;
    for(const auto& value:ao_view_.sets)options+="<option value=\""+markup(value.folder)+"\">"+markup(value.name)+(value.folder==ao_active_?" *":"")+"</option>";
    auto* select=static_cast<Rml::ElementFormControlSelect*>(kept_element("ao-sets"));
    if(select->GetAttribute<Rml::String>("data-options","")!=options){select->SetInnerRML(options);select->SetAttribute("data-options",options);}
    select->SetValue(ao_selected_);
    checked("ao-enabled",ao_controller_.enabled());checked("ao-sits",set && set->override_sits);checked("ao-cycle",state && state->cycle);checked("ao-random",state && state->randomize);checked("ao-entry",!state || state->randomize_on_start);
    if(context_->GetFocusElement()!=kept_element("ao-seconds")) {
        std::ostringstream value;value<<std::setprecision(6)<<(state?state->seconds:30);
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
    auto* states=rows("ao-states",25,"ao-state-");
    for(unsigned i=0;i<25;++i) {
        auto* row=states->GetChild(i);row->SetClass("selected",i==ao_state_);row->SetClass("playing",int(i)==ao_controller_.state() && ao_controller_.playing()!=session::Uuid{} && ao_selected_==ao_active_);
        auto* entry=find_state(set,i);
        label(row,"<span class=\"ao-row-name\">"+markup(ao::notecard::STATE_NAMES[i])+"</span><span class=\"ao-count\">"+std::to_string(entry?entry->animations.size():0)+"</span>");
    }
    auto* animations=rows("ao-animations",state?state->animations.size():0,"ao-animation-");
    if(state)for(std::size_t i=0;i<state->animations.size();++i) {
        auto* row=animations->GetChild(int(i));row->SetClass("selected",int(i)==ao_animation_);
        const auto id=session::parse_uuid(state->animations[i].asset);const bool playing=id && *id==ao_controller_.playing() && ao_selected_==ao_active_;
        row->SetClass("playing",playing);label(row,"<span class=\"ao-row-name\">"+markup(state->animations[i].name)+"</span>");
    }
    const bool selected=state && ao_animation_>=0 && std::size_t(ao_animation_)<state->animations.size();
    const bool current=ao_selected_==ao_active_ && int(ao_state_)==ao_controller_.state() && ao_controller_.enabled() && !ao_controller_.suppressed();
    for(const auto* id:{"ao-sits","ao-cycle","ao-random","ao-entry","ao-seconds","ao-add","ao-remove-set","ao-export-card"})disabled(id,!editable);
    disabled("ao-new",!ao_view_.ready || busy);disabled("ao-create",busy);disabled("ao-import",!ao_view_.ready || busy);disabled("ao-activate",!editable || ao_selected_==ao_active_);
    disabled("ao-play",!current || !selected);disabled("ao-up",!editable || !selected || ao_animation_==0);
    disabled("ao-down",!editable || !selected || std::size_t(ao_animation_+1)>=state->animations.size());disabled("ao-remove-animation",!editable || !selected);
    for(const auto* id:{"ao-previous","ao-next"})disabled(id,!current || !state || state->animations.size()<2);
    text("ao-status",busy?"Updating inventory...":ao_message_);ao_rendering_=false;ao_dirty_=false;
}
// Firestorm keeps AO sets in #Firestorm/#AO, one folder per set named "name:SO:SM:**" (sit override, smart sit,
// default set). One click copies a set into #Prism/#AO as links to the same animations.
void Ui::render_ao_firestorm() {
    if(!document_)return;
    const auto sets=ao_model_?ao_model_->firestorm_ao_sets():std::nullopt;
    const bool busy=ao_model_ && ao_model_->ao_busy(),ready=ao_view_.ready && !busy;
    const auto name=[](const std::string& folder){return folder.substr(0,folder.find(':'));};
    std::string signature=std::to_string(ready)+'\n'+(sets?"":"loading\n");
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
            row->SetInnerRML("<span class=\"ao-row-name\">"+markup(label.empty()?set.name:label)+"</span>"+(imported?"<span class=\"ao-done\">Imported</span>":""));
            row->AddEventListener("click",this);list->AppendChild(std::move(row));
        }
    }
    text("ao-firestorm-status",busy?"Importing...":ao_message_);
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
    if(id=="dock-ao"){ao_visible_=!ao_visible_;if(ao_visible_)ao_initializing_=false;ao_dirty_=true;ao_refresh_={};apply_settings();refresh_ao();return true;}
    if(id=="ao" && event.GetType()=="windowclose"){ao_visible_=false;apply_settings(false);return true;}
    if(id=="ao-firestorm" && event.GetType()=="windowclose"){ao_firestorm_visible_=false;apply_settings(false);return true;}
    if(id=="ao-import"){ao_firestorm_visible_=true;ao_firestorm_shown_.clear();apply_settings();render_ao_firestorm();return true;}
    if(current->IsClassSet("ao-row") && current->GetParentNode()==kept_element("ao-firestorm-list")) {
        if(current->HasAttribute("disabled"))return true;
        ao::Edit edit;edit.kind=ao::Edit::import_folder;edit.item=current->GetAttribute<Rml::String>("data-folder","");
        ao_firestorm_shown_.clear();submit_ao(std::move(edit));render_ao_firestorm();return true;
    }
    if(id.starts_with("ao-state-")){ao_state_=unsigned(current->GetAttribute<int>("data-index",0));ao_animation_=-1;ao_dirty_=true;return true;}
    if(id.starts_with("ao-animation-")) {
        ao_animation_=current->GetAttribute<int>("data-index",-1);
        if(event.GetType()=="dblclick" && ao_selected_==ao_active_ && int(ao_state_)==ao_controller_.state())ao_controller_.play(unsigned(ao_animation_));
        ao_dirty_=true;return true;
    }
    if(id=="ao-enabled" || id=="dock-ao-enabled") {
        ao_controller_.enable(current->HasAttribute("checked"));UserPrefs::Save("ao-"+ao_account_+"-enabled",ao_controller_.enabled());
        ao_rendering_=true;
        auto* other=kept_element(id=="ao-enabled"?"dock-ao-enabled":"ao-enabled");
        if(ao_controller_.enabled())other->SetAttribute("checked","");else other->RemoveAttribute("checked");
        ao_rendering_=false;ao_dirty_=true;return true;
    }
    if(id=="ao-sets"){ao_selected_=static_cast<Rml::ElementFormControlSelect*>(current)->GetValue();ao_animation_=-1;ao_dirty_=true;return true;}
    if(id=="ao-activate"){ao_active_=ao_selected_;UserPrefs::Save("ao-"+ao_account_+"-set",ao_active_);ao_controller_.configure(find_set(ao_view_,ao_active_));ao_dirty_=true;return true;}
    if(id=="ao-new" || id=="ao-create-cancel"){kept_element("ao-create-row")->SetClass("gone",id=="ao-create-cancel");if(id=="ao-new")kept_element("ao-new-name")->Focus();return true;}
    if(id=="ao-inventory"){inventory_visible_=true;apply_settings();return true;}
    if(id=="ao-play"){if(ao_animation_>=0)ao_controller_.play(unsigned(ao_animation_));return true;}
    if(id=="ao-previous" || id=="ao-next"){ao_controller_.cycle(id=="ao-previous"?-1:1);return true;}
    ao::Edit edit;edit.set=ao_selected_;edit.state=ao::notecard::STATE_NAMES[ao_state_];
    const auto* set=find_set(ao_view_,ao_selected_);const auto* state=find_state(set,ao_state_);
    if(state && ao_animation_>=0 && std::size_t(ao_animation_)<state->animations.size())edit.item=state->animations[ao_animation_].link;
    if(id=="ao-create"){edit.kind=ao::Edit::create_set;edit.name=static_cast<Rml::ElementFormControlInput*>(kept_element("ao-new-name"))->GetValue();kept_element("ao-create-row")->SetClass("gone",true);}
    else if(id=="ao-remove-set")edit.kind=ao::Edit::remove_set;
    else if(id=="ao-sits"){edit.kind=ao::Edit::set_options;edit.sits=current->HasAttribute("checked");}
    else if(id=="ao-cycle" || id=="ao-seconds" || id=="ao-random" || id=="ao-entry") {
        edit.kind=ao::Edit::state_options;edit.cycle=kept_element("ao-cycle")->HasAttribute("checked");edit.random=kept_element("ao-random")->HasAttribute("checked");edit.random_on_start=kept_element("ao-entry")->HasAttribute("checked");
        try{const auto value=static_cast<Rml::ElementFormControlInput*>(kept_element("ao-seconds"))->GetValue();std::size_t used=0;edit.seconds=std::stof(value,&used);if(used!=value.size())throw std::invalid_argument("seconds");}
        catch(...){ao_message_="Cycle time must be 1-3600 seconds";ao_dirty_=true;return true;}
    }
    else if(id=="ao-up" || id=="ao-down"){edit.kind=ao::Edit::move_animation;edit.direction=id=="ao-up"?-1:1;}
    else if(id=="ao-remove-animation")edit.kind=ao::Edit::remove_animation;
    else if(id=="ao-export-card")edit.kind=ao::Edit::export_notecard;
    else if(id=="ao-add" || (id=="ao" && event.GetType()=="dragdrop")) {
        std::string kind,type;
        if(id=="ao") {
            auto* drag=static_cast<Rml::Element*>(event.GetParameter<void*>("drag_element",nullptr));if(!drag)return true;
            edit.item=drag->GetAttribute<Rml::String>("data-id","");kind=drag->GetAttribute<Rml::String>("data-kind","");type=drag->GetAttribute<Rml::String>("data-type","");
        }
        else if(!inventory_selection_.empty()){auto key=*inventory_selection_.begin();kind=key.starts_with("f:")?"folder":"item";edit.item=key.substr(2);}
        if(edit.item.empty()){ao_message_="Select an inventory item first";inventory_visible_=true;apply_settings();ao_dirty_=true;return true;}
        edit.kind=kind=="folder"?ao::Edit::import_folder:((type=="notecard" || type=="7")?ao::Edit::import_notecard:ao::Edit::add_animation);
    }
    else return true;
    submit_ao(std::move(edit));return true;
}
}
