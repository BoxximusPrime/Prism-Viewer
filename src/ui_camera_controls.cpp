// The Camera Controls window: the reference viewer's orbit and pan pads (LLJoystickCameraRotate, LLJoystickCameraTrack) with
// a zoom bar between them. Held, a pad pushes the camera at a speed that grows with how far from its middle it is held;
// main.cpp reads camera_pads() each frame. A click in a pad's middle resets as the reference viewer's does.
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <cmath>
#include <format>
namespace prism {
namespace {
constexpr float pad_dead_zone=.18f;
float response(float amount) {
    if(amount<=pad_dead_zone)return 0;
    const float s=std::min(1.f,(amount-pad_dead_zone)/(1.f-pad_dead_zone));
    return s*s; // fine control near the middle, the full rate at the edge
}
}
void Ui::bind_camera_controls(Rml::ElementDocument* document) {
    camera_pad_=nullptr;camera_pad_value_={};
    document->GetElementById("menu-camera-controls")->AddEventListener("click",this);
    document->GetElementById("camera-controls")->AddEventListener("windowclose",this);
    document->GetElementById("camera-pivot")->AddEventListener("click",this);camera_pivot_picking_=false;
    for(const char* id:{"camera-orbit","camera-zoom","camera-pan"})
        for(const char* type:{"mousedown","drag","dragend","mouseup"})document->GetElementById(id)->AddEventListener(type,this);
}
void Ui::end_camera_pivot() {
    camera_pivot_picking_=false;
    if(auto* button=kept_element("camera-pivot"))button->SetClass("selected",false);
}
void Ui::toggle_camera_controls() {
    if(restore_window("camera-controls"))return;
    camera_controls_visible_=!camera_controls_visible_;
    if(!camera_controls_visible_) {release_camera_pad();end_camera_pivot();}
    apply_settings();
}
void Ui::release_camera_pad() {
    if(camera_pad_) {
        camera_pad_->SetClass("held",false);
        if(auto* knob=camera_pad_->GetLastChild())knob->RemoveProperty("transform");
    }
    camera_pad_=nullptr;camera_pad_value_={};
}
void Ui::hold_camera_pad(Rml::Element* pad,float x,float y,bool press) {
    const auto offset=pad->GetAbsoluteOffset(Rml::BoxArea::Border);const auto size=pad->GetBox().GetSize(Rml::BoxArea::Border);
    const float rx=size.x*.5f,ry=size.y*.5f;
    if(rx<=0 || ry<=0)return;
    const bool zoom=pad->GetId()=="camera-zoom";
    float vx=zoom ? 0.f : (x-offset.x-rx)/rx,vy=(offset.y+ry-y)/ry;
    const float length=std::hypot(vx,vy);
    if(length>1) {vx/=length;vy/=length;}
    if(press && std::hypot(vx,vy)<=pad_dead_zone && !zoom) {
        camera_reset_=pad->GetId()=="camera-orbit" ? CameraReset::all : CameraReset::pan;return;
    }
    if(camera_pad_!=pad)release_camera_pad();
    camera_pad_=pad;pad->SetClass("held",true);
    const float amount=response(std::min(1.f,std::hypot(vx,vy)));
    const float scale=length>0 ? amount/std::max(std::hypot(vx,vy),1e-6f) : 0.f;
    camera_pad_value_={vx*scale,vy*scale};
    // The knob follows the pointer inside the pad, by a transform so nothing is laid out again.
    const float knob=pad->GetLastChild()->GetBox().GetSize(Rml::BoxArea::Border).x*.5f;
    const float travel_x=std::max(0.f,rx-knob),travel_y=std::max(0.f,ry-knob);
    pad->GetLastChild()->SetProperty("transform",std::format("translate({:.1f}px, {:.1f}px)",vx*travel_x,-vy*travel_y));
}
Ui::CameraPads Ui::camera_pads() const {
    CameraPads pads;
    // A release outside the window may never reach the pad.
    if(!camera_pad_ || !camera_controls_visible_ || !(GetKeyState(VK_LBUTTON)&0x8000))return pads;
    const auto& id=camera_pad_->GetId();
    if(id=="camera-orbit") {pads.orbit_x=camera_pad_value_[0];pads.orbit_y=camera_pad_value_[1];}
    else if(id=="camera-pan") {pads.pan_x=camera_pad_value_[0];pads.pan_y=camera_pad_value_[1];}
    else pads.zoom=camera_pad_value_[1];
    return pads;
}
bool Ui::camera_controls_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();const auto& type=event.GetType();
    if(id=="menu-camera-controls") {kept_element("menu-world-popup")->SetClass("gone",true);toggle_camera_controls();return true;}
    if(id=="camera-controls") {
        if(type!="windowclose")return false;
        camera_controls_visible_=false;release_camera_pad();end_camera_pivot();apply_settings();return true;
    }
    if(id=="camera-pivot") {
        if(type!="click")return true;
        if(camera_pivot_picking_)end_camera_pivot();
        else {camera_pivot_picking_=true;element->SetClass("selected",true);}
        return true;
    }
    if(id!="camera-orbit" && id!="camera-zoom" && id!="camera-pan")return false;
    if(type=="mouseup" || type=="dragend") {release_camera_pad();return true;}
    if(type=="mousedown" && event.GetParameter<int>("button",0)!=0)return true;
    hold_camera_pad(element,event.GetParameter<float>("mouse_x",0),event.GetParameter<float>("mouse_y",0),type=="mousedown");
    return true;
}
}
