#include "ui.h"
#include "ui_elements.h"
#include "environment_control.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <string>
#include <vector>
namespace prism {
namespace {
std::string escape(std::string_view text) {
    std::string out;
    for(char c:text) switch(c) {
        case '&':out+="&amp;";break;
        case '<':out+="&lt;";break;
        case '>':out+="&gt;";break;
        case '{':out+="&#123;";break;
        case '}':out+="&#125;";break;
        case '\"':out+="&quot;";break;
        case '\'':out+="&#39;";break;
        default:out+=c;
    }
    return out;
}
std::string shown(KeyChord chord) {const auto text=key_text(chord);return text.empty() ? std::string("\xE2\x80\x94") : escape(text);}
// Categories in page order; any other category follows in the order its first action was added.
constexpr const char* category_order[]{"Movement","Camera","Windows","View","World","Environment","Photo","Inventory","Build","Communication","Developer"};
}

void Ui::bind_keys(Keymap& keymap) {
    keymap_=&keymap;keybindings_revision_=~0ull;
    using Scope=Keymap::Scope;
    constexpr std::uint8_t ctrl=KeyChord::ctrl,shift=KeyChord::shift,alt=KeyChord::alt;
    const auto add=[&](const char* id,const char* label,const char* category,KeyChord key,Scope scope,std::function<bool()> when,std::function<void()> run) {
        keymap.add({.id=id,.label=label,.category=category,.fallback=key,.scope=scope,.when=std::move(when)},std::move(run),this);
    };
    // Shortcuts wait for login (or a preview) and give way to text being composed in an IME; most give way to the
    // teleport-error and friend-request dialogs too.
    const auto ready=[this]{return hud_visible() && !ime_.IsComposing();};
    const auto no_error=[this,ready]{return ready() && !teleport_error_document_;};
    const auto no_dialog=[this,ready]{return ready() && !teleport_error_document_ && !friend_request_document_;};
    // Developer keys work only while Settings shows the Dev menu.
    const auto developer=[this]{return !ime_.IsComposing() && kept_element("show-dev-menu")->HasAttribute("checked");};

    add("movement.sit","Sit or stand","Movement",{'S',alt|shift},Scope::world,{},[this]{toggle_sit_anywhere();});

    add("window.inventory","Inventory","Windows",{'I'},Scope::world,ready,[this]{
        if(restore_window("inventory"))return;
        inventory_visible_=!inventory_visible_;apply_settings();
        if(!inventory_visible_)
            for(const char* id:{"inventory-upload-menu","inventory-create-menu","inventory-item-menu","inventory-display-menu","inventory-filter-menu"})kept_element(id)->SetClass("gone",true);
    });
    add("window.outfits","Outfits","Windows",{'O'},Scope::world,ready,[this]{if(restore_window("outfits"))return;outfits_visible_=!outfits_visible_;outfits_refresh_={};apply_settings();});
    add("window.world_map","World map","Windows",{'M',ctrl},Scope::global,no_error,[this]{
        if(restore_window("world-map"))return;
        if(world_map_.open) {close_world_map();static_cast<UiWindow*>(kept_element("world-map"))->SetOpen(false);}
        else open_world_map();
    });
    add("window.minimap","Mini-map","Windows",{'M',ctrl|shift},Scope::global,ready,[this]{show_minimap(!minimap_.wanted);});
    // In a script or notecard the key finds in the text instead.
    add("window.search","Search","Windows",{'F',ctrl},Scope::global,[this,no_dialog]{
        if(!no_dialog())return false;
        for(auto* element=context_->GetFocusElement();element;element=element->GetParentNode())if(element->GetTagName()=="prism-code-editor")return false;
        return true;
    },[this]{open_search();});
    add("window.chat_history","Chat history","Windows",{'H',ctrl},Scope::global,no_dialog,[this]{toggle_chat_history();});
    add("window.settings","Settings","Windows",{'P',ctrl},Scope::global,no_error,[this]{open_settings();});
    add("window.close","Close window","Windows",{'W',ctrl},Scope::global,no_dialog,[this]{close_windows(false);});
    add("window.close_all","Close all windows","Windows",{'W',ctrl|shift},Scope::global,no_dialog,[this]{close_windows(true);});

    add("camera.controls","Camera controls","Camera",{'C',ctrl|shift},Scope::global,ready,[this]{toggle_camera_controls();});

    add("view.interface","Hide interface","View",{VK_F1,ctrl|alt},Scope::global,{},[this]{set_interface_hidden(!interface_hidden_);});
    add("view.huds","Hide HUD attachments","View",{VK_F2,ctrl|alt},Scope::global,{},[this]{huds_hidden_=!huds_hidden_;});
    add("view.show_transparent","Show transparent","View",{'T',ctrl|alt},Scope::global,[this]{return hud_visible();},[this]{toggle_show_transparent();});

    add("world.home","Teleport home","World",{'H',ctrl|shift},Scope::global,ready,[this]{teleport_home();});
    // Second Life's World > Environment shortcuts.
    add("environment.region","Shared","Environment",{'X',ctrl|shift},Scope::global,ready,[this]{choose_time_of_day(std::nullopt);});
    add("environment.sunrise","Sunrise","Environment",{'O',ctrl|shift},Scope::global,ready,[this]{choose_time_of_day(lighting::Preset::sunrise);});
    add("environment.midday","Midday","Environment",{'Y',ctrl|shift},Scope::global,ready,[this]{choose_time_of_day(lighting::Preset::midday);});
    add("environment.midday_legacy","Midday (Legacy)","Environment",{'T',ctrl|shift},Scope::global,ready,[this]{if(choose_environment())environment().apply_local_asset(std::string(environment::Control::legacy_midday_asset),environment::Kind::sky,"Midday (Legacy)");});
    add("environment.sunset","Sunset","Environment",{'N',ctrl|shift},Scope::global,ready,[this]{choose_time_of_day(lighting::Preset::sunset);});
    add("environment.midnight","Midnight","Environment",{'Z',ctrl|shift},Scope::global,ready,[this]{choose_time_of_day(lighting::Preset::midnight);});

    // Photo mode (ui_photo.cpp). All but the first only while it is open: F flies and Space stops otherwise.
    add("photo.mode","Photo mode","Photo",{'S',ctrl|shift},Scope::global,no_dialog,[this]{if(photo_mode())close_photo_mode();else open_photo_mode();});
    const auto in_photo=[this,no_dialog]{return photo_mode() && no_dialog();};
    add("photo.shutter","Take photo","Photo",{VK_SPACE},Scope::world,in_photo,[this]{take_photo();});
    add("photo.freeze","Freeze world","Photo",{'F'},Scope::world,in_photo,[this]{toggle_world_freeze();});
    add("photo.guides","Guides","Photo",{'G'},Scope::world,in_photo,[this]{cycle_photo_guide();});
    add("photo.backdrop","Transparent background","Photo",{'B'},Scope::world,in_photo,[this]{toggle_photo_backdrop();});
    add("photo.controls","Hide controls","Photo",{VK_TAB},Scope::world,in_photo,[this]{toggle_photo_controls();});
    add("photo.leave","Leave photo mode","Photo",{VK_ESCAPE},Scope::global,in_photo,[this]{close_photo_mode();});

    // The inventory's selection to Trash (or out of Trash, after asking); Shift+D is an alternate, as an action has one key.
    add("inventory.upload_image","Upload image","Inventory",{'U',ctrl},Scope::global,no_dialog,[this]{open_texture_upload();});
    add("inventory.delete","Delete item","Inventory",{VK_DELETE},Scope::inventory,{},[this]{inventory_delete_hotkey();});
    add("inventory.delete_alternate","Delete item (alternate)","Inventory",{'D',shift},Scope::inventory,{},[this]{inventory_delete_hotkey();});
    add("inventory.duplicate","Duplicate item","Inventory",{'D',ctrl},Scope::inventory,[this]{return bool(inventory_model_);},[this]{if(const auto targets=inventory_key_targets();!targets.empty())inventory_duplicate(targets);});

    // The items selected in the Build window's Contents tab, not the object they are in.
    add("build.contents_delete","Delete contents item","Build",{VK_DELETE},Scope::contents,{},[this]{build_contents_menu_action("build-contents-menu-delete");});
    add("build.contents_rename","Rename contents item","Build",{VK_F2},Scope::contents,{},[this]{build_contents_menu_action("build-contents-menu-rename");});

    add("build.create","Create","Build",{'B',ctrl},Scope::world,ready,[this]{start_create();});
    add("build.link","Link","Build",{'L',ctrl},Scope::build,[this]{return bool(build_link_);},[this]{build_link_(false);});
    add("build.unlink","Unlink","Build",{'L',ctrl|shift},Scope::build,[this]{return bool(build_link_);},[this]{build_link_(true);});
    add("build.duplicate","Duplicate","Build",{'D',ctrl},Scope::build,[this]{return bool(build_duplicate_);},[this]{build_duplicate_();});

    add("debug.frame_rate","Frame-rate graph","Developer",{VK_F3},Scope::global,developer,[this]{show_frame_rate(!fps_visible_);});
    add("debug.capture","Performance capture","Developer",{VK_F4},Scope::global,developer,[this]{toggle_performance_capture();});
    add("debug.streaming","Asset streaming","Developer",{VK_F5},Scope::global,developer,[this]{if(restore_window("streaming"))return;streaming_visible_=!streaming_visible_;next_streaming_refresh_={};apply_settings();});
    add("debug.resource_monitor","Resource monitor","Developer",{VK_F6},Scope::global,developer,[this]{if(restore_window("resource-monitor"))return;set_resource_monitor_open(!monitor_visible_);});
    add("debug.element_picker","Element picker","Developer",{VK_F10},Scope::global,developer,[this]{toggle_element_picker();});
}

void Ui::bind_keybindings(Rml::ElementDocument* document) {
    auto* rows=document->GetElementById("keybindings-rows");
    for(const char* type:{"click","dblclick"})rows->AddEventListener(type,this);
    document->GetElementById("keybindings-reset")->AddEventListener("click",this);
}

void Ui::render_keybindings() {
    auto* rows=kept_element("keybindings-rows");
    if(!rows || !keymap_)return;
    // Actions are added at startup; once their rows exist only the rows' contents change.
    if(rows->GetAttribute<int>("data-count",-1)!=int(keymap_->size())) {
        std::vector<std::string> categories(std::begin(category_order),std::end(category_order));
        for(Keymap::Handle h=0;h<keymap_->size();++h)
            if(std::ranges::find(categories,keymap_->action(h).category)==categories.end())categories.push_back(keymap_->action(h).category);
        std::string rml;
        for(const auto& category:categories) {
            std::string section;
            for(Keymap::Handle h=0;h<keymap_->size();++h)
                if(keymap_->action(h).category==category)
                    section+="<div id=\"key-row-"+std::to_string(h)+"\" class=\"key-row\" data-key=\""+std::to_string(h)+"\"></div>";
            if(!section.empty())rml+="<div"+std::string(category=="Developer" ? " id=\"keys-developer\"" : "")+" class=\"settings-section\"><h2>"+escape(category)+"</h2><div class=\"settings-card\">"+section+"</div></div>";
        }
        rows->SetInnerRML(rml);rows->SetAttribute("data-count",int(keymap_->size()));
        if(auto* developer=kept_element("keys-developer"))developer->SetClass("gone",!kept_element("show-dev-menu")->HasAttribute("checked"));
    }
    for(Keymap::Handle h=0;h<keymap_->size();++h)render_keybinding_row(h);
}

void Ui::render_keybinding_row(Keymap::Handle h) {
    auto* row=keymap_ && h<keymap_->size() ? kept_element("key-row-"+std::to_string(h)) : nullptr;
    if(!row)return;
    const auto& action=keymap_->action(h);const auto chord=keymap_->chord(h);
    const bool listening=keymap_->listening_to()==h,changed=chord!=action.fallback;
    row->SetClass("listening",listening);row->SetClass("changed",changed);row->SetClass("stolen",h==keybindings_stolen_ && !chord);
    row->SetInnerRML("<span class=\"key-action\">"+escape(action.label)+"</span><span class=\"key-binding\">"+(listening ? std::string("Press a key") : shown(chord))+
                     "</span><span class=\"key-default\">"+shown(action.fallback)+"</span><button class=\"setting-reset key-reset\">Reset</button>");
}

void Ui::refresh_shortcut_labels() {
    if(!keymap_ || !document_)return;
    const auto key=[this](const Rml::String& id) {const auto h=keymap_->find(id);return h==Keymap::none ? std::string() : key_text(keymap_->chord(h));};
    // Menus name their action's key, <span class="menu-shortcut" data-action="window.settings">; buttons whose tooltip is
    // the key carry class key-title and data-action.
    Rml::ElementList labels;document_->GetElementsByClassName(labels,"menu-shortcut");
    for(auto* label:labels) {
        const auto id=label->GetAttribute<Rml::String>("data-action","");
        if(id.empty())continue;
        const auto text=escape(key(id));
        if(label->GetInnerRML()!=text)label->SetInnerRML(text);
    }
    Rml::ElementList titled;document_->GetElementsByClassName(titled,"key-title");
    for(auto* element:titled)
        if(const auto id=element->GetAttribute<Rml::String>("data-action","");!id.empty())element->SetAttribute("title",key(id));
}

bool Ui::keybindings_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();
    if(!current || !keymap_)return false;
    const auto id=current->GetId();
    if(id=="keybindings-reset") {
        if(event.GetType()=="click") {keymap_->stop_listening();keymap_->reset_all();keybindings_stolen_=Keymap::none;}
        return true;
    }
    if(id!="keybindings-rows")return false;
    auto* target=event.GetTargetElement();auto* row=target;
    while(row && row!=current && !row->IsClassSet("key-row"))row=row->GetParentNode();
    if(!row || row==current)return true;
    const auto h=Keymap::Handle(row->GetAttribute<int>("data-key",-1));
    if(h>=keymap_->size() || event.GetParameter<int>("button",0)!=0)return true;
    // A changed row shows Reset while hovered; it puts the default back and is no part of a double-click.
    bool reset=false;
    for(auto* cell=target;cell && cell!=row;cell=cell->GetParentNode())reset=reset || cell->IsClassSet("key-reset");
    if(reset) {
        if(event.GetType()=="click" && row->IsClassSet("changed"))keybindings_stolen_=keymap_->reset(h);
        return true;
    }
    if(event.GetType()=="dblclick") {
        keymap_->listen(h,[this,h](std::optional<KeyChord> chord) {
            if(chord)keybindings_stolen_=keymap_->bind(h,*chord);
            render_keybinding_row(h);
        });
        render_keybinding_row(h);
    }
    return true;
}

}
