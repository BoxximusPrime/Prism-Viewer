#include "ui_color_picker.h"
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace prism {
namespace {
constexpr int recent_limit=10;
constexpr const char* text_fields[]={"color-r","color-g","color-b","color-hex","color-nr","color-ng","color-nb","color-vector","color-h","color-s","color-l"};
constexpr const char* surfaces[]={"color-spectrum","color-spectrum-light","color-square","color-square-hue","color-slider-h","color-slider-s","color-slider-l"};
constexpr const char* buttons[]={"color-original","color-paste","color-cancel","color-ok"};
Rml::Colourb colourb(const color::Rgb& rgb) {const auto b=color::bytes(rgb);return {Rml::byte(b[0]),Rml::byte(b[1]),Rml::byte(b[2]),255};}
// A typed value may carry the unit shown beside its field.
std::string_view without_unit(std::string_view text) {
    while(!text.empty() && (text.back()==' ' || text.back()=='%'))text.remove_suffix(1);
    if(text.ends_with("\xC2\xB0"))text.remove_suffix(2);
    return text;
}
std::optional<float> parse_percent(std::string_view text) {
    const auto value=color::parse_number(without_unit(text),0,100);if(!value)return {};return *value/100.f;
}
}

void UiColorSurface::SetShade(Shade shade,int columns,int rows) {
    shade_=std::move(shade);columns_=std::max(1,columns);rows_=std::max(1,rows);shade_dirty_=true;
}
void UiColorSurface::SetMarker(float u,float v) {
    const Rml::Vector2f marker{std::clamp(u,0.f,1.f),std::clamp(v,0.f,1.f)};
    if(marker!=marker_){marker_=marker;marker_dirty_=true;}
}
void UiColorSurface::OnRender() {
    if(!shade_)return;
    const float opacity=GetComputedValues().opacity();
    if(opacity!=opacity_){opacity_=opacity;shade_dirty_=marker_dirty_=true;}
    const auto origin=GetAbsoluteOffset(Rml::BoxArea::Content)-GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto size=GetBox().GetSize(Rml::BoxArea::Content);
    if(size.x<1.f || size.y<1.f)return;
    if(shade_dirty_) {
        auto mesh=shade_geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        mesh.vertices.reserve(std::size_t(columns_+1)*std::size_t(rows_+1));
        mesh.indices.reserve(std::size_t(columns_)*std::size_t(rows_)*6);
        for(int y=0;y<=rows_;++y)for(int x=0;x<=columns_;++x) {
            const float u=float(x)/float(columns_),v=float(y)/float(rows_);
            mesh.vertices.push_back({origin+Rml::Vector2f(u*size.x,v*size.y),colourb(shade_(u,v)).ToPremultiplied(opacity),{}});
        }
        for(int y=0;y<rows_;++y)for(int x=0;x<columns_;++x) {
            const int i=y*(columns_+1)+x,below=i+columns_+1;
            mesh.indices.insert(mesh.indices.end(),{i,i+1,below+1,i,below+1,below});
        }
        shade_geometry_=GetRenderManager()->MakeGeometry(std::move(mesh));shade_dirty_=false;
    }
    if(marker_dirty_) {
        auto mesh=marker_geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        const float dp=Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
        const auto dark=Rml::Colourb(12,14,13,210).ToPremultiplied(opacity),light=Rml::Colourb(250,252,250,255).ToPremultiplied(opacity);
        const auto at=origin+Rml::Vector2f(marker_.x*size.x,marker_.y*size.y);
        const auto axis=GetAttribute<Rml::String>("axis","xy");
        if(axis=="xy") {
            const auto ring=[&](float inner,float outer,Rml::ColourbPremultiplied colour) {
                constexpr int segments=32;const int first=int(mesh.vertices.size());
                for(int i=0;i<=segments;++i) {
                    const float angle=2.f*std::numbers::pi_v<float>*float(i)/float(segments);
                    const Rml::Vector2f direction{std::cos(angle),std::sin(angle)};
                    mesh.vertices.push_back({at+direction*inner,colour,{}});mesh.vertices.push_back({at+direction*outer,colour,{}});
                }
                for(int i=0;i<segments;++i){const int a=first+i*2;mesh.indices.insert(mesh.indices.end(),{a,a+1,a+3,a,a+3,a+2});}
            };
            ring(4.5f*dp,5.5f*dp,dark);ring(5.5f*dp,7.f*dp,light);ring(7.f*dp,8.f*dp,dark);
        } else if(axis=="x") {
            Rml::MeshUtilities::GenerateQuad(mesh,{at.x-3.f*dp,origin.y-4.f*dp},{6.f*dp,size.y+8.f*dp},dark);
            Rml::MeshUtilities::GenerateQuad(mesh,{at.x-2.f*dp,origin.y-3.f*dp},{4.f*dp,size.y+6.f*dp},light);
        } else {
            Rml::MeshUtilities::GenerateQuad(mesh,{origin.x-4.f*dp,at.y-3.f*dp},{size.x+8.f*dp,6.f*dp},dark);
            Rml::MeshUtilities::GenerateQuad(mesh,{origin.x-3.f*dp,at.y-2.f*dp},{size.x+6.f*dp,4.f*dp},light);
        }
        marker_geometry_=GetRenderManager()->MakeGeometry(std::move(mesh));marker_dirty_=false;
    }
    const auto offset=GetAbsoluteOffset(Rml::BoxArea::Border);
    shade_geometry_.Render(offset);marker_geometry_.Render(offset);
}
void UiColorSurface::ProcessDefaultAction(Rml::Event& event) {
    Element::ProcessDefaultAction(event);
    switch(event.GetId()) {
    case Rml::EventId::Mousedown:
        if(event.GetParameter<int>("button",0)!=0)break;
        Focus();
        [[fallthrough]];
    case Rml::EventId::Drag:
        Pick({event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f)});
        break;
    case Rml::EventId::Keydown: {
        const int key=event.GetParameter<int>("key_identifier",Rml::Input::KI_UNKNOWN);
        const float step=event.GetParameter<int>("shift_key",0)?.1f:.01f;
        const bool track=GetAttribute<Rml::String>("axis","xy")=="x";
        Rml::Vector2f delta{};
        if(key==Rml::Input::KI_LEFT)delta.x=-step;
        else if(key==Rml::Input::KI_RIGHT)delta.x=step;
        else if(key==Rml::Input::KI_UP)(track?delta.x:delta.y)=track?step:-step;
        else if(key==Rml::Input::KI_DOWN)(track?delta.x:delta.y)=track?-step:step;
        else break;
        Move(marker_+delta);event.StopPropagation();
        break;
    }
    default: break;
    }
}
void UiColorSurface::Pick(Rml::Vector2f mouse) {
    const auto local=mouse-GetAbsoluteOffset(Rml::BoxArea::Content);
    const auto size=GetBox().GetSize(Rml::BoxArea::Content);
    if(size.x<1.f || size.y<1.f)return;
    Move({local.x/size.x,local.y/size.y});
}
void UiColorSurface::Move(Rml::Vector2f marker) {
    const auto axis=GetAttribute<Rml::String>("axis","xy");
    if(axis=="x")marker.y=marker_.y;else if(axis=="y")marker.x=marker_.x;
    SetMarker(marker.x,marker.y);
    Rml::Dictionary parameters;parameters["u"]=marker_.x;parameters["v"]=marker_.y;
    DispatchEvent("change",parameters);
}

ColorPicker& Ui::color_picker() {return *color_picker_;}

Rml::Element* ColorPicker::element(const char* id) const {return document_?document_->GetElementById(id):nullptr;}

bool ColorPicker::bind(Rml::ElementDocument* document) {
    document_=nullptr;window_=nullptr;
    auto* window=document?dynamic_cast<UiWindow*>(document->GetElementById("color-picker")):nullptr;
    if(!window || !document->GetElementById("color-new") || !document->GetElementById("color-status") || !document->GetElementById("color-recent"))return false;
    for(const auto* id:text_fields)if(!dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById(id)))return false;
    for(const auto* id:surfaces)if(!dynamic_cast<UiColorSurface*>(document->GetElementById(id)))return false;
    for(const auto* id:buttons)if(!document->GetElementById(id))return false;
    document_=document;window_=window;
    window_->AddEventListener("windowclose",this);
    for(const auto* id:text_fields)for(const char* type:{"change","blur"})element(id)->AddEventListener(type,this);
    for(const auto* id:surfaces)element(id)->AddEventListener("change",this);
    for(const auto* id:buttons)element(id)->AddEventListener("click",this);
    for(const char* name:{"color-mode","color-copy","color-swatch"}) {
        Rml::ElementList list;document_->GetElementsByClassName(list,name);
        for(auto* button:list)button->AddEventListener("click",this);
    }
    // The shades read the picker's colour when drawn; `show` marks the ones that depend on it for redrawing.
    const auto surface=[this](const char* id){return static_cast<UiColorSurface*>(element(id));};
    surface("color-spectrum")->SetShade([](float u,float v){return color::from_hsl({u*360.f,1.f-v,.5f});},48,12);
    surface("color-spectrum-light")->SetShade([this](float,float v){const auto c=state_.hsl();return color::from_hsl({c.h,c.s,1.f-v});},1,48);
    surface("color-square")->SetShade([this](float u,float v){return color::from_hsv({state_.hsv().h,u,1.f-v});},24,24);
    surface("color-square-hue")->SetShade([](float,float v){return color::from_hsv({v*360.f,1.f,1.f});},1,48);
    surface("color-slider-h")->SetShade([](float u,float){return color::from_hsl({u*360.f,1.f,.5f});},48,1);
    surface("color-slider-s")->SetShade([this](float u,float){const auto c=state_.hsl();return color::from_hsl({c.h,u,c.l});},24,1);
    surface("color-slider-l")->SetShade([this](float u,float){const auto c=state_.hsl();return color::from_hsl({c.h,c.s,u});},48,1);
    show_mode();show_recent();show();
    if(open_)window_->SetAttribute("title",request_.title);
    window_->SetOpen(open_,false);
    return true;
}

void ColorPicker::open(ColorPickerRequest request) {
    close(true);
    request_=std::move(request);original_=color::clamp(request_.initial);state_=color::State(original_);open_=true;
    if(!window_)return;
    window_->SetAttribute("title",request_.title.empty()?std::string("Color"):request_.title);
    status("");show();window_->SetOpen(true);
}
void ColorPicker::accept() {
    if(!open_)return;
    const auto rgb=state_.rgb();
    std::erase_if(recent_,[&](const color::Rgb& c){return color::bytes(c)==color::bytes(rgb);});
    recent_.insert(recent_.begin(),rgb);if(recent_.size()>recent_limit)recent_.resize(recent_limit);
    auto accepted=std::move(request_.accepted);
    request_={};open_=false;
    if(window_){window_->SetOpen(false);show_recent();}
    if(accepted)accepted(rgb);
}
void ColorPicker::cancel() {close(true);}
void ColorPicker::close(bool notify_cancel) {
    if(!open_)return;
    auto request=std::move(request_);request_={};open_=false;
    if(window_)window_->SetOpen(false);
    if(notify_cancel) {
        if(request.changed)request.changed(original_);
        if(request.cancelled)request.cancelled();
    }
}
void ColorPicker::set_color(const color::Rgb& rgb) {state_.set_rgb(rgb);changed();}
void ColorPicker::changed(Rml::Element* except) {
    show(except);status("");
    if(open_ && request_.changed)request_.changed(state_.rgb());
}

void ColorPicker::set_field(const char* id,const std::string& value,Rml::Element* except) {
    auto* field=static_cast<Rml::ElementFormControlInput*>(element(id));
    if(field==except)return;
    field->SetClass("invalid",false);
    if(field->GetValue()!=value)field->SetValue(value);
}
void ColorPicker::show(Rml::Element* except) {
    if(!document_)return;
    syncing_=true;
    const auto rgb=state_.rgb();const auto b=color::bytes(rgb);const auto hsv=state_.hsv();const auto hsl=state_.hsl();
    set_field("color-r",std::to_string(b[0]),except);set_field("color-g",std::to_string(b[1]),except);set_field("color-b",std::to_string(b[2]),except);
    set_field("color-hex",color::format_hex(rgb),except);
    set_field("color-nr",color::format_unit(rgb.r),except);set_field("color-ng",color::format_unit(rgb.g),except);set_field("color-nb",color::format_unit(rgb.b),except);
    set_field("color-vector",color::format_vector(rgb),except);
    set_field("color-h",std::to_string(std::lround(hsl.h)),except);
    set_field("color-s",std::to_string(std::lround(hsl.s*100.f)),except);
    set_field("color-l",std::to_string(std::lround(hsl.l*100.f)),except);
    const auto surface=[this](const char* id){return static_cast<UiColorSurface*>(element(id));};
    surface("color-spectrum")->SetMarker(hsl.h/360.f,1.f-hsl.s);
    surface("color-spectrum-light")->SetMarker(.5f,1.f-hsl.l);
    surface("color-square")->SetMarker(hsv.s,1.f-hsv.v);
    surface("color-square-hue")->SetMarker(.5f,hsv.h/360.f);
    surface("color-slider-h")->SetMarker(hsl.h/360.f,.5f);
    surface("color-slider-s")->SetMarker(hsl.s,.5f);
    surface("color-slider-l")->SetMarker(hsl.l,.5f);
    for(const auto* id:{"color-spectrum-light","color-square","color-slider-s","color-slider-l"})surface(id)->Refresh();
    // Captions stay readable on any colour.
    const auto caption=[](const color::Rgb& c){return color::luminance(c)>.36f?"#15181a":"#f3f7f3";};
    auto* fresh=element("color-new");fresh->SetProperty("background-color",color::format_hex(rgb));fresh->SetProperty("color",caption(rgb));
    auto* original=element("color-original");original->SetProperty("background-color",color::format_hex(original_));original->SetProperty("color",caption(original_));
    syncing_=false;
}
void ColorPicker::show_mode() {
    if(!document_)return;
    const char* name=mode_==Mode::square?"square":mode_==Mode::sliders?"sliders":"spectrum";
    Rml::ElementList list;document_->GetElementsByClassName(list,"color-mode");
    for(auto* button:list)button->SetClass("selected",button->GetAttribute<Rml::String>("data-mode","")==name);
    list.clear();document_->GetElementsByClassName(list,"color-page");
    for(auto* page:list)page->SetClass("gone",page->GetAttribute<Rml::String>("data-mode","")!=name);
}
void ColorPicker::show_recent() {
    auto* row=element("color-recent");if(!row)return;
    for(int i=0;i<row->GetNumChildren();++i) {
        auto* swatch=row->GetChild(i);const bool used=std::size_t(i)<recent_.size();
        swatch->SetClass("empty",!used);
        if(used) {
            const auto hex=color::format_hex(recent_[std::size_t(i)]);
            swatch->SetProperty("background-color",hex);swatch->SetAttribute("data-color",hex);swatch->SetAttribute("title",hex);
            swatch->RemoveAttribute("disabled");
        } else {
            swatch->RemoveProperty("background-color");swatch->SetAttribute("data-color","");swatch->SetAttribute("title","Colours you choose appear here");
            swatch->SetAttribute("disabled","");
        }
    }
}
void ColorPicker::status(const std::string& text) {
    if(auto* line=element("color-status"))line->SetInnerRML(Rml::StringUtilities::EncodeRml(text));
}

void ColorPicker::surface_changed(Rml::Element* surface,float u,float v) {
    const auto id=surface->GetId();const auto hsv=state_.hsv();const auto hsl=state_.hsl();
    if(id=="color-spectrum") {
        // Black and white hide every hue; a pick in the spectrum is a request to see one.
        const float l=hsl.l<.02f || hsl.l>.98f?.5f:hsl.l;
        state_.set_hsl({u*360.f,1.f-v,l});
    }
    else if(id=="color-spectrum-light")state_.set_hsl({hsl.h,hsl.s,1.f-v});
    else if(id=="color-square")state_.set_hsv({hsv.h,u,1.f-v});
    else if(id=="color-square-hue")state_.set_hsv({v*360.f,hsv.s,hsv.v});
    else if(id=="color-slider-h")state_.set_hsl({u*360.f,hsl.s,hsl.l});
    else if(id=="color-slider-s")state_.set_hsl({hsl.h,u,hsl.l});
    else if(id=="color-slider-l")state_.set_hsl({hsl.h,hsl.s,u});
    else return;
    changed();
}
bool ColorPicker::field_changed(Rml::Element* field) {
    const auto id=field->GetId();
    const auto text=static_cast<Rml::ElementFormControlInput*>(field)->GetValue();
    auto rgb=state_.rgb();const auto hsl=state_.hsl();bool valid=false;
    const auto channel=[&](float& target,std::optional<float> value){if(value){target=*value;valid=true;}};
    const auto from_byte=[](std::string_view t)->std::optional<float>{const auto b=color::parse_byte(t);if(!b)return {};return float(*b)/255.f;};
    if(id=="color-r")channel(rgb.r,from_byte(text));
    else if(id=="color-g")channel(rgb.g,from_byte(text));
    else if(id=="color-b")channel(rgb.b,from_byte(text));
    else if(id=="color-nr")channel(rgb.r,color::parse_number(text,0,1));
    else if(id=="color-ng")channel(rgb.g,color::parse_number(text,0,1));
    else if(id=="color-nb")channel(rgb.b,color::parse_number(text,0,1));
    else if(id=="color-hex"){if(const auto c=color::parse_hex(text)){rgb=*c;valid=true;}}
    else if(id=="color-vector"){if(const auto c=color::parse_vector(text)){rgb=*c;valid=true;}}
    else if(id=="color-h"){if(const auto h=color::parse_number(without_unit(text),0,360)){state_.set_hsl({*h,hsl.s,hsl.l});valid=true;}}
    else if(id=="color-s"){if(const auto s=parse_percent(text)){state_.set_hsl({hsl.h,*s,hsl.l});valid=true;}}
    else if(id=="color-l"){if(const auto l=parse_percent(text)){state_.set_hsl({hsl.h,hsl.s,*l});valid=true;}}
    field->SetClass("invalid",!valid);
    if(!valid)return false;
    if(id!="color-h" && id!="color-s" && id!="color-l")state_.set_rgb(rgb);
    return true;
}

void ColorPicker::copy(const std::string& format) {
    const auto rgb=state_.rgb();
    const auto text=format=="rgb"?color::format_bytes(rgb):format=="normalized"?color::format_normalized(rgb):
                    format=="vector"?color::format_vector(rgb):color::format_hex(rgb);
    Rml::GetSystemInterface()->SetClipboardText(text);
    status("Copied "+text);
}
void ColorPicker::paste() {
    Rml::String text;Rml::GetSystemInterface()->GetClipboardText(text);
    const auto rgb=color::parse_any(text);
    if(!rgb){status("The clipboard holds no colour. Hex, RGB, normalized and vectors all work.");return;}
    set_color(*rgb);status("Pasted "+color::format_hex(*rgb));
}

bool ColorPicker::key(unsigned message,std::uintptr_t key) {
    if(!document_ || !open_ || (message!=WM_KEYDOWN && message!=WM_KEYUP) || (key!=std::uintptr_t(VK_RETURN) && key!=std::uintptr_t(VK_ESCAPE)))return false;
    auto* focus=document_->GetContext()?document_->GetContext()->GetFocusElement():nullptr;
    if(!focus || std::ranges::none_of(text_fields,[&](const char* id){return focus==element(id);}))return false;
    if(message==WM_KEYDOWN) {
        if(key==std::uintptr_t(VK_ESCAPE)){show();document_->Focus();}
        else if(field_changed(focus)){changed();document_->Focus();}
        else status("That value is not valid here.");
    }
    return true;
}

void ColorPicker::ProcessEvent(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    if(current==window_){if(type=="windowclose")close(true);return;}
    if(syncing_)return;
    if(dynamic_cast<UiColorSurface*>(current)) {
        if(type=="change")surface_changed(current,event.GetParameter<float>("u",0.f),event.GetParameter<float>("v",0.f));
        return;
    }
    if(type=="change"){if(field_changed(current))changed(current);return;}
    if(type=="blur"){show();return;}
    if(type!="click")return;
    if(current->IsClassSet("color-mode")) {
        const auto mode=current->GetAttribute<Rml::String>("data-mode","");
        mode_=mode=="square"?Mode::square:mode=="sliders"?Mode::sliders:Mode::spectrum;show_mode();
    }
    else if(current->IsClassSet("color-copy"))copy(current->GetAttribute<Rml::String>("data-format",""));
    else if(current->IsClassSet("color-swatch")){if(const auto rgb=color::parse_hex(current->GetAttribute<Rml::String>("data-color","")))set_color(*rgb);}
    else if(id=="color-original")set_color(original_);
    else if(id=="color-paste")paste();
    else if(id=="color-cancel")cancel();
    else if(id=="color-ok")accept();
}
}
