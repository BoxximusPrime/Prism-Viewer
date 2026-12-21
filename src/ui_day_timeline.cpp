#include "ui_day_timeline.h"
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/Mesh.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderBox.h>
#include <RmlUi/Core/RenderManager.h>
#include <algorithm>
#include <cmath>

namespace prism {
namespace {
// Where things sit in the content box: markers in the band above the bar, the bar along the bottom. 0..1 is inset by
// a selected marker's half width, so the end markers stay inside the element and its hit area.
struct Track {
    Rml::Vector2f size;
    float dp=1,half=0,inset=0,span=0,bar_top=0,bar_height=0,centre=0;
    float x(float p) const {return inset+std::clamp(p,0.f,1.f)*span;}
    float position(float local_x) const {return span>0?(local_x-inset)/span:0.f;}
};
Track measure(Rml::Element& element) {
    Track t;t.dp=Rml::ElementUtilities::GetDensityIndependentPixelRatio(&element);t.size=element.GetBox().GetSize(Rml::BoxArea::Content);
    const float dp=t.dp;
    t.half=std::clamp(t.size.y*.16f,3.f*dp,5.f*dp);t.inset=t.half+2.f*dp;t.span=std::max(0.f,t.size.x-2.f*t.inset);
    t.bar_height=std::round(std::clamp(t.size.y*.3f,4.f*dp,10.f*dp));t.bar_top=t.size.y-t.bar_height;
    t.centre=std::max(t.half+2.f*dp,t.bar_top-3.f*dp-t.half);  // the selected marker's lower tip just clears the bar
    return t;
}
// The old viewer's editor moves keys in steps of 0.005.
float snap_key(float p) {return std::clamp(std::round(p*200.f)/200.f,0.f,1.f);}
// Steps on a grid of 1/n, so arrows land on whole percents of the day, which the editor's 0.005 grid holds.
float step(float time,int n,int direction) {
    const float at=time*float(n);
    return std::clamp((direction>0?std::floor(at+1e-3f)+1.f:std::ceil(at-1e-3f)-1.f)/float(n),0.f,1.f);
}
Rml::Colourb lighter(Rml::Colourb c) {
    return {Rml::byte(c.red+(255-c.red)/2),Rml::byte(c.green+(255-c.green)/2),Rml::byte(c.blue+(255-c.blue)/2),c.alpha};
}
}

// RmlUi gives these two no default action, so they come through a listener of its own.
UiDayTimeline::UiDayTimeline(const Rml::String& tag) : Element(tag) {
    for(const auto id:{Rml::EventId::Dragend,Rml::EventId::Mousemove})AddEventListener(id,this);
}
UiDayTimeline::~UiDayTimeline() {
    for(const auto id:{Rml::EventId::Dragend,Rml::EventId::Mousemove})RemoveEventListener(id,this);
}

void UiDayTimeline::SetKeys(std::vector<float> positions,int selected) {
    if(selected<0 || selected>=int(positions.size()))selected=-1;
    if(dragging_>=0)dragging_=selected;
    if(hovered_>=int(positions.size()))hovered_=-1;
    if(positions==keys_ && selected==selected_)return;
    keys_=std::move(positions);selected_=selected;dirty_=true;
}
void UiDayTimeline::SetTime(float position) {
    position=std::clamp(position,0.f,1.f);
    if(position!=time_){time_=position;dirty_=true;}
}
void UiDayTimeline::SetEditable(bool editable) {
    if(editable==editable_)return;
    editable_=editable;
    if(!editable_ && copying_){copying_=false;drag_position_=-1.f;}
    dirty_=true;
}

void UiDayTimeline::OnRender() {
    const auto& computed=GetComputedValues();
    const float opacity=computed.opacity();const auto ink=computed.color(),accent=computed.image_color();
    const bool focused=IsPseudoClassSet("focus");
    if(opacity!=opacity_ || ink!=ink_ || accent!=accent_ || focused!=focused_){opacity_=opacity;ink_=ink;accent_=accent;focused_=focused;dirty_=true;}
    const Track t=measure(*this);
    if(t.size.x<1.f || t.size.y<1.f)return;
    if(dirty_) {
        auto mesh=geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        const float dp=t.dp;
        const auto origin=GetAbsoluteOffset(Rml::BoxArea::Content)-GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto premultiplied=[&](Rml::Colourb c){return c.ToPremultiplied(opacity);};
        const auto quad=[&](float x,float y,float w,float h,Rml::Colourb c){Rml::MeshUtilities::GenerateQuad(mesh,origin+Rml::Vector2f(x,y),{w,h},premultiplied(c));};
        const auto diamond=[&](float cx,float cy,float h,Rml::Colourb c) {
            const auto p=premultiplied(c);const auto at=origin+Rml::Vector2f(cx,cy);const int i=int(mesh.vertices.size());
            mesh.vertices.insert(mesh.vertices.end(),{{at+Rml::Vector2f(0,-h),p,{}},{at+Rml::Vector2f(h,0),p,{}},{at+Rml::Vector2f(0,h),p,{}},{at+Rml::Vector2f(-h,0),p,{}}});
            mesh.indices.insert(mesh.indices.end(),{i,i+1,i+2,i,i+2,i+3});
        };
        const Rml::Colourb dark(12,14,13,210);
        // The bar: the theme's slider track, edged in the accent while focused (arrows then move the time).
        const float edge=std::max(1.f,std::round(dp)),radius=std::min(4.f*dp,t.bar_height*.5f);
        const auto edge_colour=premultiplied(focused_?accent_:Rml::Colourb(0x31,0x31,0x31));
        const Rml::ColourbPremultiplied edges[4]={edge_colour,edge_colour,edge_colour,edge_colour};
        const Rml::RenderBox bar({std::max(0.f,t.size.x-2.f*edge),std::max(0.f,t.bar_height-2.f*edge)},origin+Rml::Vector2f(0,t.bar_top),{edge,edge,edge,edge},{radius,radius,radius,radius});
        Rml::MeshUtilities::GenerateBackgroundBorder(mesh,bar,premultiplied(Rml::Colourb(0x45,0x45,0x45)),edges);
        // Hour ticks at 0, 6, 12, 18 and 24.
        Rml::Colourb tick=ink_;tick.alpha=Rml::byte(tick.alpha*80/255);
        for(int i=0;i<=4;++i)quad(std::round(t.x(float(i)*.25f)-edge*.5f),t.bar_top+edge,edge,std::max(0.f,t.bar_height-2.f*edge),tick);
        // The time: a line through the band and the bar, with a small head at the top.
        const float line=std::max(1.f,std::round(1.5f*dp)),line_x=std::round(t.x(time_)-line*.5f);
        quad(line_x,0,line,t.size.y,accent_);
        {
            const auto p=premultiplied(accent_);const auto at=origin+Rml::Vector2f(line_x+line*.5f,0);const float w=3.5f*dp,h=4.f*dp;const int i=int(mesh.vertices.size());
            mesh.vertices.insert(mesh.vertices.end(),{{at+Rml::Vector2f(-w,0),p,{}},{at+Rml::Vector2f(w,0),p,{}},{at+Rml::Vector2f(0,h),p,{}}});
            mesh.indices.insert(mesh.indices.end(),{i,i+1,i+2});
        }
        // Markers: the others, a Shift-drag's copy, then the selected one on top.
        for(int i=0;i<int(keys_.size());++i) {
            if(i==selected_)continue;
            diamond(t.x(keys_[i]),t.centre,t.half+dp,dark);diamond(t.x(keys_[i]),t.centre,t.half,i==hovered_?lighter(ink_):ink_);
        }
        if(copying_ && drag_position_>=0.f) {
            Rml::Colourb ghost=accent_;ghost.alpha=Rml::byte(ghost.alpha*150/255);
            diamond(t.x(drag_position_),t.centre,t.half+2.f*dp,dark);diamond(t.x(drag_position_),t.centre,t.half+dp,ghost);
        }
        if(selected_>=0){diamond(t.x(keys_[selected_]),t.centre,t.half+2.f*dp,dark);diamond(t.x(keys_[selected_]),t.centre,t.half+dp,accent_);}
        geometry_=GetRenderManager()->MakeGeometry(std::move(mesh));dirty_=false;
    }
    geometry_.Render(GetAbsoluteOffset(Rml::BoxArea::Border));
}

void UiDayTimeline::ProcessDefaultAction(Rml::Event& event) {
    Element::ProcessDefaultAction(event);
    const Rml::Vector2f mouse{event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f)};
    switch(event.GetId()) {
    case Rml::EventId::Mousedown: {
        if(event.GetParameter<int>("button",0)!=0)break;
        Focus();
        const int key=KeyAt(mouse);
        moved_=false;press_x_=mouse.x;drag_position_=-1.f;
        if(copying_){copying_=false;dirty_=true;}
        if(key>=0) {
            dragging_=key;scrubbing_=false;copying_=editable_ && event.GetParameter<int>("shift_key",0)!=0;grab_=PositionAt(mouse)-keys_[key];
            Rml::Dictionary parameters;parameters["index"]=key;
            DispatchEvent("keyselect",parameters);
        } else {dragging_=-1;scrubbing_=true;Scrub(PositionAt(mouse),true);}
        break;
    }
    case Rml::EventId::Drag:
        if(scrubbing_){moved_=true;Scrub(PositionAt(mouse),false);break;}
        if(dragging_<0 || dragging_>=int(keys_.size()) || !editable_)break;
        // A few pixels of slack, so a click on a marker doesn't nudge it.
        if(!moved_ && std::abs(mouse.x-press_x_)<3.f*Rml::ElementUtilities::GetDensityIndependentPixelRatio(this))break;
        moved_=true;
        if(const float p=snap_key(PositionAt(mouse)-grab_);p!=drag_position_) {
            drag_position_=p;
            if(copying_){dirty_=true;break;}
            Rml::Dictionary parameters;parameters["index"]=dragging_;parameters["position"]=p;parameters["final"]=false;
            DispatchEvent("keymove",parameters);
        }
        break;
    case Rml::EventId::Mouseup:
        // A press that never moved gets no Dragend; one that did ends in DropDrag, wherever it is let go.
        if(event.GetParameter<int>("button",0)==0 && !moved_)EndDrag();
        break;
    case Rml::EventId::Dblclick:
        if(event.GetParameter<int>("button",0)!=0 || !editable_ || KeyAt(mouse)>=0)break;
        {Rml::Dictionary parameters;parameters["position"]=snap_key(PositionAt(mouse));DispatchEvent("keyadd",parameters);}
        break;
    case Rml::EventId::Mouseout:
        if(event.GetTargetElement()==this && hovered_>=0){hovered_=-1;dirty_=true;}
        break;
    case Rml::EventId::Keydown: {
        const int key=event.GetParameter<int>("key_identifier",Rml::Input::KI_UNKNOWN);
        const int n=event.GetParameter<int>("shift_key",0)?25:100;
        float to=time_;
        if(key==Rml::Input::KI_LEFT)to=step(time_,n,-1);
        else if(key==Rml::Input::KI_RIGHT)to=step(time_,n,1);
        else if(key==Rml::Input::KI_HOME)to=0;
        else if(key==Rml::Input::KI_END)to=1;
        else break;
        event.StopPropagation();Scrub(to,false,true);
        break;
    }
    default: break;
    }
}

void UiDayTimeline::ProcessEvent(Rml::Event& event) {
    if(event.GetId()==Rml::EventId::Dragend){DropDrag();return;}
    if(event.GetId()!=Rml::EventId::Mousemove || dragging_>=0 || scrubbing_)return;
    if(const int key=KeyAt({event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f)});key!=hovered_){hovered_=key;dirty_=true;}
}

int UiDayTimeline::KeyAt(Rml::Vector2f mouse) {
    const Track t=measure(*this);const auto local=mouse-GetAbsoluteOffset(Rml::BoxArea::Content);
    if(local.y>=t.bar_top)return -1;  // the bar always moves the time
    int best=-1;float nearest=t.half+3.f*t.dp;
    // The selected marker wins a tie, since it is drawn on top.
    if(selected_>=0 && std::abs(t.x(keys_[selected_])-local.x)<=nearest){best=selected_;nearest=std::abs(t.x(keys_[selected_])-local.x);}
    for(int i=0;i<int(keys_.size());++i)if(const float d=std::abs(t.x(keys_[i])-local.x);d<nearest){best=i;nearest=d;}
    return best;
}
float UiDayTimeline::PositionAt(Rml::Vector2f mouse) {
    return measure(*this).position(mouse.x-GetAbsoluteOffset(Rml::BoxArea::Content).x);
}
void UiDayTimeline::Scrub(float position,bool always,bool step) {
    position=std::clamp(position,0.f,1.f);
    if(position==time_ && !always)return;
    if(position!=time_){time_=position;dirty_=true;}
    Rml::Dictionary parameters;parameters["position"]=position;parameters["step"]=step;
    DispatchEvent("scrub",parameters);
}
void UiDayTimeline::DropDrag() {
    const int index=dragging_;const float p=drag_position_;const bool copy=copying_,moved=moved_ && editable_ && index>=0 && p>=0.f;
    EndDrag();
    if(!moved)return;
    Rml::Dictionary parameters;parameters["index"]=index;parameters["position"]=p;
    if(copy)DispatchEvent("keycopy",parameters);
    else{parameters["final"]=true;DispatchEvent("keymove",parameters);}
}
void UiDayTimeline::EndDrag() {
    if(copying_)dirty_=true;
    dragging_=-1;scrubbing_=copying_=moved_=false;drag_position_=-1.f;
}
}
