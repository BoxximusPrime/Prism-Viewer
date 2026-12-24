#include "ui_elements.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/RenderManager.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <format>

namespace prism {
void UiSliderReach::ProcessEvent(Rml::Event& event)
{
    auto* input=event.GetTargetElement();
    if(!input || input->GetTagName()!="input" || input->GetAttribute<Rml::String>("type","")!="range" ||
       input->GetAttribute<Rml::String>("orientation","")=="vertical" || input->IsPseudoClassSet("disabled"))return;
    if(event.GetId()==Rml::EventId::Mousedown && event.GetParameter("button",-1)!=0)return;
    Rml::Element* track=nullptr;Rml::Element* bar=nullptr;
    for(int i=0;i<input->GetNumChildren(true);++i) {
        auto* child=input->GetChild(i);
        if(child->GetTagName()=="slidertrack")track=child;else if(child->GetTagName()=="sliderbar")bar=child;
    }
    if(!track || !bar)return;
    // As the slider places its bar (WidgetSlider::AbsolutePositionToBarPosition), the press at the bar's centre.
    const auto& box=bar->GetBox();
    const float width=box.GetSize(Rml::BoxArea::Border).x,before=box.GetEdge(Rml::BoxArea::Margin,Rml::BoxEdge::Left);
    const float length=track->GetBox().GetSize(Rml::BoxArea::Content).x-width-before-box.GetEdge(Rml::BoxArea::Margin,Rml::BoxEdge::Right);
    if(length<=0)return;
    const float at=std::clamp((event.GetParameter<float>("mouse_x",0)-.5f*width-track->GetAbsoluteOffset().x-before)/length,0.f,1.f);
    const float low=input->GetAttribute<float>("min",0.f),high=input->GetAttribute<float>("max",100.f),step=input->GetAttribute<float>("step",1.f);
    float value=low+at*(high-low);
    if(step>0)value=std::clamp(low+std::round((value-low)/step)*step,std::min(low,high),std::max(low,high));
    static_cast<Rml::ElementFormControlInput*>(input)->SetValue(std::format("{}",value));
}
namespace {
constexpr const char* placement_properties[] = {"left","top","right","bottom","width","height"};

Rml::Element* child(Rml::Element* parent, const char* tag, const char* classes)
{
    return parent->AppendChild(Rml::Factory::InstanceElement(parent,tag,tag,{{"class",Rml::Variant(classes)}}));
}

Rml::ElementText* text_child(Rml::Element* parent, const Rml::String& text)
{
    auto node = Rml::Factory::InstanceElement(parent,"#text","#text",{});
    auto* result = static_cast<Rml::ElementText*>(parent->AppendChild(std::move(node)));
    result->SetText(text);
    return result;
}
}

void UiChatBubble::OnUpdate()
{
    Element::OnUpdate();
    auto font=GetFontFaceHandle();
    if (!font) {
        // A bubble made this frame: its properties are computed after this call, so it has no font to measure with yet,
        // and without a width its first layout is one character wide: thousands of pixels tall, which scrolled every other
        // row far enough away to be folded and then brought back (2026-12-20). Computed here, the width is in that layout.
        if (auto* context=GetContext()) UpdateProperties(context->GetDensityIndependentPixelRatio(),Rml::Vector2f(context->GetDimensions()));
        font=GetFontFaceHandle();
        if (!font) return;
    }
    Rml::String content;
    const auto append_text=[&](auto&& self,Rml::Element* node)->void {
        if(const auto* text=dynamic_cast<Rml::ElementText*>(node))content+=text->GetText();
        else for(int i=0;i<node->GetNumChildren();++i)self(self,node->GetChild(i));
    };
    append_text(append_text,this);
    const auto& style=GetComputedValues();
    const float base=GetContainingBlock().x;
    const float padding=Rml::ResolveValueOr(style.padding_left(),base,0.f)+Rml::ResolveValueOr(style.padding_right(),base,0.f);
    if (content==measured_text_ && font==measured_font_ && padding==measured_padding_) return;
    measured_text_=content; measured_font_=font; measured_padding_=padding;
    int width=0;
    std::size_t start=0;
    do {
        const auto end=content.find('\n',start);
        width=std::max(width,Rml::ElementUtilities::GetStringWidth(this,Rml::StringView(content,start,(end==Rml::String::npos?content.size():end)-start)));
        if (end==Rml::String::npos) break;
        start=end+1;
    } while (start<=content.size());
    SetProperty("width",std::to_string(int(std::ceil(float(width)+padding+1.f)))+"px");
}

UiWindow::UiWindow(const Rml::String& tag) : Element(tag)
{
    entrance_ = child(this,"div","window-entrance");
    auto* glare = child(entrance_,"div","window-entrance-glare");
    child(glare,"div","glare-rise");
    child(glare,"div","glare-fall");
    auto* bar = child(this,"div","window-titlebar");
    move_ = child(bar,"handle","window-move");
    title_icon_ = child(move_,"img","window-title-icon");
    child(move_,"span","window-title-dot");
    title_ = text_child(child(move_,"span","window-title"),"");
    action_ = child(bar,"button","flat window-extra");
    action_->SetAttribute("title","Pop out");
    action_icon_ = child(action_,"img","window-extra-icon");
    minimize_ = child(bar,"button","flat window-minimize");
    minimize_->SetAttribute("title","Minimize");
    child(minimize_,"div","window-minimize-bar");
    close_ = child(bar,"button","close flat window-close");
    text_child(close_,"\xc3\x97");
    content_ = child(this,"div","window-content");
    resize_ = child(this,"handle","window-resize");
    child(resize_,"div","window-grip");
    child(this,"div","window-veil");
    child(this,"div","window-focus-edge");
    close_->AddEventListener("click",this);
    minimize_->AddEventListener("click",this);
    action_->AddEventListener("click",this);
    AddEventListener("mousedown",this,true);
    AddEventListener("focus",this,true);
    AddEventListener("handledrag",this);
    // Handles address their target by ID, including windows without an authored ID.
    static unsigned next_id = 0;
    SetId("__prism-window-"+std::to_string(++next_id));
}

UiWindow::~UiWindow()
{
    close_->RemoveEventListener("click",this);
    minimize_->RemoveEventListener("click",this);
    action_->RemoveEventListener("click",this);
    RemoveEventListener("mousedown",this,true);
    RemoveEventListener("focus",this,true);
    RemoveEventListener("handledrag",this);
}

void UiWindow::OnAttributeChange(const Rml::ElementAttributes& attributes)
{
    Element::OnAttributeChange(attributes);
    if (attributes.contains("id") && content_) {
        move_->SetAttribute("move_target",GetId());
        resize_->SetAttribute("size_target",GetId());
        move_->SetId(GetId()+"-move");
        close_->SetId(GetId()+"-close");
        minimize_->SetId(GetId()+"-minimize");
        content_->SetId(GetId()+"-content");
        resize_->SetId(GetId()+"-resize");
    }
    if ((attributes.contains("title") || attributes.contains("icon")) && IsMinimized()) ++minimize_serial_;
    if (attributes.contains("title") && title_) title_->SetText(GetAttribute<Rml::String>("title",""));
    if (attributes.contains("icon") && title_icon_) {
        const auto icon=GetAttribute<Rml::String>("icon","");
        SetClass("has-title-icon",!icon.empty());
        if (!icon.empty()) title_icon_->SetAttribute("src",icon); else title_icon_->RemoveAttribute("src");
    }
    if (attributes.contains("action-icon") && action_icon_) {
        const auto icon=GetAttribute<Rml::String>("action-icon","");
        SetClass("has-window-action",!icon.empty());
        if (!icon.empty()) action_icon_->SetAttribute("src",icon); else action_icon_->RemoveAttribute("src");
    }
    if (attributes.contains("action-title") && action_) action_->SetAttribute("title",GetAttribute<Rml::String>("action-title","Pop out"));
}

void UiWindow::SetInnerRML(const Rml::String& rml) { content_->SetInnerRML(rml); }
void UiWindow::GetInnerRML(Rml::String& rml) const { content_->GetInnerRML(rml); }

void UiWindow::Minimize(bool animate)
{
    if (IsShown() && !IsClassSet("no-minimize")) Show(true,true,animate);
}

void UiWindow::Show(bool open, bool minimized, bool animate)
{
    const bool was_shown = IsShown(), shown = open && !minimized;
    if (animate && was_shown != shown && sound_callback_) sound_callback_(shown);
    if (was_shown && !shown) pending_scroll_=content_->GetScrollTop();
    if (minimized != IsMinimized()) {
        ++minimize_serial_;
        if (minimized) minimize_order_ = minimize_serial_;
    }
    if (!shown || !animate || (GetOwnerDocument() && GetOwnerDocument()->IsClassSet("reduced-motion"))) {
        SetClass("opening",false); SetClass("revealing",false);
    } else if (!was_shown && IsClassSet("window-animated")) {
        entrance_started_=std::chrono::steady_clock::now();
        SetClass("revealing",false);
        SetClass("opening",true);
    }
    SetClass("hidden",!open);
    SetClass("minimized",open && minimized);
    if (!shown) SetClass("window-focused",false);
    if (shown && !was_shown) BringToFront();
    if (!shown && GetContext()) {
        for (auto* element = GetContext()->GetFocusElement(); element; element = element->GetParentNode()) {
            if (element == this) { GetOwnerDocument()->Focus(); break; }
        }
    }
}

void UiWindow::BringToFront()
{
    if (!GetOwnerDocument()) return;
    ClearFocus(GetOwnerDocument());
    SetClass("window-focused",true);
    Rml::ElementList windows;
    GetOwnerDocument()->GetElementsByTagName(windows,"prism-window");
    const auto order = [](Rml::Element* window) {
        const auto* property = window->GetLocalProperty("z-index");
        return property ? property->Get<int>() : 0;
    };
    std::stable_sort(windows.begin(),windows.end(),[&](auto* a,auto* b) { return order(a)<order(b); });
    int index = 0;
    for (auto* window : windows) if (window != this)
        window->SetProperty(Rml::PropertyId::ZIndex,Rml::Property(float(++index),Rml::Unit::NUMBER));
    SetProperty(Rml::PropertyId::ZIndex,Rml::Property(float(++index),Rml::Unit::NUMBER));
}

void UiWindow::ClearFocus(Rml::ElementDocument* document)
{
    if (!document) return;
    Rml::ElementList windows;
    document->GetElementsByTagName(windows,"prism-window");
    for (auto* window : windows) window->SetClass("window-focused",false);
}

void UiWindow::ProcessEvent(Rml::Event& event)
{
    if (event == Rml::EventId::Click && event.GetCurrentElement() == close_) {
        SetOpen(false);
        DispatchEvent("windowclose",{});
    } else if (event == Rml::EventId::Click && event.GetCurrentElement() == minimize_) {
        Minimize();
    } else if (event == Rml::EventId::Click && event.GetCurrentElement() == action_) {
        DispatchEvent("windowaction",{});
    } else if (event == Rml::EventId::Handledrag) {
        placed_ = true;
    } else if (IsOpen() && (event == Rml::EventId::Mousedown || event == Rml::EventId::Focus)) {
        Activate();
    }
}

void UiWindow::OnUpdate()
{
    Element::OnUpdate();
    if (IsClassSet("opening")) {
        const auto elapsed=std::chrono::steady_clock::now()-entrance_started_;
        if (elapsed>=std::chrono::milliseconds(420)) { SetClass("opening",false); SetClass("revealing",false); }
        else if (elapsed>=std::chrono::milliseconds(340)) SetClass("revealing",true);
    }
}

void UiWindow::OnLayout()
{
    Element::OnLayout();
    ++layout_serial_;
    if (!IsShown()) return;
    if (pending_scroll_ >= 0.f) {
        content_->SetScrollTop(pending_scroll_);
        pending_scroll_ = -1.f;
    }
    // A later viewport resize must not strand a window that the user has moved.
    if (!placed_ || !GetContext()) return;
    const auto viewport = GetContext()->GetDimensions();
    const auto position = GetAbsoluteOffset(Rml::BoxArea::Border);
    const auto size = GetBox().GetSize(Rml::BoxArea::Border);
    const Rml::Vector2f bounded(std::clamp(position.x,0.f,std::max(0.f,viewport.x-size.x)),
                               std::clamp(position.y,0.f,std::max(0.f,viewport.y-size.y)));
    if (std::abs(position.x-bounded.x)<.5f && std::abs(position.y-bounded.y)<.5f) return;
    const auto parent = GetOffsetParent();
    const auto origin = parent ? parent->GetAbsoluteOffset(Rml::BoxArea::Padding) : Rml::Vector2f(0.f);
    SetProperty(Rml::PropertyId::Left,Rml::Property(bounded.x-origin.x,Rml::Unit::PX));
    SetProperty(Rml::PropertyId::Top,Rml::Property(bounded.y-origin.y,Rml::Unit::PX));
    SetProperty("right","auto");
    SetProperty("bottom","auto");
}

std::array<float,4> UiWindow::Geometry()
{
    const float dp = Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
    auto* parent = GetOffsetParent();
    const auto origin = parent ? parent->GetAbsoluteOffset(Rml::BoxArea::Padding) : Rml::Vector2f(0.f);
    const auto position = GetAbsoluteOffset(Rml::BoxArea::Border)-origin;
    const auto size = GetBox().GetSize(Rml::BoxArea::Border);
    return {position.x/dp,position.y/dp,size.x/dp,size.y/dp};
}

void UiWindow::RestoreGeometry(const std::array<float,4>& geometry)
{
    if (!std::all_of(geometry.begin(),geometry.end(),[](float value) { return std::isfinite(value) && std::abs(value)<=100000.f; }) ||
        geometry[2]<=0.f || geometry[3]<=0.f) return;
    const Rml::PropertyId ids[] = {Rml::PropertyId::Left,Rml::PropertyId::Top,Rml::PropertyId::Width,Rml::PropertyId::Height};
    for (std::size_t i=0;i<geometry.size();++i) SetProperty(ids[i],Rml::Property(geometry[i],Rml::Unit::DP));
    SetProperty("right","auto"); SetProperty("bottom","auto");
    placed_ = true;
}

void UiWindow::ResetGeometry()
{
    for (const auto* name : placement_properties) RemoveProperty(name);
    placed_ = false;
}

UiWindow::State UiWindow::SaveState()
{
    State state;
    state.open = IsOpen();
    state.minimized = IsMinimized();
    state.focused = IsClassSet("window-focused");
    state.scroll = pending_scroll_>=0.f ? pending_scroll_ : content_->GetScrollTop();
    if (const auto* order = GetLocalProperty("z-index")) state.stack_order = order->Get<int>();
    if (placed_) for (const auto* name : placement_properties)
        if (const auto* property = GetLocalProperty(name)) state.placement[name] = property->ToString();
    return state;
}

void UiWindow::RestoreState(const State& state)
{
    for (const auto& [name,value] : state.placement) SetProperty(name,value.Get<Rml::String>());
    placed_ = !state.placement.empty();
    Show(state.open,state.minimized,false);
    SetProperty(Rml::PropertyId::ZIndex,Rml::Property(float(state.stack_order),Rml::Unit::NUMBER));
    // Scroll limits are only correct after the restored dimensions have been laid out.
    pending_scroll_ = state.scroll;
    DirtyLayout();
}

Rml::Element* UiWindowNodeHandler::ElementStart(Rml::XMLParser* parser, const Rml::String& name, const Rml::XMLAttributes& attributes)
{
    auto* parent = parser->GetParseFrame()->element;
    auto window = Rml::Factory::InstanceElement(parent,name,name,attributes);
    auto* result = static_cast<UiWindow*>(parent->AppendChild(std::move(window)));
    parser->PushDefaultHandler();
    return result->Content();
}

bool UiWindowNodeHandler::ElementData(Rml::XMLParser* parser, const Rml::String& data, Rml::XMLDataType type)
{
    auto* content = parser->GetParseFrame()->element;
    if (type == Rml::XMLDataType::InnerXML) { content->SetAttribute("rmlui-inner-rml",data); return true; }
    return Rml::Factory::InstanceElementText(content,data);
}

UiFrameGraph::UiFrameGraph(const Rml::String& tag) : Element(tag)
{
    auto* row = child(this,"div","fps-readouts");
    const char* classes[] = {"fps-stat fps-average","fps-stat fps-low1","fps-stat fps-low01"};
    const char* labels[] = {"FPS","1%","0.1%"};
    for (unsigned i=0;i<3;++i) {
        metrics_[i] = child(row,"div",classes[i]);
        text_child(child(metrics_[i],"span","fps-label"),labels[i]);
        values_[i] = text_child(child(metrics_[i],"span","fps-value"),"--");
    }
    plot_ = child(this,"div","fps-plot");
    ceiling_ = text_child(child(plot_,"span","fps-ceiling"),"60");
    text_child(child(plot_,"span","fps-zero"),"0");
    text_child(child(plot_,"span","fps-range"),"30s");
    fast_plot_ = child(this,"div","fps-plot fps-fast-plot");
    fast_ceiling_ = text_child(child(fast_plot_,"span","fps-ceiling"),"60");
    text_child(child(fast_plot_,"span","fps-zero"),"0");
    text_child(child(fast_plot_,"span","fps-range"),"1s");
    auto* rendering=child(this,"div","fps-render-stats");
    const char* render_labels[]={"Draw calls","Occlusion saved","Occluded objects","Triangles"};
    for(unsigned i=0;i<4;++i) {
        auto* item=child(rendering,"div","fps-render-row");
        render_labels_[i]=text_child(child(item,"span","fps-render-label"),render_labels[i]);
        render_values_[i]=text_child(child(item,"span","fps-render-value"),"--");
    }
}

void UiFrameGraph::Sample(double interval_ms)
{
    if (!std::isfinite(interval_ms) || interval_ms<=0.) return;
    if (stats_.add(interval_ms)) Refresh();
    else dirty_=true;
}
void UiFrameGraph::Clear() { stats_.clear(); rendering_={}; Refresh(); }
void UiFrameGraph::SetStats(const FrameStats& stats) { stats_ = stats; Refresh(); }

void UiFrameGraph::Refresh()
{
    const auto rates = stats_.rates();
    const double values[] = {rates.fps,rates.low1,rates.low01};
    for (unsigned i=0;i<3;++i) values_[i]->SetText(stats_.history().empty() ? "--" : std::to_string(std::llround(values[i])));
    double peak = 0.;
    for (const auto& point : stats_.history()) peak = std::max(peak,point.rates.fps);
    scale_ = float(std::max(60.,std::ceil(peak*1.1/30.)*30.));
    ceiling_->SetText(std::to_string(std::llround(scale_)));
    fast_scale_ = float(std::max(60.,std::ceil(rates.fps*1.5/30.)*30.));
    fast_ceiling_->SetText(std::to_string(std::llround(fast_scale_)));
    const auto count=[](std::uint64_t value) {
        auto text=std::to_string(value);
        for(std::size_t i=text.size();i>3;i-=3) text.insert(i-3,",");
        return text;
    };
    render_labels_[0]->SetText(rendering_.indirect ? "Draw candidates":"Draw calls");
    render_labels_[3]->SetText(rendering_.indirect ? "Triangle candidates":"Triangles");
    const std::uint64_t counts[]={rendering_.draws,rendering_.occluded_draws,rendering_.occluded_objects,rendering_.triangles};
    for(unsigned i=0;i<4;++i)
        render_values_[i]->SetText(!rendering_.valid ? "--" : (i==1 || i==2) && !rendering_.occlusion_enabled ? "Off" : count(counts[i]));
    dirty_ = true;
}

void UiFrameGraph::OnRender()
{
    const float opacity = GetComputedValues().opacity();
    for (unsigned i=0;i<3;++i) {
        const auto color = metrics_[i]->GetComputedValues().color();
        if (colors_[i]!=color) { colors_[i]=color; dirty_=true; }
    }
    if (opacity_!=opacity) { opacity_=opacity; dirty_=true; }
    if (dirty_) {
        auto mesh=geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        const float dp = Rml::ElementUtilities::GetDensityIndependentPixelRatio(this);
        const auto origin = plot_->GetAbsoluteOffset(Rml::BoxArea::Content)-GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto size = plot_->GetBox().GetSize(Rml::BoxArea::Content);
        const float width = std::max(1.f,size.x-30.f*dp), height = std::max(1.f,size.y-2.f*dp);
        const auto fast_origin = fast_plot_->GetAbsoluteOffset(Rml::BoxArea::Content)-GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto fast_size = fast_plot_->GetBox().GetSize(Rml::BoxArea::Content);
        const float fast_width=std::max(1.f,fast_size.x-30.f*dp), fast_height=std::max(1.f,fast_size.y-2.f*dp);
        for (int i=0;i<=3;++i) {
            const auto grid=Rml::Colourb(120,140,128,50).ToPremultiplied(opacity);
            Rml::MeshUtilities::GenerateQuad(mesh,origin+Rml::Vector2f(0,height*float(i)/3.f),{width,dp},grid);
            Rml::MeshUtilities::GenerateQuad(mesh,fast_origin+Rml::Vector2f(0,fast_height*float(i)/3.f),{fast_width,dp},grid);
        }
        const auto line = [&](Rml::Vector2f a,Rml::Vector2f b,Rml::Colourb color) {
            const auto delta=b-a;
            const float length=delta.Magnitude();
            if (length<.001f) return;
            const Rml::Vector2f normal(-delta.y/length,delta.x/length);
            const auto solid=color.ToPremultiplied(opacity);
            const Rml::ColourbPremultiplied clear(0,0,0,0);
            const auto strip = [&](float inner,float outer,Rml::ColourbPremultiplied c1,Rml::ColourbPremultiplied c2) {
                const int index=int(mesh.vertices.size());
                mesh.vertices.insert(mesh.vertices.end(),{{a+normal*inner,c1,{}},{b+normal*inner,c1,{}},
                    {b+normal*outer,c2,{}},{a+normal*outer,c2,{}}});
                mesh.indices.insert(mesh.indices.end(),{index,index+1,index+2,index,index+2,index+3});
            };
            strip(-.65f*dp,.65f*dp,solid,solid);
            strip(.65f*dp,1.35f*dp,solid,clear);
            strip(-1.35f*dp,-.65f*dp,clear,solid);
        };
        const auto& history = stats_.history();
        if (!history.empty()) {
            const double end = history.back().time_ms;
            const auto point = [&](const FrameRatePoint& p,unsigned series) {
                const double values[] = {p.rates.fps,p.rates.low1,p.rates.low01};
                return origin+Rml::Vector2f(float(1.-(end-p.time_ms)/FrameStats::window_ms)*width,
                                            height*(1.f-float(values[series])/scale_));
            };
            for (unsigned series=0;series<3;++series) for (std::size_t i=1;i<history.size();++i) {
                line(point(history[i-1],series),point(history[i],series),colors_[series]);
            }
        }
        const auto& recent=stats_.recent();
        if (!recent.empty()) {
            const double end=recent.back().time_ms;
            const auto point=[&](const FrameIntervalPoint& sample) {
                const float fps=float(std::min(double(fast_scale_),1000./sample.interval_ms));
                return fast_origin+Rml::Vector2f(float(1.-(end-sample.time_ms)/FrameStats::recent_window_ms)*fast_width,
                                                 fast_height*(1.f-fps/fast_scale_));
            };
            for (std::size_t i=1;i<recent.size();++i) line(point(recent[i-1]),point(recent[i]),colors_[0]);
            if (recent.size()==1)
                Rml::MeshUtilities::GenerateQuad(mesh,point(recent.front())-Rml::Vector2f(2.f*dp,dp),{2.f*dp,2.f*dp},colors_[0].ToPremultiplied(opacity));
        }
        geometry_=GetRenderManager()->MakeGeometry(std::move(mesh));
        dirty_=false;
    }
    geometry_.Render(GetAbsoluteOffset(Rml::BoxArea::Border));
}
namespace {
int decimals(std::string_view text) {const auto dot=text.find('.');return dot==text.npos ? 0 : int(text.size()-dot-1);}
void commit_number(Rml::Element* field,const std::string& value) {
    static_cast<Rml::ElementFormControlInput*>(field)->SetValue(value);
    Rml::Dictionary enter;enter["key_identifier"]=int(Rml::Input::KI_RETURN);
    field->DispatchEvent("keydown",enter);
}
// The field being turned: what it shows (kept here, as a refresh from the object may rewrite the field between notches),
// whether that is committed yet, and when the last commit went.
struct NumberTurn {Rml::ObserverPtr<Rml::Element> field;std::string value;bool pending=false;std::chrono::steady_clock::time_point sent{};};
NumberTurn number_turn;
constexpr std::chrono::milliseconds number_commit_gap{150};
class NumberWheel final : public Rml::EventListener {
public:
    void ProcessEvent(Rml::Event& event) override {
        auto* field=dynamic_cast<Rml::ElementFormControlInput*>(event.GetCurrentElement());
        if(!field || field->HasAttribute("disabled") || field->IsClassSet("gone"))return;
        const auto step_text=field->GetAttribute<Rml::String>("data-step","");
        const float step=std::strtof(step_text.c_str(),nullptr);
        // Another field: the last one's value goes first.
        if(number_turn.field.get()!=field){if(number_turn.pending && number_turn.field)commit_number(number_turn.field.get(),number_turn.value);number_turn={};}
        const auto value_text=number_turn.field ? number_turn.value : field->GetValue();
        char* end=nullptr;const float value=std::strtof(value_text.c_str(),&end);
        if(!(step>0) || !std::isfinite(step) || end==value_text.c_str() || !std::isfinite(value))return;
        const float delta=event.GetParameter<float>("wheel_delta_y",0.f);if(delta==0.f)return;
        event.StopPropagation(); // the panel under it does not scroll
        const bool fine=event.GetParameter<int>("ctrl_key",0),coarse=event.GetParameter<int>("shift_key",0);
        const float by=step*(coarse ? 10.f : fine ? .1f : 1.f);
        const int places=std::max({decimals(step_text)+(fine ? 1 : 0),decimals(value_text),0});
        // Up raises the value; the result lands on the step's grid, as typing it would.
        float next=std::round((value-delta*by)/by)*by;
        if(field->HasAttribute("data-min"))next=std::max(next,field->GetAttribute<float>("data-min",next));
        if(field->HasAttribute("data-max"))next=std::min(next,field->GetAttribute<float>("data-max",next));
        if(std::abs(next)<by*.001f)next=0.f;
        number_turn.field=field->GetObserverPtr();number_turn.value=std::format("{:.{}f}",next,std::min(places,6));
        const auto now=std::chrono::steady_clock::now();
        if(now-number_turn.sent>=number_commit_gap){number_turn.sent=now;number_turn.pending=false;commit_number(field,number_turn.value);}
        else {number_turn.pending=true;field->SetValue(number_turn.value);}
    }
};
NumberWheel number_wheel;
}

void update_number_fields() {
    if(!number_turn.field){number_turn={};return;}
    const auto now=std::chrono::steady_clock::now();
    if(number_turn.pending && now-number_turn.sent>=number_commit_gap){number_turn.sent=now;number_turn.pending=false;commit_number(number_turn.field.get(),number_turn.value);}
    // A pause ends the turn: the next notch starts from what the field shows.
    else if(!number_turn.pending && now-number_turn.sent>std::chrono::seconds(1))number_turn={};
}

void bind_number_fields(Rml::Element* root) {
    if(!root)return;
    Rml::ElementList fields;root->QuerySelectorAll(fields,"input[data-step]");
    for(auto* field:fields)if(field->GetAttribute<Rml::String>("type","text")=="text")field->AddEventListener("mousescroll",&number_wheel);
}

}
