// Settings > Graphics > Feature cost: what each graphics feature costs the graphics card, from feature_costs.h's
// half-second means, with a switch for each feature that has one. The page has the renderer time its passes while it
// shows. Rows sort by cost, but only while the pointer is off them, so a switch never moves under it.
#include "ui.h"
#include "feature_costs.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

namespace prism {
namespace {
namespace fc=feature_costs;
// How a feature is switched: a checkbox, the projector count (0 is off), the cloud mode ("off") or the antialiasing
// method ("none").
enum class Switch {none,checkbox,projectors,clouds,antialiasing};
struct Row {const char* name;const char* page;const char* control;Switch kind;};
constexpr std::array<Row,fc::feature_count> rows{{
    {"Sun shadows","shadows","sun-shadows",Switch::checkbox},
    {"Projector shadows","shadows","projector-shadows",Switch::projectors},
    {"Contact shadows","shadows","contact-shadows",Switch::checkbox},
    {"Ambient occlusion","ambient-occlusion","ambient-occlusion",Switch::checkbox},
    {"Global illumination","ssgi","ssgi",Switch::checkbox},
    {"Screen-space reflections","ssr","ssr",Switch::checkbox},
    {"Reflection probes","ssr","reflection-probes",Switch::checkbox},
    {"Skin light scattering","skin","skin-shading",Switch::checkbox},
    {"Volumetric fog","volumetric-fog","volumetric-fog",Switch::checkbox},
    {"Physical sky","physical-sky","physical-sky",Switch::checkbox},
    {"Clouds","clouds","cloud-mode",Switch::clouds},
    {"Water reflections","water","water-planar-reflections",Switch::checkbox},
    {"Antialiasing","antialiasing","antialiasing",Switch::antialiasing},
    {"Automatic exposure","bloom","automatic-exposure",Switch::checkbox},
    {"Objects and avatars","","",Switch::none},
    {"Transparent faces","","",Switch::none},
    {"Water","water","",Switch::none},
    {"Particles","","",Switch::none},
    {"Bloom and glow","bloom","",Switch::none},
    {"Depth of field","dof","",Switch::none},
    {"Interface","","",Switch::none},
    {"Other","","",Switch::none}}};

std::string ms(double v) {char text[32];std::snprintf(text,sizeof(text),v<10 ? "%.2f ms" : "%.1f ms",v);return text;}
std::string percent(double share) {char text[32];std::snprintf(text,sizeof(text),"%.2f%%",std::clamp(share,0.,1.)*100.);return text;}
float number(const Rml::String& text,float fallback) {
    float value=fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    return parsed.ec==std::errc{} && std::isfinite(value) ? value : fallback;
}
}

// On, and held so by another setting: contact shadows need sun shadows.
Ui::FeatureState Ui::feature_state(unsigned f) const {
    const auto checked=[&](const char* id){auto* e=kept_element(id);return e && e->HasAttribute("checked");};
    const auto& row=rows[f];
    switch(row.kind) {
    case Switch::none:return {true,true};
    case Switch::projectors:
        if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(kept_element(row.control)))return {number(input->GetValue(),0)>0,false};
        return {false,true};
    case Switch::clouds:
        if(auto* select=dynamic_cast<Rml::ElementFormControlSelect*>(kept_element(row.control)))return {select->GetValue()!="off",false};
        return {false,true};
    case Switch::antialiasing:
        if(auto* select=dynamic_cast<Rml::ElementFormControlSelect*>(kept_element(row.control)))return {select->GetValue()!="none",false};
        return {false,true};
    case Switch::checkbox:break;
    }
    if(f==fc::contact_shadows && !checked("sun-shadows"))return {false,true};
    return {checked(row.control),false};
}

void Ui::switch_feature(unsigned f,bool on) {
    const auto& row=rows[f];
    auto* control=kept_element(row.control);
    if(!control)return;
    switch(row.kind) {
    case Switch::none:return;
    // The control's own change event saves and applies it.
    case Switch::checkbox:if(on)control->SetAttribute("checked","");else control->RemoveAttribute("checked");return;
    case Switch::clouds: {
        auto* select=static_cast<Rml::ElementFormControlSelect*>(control);
        const auto mode=select->GetValue();
        if(!on && mode!="off")feature_cost_clouds_=mode;
        select->SetValue(on ? feature_cost_clouds_ : Rml::String("off"));
        return;
    }
    case Switch::antialiasing: {
        // The method's change event turns resolution scaling on with it; a method that ran without (DLAA) goes back without.
        auto* select=static_cast<Rml::ElementFormControlSelect*>(control);
        auto* scaling=kept_element("resolution-scaling");
        const auto method=select->GetValue();
        if(!on && method!="none") {feature_cost_antialiasing_=method;feature_cost_scaling_=scaling && scaling->HasAttribute("checked");}
        select->SetValue(on ? feature_cost_antialiasing_ : Rml::String("none"));
        if(on && !feature_cost_scaling_ && scaling)scaling->RemoveAttribute("checked");
        return;
    }
    case Switch::projectors: {
        // A slider set from code sends no change event.
        auto settings=graphics_settings();
        if(!on && settings.shadows.projectors>0)feature_cost_projectors_=settings.shadows.projectors;
        settings.shadows.projectors=on ? feature_cost_projectors_ : 0.f;
        UserPrefs::Save("graphics.shadows.projectors",settings.shadows.projectors);
        set_graphics_settings(settings);
        return;
    }
    }
}

void Ui::bind_feature_costs(Rml::ElementDocument* document) {
    auto* rows_element=document->GetElementById("feature-cost-rows");
    for(const char* type:{"click","change"})rows_element->AddEventListener(type,this);
}

void Ui::update_feature_costs() {
    if(!document_)return;
    const bool showing=settings_visible_ && settings_page_=="costs";
    if(showing!=feature_costs::active()) {feature_costs::set_active(showing);feature_cost_serial_=UINT64_MAX;}
    if(!showing)return;
    const auto snapshot=feature_costs::snapshot();
    if(snapshot.serial==feature_cost_serial_)return;
    feature_cost_serial_=snapshot.serial;
    render_feature_costs(snapshot);
}

void Ui::render_feature_costs(const feature_costs::Snapshot& s) {
    auto* container=kept_element("feature-cost-rows");
    if(!container)return;
    std::array<FeatureState,fc::feature_count> states;
    for(unsigned f=0;f<fc::feature_count;++f)states[f]=feature_state(f);
    // The contact pass also serves projector shadows; without the sun's it is theirs.
    auto cost=s.ms;
    if(!states[fc::contact_shadows].on) {cost[fc::projector_shadows]+=cost[fc::contact_shadows];cost[fc::contact_shadows]=0;}
    // Features that are on by cost, then those that are off; then what is always drawn by cost, and the rest last.
    const auto position=[&](unsigned f){const auto it=std::ranges::find(feature_cost_order_,f);return it-feature_cost_order_.begin();};
    const auto by_cost=[&](unsigned a,unsigned b) {
        const auto ka=std::lround(cost[a]*20),kb=std::lround(cost[b]*20); // 0.05 ms steps, so near ties keep their places
        return ka!=kb ? ka>kb : position(a)<position(b);
    };
    std::vector<unsigned> on,off,always;
    for(unsigned f=0;f<fc::switched_count;++f)(states[f].on ? on : off).push_back(f);
    for(unsigned f=fc::switched_count;f<fc::other;++f)if(f!=fc::depth_of_field || cost[f]>0)always.push_back(f);
    std::ranges::sort(on,by_cost);std::ranges::sort(off,[&](unsigned a,unsigned b){return position(a)<position(b);});std::ranges::sort(always,by_cost);
    std::vector<unsigned> order=on;order.insert(order.end(),off.begin(),off.end());
    const auto switched=order.size();
    order.insert(order.end(),always.begin(),always.end());order.push_back(fc::other);
    feature_cost_rendering_=true;
    if(order!=feature_cost_order_ && (feature_cost_order_.empty() || !container->IsPseudoClassSet("hover"))) {
        std::string rml;
        const auto section=[&](const char* title,std::size_t first,std::size_t last) {
            rml+="<div class=\"settings-section\"><h2>"+std::string(title)+"</h2><div class=\"settings-card\">";
            for(auto i=first;i<last;++i) {
                const auto f=order[i];const auto n=std::to_string(f);const auto& row=rows[f];
                rml+="<div id=\"feature-cost-row-"+n+"\" class=\"feature-cost-row\">";
                rml+=*row.page ? "<span class=\"feature-cost-name link\" data-page=\""+std::string(row.page)+"\">"+row.name+"</span>" :
                                 "<span class=\"feature-cost-name\">"+std::string(row.name)+"</span>";
                rml+="<div class=\"feature-cost-bar\"><div id=\"feature-cost-fill-"+n+"\" class=\"feature-cost-fill\"></div></div>";
                rml+="<span id=\"feature-cost-value-"+n+"\" class=\"feature-cost-value\"></span>";
                rml+=row.kind!=Switch::none ? "<input id=\"feature-cost-toggle-"+n+"\" class=\"feature-cost-toggle\" type=\"checkbox\" data-feature=\""+n+"\" />" :
                                              std::string("<span class=\"feature-cost-toggle\"></span>");
                rml+="</div>";
            }
            rml+="</div></div>";
        };
        section("Features",0,switched);section("Always drawn",switched,order.size());
        container->SetInnerRML(rml);
        feature_cost_order_=order;
    }
    for(const auto f:feature_cost_order_) {
        const auto n=std::to_string(f);
        auto* row=kept_element("feature-cost-row-"+n);
        if(!row)continue;
        const auto state=states[f];
        row->SetClass("off",!state.on);
        text(kept_element("feature-cost-value-"+n),!state.on ? "Off" : s.frames ? ms(cost[f]) : "--");
        if(auto* fill=kept_element("feature-cost-fill-"+n))
            fill->SetProperty("width",state.on && s.total_ms>0 ? percent(cost[f]/s.total_ms) : std::string("0%"));
        if(auto* toggle=kept_element("feature-cost-toggle-"+n)) {
            if(state.on!=toggle->HasAttribute("checked")) {if(state.on)toggle->SetAttribute("checked","");else toggle->RemoveAttribute("checked");}
            if(state.held!=toggle->HasAttribute("disabled")) {if(state.held)toggle->SetAttribute("disabled","");else toggle->RemoveAttribute("disabled");}
        }
    }
    feature_cost_rendering_=false;
    text("feature-cost-total",s.frames ? "Graphics card "+ms(s.total_ms) : std::string());
}

bool Ui::feature_costs_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();
    if(!current || current->GetId()!="feature-cost-rows")return false;
    auto* target=event.GetTargetElement();
    if(event.GetType()=="change") {
        if(feature_cost_rendering_ || !target || !target->IsClassSet("feature-cost-toggle"))return true;
        const int f=target->GetAttribute<int>("data-feature",-1);
        if(f>=0 && unsigned(f)<fc::switched_count) {
            switch_feature(unsigned(f),target->HasAttribute("checked"));
            render_feature_costs(feature_costs::snapshot());
        }
        return true;
    }
    if(event.GetType()=="click")
        for(auto* element=target;element && element!=current;element=element->GetParentNode())
            if(element->IsClassSet("feature-cost-name")) {
                const auto page=element->GetAttribute<Rml::String>("data-page","");
                if(!page.empty())select_settings_page(page,"graphics");
                break;
            }
    return true;
}

}
