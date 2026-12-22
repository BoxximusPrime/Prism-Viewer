// The environment editor (ui/environment-editor.rml, doc/environment-ui.md): a sky, water or day cycle, shown live
// through environment::Control's edit layer while it is open. Its rows are built from environment_fields.h when the
// document binds; the day's keys are drawn by <prism-day-timeline>. Behaviour follows the previous viewer's fixed sky
// and water editors and its day cycle editor: their buttons, limits, permission rules and questions before changes go.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "ui_environment_editor.h"
#include "color_model.h"
#include "environment_fields.h"
#include "ui_color_picker.h"
#include "ui_day_timeline.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/StringUtilities.h>
#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

namespace prism {
namespace {
namespace env=environment;
namespace fields=environment::fields;
using Clock=std::chrono::steady_clock;
using Target=env::SharedChange::Target;
using FieldControl=fields::Control;
// The previous viewer's day editor: at most 20 keys a track, at least 2.6% of the day apart (0 and 1 are neighbours),
// on a 0.5% grid; the scrubber selects a key within 2.5% of it; a whole day plays in a minute.
constexpr int max_keys=20;
constexpr float key_gap=.026f,key_grid=.005f,key_slop=.02501f,play_seconds=60.f;
constexpr const char* track_names[]{"Water","Ground","Sky 2","Sky 3","Sky 4"};
constexpr const char* track_ids[]{"enve-track-water","enve-track-ground","enve-track-sky2","enve-track-sky3","enve-track-sky4"};
constexpr const char* pages[]{"atmosphere","light","clouds","water"}; // fields::Group order
constexpr const char* required[]{"enve-layout","enve-kind","enve-name","enve-load","enve-import","enve-day","enve-track-water","enve-track-ground",
    "enve-track-sky2","enve-track-sky3","enve-track-sky4","enve-track-clone","enve-track-load","enve-track-clear","enve-back","enve-play","enve-forward",
    "enve-time","enve-key-add","enve-key-load","enve-key-erase","enve-tabs","enve-pages","enve-page-atmosphere","enve-page-light","enve-page-clouds",
    "enve-page-water","enve-popup","enve-popup-search","enve-popup-list","enve-status","enve-footer","enve-save","enve-save-as","enve-use",
    "enve-apply-parcel","enve-apply-region","enve-close","enve-save-as-row","enve-save-as-name","enve-save-as-confirm","enve-save-as-cancel"};

// One field's controls, found again at each bind, and what they show.
struct Row {
    const fields::Field* field=nullptr;
    Rml::Element *row=nullptr,*label=nullptr,*button=nullptr,*fill=nullptr,*text=nullptr;
    std::array<Rml::Element*,2> sliders{},values{};
    UiColorSurface* pad=nullptr;
    fields::Values shown{};env::Uuid texture{};std::string label_text;
    bool known=false,enabled=true,enabled_known=false;
};

std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(Rml::String(text));}
void set_text(Rml::Element* e,const std::string& text) {if(!e)return;const auto rml=encode(text);if(e->GetInnerRML()!=rml)e->SetInnerRML(rml);}
void set_enabled(Rml::Element* e,bool on) {if(!e || e->HasAttribute("disabled")!=on)return;if(on)e->RemoveAttribute("disabled");else e->SetAttribute("disabled","");}
void set_attribute(Rml::Element* e,const char* name,const std::string& value) {if(e && e->GetAttribute<Rml::String>(name,"")!=value)e->SetAttribute(name,value);}
std::string value_of(Rml::Element* e) {auto* input=dynamic_cast<Rml::ElementFormControlInput*>(e);return input ? input->GetValue() : std::string();}
void set_value(Rml::Element* e,const std::string& value) {if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(e);input && input->GetValue()!=value)input->SetValue(value);}
std::string trim(std::string text) {
    const auto first=text.find_first_not_of(" \t\r\n");if(first==std::string::npos)return {};
    return text.substr(first,text.find_last_not_of(" \t\r\n")-first+1);
}
std::string lower(std::string text) {std::ranges::transform(text,text.begin(),[](unsigned char c){return char(std::tolower(c));});return text;}
std::optional<float> number(std::string text) {
    text=trim(std::move(text));float value=0;
    const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    if(error!=std::errc{} || end!=text.data()+text.size() || !std::isfinite(value))return std::nullopt;
    return value;
}
// A number for markup and slider values: fixed, without trailing zeros.
std::string plain(float value) {
    auto text=std::format("{:.6f}",value);
    while(text.back()=='0')text.pop_back();
    if(text.back()=='.')text.pop_back();
    return text=="-0" ? "0" : text;
}
float round_to(float value,float step) {return step>0 ? std::round(value/step)*step : value;}

// The day: distances wrap (0 and 1 are the same moment), positions sit on the grid.
float gap(float a,float b) {const float d=std::abs(a-b);return std::min(d,1.f-d);}
float snap(float position) {return std::clamp(std::round(std::clamp(position,0.f,1.f)/key_grid)*key_grid,0.f,1.f);}
float wrap(float position) {position=std::fmod(position,1.f);return position<0 ? position+1.f : position;}
// Where the scrubber may stand: on the grid, and never at 1, which is the next day's 0.
float stand(float position) {return std::min(snap(position),1.f-key_grid);}
template<class Day,class F> void with_track(Day& day,int track,F&& f) {if(track<=0)f(day.water);else f(day.skies[std::size_t(std::min(track,4)-1)]);}
std::vector<float> positions(const env::DayCycle& day,int track) {
    std::vector<float> out;with_track(day,track,[&](const auto& keys){for(const auto& key:keys)out.push_back(key.position);});return out;
}
// The key under the scrubber. Not round the end of the day: the scrubber would jump from one end to the other.
int nearest(const std::vector<float>& keys,float at,float within) {
    int found=-1;float best=within;
    for(std::size_t i=0;i<keys.size();++i)if(const float d=std::abs(keys[i]-at);d<best){best=d;found=int(i);}
    return found;
}
// Sorts a track again after a key moved or came in; the index the key at `position` has now.
template<class Keys> int sort_keys(Keys& keys,float position) {
    std::stable_sort(keys.begin(),keys.end(),[](const auto& a,const auto& b){return a.position<b.position;});
    for(std::size_t i=0;i<keys.size();++i)if(keys[i].position==position)return int(i);
    return -1;
}
// A blended sky or water as a value of its own: the textures it was fading to once past halfway, no blend left.
env::Sky settled(env::Sky sky) {if(sky.texture_blend>=.5f)sky.textures=sky.next;sky.next={};sky.texture_blend=0;sky.fading_probe_ambiance=0;return sky;}
env::Water settled(env::Water water) {if(water.texture_blend>=.5f)water.textures=water.next;water.next={};water.texture_blend=0;return water;}
// A sky made here (a WindLight file, a default) is saved with probe ambiance 0 (write_sky), so it shows with it too; a
// pre-PBR one read from settings does without in both.
env::Sky fresh(env::Sky sky) {
    if(!sky.reflection_probe_ambiance)if(const auto saved=env::read_sky(env::write_sky(sky,{})))sky.reflection_probe_ambiance=saved->reflection_probe_ambiance;
    return sky;
}
// The permissions settings carry themselves.
unsigned flags_of(const std::shared_ptr<const llsd::Value>& value) {return value ? env::settings_flags(*value) : 0u;}

// Logarithmic fields (cloud scroll) move as the old viewer's pad does: fine near 0, coarse toward the ends.
float to_slider(const fields::Field& f,float value) {
    if(!f.logarithmic)return value;
    const float top=std::log1p(std::max(std::abs(f.min),std::abs(f.max)));
    return std::copysign(std::log1p(std::abs(value))/top,value);
}
float from_slider(const fields::Field& f,float position) {
    if(!f.logarithmic)return position;
    const float top=std::log1p(std::max(std::abs(f.min),std::abs(f.max)));
    return std::copysign(std::expm1(std::abs(position)*top),position);
}
// Where a value sits across its pad, 0..1, and back.
float to_unit(const fields::Field& f,float value) {
    if(f.logarithmic)return (to_slider(f,value)+1.f)*.5f;
    return f.max>f.min ? (value-f.min)/(f.max-f.min) : .5f;
}
float from_unit(const fields::Field& f,float unit) {return f.logarithmic ? from_slider(f,unit*2.f-1.f) : f.min+unit*(f.max-f.min);}
// The marker: azimuth across and elevation down (up is overhead) for the sun and moon, x across and y up for a pad.
std::array<float,2> marker(const fields::Field& f,const fields::Values& v) {
    if(f.control==FieldControl::direction)return {v[0]/360.f,(90.f-v[1])/180.f};
    return {to_unit(f,v[0]),1.f-to_unit(f,v[1])};
}
// Pads: a soft cross marks zero. The sun and moon pad is sky above the horizon and ground below.
color::Rgb pad_shade(float u,float v) {
    const float centre=std::clamp(1.f-2.f*std::min(std::abs(u-.5f),std::abs(v-.5f)),0.f,1.f);
    const float g=.09f+.1f*std::pow(centre,12.f);
    return {g,g,g+.01f};
}
color::Rgb sky_shade(float,float v) {
    if(v<=.5f){const float t=v*2.f;return {.16f+.39f*t,.27f+.38f*t,.48f+.3f*t};}
    const float t=(v-.5f)*2.f;return {.14f-.08f*t,.13f-.08f*t,.12f-.07f*t};
}
// What the old viewer's pickers offer for each image besides None. The sun's and the moon's Blank is their Default.
struct KnownTexture {std::string_view field,name,id;};
constexpr KnownTexture known_textures[]{{"sun_image","Default","32bfbcea-24b1-fb9d-1ef9-48a28a63730f"},{"moon_image","Default","d07f6eed-b96a-47cd-b51d-400ad4a1c428"},
    {"cloud_image","Default","1dc1368f-e8fe-f02d-a08d-9d9f11c1af6b"},{"normal_map","Default","822ded49-9a6c-f61c-cb89-6df54f42cdf4"},{"normal_map","Blank","5b53359e-59dd-d8a2-04c3-9e65134da47a"}};
std::string texture_label(const env::Uuid& id) {
    if(id==env::Uuid{})return "None";
    const auto text=session::inventory_uuid(id);
    for(const auto& known:known_textures)if(text==known.id)return std::string(known.name);
    return text.substr(0,8);
}
unsigned rights_of(env::Control* control) {
    if(!control)return 0;
    return (control->can_save() ? 1u : 0u)|(control->can_change_parcel() ? 2u : 0u)|(control->can_change_region() ? 4u : 0u);
}

// A field's row: a slider and its number, a swatch, a texture button, or a pad with two sliders (sun and moon:
// azimuth and elevation). Ids are "enve-" and the field's id; data-field and data-axis lead events back to it.
std::string row_rml(const fields::Field& f) {
    const std::string field(f.id),id="enve-"+field;
    const auto slider=[&](const std::string& control,int axis,float min,float max,float step) {
        return std::format("<input id=\"{}\" class=\"enve-slider\" type=\"range\" min=\"{}\" max=\"{}\" step=\"{}\" value=\"{}\" data-field=\"{}\" data-axis=\"{}\" />",
                           control,plain(min),plain(max),plain(step),plain(min),field,axis);
    };
    const auto value=[&](const std::string& control,int axis,float min,float max,float step) {
        return std::format("<input id=\"{}-value\" class=\"enve-value\" type=\"text\" maxlength=\"12\" data-field=\"{}\" data-axis=\"{}\" data-step=\"{}\" data-min=\"{}\" data-max=\"{}\" />",
                           control,field,axis,plain(step),plain(min),plain(max));
    };
    std::string out=std::format("<div id=\"{0}-row\" class=\"enve-row\" data-field=\"{1}\"><span id=\"{0}-label\" class=\"enve-label\">{2}</span>",id,field,encode(f.label));
    switch(f.control) {
    case FieldControl::slider:
        out+=f.logarithmic ? slider(id,0,-1,1,.001f) : slider(id,0,f.min,f.max,f.step);
        out+=value(id,0,f.min,f.max,f.step);
        break;
    case FieldControl::color:
        out+=std::format("<button id=\"{0}\" class=\"enve-swatch\" data-field=\"{1}\"><div class=\"enve-swatch-fill\"></div></button><span id=\"{0}-value\" class=\"enve-rgb\"></span>",id,field);
        break;
    case FieldControl::texture:
        out+=std::format("<button id=\"{}\" class=\"enve-texture\" data-field=\"{}\">None</button>",id,field);
        break;
    case FieldControl::direction: case FieldControl::pad: {
        const bool direction=f.control==FieldControl::direction;
        out+=std::format("<prism-color-surface id=\"{}-pad\" class=\"enve-pad\" axis=\"xy\" data-field=\"{}\" />",id,field);
        out+="<div class=\"enve-axes\">";
        for(int axis=0;axis<2;++axis) {
            const auto control=id+(direction ? (axis ? "-elevation" : "-azimuth") : (axis ? "-y" : "-x"));
            const float min=direction && axis ? -90.f : f.min,max=direction && axis ? 90.f : f.max;
            out+=std::format("<div class=\"enve-axis-row\"><span class=\"enve-axis\">{}</span>",direction ? (axis ? "Elevation" : "Azimuth") : (axis ? "Y" : "X"));
            out+=f.logarithmic ? slider(control,axis,-1,1,.001f) : slider(control,axis,min,max,f.step);
            out+=value(control,axis,min,max,f.step)+"</div>";
        }
        out+="</div>";
        break;
    }
    }
    return out+"</div>";
}
// A page's rows, each run of a section under its heading.
std::string page_rml(std::span<const fields::Field> list,fields::Group group) {
    std::string out;std::string_view section;bool first=true;
    for(const auto& f:list) {
        if(f.group!=group)continue;
        if(first || f.section!=section){section=f.section;first=false;if(!section.empty())out+="<div class=\"enve-section\">"+encode(section)+"</div>";}
        out+=row_rml(f);
    }
    return out;
}

// Shows a row's value; touches only what changed. `source` is the slider being dragged, left where the person has it.
template<class T> void show_row(Row& row,const T& value,bool editable,const Rml::Element* focus,const Rml::Element* source) {
    const auto& f=*row.field;
    if(!row.enabled_known || row.enabled!=editable) {
        row.enabled=editable;row.enabled_known=true;
        for(auto* e:row.sliders)set_enabled(e,editable);
        for(auto* e:row.values)set_enabled(e,editable);
        set_enabled(row.button,editable);
        if(row.row)row.row->SetClass("enve-locked",!editable);
    }
    if constexpr(std::is_same_v<T,env::Sky>) {
        if(const std::string text(fields::label(f,value));text!=row.label_text){row.label_text=text;set_text(row.label,text);}
    }
    if(f.control==FieldControl::texture) {
        const auto id=fields::texture(f,value);
        if(row.known && id==row.texture)return;
        row.known=true;row.texture=id;set_text(row.button,texture_label(id));
        set_attribute(row.button,"title",id==env::Uuid{} ? std::string() : session::inventory_uuid(id));
        return;
    }
    const auto v=fields::get(f,value);
    if(row.known && v==row.shown)return;
    row.known=true;row.shown=v;
    if(f.control==FieldControl::color) {
        const float top=f.max>0 ? f.max : 1.f;
        const color::Rgb rgb{std::clamp(v[0]/top,0.f,1.f),std::clamp(v[1]/top,0.f,1.f),std::clamp(v[2]/top,0.f,1.f)};
        if(row.fill)row.fill->SetProperty("background-color",color::format_hex(rgb));
        set_text(row.text,fields::format(f,v[0])+"  "+fields::format(f,v[1])+"  "+fields::format(f,v[2]));
        return;
    }
    const int axes=f.control==FieldControl::slider ? 1 : 2;
    for(int axis=0;axis<axes;++axis) {
        const float shown=v[std::size_t(axis)];
        auto* slider=row.sliders[std::size_t(axis)];auto* text=row.values[std::size_t(axis)];
        if(slider && slider!=source)set_value(slider,plain(to_slider(f,shown)));
        if(text && text!=focus)set_value(text,fields::format(f,shown));
    }
    if(row.pad){const auto at=marker(f,v);row.pad->SetMarker(at[0],at[1]);}
}

// ---- Importing legacy WindLight files (environment-settings.md, section 7)
std::string utf8(const std::filesystem::path& path) {const auto text=path.u8string();return std::string(text.begin(),text.end());}
// Legacy file names are URL-escaped sky names ("A%2D12AM.xml" is "A-12AM").
std::string unescape(std::string_view text) {
    std::string out;
    for(std::size_t i=0;i<text.size();++i) {
        int byte=0;
        if(text[i]=='%' && i+2<text.size() && std::from_chars(text.data()+i+1,text.data()+i+3,byte,16).ptr==text.data()+i+3){out+=char(byte);i+=2;}
        else out+=text[i];
    }
    return out;
}
std::optional<llsd::Value> read_file(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary);if(!in)return std::nullopt;
    std::vector<std::uint8_t> bytes;bytes.assign(std::istreambuf_iterator<char>(in),std::istreambuf_iterator<char>());
    if(bytes.empty() || bytes.size()>(4u<<20))return std::nullopt;
    return env::decode_llsd(bytes);
}
struct Imported {std::optional<env::Settings> settings;std::string name,error,note;};
// A legacy sky, water or day, or a settings file of today (with a "type"). A legacy day is a list of [position, sky
// name]; as in the old viewer its skies are files in a skies folder beside its days folder, and its water the Default
// of the water folder there (else the water drawn now).
Imported read_windlight(const std::filesystem::path& path,const std::shared_ptr<const env::Water>& drawn_water) {
    Imported out;out.name=unescape(utf8(path.stem()));
    const auto value=read_file(path);
    if(!value){out.error="That file can't be read as environment settings.";return out;}
    if(const auto* map=std::get_if<llsd::Value::Map>(&value->data)) {
        if(map->contains("type")) {
            if(auto settings=env::read_settings(*value)){if(!settings->name.empty())out.name=settings->name;out.settings=std::move(settings);}
            else out.error="Those settings can't be read.";
            return out;
        }
        out.settings.emplace();
        if(map->contains("waterFogColor") || map->contains("normalMap") || map->contains("wave1Dir")) {
            if(auto water=env::read_legacy_water(*value))out.settings->water=std::make_shared<const env::Water>(std::move(*water));
        } else if(auto sky=env::read_legacy_sky(*value))out.settings->sky=std::make_shared<const env::Sky>(std::move(*sky));
        if(!out.settings->sky && !out.settings->water){out.settings.reset();out.error="That file holds no WindLight sky or water.";}
        return out;
    }
    const auto* entries=std::get_if<llsd::Value::Array>(&value->data);
    if(!entries){out.error="That file holds no WindLight settings.";return out;}
    const auto folder=path.parent_path();
    std::map<std::string,std::filesystem::path> files; // sky name, lower case -> its file; the first folder wins
    for(const auto& place:{folder.parent_path()/"skies",folder/"skies",folder}) {
        std::error_code error;
        for(std::filesystem::directory_iterator at(place,error),end;!error && at!=end;at.increment(error))
            if(lower(utf8(at->path().extension()))==".xml")files.emplace(lower(unescape(utf8(at->path().stem()))),at->path());
    }
    env::DayCycle day;day.name=out.name;
    std::map<std::string,std::shared_ptr<const env::Sky>> skies;int missing=0;
    for(std::size_t i=0;i<entries->size() && i<56;++i) {
        const auto* pair=std::get_if<llsd::Value::Array>(&(*entries)[i].data);
        if(!pair || pair->size()<2)continue;
        const auto* name=std::get_if<std::string>(&(*pair)[1].data);
        const auto* real=std::get_if<double>(&(*pair)[0].data);const auto* whole=std::get_if<std::int32_t>(&(*pair)[0].data);
        if(!name || (!real && !whole))continue;
        auto found=skies.find(*name);
        if(found==skies.end()) {
            std::shared_ptr<const env::Sky> sky;
            if(const auto file=files.find(lower(*name));file!=files.end())
                if(const auto read=read_file(file->second))if(auto legacy=env::read_legacy_sky(*read))sky=std::make_shared<const env::Sky>(std::move(*legacy));
            if(!sky)++missing;
            found=skies.emplace(*name,std::move(sky)).first;
        }
        if(found->second)day.skies[0].push_back({std::clamp(real ? float(*real) : float(*whole),0.f,1.f),found->second});
    }
    if(day.skies[0].empty()){out.error="This day's skies were not found: keep its days, skies and water folders together.";return out;}
    auto& keys=day.skies[0];
    std::stable_sort(keys.begin(),keys.end(),[](const auto& a,const auto& b){return a.position<b.position;});
    for(std::size_t i=1;i<keys.size();)if(keys[i].position==keys[i-1].position)keys.erase(keys.begin()+std::ptrdiff_t(i-1));else ++i;
    std::shared_ptr<const env::Water> water;
    for(const auto& place:{folder.parent_path()/"water",folder/"water"})
        if(const auto read=read_file(place/"Default.xml"))if(auto legacy=env::read_legacy_water(*read)){water=std::make_shared<const env::Water>(std::move(*legacy));break;}
    day.water.push_back({0.f,water ? water : drawn_water});
    if(missing)out.note=std::format("{} of this day's skies {} not found.",missing,missing==1 ? "was" : "were");
    out.settings.emplace();out.settings->day=std::make_shared<const env::DayCycle>(std::move(day));
    return out;
}
}

enum class EnvironmentEditor::Pick : std::uint8_t {
    none,
    load,     // settings items of the editor's kind: open one
    key,      // sky or water items: a key at the scrubber
    track,    // day items: one of its tracks into this one
    track_of, // the tracks of the day item just fetched
    clone,    // this day's other sky tracks
};

struct EnvironmentEditor::State {
    struct Choice {std::string label;int value=0;};
    struct Fetch {Pick mode=Pick::none;std::string asset,name;bool copy=true,transfer=true;};
    // The document. modify/copy/transfer are the item's permissions, or the land's day's; a library item is never saved to.
    bool open=false,loaded=false,dirty=false,modify=true,copy=true,transfer=true,library=false;
    std::uint64_t document=0; // counts documents: a save made for an earlier one leaves this one alone
    env::Kind kind=env::Kind::sky;
    std::string name;
    env::Sky sky;env::Water water;env::DayCycle day;
    // Drawn with a fixed sky or water, and filling an empty day: what was drawn when the editor opened.
    std::shared_ptr<const env::Sky> other_sky;std::shared_ptr<const env::Water> other_water;
    std::int32_t day_length=env::default_day_length,day_offset=env::default_day_offset;
    std::optional<env::Item> item;
    std::optional<Target> target; // the land's day is being edited: Apply commits there
    EnvironmentLand land;         // whose day it is, with target
    std::string pending;          // the item's asset, on its way
    // The day: the track and key being edited, the scrubber, playback.
    int track=1,key=-1;float time=0;
    bool playing=false;Clock::time_point play_start{};float play_from=0;
    std::optional<env::Sky> sampled_sky;std::optional<env::Water> sampled_water;float sampled_at=0; // at the scrubber, between keys
    std::shared_ptr<const env::DayCycle> preview_day;
    fields::Group page=fields::Group::atmosphere;
    // The list under a button, and what it fetched.
    Pick pick=Pick::none;std::string filter,popup_shown,pick_anchor;
    std::vector<env::Item> pick_items;std::vector<Choice> choices;std::vector<int> shown_choices;std::uint64_t items_revision=0;
    std::optional<Fetch> fetch;std::shared_ptr<const env::DayCycle> source_day;bool source_transfer=true; // source_day may be given away
    // Saving and applying.
    std::uint64_t ticket=0,ticket_document=0;std::string saving_name,sent_name;std::optional<Target> applying;
    // Every edit made, how many there were when the last save or apply went out, and how many of those went out: an
    // edit made while one is on its way is still unsaved when it lands.
    std::uint64_t edits=0,sent_edits=0,sends=0;
    bool saving_as=false;
    std::string message;int tone=0;
    unsigned rights=0;Clock::time_point rights_at{};
    // Bumps whenever what an open colour or texture picker writes into changes; their callbacks check it.
    std::uint64_t generation=0;bool color_open=false,texture_open=false,syncing=false,import=false;
    Rml::Element *source=nullptr,*discard=nullptr; // the slider being dragged; a number field left with Escape
    // Element caches, found again at every bind, and what they last showed.
    std::vector<Row> sky_rows,water_rows;
    UiDayTimeline* timeline=nullptr;
    unsigned footer=~0u,day_controls=~0u;
    std::vector<float> keys_shown;int key_shown=-2;std::string time_label;

    std::vector<float> keys() const {return positions(day,track);}
    // What the rows show: the fixed sky or water, the selected key, or the day at the scrubber.
    const env::Sky* shown_sky() const {
        if(!loaded)return nullptr;
        if(kind==env::Kind::sky)return &sky;
        if(kind!=env::Kind::day || track<1)return nullptr;
        const auto& keys=day.skies[std::size_t(track-1)];
        if(key>=0 && key<int(keys.size()))return keys[std::size_t(key)].value.get();
        return sampled_sky ? &*sampled_sky : nullptr;
    }
    const env::Water* shown_water() const {
        if(!loaded)return nullptr;
        if(kind==env::Kind::water)return &water;
        if(kind!=env::Kind::day || track!=0)return nullptr;
        if(key>=0 && key<int(day.water.size()))return day.water[std::size_t(key)].value.get();
        return sampled_water ? &*sampled_water : nullptr;
    }
    bool editable() const {return loaded && modify;}
    // A day's values change through its selected key, and not while it plays (the old viewer's rule).
    bool values_editable() const {return editable() && (kind!=env::Kind::day || (key>=0 && !playing));}
    bool manipulable() const {return open && editable() && kind==env::Kind::day && !playing;}
    void sent(std::uint64_t number) {ticket=number;ticket_document=document;sent_edits=edits;sent_name=name;++sends;}
    // A save or apply landed: nothing is unsaved, unless it was changed since it went out.
    void landed() {if(edits==sent_edits)dirty=false;}
    // What an open colour or texture picker tries. Once it puts back what it started with, the document is as clean as it
    // was then, unless something else was edited, or anything sent, in between.
    struct Trial {std::uint64_t opened=0,sends=0,own=0;bool dirty=false;};
    std::shared_ptr<Trial> trial() const {return std::make_shared<Trial>(Trial{edits,sends,0,dirty});}
    bool undone(const Trial& t) {if(t.dirty || t.sends!=sends || edits-t.opened!=t.own)return false;dirty=false;return true;}
    // Restrictions settings carry themselves are the document's (a land's day has no item to carry them).
    void limit(unsigned flags) {
        const bool save=!(flags&env::no_save_flag);
        copy=copy && save && !(flags&env::no_copy_flag);modify=modify && save && !(flags&env::no_modify_flag);transfer=transfer && save && !(flags&env::no_transfer_flag);
    }
};

EnvironmentEditor::State& EnvironmentEditor::state() {if(!state_)state_=std::make_shared<State>();return *state_;}
Rml::Element* EnvironmentEditor::element(const char* id) const {return document_ ? document_->GetElementById(id) : nullptr;}
bool EnvironmentEditor::is_open() const {return state_ && state_->open;}

bool EnvironmentEditor::bind(Rml::ElementDocument* document) {
    auto& s=state();
    document_=nullptr;window_=nullptr;s.sky_rows.clear();s.water_rows.clear();s.timeline=nullptr;s.source=nullptr;
    auto* window=document ? dynamic_cast<UiWindow*>(document->GetElementById("environment-editor")) : nullptr;
    if(!window)return false;
    for(const auto* id:required)if(!document->GetElementById(id))return false;
    document_=document;window_=window;
    for(std::size_t page=0;page<4;++page)
        element(("enve-page-"+std::string(pages[page])).c_str())->SetInnerRML(page_rml(page<3 ? fields::sky_fields() : fields::water_fields(),fields::Group(page)));
    const auto collect=[&](std::span<const fields::Field> list,std::vector<Row>& rows) {
        for(const auto& f:list) {
            const std::string id="enve-"+std::string(f.id);
            Row row;row.field=&f;row.row=element((id+"-row").c_str());
            if(!row.row)continue;
            const auto find=[&](const std::string& suffix){return row.row->GetElementById(id+suffix);};
            row.label=find("-label");
            switch(f.control) {
            case FieldControl::slider: row.sliders[0]=find("");row.values[0]=find("-value");break;
            case FieldControl::color: row.button=find("");row.fill=row.button ? row.button->GetFirstChild() : nullptr;row.text=find("-value");break;
            case FieldControl::texture: row.button=find("");break;
            case FieldControl::direction: case FieldControl::pad: {
                const bool direction=f.control==FieldControl::direction;
                for(std::size_t axis=0;axis<2;++axis) {
                    const std::string name=direction ? (axis ? "-elevation" : "-azimuth") : (axis ? "-y" : "-x");
                    row.sliders[axis]=find(name);row.values[axis]=find(name+"-value");
                }
                row.pad=dynamic_cast<UiColorSurface*>(find("-pad"));
                if(row.pad)row.pad->SetShade(direction ? sky_shade : pad_shade,direction ? 1 : 24,direction ? 16 : 24);
                break;
            }
            }
            rows.push_back(row);
        }
    };
    collect(fields::sky_fields(),s.sky_rows);collect(fields::water_fields(),s.water_rows);
    window_->AddEventListener("windowclose",this);
    for(const char* type:{"click","change","keydown"})window_->AddEventListener(type,this);
    element("enve-name")->AddEventListener("blur",this);
    for(auto* rows:{&s.sky_rows,&s.water_rows})for(auto& row:*rows)for(auto* value:row.values)if(value)value->AddEventListener("blur",this);
    s.timeline=dynamic_cast<UiDayTimeline*>(element("enve-timeline"));
    if(s.timeline)for(const char* type:{"keyselect","keymove","keycopy","keyadd","scrub"})s.timeline->AddEventListener(type,this);
    bind_number_fields(element("enve-pages"));
    // A reloaded document shows what the editor holds.
    s.footer=s.day_controls=~0u;s.keys_shown.clear();s.key_shown=-2;s.time_label.clear();s.popup_shown.clear();
    if(s.open)show();
    window_->SetOpen(s.open,false);
    return true;
}

// ---- Opening and closing

void EnvironmentEditor::replace(const std::string& what,std::function<void()> open) {
    auto& s=state();
    if(s.open && s.dirty && services_.confirm){services_.confirm("Unsaved changes","Open "+what+" and discard your changes to "+s.name+"?","Discard",std::move(open));return;}
    open();
}

void EnvironmentEditor::begin(env::Kind kind,std::string name) {
    auto& s=state();
    // What is drawn now goes with a fixed sky or water (the old viewer keeps it too); taken before the editor shows. Never a
    // script's: only what is edited itself may start from that (open_new).
    if(!s.open || !s.other_sky || !s.other_water) {
        const auto drawn=services_.control ? services_.control->own_picture() : env::Control::Picture{};
        s.other_sky=std::make_shared<const env::Sky>(drawn.sky ? settled(*drawn.sky) : env::default_sky());
        s.other_water=std::make_shared<const env::Water>(drawn.water ? settled(*drawn.water) : env::default_water());
    }
    ++s.generation;drop_color();close_popup();
    s.open=true;s.loaded=false;s.dirty=false;++s.document;
    s.kind=kind;s.name=std::move(name);s.sky=*s.other_sky;s.water=*s.other_water;s.day={};
    s.day_length=env::default_day_length;s.day_offset=env::default_day_offset;
    s.item.reset();s.target.reset();s.pending.clear();s.fetch.reset();s.source_day.reset();
    s.modify=s.copy=s.transfer=true;s.library=false;
    s.track=1;s.key=-1;s.time=0;s.playing=false;s.sampled_sky.reset();s.sampled_water.reset();s.preview_day.reset();
    s.saving_as=false;s.message.clear();s.tone=0;
    // A save still on its way belongs to the last document: this one can be saved and applied now.
    s.ticket=0;
    s.rights=rights_of(services_.control);s.rights_at=Clock::now();
    if(window_){window_->SetOpen(true);window_->Activate();}
}

void EnvironmentEditor::fill(const env::Settings& settings) {
    auto& s=state();
    if(settings.sky){s.kind=env::Kind::sky;s.sky=fresh(settled(*settings.sky));}
    else if(settings.water){s.kind=env::Kind::water;s.water=settled(*settings.water);}
    else if(settings.day){s.kind=env::Kind::day;s.day=*settings.day;}
    else return;
    s.loaded=true;
    if(s.kind==env::Kind::day)prepare_day();
}

void EnvironmentEditor::prepare_day() {
    auto& s=state();
    // As the old viewer: water and the ground track are never empty.
    if(s.day.water.empty())s.day.water.push_back({.5f,s.other_water});
    if(s.day.skies[0].empty())s.day.skies[0].push_back({.5f,s.other_sky});
    for(auto& track:s.day.skies)for(auto& key:track)if(key.value && !key.value->reflection_probe_ambiance)
        if(auto sky=fresh(*key.value);sky.reflection_probe_ambiance)key.value=std::make_shared<const env::Sky>(std::move(sky));
    if(auto* control=services_.control) {
        // A day used for me keeps the land's length and offset; the scrubber starts where the world is now.
        const auto shared=control->shared();
        const auto& environment=s.target==Target::region || !shared.parcel ? shared.region : shared.parcel;
        if(environment){if(environment->day_length>0)s.day_length=environment->day_length;if(environment->day_offset>=0)s.day_offset=environment->day_offset;}
        if(const auto& at=control->shown().day_position)s.time=stand(wrap(*at));
    }
    s.track=1;
    const auto keys=s.keys();s.key=nearest(keys,s.time,key_slop);if(s.key>=0)s.time=keys[std::size_t(s.key)];
    s.preview_day.reset();resample();
}

void EnvironmentEditor::open_item(const env::Item& item) {
    auto& s=state();
    // Already here, unless it could not be loaded: then asking again tries again.
    if(s.open && s.item && s.item->id==item.id && !s.target && (s.loaded || !s.pending.empty())){if(window_){window_->SetOpen(true);window_->Activate();}return;}
    replace(item.name,[this,item] {
        begin(item.kind,item.name);
        auto& s=state();
        s.item=item;s.modify=item.modify;s.copy=item.copy;s.transfer=item.transfer;s.library=item.library;
        if(item.asset.empty() || !services_.control || !services_.control->asset(item.asset,true)) {
            status("This item can't be opened right now.",-1);
            if(services_.control)services_.control->clear_edit(1);
        } else {s.pending=item.asset;status("Loading\xE2\x80\xA6");poll();}
        show();
    });
}

void EnvironmentEditor::open_new(env::Kind kind) {
    replace(kind==env::Kind::sky ? "a new sky" : kind==env::Kind::water ? "a new water" : "a new day",[this,kind] {
        auto* control=services_.control;
        const env::Shown none;const auto& shown=control ? control->shown() : none;
        env::Settings settings;
        if(kind==env::Kind::sky)settings.sky=std::make_shared<const env::Sky>(shown.sky ? settled(*shown.sky) : env::default_sky());
        else if(kind==env::Kind::water)settings.water=std::make_shared<const env::Water>(shown.water ? settled(*shown.water) : env::default_water());
        else if(control) {
            const auto shared=control->shared();
            if(const auto& environment=shared.parcel ? shared.parcel : shared.region)settings.day=std::make_shared<const env::DayCycle>(environment->day);
        }
        // With no day to start from, prepare_day makes one of the sky and water drawn now.
        if(kind==env::Kind::day && !settings.day)settings.day=std::make_shared<const env::DayCycle>();
        const auto flags=settings.day ? flags_of(settings.day->source) : 0u;
        begin(kind,kind==env::Kind::sky ? "New Sky" : kind==env::Kind::water ? "New Water" : "New Day");
        // A land's day that may not be copied or changed starts nothing new: the default day does, as in the old viewer.
        if(auto& s=state();(flags&(env::no_copy_flag|env::no_modify_flag|env::no_save_flag)) && control->asset(std::string(env::default_day_asset),true)) {
            s.pending=env::default_day_asset;status("Loading\xE2\x80\xA6");poll();show();
            return;
        }
        fill(settings);state().limit(flags);show();preview();
    });
}

void EnvironmentEditor::open_shared(Target target) {
    const bool parcel=target==Target::parcel;
    replace(parcel ? "the parcel's day" : "the region's day",[this,target,parcel] {
        // A parcel that uses the region's environment starts from the region's day.
        std::shared_ptr<const env::RegionEnvironment> environment;
        if(auto* control=services_.control){const auto shared=control->shared();environment=parcel && shared.parcel ? shared.parcel : shared.region;}
        begin(env::Kind::day,environment && !environment->day.name.empty() ? environment->day.name : parcel ? "Parcel day" : "Region day");
        state().target=target;state().land=services_.land ? services_.land() : EnvironmentLand{};
        env::Settings settings;settings.day=environment ? std::make_shared<const env::DayCycle>(environment->day) : std::make_shared<const env::DayCycle>();
        fill(settings);state().limit(flags_of(settings.day->source));
        show();preview();
        if(!state().editable())status("This day can't be modified.");
    });
}

bool EnvironmentEditor::open_value(const llsd::Value& value,std::string name) {
    auto settings=env::read_settings(value);
    if(!settings)return false;
    if(name.empty())name=settings->name.empty() ? "Settings" : settings->name;
    replace(name,[this,settings=std::move(*settings),name] {
        begin(settings.day ? env::Kind::day : settings.water ? env::Kind::water : env::Kind::sky,name);
        fill(settings);show();preview();
    });
    return true;
}

void EnvironmentEditor::request_close() {
    auto& s=state();
    if(!s.open){if(window_ && window_->IsOpen())window_->SetOpen(false);return;}
    if(!s.dirty || !services_.confirm){close();return;}
    // The window closed itself; it stays up until the question is answered.
    if(window_ && !window_->IsOpen())window_->SetOpen(true,false);
    services_.confirm("Unsaved changes","Close "+s.name+" and discard your changes?","Discard",[this]{close();});
}

void EnvironmentEditor::close() {
    auto& s=state();
    if(!s.open)return;
    ++s.generation;drop_color();close_popup();
    s.open=s.loaded=s.dirty=s.playing=s.saving_as=false;s.pending.clear();s.fetch.reset();s.source_day.reset();s.preview_day.reset();
    if(services_.control)services_.control->clear_edit(1);
    if(window_ && window_->IsOpen())window_->SetOpen(false);
}

void EnvironmentEditor::drop_color() {
    auto& s=state();
    // Called once the generation has moved on, so what the picker sends as it cancels lands nowhere.
    if(s.color_open && services_.colors && services_.colors->is_open()){s.color_open=false;services_.colors->cancel();}
    s.color_open=false;
    if(std::exchange(s.texture_open,false) && services_.close_texture)services_.close_texture();
}

// ---- Once a frame

void EnvironmentEditor::update() {
    if(!state_)return;
    auto& s=*state_;auto* control=services_.control;
    if(s.import){s.import=false;import();}
    if(s.ticket && control)if(auto r=control->take_result(s.ticket)) {
        const bool current=s.open && s.ticket_document==s.document;
        s.ticket=0;
        if(current)result(*r);else show_footer();
    }
    if(!s.open)return;
    if(!s.pending.empty() || s.fetch)poll();
    if(s.playing) {
        const float elapsed=std::chrono::duration<float>(Clock::now()-s.play_start).count();
        s.time=wrap(s.play_from+elapsed/play_seconds);
        preview();show_day();
        // The rows follow on the scrubber's grid, not every frame: each change lays out the whole interface.
        if(gap(s.time,s.sampled_at)>=key_grid){resample();show_rows();}
    }
    const auto now=Clock::now();
    if(now-s.rights_at>=std::chrono::milliseconds(500)) {
        s.rights_at=now;
        if(const auto rights=rights_of(control);rights!=s.rights){s.rights=rights;show_footer();}
        if(control && (s.pick==Pick::load || s.pick==Pick::key || s.pick==Pick::track) && control->items().revision!=s.items_revision)show_popup();
    }
}

void EnvironmentEditor::poll() {
    auto& s=state();auto* control=services_.control;
    if(!s.pending.empty()) {
        const auto* asset=control ? control->asset(s.pending) : nullptr;
        if(!asset || (!asset->pending && (asset->failed || !asset->settings))) {
            s.pending.clear();
            status(!asset ? std::string("This item can't be opened right now.") : "Could not load "+s.name+(asset->error.empty() ? std::string(".") : ": "+asset->error),-1);
            if(control)control->clear_edit(1);
            show();
        } else if(!asset->pending) {
            s.pending.clear();
            // Settings marked no-save can only be looked at, as in the old viewer; the rest is the item's to say.
            s.limit(flags_of(asset->value)&env::no_save_flag);
            fill(*asset->settings);
            status(s.editable() ? std::string() : std::string("This item can't be modified."));
            show();preview();
        }
    }
    if(s.fetch) {
        const auto* asset=control ? control->asset(s.fetch->asset) : nullptr;
        if(!asset || (!asset->pending && (asset->failed || !asset->settings))){status("Could not load "+s.fetch->name+".",-1);s.fetch.reset();}
        else if(!asset->pending) {
            const auto fetch=*s.fetch;const auto settings=*asset->settings;
            s.fetch.reset();status("");
            const auto go=[this,fetch,settings,document=s.document] {
                auto& s=state();
                if(!s.open || s.document!=document)return;
                fetched(fetch.mode,settings,fetch.copy && fetch.transfer);
            };
            // Settings that can't be copied or given away make the day no-transfer too, as the old viewer warns.
            if((!fetch.copy || !fetch.transfer) && s.transfer && services_.confirm)
                services_.confirm("No-transfer settings",fetch.name+" can't be given away: using it makes this day no-transfer too.","Continue",go);
            else go();
        }
    }
}

void EnvironmentEditor::result(const env::Control::Result& r) {
    auto& s=state();
    using Action=env::Control::Result::Action;
    if(r.action==Action::shared) {
        if(r.ok){status(s.applying==Target::parcel ? "Applied to the parcel." : "Applied to the region.",1);if(s.target)s.landed();}
        else status(r.error.empty() ? std::string("The environment was not changed.") : r.error,-1);
    } else if(!r.ok)status(r.error.empty() ? std::string(r.action==Action::create ? "The item was not made." : "The settings were not saved.") : r.error,-1);
    else if(r.action==Action::save) {
        // The item took the name and the new asset (unknown, Apply sends the values themselves).
        if(s.item){s.item->name=s.saving_name;s.item->asset=r.asset;s.item->transfer=s.item->transfer && s.transfer;}
        s.landed();status("Saved.",1);
    } else {
        // Save as: the editor goes on with the new item. A server's copy holds what its source held; its rights are the
        // listed ones, but what could not be given away still can't.
        env::Item made;made.modify=s.modify;made.copy=s.copy;made.transfer=s.transfer;
        const auto held=!s.modify && s.item ? s.item->asset : std::string();
        if(const auto* listed=services_.control ? services_.control->item(r.item) : nullptr)made=*listed;
        made.id=r.item;made.name=s.saving_name;made.kind=s.kind;made.library=false;made.transfer=made.transfer && s.transfer;
        made.asset=r.asset.empty() ? held : r.asset;
        s.item=made;s.modify=made.modify;s.copy=made.copy;s.transfer=made.transfer;s.library=false;
        if(s.name==s.sent_name)s.name=s.saving_name;
        s.landed();status("Saved as "+s.saving_name+".",1);
    }
    show();
}

// ---- Showing

void EnvironmentEditor::show() {
    if(!document_)return;
    auto& s=state();
    const bool day=s.kind==env::Kind::day,water=s.kind==env::Kind::water || (day && s.track==0);
    set_text(element("enve-kind"),day ? (s.target ? (*s.target==Target::parcel ? "Parcel day" : "Region day") : "Day") : s.kind==env::Kind::water ? "Water" : "Sky");
    auto* name=element("enve-name");
    if(document_->GetContext() && document_->GetContext()->GetFocusElement()!=name)set_value(name,s.name);
    element("enve-day")->SetClass("gone",!day || !s.loaded);
    element("enve-tabs")->SetClass("gone",water || !s.loaded);
    Rml::ElementList tabs;element("enve-tabs")->GetElementsByClassName(tabs,"enve-tab");
    for(auto* tab:tabs)tab->SetClass("selected",tab->GetAttribute<Rml::String>("data-page","")==pages[std::size_t(s.page)]);
    const std::string_view page=!s.loaded ? "" : water ? "water" : pages[std::size_t(s.page)];
    for(const char* each:pages)element(("enve-page-"+std::string(each)).c_str())->SetClass("gone",page!=each);
    // Editing the region's day, sky tracks 2-4 say where they start.
    std::shared_ptr<const env::RegionEnvironment> region;
    if(day && s.target==Target::region && services_.control)region=services_.control->shared().region;
    for(int track=2;track<=4;++track)set_attribute(element(track_ids[track]),"title",region ? std::format("From {} m",int(region->altitudes[std::size_t(track-2)])) : std::string());
    show_rows();show_day();show_footer();show_popup();status(s.message,s.tone);
}

void EnvironmentEditor::show_rows() {
    if(!document_)return;
    auto& s=state();
    const auto* sky=s.shown_sky();const auto* water=s.shown_water();
    const bool editable=s.values_editable();
    const auto* focus=document_->GetContext() ? document_->GetContext()->GetFocusElement() : nullptr;
    s.syncing=true;
    if(sky)for(auto& row:s.sky_rows)show_row(row,*sky,editable,focus,s.source);
    if(water)for(auto& row:s.water_rows)show_row(row,*water,editable,focus,s.source);
    s.syncing=false;
}

void EnvironmentEditor::show_day() {
    if(!document_)return;
    auto& s=state();
    if(s.kind!=env::Kind::day || !s.loaded)return;
    const auto keys=s.keys();const int count=int(keys.size());
    if(s.timeline) {
        if(keys!=s.keys_shown || s.key!=s.key_shown){s.keys_shown=keys;s.key_shown=s.key;s.timeline->SetKeys(keys,s.key);}
        // The timeline moves its line before it asks, so it is told even where the time stayed.
        s.timeline->SetTime(s.time);
    }
    // The scrubber as a share of the day and as time into a day of its length, as the old viewer labels it.
    const int seconds=int(std::lround(double(s.time)*double(s.day_length)));
    const auto label=std::format("{}% ({}:{:02})",int(std::lround(s.time*100.f)),seconds/3600,seconds/60%60);
    if(label!=s.time_label){s.time_label=label;set_text(element("enve-time"),label);}
    const bool manipulate=s.manipulable();
    bool other=false;for(int track=1;track<=4;++track)if(track!=s.track && !s.day.skies[std::size_t(track-1)].empty())other=true;
    bool room=count<max_keys;for(const float key:keys)if(gap(key,snap(s.time))<key_gap)room=false;
    // The old viewer's rules: clone from another sky track; water and the ground keep at least one key.
    const bool controls[]{manipulate && s.track>=1 && other,manipulate,manipulate && (s.track>=2 ? count>0 : count>1),manipulate && s.key<0 && room,
                          manipulate,manipulate && s.key>=0 && (s.track>=2 || count>1),count>0,s.playing};
    unsigned bits=unsigned(s.track)<<16;for(std::size_t i=0;i<std::size(controls);++i)if(controls[i])bits|=1u<<i;
    if(bits==s.day_controls)return;
    s.day_controls=bits;
    const char* ids[]{"enve-track-clone","enve-track-load","enve-track-clear","enve-key-add","enve-key-load","enve-key-erase"};
    for(std::size_t i=0;i<std::size(ids);++i)set_enabled(element(ids[i]),controls[i]);
    set_enabled(element("enve-back"),controls[6]);set_enabled(element("enve-forward"),controls[6]);
    set_text(element("enve-play"),s.playing ? "Pause" : "Play");
    for(int track=0;track<5;++track)element(track_ids[track])->SetClass("selected",track==s.track);
    if(s.timeline)s.timeline->SetEditable(manipulate);
}

void EnvironmentEditor::show_footer() {
    if(!document_)return;
    auto& s=state();
    const bool ready=s.open && s.loaded && !s.ticket,can_save=s.rights&1u;
    const bool parcel_shown=!s.target || *s.target==Target::parcel,region_shown=!s.target || *s.target==Target::region;
    // As the old viewer: a copy may be made of anything copyable, by the server when it can't be modified. A land's day
    // that can't be has no item to copy.
    const bool save_as=ready && can_save && s.copy && (s.modify || s.item);
    const bool controls[]{
        ready && s.item && !s.library && s.modify && can_save && s.dirty, // Save: the item, when it may be changed
        save_as,                                                          // Save as: a new item, when this may be copied
        s.open && s.loaded,                                               // Use for me
        ready && parcel_shown && (s.rights&2u),
        ready && region_shown && (s.rights&4u),
        s.open && s.editable(),                                           // the name
        s.open && !s.ticket,                                              // Load, Import
        parcel_shown,region_shown,
        s.saving_as && save_as};
    unsigned bits=0;for(std::size_t i=0;i<std::size(controls);++i)if(controls[i])bits|=1u<<i;
    if(bits==s.footer)return;
    s.footer=bits;
    const char* ids[]{"enve-save","enve-save-as","enve-use","enve-apply-parcel","enve-apply-region","enve-name","enve-load"};
    for(std::size_t i=0;i<std::size(ids);++i)set_enabled(element(ids[i]),controls[i]);
    set_enabled(element("enve-import"),controls[6]);set_enabled(element("enve-save-as-confirm"),controls[9]);
    element("enve-apply-parcel")->SetClass("gone",!parcel_shown);element("enve-apply-region")->SetClass("gone",!region_shown);
    element("enve-footer")->SetClass("gone",controls[9]);element("enve-save-as-row")->SetClass("gone",!controls[9]);
}

void EnvironmentEditor::status(std::string text,int tone) {
    auto& s=state();
    s.message=std::move(text);s.tone=tone;
    auto* e=element("enve-status");if(!e)return;
    set_text(e,s.message);e->SetClass("enve-good",tone>0);e->SetClass("enve-bad",tone<0);
}

// ---- The edit layer

void EnvironmentEditor::preview() {
    auto& s=state();auto* control=services_.control;
    if(!control || !s.open || !s.loaded)return;
    env::Layer layer;layer.name=s.name;layer.item=s.item ? s.item->id : std::string();layer.transition=0;
    layer.day_length=s.day_length;layer.day_offset=s.day_offset;
    switch(s.kind) {
    case env::Kind::sky: layer.sky=std::make_shared<const env::Sky>(s.sky);layer.water=s.other_water;break;
    case env::Kind::water: layer.sky=s.other_sky;layer.water=std::make_shared<const env::Water>(s.water);break;
    case env::Kind::day:
        // The track being edited shows wherever the camera is, as in the old viewer: it goes in as the ground track,
        // the others left out. The day stands at the scrubber, which playback moves.
        if(!s.preview_day) {
            auto day=std::make_shared<env::DayCycle>(s.day);
            int track=std::max(1,s.track);while(track>1 && day->skies[std::size_t(track-1)].empty())--track;
            if(track>1)day->skies[0]=day->skies[std::size_t(track-1)];
            for(std::size_t i=1;i<4;++i)day->skies[i].clear();
            s.preview_day=std::move(day);
        }
        layer.day=s.preview_day;layer.position=s.time;
        break;
    }
    control->set_edit(std::move(layer));
}

void EnvironmentEditor::changed() {
    auto& s=state();
    s.dirty=true;++s.edits;s.preview_day.reset();
    if(s.tone)status(""); // what failed, or was saved, before this
    resample();preview();show_rows();show_day();show_footer();
}

void EnvironmentEditor::resample() {
    auto& s=state();
    s.sampled_sky.reset();s.sampled_water.reset();s.sampled_at=s.time;
    if(s.kind!=env::Kind::day || !s.loaded)return;
    if(auto sky=env::sample_sky(s.day,s.time,std::max(1,s.track)))s.sampled_sky=settled(*sky);
    if(auto water=env::sample_water(s.day,s.time))s.sampled_water=settled(*water);
}

// ---- Field edits

bool EnvironmentEditor::edit(bool water,const std::function<void(env::Sky&)>& sky_edit,const std::function<void(env::Water&)>& water_edit) {
    auto& s=state();
    if(!s.values_editable())return false;
    if(s.kind==env::Kind::sky){if(water)return false;sky_edit(s.sky);}
    else if(s.kind==env::Kind::water){if(!water)return false;water_edit(s.water);}
    else if(water) {
        if(s.track!=0 || s.key<0 || s.key>=int(s.day.water.size()))return false;
        auto& key=s.day.water[std::size_t(s.key)];auto value=*key.value;water_edit(value);key.value=std::make_shared<const env::Water>(std::move(value));
    } else {
        if(s.track<1)return false;
        auto& keys=s.day.skies[std::size_t(s.track-1)];
        if(s.key<0 || s.key>=int(keys.size()))return false;
        // Keys that shared one frame in the asset part here: only this one changes.
        auto& key=keys[std::size_t(s.key)];auto value=*key.value;sky_edit(value);key.value=std::make_shared<const env::Sky>(std::move(value));
    }
    changed();
    return true;
}

void EnvironmentEditor::set_values(const fields::Field& f,const fields::Values& values) {
    // A value that lands where it is (a slider dragged over its own value, a field committed unchanged) is no edit.
    auto& s=state();
    if(f.group==fields::Group::water){if(const auto* now=s.shown_water()){auto next=*now;fields::set(f,next,values);if(fields::get(f,next)==fields::get(f,*now))return;}}
    else if(const auto* now=s.shown_sky()){auto next=*now;fields::set(f,next,values);if(fields::get(f,next)==fields::get(f,*now))return;}
    edit(f.group==fields::Group::water,[&](env::Sky& sky){fields::set(f,sky,values);},[&](env::Water& water){fields::set(f,water,values);});
}

void EnvironmentEditor::set_axis(const fields::Field& f,int axis,float value) {
    auto& s=state();
    const bool water=f.group==fields::Group::water;
    const auto* sky=s.shown_sky();const auto* water_value=s.shown_water();
    if(water ? !water_value : !sky)return;
    auto values=water ? fields::get(f,*water_value) : fields::get(f,*sky);
    values[std::size_t(std::clamp(axis,0,2))]=value;
    set_values(f,values);
}

void EnvironmentEditor::commit_value(Rml::Element* field) {
    auto& s=state();
    const auto* f=fields::find(field->GetAttribute<Rml::String>("data-field",""));
    if(const auto value=number(value_of(field));f && value)set_axis(*f,field->GetAttribute<int>("data-axis",0),*value);
    // Whatever was typed, the field shows the value as it is now once it lets go.
    for(auto* rows:{&s.sky_rows,&s.water_rows})for(auto& row:*rows)if(row.values[0]==field || row.values[1]==field)row.known=false;
    show_rows();
}

void EnvironmentEditor::pick_color(const fields::Field& f) {
    auto& s=state();auto* picker=services_.colors;
    if(!picker || !s.values_editable())return;
    const bool water=f.group==fields::Group::water;
    const auto* sky=s.shown_sky();const auto* water_value=s.shown_water();
    if(water ? !water_value : !sky)return;
    // The picker edits each channel as a share of the brightest it may be (ambient and sun up to 3, blue up to 2).
    const auto before=water ? fields::get(f,*water_value) : fields::get(f,*sky);
    const float top=f.max>0 ? f.max : 1.f;
    if(picker->is_open())picker->cancel();
    ColorPickerRequest request;
    request.title=f.label=="Color" ? std::string(f.section)+" Color" : std::string(f.label);
    request.initial={std::clamp(before[0]/top,0.f,1.f),std::clamp(before[1]/top,0.f,1.f),std::clamp(before[2]/top,0.f,1.f)};
    const std::weak_ptr<State> weak=state_;const auto generation=s.generation;const auto trial=s.trial();
    request.changed=[this,weak,generation,trial,field=&f,top](const color::Rgb& rgb) {
        const auto locked=weak.lock();if(!locked || locked->generation!=generation)return;
        const auto edits=locked->edits;set_values(*field,{rgb.r*top,rgb.g*top,rgb.b*top});trial->own+=locked->edits-edits;
    };
    // Every colour chosen has been shown already: OK has nothing left to change.
    request.accepted=[weak,generation](const color::Rgb&) {
        if(const auto locked=weak.lock();locked && locked->generation==generation)locked->color_open=false;
    };
    // The picker has sent back the colour it started with, held to what it can show: the stored one goes back as it was
    // (blue may be brighter than the picker goes).
    request.cancelled=[this,weak,generation,trial,field=&f,water,before] {
        const auto locked=weak.lock();if(!locked || locked->generation!=generation)return;
        locked->color_open=false;
        const auto edits=locked->edits;
        const auto* sky=locked->shown_sky();const auto* now=locked->shown_water();
        if(water ? now && fields::get(*field,*now)!=before : sky && fields::get(*field,*sky)!=before)
            edit(water,[&](env::Sky& value) {
                if(field->id=="blue_horizon")value.blue_horizon=before;else if(field->id=="blue_density")value.blue_density=before;else fields::set(*field,value,before);
            },[&](env::Water& value){fields::set(*field,value,before);});
        trial->own+=locked->edits-edits;
        if(locked->undone(*trial))show_footer();
    };
    s.color_open=true;
    picker->open(std::move(request));
}

void EnvironmentEditor::pick_texture(const fields::Field& f) {
    auto& s=state();
    if(!services_.pick_texture || !s.values_editable())return;
    const bool water=f.group==fields::Group::water;
    const auto* sky=s.shown_sky();const auto* water_value=s.shown_water();
    if(water ? !water_value : !sky)return;
    const auto current=water ? fields::texture(f,*water_value) : fields::texture(f,*sky);
    std::vector<std::pair<std::string,session::Uuid>> quick;
    for(const auto& known:known_textures)if(f.id==known.field)if(const auto id=session::parse_uuid(known.id))quick.emplace_back(known.name,*id);
    const std::weak_ptr<State> weak=state_;const auto generation=s.generation;const auto trial=s.trial();
    s.texture_open=true;
    services_.pick_texture(f.label=="Image" ? std::string(f.section)+" Image" : std::string(f.label),current,[this,weak,generation,trial,current,field=&f,water](const env::Uuid& id) {
        const auto locked=weak.lock();if(!locked || locked->generation!=generation)return;
        // The picker sends each texture it shows, and the first again on Revert and Cancel.
        const auto* sky=locked->shown_sky();const auto* now=locked->shown_water();
        if(water ? now && fields::texture(*field,*now)==id : sky && fields::texture(*field,*sky)==id)return;
        const auto edits=locked->edits;
        edit(water,[&](env::Sky& value){fields::set_texture(*field,value,id);},[&](env::Water& value){fields::set_texture(*field,value,id);});
        trial->own+=locked->edits-edits;
        if(id==current && locked->undone(*trial))show_footer();
    },std::move(quick));
}

// ---- The day

void EnvironmentEditor::select_track(int track) {
    auto& s=state();
    if(s.kind!=env::Kind::day || !s.loaded || track<0 || track>4 || track==s.track)return;
    ++s.generation;drop_color();close_popup();
    s.track=track;if(s.tone<0)status("");
    const auto keys=s.keys();
    s.key=s.playing ? -1 : nearest(keys,s.time,key_slop);
    if(s.key>=0)s.time=keys[std::size_t(s.key)];
    s.preview_day.reset();resample();preview();show();
}

void EnvironmentEditor::select_key(int index) {
    auto& s=state();
    if(s.kind!=env::Kind::day || !s.loaded)return;
    play(false);if(s.tone<0)status("");
    const auto keys=s.keys();
    if(index<0 || index>=int(keys.size()))index=-1;
    if(index!=s.key){++s.generation;drop_color();s.key=index;}
    if(index>=0)s.time=keys[std::size_t(index)];
    resample();preview();show_rows();show_day();show_footer();
}

void EnvironmentEditor::scrub(float position,bool step) {
    auto& s=state();
    if(s.kind!=env::Kind::day || !s.loaded)return;
    play(false);if(s.tone<0)status("");
    // Passing a key selects it and the scrubber stops on it; between keys the rows show the day there, locked. An arrow
    // key stops only on a key it reaches, and always leaves the one it was on.
    s.time=stand(position);
    const auto keys=s.keys();int key=nearest(keys,s.time,step ? key_grid*.51f : key_slop);
    if(step && key==s.key)key=-1;
    if(key!=s.key){++s.generation;drop_color();s.key=key;}
    if(key>=0)s.time=keys[std::size_t(key)];
    resample();preview();show_rows();show_day();show_footer();
}

void EnvironmentEditor::move_key(int index,float position,bool final) {
    auto& s=state();
    const auto keys=s.keys();
    if(!s.manipulable() || index<0 || index>=int(keys.size())){s.keys_shown.clear();show_day();return;}
    position=snap(position);
    bool clash=false;
    for(std::size_t i=0;i<keys.size();++i)if(int(i)!=index && gap(keys[i],position)<key_gap)clash=true;
    // Too close to another key: it stays where it was (on release the marker goes back there).
    if(clash || position==keys[std::size_t(index)]){if(final){s.keys_shown.clear();show_day();}return;}
    with_track(s.day,s.track,[&](auto& track){track[std::size_t(index)].position=position;s.key=sort_keys(track,position);});
    s.time=position;
    changed();
}

void EnvironmentEditor::copy_key(int index,float position) {
    auto& s=state();
    const auto keys=s.keys();
    if(!s.manipulable() || index<0 || index>=int(keys.size()))return;
    position=snap(position);
    if(position==snap(keys[std::size_t(index)]))return; // dropped where it came from
    if(int(keys.size())>=max_keys){status("A track holds at most 20 keys.",-1);return;}
    for(const float key:keys)if(gap(key,position)<key_gap){status("Keys must be at least 2.6% of the day apart.",-1);s.keys_shown.clear();show_day();return;}
    with_track(s.day,s.track,[&](auto& track){auto copy=track[std::size_t(index)];copy.position=position;track.push_back(std::move(copy));s.key=sort_keys(track,position);});
    ++s.generation;drop_color();s.time=position;
    changed();
}

void EnvironmentEditor::add_key(std::optional<float> at) {
    auto& s=state();
    if(!s.manipulable())return;
    const float position=snap(at.value_or(s.time));
    const auto keys=s.keys();
    if(int(keys.size())>=max_keys){status("A track holds at most 20 keys.",-1);return;}
    for(const float key:keys)if(gap(key,position)<key_gap){status("Keys must be at least 2.6% of the day apart.",-1);return;}
    // A copy of what the day shows there, as the old viewer adds a key.
    if(s.track==0) {
        const auto water=env::sample_water(s.day,position);
        s.day.water.push_back({position,std::make_shared<const env::Water>(water ? settled(*water) : *s.other_water)});
        s.key=sort_keys(s.day.water,position);
    } else {
        const auto sky=env::sample_sky(s.day,position,s.track);
        auto& track=s.day.skies[std::size_t(s.track-1)];
        track.push_back({position,std::make_shared<const env::Sky>(fresh(sky ? settled(*sky) : *s.other_sky))});
        s.key=sort_keys(track,position);
    }
    ++s.generation;drop_color();s.time=position;
    changed();
}

void EnvironmentEditor::erase_key() {
    auto& s=state();
    const auto keys=s.keys();
    if(!s.manipulable() || s.key<0 || s.key>=int(keys.size()) || (s.track<=1 && keys.size()<=1))return;
    with_track(s.day,s.track,[&](auto& track){track.erase(track.begin()+s.key);});
    ++s.generation;drop_color();s.key=-1;
    changed();
}

void EnvironmentEditor::step_key(int direction) {
    auto& s=state();
    const auto keys=s.keys();
    if(keys.empty())return;
    // The next key after the scrubber, or the one before, round the end of the day.
    int index=-1;
    if(direction>0){for(std::size_t i=0;i<keys.size();++i)if(keys[i]>s.time+key_grid/2){index=int(i);break;}if(index<0)index=0;}
    else {for(std::size_t i=keys.size();i-->0;)if(keys[i]<s.time-key_grid/2){index=int(i);break;}if(index<0)index=int(keys.size())-1;}
    select_key(index);
}

void EnvironmentEditor::play(bool on) {
    auto& s=state();
    if(on==s.playing || (on && (s.kind!=env::Kind::day || !s.loaded)))return;
    if(on){++s.generation;drop_color();close_popup();s.key=-1;s.play_start=Clock::now();s.play_from=s.time;}
    else s.time=stand(s.time);
    s.playing=on;if(on && s.tone<0)status("");
    resample();preview();show_rows();show_day();show_footer();
}

void EnvironmentEditor::clear_track() {
    auto& s=state();
    if(!s.manipulable())return;
    // Water and the ground track keep their first key: they may never be empty.
    with_track(s.day,s.track,[&](auto& track){if(s.track>=2)track.clear();else if(track.size()>1)track.resize(1);});
    ++s.generation;drop_color();
    const auto keys=s.keys();s.key=nearest(keys,s.time,key_slop);if(s.key>=0)s.time=keys[std::size_t(s.key)];
    changed();
}

void EnvironmentEditor::copy_track(const env::DayCycle& from,int track,bool transfer) {
    auto& s=state();
    if(!s.manipulable())return;
    if((track==0)!=(s.track==0)){status(s.track==0 ? "The water track takes only water." : "A sky track takes only skies.",-1);return;}
    if(track==0){if(from.water.empty())return;s.day.water=from.water;}
    else {const auto keys=from.skies[std::size_t(track-1)];if(keys.empty())return;s.day.skies[std::size_t(s.track-1)]=keys;}
    if(!transfer)s.transfer=false;
    ++s.generation;drop_color();
    const auto keys=s.keys();s.key=nearest(keys,s.time,key_slop);if(s.key>=0)s.time=keys[std::size_t(s.key)];
    changed();
}

void EnvironmentEditor::insert_key(const env::Settings& settings,bool transfer) {
    auto& s=state();
    if(!s.manipulable())return;
    if(s.track==0 ? !settings.water : !settings.sky){status(s.track==0 ? "The water track takes only water." : "A sky track takes only skies.",-1);return;}
    // As the old viewer: a key near the scrubber takes the settings, else a new key goes there.
    const auto keys=s.keys();
    int index=-1;float best=key_gap;for(std::size_t i=0;i<keys.size();++i)if(const float d=gap(keys[i],s.time);d<best){best=d;index=int(i);}
    if(index<0 && int(keys.size())>=max_keys){status("A track holds at most 20 keys.",-1);return;}
    const float at=index>=0 ? keys[std::size_t(index)] : snap(s.time);
    if(s.track==0) {
        auto value=std::make_shared<const env::Water>(settled(*settings.water));
        if(index>=0)s.day.water[std::size_t(index)].value=std::move(value);else {s.day.water.push_back({at,std::move(value)});index=sort_keys(s.day.water,at);}
    } else {
        auto& track=s.day.skies[std::size_t(s.track-1)];auto value=std::make_shared<const env::Sky>(fresh(settled(*settings.sky)));
        if(index>=0)track[std::size_t(index)].value=std::move(value);else {track.push_back({at,std::move(value)});index=sort_keys(track,at);}
    }
    if(!transfer)s.transfer=false;
    ++s.generation;drop_color();s.key=index;s.time=at;
    changed();
}

// ---- The list under Load and the day's load and clone buttons

void EnvironmentEditor::open_popup(Pick pick,Rml::Element* anchor) {
    auto& s=state();
    s.pick=pick;s.filter.clear();s.popup_shown.clear();s.pick_anchor=anchor ? anchor->GetId() : std::string();
    set_value(element("enve-popup-search"),"");
    auto* popup=element("enve-popup");auto* layout=element("enve-layout");
    // Under the button that opened it, kept inside the editor (the list is at most 260dp wide and 300dp high).
    if(anchor && popup && layout) {
        const float dp=Rml::ElementUtilities::GetDensityIndependentPixelRatio(layout);
        const auto at=anchor->GetAbsoluteOffset(Rml::BoxArea::Border)-layout->GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto size=layout->GetBox().GetSize(Rml::BoxArea::Border);
        const float top=std::min(at.y+anchor->GetBox().GetSize(Rml::BoxArea::Border).y+4.f,std::max(0.f,size.y-300.f*dp));
        const float left=std::clamp(at.x,0.f,std::max(0.f,size.x-260.f*dp));
        popup->SetProperty("top",std::format("{}px",int(top)));popup->SetProperty("left",std::format("{}px",int(left)));
    }
    show_popup();
    if(auto* search=element("enve-popup-search");search && !search->IsClassSet("gone"))search->Focus();
}

void EnvironmentEditor::close_popup() {
    auto& s=state();
    if(s.pick==Pick::none)return;
    s.pick=Pick::none;s.popup_shown.clear();
    if(auto* popup=element("enve-popup"))popup->SetClass("gone",true);
}

void EnvironmentEditor::show_popup() {
    auto* popup=element("enve-popup");if(!popup)return;
    auto& s=state();
    if(s.pick==Pick::none || !s.open){popup->SetClass("gone",true);return;}
    popup->SetClass("gone",false);
    std::string html,note;bool search=false;
    s.shown_choices.clear();
    const auto row=[&](int index,const std::string& label,std::string_view tag,bool selected) {
        s.shown_choices.push_back(index);
        html+=std::format("<button class=\"flat enve-pick{}\" data-index=\"{}\"><span class=\"enve-pick-name\">{}</span>{}</button>",selected ? " selected" : "",index,encode(label),
                          tag.empty() ? std::string() : "<span class=\"enve-pick-note\">"+encode(tag)+"</span>");
    };
    if(s.pick==Pick::load || s.pick==Pick::key || s.pick==Pick::track) {
        const auto kind=s.pick==Pick::load ? s.kind : s.pick==Pick::track ? env::Kind::day : s.track==0 ? env::Kind::water : env::Kind::sky;
        s.pick_items.clear();bool complete=false;
        if(auto* control=services_.control) {
            const auto& list=control->items();complete=list.complete;s.items_revision=list.revision;
            for(const auto& item:list.items)if(item.kind==kind && !item.asset.empty())s.pick_items.push_back(item);
        }
        // Long lists get a search field and show at most 100 rows (the whole HUD lays out again with every change).
        search=s.pick_items.size()>12;
        const auto filter=lower(s.filter);
        for(std::size_t i=0;i<s.pick_items.size() && s.shown_choices.size()<100;++i) {
            const auto& item=s.pick_items[i];
            if(!filter.empty() && lower(item.name).find(filter)==std::string::npos)continue;
            row(int(i),item.name,item.library ? "Library" : "",s.pick==Pick::load && s.item && s.item->id==item.id);
        }
        if(s.pick_items.empty())note=complete ? "None in your inventory" : "Your inventory isn't loaded";
        else if(s.shown_choices.empty())note="Nothing matches";
    } else {
        for(std::size_t i=0;i<s.choices.size();++i)row(int(i),s.choices[i].label,"",false);
        if(s.choices.empty())note="No other sky track has keys";
    }
    if(!note.empty())html="<div class=\"enve-popup-note\">"+encode(note)+"</div>"+html;
    element("enve-popup-search")->SetClass("gone",!search);
    if(html!=s.popup_shown){s.popup_shown=html;element("enve-popup-list")->SetInnerRML(html);}
}

void EnvironmentEditor::choose(int index) {
    auto& s=state();
    const auto pick=s.pick;
    if(pick==Pick::load || pick==Pick::key || pick==Pick::track) {
        if(index<0 || index>=int(s.pick_items.size()))return;
        const auto item=s.pick_items[std::size_t(index)];
        close_popup();
        if(pick==Pick::load){open_item(item);return;}
        if(!services_.control || !services_.control->asset(item.asset,true)){status("That item can't be loaded right now.",-1);return;}
        s.fetch=State::Fetch{pick,item.asset,item.name,item.copy,item.transfer};
        status("Loading "+item.name+"\xE2\x80\xA6");
        poll();
        return;
    }
    if(index<0 || index>=int(s.choices.size()))return;
    const int track=s.choices[std::size_t(index)].value;
    close_popup();
    if(pick==Pick::clone)copy_track(s.day,track);
    else if(pick==Pick::track_of && s.source_day)copy_track(*s.source_day,track,s.source_transfer);
}

void EnvironmentEditor::fetched(Pick mode,const env::Settings& settings,bool transfer) {
    auto& s=state();
    if(mode==Pick::key){insert_key(settings,transfer);return;}
    if(!settings.day){status("That item holds no day.",-1);return;}
    if(s.track==0){copy_track(*settings.day,0,transfer);return;}
    // A sky track comes from one of the day's sky tracks: asked when it has more than one.
    s.source_day=settings.day;s.source_transfer=transfer;s.choices.clear();
    for(int track=1;track<=4;++track)if(!settings.day->skies[std::size_t(track-1)].empty())s.choices.push_back({track_names[track],track});
    if(s.choices.empty()){status("That day has no sky keys.",-1);return;}
    if(s.choices.size()==1){copy_track(*settings.day,s.choices.front().value,transfer);return;}
    open_popup(Pick::track_of,element("enve-track-load"));
}

// ---- Name, saving and applying

void EnvironmentEditor::commit_name() {
    auto& s=state();auto* field=element("enve-name");
    if(!s.open || !field)return;
    auto name=trim(value_of(field));
    if(name.empty() || !s.editable()){set_value(field,s.name);return;}
    if(name==s.name)return;
    s.name=std::move(name);s.dirty=true;++s.edits;if(s.tone)status("");
    preview();show_footer();
}

void EnvironmentEditor::show_save_as(bool on) {
    auto& s=state();
    s.saving_as=on;
    // As the old viewer: a copy of an item is offered as "(new)".
    if(on)set_value(element("enve-save-as-name"),s.item && s.name==s.item->name ? s.name+" (new)" : s.name);
    show_footer();
    if(on)if(auto* field=element("enve-save-as-name"))field->Focus();
}

void EnvironmentEditor::save() {
    auto& s=state();auto* control=services_.control;
    if(!control || !s.item || s.ticket || !s.loaded)return;
    // The item takes the settings' name, as in the old viewer.
    const auto ticket=control->save(s.item->id,settings_value(s.name),s.name);
    if(!ticket){status("This item can't be saved right now.",-1);return;}
    s.sent(ticket);s.saving_name=s.name;
    status("Saving\xE2\x80\xA6");show_footer();
}

void EnvironmentEditor::save_as() {
    auto& s=state();auto* control=services_.control;
    if(!control || s.ticket || !s.loaded || !s.copy)return;
    auto name=trim(value_of(element("enve-save-as-name")));
    if(name.empty())name="Unnamed";
    // As the old viewer: what can't be modified is copied by the server, so it stays its creator's, with their
    // permissions; anything else becomes a new item beside the one it came from, with its next-owner permissions.
    if(!s.modify && !s.item)return;
    const auto ticket=s.modify ? control->create(s.kind,name,{},settings_value(name),s.item ? s.item->id : std::string()) : control->copy(s.item->id,name);
    if(!ticket){status("A new item can't be made right now.",-1);return;}
    s.sent(ticket);s.saving_name=name;s.saving_as=false;
    status("Saving\xE2\x80\xA6");show_footer();
}

void EnvironmentEditor::use() {
    auto& s=state();auto* control=services_.control;
    if(!control || !s.loaded)return;
    // The local layer, under the edit layer while the editor stays open; it stays when the editor closes.
    env::Layer layer;layer.name=s.name;layer.item=s.item && !s.dirty ? s.item->id : std::string();layer.transition=0;
    layer.day_length=s.day_length;layer.day_offset=s.day_offset;
    switch(s.kind) {
    case env::Kind::sky: layer.sky=std::make_shared<const env::Sky>(s.sky);layer.water=s.other_water;break;
    case env::Kind::water: layer.sky=s.other_sky;layer.water=std::make_shared<const env::Water>(s.water);break;
    case env::Kind::day: layer.day=std::make_shared<const env::DayCycle>(s.day);break;
    }
    control->set_local(std::move(layer));
    status("In use for you.",1);
}

void EnvironmentEditor::apply(Target target) {
    auto& s=state();
    if(!services_.control || !s.loaded || s.ticket)return;
    const bool parcel=target==Target::parcel;
    // For the land it is asked on, and a land's own day for that land: never for one the agent has gone to since.
    const auto here=[this]{return services_.land ? services_.land() : EnvironmentLand{};};
    const auto at=s.target ? s.land : here();
    const auto left=[this,at,here,parcel] {
        if(at.holds(!parcel,here()))return false;
        status(parcel ? "You left the parcel." : "You left the region.",-1);return true;
    };
    if(left())return;
    // Asked as the inventory's Apply to Parcel and Apply to Region ask: everyone there sees it.
    auto go=[this,target,at,left,document=s.document] {
        auto& s=state();auto* control=services_.control;
        if(!control || !s.open || !s.loaded || s.ticket || s.document!=document || left())return;
        env::SharedChange change;change.target=target;change.no_modify=!s.modify;change.no_transfer=!s.transfer;
        if(target==Target::parcel)change.parcel=at.parcel;
        // As the old viewer: an unchanged item goes by reference, a sky or water too; anything else goes as a day. Either
        // way the land's day can then be changed and given away only as far as this can.
        if(s.item && !s.item->asset.empty() && !s.dirty)change.item=*s.item;
        else {
            env::DayCycle day;
            if(s.kind==env::Kind::day)day=s.day;
            else {
                // A sky or water goes as a day, as the old viewer builds it: the land's day with its skies (or its water)
                // replaced by this one at the start; with no day there, what is drawn fills the other part.
                const auto shared=control->shared();
                const auto& environment=target==Target::region || !shared.parcel ? shared.region : shared.parcel;
                if(environment)day=environment->day;
                if(s.kind==env::Kind::sky){for(auto& track:day.skies)track.clear();day.skies[0].push_back({0.f,std::make_shared<const env::Sky>(s.sky)});}
                else {day.water.clear();day.water.push_back({0.f,std::make_shared<const env::Water>(s.water)});}
                if(day.water.empty())day.water.push_back({0.f,s.other_water});
                if(day.skies[0].empty())day.skies[0].push_back({0.f,s.other_sky});
            }
            day.name=s.name;change.day_name=s.name;change.day=std::make_shared<const env::DayCycle>(std::move(day));
        }
        const auto ticket=control->change_shared(std::move(change));
        if(!ticket){status(target==Target::parcel ? "The parcel's environment can't be changed right now." : "The region's environment can't be changed right now.",-1);return;}
        s.sent(ticket);s.applying=target;
        status("Applying\xE2\x80\xA6");show_footer();
    };
    const std::string title=parcel ? "Apply to Parcel" : "Apply to Region";
    if(services_.confirm)services_.confirm(title,"Show \""+s.name+"\" to everyone on this "+(parcel ? "parcel" : "region")+"?",title,std::move(go));
    else go();
}

llsd::Value EnvironmentEditor::settings_value(const std::string& name) const {
    const auto& s=*state_;
    auto value=s.kind==env::Kind::sky ? env::write_sky(s.sky,name) : s.kind==env::Kind::water ? env::write_water(s.water,name) : env::write_day(s.day,name);
    // The old viewer carries the item's permissions in the settings' flags.
    if(auto* map=std::get_if<llsd::Value::Map>(&value.data)) {
        const auto flags=(s.copy ? 0u : env::no_copy_flag)|(s.modify ? 0u : env::no_modify_flag)|(s.transfer ? 0u : env::no_transfer_flag);
        if(flags || map->contains("flags"))(*map)["flags"]=llsd::Value{std::int32_t(flags)};
    }
    return value;
}

void EnvironmentEditor::import() {
    using Microsoft::WRL::ComPtr;
    ComPtr<IFileOpenDialog> dialog;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog)))){status("The file dialog could not open.",-1);return;}
    const COMDLG_FILTERSPEC types[]{{L"Environment settings",L"*.xml;*.llsd"},{L"All files",L"*.*"}};
    dialog->SetFileTypes(2,types);dialog->SetTitle(L"Import a WindLight sky, water or day");
    DWORD options=0;dialog->GetOptions(&options);dialog->SetOptions(options|FOS_FILEMUSTEXIST|FOS_FORCEFILESYSTEM);
    if(FAILED(dialog->Show(static_cast<HWND>(services_.owner))))return;
    ComPtr<IShellItem> item;PWSTR wide=nullptr;
    if(FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&wide)))return;
    const std::filesystem::path path(wide);CoTaskMemFree(wide);
    auto& s=state();
    const auto drawn=services_.control ? services_.control->own_picture() : env::Control::Picture{};
    const auto water=s.open && s.other_water ? s.other_water : std::make_shared<const env::Water>(drawn.water ? settled(*drawn.water) : env::default_water());
    auto imported=read_windlight(path,water);
    if(!imported.settings){status(imported.error,-1);return;}
    const auto settings=*imported.settings;
    // Imported settings belong to no item: unsaved until saved as one.
    begin(settings.day ? env::Kind::day : settings.water ? env::Kind::water : env::Kind::sky,imported.name);
    fill(settings);state().dirty=true;++state().edits;
    show();preview();
    if(!imported.note.empty())status(imported.note,-1);
}

// ---- Keys and events

bool EnvironmentEditor::key(unsigned message,std::uintptr_t key) {
    if(!document_ || !state_ || !state_->open || (message!=WM_KEYDOWN && message!=WM_KEYUP) || (key!=std::uintptr_t(VK_RETURN) && key!=std::uintptr_t(VK_ESCAPE)))return false;
    auto* focus=document_->GetContext() ? document_->GetContext()->GetFocusElement() : nullptr;
    if(!focus)return false;
    auto& s=*state_;
    const bool down=message==WM_KEYDOWN,enter=key==std::uintptr_t(VK_RETURN);
    if(focus==element("enve-name")) {
        if(down){if(enter)commit_name();else set_value(focus,s.name);document_->Focus();}
        return true;
    }
    if(focus==element("enve-save-as-name")) {
        if(down){if(enter)save_as();else show_save_as(false);document_->Focus();}
        return true;
    }
    if(focus==element("enve-popup-search")) {
        if(down){if(!enter){close_popup();document_->Focus();}else if(s.shown_choices.size()==1)choose(s.shown_choices.front());}
        return true;
    }
    // A number field: it takes what was typed as it loses focus; Escape leaves it as it was.
    if(focus->IsClassSet("enve-value")) {
        if(down){if(!enter)s.discard=focus;document_->Focus();s.discard=nullptr;}
        return true;
    }
    return false;
}

void EnvironmentEditor::ProcessEvent(Rml::Event& event) {
    if(!state_ || !document_)return;
    auto& s=*state_;
    auto* current=event.GetCurrentElement();const auto type=event.GetType();
    if(current==window_ && type=="windowclose"){request_close();return;}
    const bool timeline_event=type=="keyselect" || type=="keymove" || type=="keycopy" || type=="keyadd" || type=="scrub";
    if(timeline_event) {
        if(!s.open || !s.timeline || current!=s.timeline)return;
        const int index=event.GetParameter<int>("index",-1);const float position=event.GetParameter<float>("position",0.f);
        if(type=="keyselect")select_key(index);
        else if(type=="keymove")move_key(index,position,event.GetParameter<bool>("final",false));
        else if(type=="keycopy")copy_key(index,position);
        else if(type=="keyadd")add_key(position);
        else scrub(position,event.GetParameter<bool>("step",false));
        return;
    }
    const auto forget=[&](const Rml::Element* control) {
        for(auto* rows:{&s.sky_rows,&s.water_rows})for(auto& row:*rows)
            if(row.values[0]==control || row.values[1]==control || row.pad==control || row.sliders[0]==control || row.sliders[1]==control)row.known=false;
        show_rows();
    };
    if(type=="blur") {
        if(current==element("enve-name"))commit_name();
        else if(current==s.discard || !s.open)forget(current);
        else commit_value(current);
        return;
    }
    auto* target=event.GetTargetElement();
    if(s.syncing || !s.open || !target)return;
    if(type=="change") {
        if(target->GetId()=="enve-popup-search"){s.filter=value_of(target);show_popup();return;}
        const auto* f=fields::find(target->GetAttribute<Rml::String>("data-field",""));
        if(!f)return;
        if(!s.values_editable()){forget(target);return;}
        if(dynamic_cast<UiColorSurface*>(target)) {
            const float u=event.GetParameter<float>("u",.5f),v=event.GetParameter<float>("v",.5f);
            const bool water=f->group==fields::Group::water;
            const auto* sky=s.shown_sky();const auto* water_value=s.shown_water();
            if(water ? !water_value : !sky)return;
            auto values=water ? fields::get(*f,*water_value) : fields::get(*f,*sky);
            if(f->control==FieldControl::direction){values[0]=round_to(u*360.f,f->step);values[1]=round_to(90.f-v*180.f,f->step);}
            else {values[0]=round_to(from_unit(*f,u),f->step);values[1]=round_to(from_unit(*f,1.f-v),f->step);}
            s.source=target;set_values(*f,values);s.source=nullptr;
            return;
        }
        if(target->IsClassSet("enve-slider"))if(const auto value=number(value_of(target))) {
            const float shown=from_slider(*f,*value);
            s.source=target;set_axis(*f,target->GetAttribute<int>("data-axis",0),f->logarithmic ? round_to(shown,f->step) : shown);s.source=nullptr;
        }
        return;
    }
    if(type=="keydown") {
        // A number field's wheel commits as Enter would (bind_number_fields).
        if(target->IsClassSet("enve-value") && event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN)commit_value(target);
        return;
    }
    if(type!="click")return;
    // The control clicked: the first element up from the target with an id, or a tab or a list row.
    auto* at=target;
    while(at && at!=window_ && at->GetId().empty() && !at->IsClassSet("enve-pick") && !at->IsClassSet("enve-tab"))at=at->GetParentNode();
    const std::string id=at && at!=window_ ? at->GetId() : std::string();
    // A click anywhere but the list and the button that opened it closes the list.
    if(s.pick!=Pick::none && id!=s.pick_anchor) {
        bool inside=false;for(auto* e=target;e && e!=window_;e=e->GetParentNode())if(e->GetId()=="enve-popup"){inside=true;break;}
        if(!inside)close_popup();
    }
    if(!at || at==window_ || at->HasAttribute("disabled"))return;
    if(at->IsClassSet("enve-pick")){choose(at->GetAttribute<int>("data-index",-1));return;}
    if(at->IsClassSet("enve-tab")) {
        const auto page=at->GetAttribute<Rml::String>("data-page","");
        for(std::size_t i=0;i<3;++i)if(page==pages[i])s.page=fields::Group(i);
        show();return;
    }
    if(at->IsClassSet("enve-track")){select_track(at->GetAttribute<int>("data-track",1));return;}
    if(at->IsClassSet("enve-swatch") || at->IsClassSet("enve-texture")) {
        if(const auto* f=fields::find(at->GetAttribute<Rml::String>("data-field",""))){if(at->IsClassSet("enve-swatch"))pick_color(*f);else pick_texture(*f);}
        return;
    }
    const auto toggle=[&](Pick pick){if(s.pick==pick)close_popup();else open_popup(pick,at);};
    if(id=="enve-load")toggle(Pick::load);
    // The file dialog waits for update(), outside RmlUi's event handling: it runs a message loop of its own.
    else if(id=="enve-import")replace("a file",[this]{state().import=true;});
    else if(id=="enve-track-clone") {
        s.choices.clear();
        for(int track=1;track<=4;++track)if(track!=s.track && !s.day.skies[std::size_t(track-1)].empty())s.choices.push_back({track_names[track],track});
        toggle(Pick::clone);
    }
    else if(id=="enve-track-load")toggle(Pick::track);
    else if(id=="enve-track-clear")clear_track();
    else if(id=="enve-key-add")add_key();
    else if(id=="enve-key-load")toggle(Pick::key);
    else if(id=="enve-key-erase")erase_key();
    else if(id=="enve-back")step_key(-1);
    else if(id=="enve-forward")step_key(1);
    else if(id=="enve-play")play(!s.playing);
    else if(id=="enve-save")save();
    else if(id=="enve-save-as")show_save_as(true);
    else if(id=="enve-save-as-confirm")save_as();
    else if(id=="enve-save-as-cancel")show_save_as(false);
    else if(id=="enve-use")use();
    else if(id=="enve-apply-parcel")apply(Target::parcel);
    else if(id=="enve-apply-region")apply(Target::region);
    else if(id=="enve-close")request_close();
}

}
