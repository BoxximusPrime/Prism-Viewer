// RLV and what the person sees (doc/rlv.md): the interface's side of rlv_view.h. While an object holds the environment,
// the camera or the picture, what would change it is closed and greyed, and what would open or apply it asks here.
#include "environment_control.h"
#include "rlv_parts.h"
#include "ui.h"
#include "ui_color_picker.h"
#include "ui_elements.h"
#include "ui_environment.h"
#include "ui_environment_editor.h"
#include <RmlUi/Core.h>

namespace prism {
bool Ui::camera_focus_allowed() const {return !rlv_parts_ || rlv_parts_->view.focus_allowed();}
bool Ui::pictures_allowed() const {return !rlv_parts_ || rlv_parts_->view.pictures_allowed();}

// The person is about to choose an environment. One a script set without holding it gives way to theirs.
bool Ui::choose_environment() {
    if(!environment_control_)return true;
    if(environment_control_->locked()) {refuse_rlv("Environment");return false;}
    environment_control_->clear_scripted();return true;
}
void Ui::choose_time_of_day(std::optional<lighting::Preset> preset) {if(choose_environment())set_time_of_day(preset,true);}

// Once a frame while RLV is on, after commands have run, and once when it is switched off.
void Ui::update_rlv_view() {
    if(!rlv_parts_ || !document_)return;
    const bool sky=rlv_parts_->view.sky_allowed(),focus=camera_focus_allowed(),pictures=pictures_allowed();
    const unsigned key=(sky ? 1u : 0u)|(focus ? 2u : 0u)|(pictures ? 4u : 0u);
    if(key==rlv_view_shown_ && document_==rlv_view_document_)return;
    const bool fresh=document_!=rlv_view_document_;
    rlv_view_shown_=key;rlv_view_document_=document_;
    const auto grey=[&](bool off,std::initializer_list<const char*> controls) {
        for(const char* id:controls)if(auto* control=kept_element(id);control && control->IsClassSet("rlv-off")!=off) {
            control->SetClass("rlv-off",off);
            if(off)control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");
        }
    };
    grey(!pictures,{"menu-photo-mode","dock-photo-mode"});
    if(!pictures)close_photo_mode();
    grey(!focus,{"camera-pivot","avatar-zoom","object-menu-zoom","notification-object-zoom"});
    if(auto* pan=kept_element("camera-pan")) {if(focus)pan->RemoveProperty("opacity");else pan->SetProperty("opacity","0.35");}
    if(!focus) {end_camera_pivot();if(camera_pad_ && camera_pad_->GetId()=="camera-pan")release_camera_pad();}
    grey(!sky,{"menu-region-environment","menu-sunrise","menu-midday","menu-midday-legacy","menu-sunset","menu-midnight","menu-time-of-day",
        "menu-my-environments","menu-personal-lighting"});
    // The editor only leaves the screen: what is being made in it is the person's work, and comes back with it.
    auto* editor=static_cast<UiWindow*>(kept_element("environment-editor"));
    if(!sky) {
        if(texture_picker_.open && texture_picker_.target==picker::Target::environment)close_texture_picker(true);
        color_picker_->cancel();
        if(time_visible_) {environment_window_->close();time_visible_=false;apply_settings();}
        if(editor && editor->IsOpen())editor->SetOpen(false,false);
    } else if(!fresh && editor && environment_editor_->is_open() && !editor->IsOpen())editor->SetOpen(true,false);
}
}
