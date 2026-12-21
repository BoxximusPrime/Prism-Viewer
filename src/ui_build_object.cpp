// The Build window's Object and Features tabs: the transform rows, the flags, the shape, physics and extras.
#include "ui.h"
#include "ui_elements.h"
#include "inventory.h"
#include "ui_color_picker.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/StringUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <charconv>
#include <cmath>
#include <cstdio>

namespace prism {
namespace {
constexpr const char* transform_ids[3][3]{{"build-position-x","build-position-y","build-position-z"},
                                          {"build-size-x","build-size-y","build-size-z"},
                                          {"build-rotation-x","build-rotation-y","build-rotation-z"}};
std::optional<float> number(const std::string& text) {
    auto first=text.data(),last=text.data()+text.size();
    while(first<last && *first==' ')++first;
    while(last>first && last[-1]==' ')--last;
    if(first<last && *first=='+')++first;
    float value=0;
    const auto parsed=std::from_chars(first,last,value);
    if(parsed.ec!=std::errc{} || parsed.ptr!=last || !std::isfinite(value))return std::nullopt;
    return value;
}
std::string value_of(Rml::Element* element) {return static_cast<Rml::ElementFormControlInput*>(element)->GetValue();}
std::string select_of(Rml::Element* element) {return static_cast<Rml::ElementFormControlSelect*>(element)->GetValue();}
std::string fixed(float value,int decimals) {
    char buffer[48];std::snprintf(buffer,sizeof buffer,"%.*f",decimals,value==0 ? 0.0 : double(value));return buffer;
}
void enable(Rml::Element* element,bool on) {if(!element)return;if(on)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");}
void set_check(Rml::Element* element,const build::GeneralModel::Check& state) {
    if(!element)return;
    if(state.checked)element->SetAttribute("checked","");else element->RemoveAttribute("checked");
    enable(element,state.enabled);
}

// The Object tab's shape rows, as the ids and texts they show.
struct ShapeText {const char* id;std::string text;};
std::vector<ShapeText> shape_texts(const build::ShapeUi& u) {
    return {{"build-cut-begin",fixed(u.cut_begin,3)},{"build-cut-end",fixed(u.cut_end,3)},{"build-hollow",fixed(u.hollow,1)},
            {"build-twist-begin",fixed(u.twist_begin,0)},{"build-twist-end",fixed(u.twist_end,0)},
            {"build-hole-x",fixed(u.hole_x,2)},{"build-hole-y",fixed(u.hole_y,2)},{"build-taper-x",fixed(u.taper_x,2)},{"build-taper-y",fixed(u.taper_y,2)},
            {"build-shear-x",fixed(u.shear_x,2)},{"build-shear-y",fixed(u.shear_y,2)},
            {"build-slice-begin",fixed(u.slice_begin,3)},{"build-slice-end",fixed(u.slice_end,3)},{"build-dimple-begin",fixed(u.slice_begin,3)},{"build-dimple-end",fixed(u.slice_end,3)},
            {"build-profile-begin",fixed(u.slice_begin,3)},{"build-profile-end",fixed(u.slice_end,3)},
            {"build-skew",fixed(u.skew,2)},{"build-radius-offset",fixed(u.radius_offset,3)},{"build-revolutions",fixed(u.revolutions,2)}};
}
constexpr const char* feature_text_ids[]{"build-physics-gravity","build-physics-friction","build-physics-density","build-physics-restitution",
    "build-flex-softness","build-flex-tension","build-flex-drag","build-flex-gravity","build-flex-wind","build-flex-force-x","build-flex-force-y","build-flex-force-z",
    "build-light-hex","build-light-intensity","build-light-radius","build-light-falloff","build-light-fov","build-light-focus","build-light-ambiance",
    "build-probe-ambiance","build-probe-clip"};
constexpr const char* feature_select_ids[]{"build-physics-shape","build-material","build-probe-volume","build-probe-update"};
constexpr const char* object_check_ids[]{"build-locked","build-physical","build-temporary","build-phantom","build-flexible","build-light","build-probe","build-animesh",
    "build-sculpt-mirror","build-sculpt-invert"};
constexpr const char* shape_select_ids[]{"build-shape","build-hollow-shape","build-sculpt-stitch"};
// The Texture tab: typed rows with the values they take, the selects' choices in wire order, and the mapping rows.
struct TypedRow {const char* id;float low,high;};
constexpr TypedRow texture_rows[]{{"build-glow",0,1},{"build-alpha-cutoff",0,255},{"build-glossiness",0,255},{"build-environment",0,255},
    {"build-scale-u",-10000,10000},{"build-scale-v",-10000,10000},{"build-offset-u",-1,1},{"build-offset-v",-1,1},
    {"build-texture-rotation",-360,360},{"build-repeats",-100,100}};
constexpr const char* bump_choices[]{"none","brightness","darkness","woodgrain","bark","bricks","checker","concrete","crustytile","cutstone","discs",
                                     "gravel","petridish","siding","stonetile","stucco","suction","weave"};
constexpr const char* shiny_choices[]{"none","low","medium","high"};
constexpr const char* alpha_choices[]{"none","blend","mask","emissive"};
template<std::size_t N> std::optional<std::uint8_t> choice_index(const char* const (&names)[N],const std::string& value) {
    for(std::size_t i=0;i<N;++i)if(value==names[i])return std::uint8_t(i);
    return std::nullopt;
}
struct MapRow {const char* id;std::string build::MapRows::* member;};
constexpr MapRow map_rows[]{{"build-scale-u",&build::MapRows::scale_u},{"build-scale-v",&build::MapRows::scale_v},{"build-offset-u",&build::MapRows::offset_u},
    {"build-offset-v",&build::MapRows::offset_v},{"build-texture-rotation",&build::MapRows::rotation},{"build-repeats",&build::MapRows::repeats}};
}

void Ui::bind_build_object(Rml::ElementDocument* document) {
    for(const auto& row:transform_ids)for(const char* id:row)for(const char* event:{"blur","keydown"})document->GetElementById(id)->AddEventListener(event,this);
    for(const char* id:{"build-size-one","build-rotation-zero","build-color","build-light-color"})document->GetElementById(id)->AddEventListener("click",this);
    for(const char* event:{"blur","keydown"})document->GetElementById("build-transparency")->AddEventListener(event,this);
    for(const char* id:feature_text_ids)for(const char* event:{"blur","keydown"})document->GetElementById(id)->AddEventListener(event,this);
    for(const auto& item:shape_texts({}))for(const char* event:{"blur","keydown"})document->GetElementById(item.id)->AddEventListener(event,this);
    for(const char* id:feature_select_ids)document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:shape_select_ids)document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:object_check_ids)document->GetElementById(id)->AddEventListener("change",this);
    // The Texture tab (its build-choice selects, Mapping and Alpha mode, already reach build_object_event).
    for(const auto& row:texture_rows)for(const char* event:{"blur","keydown"})document->GetElementById(row.id)->AddEventListener(event,this);
    for(const char* id:{"build-fullbright","build-hide-water","build-bumpiness","build-shininess","build-align-planar"})document->GetElementById(id)->AddEventListener("change",this);
    document->GetElementById("build-align-faces")->AddEventListener("click",this);
    document->GetElementById("build-media-url")->AddEventListener("keydown",this);
    for(const char* id:{"build-specular-color","build-texture-align","build-media-remove","build-media-choose","build-surface-copy","build-surface-paste",
                        "build-material-copy","build-material-paste","build-mapping-copy","build-mapping-paste"})
        document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:{"build-transform-copy","build-transform-paste","build-paste-position","build-paste-size","build-paste-rotation","build-paste-all",
                        "build-shape-copy","build-shape-paste","build-features-copy","build-features-paste","build-light-copy","build-light-paste"})
        document->GetElementById(id)->AddEventListener("click",this);
}

void Ui::send_build_surface(const build::SurfaceEdit& edit) {
    if(!build_object_)return;
    build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::surface;request.surface=edit;
    build_object_(request);
}

// The mapping rows show the map layer chosen (Diffuse, Normal or Specular). A field being typed in keeps what is typed;
// with `old` a row whose value did not change keeps what the user made of it.
void Ui::show_build_maps(const build::ObjectModel& m,const build::ObjectModel* old) {
    const auto layer=unsigned(build_map_layer_);
    const auto* focus=context_ ? context_->GetFocusElement() : nullptr;
    for(const auto& row:map_rows) {
        auto* element=kept_element(row.id);if(!element)continue;
        // Repeats per metre mean nothing for planar faces.
        enable(element,m.maps_enabled[layer] && (row.member!=&build::MapRows::repeats || m.mapping!="planar"));
        const auto& value=m.maps[layer].*row.member;
        if(element==focus || (old && old->maps[layer].*row.member==value))continue;
        static_cast<Rml::ElementFormControlInput*>(element)->SetValue(value);build_object_text_[row.id]=value;
    }
}

// The specular colour, chosen in the colour picker. It is a legacy material, which the simulator takes about once a
// second, so it is sent when OK is pressed rather than as it changes.
void Ui::open_build_specular_color() {
    if(!document_ || !build_object_ || !build_object_applied_)return;
    if(color_picker().is_open())color_picker().cancel();
    const auto start=color::parse_hex(build_object_applied_->specular_color).value_or(color::Rgb{1,1,1});
    const auto fill=[this](const color::Rgb& rgb) {
        if(auto* swatch=document_ ? kept_element("build-specular-color") : nullptr;swatch && swatch->GetFirstChild())swatch->GetFirstChild()->SetProperty("background-color",color::format_hex(rgb));
    };
    ColorPickerRequest request;request.title="Specular color";request.initial=start;
    request.changed=fill;
    request.accepted=[this,fill](const color::Rgb& rgb) {
        build_color_preview_.open=false;fill(rgb);
        build::SurfaceEdit edit;edit.specular_color=std::array<float,3>{rgb.r,rgb.g,rgb.b};send_build_surface(edit);
    };
    request.cancelled=[this,fill,start]{build_color_preview_.open=false;fill(start);};
    build_color_preview_.send={};
    color_picker().open(std::move(request));
    build_color_preview_.open=true;
}

void Ui::set_build_object_handler(std::function<void(const build::ObjectEditRequest&)> handler) {build_object_=std::move(handler);}

bool Ui::build_feature_values(build::FeatureValues& v) {
    if(!document_)return false;
    const auto get=[&](const char* name){return kept_element(name);};
    const auto checked=[&](const char* name){return get(name)->HasAttribute("checked");};
    const auto value=[&](const char* name,float& out){const auto parsed=number(value_of(get(name)));if(!parsed)return false;out=*parsed;return true;};
    v.physics_shape=select_of(get("build-physics-shape"));v.material=select_of(get("build-material"));
    v.flexible=checked("build-flexible");v.light=checked("build-light");v.probe=checked("build-probe");v.animesh=checked("build-animesh");
    v.probe_volume=select_of(get("build-probe-volume"));v.probe_update=select_of(get("build-probe-update"));
    const auto hex=build::parse_hex_color(value_of(get("build-light-hex")));
    if(!hex)return false;
    v.light_color=*hex;
    return value("build-physics-gravity",v.gravity) && value("build-physics-friction",v.friction) && value("build-physics-density",v.density) &&
           value("build-physics-restitution",v.restitution) && value("build-flex-softness",v.softness) && value("build-flex-tension",v.flex_tension) &&
           value("build-flex-drag",v.flex_drag) && value("build-flex-gravity",v.flex_gravity) && value("build-flex-wind",v.flex_wind) &&
           value("build-flex-force-x",v.flex_force[0]) && value("build-flex-force-y",v.flex_force[1]) && value("build-flex-force-z",v.flex_force[2]) &&
           value("build-light-intensity",v.intensity) && value("build-light-radius",v.radius) && value("build-light-falloff",v.falloff) &&
           value("build-light-fov",v.fov) && value("build-light-focus",v.focus) && value("build-light-ambiance",v.ambiance) &&
           value("build-probe-ambiance",v.probe_ambiance) && value("build-probe-clip",v.probe_clip);
}

void Ui::preview_build_color(std::function<void()> send,bool now) {
    auto& p=build_color_preview_;
    const auto time=std::chrono::steady_clock::now();
    if(now || time>=p.next){p.send={};p.next=time+std::chrono::milliseconds(100);if(send)send();}
    else p.send=std::move(send);
}
void Ui::update_build_color() {
    auto& p=build_color_preview_;
    if(p.send && std::chrono::steady_clock::now()>=p.next){auto send=std::move(p.send);p.send={};p.next=std::chrono::steady_clock::now()+std::chrono::milliseconds(100);send();}
}

// The light's colour and the faces' colour, chosen in the colour picker. Edits show on the object as the colour
// changes; OK keeps the last one; Cancel puts back what was there (each face its own colour).
void Ui::open_build_color(bool light) {
    if(!document_ || !build_object_ || !build_object_applied_)return;
    // One colour at a time: a colour still being chosen is cancelled (and put back) first.
    if(color_picker().is_open())color_picker().cancel();
    const char* swatch_id=light ? "build-light-color" : "build-color";
    const auto start=color::parse_hex(light ? value_of(kept_element("build-light-hex")) : build_object_applied_->face_color).value_or(color::Rgb{1,1,1});
    const auto fill=[this,swatch_id](const color::Rgb& rgb){if(auto* swatch=document_ ? kept_element(swatch_id) : nullptr;swatch && swatch->GetFirstChild())swatch->GetFirstChild()->SetProperty("background-color",color::format_hex(rgb));};
    ColorPickerRequest request;request.title=light ? "Light color" : "Face color";request.initial=start;
    if(light) {
        const auto send=[this,fill](const color::Rgb& rgb) {
            if(!document_ || !build_object_)return;
            const auto text=color::format_hex(rgb);
            static_cast<Rml::ElementFormControlInput*>(kept_element("build-light-hex"))->SetValue(text);
            build_object_text_["build-light-hex"]=text;fill(rgb);
            build::FeatureValues values;
            if(!build_feature_values(values) || !values.light)return;
            build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::feature;request.feature=build::FeatureSection::light;request.features=values;request.field="build-light-hex";
            build_object_(request);
        };
        request.changed=[this,send](const color::Rgb& rgb){preview_build_color([send,rgb]{send(rgb);});};
        request.accepted=[this,send](const color::Rgb& rgb){build_color_preview_.open=false;preview_build_color([send,rgb]{send(rgb);},true);};
        // The picker has just asked for the starting colour again: send it now.
        request.cancelled=[this,send,start]{build_color_preview_.open=false;preview_build_color([send,start]{send(start);},true);};
    } else {
        const auto surface=[this](build::SurfaceEdit::Action action,std::optional<color::Rgb> rgb) {
            if(!build_object_)return;
            build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::surface;request.surface.action=action;
            if(rgb)request.surface.color=std::array<float,3>{rgb->r,rgb->g,rgb->b};
            build_object_(request);
        };
        surface(build::SurfaceEdit::Action::begin,std::nullopt);
        request.changed=[this,surface,fill](const color::Rgb& rgb){fill(rgb);preview_build_color([surface,rgb]{surface(build::SurfaceEdit::Action::apply,rgb);});};
        request.accepted=[this,surface,fill](const color::Rgb& rgb) {
            build_color_preview_.open=false;build_color_preview_.send={};fill(rgb);
            surface(build::SurfaceEdit::Action::apply,rgb);surface(build::SurfaceEdit::Action::end,std::nullopt);
        };
        // A preview still waiting would undo the revert: it is dropped.
        request.cancelled=[this,surface,fill,start]{
            build_color_preview_.open=false;build_color_preview_.send={};fill(start);
            surface(build::SurfaceEdit::Action::revert,std::nullopt);
        };
    }
    build_color_preview_.send={};
    color_picker().open(std::move(request));
    build_color_preview_.open=true;
}

void Ui::set_build_object_model(const build::ObjectModel& m,bool force) {
    if(!document_)return;
    if(force)build_object_applied_.reset();
    if(build_object_applied_ && *build_object_applied_==m)return;
    struct Applying {bool& flag;Applying(bool& f):flag(f){flag=true;}~Applying(){flag=false;}} applying{build_applying_};
    const auto get=[&](const char* id){return kept_element(id);};
    const auto* focus=context_ ? context_->GetFocusElement() : nullptr;
    const auto& old=build_object_applied_;
    // A field being typed in keeps what is typed; one whose value did not change keeps what the user made of it.
    const auto text=[&](const char* id,const std::string& value,const std::string* previous) {
        auto* element=get(id);
        if(!element || element==focus || (previous && *previous==value))return;
        static_cast<Rml::ElementFormControlInput*>(element)->SetValue(value);build_object_text_[id]=value;
    };
    const auto select=[&](const char* id,const std::string& value,bool enabled) {
        auto* element=get(id);if(!element)return;
        enable(element,enabled);
        if(select_of(element)!=value)static_cast<Rml::ElementFormControlSelect*>(element)->SetValue(value);
    };
    const auto field=[&](const char* id,std::string build::ObjectModel::* member,bool enabled) {
        text(id,m.*member,old ? &((*old).*member) : nullptr);enable(get(id),enabled);
    };
    // Flags.
    set_check(get("build-locked"),m.locked);set_check(get("build-physical"),m.physical);
    set_check(get("build-temporary"),m.temporary);set_check(get("build-phantom"),m.phantom);
    // Physics and material.
    select("build-physics-shape",m.physics_shape,m.physics_enabled);select("build-material",m.material,m.material_enabled);
    field("build-physics-gravity",&build::ObjectModel::gravity,m.physics_enabled);field("build-physics-friction",&build::ObjectModel::friction,m.physics_enabled);
    field("build-physics-density",&build::ObjectModel::density,m.physics_enabled);field("build-physics-restitution",&build::ObjectModel::restitution,m.physics_enabled);
    // Flexible path.
    set_check(get("build-flexible"),m.flexible);
    const bool flex=m.flexible_values_enabled;
    field("build-flex-softness",&build::ObjectModel::softness,flex);field("build-flex-tension",&build::ObjectModel::flex_tension,flex);
    field("build-flex-drag",&build::ObjectModel::flex_drag,flex);field("build-flex-gravity",&build::ObjectModel::flex_gravity,flex);
    field("build-flex-wind",&build::ObjectModel::flex_wind,flex);field("build-flex-force-x",&build::ObjectModel::flex_force_x,flex);
    field("build-flex-force-y",&build::ObjectModel::flex_force_y,flex);field("build-flex-force-z",&build::ObjectModel::flex_force_z,flex);
    // Light and projector.
    set_check(get("build-light"),m.light);
    const bool light=m.light_values_enabled;
    field("build-light-hex",&build::ObjectModel::light_color,light);field("build-light-intensity",&build::ObjectModel::light_intensity,light);
    field("build-light-radius",&build::ObjectModel::light_radius,light);field("build-light-falloff",&build::ObjectModel::light_falloff,light);
    field("build-light-fov",&build::ObjectModel::fov,light);field("build-light-focus",&build::ObjectModel::focus,light);field("build-light-ambiance",&build::ObjectModel::ambiance,light);
    enable(get("build-light-color"),light);
    if(auto* fill=get("build-light-color")->GetFirstChild())fill->SetProperty("background-color",m.light_color);
    // Texture buttons show the texture's name when the agent holds it; never its UUID.
    const auto texture_button=[&](const char* id,const std::string& value,bool enabled) {
        auto* button=get(id);if(!button)return;
        const auto parsed=session::parse_uuid(value);
        Ui::text(button,parsed ? picker::texture_label(texture_holdings(),*parsed) : value);
        enable(button,enabled);
    };
    texture_button("build-light-texture",m.projector_texture,light);
    texture_button("build-diffuse-texture",m.diffuse_texture,m.texture_enabled);
    // Surface colour and transparency. Faces of several colours show the first face's, and say so.
    if(auto* swatch=get("build-color")) {
        enable(swatch,m.texture_enabled);
        swatch->SetAttribute("title",m.color_mixed ? std::string("Faces have several colours; this sets every face") : std::string("Color of every face"));
        if(auto* fill=swatch->GetFirstChild())fill->SetProperty("background-color",m.face_color);
    }
    field("build-transparency",&build::ObjectModel::transparency,m.texture_enabled);
    // The rest of the Texture tab.
    field("build-glow",&build::ObjectModel::glow,m.faces_enabled);
    set_check(get("build-fullbright"),m.fullbright);set_check(get("build-hide-water"),m.hide_water);
    select("build-bumpiness",m.bumpiness,m.faces_enabled);select("build-shininess",m.shininess,m.faces_enabled);
    select("build-mapping",m.mapping,m.faces_enabled);
    select("build-alpha-mode",m.alpha_mode,m.materials_enabled);
    field("build-alpha-cutoff",&build::ObjectModel::alpha_cutoff,m.materials_enabled);
    texture_button("build-normal-texture",m.normal_texture,m.materials_enabled);
    texture_button("build-specular-texture",m.specular_texture,m.materials_enabled);
    field("build-glossiness",&build::ObjectModel::glossiness,m.materials_enabled);field("build-environment",&build::ObjectModel::environment,m.materials_enabled);
    if(auto* swatch=get("build-specular-color")) {
        enable(swatch,m.materials_enabled);
        if(auto* fill=swatch->GetFirstChild())fill->SetProperty("background-color",m.specular_color);
    }
    enable(get("build-texture-align"),m.maps_enabled[0] && (m.maps_enabled[1] || m.maps_enabled[2]));
    show_build_maps(m,old ? &*old : nullptr);
    // The Object and Features tabs' Copy and Paste (the transform's follow the selection, in set_build_selection).
    enable(get("build-shape-copy"),m.shape_enabled);enable(get("build-shape-paste"),m.shape_enabled && build_clipboard_.shape);
    enable(get("build-features-copy"),m.physics_enabled);enable(get("build-features-paste"),m.physics_enabled && build_clipboard_.physics);
    enable(get("build-light-copy"),m.light.enabled);enable(get("build-light-paste"),m.light.enabled && build_clipboard_.light);
    enable(get("build-surface-copy"),m.texture_enabled);enable(get("build-surface-paste"),m.texture_enabled && build_clipboard_.surface);
    enable(get("build-material-copy"),m.faces_enabled);enable(get("build-material-paste"),m.faces_enabled && build_clipboard_.material);
    enable(get("build-mapping-copy"),m.maps_enabled[0]);enable(get("build-mapping-paste"),m.maps_enabled[0] && build_clipboard_.mapping);
    // The material page that fits the faces, when that changes (the user's choice stands otherwise).
    if(!old || old->material_kind!=m.material_kind)select("build-material-kind",m.material_kind,true);
    enable(get("build-pbr-material"),m.pbr_enabled);
    enable(get("build-pbr-choose"),m.pbr_enabled);
    field("build-media-url",&build::ObjectModel::media_url,m.media_enabled);
    set_check(get("build-media-autoplay"),m.media_auto_play);
    enable(get("build-media-choose"),m.media_enabled);
    enable(get("build-media-remove"),m.media && m.faces_enabled);
    enable(get("build-align-planar"),m.planar_align_enabled);enable(get("build-align-faces"),m.planar_align_enabled && build_selected_>1);
    // Reflection probe.
    set_check(get("build-probe"),m.probe);
    select("build-probe-volume",m.probe_volume,m.probe_volume_enabled);select("build-probe-update",m.probe_update,m.probe.checked && m.probe.enabled);
    field("build-probe-ambiance",&build::ObjectModel::probe_ambiance,m.probe_values_enabled);field("build-probe-clip",&build::ObjectModel::probe_clip,m.probe_values_enabled);
    set_check(get("build-animesh"),m.animesh);
    // Shape.
    select("build-shape",m.base,m.shape_enabled);
    const auto texts=shape_texts(m.shape);
    std::vector<ShapeText> before;if(old)before=shape_texts(old->shape);
    for(std::size_t i=0;i<texts.size();++i) {
        text(texts[i].id,texts[i].text,old ? &before[i].text : nullptr);
        // The slice row's three versions are enabled with the shape; the hole shape needs a hollow.
        enable(get(texts[i].id),m.shape_enabled);
    }
    select("build-hollow-shape",m.shape.hole_shape==1 ? "circle" : m.shape.hole_shape==2 ? "square" : m.shape.hole_shape==3 ? "triangle" : "default",m.shape_enabled && m.shape.hollow>0);
    select("build-sculpt-stitch",m.sculpt_stitch,m.sculpt_mirror.enabled);
    set_check(get("build-sculpt-mirror"),m.sculpt_mirror);set_check(get("build-sculpt-invert"),m.sculpt_invert);
    texture_button("build-sculpt-texture",m.sculpt_texture,m.sculpt_mirror.enabled);
    // The pages under each page-switching select follow what it now holds.
    for(const char* id:{"build-shape","build-material-kind","build-mapping","build-alpha-mode"})show_build_choice(id);
    // Why much of the Texture tab is off, and the rows that are, dimmed.
    if(auto* note=get("build-texture-note")){Ui::text(note,m.texture_note);note->SetClass("gone",m.texture_note.empty());}
    build_object_applied_=m;
    show_build_pbr_ball();
    dim_build_rows(get("build-texture-page"));
}

// The PBR material button shows the material's ball once it is drawn, its name as the tooltip; before that, or for
// none or several, the name.
void Ui::show_build_pbr_ball() {
    auto* button=document_ && build_object_applied_ ? kept_element("build-pbr-material") : nullptr;
    auto* image=button ? kept_element("build-pbr-ball") : nullptr;auto* name=button ? kept_element("build-pbr-name") : nullptr;
    if(!button || !image || !name)return;
    const auto& value=build_object_applied_->pbr_material;
    const auto parsed=session::parse_uuid(value);
    const auto label=parsed ? picker::texture_label(material_holdings(),*parsed) : value;
    const bool ball=parsed && matball(*parsed);
    const auto source=ball ? "/"+matball_image(*parsed) : std::string();
    if(image->GetAttribute<Rml::String>("src","")!=source){if(ball)image->SetAttribute("src",source);else image->RemoveAttribute("src");}
    image->SetClass("gone",!ball);name->SetClass("gone",ball);
    Ui::text(name,label);button->SetAttribute("title",label);
}

bool Ui::build_object_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();const auto type=event.GetType();
    if(!document_)return false;
    const bool commit=type=="blur" || (type=="keydown" && event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN);
    // The Texture tab's Diffuse, Normal and Specular switch: the mapping rows show that layer (the page is the generic
    // handler's).
    if(type=="click" && element->IsClassSet("build-switch") && element->GetAttribute<Rml::String>("data-group","")=="map") {
        const auto page=element->GetAttribute<Rml::String>("data-page","");
        build_map_layer_=page=="normal" ? build::MapLayer::normal : page=="specular" ? build::MapLayer::specular : build::MapLayer::diffuse;
        if(build_object_applied_)show_build_maps(*build_object_applied_,nullptr);
        return false;
    }
    // The transform rows.
    if(build_transform_) {
        const auto send=[&](unsigned row,const build::Vec3& values,const std::array<std::string,3>& texts) {
            build_transform_(build::TransformField(row),values);
            // What was typed stays a moment, then the simulator's answer replaces it (if it differs).
            const auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(500);
            for(unsigned i=0;i<3;++i){build_fields_[row*3+i]=texts[i];build_field_hold_[row*3+i]=until;}
        };
        // Copy takes the three rows as shown; Paste opens its choices (a row, or all three), each sent as if typed.
        if(type=="click" && id=="build-transform-copy") {
            if(element->HasAttribute("disabled"))return true;
            std::array<build::Vec3,3> rows{};
            for(unsigned row=0;row<3;++row)for(unsigned i=0;i<3;++i) {
                const auto parsed=number(value_of(kept_element(transform_ids[row][i])));
                if(!parsed)return true;
                rows[row][i]=*parsed;
            }
            build_clipboard_.transform=rows;
            return true;
        }
        if(type=="click" && id=="build-transform-paste") {
            if(element->HasAttribute("disabled"))return true;
            if(auto* panel=kept_element("build-transform-paste-panel")){panel->SetClass("gone",!panel->IsClassSet("gone"));element->SetClass("selected",!panel->IsClassSet("gone"));}
            return true;
        }
        if(type=="click" && (id=="build-paste-position" || id=="build-paste-size" || id=="build-paste-rotation" || id=="build-paste-all")) {
            if(element->HasAttribute("disabled") || !build_clipboard_.transform)return true;
            const auto rows=*build_clipboard_.transform;
            static constexpr const char* choices[3]{"build-paste-position","build-paste-size","build-paste-rotation"};
            for(unsigned row=0;row<3;++row) {
                if(id!="build-paste-all" && id!=choices[row])continue;
                if(kept_element(transform_ids[row][0])->HasAttribute("disabled"))continue;
                std::array<std::string,3> texts;
                for(unsigned i=0;i<3;++i) {
                    texts[i]=fixed(rows[row][i],row<2 ? 3 : 2);
                    static_cast<Rml::ElementFormControlInput*>(kept_element(transform_ids[row][i]))->SetValue(texts[i]);
                }
                send(row,rows[row],texts);
            }
            if(auto* panel=kept_element("build-transform-paste-panel"))panel->SetClass("gone",true);
            if(auto* paste=kept_element("build-transform-paste"))paste->SetClass("selected",false);
            return true;
        }
        if(type=="click" && (id=="build-size-one" || id=="build-rotation-zero")) {
            if(element->HasAttribute("disabled"))return true;
            const bool size=id=="build-size-one";
            const std::array<std::string,3> texts=size ? std::array<std::string,3>{"1.000","1.000","1.000"} : std::array<std::string,3>{"0.00","0.00","0.00"};
            send(size ? 1 : 2,size ? build::Vec3{1,1,1} : build::Vec3{0,0,0},texts);
            for(unsigned i=0;i<3;++i)static_cast<Rml::ElementFormControlInput*>(kept_element(transform_ids[size ? 1 : 2][i]))->SetValue(texts[i]);
            return true;
        }
        for(unsigned row=0;row<3;++row)for(unsigned column=0;column<3;++column) {
            if(id!=transform_ids[row][column])continue;
            if(!commit)return false;
            if(element->HasAttribute("disabled"))return true;
            build::Vec3 values{};std::array<std::string,3> texts;bool valid=true,changed=false;
            for(unsigned i=0;i<3;++i) {
                auto* field=kept_element(transform_ids[row][i]);
                texts[i]=value_of(field);
                const auto parsed=number(texts[i]);
                if(!parsed){valid=false;break;}
                values[i]=*parsed;
                changed=changed || texts[i]!=build_fields_[row*3+i];
            }
            if(!valid) {
                // Not a number: the field goes back to what the object has.
                for(unsigned i=0;i<3;++i)build_fields_[row*3+i].clear();
                return true;
            }
            if(changed)send(row,values,texts);
            return true;
        }
    }
    if(!build_object_ || !build_object_applied_)return false;
    auto& shown=*build_object_applied_;
    const auto get=[&](const char* name){return kept_element(name);};
    const auto checked=[&](const char* name){return get(name)->HasAttribute("checked");};
    const auto features=[this](build::FeatureValues& v){return build_feature_values(v);};
    const auto send_feature=[&](build::FeatureSection section,const build::FeatureValues& values) {
        build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::feature;request.feature=section;request.features=values;request.field=id;
        build_object_(request);
    };
    // Shape, Physics and Light: Copy takes the section as shown; Paste gives it to the prim (the shape whole, type and
    // all). A sculpt map or projector image goes along only when the agent may use it (the texture picker's rule).
    if(type=="click" && (id=="build-shape-copy" || id=="build-features-copy" || id=="build-light-copy")) {
        if(element->HasAttribute("disabled"))return true;
        const auto usable=[&](const std::string& text)->std::optional<session::Uuid> {
            const auto parsed=session::parse_uuid(text);
            if(parsed && *parsed!=session::Uuid{} && picker::usable(texture_holdings().access(*parsed)))return parsed;
            return std::nullopt;
        };
        if(id=="build-shape-copy") {
            build::ObjectValues v;v.base=shown.base;v.shape=shown.shape;
            v.sculpt_mirror=shown.sculpt_mirror.checked;v.sculpt_invert=shown.sculpt_invert.checked;v.sculpt_stitch=shown.sculpt_stitch;
            if(shown.base=="sculpted")v.sculpt_map=usable(shown.sculpt_texture);
            build_clipboard_.shape=v;
        } else {
            build::FeatureValues v;
            if(!features(v))return true;
            if(id=="build-light-copy"){v.light=shown.light.checked;if(v.light)v.projector=usable(shown.projector_texture);build_clipboard_.light=v;}
            else build_clipboard_.physics=v;
        }
        build_object_applied_.reset(); // shows the Paste button
        return true;
    }
    if(type=="click" && (id=="build-shape-paste" || id=="build-features-paste" || id=="build-light-paste")) {
        if(element->HasAttribute("disabled"))return true;
        if(id=="build-shape-paste") {
            if(!build_clipboard_.shape)return true;
            build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::shape;request.shape=build::ObjectSection::paste;request.values=*build_clipboard_.shape;
            build_object_(request);
        } else if(id=="build-light-paste") {
            if(build_clipboard_.light)send_feature(build::FeatureSection::light_paste,*build_clipboard_.light);
        } else if(const auto& clip=build_clipboard_.physics) {
            // The prim's own values for the rest of the tab, the copied ones for physics; the material after (never Light).
            build::FeatureValues v;
            if(!features(v))return true;
            v.physics_shape=clip->physics_shape;v.gravity=clip->gravity;v.friction=clip->friction;v.density=clip->density;v.restitution=clip->restitution;
            send_feature(build::FeatureSection::physics,v);
            if(clip->material!=shown.material && clip->material!="light" && shown.material_enabled){v.material=clip->material;send_feature(build::FeatureSection::material,v);}
        }
        return true;
    }
    // Colours: the swatches open the colour picker.
    if(type=="click" && (id=="build-light-color" || id=="build-color")) {
        if(!element->HasAttribute("disabled"))open_build_color(id=="build-light-color");
        return true;
    }
    // Transparency: a typed percentage for every face.
    if(id=="build-transparency") {
        if(!commit)return false;
        if(element->HasAttribute("disabled") || build_applying_)return true;
        const auto typed=value_of(element);
        if(build_object_text_[id]==typed)return true;
        const auto parsed=number(typed);
        if(!parsed || *parsed<0 || *parsed>100){build_object_text_[id].clear();build_object_applied_.reset();return true;}
        build_object_text_[id]=typed;
        build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::surface;request.surface.transparency=*parsed;
        build_object_(request);
        return true;
    }
    // The Texture tab's typed values: glow, the legacy material's numbers, and the mapping of the layer shown (with Lock,
    // of every layer).
    for(const auto& row:texture_rows) {
        if(id!=row.id)continue;
        if(!commit)return false;
        if(element->HasAttribute("disabled") || build_applying_)return true;
        const auto typed=value_of(element);
        if(build_object_text_[id]==typed)return true;
        const auto parsed=number(typed);
        if(!parsed || *parsed<row.low || *parsed>row.high){build_object_text_[id].clear();build_object_applied_.reset();return true;}
        build_object_text_[id]=typed;
        build::SurfaceEdit edit;const float v=*parsed;const auto whole=std::uint8_t(std::lround(std::clamp(v,0.f,255.f)));
        if(id=="build-glow")edit.glow=v;
        else if(id=="build-alpha-cutoff")edit.alpha_cutoff=whole;
        else if(id=="build-glossiness")edit.glossiness=whole;
        else if(id=="build-environment")edit.environment=whole;
        else {
            edit.layer=build_map_layer_;edit.all_layers=checked("build-lock-repeat");
            // Align planar faces: the other planar faces line up with the first one after the change.
            edit.align_planar=build_map_layer_==build::MapLayer::diffuse && shown.planar_align_enabled && checked("build-align-planar");
            if(id=="build-scale-u")edit.scale_u=v;else if(id=="build-scale-v")edit.scale_v=v;
            else if(id=="build-offset-u")edit.offset_u=v;else if(id=="build-offset-v")edit.offset_v=v;
            else if(id=="build-texture-rotation")edit.rotation=v;else edit.repeats=v;
        }
        send_build_surface(edit);
        return true;
    }
    // Media: Set (or Enter in the URL) gives the faces the URL typed, with Auto play as ticked.
    if((type=="click" && id=="build-media-choose") || (id=="build-media-url" && type=="keydown" && commit)) {
        if(kept_element("build-media-choose")->HasAttribute("disabled"))return true;
        std::string url=value_of(kept_element("build-media-url"));
        while(!url.empty() && url.front()==' ')url.erase(url.begin());
        while(!url.empty() && url.back()==' ')url.pop_back();
        if(url.empty()){set_build_message("Type the URL the faces should show.");return true;}
        build::SurfaceEdit edit;edit.media_url=url;edit.media_auto_play=checked("build-media-autoplay");
        build_object_text_["build-media-url"]=url;send_build_surface(edit);
        return true;
    }
    if(id=="build-media-url")return false;
    if(type=="click" && id=="build-align-faces") {
        if(element->HasAttribute("disabled"))return true;
        build::SurfaceEdit edit;edit.align_planar=edit.align_others=true;edit.all_layers=checked("build-lock-repeat");send_build_surface(edit);
        return true;
    }
    if(type=="click" && (id=="build-specular-color" || id=="build-texture-align" || id=="build-media-remove")) {
        if(element->HasAttribute("disabled"))return true;
        if(id=="build-specular-color")open_build_specular_color();
        // Align layers: the normal and specular maps take the diffuse texture's mapping.
        else if(id=="build-texture-align"){build::SurfaceEdit edit;edit.align=true;send_build_surface(edit);}
        else confirm_action("Remove media","Remove the media from these faces?","Remove",[this]{build::SurfaceEdit edit;edit.remove_media=true;send_build_surface(edit);});
        return true;
    }
    // Copy takes the first face's values of one section, as shown; Paste gives them to every face selected (textures only
    // where the agent holds them, the legacy material only where the region takes it).
    if(type=="click" && (id=="build-surface-copy" || id=="build-material-copy" || id=="build-mapping-copy")) {
        if(element->HasAttribute("disabled"))return true;
        build::SurfaceEdit e;
        const auto put=[&](std::optional<float>& out,const std::string& text){if(const auto v=number(text))out=*v;};
        const auto put_byte=[&](std::optional<std::uint8_t>& out,const std::string& text){if(const auto v=number(text))out=std::uint8_t(std::lround(std::clamp(*v,0.f,255.f)));};
        if(id=="build-surface-copy") {
            if(const auto c=color::parse_hex(shown.face_color);c && !shown.color_mixed)e.color=std::array<float,3>{c->r,c->g,c->b};
            put(e.transparency,shown.transparency);put(e.glow,shown.glow);e.fullbright=shown.fullbright.checked;
            build_clipboard_.surface=e;
        } else if(id=="build-material-copy") {
            if(const auto t=session::parse_uuid(shown.diffuse_texture))e.texture=*t;
            if(shown.bumpiness=="texture"){if(const auto t=session::parse_uuid(shown.normal_texture))e.normal_map=*t;}
            else e.bump=choice_index(bump_choices,shown.bumpiness);
            if(shown.shininess=="texture"){if(const auto t=session::parse_uuid(shown.specular_texture))e.specular_map=*t;}
            else e.shiny=choice_index(shiny_choices,shown.shininess);
            if(shown.materials_enabled) {
                e.alpha_mode=choice_index(alpha_choices,shown.alpha_mode);
                put_byte(e.alpha_cutoff,shown.alpha_cutoff);put_byte(e.glossiness,shown.glossiness);put_byte(e.environment,shown.environment);
                if(const auto c=color::parse_hex(shown.specular_color))e.specular_color=std::array<float,3>{c->r,c->g,c->b};
            }
            build_clipboard_.material=e;
        } else {
            const auto& rows=shown.maps[0];
            e.planar=shown.mapping=="planar";
            put(e.scale_u,rows.scale_u);put(e.scale_v,rows.scale_v);put(e.offset_u,rows.offset_u);put(e.offset_v,rows.offset_v);put(e.rotation,rows.rotation);
            build_clipboard_.mapping=e;
        }
        build_object_applied_.reset(); // shows the Paste button
        return true;
    }
    if(type=="click" && (id=="build-surface-paste" || id=="build-material-paste" || id=="build-mapping-paste")) {
        const auto& clip=id=="build-surface-paste" ? build_clipboard_.surface : id=="build-material-paste" ? build_clipboard_.material : build_clipboard_.mapping;
        if(element->HasAttribute("disabled") || !clip)return true;
        auto e=*clip;
        if(!shown.materials_enabled){e.normal_map.reset();e.specular_map.reset();e.alpha_mode.reset();e.alpha_cutoff.reset();e.glossiness.reset();e.environment.reset();e.specular_color.reset();}
        send_build_surface(e);
        return true;
    }
    // Text commits: the section a feature field belongs to.
    struct Section {const char* id;build::FeatureSection section;};
    static constexpr Section sections[]{{"build-physics-gravity",build::FeatureSection::physics},{"build-physics-friction",build::FeatureSection::physics},
        {"build-physics-density",build::FeatureSection::physics},{"build-physics-restitution",build::FeatureSection::physics},
        {"build-flex-softness",build::FeatureSection::flexible},{"build-flex-tension",build::FeatureSection::flexible},{"build-flex-drag",build::FeatureSection::flexible},
        {"build-flex-gravity",build::FeatureSection::flexible},{"build-flex-wind",build::FeatureSection::flexible},{"build-flex-force-x",build::FeatureSection::flexible},
        {"build-flex-force-y",build::FeatureSection::flexible},{"build-flex-force-z",build::FeatureSection::flexible},
        {"build-light-hex",build::FeatureSection::light},{"build-light-intensity",build::FeatureSection::light},{"build-light-radius",build::FeatureSection::light},
        {"build-light-falloff",build::FeatureSection::light},{"build-light-fov",build::FeatureSection::light},{"build-light-focus",build::FeatureSection::light},
        {"build-light-ambiance",build::FeatureSection::light},{"build-probe-ambiance",build::FeatureSection::probe},{"build-probe-clip",build::FeatureSection::probe}};
    for(const auto& item:sections) {
        if(id!=item.id)continue;
        if(!commit)return false;
        if(element->HasAttribute("disabled") || build_applying_)return true;
        const auto typed=value_of(element);
        if(build_object_text_[id]==typed)return true;
        build::FeatureValues values;
        if(!features(values)){build_object_text_[id].clear();build_object_applied_.reset();return true;}
        build_object_text_[id]=typed;
        send_feature(item.section,values);
        return true;
    }
    // Shape rows.
    for(const auto& row:shape_texts({})) {
        if(id!=row.id)continue;
        if(!commit)return false;
        if(element->HasAttribute("disabled") || build_applying_)return true;
        const auto typed=value_of(element);
        if(build_object_text_[id]==typed)return true;
        build::ObjectValues values;values.base=shown.base;
        build::ShapeUi& u=values.shape;
        const auto base=build::base_shape_from_name(shown.base).value_or(build::BaseShape::box);
        const bool box_like=base==build::BaseShape::box || base==build::BaseShape::cylinder || base==build::BaseShape::prism;
        const bool sphere=base==build::BaseShape::sphere;
        const char* slice_ids[2]{box_like ? "build-slice-begin" : sphere ? "build-dimple-begin" : "build-profile-begin",
                                 box_like ? "build-slice-end" : sphere ? "build-dimple-end" : "build-profile-end"};
        bool valid=true;
        const auto read=[&](const char* name,float& out){const auto parsed=number(value_of(get(name)));if(!parsed)valid=false;else out=*parsed;};
        read("build-cut-begin",u.cut_begin);read("build-cut-end",u.cut_end);read(slice_ids[0],u.slice_begin);read(slice_ids[1],u.slice_end);
        read("build-hollow",u.hollow);read("build-twist-begin",u.twist_begin);read("build-twist-end",u.twist_end);
        read("build-hole-x",u.hole_x);read("build-hole-y",u.hole_y);read("build-taper-x",u.taper_x);read("build-taper-y",u.taper_y);
        read("build-shear-x",u.shear_x);read("build-shear-y",u.shear_y);read("build-skew",u.skew);read("build-radius-offset",u.radius_offset);read("build-revolutions",u.revolutions);
        const auto hole=select_of(get("build-hollow-shape"));
        u.hole_shape=hole=="circle" ? 1 : hole=="square" ? 2 : hole=="triangle" ? 3 : 0;
        if(!valid){build_object_text_[id].clear();build_object_applied_.reset();return true;}
        build_object_text_[id]=typed;
        build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::shape;request.shape=build::ObjectSection::shape_values;request.values=values;request.field=id;
        build_object_(request);
        return true;
    }
    if(type!="change" || build_applying_)return false;
    // The Texture tab's checkboxes and selects. Mapping and Alpha mode also switch the rows shown (the generic handler).
    if(id=="build-fullbright") {
        const bool on=checked("build-fullbright");
        if(on==shown.fullbright.checked)return true;
        shown.fullbright.checked=on;build::SurfaceEdit edit;edit.fullbright=on;send_build_surface(edit);
        return true;
    }
    if(id=="build-hide-water") {
        const bool on=checked("build-hide-water");
        if(on==shown.hide_water.checked)return true;
        if(on) {
            // It takes the faces' texture away, so it asks first; the box stays unticked until the simulator agrees.
            get("build-hide-water")->RemoveAttribute("checked");
            confirm_action("Hide water","These faces will hide water and lose their texture. Hide water here?","Hide water",[this]{
                build::SurfaceEdit edit;edit.hide_water=true;send_build_surface(edit);
            });
            return true;
        }
        shown.hide_water.checked=false;build::SurfaceEdit edit;edit.hide_water=false;send_build_surface(edit);
        return true;
    }
    if(id=="build-align-planar") {
        // Ticking it lines the planar faces up at once, as the reference viewer does.
        if(checked("build-align-planar") && shown.planar_align_enabled){build::SurfaceEdit edit;edit.align_planar=true;edit.all_layers=checked("build-lock-repeat");send_build_surface(edit);}
        return true;
    }
    if(id=="build-bumpiness" || id=="build-shininess") {
        const bool bump=id=="build-bumpiness";
        auto& was=bump ? shown.bumpiness : shown.shininess;
        const auto chosen=select_of(element);
        if(chosen==was)return true;
        if(chosen=="texture") {
            // Use texture: the map is chosen in the texture picker; until one is, the select shows what the faces have.
            static_cast<Rml::ElementFormControlSelect*>(element)->SetValue(was);
            if(shown.materials_enabled)open_texture_picker(bump ? picker::Target::normal : picker::Target::specular);
            return true;
        }
        const auto index=bump ? choice_index(bump_choices,chosen) : choice_index(shiny_choices,chosen);
        if(!index)return true;
        was=chosen;build::SurfaceEdit edit;(bump ? edit.bump : edit.shiny)=*index;send_build_surface(edit);
        return true;
    }
    if(id=="build-mapping") {
        const auto chosen=select_of(element);
        if(chosen!=shown.mapping){shown.mapping=chosen;build::SurfaceEdit edit;edit.planar=chosen=="planar";send_build_surface(edit);}
        return false;
    }
    if(id=="build-alpha-mode") {
        const auto chosen=select_of(element);
        if(chosen!=shown.alpha_mode)if(const auto index=choice_index(alpha_choices,chosen)){shown.alpha_mode=chosen;build::SurfaceEdit edit;edit.alpha_mode=*index;send_build_surface(edit);}
        return false;
    }
    // Flags.
    struct Flag {const char* id;build::ObjectFlag flag;build::GeneralModel::Check build::ObjectModel::* member;};
    static constexpr Flag flags[]{{"build-locked",build::ObjectFlag::locked,&build::ObjectModel::locked},{"build-physical",build::ObjectFlag::physical,&build::ObjectModel::physical},
        {"build-temporary",build::ObjectFlag::temporary,&build::ObjectModel::temporary},{"build-phantom",build::ObjectFlag::phantom,&build::ObjectModel::phantom}};
    for(const auto& flag:flags) {
        if(id!=flag.id)continue;
        const bool on=checked(flag.id);
        auto& state=shown.*flag.member;
        if(on==state.checked)return true;
        state.checked=on;
        build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::flag;request.flag=flag.flag;request.on=on;
        build_object_(request);
        return true;
    }
    // Feature checkboxes and selects.
    build::FeatureValues values;
    const auto changed_feature=[&](build::FeatureSection section,bool differs)->bool {
        if(!differs)return true;
        if(!features(values)){build_object_applied_.reset();return true;}
        send_feature(section,values);
        return true;
    };
    if(id=="build-flexible") {const bool on=checked("build-flexible");if(on==shown.flexible.checked)return true;shown.flexible.checked=on;return changed_feature(build::FeatureSection::flexible,true);}
    if(id=="build-light") {const bool on=checked("build-light");if(on==shown.light.checked)return true;shown.light.checked=on;return changed_feature(build::FeatureSection::light,true);}
    if(id=="build-animesh") {const bool on=checked("build-animesh");if(on==shown.animesh.checked)return true;shown.animesh.checked=on;return changed_feature(build::FeatureSection::animesh,true);}
    if(id=="build-probe") {
        const bool on=checked("build-probe");
        if(on==shown.probe.checked)return true;
        if(on) {
            // Making a probe changes the object, so it asks first; the box stays unticked until the simulator agrees.
            get("build-probe")->RemoveAttribute("checked");
            confirm_action("Reflection probe","Making this a reflection probe makes it phantom and gives it a sphere shape. Make it a probe?","Make probe",[this]{
                build::FeatureValues probe;
                if(!build_object_ || !build_object_applied_)return;
                probe.probe=true;
                build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::feature;request.feature=build::FeatureSection::probe;request.features=probe;
                build_object_(request);
            });
            return true;
        }
        shown.probe.checked=false;
        return changed_feature(build::FeatureSection::probe,true);
    }
    if(id=="build-physics-shape") {const auto v=select_of(element);if(v==shown.physics_shape)return true;shown.physics_shape=v;return changed_feature(build::FeatureSection::physics,true);}
    if(id=="build-material") {
        const auto v=select_of(element);
        if(v==shown.material)return true;
        // "Light" only describes a fullbright material the simulator set; it is not a choice.
        if(v=="light") {static_cast<Rml::ElementFormControlSelect*>(element)->SetValue(shown.material);return true;}
        shown.material=v;return changed_feature(build::FeatureSection::material,true);
    }
    if(id=="build-probe-volume") {const auto v=select_of(element);if(v==shown.probe_volume)return true;shown.probe_volume=v;return changed_feature(build::FeatureSection::probe,true);}
    if(id=="build-probe-update") {const auto v=select_of(element);if(v==shown.probe_update)return true;shown.probe_update=v;return changed_feature(build::FeatureSection::probe,true);}
    // Shape type and sculpt controls.
    if(id=="build-shape") {
        const auto chosen=select_of(element);
        if(chosen==shown.base)return false;
        if(chosen=="mesh") {static_cast<Rml::ElementFormControlSelect*>(element)->SetValue(shown.base);return true;}
        shown.base=chosen;
        build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::shape;request.shape=build::ObjectSection::shape_type;request.values.base=chosen;
        build_object_(request);
        return false; // the generic handler switches the rows shown
    }
    if(id=="build-hollow-shape" || id=="build-sculpt-mirror" || id=="build-sculpt-invert" || id=="build-sculpt-stitch") {
        build::ObjectEditRequest request;request.kind=build::ObjectEditRequest::Kind::shape;
        request.values.base=shown.base;
        if(id=="build-hollow-shape") {
            // The hole shape is part of the shape rows: send them all, as typed.
            const auto hole=select_of(element);const int index=hole=="circle" ? 1 : hole=="square" ? 2 : hole=="triangle" ? 3 : 0;
            if(index==shown.shape.hole_shape)return true;
            shown.shape.hole_shape=index;
            request.shape=build::ObjectSection::shape_values;request.values.shape=shown.shape;request.field=id;
        } else {
            request.shape=build::ObjectSection::sculpt;
            request.values.sculpt_mirror=checked("build-sculpt-mirror");request.values.sculpt_invert=checked("build-sculpt-invert");
            request.values.sculpt_stitch=select_of(get("build-sculpt-stitch"));
            if(request.values.sculpt_mirror==shown.sculpt_mirror.checked && request.values.sculpt_invert==shown.sculpt_invert.checked && request.values.sculpt_stitch==shown.sculpt_stitch)return true;
            shown.sculpt_mirror.checked=request.values.sculpt_mirror;shown.sculpt_invert.checked=request.values.sculpt_invert;shown.sculpt_stitch=request.values.sculpt_stitch;
        }
        build_object_(request);
        return true;
    }
    return false;
}

}
