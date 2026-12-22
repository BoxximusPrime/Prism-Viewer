// The Environment window (ui/environment.rml, doc/environment-ui.md): what is drawn and where it comes from, presets,
// the time, quick picks and toggles (Now); the settings items in the inventory and library (Inventory, the old My
// Environments); Personal Lighting (Adjust); the parcel's and region's environment (Land). It shows what
// environment::Control holds and asks Control, or Ui through EnvironmentServices, for every change. Rows are built
// once and only what changed is written: the HUD document is laid out again on any change.
#include "ui_environment.h"
#include "environment_fields.h"
#include "color_model.h"
#include "ui_color_picker.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cmath>
#include <format>
#include <map>
#include <set>
#include <utility>
#include <variant>
#include <vector>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
namespace env=environment;
namespace fld=environment::fields;
constexpr unsigned wm_keydown=0x0100,wm_keyup=0x0101;
constexpr std::uintptr_t vk_return=0x0D,vk_escape=0x1B;
constexpr std::size_t max_rows=150,max_picker_rows=60; // laid-out rows of the item list and the Land picker
constexpr std::string_view personal_name="Personal lighting",legacy_name="Midday (Legacy)";
constexpr std::string_view blank_normal="5b53359e-59dd-d8a2-04c3-9e65134da47a"; // the flat normal map
constexpr std::array<const char*,4> tab_names{"now","inventory","adjust","land"};
constexpr std::array<const char*,3> kind_keys{"sky","water","day"}; // by environment::Kind
constexpr std::array<std::pair<const char*,lighting::Preset>,4> preset_ids{{{"env-preset-sunrise",lighting::Preset::sunrise},
    {"env-preset-midday",lighting::Preset::midday},{"env-preset-sunset",lighting::Preset::sunset},{"env-preset-midnight",lighting::Preset::midnight}}};
// Every element the window works with; bind() refuses a document without one of them.
constexpr const char* required[]{"env-tab-now","env-tab-inventory","env-tab-adjust","env-tab-land","env-page-now","env-page-inventory",
    "env-page-adjust","env-page-land","env-source-kind","env-source-name","env-use-shared","env-preset-sunrise","env-preset-midday",
    "env-preset-sunset","env-preset-midnight","env-preset-legacy","env-time-row","env-time-fine-row","day-time","day-time-value","day-time-fine",
    "day-time-fine-value","env-real-time","env-pick-sky-prev","env-pick-sky","env-pick-sky-next","env-pick-water-prev","env-pick-water",
    "env-pick-water-next","env-pick-day-prev","env-pick-day","env-pick-day-next","env-pause-clouds","env-shared-teleport","env-keep-relog",
    "env-kind-all","env-kind-day","env-kind-sky","env-kind-water","env-library","env-search","env-list","env-use","env-edit","env-apply-parcel",
    "env-apply-region","env-more","env-more-menu","env-copy-uuid","env-trash","env-new","env-new-menu","env-create-sky","env-create-water",
    "env-create-day","env-adjust-rows","env-adjust-reset","env-land-parcel","env-land-region","env-land-day","env-land-choose-day",
    "env-land-customize","env-land-length","env-land-length-value","env-land-offset","env-land-offset-value","env-land-track-0","env-land-track-1",
    "env-land-track-2","env-land-track-3","env-land-track-4","env-land-choose-0","env-land-choose-1","env-land-choose-2","env-land-choose-3",
    "env-land-choose-4","env-land-altitude-2","env-land-altitude-3","env-land-altitude-4","env-land-altitude-2-row","env-land-altitude-3-row",
    "env-land-altitude-4-row","env-land-altitude-2-value","env-land-altitude-3-value","env-land-altitude-4-value","env-land-remove",
    "env-land-altitudes-default","env-land-apply","env-land-picker","env-land-picker-search","env-land-picker-list","env-status"};
const std::string dash="\xE2\x80\x94",ellipsis="\xE2\x80\xA6";
const env::ItemList no_items{};
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(Rml::String(text));}
std::string lower(std::string_view text) {std::string out(text);for(auto& c:out)c=char(std::tolower(static_cast<unsigned char>(c)));return out;}
void set_enabled(Rml::Element* e,bool on) {if(!e || e->HasAttribute("disabled")!=on)return;if(on)e->RemoveAttribute("disabled");else e->SetAttribute("disabled","");}
void set_gone(Rml::Element* e,bool gone) {if(e)e->SetClass("gone",gone);}
std::string number(float value) {return std::format("{}",value);}
std::string hours(float value) {return std::format("{:.1f} h",value);}
const char* kind_icon(env::Kind kind) {
    switch(kind) {
    case env::Kind::sky: return "inventory-icons/prism/Inv_SettingsSky.png";
    case env::Kind::water: return "inventory-icons/prism/Inv_SettingsWater.png";
    default: return "inventory-icons/prism/Inv_SettingsDay.png";
    }
}
std::string_view group_title(fld::Group group) {
    switch(group) {case fld::Group::atmosphere: return "Atmosphere";case fld::Group::light: return "Sun & Moon";case fld::Group::clouds: return "Clouds";default: return "Water";}
}
// The "name" a settings map carries (a day's keyframes keep their frame's), if any.
std::optional<std::string> map_name(const std::shared_ptr<const llsd::Value>& value) {
    const auto* map=value ? std::get_if<llsd::Value::Map>(&value->data) : nullptr;
    if(!map)return std::nullopt;
    const auto it=map->find("name");if(it==map->end())return std::nullopt;
    const auto* text=std::get_if<std::string>(&it->second.data);
    return text && !text->empty() ? std::optional(*text) : std::nullopt;
}
// A track as the Land tab shows it: its first named keyframe's name, else how many keyframes it has.
template<class T> std::string track_name(const env::Track<T>& track) {
    if(track.empty())return dash;
    for(const auto& key:track)if(key.value)if(auto name=map_name(key.value->source))return *name;
    return track.size()==1 ? std::string("1 keyframe") : std::to_string(track.size())+" keyframes";
}
// Day offset as the old viewer shows it: -11.5..12 hours; stored as 0..24 h of seconds (0 and below wrap to a full day).
float offset_hours(std::int32_t seconds) {float h=float(seconds)/3600.f;if(h>12)h-=24;return h;}
std::int32_t offset_seconds(float hours) {auto s=std::int32_t(std::lround(hours*3600.f));if(s<=0)s+=86400;return s;}
// What was drawn mid-blend, settled on where it was going, so it can be kept as a personal sky and water.
env::Sky settled(env::Sky sky) {if(sky.texture_blend>0)sky.textures=sky.next;sky.next=sky.textures;sky.texture_blend=0;sky.fading_probe_ambiance=0;return sky;}
env::Water settled(env::Water water) {if(water.texture_blend>0)water.textures=water.next;water.next=water.textures;water.texture_blend=0;return water;}
// Logarithmic fields: the slider runs 0..1 (-1..1 when the field goes below 0) and reaches the field's ends there.
float log_span(const fld::Field& f) {return std::max(std::abs(f.min),std::abs(f.max));}
float from_log(const fld::Field& f,float p) {return std::clamp(std::copysign(std::expm1(std::abs(p)*std::log1p(log_span(f))),p),f.min,f.max);}
float to_log(const fld::Field& f,float v) {const float span=log_span(f);return span>0 ? std::copysign(std::log1p(std::abs(v))/std::log1p(span),v) : 0.f;}
color::Rgb to_rgb(const fld::Field& f,const fld::Values& values) {
    const float top=f.max>0 ? f.max : 1.f;
    return color::clamp({values[0]/top,values[1]/top,values[2]/top});
}
}

struct EnvironmentWindow::View {
    using Kind=env::Kind;using Target=env::SharedChange::Target;
    // The window's elements, found again at every bind (a reload replaces the document).
    std::map<std::string,Rml::Element*,std::less<>> elements;
    std::map<Rml::Element*,std::string> texts,values; // what each element was last given
    bool syncing=false,was_open=false;
    Tab tab=Tab::now;
    State last;
    std::string status;Clock::time_point status_until{};
    // Now: the quick picks' items (sky, water, day) while the local layer holds them, and one still being fetched.
    struct Waiting {std::string asset,item,name;std::optional<Kind> kind;};
    std::array<std::string,3> picks,pick_names;std::optional<Waiting> waiting;
    std::uint64_t local_revision=0,counts_revision=~0ull;
    std::array<std::size_t,3> kind_counts{};Clock::time_point counts_at{};
    // Inventory: filters, folds (folders whose fold differs from their default), selection.
    std::optional<Kind> kind;bool library=true;std::string search;std::set<std::string> toggled;
    std::string selected,select_when_listed;
    std::vector<std::string> row_items,row_groups;
    std::uint64_t list_revision=~0ull;bool list_dirty=true,scroll_selected=false;
    // Adjust: one row per personal field; the local layer the window made, and what was there before it.
    struct Row {
        const fld::Field* field=nullptr;bool water=false,log=false;
        Rml::Element *label=nullptr,*button=nullptr,*fill=nullptr;std::array<Rml::Element*,2> inputs{},readouts{};
    };
    std::vector<Row> rows;
    std::shared_ptr<const env::Sky> adjust_sky;std::shared_ptr<const env::Water> adjust_water;
    mutable env::Control::Picture beneath; // what adjust_source gives in place of a script's sky
    // A colour being tried in the picker: the value it goes back to, and the layer as its last change left it. alone: that
    // layer was made by this colour and nothing else has changed it.
    struct Trial {std::size_t row=0;bool touched=false,alone=false;fld::Values before{};std::shared_ptr<const env::Sky> sky;std::shared_ptr<const env::Water> water;};
    std::shared_ptr<Trial> trial;
    bool adjust_dirty=true,adjust_enabled=true,adjust_color=false,adjust_texture=false,has_before=false;Clock::time_point adjust_at{};
    bool editing=false;Clock::time_point editing_until{}; // the editor's preview is drawn
    std::optional<env::Layer> before_local;std::optional<lighting::Preset> before_preset;
    // Land: changes waiting for Apply, per target (parcel, region), and the land they were made for; the item picker
    // (-2 closed, -1 day, 0-4 a track).
    struct Draft {
        EnvironmentLand land;
        std::optional<env::Item> day;std::map<int,env::Item> tracks;std::optional<float> length,offset;std::optional<env::Vec3> altitudes;
        bool any() const {return day || !tracks.empty() || length || offset || altitudes;}
    };
    Target land=Target::parcel;std::array<Draft,2> drafts;
    bool land_dirty=true,land_can=false;std::uint64_t land_revision=~0ull;
    int picker=-2;std::string picker_search;std::vector<std::string> picker_items;std::uint64_t picker_revision=~0ull;
    // Results Control answers later, and Land changes still to send, per target, once the one before them is made (cut:
    // those were dropped).
    struct Ticket {std::uint64_t id=0;enum class What:std::uint8_t{create,item,land,land_reset} what=What::create;Target target=Target::parcel;std::string name;bool cut=false;};
    std::vector<Ticket> tickets;std::array<std::vector<env::SharedChange>,2> land_queues;

    Rml::Element* get(std::string_view id) const {const auto it=elements.find(id);return it==elements.end() ? nullptr : it->second;}
    static std::size_t index_of(Target target) {return target==Target::region ? 1 : 0;}
    static std::string where(Target target) {return target==Target::region ? "region" : "parcel";}
    std::size_t land_index() const {return index_of(land);}
    bool sending(Target target) const {return std::ranges::any_of(tickets,[&](const Ticket& t){return t.target==target && (t.what==Ticket::What::land || t.what==Ticket::What::land_reset);});}
    void text(Rml::Element* e,const std::string& value) {
        if(!e)return;
        auto [it,added]=texts.try_emplace(e);
        if(!added && it->second==value)return;
        it->second=value;e->SetInnerRML(encode(value));
    }
    void value(Rml::Element* e,const std::string& value) {
        if(!e)return;
        auto [it,added]=values.try_emplace(e);
        if(!added && it->second==value)return;
        it->second=value;syncing=true;e->SetAttribute("value",value);syncing=false;
    }
    void field_text(Rml::Element* e,const std::string& value) {
        if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(e)) {syncing=true;input->SetValue(value);syncing=false;}
    }
    void check(Rml::Element* e,bool on) {
        if(!e || e->HasAttribute("checked")==on)return;
        syncing=true;if(on)e->SetAttribute("checked","");else e->RemoveAttribute("checked");syncing=false;
    }
    void show_status(const std::string& message,int tone=0) {
        status=message;status_until=Clock::now()+std::chrono::seconds(10);
        auto* e=get("env-status");if(!e)return;
        text(e,message);e->SetClass("gone",message.empty());e->SetClass("env-good",tone>0);e->SetClass("env-bad",tone<0);
    }
    void ask(EnvironmentWindow& w,const std::string& title,const std::string& message,const std::string& label,std::function<void()> then) {
        if(w.services_.confirm)w.services_.confirm(title,message,label,std::move(then));else then();
    }
    void close_menus() {set_gone(get("env-more-menu"),true);set_gone(get("env-new-menu"),true);}
    void close_picker() {if(picker==-2)return;picker=-2;set_gone(get("env-land-picker"),true);}
    void show_tab(Tab to) {
        tab=to;close_menus();close_picker();
        for(std::size_t i=0;i<tab_names.size();++i) {
            const bool on=i==std::size_t(to);
            if(auto* e=get(std::string("env-tab-")+tab_names[i]))e->SetClass("selected",on);
            set_gone(get(std::string("env-page-")+tab_names[i]),!on);
        }
        list_dirty=adjust_dirty=land_dirty=true;counts_revision=~0ull;counts_at={};
    }
    void show_filters() {
        if(auto* e=get("env-kind-all"))e->SetClass("selected",!kind);
        for(std::size_t k=0;k<kind_keys.size();++k)if(auto* e=get(std::string("env-kind-")+kind_keys[k]))e->SetClass("selected",kind && std::size_t(*kind)==k);
        if(auto* e=get("env-library"))e->SetClass("selected",library);
    }

    // ---- Per frame
    void update(EnvironmentWindow& w,const State& state) {
        last=state;
        follow_land(w);take_results(w);
        follow_picks(w.services_.control);follow_editor(w);
        const bool open=w.window_ && w.window_->IsOpen();
        if(!open) {if(was_open){was_open=false;close_menus();close_picker();}return;}
        if(!was_open){was_open=true;list_dirty=adjust_dirty=land_dirty=true;counts_at={};}
        if(!status.empty() && Clock::now()>=status_until)show_status("");
        switch(tab) {
        case Tab::now: update_now(w,state);break;
        case Tab::inventory: update_inventory(w);break;
        case Tab::adjust: update_adjust(w);break;
        case Tab::land: update_land(w);break;
        }
    }
    // The quick picks follow the local layer, whichever tab is open: an item applied anywhere shows here, anything else
    // clears them. One still being fetched shows at once, and goes again when it can't be had.
    void follow_picks(env::Control* c) {
        const env::Layer* local=c && c->local() ? &*c->local() : nullptr;
        if(!local) {if(local_revision){picks={};pick_names={};local_revision=0;}}
        else if(local->revision!=local_revision) {
            local_revision=local->revision;
            if(local->item.empty()){picks={};pick_names={};}
            else if(std::ranges::find(picks,local->item)==picks.end()) {
                // A day replaces the whole layer; a sky keeps the water shown, water the sky.
                const auto* item=c->item(local->item);
                if(!item || item->kind==Kind::day){picks={};pick_names={};}
                else {picks[std::size_t(Kind::day)].clear();pick_names[std::size_t(Kind::day)].clear();}
                if(item){picks[std::size_t(item->kind)]=item->id;pick_names[std::size_t(item->kind)]=item->name;}
            }
        }
        if(waiting) {const auto* asset=c ? c->asset(waiting->asset) : nullptr;if(!asset || !asset->pending)waiting.reset();}
    }
    bool apply_failed(const std::string& asset,const std::string& error) {
        if(!waiting || session::parse_uuid(waiting->asset)!=session::parse_uuid(asset))return false;
        show_status("\""+waiting->name+"\" could not be loaded"+(error.empty() ? std::string(".") : ": "+error),-1);
        waiting.reset();return true;
    }
    // While the editor is open its preview is what is drawn, and for the second it blends away after: Adjust, which
    // starts from what is drawn, waits.
    void follow_editor(EnvironmentWindow& w) {
        const auto* c=w.services_.control;const auto now=Clock::now();
        if(c && c->edit()) {
            editing_until=now+std::chrono::milliseconds(1100);
            // The pickers Adjust opened go with it.
            if(std::exchange(adjust_color,false) && w.services_.colors)w.services_.colors->cancel();
            if(std::exchange(adjust_texture,false) && w.services_.close_texture)w.services_.close_texture();
        }
        if(const bool on=now<editing_until;on!=editing){editing=on;adjust_dirty=true;}
    }
    void update_now(EnvironmentWindow& w,const State& state) {
        auto* c=w.services_.control;
        const auto* shown=c ? &c->shown() : nullptr;
        const env::Layer* local=c && c->local() ? &*c->local() : nullptr;
        const std::string source=shown ? std::string(env::source_name(shown->source)) : std::string();
        auto* kind_e=get("env-source-kind");text(kind_e,source);set_gone(kind_e,source.empty());
        text(get("env-source-name"),shown && !shown->name.empty() ? shown->name : source.empty() ? dash : std::string());
        set_gone(get("env-use-shared"),!state.preset && !local);
        for(const auto& [id,preset]:preset_ids) {auto* e=get(id);e->SetClass("selected",state.preset==preset);set_enabled(e,bool(w.services_.preset));}
        get("env-preset-legacy")->SetClass("selected",local && local->item.empty() && local->name==legacy_name);
        set_enabled(get("env-preset-legacy"),c!=nullptr);
        // A fixed sky and water have no time to move; a preset and the shared day do.
        const env::Layer* layer=c ? c->active() : nullptr;
        const bool timed=!layer || (layer->day && !layer->position);
        for(const char* id:{"env-time-row","env-time-fine-row"})get(id)->SetClass("env-off",!timed);
        set_enabled(get("day-time"),timed);set_enabled(get("day-time-fine"),timed);
        set_gone(get("env-real-time"),!state.custom_time);
        if(const auto now=Clock::now();c && now>=counts_at) {
            counts_at=now+std::chrono::milliseconds(500);
            if(const auto& list=c->items();list.revision!=counts_revision) {
                counts_revision=list.revision;kind_counts={};
                for(const auto& item:list.items)++kind_counts[std::size_t(item.kind)];
            }
        }
        for(std::size_t k=0;k<kind_keys.size();++k) {
            const std::string base=std::string("env-pick-")+kind_keys[k];
            text(get(base),waiting && waiting->kind==Kind(k) ? waiting->name : picks[k].empty() ? dash : pick_names[k]);
            set_enabled(get(base+"-prev"),c && kind_counts[k]);set_enabled(get(base+"-next"),c && kind_counts[k]);
        }
        check(get("env-pause-clouds"),c && c->clouds_paused());
        check(get("env-shared-teleport"),!c || c->shared_after_teleport());
        check(get("env-keep-relog"),c && c->keep_after_relog());
        for(const char* id:{"env-pause-clouds","env-shared-teleport","env-keep-relog"})set_enabled(get(id),c!=nullptr);
    }
    void update_inventory(EnvironmentWindow& w) {
        auto* c=w.services_.control;
        const auto& list=c ? c->items() : no_items;
        // A new item: shown, folder open, selected, once the list has it.
        if(!select_when_listed.empty() && c)if(const auto* item=c->item(select_when_listed)) {
            if(kind && *kind!=item->kind)kind.reset();
            if(item->library)library=true;
            if(!search.empty()){search.clear();field_text(get("env-search"),"");}
            const auto key=(item->library ? "L" : "I")+item->folder;
            if(item->library)toggled.insert(key);else toggled.erase(key);
            selected=item->id;select_when_listed.clear();show_filters();list_dirty=scroll_selected=true;
        }
        if(list_dirty || list.revision!=list_revision)build_list(list);
        else if(scroll_selected) {
            // The frame after the list was built: its rows are laid out only then.
            scroll_selected=false;
            if(auto* list_e=get("env-list"))for(int i=0;i<list_e->GetNumChildren();++i)
                if(auto* row=list_e->GetChild(i);row->IsClassSet("selected")){row->ScrollIntoView({Rml::ScrollAlignment::Nearest,Rml::ScrollAlignment::Nearest,Rml::ScrollBehavior::Instant,Rml::ScrollParentage::Closest});break;}
        }
        const auto* item=c && !selected.empty() ? c->item(selected) : nullptr;
        set_enabled(get("env-use"),item);
        set_enabled(get("env-edit"),item && w.services_.edit_item);
        const bool parcel=c && c->can_change_parcel(),region=c && c->can_change_region();
        set_gone(get("env-apply-parcel"),!parcel);set_enabled(get("env-apply-parcel"),item);
        set_gone(get("env-apply-region"),!region);set_enabled(get("env-apply-region"),item);
        set_enabled(get("env-more"),item);
        set_enabled(get("env-copy-uuid"),item && item->modify && item->copy && item->transfer && !item->asset.empty());
        set_enabled(get("env-trash"),item && !item->library && w.services_.trash_item);
        const bool make=c && c->can_save();
        set_enabled(get("env-new"),make);
        for(const char* id:{"env-create-sky","env-create-water","env-create-day"})set_enabled(get(id),make);
    }
    void build_list(const env::ItemList& list) {
        list_revision=list.revision;list_dirty=false;
        struct Group {std::string label;std::vector<const env::Item*> items;};
        std::map<std::string,Group> groups; // inventory folders ("I...") before library ones ("L..."), each by path
        const auto needle=lower(search);
        bool listed=false;
        for(const auto& item:list.items) {
            if((item.library && !library) || (kind && item.kind!=*kind))continue;
            if(!needle.empty() && lower(item.name).find(needle)==std::string::npos)continue;
            auto& group=groups[(item.library ? "L" : "I")+item.folder];
            if(group.items.empty())group.label=item.library ? (item.folder.empty() ? std::string("Library") : "Library \xE2\x80\xBA "+item.folder) : (item.folder.empty() ? std::string("My Inventory") : item.folder);
            group.items.push_back(&item);listed|=item.id==selected;
        }
        if(!listed)selected.clear();
        // Library folders start folded; a search opens every folder it finds something in.
        std::string rml;row_items.clear();row_groups.clear();
        std::size_t rows_laid=0,hidden=0;
        for(const auto& [key,group]:groups) {
            if(rows_laid>=max_rows){hidden+=group.items.size();continue;}
            const bool folded=needle.empty() && (key.front()=='L')!=toggled.contains(key);
            rml+=std::format("<div id=\"env-group-{0}\" class=\"env-group\" data-group=\"{0}\"><img src=\"inventory-icons/{1}.png\" /><span class=\"env-group-name\">{2}</span><span class=\"env-count\">{3}</span></div>",
                row_groups.size(),folded ? "chevron-right" : "chevron-down",encode(group.label),group.items.size());
            row_groups.push_back(key);++rows_laid;
            if(folded)continue;
            for(const auto* item:group.items) {
                if(rows_laid>=max_rows){++hidden;continue;}
                rml+=std::format("<div id=\"env-row-{0}\" class=\"env-item{1}\" data-row=\"{0}\"><img src=\"{2}\" /><span>{3}</span></div>",
                    row_items.size(),item->id==selected ? " selected" : "",kind_icon(item->kind),encode(item->name));
                row_items.push_back(item->id);++rows_laid;
            }
        }
        if(hidden)rml+=std::format("<div class=\"env-rows-more\">{} more</div>",hidden);
        if(auto* list_e=get("env-list"))list_e->SetInnerRML(rml);
    }
    void select_row(std::string id) {
        selected=std::move(id);
        auto* list_e=get("env-list");if(!list_e)return;
        for(int i=0;i<list_e->GetNumChildren();++i) {
            auto* row=list_e->GetChild(i);const int index=row->GetAttribute<int>("data-row",-1);
            row->SetClass("selected",index>=0 && std::size_t(index)<row_items.size() && row_items[std::size_t(index)]==selected);
        }
    }

    // ---- Adjust
    void build_rows(EnvironmentWindow&) {
        rows.clear();
        auto* container=get("env-adjust-rows");if(!container)return;
        for(const auto group:{fld::Group::atmosphere,fld::Group::light,fld::Group::clouds})
            for(const auto& f:fld::sky_fields())if(f.personal && f.group==group)rows.push_back({&f,false,f.logarithmic});
        for(const auto& f:fld::water_fields())if(f.personal)rows.push_back({&f,true,f.logarithmic});
        // Sections are named only in groups that have more than one.
        std::map<int,std::set<std::string_view>> sections;
        for(const auto& row:rows)if(!row.field->section.empty())sections[int(row.field->group)].insert(row.field->section);
        std::string rml;int group=-1;std::string_view section;
        // A slider row; the field's own label carries an id (its text can change with the sky), a part's does not.
        const auto slider=[&](const std::string& id,std::string_view label,bool named,float low,float high,float step,std::size_t index,int part) {
            return std::format("<div class=\"env-row\"><span{} class=\"env-label\">{}</span><input id=\"{}-{}\" class=\"env-slider\" type=\"range\" min=\"{}\" max=\"{}\" step=\"{}\" value=\"{}\" data-field=\"{}\" data-part=\"{}\" />"
                "<span id=\"{}-{}-value\" class=\"env-readout\"></span></div>",named ? std::format(" id=\"{}-label\"",id) : std::string(),encode(label),id,part,low,high,step,low,index,part,id,part);
        };
        for(std::size_t i=0;i<rows.size();++i) {
            const auto& f=*rows[i].field;
            if(int(f.group)!=group) {group=int(f.group);section={};rml+=std::format("<div class=\"env-group-title{}\">{}</div>",i ? "" : " first",encode(group_title(f.group)));}
            if(f.section!=section && sections[group].size()>1){section=f.section;rml+=std::format("<div class=\"env-subtitle\">{}</div>",encode(section));}
            const std::string id=std::string("env-adjust-")+(rows[i].water ? "water-" : "sky-")+std::string(f.id);
            const float step=f.step>0 ? f.step : .01f;
            const float low=rows[i].log ? (f.min<0 ? -1.f : 0.f) : f.min,high=rows[i].log ? 1.f : f.max,log_step=rows[i].log ? .001f : step;
            switch(f.control) {
            case fld::Control::slider:
                rml+=slider(id,f.label,true,low,high,log_step,i,0);
                break;
            case fld::Control::direction:
                rml+=std::format("<div id=\"{}-label\" class=\"env-subtitle\">{}</div>",id,encode(f.label));
                rml+=slider(id,"Azimuth",false,0,360,step,i,0)+slider(id,"Elevation",false,-90,90,step,i,1);
                break;
            case fld::Control::pad:
                rml+=std::format("<div id=\"{}-label\" class=\"env-subtitle\">{}</div>",id,encode(f.label));
                rml+=slider(id,"X",false,low,high,log_step,i,0)+slider(id,"Y",false,low,high,log_step,i,1);
                break;
            case fld::Control::color:
                rml+=std::format("<div class=\"env-row\"><span id=\"{}-label\" class=\"env-label\">{}</span><button id=\"{}\" class=\"env-swatch\" data-field=\"{}\"><div class=\"env-swatch-fill\"></div></button></div>",
                    id,encode(f.label),id,i);
                break;
            case fld::Control::texture:
                rml+=std::format("<div class=\"env-row\"><span id=\"{}-label\" class=\"env-label\">{}</span><button id=\"{}\" data-field=\"{}\">Choose</button></div>",id,encode(f.label),id,i);
                break;
            }
        }
        container->SetInnerRML(rml);
        for(auto& row:rows) {
            const std::string id=std::string("#env-adjust-")+(row.water ? "water-" : "sky-")+std::string(row.field->id);
            row.label=container->QuerySelector(id+"-label");
            if(row.field->control==fld::Control::color || row.field->control==fld::Control::texture) {
                row.button=container->QuerySelector(id);
                if(row.button && row.field->control==fld::Control::color)row.fill=row.button->GetNumChildren() ? row.button->GetChild(0) : nullptr;
            } else for(int part=0;part<2;++part) {
                row.inputs[std::size_t(part)]=container->QuerySelector(std::format("{}-{}",id,part));
                row.readouts[std::size_t(part)]=container->QuerySelector(std::format("{}-{}-value",id,part));
            }
        }
        adjust_dirty=true;adjust_enabled=true;
    }
    // Known by its sky and water: its revision also changes when the editor closes over it.
    bool mine(const env::Control* c) const {return c && c->local() && adjust_sky && c->local()->sky==adjust_sky && c->local()->water==adjust_water;}
    // The sky and water the Adjust rows show: the window's own layer while it is the local one, else what is drawn (without a
    // script's sky, as personal() begins from).
    std::pair<const env::Sky*,const env::Water*> adjust_source(const env::Control* c) const {
        static const env::Sky default_sky=env::default_sky();static const env::Water default_water=env::default_water();
        const env::Sky* sky=nullptr;const env::Water* water=nullptr;
        if(mine(c)){sky=c->local()->sky.get();water=c->local()->water.get();}
        else if(c && c->shown().scripted){beneath=c->own_picture();if(beneath.sky)sky=&*beneath.sky;if(beneath.water)water=&*beneath.water;}
        else if(c){const auto& shown=c->shown();if(shown.sky)sky=&*shown.sky;if(shown.water)water=&*shown.water;}
        return {sky ? sky : &default_sky,water ? water : &default_water};
    }
    void update_adjust(EnvironmentWindow& w) {
        auto* c=w.services_.control;
        const auto now=Clock::now();
        // While the shared day plays the values creep: they are read again once a second, not every frame.
        if(!adjust_dirty && now<adjust_at)return;
        adjust_dirty=false;adjust_at=now+std::chrono::seconds(1);
        const auto [sky,water]=adjust_source(c);
        for(auto& row:rows) {
            const auto& f=*row.field;
            const auto values=row.water ? fld::get(f,*water) : fld::get(f,*sky);
            if(f.control==fld::Control::slider || f.control==fld::Control::color || f.control==fld::Control::texture)
                text(row.label,row.water ? std::string(f.label) : std::string(fld::label(f,*sky)));
            switch(f.control) {
            case fld::Control::slider:
                value(row.inputs[0],number(row.log ? to_log(f,values[0]) : values[0]));text(row.readouts[0],fld::format(f,values[0]));
                break;
            case fld::Control::direction: case fld::Control::pad:
                for(std::size_t part=0;part<2;++part) {
                    const bool log=row.log && f.control==fld::Control::pad;
                    value(row.inputs[part],number(log ? to_log(f,values[part]) : values[part]));text(row.readouts[part],fld::format(f,values[part]));
                }
                break;
            case fld::Control::color:
                if(row.fill) {
                    const auto hex=color::format_hex(to_rgb(f,values));
                    auto [it,added]=this->values.try_emplace(row.fill);
                    if(added || it->second!=hex){it->second=hex;row.fill->SetProperty("background-color",hex);}
                }
                break;
            case fld::Control::texture: break;
            }
        }
        if(const bool on=c && !editing;adjust_enabled!=on) {
            adjust_enabled=on;get("env-adjust-rows")->SetClass("env-off",!on);
            for(auto& row:rows){set_enabled(row.button,on);for(auto* input:row.inputs)set_enabled(input,on);}
        }
        set_enabled(get("env-adjust-reset"),c && !editing && c->local() && (mine(c) || c->local()->name==personal_name));
    }
    // The layer Personal Lighting edits: the window's own while it is still the local one; otherwise a new one from
    // what is drawn now (a fixed local sky and water as they are), remembering what to go back to on Reset.
    env::Layer personal(env::Control& c) {
        if(mine(&c))return *c.local();
        before_local=c.local();before_preset=last.preset;has_before=true;
        env::Layer layer;layer.name=std::string(personal_name);
        const auto* local=c.local() ? &*c.local() : nullptr;
        const auto& shown=c.shown();
        if(local && local->fixed() && local->sky && local->water){layer.sky=local->sky;layer.water=local->water;}
        else {
            const auto drawn=c.own_picture();
            layer.sky=std::make_shared<const env::Sky>(settled(drawn.sky ? *drawn.sky : env::default_sky()));
            layer.water=std::make_shared<const env::Water>(settled(drawn.water ? *drawn.water : env::default_water()));
        }
        if(local){layer.day_length=local->day_length;layer.day_offset=local->day_offset;}
        else if(shown.day_length>0 && !shown.scripted){layer.day_length=shown.day_length;layer.day_offset=shown.day_offset;}
        return layer;
    }
    void adjust(EnvironmentWindow& w,const Row& row,const std::function<bool(env::Sky&,env::Water&)>& edit) {
        auto* c=w.services_.control;
        if(!c || ((editing || c->edit()) && !mine(c)))return; // what is drawn is the editor's
        auto layer=personal(*c);
        auto sky=std::make_shared<env::Sky>(*layer.sky);auto water=std::make_shared<env::Water>(*layer.water);
        if(!edit(*sky,*water))return;
        if(row.water)layer.water=std::move(water);else layer.sky=std::move(sky);
        layer.item.clear();layer.transition=0;layer.position.reset();
        c->set_local(std::move(layer));
        if(const auto& local=c->local()){adjust_sky=local->sky;adjust_water=local->water;}
        adjust_dirty=true;
    }
    void set_values(EnvironmentWindow& w,std::size_t index,const std::function<void(fld::Values&)>& change) {
        if(index>=rows.size())return;
        const auto& row=rows[index];const auto& f=*row.field;
        adjust(w,row,[&](env::Sky& sky,env::Water& water) {
            auto values=row.water ? fld::get(f,water) : fld::get(f,sky);const auto was=values;
            change(values);
            if(row.water)fld::set(f,water,values);else fld::set(f,sky,values);
            return values!=was;
        });
    }
    void set_texture(EnvironmentWindow& w,std::size_t index,const session::Uuid& texture) {
        if(index>=rows.size())return;
        const auto& row=rows[index];const auto& f=*row.field;
        adjust(w,row,[&](env::Sky& sky,env::Water& water) {
            if(row.water){if(fld::texture(f,water)==texture)return false;fld::set_texture(f,water,texture);}
            else {if(fld::texture(f,sky)==texture)return false;fld::set_texture(f,sky,texture);}
            return true;
        });
    }
    // A colour from the picker, which sends the one it `start`ed with when it is cancelled: that is no change of its own,
    // and after one it puts back the exact value (the picker's is rounded, and held to what it can show).
    void try_color(EnvironmentWindow& w,std::size_t index,const color::Rgb& rgb,const color::Rgb& start,Trial& trial) {
        auto* c=w.services_.control;
        if(index>=rows.size() || !c)return;
        const auto& row=rows[index];const auto& f=*row.field;
        const bool own=mine(c),back=rgb==start;
        if(back && !(trial.touched && own))return;
        const auto [sky,water]=adjust_source(c);
        if(!trial.touched || !own)trial.before=row.water ? fld::get(f,*water) : fld::get(f,*sky);
        const bool alone=!own || (trial.alone && c->local()->sky==trial.sky && c->local()->water==trial.water);
        const float top=f.max>0 ? f.max : 1.f;
        adjust(w,row,[&](env::Sky& sky,env::Water& water) {
            const auto was=row.water ? fld::get(f,water) : fld::get(f,sky);
            // Blue may be stored brighter than the field goes.
            if(back && f.id=="blue_horizon")sky.blue_horizon=trial.before;
            else if(back && f.id=="blue_density")sky.blue_density=trial.before;
            else {
                const auto values=back ? trial.before : fld::Values{rgb.r*top,rgb.g*top,rgb.b*top};
                if(row.water)fld::set(f,water,values);else fld::set(f,sky,values);
            }
            return (row.water ? fld::get(f,water) : fld::get(f,sky))!=was;
        });
        if(!mine(c))return; // the editor's preview is drawn, or nothing changed
        trial.touched=true;trial.alone=alone;trial.sky=c->local()->sky;trial.water=c->local()->water;
    }
    void field_clicked(EnvironmentWindow& w,std::size_t index) {
        if(index>=rows.size() || !w.services_.control)return;
        const auto& row=rows[index];const auto& f=*row.field;
        // A colour being tried is cancelled before anything is read: that replaces the layer. What is drawn still shows it
        // until the next frame, so the same colour opened again starts from what it went back to.
        std::optional<fld::Values> restored;
        if(f.control==fld::Control::color && w.services_.colors && w.services_.colors->is_open()) {
            if(adjust_color && trial && trial->row==index && trial->touched)restored=trial->before;
            w.services_.colors->cancel();
        }
        const auto [sky,water]=adjust_source(w.services_.control);
        if(f.control==fld::Control::color && w.services_.colors) {
            auto* colors=w.services_.colors;
            ColorPickerRequest request;request.title=std::string(row.water ? f.label : fld::label(f,*sky));
            request.initial=to_rgb(f,restored ? *restored : row.water ? fld::get(f,*water) : fld::get(f,*sky));
            trial=std::make_shared<Trial>();trial->row=index;
            request.changed=[&w,index,start=request.initial,trial=trial](const color::Rgb& rgb) {w.state().try_color(w,index,rgb,start,*trial);};
            request.accepted=[&w](const color::Rgb&) {w.state().adjust_color=false;};
            // With nothing else changed, the layer goes too: back to what was drawn before it.
            request.cancelled=[&w,trial=trial] {
                auto& s=w.state();auto* c=w.services_.control;s.adjust_color=false;
                if(trial->touched && trial->alone && s.mine(c) && c->local()->sky==trial->sky && c->local()->water==trial->water)s.reset_adjust(w);
            };
            colors->open(std::move(request));adjust_color=true;
        } else if(f.control==fld::Control::texture && w.services_.pick_texture) {
            const auto current=row.water ? fld::texture(f,*water) : fld::texture(f,*sky);
            // The textures the old viewer's pickers offer: the cloud noise, the water's normal map and a flat one.
            std::vector<std::pair<std::string,session::Uuid>> quick;
            if(const auto usual=row.water ? fld::texture(f,env::default_water()) : fld::texture(f,env::default_sky());usual!=session::Uuid{})quick.emplace_back("Default",usual);
            adjust_texture=true;
            if(row.water)if(const auto flat=session::parse_uuid(blank_normal))quick.emplace_back("Blank",*flat);
            w.services_.pick_texture(std::string(f.label),current,[&w,index](const session::Uuid& texture){w.state().set_texture(w,index,texture);},std::move(quick));
        }
    }
    void reset_adjust(EnvironmentWindow& w) {
        auto* c=w.services_.control;if(!c)return;
        if(mine(c) && has_before) {
            if(before_local){auto layer=*before_local;layer.transition=0;c->set_local(std::move(layer));}
            else {c->clear_local();if(before_preset && w.services_.preset)w.services_.preset(before_preset);}
        } else c->clear_local();
        adjust_sky.reset();adjust_water.reset();has_before=false;before_local.reset();before_preset.reset();adjust_dirty=true;
    }

    // ---- Land
    EnvironmentLand here(const EnvironmentWindow& w) const {return w.services_.land ? w.services_.land() : EnvironmentLand{};}
    // The changes staged for a target, for editing: the first one is for the land the agent is on now.
    Draft& staged(const EnvironmentWindow& w,std::size_t index) {auto& d=drafts[index];if(!d.any())d.land=here(w);land_dirty=true;return d;}
    // Staged changes belong to the land they were made for: on another, or logged out, they go, and what is left of one being sent too.
    void follow_land(EnvironmentWindow& w) {
        if(!drafts[0].any() && !drafts[1].any())return;
        const auto now=here(w);
        for(const auto target:{Target::parcel,Target::region}) {
            auto& d=drafts[index_of(target)];auto& queue=land_queues[index_of(target)];
            if(!d.any())continue;
            if(now.region && d.land.holds(target==Target::region,now)){if(d.land.parcel<0)d.land.parcel=now.parcel;continue;}
            if(!queue.empty()) {
                for(auto& ticket:tickets)if(ticket.what==Ticket::What::land && ticket.target==target)ticket.cut=true;
                show_status("You left the "+where(target)+" before the whole change was sent.",-1);
            }
            queue.clear();d={};land_dirty=true;if(land==target)close_picker();
        }
    }
    void update_land(EnvironmentWindow& w) {
        auto* c=w.services_.control;
        if(picker!=-2 && c && c->items().revision!=picker_revision)build_picker(w);
        const auto shared=c ? c->shared() : env::Control::Shared{};
        const bool region=land==Target::region;
        // While a change is being sent nothing more is staged: its answer clears what was.
        const bool can=c && !sending(land) && (region ? c->can_change_region() : c->can_change_parcel());
        if(!land_dirty && shared.revision==land_revision && can==land_can)return;
        land_dirty=false;land_revision=shared.revision;land_can=can;
        get("env-land-parcel")->SetClass("selected",!region);get("env-land-region")->SetClass("selected",region);
        // A parcel without its own environment shows the region's, muted.
        const env::RegionEnvironment* shown=region || !shared.parcel ? shared.region.get() : shared.parcel.get();
        const bool inherited=!region && !shared.parcel;
        const auto& d=drafts[land_index()];
        auto* day=get("env-land-day");
        text(day,d.day ? d.day->name : shown ? (shown->day.name.empty() ? dash : shown->day.name) : shared.revision ? std::string("Default") : dash);
        day->SetClass("staged",bool(d.day));day->SetClass("inherited",!d.day && inherited);
        const float length=d.length.value_or(float(shown ? shown->day_length : env::default_day_length)/3600.f);
        const float offset=d.offset.value_or(offset_hours(shown ? shown->day_offset : env::default_day_offset));
        value(get("env-land-length"),number(length));text(get("env-land-length-value"),hours(length));
        value(get("env-land-offset"),number(offset));text(get("env-land-offset-value"),std::format("{:+.1f} h",offset));
        get("env-land-length-value")->SetClass("staged",bool(d.length));get("env-land-offset-value")->SetClass("staged",bool(d.offset));
        for(int t=0;t<5;++t) {
            auto* e=get(std::format("env-land-track-{}",t));const auto staged=d.tracks.find(t);
            text(e,staged!=d.tracks.end() ? staged->second.name : !shown ? dash : t==0 ? track_name(shown->day.water) : track_name(shown->day.skies[std::size_t(t-1)]));
            e->SetClass("staged",staged!=d.tracks.end());e->SetClass("inherited",staged==d.tracks.end() && inherited);
            set_enabled(get(std::format("env-land-choose-{}",t)),can);
        }
        const auto altitudes=d.altitudes.value_or(shared.region ? shared.region->altitudes : env::Vec3{1000,2000,3000});
        for(int t=2;t<5;++t) {
            set_gone(get(std::format("env-land-altitude-{}-row",t)),!region);
            auto* slider=get(std::format("env-land-altitude-{}",t));
            value(slider,number(altitudes[std::size_t(t-2)]));set_enabled(slider,can);
            text(get(std::format("env-land-altitude-{}-value",t)),std::format("{:.0f} m",altitudes[std::size_t(t-2)]));
        }
        set_enabled(get("env-land-length"),can);set_enabled(get("env-land-offset"),can);
        set_enabled(get("env-land-choose-day"),can);
        set_enabled(get("env-land-customize"),can && w.services_.edit_shared);
        auto* remove=get("env-land-remove");
        text(remove,region ? "Use default" : "Use region's");set_enabled(remove,can && (region ? bool(shared.region) : bool(shared.parcel)));
        set_gone(get("env-land-altitudes-default"),!region);set_enabled(get("env-land-altitudes-default"),can);
        set_enabled(get("env-land-apply"),can && d.any());
        if(!can)close_picker();
    }
    // Sky tracks 2-4 keep their order and stay at least 100 m apart: moving one pushes the others along.
    void set_altitude(EnvironmentWindow& w,int track,float altitude) {
        auto* c=w.services_.control;if(!c)return;
        const auto shared=c->shared();auto& d=staged(w,1);
        auto a=d.altitudes.value_or(shared.region ? shared.region->altitudes : env::Vec3{1000,2000,3000});
        const int i=track-2;
        a[std::size_t(i)]=std::clamp(std::round(altitude/25.f)*25.f,100.f+100.f*float(i),4000.f-100.f*float(2-i));
        for(int j=i+1;j<3;++j)a[std::size_t(j)]=std::max(a[std::size_t(j)],a[std::size_t(j-1)]+100.f);
        for(int j=i-1;j>=0;--j)a[std::size_t(j)]=std::min(a[std::size_t(j)],a[std::size_t(j+1)]-100.f);
        d.altitudes=a;
    }
    void open_picker(EnvironmentWindow& w,int track) {
        if(picker==track){close_picker();return;}
        picker=track;picker_search.clear();field_text(get("env-land-picker-search"),"");
        set_gone(get("env-land-picker"),false);build_picker(w);
        if(auto* search_e=get("env-land-picker-search"))search_e->Focus();
    }
    void build_picker(EnvironmentWindow& w) {
        auto* c=w.services_.control;
        const auto& list=c ? c->items() : no_items;
        picker_revision=list.revision;
        const Kind want=picker==-1 ? Kind::day : picker==0 ? Kind::water : Kind::sky;
        const auto needle=lower(picker_search);
        std::string rml;picker_items.clear();std::size_t hidden=0;
        for(const auto& item:list.items) {
            if(item.kind!=want || (!needle.empty() && lower(item.name).find(needle)==std::string::npos))continue;
            if(picker_items.size()>=max_picker_rows){++hidden;continue;}
            rml+=std::format("<div class=\"env-pick-row\" data-row=\"{}\"><img src=\"{}\" /><span>{}</span></div>",picker_items.size(),kind_icon(item.kind),encode(item.name));
            picker_items.push_back(item.id);
        }
        if(hidden)rml+=std::format("<div class=\"env-rows-more\">{} more</div>",hidden);
        if(auto* list_e=get("env-land-picker-list"))list_e->SetInnerRML(rml);
    }
    void pick(EnvironmentWindow& w,int row) {
        auto* c=w.services_.control;
        if(!c || row<0 || std::size_t(row)>=picker_items.size())return;
        const auto* item=c->item(picker_items[std::size_t(row)]);if(!item)return;
        auto& d=staged(w,land_index());
        if(picker==-1)d.day=*item;else if(picker>=0)d.tracks[picker]=*item;
        close_picker();
    }
    void land_apply(EnvironmentWindow& w) {
        if(!w.services_.control || !drafts[land_index()].any())return;
        const bool region=land==Target::region;
        ask(w,region ? "Change Region Environment" : "Change Parcel Environment","Everyone on this "+where(land)+" will see the change.","Apply",
            [&w,target=land]{w.state().send_staged(w,target);});
    }
    void send_staged(EnvironmentWindow& w,Target target) {
        follow_land(w);
        const bool region=target==Target::region;const auto& d=drafts[index_of(target)];
        if(!d.any()){show_status("You left the "+where(target)+".",-1);return;}
        if(sending(target))return;
        // Day, length, offset and altitudes go together; each track's item after it, one at a time, all to the one parcel.
        auto& changes=land_queues[index_of(target)];changes.clear();
        env::SharedChange base;base.target=target;if(!region)base.parcel=d.land.parcel;
        if(d.day)base.item=*d.day;
        if(d.length)base.day_length=std::int32_t(std::lround(*d.length*3600.f));
        if(d.offset)base.day_offset=offset_seconds(*d.offset);
        if(region && d.altitudes)base.altitudes=d.altitudes;
        if(base.item || base.day_length || base.day_offset || base.altitudes)changes.push_back(base);
        for(const auto& [track,item]:d.tracks){env::SharedChange change;change.target=target;change.parcel=base.parcel;change.item=item;change.track=track;changes.push_back(std::move(change));}
        send_land(w,target);
    }
    void send_land(EnvironmentWindow& w,Target target) {
        auto* c=w.services_.control;auto& queue=land_queues[index_of(target)];
        if(!c || queue.empty())return;
        auto change=std::move(queue.front());queue.erase(queue.begin());land_dirty=true;
        if(const auto ticket=c->change_shared(std::move(change))){tickets.push_back({ticket,Ticket::What::land,target,{}});show_status("Sending"+ellipsis);return;}
        queue.clear();show_status("The environment can't be changed right now.",-1);
    }
    void land_remove(EnvironmentWindow& w) {
        const bool region=land==Target::region;
        ask(w,region ? "Use Default" : "Use Region's",
            region ? std::string("The region goes back to the default day for everyone on it.") : std::string("The parcel goes back to the region's environment for everyone on it."),
            region ? "Use default" : "Use region's",[&w,target=land,at=here(w)] {
                env::SharedChange change;change.reset=true;
                if(!w.state().sending(target))w.state().send_one(w,std::move(change),target,at,Ticket::What::land_reset,{});
            });
    }

    // One change, asked for on the land `at`.
    void send_one(EnvironmentWindow& w,env::SharedChange change,Target target,const EnvironmentLand& at,Ticket::What what,std::string name) {
        auto* c=w.services_.control;if(!c)return;
        if(!at.holds(target==Target::region,here(w))){show_status("You left the "+where(target)+".",-1);return;}
        change.target=target;if(target==Target::parcel)change.parcel=at.parcel;
        if(const auto ticket=c->change_shared(std::move(change))){tickets.push_back({ticket,what,target,std::move(name)});land_dirty=true;show_status("Sending"+ellipsis);}
        else show_status("The environment can't be changed right now.",-1);
    }

    // ---- Items
    void use_item(EnvironmentWindow& w,const env::Item& item) {
        auto* c=w.services_.control;if(!c)return;
        if(c->apply_local(item))waiting=Waiting{item.asset,item.id,item.name,item.kind};
        else show_status("\""+item.name+"\" can't be shown right now.",-1);
    }
    // The quick picks' arrows: the next or previous item of a kind (inventory, then library; one per asset), applied to me.
    void step(EnvironmentWindow& w,Kind kind_of,int direction) {
        auto* c=w.services_.control;if(!c)return;
        std::vector<const env::Item*> items;std::set<std::string_view> assets;
        for(const auto& item:c->items().items)if(item.kind==kind_of && !item.asset.empty() && assets.insert(item.asset).second)items.push_back(&item);
        if(items.empty())return;
        // Found by its asset: the item shown may be a copy of the one listed.
        const auto* current=c->item(waiting && waiting->kind==kind_of ? waiting->item : picks[std::size_t(kind_of)]);
        const auto n=int(items.size());int at=-1;
        if(current)for(int i=0;i<n;++i)if(items[std::size_t(i)]->asset==current->asset)at=i;
        const int next=at<0 ? (direction>0 ? 0 : n-1) : (at+direction+n)%n;
        const auto item=*items[std::size_t(next)];
        use_item(w,item);
    }
    void apply_item(EnvironmentWindow& w,Target target) {
        auto* c=w.services_.control;
        const auto* item=c && !selected.empty() ? c->item(selected) : nullptr;if(!item)return;
        const bool region=target==Target::region;const auto copy=*item;
        ask(w,region ? "Apply to Region" : "Apply to Parcel","Show \""+copy.name+"\" to everyone on this "+(region ? "region" : "parcel")+"?",
            region ? "Apply to Region" : "Apply to Parcel",[&w,copy,target,at=here(w)] {
                // No track: a sky or water becomes the whole environment, as from the old viewer's My Environments.
                env::SharedChange change;change.item=copy;
                w.state().send_one(w,std::move(change),target,at,Ticket::What::item,copy.name);
            });
    }
    void create(EnvironmentWindow& w,Kind kind_of) {
        auto* c=w.services_.control;if(!c)return;
        const std::string name="New "+std::string(env::kind_name(kind_of));
        if(const auto ticket=c->create(kind_of,name)){tickets.push_back({ticket,Ticket::What::create,{},name});show_status("Making "+name+ellipsis);}
        else show_status("Settings items can't be made here.",-1);
    }
    void take_results(EnvironmentWindow& w) {
        auto* c=w.services_.control;
        if(tickets.empty() || !c)return;
        for(std::size_t i=0;i<tickets.size();) {
            auto result=c->take_result(tickets[i].id);
            if(!result){++i;continue;}
            const auto ticket=tickets[i];tickets.erase(tickets.begin()+std::ptrdiff_t(i));
            const bool region=ticket.target==Target::region;
            auto& draft=drafts[index_of(ticket.target)];auto& queue=land_queues[index_of(ticket.target)];
            land_dirty=true;
            if(!result->ok) {
                if(ticket.what==Ticket::What::land)queue.clear();
                show_status(!result->error.empty() ? result->error : ticket.what==Ticket::What::create ? ticket.name+" wasn't made." : "The "+where(ticket.target)+"'s environment wasn't changed.",-1);
                continue;
            }
            switch(ticket.what) {
            case Ticket::What::create: select_when_listed=result->item;list_dirty=true;show_status(ticket.name+" made.",1);break;
            case Ticket::What::item:
                show_status("\""+ticket.name+"\" is on the "+where(ticket.target)+".",1);
                // As the old viewer does: back to the shared environment, so the change shows.
                if(w.services_.use_shared)w.services_.use_shared();
                break;
            case Ticket::What::land:
                if(!queue.empty()){send_land(w,ticket.target);break;}
                draft={};if(!ticket.cut)show_status("The "+where(ticket.target)+"'s environment changed.",1);
                break;
            case Ticket::What::land_reset:
                draft={};
                show_status(region ? "The region uses the default day." : "The parcel uses the region's environment.",1);
                break;
            }
        }
    }

    // ---- Events
    void event(EnvironmentWindow& w,Rml::Event& event) {
        const auto type=event.GetType();
        auto* target=event.GetTargetElement();
        if(type=="windowclose"){if(target==w.window_){close_menus();close_picker();}return;}
        if(syncing || !target)return;
        if(type=="change"){changed(w,event,target);return;}
        if(type!="click" && type!="dblclick")return;
        const bool twice=type=="dblclick";
        for(auto* at=target;at && at!=w.window_;at=at->GetParentNode()) {
            if(at->IsClassSet("env-item")) {
                const int index=at->GetAttribute<int>("data-row",-1);
                if(index>=0 && std::size_t(index)<row_items.size()) {
                    select_row(row_items[std::size_t(index)]);
                    if(twice)if(auto* c=w.services_.control)if(const auto* item=c->item(selected)){const auto copy=*item;use_item(w,copy);}
                }
                close_menus();return;
            }
            if(at->IsClassSet("env-group")) {
                const int index=at->GetAttribute<int>("data-group",-1);
                if(!twice && index>=0 && std::size_t(index)<row_groups.size()) {
                    const auto& key=row_groups[std::size_t(index)];
                    if(!toggled.erase(key))toggled.insert(key);
                    list_dirty=true;
                }
                close_menus();return;
            }
            if(at->IsClassSet("env-pick-row")){if(!twice)pick(w,at->GetAttribute<int>("data-row",-1));return;}
            const auto& id=at->GetId();
            if(id.starts_with("env-")) {
                if(twice || at->HasAttribute("disabled"))return;
                if(id!="env-more" && id!="env-new")close_menus();
                if(at->HasAttribute("data-field")){field_clicked(w,std::size_t(at->GetAttribute<int>("data-field",-1)));return;}
                clicked(w,id);return;
            }
        }
        if(!twice){close_menus();close_picker();}
    }
    void clicked(EnvironmentWindow& w,const Rml::String& id) {
        auto* c=w.services_.control;
        if(!id.starts_with("env-land-choose-") && !id.starts_with("env-land-picker"))close_picker();
        for(std::size_t i=0;i<tab_names.size();++i)if(id==std::string("env-tab-")+tab_names[i]){show_tab(Tab(i));return;}
        for(const auto& [preset_id,preset]:preset_ids)if(id==preset_id){waiting.reset();if(w.services_.preset)w.services_.preset(preset);return;}
        for(std::size_t k=0;k<kind_keys.size();++k) {
            const std::string pick_id=std::string("env-pick-")+kind_keys[k];
            if(id==pick_id+"-prev"){step(w,Kind(k),-1);return;}
            if(id==pick_id+"-next"){step(w,Kind(k),1);return;}
            if(id==pick_id){w.show_items(Kind(k));return;}
            if(id==std::string("env-kind-")+kind_keys[k]){kind=Kind(k);show_filters();list_dirty=true;return;}
            if(id==std::string("env-create-")+kind_keys[k]){create(w,Kind(k));return;}
        }
        const auto* item=c && !selected.empty() ? c->item(selected) : nullptr;
        if(id=="env-preset-legacy") {
            const std::string asset(env::Control::legacy_midday_asset),name(legacy_name);
            if(c && c->apply_local_asset(asset,Kind::sky,name))waiting=Waiting{asset,{},name,{}};
            else show_status(name+" can't be shown right now.",-1);
        }
        else if(id=="env-use-shared"){waiting.reset();if(w.services_.use_shared)w.services_.use_shared();}
        else if(id=="env-real-time"){if(w.services_.real_time)w.services_.real_time();}
        else if(id=="env-kind-all"){kind.reset();show_filters();list_dirty=true;}
        else if(id=="env-library"){library=!library;show_filters();list_dirty=true;}
        else if(id=="env-use"){if(item){const auto copy=*item;use_item(w,copy);}}
        else if(id=="env-edit"){if(item && w.services_.edit_item)w.services_.edit_item(*item);}
        else if(id=="env-apply-parcel")apply_item(w,Target::parcel);
        else if(id=="env-apply-region")apply_item(w,Target::region);
        else if(id=="env-more"){auto* menu=get("env-more-menu");const bool show=menu->IsClassSet("gone");set_gone(get("env-new-menu"),true);set_gone(menu,!show);}
        else if(id=="env-new"){auto* menu=get("env-new-menu");const bool show=menu->IsClassSet("gone");set_gone(get("env-more-menu"),true);set_gone(menu,!show);}
        else if(id=="env-copy-uuid"){if(item){if(auto* system=Rml::GetSystemInterface())system->SetClipboardText(item->asset);show_status("UUID copied.",1);}}
        else if(id=="env-trash") {
            if(!item)return;
            const auto item_id=item->id;
            ask(w,"Move to Trash","Move \""+item->name+"\" to the trash?","Move to trash",[&w,item_id] {
                if(w.services_.trash_item)w.services_.trash_item(item_id);
                auto& v=w.state();if(v.selected==item_id)v.selected.clear();v.list_dirty=true;
            });
        }
        else if(id=="env-adjust-reset")ask(w,"Reset Personal Lighting","Remove your personal lighting changes?","Reset",[&w]{w.state().reset_adjust(w);});
        else if(id=="env-land-parcel" || id=="env-land-region"){land=id=="env-land-region" ? Target::region : Target::parcel;close_picker();land_dirty=true;}
        else if(id=="env-land-choose-day")open_picker(w,-1);
        else if(id.starts_with("env-land-choose-") && id.size()==17)open_picker(w,id.back()-'0');
        else if(id=="env-land-customize"){if(w.services_.edit_shared)w.services_.edit_shared(land);}
        else if(id=="env-land-remove")land_remove(w);
        else if(id=="env-land-altitudes-default")staged(w,1).altitudes=env::Vec3{1000,2000,3000};
        else if(id=="env-land-apply")land_apply(w);
    }
    void changed(EnvironmentWindow& w,Rml::Event& event,Rml::Element* target) {
        const auto& id=target->GetId();
        if(!id.starts_with("env-"))return; // the time sliders are Ui's
        auto* c=w.services_.control;
        if(id=="env-search"){search=event.GetParameter<Rml::String>("value","");list_dirty=true;return;}
        if(id=="env-land-picker-search"){picker_search=event.GetParameter<Rml::String>("value","");if(picker!=-2)build_picker(w);return;}
        const bool on=target->HasAttribute("checked");
        if(id=="env-pause-clouds"){if(c)c->set_clouds_paused(on);return;}
        if(id=="env-shared-teleport"){if(c)c->set_shared_after_teleport(on);return;}
        if(id=="env-keep-relog"){if(c)c->set_keep_after_relog(on);return;}
        const float value=event.GetParameter<float>("value",0.f);
        if(id=="env-land-length" || id=="env-land-offset") {
            // Back at what the land has: nothing to change.
            const auto shared=c ? c->shared() : env::Control::Shared{};
            const auto* shown=land==Target::region || !shared.parcel ? shared.region.get() : shared.parcel.get();
            auto& d=staged(w,land_index());
            if(id=="env-land-length") {
                const float now=float(shown ? shown->day_length : env::default_day_length)/3600.f;
                if(std::abs(value-now)<.01f)d.length.reset();else d.length=value;
            } else {
                const float now=offset_hours(shown ? shown->day_offset : env::default_day_offset);
                if(std::abs(value-now)<.01f)d.offset.reset();else d.offset=value;
            }
            return;
        }
        for(int t=2;t<5;++t)if(id==std::format("env-land-altitude-{}",t)){set_altitude(w,t,value);return;}
        if(target->HasAttribute("data-field")) {
            const auto index=std::size_t(target->GetAttribute<int>("data-field",-1));
            const auto part=std::size_t(std::clamp(target->GetAttribute<int>("data-part",0),0,2));
            if(index>=rows.size())return;
            const auto& row=rows[index];const auto& f=*row.field;
            const bool log=row.log && (f.control==fld::Control::slider || f.control==fld::Control::pad);
            const float v=log ? from_log(f,value) : value;
            set_values(w,index,[&](fld::Values& values){values[part]=v;});
        }
    }
    bool key(EnvironmentWindow& w,unsigned message,std::uintptr_t key) {
        if(!w.document_ || !w.window_ || !w.window_->IsOpen() || (message!=wm_keydown && message!=wm_keyup))return false;
        if(key!=vk_return && key!=vk_escape)return false;
        auto* context=w.document_->GetContext();auto* focus=context ? context->GetFocusElement() : nullptr;
        auto* search_e=get("env-search");auto* picker_e=get("env-land-picker-search");
        if(!focus || (focus!=search_e && focus!=picker_e))return false;
        if(message!=wm_keydown)return true;
        if(focus==search_e) {
            // Escape clears the search, then leaves the field; Enter leaves it.
            if(key==vk_escape && !search.empty()){search.clear();field_text(search_e,"");list_dirty=true;}
            else w.document_->Focus();
        } else if(key==vk_return && !picker_items.empty())pick(w,0);
        else {close_picker();w.document_->Focus();}
        return true;
    }
};

EnvironmentWindow::View& EnvironmentWindow::state() {if(!view_)view_=std::make_shared<View>();return *view_;}

Rml::Element* EnvironmentWindow::element(const char* id) const {return view_ ? view_->get(id) : nullptr;}

bool EnvironmentWindow::bind(Rml::ElementDocument* document) {
    auto& v=state();
    document_=nullptr;window_=nullptr;v.elements.clear();v.texts.clear();v.values.clear();v.rows.clear();
    auto* window=document ? dynamic_cast<UiWindow*>(document->GetElementById("environment")) : nullptr;
    if(!window)return false;
    for(const char* id:required) {
        auto* e=window->QuerySelector(Rml::String("#")+id);
        if(!e){v.elements.clear();return false;}
        v.elements.emplace(id,e);
    }
    document_=document;window_=window;
    for(const char* type:{"click","dblclick","change","windowclose"})window_->AddEventListener(type,this);
    v.build_rows(*this);
    // What the window showed before a reload shows again.
    v.show_tab(v.tab);v.show_filters();v.field_text(v.get("env-search"),v.search);
    v.list_revision=~0ull;v.land_revision=~0ull;v.picker=-2;v.was_open=false;v.status.clear();
    return true;
}

void EnvironmentWindow::open(std::optional<Tab> tab) {
    auto& v=state();
    if(tab)v.show_tab(*tab);
    if(!window_)return;
    if(!window_->IsOpen())window_->SetOpen(true);
    window_->Activate();
}

void EnvironmentWindow::close() {
    auto& v=state();v.close_menus();v.close_picker();
    if(window_ && window_->IsOpen())window_->SetOpen(false);
}

bool EnvironmentWindow::is_open() const {return window_ && window_->IsOpen();}

std::string EnvironmentWindow::pick_name(environment::Kind kind) {
    auto& v=state();
    if(v.waiting && v.waiting->kind==kind)return v.waiting->name;
    return v.picks[std::size_t(kind)].empty() ? std::string{} : v.pick_names[std::size_t(kind)];
}
void EnvironmentWindow::step_pick(environment::Kind kind,int direction) {state().step(*this,kind,direction);}
bool EnvironmentWindow::showing_time() const {return is_open() && view_ && view_->tab==Tab::now;}

void EnvironmentWindow::show_tab(Tab tab) {state().show_tab(tab);}

void EnvironmentWindow::show_items(std::optional<environment::Kind> kind) {
    auto& v=state();
    v.kind=kind;v.search.clear();v.field_text(v.get("env-search"),"");v.show_filters();v.list_dirty=true;
    open(Tab::inventory);
}

void EnvironmentWindow::update(const State& shown) {state().update(*this,shown);}

bool EnvironmentWindow::apply_failed(const std::string& asset,const std::string& error) {return state().apply_failed(asset,error) && is_open();}

bool EnvironmentWindow::key(unsigned message,std::uintptr_t key) {return view_ && view_->key(*this,message,key);}

void EnvironmentWindow::ProcessEvent(Rml::Event& event) {state().event(*this,event);}
}
