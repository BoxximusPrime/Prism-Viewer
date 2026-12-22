// Poses window opened from the dock: stands the avatar in one of the standard pose-stand animations
// (T-pose and variants) while the window is open. The animation overrider is paused meanwhile.
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
namespace prism {
namespace {
Rml::ElementFormControlSelect* list(Rml::ElementDocument* d) {return dynamic_cast<Rml::ElementFormControlSelect*>(d->GetElementById("poses-list"));}
}
void Ui::bind_poses(Rml::ElementDocument* document) {
    for(const char* id:{"dock-poses","poses-previous","poses-next"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("poses-list")->AddEventListener("change",this);
    document->GetElementById("poses")->AddEventListener("windowclose",this);
}
void Ui::start_pose() {
    auto* select=list(document_);if(!select || !session_)return;
    const auto id=session::parse_uuid(select->GetValue());if(!id)return;
    if(poses_active_!=session::Uuid{})session_->finish_animation(poses_active_);
    if(ao_controller_.enabled()){ao_controller_.enable(false);poses_paused_ao_=true;}
    poses_active_=*id;session_->start_animation(poses_active_);
}
void Ui::stop_pose() {
    if(session_ && poses_active_!=session::Uuid{})session_->finish_animation(poses_active_);
    poses_active_={};
    if(poses_paused_ao_){ao_controller_.enable(true);poses_paused_ao_=false;}
}
bool Ui::poses_event(Rml::Event& event) {
    const auto id=event.GetCurrentElement()->GetId();
    if(id!="dock-poses" && id!="poses" && !id.starts_with("poses-"))return false;
    if(id=="dock-poses"){
        if(restore_window("poses"))return true;
        poses_visible_=!poses_visible_;
        if(poses_visible_)start_pose();else stop_pose();
        apply_settings();return true;
    }
    if(id=="poses" && event.GetType()=="windowclose"){poses_visible_=false;stop_pose();apply_settings();return true;}
    auto* select=list(document_);
    if(id=="poses-previous" || id=="poses-next") {
        const int count=select->GetNumOptions();
        if(count>0){select->SetSelection((select->GetSelection()+(id=="poses-next"?1:count-1))%count);if(poses_visible_)start_pose();}
        return true;
    }
    if(id=="poses-list"){if(poses_visible_)start_pose();return true;}
    return true;
}
}
