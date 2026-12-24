#include "ui.h"
#include "agent_control.h"
#include "agent_settings.h"
#include "graphics_notice.h"
#include "graphics_presets.h"
#include "string_utils.h"
#include "rlv_chat.h"
#include "rlv_parts.h"
#include "session_gate.h"
#include "ui_elements.h"
#include "ui_look_targets.h"
#include "spell_check.h"
#include "ui_color_picker.h"
#include "ui_code_editor.h"
#include "ui_script_editor.h"
#include "ui_notecard_editor.h"
#include "environment_control.h"
#include "ui_environment.h"
#include "ui_environment_editor.h"
#include "ui_day_timeline.h"
#include "performance_capture.h"
#include "user_prefs.h"
#include "inventory.h"
#include "camera.h"
#include "hover_text.h"
#include "avatar_hud.h"
#include "parcel_music.h"
#include "sky_lighting.h"
#include "memory_budget.h"
#include <shellapi.h>
#include <iostream>

#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/ElementText.h>
#include <objbase.h>

#include <fstream>
#include <iterator>
#include <algorithm>
#include <cmath>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <format>
#include <chrono>
#include <stdexcept>
#include <thread>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace prism {
using session::InventoryTab;
namespace {
struct NameplateText {std::string group,display,username;};
NameplateText nameplate_text(const avatar::NameplateAnchor& anchor,const std::optional<session::AvatarName>& resolved) {
    const auto folded=[](std::string value) {for (auto& c:value) c=char(std::tolower(static_cast<unsigned char>(c)));return value;};
    std::string legacy=anchor.first;
    if (!anchor.last.empty() && folded(anchor.last)!="resident") {if (!legacy.empty()) legacy+=' ';legacy+=anchor.last;}
    NameplateText out{anchor.title,resolved && !resolved->display.empty()?resolved->display:legacy,
                      resolved && !resolved->username.empty()?resolved->username:std::string{}};
    if (resolved && !resolved->display.empty() && out.username.empty()) out.username=legacy;
    if (out.display.empty()) {out.display=std::move(out.username);out.username.clear();}
    if (folded(out.display)==folded(out.username)) out.username.clear();
    return out;
}
// Keep the virtual list stride in sync with .inventory-row in inventory.rcss.
constexpr unsigned inventory_folder_height=22, inventory_item_height=24;
void reveal_inventory_row(Rml::Element& pane,std::size_t index,float row_height)
{
    const float top=pane.GetBox().GetEdge(Rml::BoxArea::Padding,Rml::BoxEdge::Top)+index*row_height;
    const float scroll=pane.GetScrollTop(), height=pane.GetClientHeight();
    if (top<scroll || top+row_height>scroll+height)
        pane.SetScrollTop(top<scroll?top:top+row_height-height);
}
constexpr const char* emoji_controls[]{"chat-emoji","dm-emoji"};

void show_emoji_picker(Rml::Element* control,bool open)
{
    control->GetChild(0)->SetAttribute("aria-expanded",open?"true":"false");
    control->GetChild(1)->SetClass("gone",!open);
}
Rml::Element* dm_control(UiWindow* window,const char* id)
{
    // Kept for each window. GetElementById is a breadth-first search, so finding a control that follows the history
    // queued every row of the conversation, and the typing line, the fold and the scroll each ask on every frame: 3% of
    // the main thread with one long conversation open (2026-12-20).
    static std::unordered_map<UiWindow*,std::vector<std::pair<const char*,Rml::ObserverPtr<Rml::Element>>>> kept;
    auto& controls=kept[window];
    for (auto& [name,element]:controls) if (std::strcmp(name,id)==0) {
        if (auto* found=element.get();found && found->GetOwnerDocument()==window->GetOwnerDocument()) return found;
        auto* found=window->GetElementById(std::string(id)+window->GetId().substr(std::string_view("dm-live").size()));
        element=found ? found->GetObserverPtr() : Rml::ObserverPtr<Rml::Element>{};
        return found;
    }
    auto* found=window->GetElementById(std::string(id)+window->GetId().substr(std::string_view("dm-live").size()));
    if (found) {
        if (kept.size()>64) {kept.clear();kept[window].emplace_back(id,found->GetObserverPtr());} // closed windows' entries
        else controls.emplace_back(id,found->GetObserverPtr());
    }
    return found;
}

std::optional<session::Uuid> dm_peer(const Rml::Element* element)
{
    for (;element;element=element->GetParentNode()) {
        if (element->HasAttribute("data-dm-peer"))
            return session::parse_uuid(element->GetAttribute<Rml::String>("data-dm-peer",""));
    }
    return {};
}
const char* inventory_folder_icon(std::int64_t type,bool open)
{
    switch (type) {
    case 14: return open?"inventory-icons/prism/Inv_TrashOpen.png":"inventory-icons/prism/Inv_TrashClosed.png";
    case 16: return open?"inventory-icons/prism/Inv_LostOpen.png":"inventory-icons/prism/Inv_LostClosed.png";
    case 47: return open?"inventory-icons/prism/Inv_LookFolderOpen.png":"inventory-icons/prism/Inv_LookFolderClosed.png";
    case 53: return open?"inventory-icons/prism/Inv_SysOpen.png":"inventory-icons/prism/Inv_SysClosed.png";
    case 54: return open?"inventory-icons/prism/Inv_StockFolderOpen.png":"inventory-icons/prism/Inv_StockFolderClosed.png";
    case 55: return open?"inventory-icons/prism/Inv_VersionFolderOpen.png":"inventory-icons/prism/Inv_VersionFolderClosed.png";
    default: return session::protected_inventory_folder(type) ? (open?"inventory-icons/prism/Inv_SysOpen.png":"inventory-icons/prism/Inv_SysClosed.png") : "inventory-icons/folder.png";
    }
}
// Short attachment point names for item rows ("right hand", "nose"), by avatar_lad.xml point id.
std::string attachment_point_label(unsigned id) {
    static constexpr std::array<const char*,56> names{"",
        "chest","skull","left shoulder","right shoulder","left hand","right hand","left foot","right foot","spine","pelvis",
        "mouth","chin","left ear","right ear","left eye","right eye","nose","right upper arm","right forearm","left upper arm",
        "left forearm","right hip","right upper leg","right lower leg","left hip","left upper leg","left lower leg","stomach","left pec","right pec",
        "HUD center 2","HUD top right","HUD top","HUD top left","HUD center","HUD bottom left","HUD bottom","HUD bottom right","neck","avatar center",
        "left ring finger","right ring finger","tail base","tail tip","left wing","right wing","jaw","alt left ear","alt right ear","alt left eye",
        "alt right eye","tongue","groin","left hind foot","right hind foot"};
    return id<names.size()?names[id]:std::string{};
}
const char* inventory_item_icon(const session::InventoryItem& item) {
    const auto& t=item.type;
    if (t=="texture" || t=="0") return item.inventory_type=="snapshot" || item.inventory_type=="15" ? "inventory-icons/prism/Inv_Snapshot.png" : "inventory-icons/prism/Inv_Texture.png";
    if (t=="sound" || t=="1") return "inventory-icons/prism/Inv_Sound.png";
    if (t=="callcard" || t=="2") return "inventory-icons/prism/Inv_CallingCard.png";
    if (t=="landmark" || t=="3") return "inventory-icons/prism/Inv_Landmark.png";
    if (t=="script" || t=="4" || t=="lsltext" || t=="10" || t=="lslbyte" || t=="11")
        return (item.flags & 0xff)==1 ? "inventory-icons/prism/Inv_Script_Luau.png" : "inventory-icons/prism/Inv_Script.png";
    if (t=="clothing" || t=="5" || t=="bodypart" || t=="13") {
        constexpr const char* icons[]{"inventory-icons/prism/Inv_BodyShape.png","inventory-icons/prism/Inv_Skin.png","inventory-icons/prism/Inv_Hair.png","inventory-icons/prism/Inv_Eye.png","inventory-icons/prism/Inv_Shirt.png","inventory-icons/prism/Inv_Pants.png","inventory-icons/prism/Inv_Shoe.png","inventory-icons/prism/Inv_Socks.png","inventory-icons/prism/Inv_Jacket.png","inventory-icons/prism/Inv_Gloves.png","inventory-icons/prism/Inv_Undershirt.png","inventory-icons/prism/Inv_Underpants.png","inventory-icons/prism/Inv_Skirt.png","inventory-icons/prism/Inv_Alpha.png","inventory-icons/prism/Inv_Tattoo.png","inventory-icons/prism/Inv_Physics.png","inventory-icons/prism/Inv_Universal.png"};
        const auto subtype=item.flags & 0xff; return subtype<std::size(icons) ? icons[subtype] : (t=="bodypart" || t=="13" ? "inventory-icons/prism/Inv_Skin.png" : "inventory-icons/prism/Inv_Clothing.png");
    }
    if (t=="object" || t=="6") return (item.flags & 0x200000) ? "inventory-icons/prism/Inv_Object_Multi.png" : "inventory-icons/prism/Inv_Object.png";
    if (t=="notecard" || t=="7") return "inventory-icons/prism/Inv_Notecard.png";
    if (t=="animatn" || t=="20") return "inventory-icons/prism/Inv_Animation.png";
    if (t=="gesture" || t=="21") return "inventory-icons/prism/Inv_Gesture.png";
    if (t=="link" || t=="24") return "inventory-icons/prism/Inv_LinkItem.png";
    if (t=="link_f" || t=="25") return "inventory-icons/prism/Inv_LinkFolder.png";
    if (t=="mesh" || t=="49") return "inventory-icons/prism/Inv_Mesh.png";
    if (t=="settings" || t=="56") {
        switch (item.flags & 0xff) { case 0: return "inventory-icons/prism/Inv_SettingsSky.png"; case 1: return "inventory-icons/prism/Inv_SettingsWater.png"; case 2: return "inventory-icons/prism/Inv_SettingsDay.png"; default: return "inventory-icons/prism/Inv_Settings.png"; }
    }
    if (t=="material" || t=="57") return "inventory-icons/prism/Inv_Material.png";
    return "inventory-icons/prism/Inv_UnknownObject.png";
}
// When an inventory entry was made, as MM/DD/YY in local time; blank when the server gave no date.
std::string inventory_date(std::int64_t seconds) {
    const auto time=static_cast<std::time_t>(seconds);std::tm local{};char text[16];
    return seconds>0 && localtime_s(&local,&time)==0 && std::strftime(text,sizeof text,"%m/%d/%y",&local) ? std::string(text) : std::string{};
}
struct TogglePreference { const char* control; const char* key; bool default_value; };
constexpr TogglePreference toggle_preferences[] = {
    {"reduce-motion","interface.reduce_motion",false},
    {"reduce-transparency","interface.reduce_transparency",false},
    {"shoulder-camera","camera.shoulder",true},
    {"right-click-transparent","interaction.right_click_transparent",true},
    {"sun-shadows","graphics.sun_shadows",true},
    {"contact-shadows","graphics.contact_shadows",true},
    {"projector-shadow-soft","graphics.shadows.projector_soft",true},
    {"shadow-cache-middle","graphics.shadows.cache_middle",true},
    {"projector-shadow-contact","graphics.shadows.projector_contact",true},
    {"reflection-probes","graphics.reflection_probes",true},
    {"ambient-occlusion","graphics.ambient_occlusion.enabled",true},
    {"ssgi","graphics.ssgi.enabled",false},
    {"ssr","graphics.ssr.enabled",true},
    {"skin-shading","graphics.skin.enabled",true},
    {"skin-outfit","graphics.skin.outfit",true},
    {"skin-hair-shadows","graphics.skin.hair_shadows",true},
    {"hair-shading","graphics.hair.enabled",true},
    {"hair-styled","graphics.hair.styled",true},
    {"avatar-physics","graphics.avatar_physics.enabled",true},
    {"avatar-physics-others","graphics.avatar_physics.others",true},
    {"volumetric-fog","graphics.volumetric_fog.enabled",true},
    {"motion-blur","graphics.motion_blur.enabled",true},
    {"motion-blur-camera","graphics.motion_blur.camera",false},
    {"motion-blur-objects","graphics.motion_blur.objects",true},
    {"sun-flare","graphics.sun_flare.enabled",true},
    {"physical-sky","graphics.physical_sky",true},
    {"physical-sky-matched","graphics.physical_sky.matched",true},
    {"automatic-exposure","graphics.automatic_exposure",true},
    {"resolution-scaling","graphics.resolution_scaling",false},
    {"frame-generation","graphics.frame_generation",false},
    {"variable-rate-shading","graphics.variable_rate_shading",false},
    {"bloom-automatic","graphics.bloom.automatic",true},
    {"hdr","graphics.hdr.enabled",true},
    {"vsync","graphics.vsync",true},
    {"water-nearby-reflections","graphics.water.nearby_reflections",true},
    {"water-planar-reflections","graphics.water.planar_reflections",true},
    {"water-cloud-reflections","graphics.water.cloud_reflections",true},
    {"parcel-music-autoplay","audio.parcel_autoplay",false},
    {"now-playing-show","audio.now_playing",true},
    {"message-sounds","audio.message_sounds",true},
    {"show-look-targets","debug.show_look_targets",false},
    {"show-dev-menu","interface.show_dev_menu",false},
    {"rlv-enabled","interface.rlv",false},
    {"render-thread","graphics.render_thread",true},
    {"inventory-show-dates","inventory.show_dates",false},
    {"inventory-folders-by-name","inventory.folders_by_name",true},
    {"nameplate-self","nameplates.self",true},
    {"nameplate-others","nameplates.others",true},
    {"nameplate-friends","nameplates.friends_only",false},
    {"group-title-show-mine","nameplates.show_my_group",true},
    {"group-title-show-others","nameplates.show_others_groups",true},
    {"link-previews","chat.link_previews",true}
};
Rml::String graphics_value(float value) {char buffer[32];std::snprintf(buffer,sizeof(buffer),"%g",value);return buffer;}
// Settings > Audio sliders besides music, in Ui::audio_volumes_ order.
constexpr std::array<const char*,5> audio_volume_ids{"audio-master-volume","audio-sfx-volume","audio-gesture-volume","audio-voice-volume","audio-ui-volume"};
constexpr std::array<const char*,5> audio_mute_ids{"audio-master-mute","audio-sfx-mute","audio-gesture-mute","audio-voice-mute","audio-ui-mute"};
constexpr std::array<const char*,5> audio_mute_keys{"audio.master_muted","audio.sfx_muted","audio.gesture_muted","audio.voice_muted","audio.ui_muted"};
constexpr std::array<const char*,5> audio_volume_keys{"audio.master_volume","audio.sfx_volume","audio.gesture_volume","audio.voice_volume","audio.ui_volume"};
Rml::String slider_value(float value) {char buffer[32];std::snprintf(buffer,sizeof(buffer),"%.2f",value);return buffer;}
// Settings > Audio: the percentage beside a volume slider.
Rml::String percent_value(float value) {return std::to_string(int(std::lround(std::clamp(value,0.f,1.f)*100.f)))+"%";}
Rml::String shadow_value(const ShadowControl& control,float value) {return control.whole ? Rml::String(std::to_string(std::lround(value))) : slider_value(value);}
// The text beside a shadow slider: its value, or a name where the number means one.
Rml::String shadow_label(const ShadowControl& control,float value) {
    if(control.member==&ShadowSettings::projector_quality)return std::lround(value)<=0 ? "Low" : std::lround(value)==1 ? "Medium" : "High";
    if(control.member==&ShadowSettings::projectors && std::lround(value)==0)return "Off";
    if(control.member==&ShadowSettings::detail_range && value<1)return "Off";
    if(control.member==&ShadowSettings::sun_step && value<=0)return "Off";
    return shadow_value(control,value);
}
Rml::String skin_value(const SkinControl& control,float value) {return control.whole ? Rml::String(std::to_string(std::lround(value))) : slider_value(value);}
// The Global illumination and Reflections pages' sliders (screen_space_settings.h).
template<class Control> Rml::String screen_value(const Control& control,float value) {return control.whole ? Rml::String(std::to_string(std::lround(value))) : slider_value(value);}
// Clouds page: the layer's height and thickness in whole metres, the rest as multipliers.
Rml::String cloud_value(const CloudControl& control,float value) {return control.maximum>100 ? Rml::String(std::to_string(std::lround(value))) : slider_value(value);}
// The Clouds page as saved; anything missing or malformed takes its default.
void load_cloud_settings(CloudSettings& clouds) {
    for(const auto& control:cloud_controls)clouds.*control.member=UserPrefs::Get(control.key,control.fallback);
    clouds.mode=cloud_mode(UserPrefs::Get<std::string>("graphics.clouds.mode","")).value_or(CloudSettings{}.mode);
    clouds.quality=cloud_quality(UserPrefs::Get<std::string>("graphics.clouds.quality","")).value_or(CloudSettings{}.quality);
    clouds=bounded_cloud_settings(clouds);
}
void save_cloud_settings(const CloudSettings& clouds) {
    for(const auto& control:cloud_controls)UserPrefs::Save(control.key,clouds.*control.member);
    UserPrefs::Save("graphics.clouds.mode",std::string(cloud_mode_names[unsigned(clouds.mode)]));
    UserPrefs::Save("graphics.clouds.quality",std::string(cloud_quality_names[unsigned(clouds.quality)]));
}
// The Rez effect page as saved; anything missing or malformed takes its default.
void load_rez_settings(RezSettings& rez) {
    for(const auto& control:rez_controls)rez.*control.member=UserPrefs::Get(control.key,control.fallback);
    rez.style=rez_style(UserPrefs::Get<std::string>("graphics.rez.style","")).value_or(RezSettings{}.style);
    rez=bounded_rez_settings(rez);
}
void save_rez_settings(const RezSettings& rez) {
    for(const auto& control:rez_controls)UserPrefs::Save(control.key,rez.*control.member);
    UserPrefs::Save("graphics.rez.style",std::string(rez_style_names[unsigned(rez.style)]));
}
constexpr auto camera_smoothing_key="camera.smoothing";
constexpr auto time_of_day_key="environment.time_of_day";
Rml::String time_of_day_menu(std::optional<lighting::Preset> preset) {return preset ? "menu-"+Rml::String(lighting::preset_name(*preset)) : "menu-region-environment";}
// The Dev menu's actions (ui/hud.rml) by the name agent control runs them under; Ui::run_dev_action does them.
struct DevActionItem {const char* id;const char* name;};
constexpr DevActionItem dev_action_items[]{{"menu-dev-toast-online","friend_toast_online"},{"menu-dev-toast-offline","friend_toast_offline"},{"menu-dev-toast-delivery","delivery_toast"},
                                           {"menu-dev-notification-object","object_notification"},
                                           {"menu-dev-rebuild-shaders","rebuild_shaders"},
                                           {"menu-dev-vram-limit","vram_limit"},{"menu-dev-ram-limit","ram_limit"},
                                           {"menu-dev-clear-windows","clear_window_geometry"},{"menu-dev-graphics-notice","graphics_notice"}};
// Dev > VRAM limit and RAM limit step through these (GB, 0: the machine's own) to stress the budgets.
constexpr std::uint64_t dev_vram_limits[]{0,4,6,8,12},dev_ram_limits[]{0,8,16,32};
template<std::size_t N> std::uint64_t next_dev_limit(const std::uint64_t (&steps)[N],std::uint64_t bytes) {
    for(std::size_t i=0;i+1<N;++i)if(bytes<=steps[i]<<30)return steps[i+1]<<30;
    return 0;
}
std::string dev_limit_label(std::uint64_t bytes) {return bytes ? std::to_string((bytes+(1ull<<29))>>30)+" GB" : "Off";}
constexpr const char* inventory_geometry_key = "windows.inventory.geometry";
constexpr std::pair<const char*, const char*> window_geometry_preferences[] = {
    {"inventory", inventory_geometry_key},
    {"outfits", "windows.outfits.geometry"},
    {"friends", "windows.friends.geometry"},
    {"groups", "windows.groups.geometry"},
    {"resource-monitor", "windows.resource_monitor.geometry"},
    {"minimap", "windows.minimap.geometry"},
    // Moved or resized, these open where they were left (Dev > Clear window positions forgets them all).
    {"settings", "windows.settings.geometry"},
    {"build", "windows.build.geometry"},
    {"shape-editor", "windows.shape_editor.geometry"},
    {"wearable-editor", "windows.wearable_editor.geometry"},
    {"physics-editor", "windows.physics_editor.geometry"},
    {"radar", "windows.radar.geometry"},
    {"environment", "windows.environment.geometry"},
    {"environment-editor", "windows.environment_editor.geometry"},
    {"search", "windows.search.geometry"},
    {"area-search", "windows.area_search.geometry"},
    {"world-map", "windows.world_map.geometry"},
    {"avatar-profile", "windows.profile.geometry"},
    {"notecard-editor", "windows.notecard_editor.geometry"},
    {"script-editor", "windows.script_editor.geometry"},
    {"object-contents", "windows.object_contents.geometry"},
    {"ao", "windows.ao.geometry"},
    {"poses", "windows.poses.geometry"},
    {"pose-studio", "windows.pose_studio.geometry"},
    {"camera-controls", "windows.camera_controls.geometry"},
    {"teleport-history", "windows.teleport_history.geometry"},
    {"money-history", "windows.money_history.geometry"},
    {"restrictions", "windows.restrictions.geometry"},
    {"chat-history-window", "windows.chat_history.geometry"},
};
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
const char* streaming_failure(streaming::Failure failure) {
    using enum streaming::Failure;
    switch(failure) {
    case none: return "Unknown";
    case unavailable: return "Unavailable";
    case invalid: return "Invalid";
    case unsupported: return "Unsupported";
    case too_large: return "Too large";
    case capacity: return "Capacity";
    case not_found: return "Not found";
    case access_denied: return "Access denied";
    case network: return "Network error";
    case timeout: return "Timeout";
    case tls: return "TLS error";
    case rate_limited: return "Rate limited";
    case server: return "Server error";
    case context_reset: return "Session reset";
    case service_stopped: return "Service stopped";
    case no_interest: return "No interest";
    case internal: return "Internal error";
    }
    return "Unknown";
}
}

bool UiSystem::LogMessage(Rml::Log::Type type, const Rml::String& message)
{
    // A warning while the document loads fails the load; it is printed so the log says which.
    if (loading && (type == Rml::Log::LT_WARNING || type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT)) {invalid = true; std::cerr << "RmlUi: " << message << std::endl;}
    return true;
}

void UiSystem::SetClipboardText(const Rml::String& text)
{
    auto* focused = context ? context->GetFocusElement() : nullptr;
    if (focused && focused->GetAttribute<Rml::String>("type","") == "password") return;
    SystemInterface_Win32::SetClipboardText(text);
}

Rml::TextureHandle UiProbeRenderer::LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source)
{
    if (!renderer_.valid_image(std::filesystem::path(RmlWin32::ConvertToUTF16(source)))) invalid = true;
    dimensions = {1,1};
    return 1;
}

Ui::Ui(HWND window, nvrhi::IDevice* device, const nvrhi::FramebufferInfo& framebuffer, unsigned width, unsigned height,
       std::filesystem::path document, session::Session* session, CredentialStore* credentials)
    : window_(window), session_(session), send_chat_([session](const std::string& message) { return session && session->send_local_chat(message); }),
      login_memory_(credentials), renderer_(device,framebuffer,document.parent_path()), probe_(renderer_), width_(width), height_(height), document_path_(std::move(document))
{
    const HRESULT com_result = CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    check(SUCCEEDED(com_result) || com_result == RPC_E_CHANGED_MODE, "UI COM initialization failed");
    com_owned_ = SUCCEEDED(com_result);
    system_.SetWindow(window_);
    Rml::SetSystemInterface(&system_);
    Rml::SetRenderInterface(&renderer_);
    Rml::SetTextInputHandler(&ime_);
    try {
        check(Rml::Initialise(), "RmlUi initialization failed");
        initialized_ = true;
        fade_instancer_=std::make_unique<UiFadeInstancer>();
        Rml::Factory::RegisterDecoratorInstancer("prism-fade",fade_instancer_.get());
        glass_instancer_ = std::make_unique<UiGlassInstancer>();
        Rml::Factory::RegisterDecoratorInstancer("prism-glass",glass_instancer_.get());
        button_instancer_ = std::make_unique<Rml::ElementInstancerGeneric<UiButton>>();
        Rml::Factory::RegisterElementInstancer("button",button_instancer_.get());
        chat_bubble_instancer_=std::make_unique<Rml::ElementInstancerGeneric<UiChatBubble>>();
        Rml::Factory::RegisterElementInstancer("prism-chat-bubble",chat_bubble_instancer_.get());
        window_instancer_ = std::make_unique<Rml::ElementInstancerGeneric<UiWindow>>();
        Rml::Factory::RegisterElementInstancer("prism-window",window_instancer_.get());
        Rml::XMLParser::RegisterNodeHandler("prism-window",Rml::MakeShared<UiWindowNodeHandler>());
        frame_graph_instancer_ = std::make_unique<Rml::ElementInstancerGeneric<UiFrameGraph>>();
        Rml::Factory::RegisterElementInstancer("prism-frame-graph",frame_graph_instancer_.get());
        chart_instancer_=std::make_unique<Rml::ElementInstancerGeneric<UiChart>>();
        Rml::Factory::RegisterElementInstancer("prism-chart",chart_instancer_.get());
        look_targets_instancer_=std::make_unique<Rml::ElementInstancerGeneric<UiLookTargets>>();
        Rml::Factory::RegisterElementInstancer("prism-look-targets",look_targets_instancer_.get());
        spellcheck_instancer_=std::make_unique<Rml::ElementInstancerGeneric<UiSpellcheck>>();
        Rml::Factory::RegisterElementInstancer("prism-spellcheck",spellcheck_instancer_.get());
        color_surface_instancer_=std::make_unique<Rml::ElementInstancerGeneric<UiColorSurface>>();
        Rml::Factory::RegisterElementInstancer("prism-color-surface",color_surface_instancer_.get());
        color_picker_=std::make_unique<ColorPicker>();
        code_editor_instancer_=std::make_unique<Rml::ElementInstancerGeneric<UiCodeEditor>>();
        Rml::Factory::RegisterElementInstancer("prism-code-editor",code_editor_instancer_.get());
        script_editor_=std::make_unique<ScriptEditor>();
        notecard_editor_=std::make_unique<NotecardEditor>();
        day_timeline_instancer_=std::make_unique<Rml::ElementInstancerGeneric<UiDayTimeline>>();
        Rml::Factory::RegisterElementInstancer("prism-day-timeline",day_timeline_instancer_.get());
        environment_control_=std::make_unique<environment::Control>();
        environment_window_=std::make_unique<EnvironmentWindow>();
        environment_editor_=std::make_unique<EnvironmentEditor>();
        script_editor_->set_keywords(ScriptEditor::load_keywords(document_path_.parent_path()/"lsl-keywords.txt"));
        wchar_t windows_directory[MAX_PATH]{};
        const UINT length = GetWindowsDirectoryW(windows_directory,MAX_PATH);
        check(length && length < MAX_PATH, "Windows font directory unavailable");
        const auto font_path = std::filesystem::path(windows_directory) / L"Fonts" / L"segoeui.ttf";
        std::ifstream font_file(font_path,std::ios::binary);
        check(bool(font_file), "Windows UI font unavailable");
        font_ = std::vector<Rml::byte>(std::istreambuf_iterator<char>{font_file}, {});
        check(!font_.empty() && font_.size() <= 16*1024*1024, "Windows UI font is invalid");
        check(Rml::LoadFontFace(Rml::Span<const Rml::byte>(font_.data(),font_.size()),"Prism",Rml::Style::FontStyle::Normal),
              "UI font could not be loaded");
        std::ifstream bold_file(std::filesystem::path(windows_directory)/L"Fonts"/L"segoeuib.ttf",std::ios::binary);
        if (bold_file) {
            font_bold_=std::vector<Rml::byte>(std::istreambuf_iterator<char>{bold_file},{});
            if (!font_bold_.empty() && font_bold_.size()<=16*1024*1024)
                Rml::LoadFontFace(Rml::Span<const Rml::byte>(font_bold_.data(),font_bold_.size()),"Prism",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight::Bold);
        }
        // The login screen sets a place name large in the light face, where the system has it.
        std::ifstream light_file(std::filesystem::path(windows_directory)/L"Fonts"/L"segoeuil.ttf",std::ios::binary);
        if (light_file) {
            font_light_=std::vector<Rml::byte>(std::istreambuf_iterator<char>{light_file},{});
            if (!font_light_.empty() && font_light_.size()<=16*1024*1024)
                Rml::LoadFontFace(Rml::Span<const Rml::byte>(font_light_.data(),font_light_.size()),"Prism",Rml::Style::FontStyle::Normal,Rml::Style::FontWeight(300));
        }
        const auto content_fonts=document_path_.parent_path()/"fonts";
        check(Rml::LoadFontFace((content_fonts/"SourceSans3VF-Upright.ttf").generic_string(),"PrismContent",Rml::Style::FontStyle::Normal),"Content font could not be loaded");
        check(Rml::LoadFontFace((content_fonts/"SourceSans3VF-Italic.ttf").generic_string(),"PrismContent",Rml::Style::FontStyle::Italic),"Italic content font could not be loaded");
        // The script editor's monospaced face; optional, as the editor still works (less neatly) without it.
        for(const wchar_t* name:{L"consola.ttf",L"CascadiaMono.ttf"}) {
            std::ifstream code_file(std::filesystem::path(windows_directory)/L"Fonts"/name,std::ios::binary);
            if(!code_file)continue;
            font_code_=std::vector<Rml::byte>(std::istreambuf_iterator<char>{code_file},{});
            if(!font_code_.empty() && font_code_.size()<=16*1024*1024 &&
               Rml::LoadFontFace(Rml::Span<const Rml::byte>(font_code_.data(),font_code_.size()),"PrismCode",Rml::Style::FontStyle::Normal))break;
            font_code_.clear();
        }
        const auto emoji_font=std::filesystem::path(windows_directory)/L"Fonts"/L"seguiemj.ttf";
        if (std::filesystem::exists(emoji_font)) Rml::LoadFontFace(emoji_font.generic_string(),true);
        for(const char* name:{"DejaVuSans.ttf","DejaVuSans-Bold.ttf","DejaVuSans-Oblique.ttf","DejaVuSans-BoldOblique.ttf"})
            check(Rml::LoadFontFace((content_fonts/name).generic_string(),true),"Unicode fallback font could not be loaded");
        // Match the legacy Windows fallback order; optional language fonts vary by installation.
        for(const wchar_t* name:{L"meiryo.ttc",L"msgothic.ttc",L"gulim.ttc",L"simhei.ttf",L"ArialUni.ttf",L"msyh.ttc",L"cambria.ttc",L"malgun.ttf",L"micross.ttf",L"seguisym.ttf"}) {
            const auto path=std::filesystem::path(windows_directory)/L"Fonts"/name;
            if(std::filesystem::exists(path))Rml::LoadFontFace(path.generic_string(),true);
        }
        const auto math_font=std::filesystem::path(windows_directory)/L"Fonts"/L"cambria.ttc";
        if(std::filesystem::exists(math_font))Rml::LoadFontFace(math_font.generic_string(),true,Rml::Style::FontWeight::Auto,1);
        context_ = Rml::CreateContext("prism",{int(width),int(height)});
        check(context_ != nullptr, "UI context creation failed");
        slider_reach_=std::make_unique<UiSliderReach>();
        for(const char* type:{"mousedown","dragstart","drag"})context_->AddEventListener(type,slider_reach_.get(),true);
        system_.context = context_;
        context_->SetDensityIndependentPixelRatio(float(GetDpiForWindow(window_))/96.f);
        // A remembered account's card (its pictures and where it last was) is kept beside the preferences. Only a
        // viewer that can log in asks the grid how it is.
        if (credentials) {
            login_cards_=LoginCards(UserPrefs::DefaultPath().parent_path()/"accounts");
            if (session_) grid_feed_=std::make_unique<GridStatusFeed>();
        }
        login_home_=UserPrefs::Get<std::string>("login.start","last")=="home";
        check(reload(), "UI document could not be loaded");
        if (auto saved = login_memory_.load()) {
            kept_element("remember-login")->SetAttribute("checked","");
            if (login_account(saved->username)) login_selected_=saved->username;
            fill_login(*saved);
        } else if (!login_accounts_.empty()) select_login_account(login_accounts_.front().account);
        sync_login_accounts();
        apply_session();
        focus_login();
        watched_ = scan_files();
    } catch (...) {
        if (initialized_) Rml::Shutdown();
        if (com_owned_) CoUninitialize();
        throw;
    }
}

Ui::~Ui()
{
    save_money_history();
    if (keymap_) keymap_->forget(this);
    if (monitor_visible_) monitor::ResourceMonitor::instance().set_active(false);
    if (initialized_) Rml::Shutdown();
    if (com_owned_) CoUninitialize();
}

void Ui::set_interface_hidden(bool hidden)
{
    interface_hidden_=hidden;
    document_->SetClass("interface-hidden",hidden);
    // Nothing hidden keeps the keyboard: typing would go into an invisible field.
    if (hidden) if (auto* focused=context_->GetFocusElement();focused && focused!=document_ && focused->GetOwnerDocument()==document_) focused->Blur();
}

void Ui::set_crosshair(bool on) {if(document_)document_->SetClass("crosshair",on);}

void Ui::update_sl_time()
{
    const auto minute=std::chrono::floor<std::chrono::minutes>(std::chrono::system_clock::now());
    if (minute==sl_time_minute_) return;
    sl_time_minute_=minute;
    auto* value=kept_element("sl-time-value");auto* rows=kept_element("sl-time-zones");
    if (!value || !rows) return;
    try {
        const auto clock=[&](const std::chrono::time_zone* zone,bool weekday) {
            const std::chrono::zoned_time local{zone,minute};
            const auto time=local.get_local_time();
            auto text=std::format("{:%I:%M %p}",time);if (text.starts_with('0')) text.erase(0,1);
            if (weekday) text=std::format("{:%a} ",time)+text;
            return std::pair{text,local.get_info().abbrev};
        };
        const auto* pacific=std::chrono::locate_zone("America/Los_Angeles");
        value->SetInnerRML(clock(pacific,false).first+"<span class=\"sl-time-suffix\">SLT</span>");
        const auto* mine=std::chrono::current_zone();
        auto city=std::string(mine->name());if (const auto slash=city.rfind('/');slash!=std::string::npos) city.erase(0,slash+1);
        std::replace(city.begin(),city.end(),'_',' ');
        const std::pair<std::string,const std::chrono::time_zone*> zones[]={
            {"Second Life",pacific},{"Your time ("+city+")",mine},{"UTC",std::chrono::locate_zone("Etc/UTC")},
            {"New York",std::chrono::locate_zone("America/New_York")},{"London",std::chrono::locate_zone("Europe/London")},
            {"Berlin",std::chrono::locate_zone("Europe/Berlin")},{"Tokyo",std::chrono::locate_zone("Asia/Tokyo")},
            {"Sydney",std::chrono::locate_zone("Australia/Sydney")}};
        std::string rml;
        for (const auto& [label,zone]:zones) {
            const auto [time,abbrev]=clock(zone,true);
            rml+=std::string("<div class=\"sl-time-row")+(zone==pacific && label=="Second Life"?" sl":"")+"\"><span class=\"sl-time-zone\">"+label+
                "</span><span class=\"sl-time-clock\">"+time+"</span><span class=\"sl-time-abbrev\">"+abbrev+"</span></div>";
        }
        rows->SetInnerRML(rml);
    } catch (const std::exception&) {value->SetInnerRML("—");rows->SetInnerRML("<div class=\"sl-time-row\">Time zones are unavailable</div>");}
}

// F10: an overlay naming the element under the mouse, for interface work.
void Ui::toggle_element_picker()
{
    if (element_picker_) {
        element_picker_->Close();
        element_picker_=nullptr;
    } else {
        element_picker_=context_->LoadDocumentFromMemory(R"rml(
            <rml><head><style>
            body {
                position: absolute; top: 8dp; right: 8dp; width: 340dp;
                max-width: 90vw; max-height: 90vh; overflow: hidden;
                box-sizing: border-box; padding: 8dp; z-index: 10000;
                pointer-events: none; background-color: #141922; color: #ffffff;
                font-family: Prism; font-size: 14dp; white-space: pre-wrap;
                word-break: break-word;
            }
            </style></head><body>No element</body></rml>
        )rml");
        if (element_picker_)
            element_picker_->Show(Rml::ModalFlag::None,Rml::FocusFlag::None,Rml::ScrollFlag::None);
    }
}

bool Ui::message(UINT message, WPARAM wparam, LPARAM lparam)
{
    if (message==WM_KEYDOWN && wparam==VK_TAB) keyboard_navigating_=true;
    else if (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN || message==WM_MBUTTONDOWN) keyboard_navigating_=false;
    if (document_ && ((message>=WM_KEYFIRST && message<=WM_KEYLAST) || (message>=WM_MOUSEFIRST && message<=WM_MOUSELAST))) {
        const bool alt=(GetKeyState(VK_MENU)&0x8000)!=0;
        if (alt!=nameplates_alt_) {
            nameplates_alt_=alt;
            if (auto* layer=kept_element("nameplates")) layer->SetClass("alt-passthrough",alt);
        }
    }
    if (message==WM_KEYDOWN && wparam=='C' && (GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_SHIFT)&0x8000) && !(GetKeyState(VK_MENU)&0x8000) && copy_direct_selection()) return false;
    if (message==WM_MOUSEMOVE && notification_close_at_!=std::chrono::steady_clock::time_point{}) {
        const Rml::Vector2f point{float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))};
        for (auto* hit=context_->GetElementAtPoint(point);hit;hit=hit->GetParentNode())
            if (hit->GetId()=="notifications" || hit->GetId()=="notifications-toggle") {notification_close_at_={};break;}
    }
    if (message==WM_DPICHANGED && context_) context_->SetDensityIndependentPixelRatio(float(HIWORD(wparam))/96.f);
    if (graphics_notice_document_ && !teleport_error_document_) {
        if (message==WM_KEYDOWN && wparam==VK_ESCAPE && !ime_.IsComposing()) {close_graphics_notice();return false;}
        RmlWin32::WindowProcedure(context_,ime_,window_,message,wparam,lparam);
        return false;
    }
    if (friend_request_document_) {
        if (message==WM_CHAR && wparam=='\r' && suppress_chat_return_) {suppress_chat_return_=false;return false;}
        if (message==WM_KEYDOWN && !ime_.IsComposing()) {
            if (wparam==VK_ESCAPE) {close_friend_request();return false;}
            if (wparam==VK_RETURN && context_->GetFocusElement()==friend_request_document_->GetElementById("friend-request-message")) {
                if (!(lparam & (LPARAM(1)<<30))) {
                    suppress_chat_return_=true;
                    friend_request_document_->GetElementById("friend-request-send")->Click();
                }
                return false;
            }
        }
        RmlWin32::WindowProcedure(context_,ime_,window_,message,wparam,lparam);
        return false;
    }
    if(commerce_dialog_ && message==WM_KEYDOWN && wparam==VK_ESCAPE) {
        close_object_commerce();
        return false;
    }
    if (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN || message==WM_KEYDOWN) {
        Rml::ElementList controls; document_->GetElementsByClassName(controls,"chat-emoji");
        for (auto* control:controls) {
            if (control->GetChild(1)->IsClassSet("gone")) continue;
            if (message==WM_KEYDOWN) {
                if (wparam!=VK_ESCAPE) continue;
                show_emoji_picker(control,false);
                // Back to the field the picker types into, or to its button.
                if (auto* input=kept_element(control->GetAttribute<Rml::String>("data-input",""));!input || !input->Focus(true))
                    control->GetChild(0)->Focus(keyboard_navigating_);
                return false;
            }
            auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});
            while (hit && hit!=control) hit=hit->GetParentNode();
            if (!hit) show_emoji_picker(control,false);
        }
    }
    if(!ime_.IsComposing() && color_picker_->key(message,wparam)) {if(message==WM_KEYDOWN)suppress_chat_return_=true;return false;}
    if(!ime_.IsComposing() && script_editor_->key(message,wparam)) {if(message==WM_KEYDOWN)suppress_chat_return_=true;return false;}
    if(!ime_.IsComposing() && notecard_editor_->key(message,wparam)) {if(message==WM_KEYDOWN)suppress_chat_return_=true;return false;}
    if(!ime_.IsComposing() && (environment_editor_->key(message,wparam) || environment_window_->key(message,wparam))) {if(message==WM_KEYDOWN)suppress_chat_return_=true;return false;}
    if(!ime_.IsComposing() && context_->GetFocusElement()==kept_element("hover-height-value") &&
       (message==WM_KEYDOWN || message==WM_KEYUP) && (wparam==VK_RETURN || wparam==VK_ESCAPE)) {
        if(message==WM_KEYDOWN) {
            suppress_chat_return_=true;
            if(wparam==VK_ESCAPE){sync_hover_height(hover_value_);document_->Focus();}
            else if(commit_hover_height(true))document_->Focus();
        }
        return false;
    }
    // The inventory's rename box and delete confirmation: Enter renames or presses the focused button (Cancel as the row opens), Escape cancels.
    if(auto* edit=context_->GetFocusElement();edit && !ime_.IsComposing() &&
       (edit->GetId()=="inventory-edit-name" || edit->GetId()=="inventory-edit-confirm" || edit->GetId()=="inventory-edit-cancel") &&
       (message==WM_KEYDOWN || message==WM_KEYUP) && (wparam==VK_RETURN || wparam==VK_ESCAPE)) {
        if(message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {
            suppress_chat_return_=true;
            inventory_menu_action(wparam==VK_ESCAPE?"inventory-edit-cancel":edit->GetId()=="inventory-edit-name"?"inventory-edit-confirm":edit->GetId());
        }
        return false;
    }
    if(auto* edit=context_->GetFocusElement();edit && !ime_.IsComposing() && edit->GetId()=="build-content-rename" &&
       (message==WM_KEYDOWN || message==WM_KEYUP) && (wparam==VK_RETURN || wparam==VK_ESCAPE)) {
        if(message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {suppress_chat_return_=true;end_contents_rename(wparam==VK_RETURN);}
        return false;
    }
    if (hud_visible() && context_->GetFocusElement()==kept_element("chat-input") &&
        message==WM_CHAR && (wparam>=32 || wparam==8)) last_typing_=std::chrono::steady_clock::now();
    if (hud_visible() && !ime_.IsComposing() && context_->GetFocusElement()==kept_element("chat-input")) {
        if (message==WM_CHAR) gesture_complete_allowed_=wparam>=32;
        if (message==WM_KEYDOWN && (wparam==VK_BACK || wparam==VK_DELETE)) gesture_complete_allowed_=false;
        if (message==WM_KEYDOWN && !gesture_suggestions_.empty()) {
            if (wparam==VK_TAB) { accept_gesture_suggestion(gesture_suggestions_[std::min(gesture_selected_,gesture_suggestions_.size()-1)].first); return false; }
            if (wparam==VK_UP || wparam==VK_DOWN) {
                const auto count=gesture_suggestions_.size();
                gesture_selected_=wparam==VK_DOWN ? (gesture_selected_+1)%count : (gesture_selected_+count-1)%count;
                render_gesture_suggestions(); return false;
            }
            if (wparam==VK_ESCAPE || wparam==VK_RETURN) hide_gesture_suggestions();
        }
        if ((message==WM_KEYUP || message==WM_CHAR) && wparam==VK_TAB && !gesture_suggestions_.empty()) return false;
    }
    if (context_->GetFocusElement()==kept_element("chat-input") && message==WM_KEYDOWN &&
        (wparam==VK_RETURN || wparam==VK_ESCAPE)) last_typing_={};
    for(const char* id:{"menu-self-popup","menu-me-popup","menu-world-popup","menu-build-popup","menu-dev-popup","menu-help-popup"}) {
        auto* menu=kept_element(id);
        if(menu->IsClassSet("gone"))continue;
        if(message==WM_KEYDOWN && wparam==VK_ESCAPE){menu->SetClass("gone",true);document_->Focus();return false;}
        if(message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN) {
            auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});
            while(hit && hit!=menu->GetParentNode())hit=hit->GetParentNode();
            if(!hit)menu->SetClass("gone",true);
        }
    }
    auto* avatar_menu=kept_element("avatar-menu");
    if(message==WM_RBUTTONDOWN || message==WM_KILLFOCUS) {
        land_menu_press_.reset();
        avatar_menu_held_=false;
        object_menu_drag_press_.reset();
        held_menu_.reset();
    }
    if(message==WM_RBUTTONUP && held_menu_) {
        const auto held=*std::exchange(held_menu_,std::nullopt);
        release_menu_option(kept_element(held.first),held.second,wparam,lparam);
        return false;
    }
    if(message==WM_RBUTTONUP && land_menu_press_) {
        const auto press=*std::exchange(land_menu_press_,std::nullopt);
        release_menu_option(kept_element("land-menu"),press,wparam,lparam);
        return false;
    }
    if(message==WM_RBUTTONUP && object_menu_drag_press_) {
        const auto press=*std::exchange(object_menu_drag_press_,std::nullopt);
        release_menu_option(kept_element("object-menu"),press,wparam,lparam);
        return false;
    }
    if(message==WM_RBUTTONUP && avatar_menu_held_) {
        avatar_menu_held_=false;
        release_menu_option(avatar_menu,avatar_menu_press_,wparam,lparam);
        return false;
    }

    if (avatar_menu && !avatar_menu->IsClassSet("gone")) {
        if(message==WM_KEYDOWN && wparam==VK_ESCAPE) {avatar_menu->SetClass("gone",true);return false;}
        if(message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN) {
            auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});
            while(hit && hit!=avatar_menu)hit=hit->GetParentNode();
            if(!hit)avatar_menu->SetClass("gone",true);
        }
    }
    for (const char* id:{"spell-menu","radar-mini-menu","minimap-menu"}) if (auto* spell=kept_element(id);spell && !spell->IsClassSet("gone")) {
        if (message==WM_KEYDOWN && wparam==VK_ESCAPE) {spell->SetClass("gone",true);return false;}
        if (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN) {
            auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});
            while (hit && hit!=spell) hit=hit->GetParentNode();
            if (!hit) spell->SetClass("gone",true);
        }
    }
    // Display options, Filter, Create, Upload and the AO window's menu close on a press outside them and their button (whose click toggles them).
    for (const auto& [menu_id,button_id]:{std::pair{"inventory-display-menu","inventory-display"},{"inventory-filter-menu","inventory-filter"},{"inventory-create-menu","inventory-create"},{"inventory-upload-menu","inventory-upload"},{"ao-menu","ao-more"}})
    if (auto* display=kept_element(menu_id);display && !display->IsClassSet("gone") && (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN)) {
        auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});
        while (hit && hit!=display && hit->GetId()!=button_id) hit=hit->GetParentNode();
        if (!hit) display->SetClass("gone",true);
    }
    // The People window's sort menu closes on a press outside it and its button (whose click toggles it).
    if (auto* sort=kept_element("friends-sort-menu");sort && !sort->IsClassSet("gone") && (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN)) {
        auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});
        while (hit && hit!=sort && hit->GetId()!="friends-sort") hit=hit->GetParentNode();
        if (!hit) sort->SetClass("gone",true);
    }
    for(const auto* menu_id:{"inventory-item-menu","outfit-item-menu","outfit-header-menu","collection-set-menu","collection-item-menu","th-menu","friend-menu","notification-object-menu","build-contents-menu"}) {
    auto* item_menu=kept_element(menu_id);
    if (item_menu && !item_menu->IsClassSet("gone")) {
        if (message==WM_KEYDOWN && wparam==VK_ESCAPE) {item_menu->SetClass("gone",true);return false;}
        if (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN) {
            auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});
            while (hit && hit!=item_menu) hit=hit->GetParentNode();
            if (!hit) item_menu->SetClass("gone",true);
        }
    }
    }
    if (teleport_error_document_ && !ime_.IsComposing() &&
        (message==WM_KEYDOWN || message==WM_KEYUP) && (wparam==VK_RETURN || wparam==VK_ESCAPE)) {
        if (message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {
            suppress_chat_return_=true; close_teleport_error();
        }
        return false;
    }
    if (message==WM_CHAR && wparam=='\r' && (suppress_chat_return_ || context_->GetFocusElement()==kept_element("chat-input") ||
                                              context_->GetFocusElement()==kept_element("location-input"))) {
        suppress_chat_return_=false; return false;
    }
    if (hud_visible() && !ime_.IsComposing() && translate_key(message,wparam,lparam)) return false;
    auto* focused_dm=context_->GetFocusElement();
    if (hud_visible() && !ime_.IsComposing() && focused_dm && focused_dm->GetId().starts_with("dm-live-draft-") &&
        (message==WM_KEYDOWN || message==WM_KEYUP) && ((wparam==VK_RETURN && !(GetKeyState(VK_SHIFT)&0x8000)) || wparam==VK_ESCAPE)) {
        // Shift+Enter goes to the field: a new line.
        if (message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {
            if (wparam==VK_RETURN) {
                suppress_chat_return_=true;
                if (auto* room=room_of(focused_dm)) send_room_message(*room);
                else if (const auto peer=dm_peer(focused_dm)) send_direct_message(*peer);
            }
            else document_->Focus();
        }
        return false;
    }
    if (hud_visible() && !ime_.IsComposing() && (message==WM_KEYDOWN || message==WM_KEYUP) &&
        (wparam==VK_RETURN || wparam==VK_ESCAPE) && context_->GetFocusElement()==kept_element("location-input")) {
        if (message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {
            if (wparam==VK_ESCAPE) document_->Focus();
            else { suppress_chat_return_=true; submit_teleport(); }
        }
        return false;
    }
    if (!ime_.IsComposing() && (message==WM_KEYDOWN || message==WM_KEYUP) && (wparam==VK_RETURN || wparam==VK_ESCAPE) &&
        (context_->GetFocusElement()==kept_element("landmark-name") || context_->GetFocusElement()==kept_element("landmark-description"))) {
        if (message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {
            if (wparam==VK_RETURN) {suppress_chat_return_=true;save_landmark();}
            else {landmark_visible_=false;landmark_focus_pending_=false;apply_settings();}
        }
        return false;
    }
    if (!hud_visible() && !ime_.IsComposing() && (message==WM_KEYDOWN || message==WM_KEYUP) && wparam==VK_RETURN &&
        (session_state_==session::State::offline || session_state_==session::State::failed)) {
        // Enter picks the focused card, or logs in: from the name, the password, the button, or with nothing focused.
        if (!preparing_ && login_enter_submits()) {
            if (message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {
                auto* focus=context_->GetFocusElement();
                suppress_chat_return_=true;
                (focus && focus->IsClassSet("account") && !focus->IsClassSet("selected") ? focus : kept_element("login-submit"))->Click();
            }
            return false;
        }
    }
    // Photo mode has no chat to open.
    if (photo_document_ && ((message==WM_KEYDOWN || message==WM_KEYUP) && wparam==VK_RETURN)) return false;
    if (hud_visible() && !ime_.IsComposing() && (message==WM_KEYDOWN || message==WM_KEYUP) && (wparam==VK_RETURN || wparam==VK_ESCAPE)) {
        auto* chat=dynamic_cast<Rml::ElementFormControlInput*>(kept_element("chat-input"));
        auto* focus=context_->GetFocusElement();
        const bool in_chat=focus==chat;
        // Enter opens chat from anywhere but a field being typed in or a control reached with Tab: a clicked button, row, checkbox
        // or window does not keep it.
        const bool open_chat=wparam==VK_RETURN && focus_keys()!=FocusKeys::typing && !keyboard_activates_focus();
        if (in_chat || open_chat) {
            if (message==WM_KEYDOWN && !(lparam & (LPARAM(1)<<30))) {
                if (wparam==VK_ESCAPE && in_chat) document_->Focus();
                else if (wparam==VK_RETURN) {
                    suppress_chat_return_=true;
                    if (!in_chat) chat->Focus(true);
                    else if (chat->GetValue().empty()) document_->Focus();
                    else if (chat->GetValue().starts_with("/im ")) {
                        const auto peer=session::parse_uuid(chat->GetValue().substr(4));
                        if (peer && session_state_==session::State::online) { chat->SetValue(""); text("chat-status",""); open_direct_message(*peer,session::inventory_uuid(*peer),true); }
                        else text("chat-status","Use /im followed by an avatar UUID.");
                    }
                    else {
                        // A gesture's trigger word plays it, and the line goes out with the word replaced (or not at all).
                        auto line=chat->GetValue();
                        bool played=false;
                        if (session_state_==session::State::online && gesture_chat_.trigger)
                            if (auto revised=gesture_chat_.trigger(line)) { line=std::move(*revised); played=true; }
                        hide_gesture_suggestions();
                        if (played && line.empty()) { chat->SetValue(""); text("chat-status",""); }
                        else if (rlv_silences(line)) text("chat-status",std::string(session::gate_refusal));
                        else if (session_state_==session::State::online && translate_outgoing_chat(line)) {
                            chat->SetValue(""); text("chat-status","Translating…");
                        }
                        else if (session_state_==session::State::online && send_chat_(line)) {
                            chat->SetValue(""); text("chat-status","");
                        } else text("chat-status","Message not sent");
                    }
                }
            }
            return false;
        }
    }
    if (!ime_.IsComposing() && build_key(message,wparam)) return false;
    // E and T over the inventory act on the row under the mouse; their characters are not typed anywhere.
    if (message==WM_KEYUP && wparam==inventory_hotkey_held_) inventory_hotkey_held_=0;
    if (message==WM_CHAR && inventory_hotkey_char_ && (wparam=='e' || wparam=='E' || wparam=='t' || wparam=='T')) {inventory_hotkey_char_=false;return false;}
    if (message==WM_CHAR) inventory_hotkey_char_=false;
    if (pose_key(message,wparam)) return false;
    // Ctrl+Z undoes the last move to Trash while the inventory is open and no text field is being typed in.
    if (message==WM_KEYDOWN && wparam=='Z' && (GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_SHIFT)&0x8000) && !(GetKeyState(VK_MENU)&0x8000) &&
        !(lparam & (LPARAM(1)<<30)) && !ime_.IsComposing() && inventory_visible_ && hud_visible() && !teleport_error_document_ && !friend_request_document_) {
        if (focus_keys()!=FocusKeys::typing) {undo_inventory_trash();return false;}
    }
    // Ctrl+C, Ctrl+X and Ctrl+V in the inventory (not while typing in a field): the selected entries, pasted into the folder
    // picked in the tree when exactly one is, otherwise into the folder shown.
    if (message==WM_KEYDOWN && (wparam=='C' || wparam=='X' || wparam=='V') && (GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_SHIFT)&0x8000) &&
        !(GetKeyState(VK_MENU)&0x8000) && !ime_.IsComposing() && inventory_model_ && inventory_keyboard_active()) {
        if (!(lparam & (LPARAM(1)<<30))) inventory_clipboard_selection(char(wparam));
        return false;
    }
    if (message==WM_KEYDOWN && (wparam=='E' || wparam=='T') && !ime_.IsComposing()) {
        const bool repeat=lparam & (LPARAM(1)<<30);
        if (repeat && inventory_hotkey_held_==wparam) {inventory_hotkey_char_=true;return false;}
        if (!repeat && inventory_hotkey(wparam)) {
            inventory_hotkey_held_=wparam;inventory_hotkey_char_=!(GetKeyState(VK_CONTROL)&0x8000);
            return false;
        }
    }
    if (inventory_keyboard_active() && !ime_.IsComposing()) {
        if (message==WM_KEYDOWN && wparam==VK_ESCAPE) {
            kept_element("inventory-close")->Click();
            return false;
        }
        if (message==WM_CHAR && wparam>=32 && wparam!=127 &&
            !(GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_MENU)&0x8000)) {
            inventory_type_select(static_cast<wchar_t>(wparam));
            return false;
        }
    }
    // The Friends window, focused: typing jumps to a name, the arrows step through the list, Escape closes it.
    if (friends_keyboard_active() && !ime_.IsComposing()) {
        if (message==WM_KEYDOWN && wparam==VK_ESCAPE) {friends_visible_=false;apply_settings();return false;}
        if (message==WM_KEYDOWN && (wparam==VK_UP || wparam==VK_DOWN)) {friends_step(wparam==VK_UP ? -1 : 1);return false;}
        if (message==WM_CHAR && wparam>=32 && wparam!=127 &&
            !(GetKeyState(VK_CONTROL)&0x8000) && !(GetKeyState(VK_MENU)&0x8000)) {
            friends_type_select(static_cast<wchar_t>(wparam));
            return false;
        }
    }
    auto* location=kept_element("location-input");
    auto* previous_focus=context_->GetFocusElement();
    const bool location_was_focused=previous_focus==location;
    bool release_control=false;
    if (message==WM_LBUTTONDOWN) {
        clear_inventory_drag();
        // A press outside the focused element that focuses nothing else (the world, mostly) hands the keyboard back to the page.
        release_control=previous_focus && previous_focus!=previous_focus->GetOwnerDocument();
        bool hit_window=false;
        const auto point=Rml::Vector2f(float(short(LOWORD(lparam))),float(short(HIWORD(lparam))));
        for (auto* hit=context_->GetElementAtPoint(point);hit;hit=hit->GetParentNode()) {
            hit_window=hit_window || dynamic_cast<UiWindow*>(hit)!=nullptr;
            if (hit==previous_focus) release_control=false;
        }
        if (!hit_window) UiWindow::ClearFocus(document_);
    }
    if (message==WM_MOUSEMOVE && item_drag_press_) {
        const int dx=short(LOWORD(lparam))-(*item_drag_press_)[0],dy=short(HIWORD(lparam))-(*item_drag_press_)[1];
        const int limit=std::max(4,int(std::lround(4.f*context_->GetDensityIndependentPixelRatio())));
        if (!(wparam&MK_LBUTTON) || std::abs(dx)>=limit || std::abs(dy)>=limit) item_drag_press_.reset();
        else return false;
    }
    if (message==WM_LBUTTONDOWN || message==WM_LBUTTONUP) item_drag_press_.reset();
    // RmlUi presses the focused button, link or checkbox on Enter and Space. One reached with Tab keeps that; focus a click left
    // behind does not take the keys from chat and movement.
    if (hud_visible() && (message==WM_KEYDOWN || message==WM_KEYUP) && (wparam==VK_RETURN || wparam==VK_SPACE) &&
        focus_keys()!=FocusKeys::typing && !keyboard_activates_focus()) return false;
    const bool result=RmlWin32::WindowProcedure(context_,ime_,window_,message,wparam,lparam);
    // What the press drags, found as RmlUi finds it: the nearest element up from the pointer with a drag style.
    if (message==WM_LBUTTONDOWN)
        for (auto* hit=context_->GetHoverElement();hit;hit=hit->GetParentNode()) {
            const auto drag=hit->GetComputedValues().drag();
            if (drag==Rml::Style::Drag::None) continue;
            if (drag==Rml::Style::Drag::DragDrop || drag==Rml::Style::Drag::Clone || hit->IsClassSet("movable") || hit->IsClassSet("collection-item"))
                item_drag_press_={short(LOWORD(lparam)),short(HIWORD(lparam))};
            break;
        }
    if (release_control && context_->GetFocusElement()==previous_focus) document_->Focus();
    // A right press outside a focused text field lets go of it, as a left press does (RmlUi only moves focus on the left button).
    if (message==WM_RBUTTONDOWN && previous_focus && context_->GetFocusElement()==previous_focus &&
        (previous_focus->GetTagName()=="input" || previous_focus->GetTagName()=="textarea")) {
        bool inside=false;
        for (auto* hit=context_->GetElementAtPoint({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))});hit && !inside;hit=hit->GetParentNode()) inside=hit==previous_focus;
        if (!inside) previous_focus->GetOwnerDocument()->Focus();
    }
    // A right press on an underlined word offers the spelling's corrections.
    if (message==WM_RBUTTONDOWN && open_spell_menu({float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))})) return false;
    if (message==WM_LBUTTONDOWN && !location_was_focused && context_->GetFocusElement()==location) {
        auto* input=static_cast<Rml::ElementFormControlInput*>(location);
        input->SetSelectionRange(0,int(input->GetValue().size()));
    }
    return result;
}

bool Ui::typing() const {
    return context_ && document_ && hud_visible() && context_->GetFocusElement()==kept_element("chat-input") &&
        last_typing_ != std::chrono::steady_clock::time_point{} &&
        std::chrono::steady_clock::now()-last_typing_ < std::chrono::seconds(3) &&
        (!rlv_ || !rlv_->any() || rlv::shows_typing(*rlv_,static_cast<Rml::ElementFormControlInput*>(kept_element("chat-input"))->GetValue()));
}

void Ui::cancel_input()
{
    avatar_menu_held_=false;
    object_menu_drag_press_.reset();
    held_menu_.reset();
    item_drag_press_.reset();
    clear_inventory_drag();
    inventory_prefix_.clear();
    if (ime_.IsComposing()) ime_.CancelComposition();
    context_->ProcessMouseLeave();
    context_->ProcessMouseButtonUp(0,0);
}

std::optional<Ui::WorldDrag> Ui::world_drag() const
{
    if((inventory_drag_.empty() && build_contents_drag_.empty()) || !inventory_model_ || session_state_!=session::State::online) return std::nullopt;
    const auto [x,y]=inventory_drag_at_;
    if(x<0 || y<0 || !scene_at(x,y)) return std::nullopt;
    WorldDrag drag;drag.at=inventory_drag_at_;
    if(!build_contents_drag_.empty()) {
        // Out of an object's contents only objects go into the world, and nothing into another object.
        drag.rez=contents_rez_ && std::all_of(build_contents_drag_.begin(),build_contents_drag_.end(),[&](const session::Uuid& id){const auto* row=build_contents_row(id);return row && row->can_rez;});
        return drag.rez ? std::optional(drag) : std::nullopt;
    }
    if(!world_drop_) return std::nullopt;
    // Objects are rezzed; with Ctrl, or with none among them, the drag goes into an object's contents.
    if(!(GetKeyState(VK_CONTROL)&0x8000))for(const auto& id:inventory_drag_)
        if(const auto item=inventory_model_->resolve_item(id); item && (item->type=="object" || item->type=="6")) {drag.rez=true;return drag;}
    drag.entries.assign(inventory_drag_.begin(),inventory_drag_.end());
    return drag;
}

void Ui::set_world_drag_accepted(std::optional<bool> accepted)
{
    auto* ghost=document_ ? kept_element("inventory-drag-ghost") : nullptr;
    if(!ghost || ghost->IsClassSet("gone") || drop_nameplate_) return;
    ghost->SetClass("can-drop",accepted.value_or(false));ghost->SetClass("no-drop",accepted && !*accepted);
}

std::optional<session::Uuid> Ui::nameplate_at(int x,int y) const
{
    if(!hud_visible() || x<0 || y<0 || session_state_!=session::State::online) return std::nullopt;
    for(auto* element=context_->GetElementAtPoint({float(x),float(y)});element;element=element->GetParentNode())
        if(element->IsClassSet("nameplate")) {
            const auto id=session::parse_uuid(element->GetAttribute<Rml::String>("data-id",""));
            const auto self=session_ ? session_->hover_height().avatar : session::Uuid{};
            return id && *id!=self ? id : std::nullopt;
        }
    return std::nullopt;
}

void Ui::toggle_chat_history()
{
    auto* window=static_cast<UiWindow*>(kept_element("chat-history-window"));
    window->SetOpen(!window->IsShown());
    if (window->IsOpen()) {
        if (chat_transcript_stale_) render_chat();
        chat_nearby_refresh_={};
        window->Activate();context_->Update();
        auto* transcript=kept_element("chat-transcript");
        transcript->SetScrollTop(transcript->GetScrollHeight());
    }
}

bool Ui::scene_at(int x,int y,bool through_nameplates) const
{
    if(!hud_visible() || teleport_error_document_ || friend_request_document_) return false;
    const auto* hit=context_->GetElementAtPoint({float(x),float(y)});
    // A nameplate takes clicks, but the wheel (camera zoom) passes through it. The hit is usually the nameplate itself (its
    // text takes no pointer events), and RmlUi's Closest() looks only above an element, so the walk starts at the hit.
    if(through_nameplates) for(auto* element=hit;element;element=element->GetParentNode()) if(element->IsClassSet("nameplate")) return true;
    return !hit || hit==context_->GetRootElement();
}

bool Ui::object_menu_at(int x,int y) const
{
    auto* menu=kept_element("object-menu");
    if(menu->IsClassSet("gone"))return false;
    for(auto* hit=context_->GetElementAtPoint({float(x),float(y)});hit;hit=hit->GetParentNode())
        if(hit==menu)return true;
    return false;
}

void Ui::release_menu_option(Rml::Element* menu,Rml::Vector2f press,WPARAM wparam,LPARAM lparam)
{
    const Rml::Vector2f point{float(short(LOWORD(lparam))),float(short(HIWORD(lparam)))};
    RmlWin32::WindowProcedure(context_,ime_,window_,WM_RBUTTONUP,wparam,lparam);
    if(!menu || menu->IsClassSet("gone") || (point-press).Magnitude()<=3.f)return;
    auto* option=context_->GetElementAtPoint(point);
    while(option && option!=menu && option->GetTagName()!="button")option=option->GetParentNode();
    if(!option || option==menu || option->GetTagName()!="button" || option->HasAttribute("disabled"))return;
    // Options may sit inside groups or a submenu; only buttons that belong to this menu can be released on.
    for(auto* owner=option->GetParentNode();owner;owner=owner->GetParentNode())
        if(owner==menu){option->Click();return;}
}

void Ui::hold_menu(const char* id,Rml::Event& event)
{
    held_menu_.reset();
    auto* menu=kept_element(id);
    if(menu && !menu->IsClassSet("gone"))
        held_menu_={id,{event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f)}};
}

void Ui::layout_menu_groups(Rml::Element* menu)
{
    // A group shows only when one of its options does; a divider separates each shown group from the one before.
    bool first=true;
    for(int i=0;i<menu->GetNumChildren();++i) {
        auto* group=menu->GetChild(i);
        if(!group->IsClassSet("menu-group"))continue;
        bool any=false;
        for(int n=0;n<group->GetNumChildren() && !any;++n)any=group->GetChild(n)->GetTagName()=="button" && !group->GetChild(n)->IsClassSet("gone") && !group->GetChild(n)->IsClassSet("unavailable");
        group->SetClass("gone",!any);
        group->SetClass("menu-divided",any && !first);
        if(any)first=false;
    }
}

void Ui::show_object_menu(int x,int y,std::function<std::optional<session::AttachmentItem>()> detach_item,bool right_held)
{
    chat_menu_=std::exchange(chat_menu_next_,std::nullopt);chat_menu_only_=false;
    if(!hud_visible() || teleport_error_document_ || friend_request_document_)return;
    object_menu_drag_press_.reset();
    if(right_held)object_menu_drag_press_=Rml::Vector2f{float(x),float(y)};
    object_menu_detach_item_=std::move(detach_item);
    auto* menu=kept_element("object-menu");
    auto* detach=kept_element("object-menu-detach");
    const bool attachment=bool(object_menu_detach_item_);
    kept_element("object-menu-pay")->SetClass("gone",true);
    kept_element("object-menu-buy")->SetClass("gone",true);
    kept_element("object-menu-sit")->SetClass("gone",true);
    kept_element("object-menu-delete")->SetClass("gone",true);
    kept_element("object-menu-open")->SetClass("gone",true);
    kept_element("object-menu-take")->SetClass("gone",true);kept_element("object-menu-take-copy")->SetClass("gone",true);
    kept_element("object-menu-zoom")->SetClass("gone",true);
    kept_element("object-menu-edit")->SetClass("gone",false);
    sit_action_={};delete_action_={};open_action_={};take_action_={};take_copy_action_={};object_menu_zoom_.reset();
    detach->SetClass("gone",!attachment);
    const auto item=attachment ? object_menu_detach_item_() : std::nullopt;
    if(attachment && (!item || item->id==session::Uuid{} || !may_take_off(session::inventory_uuid(item->id))))detach->SetAttribute("disabled","");
    else detach->RemoveAttribute("disabled");
    auto* show_inventory=kept_element("object-menu-show-inventory");
    show_inventory->SetClass("gone",!attachment);
    if(attachment && (!item || item->id==session::Uuid{}))show_inventory->SetAttribute("disabled","");
    else show_inventory->RemoveAttribute("disabled");
    show_chat_menu_items();
    menu->SetClass("gone",false);
    object_menu_x_=x;object_menu_y_=y;
    place_object_menu();
}

void Ui::offer_object_zoom(std::optional<SelectionKey> key)
{
    object_menu_zoom_=key;
    kept_element("object-menu-zoom")->SetClass("gone",!key);
    place_object_menu();
}

void Ui::allow_object_edit(bool on)
{
    if(kept_element("object-menu-edit")->IsClassSet("gone")!=on)return;
    kept_element("object-menu-edit")->SetClass("gone",!on);
    place_object_menu();
}

void Ui::set_sit_action(std::function<std::optional<session::CommerceObject>()> action)
{
    sit_action_=std::move(action);
    kept_element("object-menu-sit")->SetClass("gone",!sit_action_);
    place_object_menu();
}

void Ui::set_stand_target(std::optional<session::CommerceObject> target)
{
    stand_target_=target;
    ground_sitting_=session_ && session_->ground_sitting();
    kept_element("stand-up")->SetClass("gone",(!stand_target_ && !ground_sitting_) || rlv_held(rlv::Behaviour::unsit));
    update_sit_hover();
}

// Alt+Shift+S: sit on the ground where the avatar stands, or stand up from a seat or the ground.
void Ui::toggle_sit_anywhere()
{
    if(!session_)return;
    const bool seated=stand_target_ || ground_sitting_;
    if(const auto* world=rlv_world();world && !(seated ? world->may_stand() : world->may_sit())) {refuse_rlv(seated ? "Stand" : "Sit");return;}
    if(stand_target_)session_->request_seat({*stand_target_,true});
    else if(ground_sitting_)session_->request_ground_seat(true);
    else session_->request_ground_seat(false);
}

void Ui::place_object_menu()
{
    auto* menu=kept_element("object-menu");
    if(menu->IsClassSet("gone"))return;
    context_->Update();
    const auto size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    menu->SetProperty("left",std::to_string(std::clamp(float(object_menu_x_)+2.f,0.f,std::max(0.f,float(width_)-size.x)))+"px");
    menu->SetProperty("top",std::to_string(std::clamp(float(object_menu_y_)+2.f,0.f,std::max(0.f,float(height_)-size.y)))+"px");
    context_->Update();
}

void Ui::hide_object_menu()
{
    kept_element("object-menu")->SetClass("gone",true);
    object_menu_drag_press_.reset();
    chat_menu_.reset();chat_menu_next_.reset();chat_menu_request_.reset();chat_menu_only_=false;
    object_menu_detach_item_={};
    sit_action_={};delete_action_={};open_action_={};take_action_={};take_copy_action_={};object_menu_zoom_.reset();
    if(!commerce_dialog_) {
        commerce_target_.reset();commerce_properties_.reset();commerce_prices_.reset();commerce_target_live_={};
    }
}

void Ui::update_object_menu(bool world_selected)
{
    if(kept_element("object-menu")->IsClassSet("gone"))return;
    const bool target_present=chat_menu_only_ || (object_menu_detach_item_ ?
        kept_element("object-menu-detach")->HasAttribute("disabled") || bool(object_menu_detach_item_()) :
        world_selected);
    if(!target_present || !hud_visible() || teleport_error_document_)hide_object_menu();
}

bool Ui::shoulder_camera() const {return kept_element("shoulder-camera")->HasAttribute("checked");}
bool Ui::right_click_transparent() const {return kept_element("right-click-transparent")->HasAttribute("checked");}
void Ui::set_camera_smoothing(float value) {
    camera_smoothing_=std::round(bounded_camera_smoothing(value)*100.f)/100.f;
    const auto text=slider_value(camera_smoothing_);
    auto* slider=static_cast<Rml::ElementFormControlInput*>(kept_element("camera-smoothing"));
    if(slider->GetValue()!=text)slider->SetValue(text);
    kept_element("camera-smoothing-value")->SetInnerRML(text+" s");
}
// Finding an element by id walks the whole document, and what is read on every frame asks for the
// same few dozen. They are found once and kept as observers; one that has gone is found again.
Rml::Element* Ui::kept_element(const char* id) const {
    auto& kept=kept_elements_[id];
    // Still what the document would give: alive, in this document, under this id.
    if(auto* element=kept.get();element && element->GetOwnerDocument()==document_ && element->GetId()==id)return element;
    auto* found=document_->GetElementById(id);
    kept=found ? found->GetObserverPtr() : Rml::ObserverPtr<Rml::Element>{};
    return found;
}
Rml::Element* Ui::kept_element(const std::string& id) const {
    const auto known=kept_named_.find(id);
    if(known!=kept_named_.end())
        if(auto* element=known->second.get();element && element->GetOwnerDocument()==document_ && element->GetId()==id)return element;
    auto* found=document_->GetElementById(id);
    // Ids made at the call can be many (one a conversation, one a row); only those found are kept, up to a bound.
    if(!found) {if(known!=kept_named_.end())kept_named_.erase(known);return nullptr;}
    if(kept_named_.size()>=4096)kept_named_.clear();
    kept_named_[id]=found->GetObserverPtr();
    return found;
}
bool Ui::sun_shadows() const {return kept_element("sun-shadows")->HasAttribute("checked");}
GraphicsSettings Ui::graphics_settings() const {
    GraphicsSettings result;
    for(const auto& choice:graphics_choices) {
        const auto text=static_cast<Rml::ElementFormControlSelect*>(kept_element(choice.control))->GetValue();
        float value=choice.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.*choice.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? graphics_choice(choice,value) : choice.fallback;
    }
    for(const auto& control:water_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.water.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.water=bounded_water_settings(result.water);
    result.water.nearby_reflections=kept_element("water-nearby-reflections")->HasAttribute("checked");
    result.water.planar_reflections=kept_element("water-planar-reflections")->HasAttribute("checked");
    result.water.cloud_reflections=kept_element("water-cloud-reflections")->HasAttribute("checked");
    for(const auto& control:bloom_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.bloom.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.bloom=bounded_bloom_settings(result.bloom);
    for(const auto& control:hdr_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.hdr.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.hdr=bounded_hdr_settings(result.hdr);
    result.hdr.enabled=kept_element("hdr")->HasAttribute("checked");
    for(const auto& control:depth_of_field_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.depth_of_field.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.depth_of_field=bounded_depth_of_field_settings(result.depth_of_field);
    result.bloom.automatic=kept_element("bloom-automatic")->HasAttribute("checked");
    result.sun_shadows=sun_shadows();
    result.reflection_probes=kept_element("reflection-probes")->HasAttribute("checked");
    for(const auto& control:shadow_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.shadows.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.shadows=bounded_shadow_settings(result.shadows);
    for(const auto& control:probe_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.probes.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.probes=bounded_probe_settings(result.probes);
    result.shadows.contact=kept_element("contact-shadows")->HasAttribute("checked");
    result.shadows.projector_soft=kept_element("projector-shadow-soft")->HasAttribute("checked");
    result.shadows.cache_middle=kept_element("shadow-cache-middle")->HasAttribute("checked");
    result.shadows.projector_contact=kept_element("projector-shadow-contact")->HasAttribute("checked");
    for(const auto& control:ambient_occlusion_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.ambient_occlusion.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.ambient_occlusion=bounded_ambient_occlusion_settings(result.ambient_occlusion);
    result.ambient_occlusion.enabled=kept_element("ambient-occlusion")->HasAttribute("checked");
    for(const auto& control:screen_gi_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.screen_gi.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.screen_gi=bounded_screen_gi_settings(result.screen_gi);
    result.screen_gi.enabled=kept_element("ssgi")->HasAttribute("checked");
    for(const auto& control:screen_reflection_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.screen_reflections.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.screen_reflections=bounded_screen_reflection_settings(result.screen_reflections);
    result.screen_reflections.enabled=kept_element("ssr")->HasAttribute("checked");
    for(const auto& control:skin_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.skin.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.skin=bounded_skin_settings(result.skin);
    result.skin.enabled=kept_element("skin-shading")->HasAttribute("checked");
    result.skin.outfit=kept_element("skin-outfit")->HasAttribute("checked");
    result.skin.hair_shadows=kept_element("skin-hair-shadows")->HasAttribute("checked");
    result.skin.show=kept_element("skin-show")->HasAttribute("checked"); // a check, never saved
    for(const auto& control:hair_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.hair.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.hair=bounded_hair_settings(result.hair);
    result.hair.enabled=kept_element("hair-shading")->HasAttribute("checked");
    result.hair.styled=kept_element("hair-styled")->HasAttribute("checked");
    result.hair.show=kept_element("hair-show")->HasAttribute("checked"); // a check, never saved
    for(const auto& control:avatar_physics_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.avatar_physics.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.avatar_physics=bounded_avatar_physics_settings(result.avatar_physics);
    result.avatar_physics.enabled=kept_element("avatar-physics")->HasAttribute("checked");
    result.avatar_physics.others=kept_element("avatar-physics-others")->HasAttribute("checked");
    for(const auto& control:volumetric_fog_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.volumetric_fog.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.volumetric_fog=bounded_volumetric_fog_settings(result.volumetric_fog);
    result.volumetric_fog.enabled=kept_element("volumetric-fog")->HasAttribute("checked");
    for(const auto& control:motion_blur_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.motion_blur.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.motion_blur=bounded_motion_blur_settings(result.motion_blur);
    result.motion_blur.enabled=kept_element("motion-blur")->HasAttribute("checked");
    result.motion_blur.camera=kept_element("motion-blur-camera")->HasAttribute("checked");
    result.motion_blur.objects=kept_element("motion-blur-objects")->HasAttribute("checked");
    for(const auto& control:post_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.post.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.post=bounded_post_settings(result.post);
    for(const auto& control:sun_flare_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.sun_flare.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.sun_flare=bounded_sun_flare_settings(result.sun_flare);
    result.sun_flare.enabled=kept_element("sun-flare")->HasAttribute("checked");
    result.physical_sky=kept_element("physical-sky")->HasAttribute("checked");
    for(const auto& control:physical_sky_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.physical_sky_look.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.physical_sky_look=bounded_physical_sky_settings(result.physical_sky_look);
    result.physical_sky_look.matched=kept_element("physical-sky-matched")->HasAttribute("checked");
    // Clouds page.
    for(const auto& control:cloud_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.clouds.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.clouds.mode=cloud_mode(static_cast<Rml::ElementFormControlSelect*>(kept_element("cloud-mode"))->GetValue()).value_or(CloudSettings{}.mode);
    result.clouds.quality=cloud_quality(static_cast<Rml::ElementFormControlSelect*>(kept_element("cloud-quality"))->GetValue()).value_or(CloudSettings{}.quality);
    result.clouds=bounded_cloud_settings(result.clouds);
    // Rez effect page.
    for(const auto& control:rez_controls) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->GetValue();
        float value=control.fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.rez.*control.member=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? value : control.fallback;
    }
    result.rez.style=rez_style(static_cast<Rml::ElementFormControlSelect*>(kept_element("rez-style"))->GetValue()).value_or(RezSettings{}.style);
    result.rez=bounded_rez_settings(result.rez);
    result.automatic_exposure=kept_element("automatic-exposure")->HasAttribute("checked");
    const auto antialiasing=static_cast<Rml::ElementFormControlSelect*>(kept_element("antialiasing"))->GetValue();
    result.temporal_aa=antialiasing=="temporal";
    result.resolution_scaling=kept_element("resolution-scaling")->HasAttribute("checked");
    result.frame_generation=kept_element("frame-generation")->HasAttribute("checked");
    result.dlss=antialiasing=="dlss";
    result.variable_rate_shading=kept_element("variable-rate-shading")->HasAttribute("checked");
    {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element("shading-rate-threshold"))->GetValue();
        float value=.02f;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.shading_rate_threshold=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() && std::isfinite(value) ? std::clamp(value,.01f,.1f) : .02f;
    }
    {
        const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element("taa-sharpen"))->GetValue();
        float value=.5f;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        result.taa_sharpen=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() && std::isfinite(value) ? std::clamp(value,0.f,1.f) : .5f;
    }
    result.vsync=kept_element("vsync")->HasAttribute("checked");
    result.time_of_day=time_of_day_;result.day_position=day_position_;
    return result;
}
// A generator the GPU cannot run shows as the one that runs in its place (Renderer::set_frame_generation).
void Ui::show_running_generator() {
    auto* generator=static_cast<Rml::ElementFormControlSelect*>(kept_element("frame-generator"));
    if(!graphics_support_ || generator->GetSelection()>=0)return;
    const auto frames=graphics_support_->dlss_frames_max;
    generator->SetValue(frames ? std::to_string(std::min(frames+1,4u)) : "0");
}

void Ui::set_graphics_support(const GraphicsSupport& support,bool scaling_follows) {
    if(!document_ || graphics_support_==support)return;
    graphics_support_=support;
    const bool restoring=std::exchange(restoring_preferences_,true);
    // The saved choice stays as it was, for a GPU that can run it; the page shows what runs in its place.
    auto* antialiasing=static_cast<Rml::ElementFormControlSelect*>(kept_element("antialiasing"));
    int dlss_option=-1;
    for(int i=0;i<antialiasing->GetNumOptions();++i)if(antialiasing->GetOption(i)->GetAttribute<Rml::String>("value","")=="dlss")dlss_option=i;
    if(support.dlss && dlss_option<0)antialiasing->Add("NVIDIA DLSS","dlss");
    if(!support.dlss && dlss_option>=0) {
        const bool chosen=antialiasing->GetValue()=="dlss";
        antialiasing->Remove(dlss_option);
        if(chosen)antialiasing->SetValue("temporal");
    }
    // Resolution scaling nobody has chosen follows DLSS: half the window's size, a quarter of the pixels to shade, while
    // DLSS is the method and runs, and the window's own size where it does not (temporal antialiasing is soft from
    // half). Changing either control or the method saves both (the change handler below), and that choice then stays.
    if(scaling_follows) {
        const bool half=antialiasing->GetValue()=="dlss";
        if(UserPrefs::Get("graphics.resolution_scaling",nlohmann::json()).is_null())
            for(const char* id:{"resolution-scaling","aa-resolution-scaling"}) {if(half)kept_element(id)->SetAttribute("checked","");else kept_element(id)->RemoveAttribute("checked");}
        if(UserPrefs::Get("graphics.resolution_scale",nlohmann::json()).is_null())
            for(const char* id:{"resolution-scale","aa-resolution-scale"})static_cast<Rml::ElementFormControlSelect*>(kept_element(id))->SetValue(graphics_value(half ? .5f : .75f));
    }
    auto* generator=static_cast<Rml::ElementFormControlSelect*>(kept_element("frame-generator"));
    const auto wanted=generator->GetValue();
    generator->RemoveAll();
    generator->Add("AMD FSR","0");
    for(const unsigned shown:{2u,3u,4u,6u})if(shown-1<=support.dlss_frames_max)generator->Add("NVIDIA DLSS "+std::to_string(shown)+"x",std::to_string(shown));
    generator->SetValue(wanted);
    show_running_generator();
    generator->GetParentNode()->SetClass("gone",!support.dlss_frames_max);
    for(const char* id:{"variable-rate-shading","shading-rate-threshold"})kept_element(id)->GetParentNode()->SetClass("gone",!support.variable_rate_shading);
    restoring_preferences_=restoring;
}

void Ui::set_graphics_settings(const GraphicsSettings& value) {
    const bool restoring=restoring_preferences_;restoring_preferences_=true;
    set_time_of_day(value.time_of_day,false);
    set_day_position(value.day_position);
    for(const auto& choice:graphics_choices)
        static_cast<Rml::ElementFormControlSelect*>(kept_element(choice.control))->SetValue(graphics_value(graphics_choice(choice,value.*choice.member)));
    show_running_generator();
    // One method or none; DLSS runs temporal antialiasing underneath whichever flag is set. The Antialiasing page's
    // own copies of the Resolution page's two scaling controls follow them.
    static_cast<Rml::ElementFormControlSelect*>(kept_element("antialiasing"))->SetValue(value.dlss && (!graphics_support_ || graphics_support_->dlss) ? "dlss" : value.temporal_aa || value.dlss ? "temporal" : "none");
    static_cast<Rml::ElementFormControlSelect*>(kept_element("aa-resolution-scale"))->SetValue(static_cast<Rml::ElementFormControlSelect*>(kept_element("resolution-scale"))->GetValue());
    const auto water=bounded_water_settings(value.water);
    for(const auto& control:water_controls) {
        const auto formatted=slider_value(water.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto depth_of_field=bounded_depth_of_field_settings(value.depth_of_field);
    for(const auto& control:depth_of_field_controls) {
        const auto formatted=screen_value(control,depth_of_field.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto bloom=bounded_bloom_settings(value.bloom);
    for(const auto& control:bloom_controls) {
        const auto formatted=slider_value(bloom.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto hdr=bounded_hdr_settings(value.hdr);
    for(const auto& control:hdr_controls) {
        const auto formatted=screen_value(control,hdr.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    if(hdr.peak<=0)text("hdr-peak-value","Auto");
    const auto ambient_occlusion=bounded_ambient_occlusion_settings(value.ambient_occlusion);
    for(const auto& control:ambient_occlusion_controls) {
        const auto formatted=slider_value(ambient_occlusion.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto screen_gi=bounded_screen_gi_settings(value.screen_gi);
    for(const auto& control:screen_gi_controls) {
        const auto formatted=screen_value(control,screen_gi.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto screen_reflections=bounded_screen_reflection_settings(value.screen_reflections);
    for(const auto& control:screen_reflection_controls) {
        const auto formatted=screen_value(control,screen_reflections.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto skin=bounded_skin_settings(value.skin);
    for(const auto& control:skin_controls) {
        const auto formatted=skin_value(control,skin.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto hair=bounded_hair_settings(value.hair);
    for(const auto& control:hair_controls) {
        const auto formatted=control.whole ? Rml::String(std::to_string(std::lround(hair.*control.member))) : slider_value(hair.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto physics=bounded_avatar_physics_settings(value.avatar_physics);
    for(const auto& control:avatar_physics_controls) {
        const auto formatted=slider_value(physics.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto fog=bounded_volumetric_fog_settings(value.volumetric_fog);
    for(const auto& control:volumetric_fog_controls) {
        const auto formatted=slider_value(fog.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto blur=bounded_motion_blur_settings(value.motion_blur);
    for(const auto& control:motion_blur_controls) {
        const auto formatted=slider_value(blur.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto post=bounded_post_settings(value.post);
    for(const auto& control:post_controls) {
        const auto formatted=slider_value(post.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto flare=bounded_sun_flare_settings(value.sun_flare);
    for(const auto& control:sun_flare_controls) {
        const auto formatted=slider_value(flare.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto look=bounded_physical_sky_settings(value.physical_sky_look);
    for(const auto& control:physical_sky_controls) {
        const auto formatted=slider_value(look.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    // Clouds page.
    const auto clouds=bounded_cloud_settings(value.clouds);
    for(const auto& control:cloud_controls) {
        const auto formatted=cloud_value(control,clouds.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    static_cast<Rml::ElementFormControlSelect*>(kept_element("cloud-mode"))->SetValue(Rml::String(cloud_mode_names[unsigned(clouds.mode)]));
    static_cast<Rml::ElementFormControlSelect*>(kept_element("cloud-quality"))->SetValue(Rml::String(cloud_quality_names[unsigned(clouds.quality)]));
    // Rez effect page.
    const auto rez=bounded_rez_settings(value.rez);
    for(const auto& control:rez_controls) {
        const auto formatted=slider_value(rez.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    static_cast<Rml::ElementFormControlSelect*>(kept_element("rez-style"))->SetValue(Rml::String(rez_style_names[unsigned(rez.style)]));
    {
        const auto formatted=slider_value(std::isfinite(value.taa_sharpen) ? std::clamp(value.taa_sharpen,0.f,1.f) : .5f);
        static_cast<Rml::ElementFormControlInput*>(kept_element("taa-sharpen"))->SetValue(formatted);
        text("taa-sharpen-value",formatted);
    }
    {
        const auto formatted=slider_value(std::isfinite(value.shading_rate_threshold) ? std::clamp(value.shading_rate_threshold,.01f,.1f) : .02f);
        static_cast<Rml::ElementFormControlInput*>(kept_element("shading-rate-threshold"))->SetValue(formatted);
        text("shading-rate-threshold-value",formatted);
    }
    const auto probe_settings=bounded_probe_settings(value.probes);
    for(const auto& control:probe_controls) {
        const auto formatted=screen_value(control,probe_settings.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),formatted);
    }
    const auto shadow_settings=bounded_shadow_settings(value.shadows);
    for(const auto& control:shadow_controls) {
        const auto formatted=shadow_value(control,shadow_settings.*control.member);
        static_cast<Rml::ElementFormControlInput*>(kept_element(control.id))->SetValue(formatted);
        text((Rml::String(control.id)+"-value").c_str(),shadow_label(control,shadow_settings.*control.member));
    }
    for(const auto& [id,enabled]:{std::pair{"water-nearby-reflections",water.nearby_reflections},std::pair{"water-planar-reflections",water.planar_reflections},std::pair{"water-cloud-reflections",water.cloud_reflections},std::pair{"sun-shadows",value.sun_shadows},std::pair{"contact-shadows",value.shadows.contact},std::pair{"projector-shadow-soft",value.shadows.projector_soft},std::pair{"shadow-cache-middle",value.shadows.cache_middle},std::pair{"projector-shadow-contact",value.shadows.projector_contact},std::pair{"reflection-probes",value.reflection_probes},
                                  std::pair{"ambient-occlusion",ambient_occlusion.enabled},std::pair{"ssgi",screen_gi.enabled},std::pair{"ssr",screen_reflections.enabled},std::pair{"skin-shading",skin.enabled},std::pair{"skin-outfit",skin.outfit},std::pair{"skin-hair-shadows",skin.hair_shadows},std::pair{"skin-show",skin.show},std::pair{"hair-shading",hair.enabled},std::pair{"hair-styled",hair.styled},std::pair{"hair-show",hair.show},std::pair{"avatar-physics",physics.enabled},std::pair{"avatar-physics-others",physics.others},std::pair{"volumetric-fog",fog.enabled},std::pair{"motion-blur",blur.enabled},std::pair{"motion-blur-camera",blur.camera},std::pair{"motion-blur-objects",blur.objects},std::pair{"sun-flare",flare.enabled},std::pair{"physical-sky",value.physical_sky},std::pair{"physical-sky-matched",value.physical_sky_look.matched},std::pair{"automatic-exposure",value.automatic_exposure},std::pair{"resolution-scaling",value.resolution_scaling},std::pair{"aa-resolution-scaling",value.resolution_scaling},std::pair{"frame-generation",value.frame_generation},std::pair{"variable-rate-shading",value.variable_rate_shading},std::pair{"bloom-automatic",bloom.automatic},std::pair{"hdr",hdr.enabled},std::pair{"vsync",value.vsync}}) {
        auto* control=kept_element(id);if(enabled)control->SetAttribute("checked","");else control->RemoveAttribute("checked");
    }
    show_graphics_preset(value);
    restoring_preferences_=restoring;
}
// Settings > Graphics > Preset shows the preset the settings match, or Custom.
void Ui::show_graphics_preset(const GraphicsSettings& value) {
    const auto* preset=matching_graphics_preset(value);
    auto* select=static_cast<Rml::ElementFormControlSelect*>(kept_element("graphics-preset"));
    const Rml::String shown=preset ? preset->name : "custom";
    if(select->GetValue()==shown)return;
    const bool restoring=std::exchange(restoring_preferences_,true);
    select->SetValue(shown);
    restoring_preferences_=restoring;
}
void Ui::set_sun_shadows(bool enabled) {
    const bool restoring=restoring_preferences_;restoring_preferences_=true;
    auto* control=kept_element("sun-shadows");
    if(enabled)control->SetAttribute("checked","");else control->RemoveAttribute("checked");
    restoring_preferences_=restoring;
}
bool Ui::show_look_targets() const {return kept_element("show-look-targets")->HasAttribute("checked");}
bool Ui::render_thread() const {return kept_element("render-thread")->HasAttribute("checked");}
void Ui::set_look_targets(std::span<const avatar::LookTarget> targets,const Camera& camera,const session::Uuid& self) {
    static_cast<UiLookTargets*>(kept_element("look-targets"))->Set(targets,camera,self,width_,height_,show_look_targets());
}
void Ui::update_wearing() {
    const auto before=wearing_.revision();const auto now=std::chrono::steady_clock::now();
    wearing_.update(session_,session_ ? session_->inventory() : nullptr,attached_items_,attachments_ready_,now);
    if (const auto notice=wearing_.take_notice();!notice.empty()) {
        outfits_message_=notice;inventory_notice_=notice;inventory_notice_until_=now+std::chrono::seconds(8);
        inventory_revision_=UINT64_MAX;inventory_refresh_={};outfits_revision_=UINT64_MAX;outfits_refresh_={};
    }
    if (wearing_.revision()!=before) {inventory_revision_=UINT64_MAX;inventory_refresh_={};outfits_revision_=UINT64_MAX;outfits_refresh_={};}
}
void Ui::set_attached_items(std::set<std::string> ids,bool ready,std::map<std::string,unsigned> points) {
    if (points!=attachment_points_) {attachment_points_=std::move(points);inventory_revision_=UINT64_MAX;inventory_refresh_={};outfits_revision_=UINT64_MAX;}
    if (ids!=attached_items_ || ready!=attachments_ready_) {
        attached_items_=std::move(ids);attachments_ready_=ready;inventory_revision_=UINT64_MAX;inventory_refresh_={};
        auto* menu=kept_element("inventory-item-menu");
        if (menu && !menu->IsClassSet("gone") && !inventory_context_folder_) {
            const auto attach=inventory_attachment_targets();
            // The rest of the menu stays useful; only the attachment option depends on attachment state.
            auto* action=kept_element("inventory-attachment-action");
            const auto clothing=inventory_model_?inventory_model_->clothing(inventory_context_item_):std::optional<session::InventoryItem>{};
            if (!clothing) action->SetClass("gone",!ready || attach.items.empty());
            if (!clothing && ready && !attach.items.empty()) text("inventory-attachment-action",attach.detach?"Detach":"Attach");
            layout_menu_groups(menu);
        }
    }
}
void Ui::set_nameplates(std::span<const avatar::NameplateAnchor> anchors,const Camera& camera,unsigned width,unsigned height,const session::Uuid& self) {
    using namespace DirectX;
    // Settings > General. Hiding my group title is a flag on every AgentUpdate, so the session is told each frame.
    const auto checked=[&](const char* id){auto* element=kept_element(id);return !element || element->HasAttribute("checked");};
    if(session_)session_->set_hide_group_title(!checked("group-title-show-mine"));
    auto* layer=kept_element("nameplates"); if (!layer) return;
    const bool show_self=checked("nameplate-self"),show_others=checked("nameplate-others"),show_groups=checked("group-title-show-others");
    const bool friends_only=!show_others && kept_element("nameplate-friends") && kept_element("nameplate-friends")->HasAttribute("checked");
    std::unordered_map<std::string,Rml::Element*> existing;
    for (int i=0;i<layer->GetNumChildren();++i) {
        auto* element=layer->GetChild(i); existing.emplace(element->GetAttribute<Rml::String>("data-id",""),element);
    }
    std::unordered_set<std::string> visible;
    auto names=session_?session_->avatar_names():std::shared_ptr<session::AvatarNames>{};
    auto relative=camera; relative.position={};
    const auto projection=width && height ? camera_view(relative)*camera_projection(relative,width,height) : XMMatrixIdentity();
    const float fade_start=std::max(0.f,layer->GetAttribute<float>("data-fade-start",20.f));
    const float fade_end=std::max(fade_start+1.f,layer->GetAttribute<float>("data-fade-end",64.f));
    unsigned considered=0;
    // RLV: tags hidden past a distance from the avatar (from the eyes in mouselook, which leaves its own anchor out), and
    // names drawn as stand-ins.
    const bool tags_limited=rlv_held(rlv::Behaviour::shownametags),names_hidden=rlv_held(rlv::Behaviour::shownames);
    XMFLOAT3 tags_from{camera.position.x,-camera.position.z,camera.position.y};
    if (tags_limited) for (const auto& anchor:anchors) if (anchor.id==self) {tags_from=anchor.position; break;}
    for (const auto& anchor:anchors) {
        if (!hud_visible() || !width || !height || considered>=128) break;
        if (tags_limited && anchor.id!=self) {
            const float ax=anchor.position.x-tags_from.x,ay=anchor.position.y-tags_from.y,az=anchor.position.z-tags_from.z;
            if (!tag_shown(anchor.id,std::sqrt(ax*ax+ay*ay+az*az))) continue;
        }
        // My own hidden nameplate still shows my voice indicator, on its own.
        const bool voice_only=anchor.id==self && !show_self;
        // A friend behind a stand-in is anybody: neither the colour nor the friends-only setting may tell.
        const bool stranger=names_hidden && person_hidden(anchor.id,false),friendly=is_friend(anchor.id) && !stranger;
        if (anchor.id!=self && !show_others && !(friends_only && friendly)) continue;
        XMFLOAT4 clip; const auto& p=anchor.position;
        const float dx=p.x-camera.position.x,dy=p.z-camera.position.y,dz=-p.y-camera.position.z;
        const float distance=std::sqrt(dx*dx+dy*dy+dz*dz);
        if(!std::isfinite(distance) || distance>=fade_end || distance>bounded_draw_distance(camera.draw_distance))continue;
        const float t=std::clamp((distance-fade_start)/(fade_end-fade_start),0.f,1.f);
        const int alpha=int(std::lround((1.f-t*t*(3.f-2.f*t))*255.f));
        if(!alpha)continue;
        XMStoreFloat4(&clip,XMVector4Transform(XMVectorSet(p.x-camera.position.x,p.z-camera.position.y,-p.y-camera.position.z,1),projection));
        if (!std::isfinite(clip.x) || !std::isfinite(clip.y) || !std::isfinite(clip.z) || !std::isfinite(clip.w) ||
            clip.w<=0 || clip.z<0 || clip.z>clip.w || std::abs(clip.x)>clip.w || std::abs(clip.y)>clip.w) continue;
        ++considered;
        const auto resolved=names?names->get(anchor.id):std::optional<session::AvatarName>{};
        auto text_value=nameplate_text(anchor,resolved);
        if (stranger) {text_value.display=person_name(anchor.id,{}); text_value.username.clear();}
        if (anchor.id!=self && !show_groups) text_value.group.clear();
        if (voice_only) text_value={};
        else if (text_value.display.empty() && text_value.group.empty()) continue;
        const auto id=session::inventory_uuid(anchor.id); visible.insert(id);
        Rml::Element* panel=nullptr;
        if (auto it=existing.find(id);it!=existing.end()) panel=it->second;
        else {
            auto element=document_->CreateElement("div");element->SetClass("nameplate",true);element->SetAttribute("data-id",id);
            element->AddEventListener("mousedown",this);
            for (const char* cls:{"nameplate-group","nameplate-display","nameplate-user"}) {
                auto line=document_->CreateElement("span");line->SetClass(cls,true);line->AppendChild(document_->CreateTextNode(""));element->AppendChild(std::move(line));
            }
            panel=layer->AppendChild(std::move(element));
        }
        if(panel->GetAttribute<int>("data-alpha",-1)!=alpha) {
            panel->SetAttribute("data-alpha",alpha);panel->SetProperty("opacity",std::to_string(float(alpha)/255.f));
        }
        const float depth=clip.z/clip.w;
        if(panel->GetAttribute<float>("data-depth",-1.f)!=depth) {
            char buffer[32];const auto result=std::to_chars(std::begin(buffer),std::end(buffer),depth);
            panel->SetAttribute("data-depth",depth);panel->SetProperty("--world-depth",std::string(buffer,result.ptr)+"px");
        }
        panel->SetClass("friend",friendly);panel->SetClass("voice-only",voice_only);
        const std::string values[]{text_value.group,text_value.display,text_value.username};
        for (int i=0;i<3;++i) {
            auto* line=panel->GetChild(i);auto* text=static_cast<Rml::ElementText*>(line->GetFirstChild());
            if (text->GetText()!=values[i]) text->SetText(values[i]);
            line->SetClass("gone",values[i].empty());
        }
        update_nameplate_voice(panel,anchor.id);
        const int x=int((clip.x/clip.w*.5f+.5f)*width),bottom=int((.5f+clip.y/clip.w*.5f)*height);
        const auto left=std::to_string(x)+"px", lower=std::to_string(bottom)+"px";
        if (panel->GetAttribute<Rml::String>("data-left","")!=left) {panel->SetAttribute("data-left",left);panel->SetProperty("left",left);}
        if (panel->GetAttribute<Rml::String>("data-bottom","")!=lower) {panel->SetAttribute("data-bottom",lower);panel->SetProperty("bottom",lower);}
    }
    for (const auto& [id,element]:existing) if (!visible.contains(id)) layer->RemoveChild(element);
    if(auto* menu=kept_element("avatar-menu");menu && !menu->HasAttribute("data-pinned") && !visible.contains(menu->GetAttribute<Rml::String>("data-avatar","")))menu->SetClass("gone",true);
}
void Ui::set_hover_texts(std::span<const world::HoverTextPlacement> texts,const Camera& camera,const avatar::hud::View& hud,unsigned width,unsigned height) {
    using namespace DirectX;
    auto* layer=kept_element("hover-texts"); if (!layer) return;
    // The drop shadow is a whole number of pixels (RmlUi takes no other unit for it): one at 1080 lines.
    const int shadow=std::max(1,int(std::lround(float(height)/1080.f)));
    if (layer->GetAttribute<int>("data-shadow",0)!=shadow) {
        const auto offset=std::to_string(shadow)+"px";
        layer->SetAttribute("data-shadow",shadow);layer->SetProperty("font-effect","shadow("+offset+" "+offset+" black)");
    }
    std::unordered_map<std::string,Rml::Element*> existing;
    for (int i=0;i<layer->GetNumChildren();++i) {auto* element=layer->GetChild(i);existing.emplace(element->GetAttribute<Rml::String>("data-id",""),element);}
    // As the reference viewer: world text fades out between these distances from the camera and
    // is not drawn past the maximum; HUD text never fades.
    const float fade_start=std::max(0.f,layer->GetAttribute<float>("data-fade-start",8.f));
    const float fade_end=std::max(fade_start+.01f,layer->GetAttribute<float>("data-fade-end",12.f));
    const float max_distance=std::clamp(layer->GetAttribute<float>("data-max-distance",64.f),0.f,300.f);
    const bool shown=hud_visible() && width && height;
    const bool hud_shown=shown && hud.width && hud.height && std::isfinite(hud.zoom) && hud.zoom>0;
    auto relative=camera;relative.position={};
    const auto projection=shown ? camera_view(relative)*camera_projection(relative,width,height) : XMMatrixIdentity();
    struct Candidate {const world::HoverTextPlacement* placement=nullptr;float distance=0,alpha=1,x=0,bottom=0,depth=0;};
    std::vector<Candidate> candidates;
    const bool some_hidden=hides_hover_texts();const int reading=hover_text_reading();
    // What stays from the last call was written as they were read then.
    const bool read_anew=std::exchange(hover_reading_,reading)!=reading;
    if (shown) for (const auto& placement:texts) {
        if (!placement.text || placement.text->color[3]<3) continue;
        if (some_hidden && !hover_text_shown(placement.text->prim,placement.hud)) continue;
        const auto& p=placement.position;
        if (!std::all_of(p.begin(),p.end(),[](float v){return std::isfinite(v);})) continue;
        if (placement.hud) {
            if (hud_shown) candidates.push_back({&placement,0,1,(p[2]*hud.zoom/hud.aspect()+.5f)*width,(.5f+p[1]*hud.zoom)*height,0});continue;
        }
        const float dx=p[0]-camera.position.x,dy=p[1]-camera.position.y,dz=p[2]-camera.position.z;
        const float center=std::sqrt(dx*dx+dy*dy+dz*dz);
        if (!std::isfinite(center) || center<.01f || center-1.f>max_distance || center>bounded_draw_distance(camera.draw_distance)) continue;
        // Toward the camera by the prim's radius, so the prim does not hide its own text.
        const float distance=center-std::min(placement.radius,std::max(0.f,center-.3f));
        const float alpha=distance>fade_start ? 1.f-(distance-fade_start)/(fade_end-fade_start) : 1.f;
        if (alpha<=0) continue;
        const float k=distance/center;XMFLOAT4 clip;
        XMStoreFloat4(&clip,XMVector4Transform(XMVectorSet(dx*k,dy*k,dz*k,1),projection));
        if (!std::isfinite(clip.x) || !std::isfinite(clip.y) || !std::isfinite(clip.z) || !std::isfinite(clip.w) ||
            clip.w<=0 || clip.z<0 || clip.z>clip.w) continue;
        // The text rises above its anchor and spreads either side, so an anchor just off screen can still show it.
        if (std::abs(clip.x)>1.5f*clip.w || clip.y<-1.5f*clip.w || clip.y>clip.w) continue;
        candidates.push_back({&placement,distance,alpha,(clip.x/clip.w*.5f+.5f)*width,(.5f+clip.y/clip.w*.5f)*height,clip.z/clip.w});
    }
    // The nearest (HUD text first) when there are too many to show.
    constexpr std::size_t limit=256;
    if (candidates.size()>limit) {
        std::nth_element(candidates.begin(),candidates.begin()+limit,candidates.end(),[](const auto& a,const auto& b){return a.distance<b.distance;});
        candidates.resize(limit);
    }
    std::unordered_set<std::string> visible;
    for (const auto& candidate:candidates) {
        const auto& placement=*candidate.placement;const auto& text=*placement.text;
        auto id=std::to_string(text.object);
        if (!visible.insert(id).second) continue;
        Rml::Element* panel=nullptr;
        if (auto it=existing.find(id);it!=existing.end()) panel=it->second;
        else {
            auto element=document_->CreateElement("div");element->SetClass("hover-text",true);element->SetAttribute("data-id",id);
            panel=layer->AppendChild(std::move(element));
        }
        if (read_anew || panel->GetAttribute<Rml::String>("data-text","")!=text.text) {
            panel->SetAttribute("data-text",text.text);
            while (panel->GetNumChildren()) panel->RemoveChild(panel->GetChild(0));
            for (const auto& line:world::hover_text_lines(reading ? readable_hover_text(text.text) : text.text)) {
                auto span=document_->CreateElement("span");span->AppendChild(document_->CreateTextNode(line));panel->AppendChild(std::move(span));
            }
        }
        const int color=(text.color[0]<<16)|(text.color[1]<<8)|text.color[2];
        if (panel->GetAttribute<int>("data-color",-1)!=color) {
            char value[8];std::snprintf(value,sizeof value,"#%06x",color);
            panel->SetAttribute("data-color",color);panel->SetProperty("color",value);
        }
        // The text's own alpha and the distance fade; opacity carries both to the glyphs and their shadow.
        const int alpha=int(std::lround(text.color[3]*candidate.alpha));
        if (panel->GetAttribute<int>("data-alpha",-1)!=alpha) {
            panel->SetAttribute("data-alpha",alpha);panel->SetProperty("opacity",std::to_string(float(alpha)/255.f));
        }
        panel->SetClass("hud",placement.hud);
        if (placement.hud) {
            if (panel->GetAttribute<float>("data-zoom",-1.f)!=hud.zoom) {
                panel->SetAttribute("data-zoom",hud.zoom);panel->SetAttribute("data-depth",-1.f);
                panel->SetProperty("transform","translateX(-50%) scale("+std::to_string(hud.zoom)+")");
            }
        } else if (panel->GetAttribute<float>("data-depth",-1.f)!=candidate.depth) {
            char buffer[32];const auto result=std::to_chars(std::begin(buffer),std::end(buffer),candidate.depth);
            panel->SetAttribute("data-depth",candidate.depth);panel->SetAttribute("data-zoom",-1.f);
            panel->SetProperty("transform","translateX(-50%) translateZ("+std::string(buffer,result.ptr)+"px)");
        }
        // Farther text is drawn first, so nearer text and its shadow lie over it; HUD text over all.
        const int order=placement.hud ? 100000 : int(std::lround((max_distance+2.f-std::min(candidate.distance,max_distance+2.f))*16.f));
        if (panel->GetAttribute<int>("data-order",-1)!=order) {panel->SetAttribute("data-order",order);panel->SetProperty("z-index",std::to_string(order));}
        const auto left=std::to_string(int(std::lround(candidate.x)))+"px",bottom=std::to_string(int(std::lround(candidate.bottom)))+"px";
        if (panel->GetAttribute<Rml::String>("data-left","")!=left) {panel->SetAttribute("data-left",left);panel->SetProperty("left",left);}
        if (panel->GetAttribute<Rml::String>("data-bottom","")!=bottom) {panel->SetAttribute("data-bottom",bottom);panel->SetProperty("bottom",bottom);}
    }
    for (const auto& [id,element]:existing) if (!visible.contains(id)) layer->RemoveChild(element);
}

bool Ui::keyboard_captured() const
{
    if (!hud_visible() || teleport_error_document_ || friend_request_document_) return true;
    return inventory_keyboard_active() || friends_keyboard_active() || inventory_hotkey_held_ || focus_keys()!=FocusKeys::none;
}

Ui::FocusKeys Ui::focus_keys() const
{
    auto* focus=context_ ? context_->GetFocusElement() : nullptr;
    if (!focus) return FocusKeys::none;
    const auto& tag=focus->GetTagName();
    if (tag=="textarea" || tag=="prism-code-editor") return FocusKeys::typing;
    if (tag=="prism-color-surface") return FocusKeys::arrows;
    if (auto* select=dynamic_cast<Rml::ElementFormControlSelect*>(focus)) return select->IsSelectBoxVisible() ? FocusKeys::typing : FocusKeys::arrows;
    if (tag!="input") return FocusKeys::none;
    const auto type=focus->GetAttribute<Rml::String>("type","text");
    if (type=="range") return FocusKeys::arrows;
    return type=="checkbox" || type=="radio" || type=="button" || type=="submit" ? FocusKeys::none : FocusKeys::typing;
}

bool Ui::keyboard_activates_focus() const
{
    auto* focus=context_ ? context_->GetFocusElement() : nullptr;
    return focus && focus->IsPseudoClassSet("focus-visible") && focus->GetComputedValues().tab_index()==Rml::Style::TabIndex::Auto;
}

void Ui::update(unsigned width, unsigned height,bool diagnostics,bool profile,bool layout)
{
    const auto update_start = diagnostics || profile ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    auto phase_start=update_start;
    update_timings_={};
    const auto finish_phase=[&](double& value) {
        if (profile) {
            const auto now=std::chrono::steady_clock::now();
            value=std::chrono::duration<double,std::milli>(now-phase_start).count(); phase_start=now;
        }
    };
    service_session();
    update_environment();
    update_test_scenes(); // a test scene has no session
    update_texture_upload();
    update_object_commerce();update_script_dialog();
    if (session_) if (auto notice=session_->poll_attachment_notice();!notice.empty()) {
        if ((!outfits_wear_folder_.empty() || wearing_.busy())) {if(session_ && outfits_reorder_waiting_)session_->cancel_outfit_reorder();outfits_wear_folder_.clear();outfits_wear_queue_.clear();outfits_wear_pending_.reset();outfits_reorder_items_.clear();outfits_reorder_waiting_=false;collection_commit_.clear();outfits_message_=notice;outfits_revision_=UINT64_MAX;outfits_refresh_={};}
        inventory_notice_=std::move(notice);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
        inventory_revision_=UINT64_MAX;inventory_refresh_={};
    }
    if (!inventory_notice_.empty() && std::chrono::steady_clock::now()>=inventory_notice_until_) {
        inventory_notice_.clear();inventory_revision_=UINT64_MAX;inventory_refresh_={};
    }
    finish_phase(update_timings_.session);
    update_cache_button();
    update_performance_capture();
    update_agent_control();
    update_streaming();
    if (keymap_ && keymap_->revision()!=keybindings_revision_) {keybindings_revision_=keymap_->revision();render_keybindings();refresh_shortcut_labels();}
    update_resource_monitor();
    update_feature_costs();
    finish_phase(update_timings_.controls);
    refresh_inventory();
    update_outfit_wear();
    update_wearing();
    update_inventory_undo();
    update_sl_time();
    refresh_outfits();
    refresh_ao();
    finish_phase(update_timings_.inventory);
    if (width != width_ || height != height_) {
        width_ = width; height_ = height;
        context_->SetDimensions({int(width),int(height)});
    }
    const auto now = std::chrono::steady_clock::now();
    if (now >= next_watch_) {
        next_watch_ = now + std::chrono::milliseconds(500);
        auto files = scan_files();
        if (files != watched_ && !ime_.IsComposing()) { watched_ = std::move(files); reload(); }
    }
    finish_phase(update_timings_.watch);
    update_photo_mode();
    update_window_tray();
    update_texture_viewer();
    update_texture_picker();
    update_build_color();
    update_matballs();
    finish_phase(update_timings_.context);
    update_first_ms_ = diagnostics || profile ? std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-update_start).count() : 0.;
    update_ms_ = update_first_ms_;
    if (layout) update_layout(diagnostics,profile);
}

void Ui::update_layout(bool diagnostics,bool profile)
{
    const auto now = std::chrono::steady_clock::now();
    context_->Update();
    if (layout_texture_viewer()) context_->Update();
    // Focus left on something since hidden (a menu that closed, a panel switched off) goes back to its page.
    if (auto* focus=context_->GetFocusElement())
        if (auto* page=focus->GetOwnerDocument();page && focus!=page && (!focus->IsVisible(true) || focus->GetComputedValues().focus()==Rml::Style::Focus::None))
            page->Focus();
    if (element_picker_) {
        Rml::String stack;
        POINT cursor{};
        if (GetCursorPos(&cursor) && WindowFromPoint(cursor)==window_ && ScreenToClient(window_,&cursor) &&
            cursor.x>=0 && cursor.y>=0 && cursor.x<int(width_) && cursor.y<int(height_)) {
            for (auto* element=context_->GetElementAtPoint({float(cursor.x),float(cursor.y)},element_picker_);
                 element && element!=context_->GetRootElement(); element=element->GetParentNode()) {
                if (!stack.empty()) stack+="\n↑ ";
                stack+=element->GetTagName();
                if (!element->GetId().empty()) stack+="#"+element->GetId();
                auto classes=element->GetClassNames();
                if (!classes.empty()) {
                    std::replace(classes.begin(),classes.end(),' ','.');
                    stack+="."+classes;
                }
            }
        }
        if (stack.empty()) stack="No element";
        auto* text=static_cast<Rml::ElementText*>(element_picker_->GetFirstChild());
        if (text->GetText()!=stack) {
            text->SetText(stack);
            context_->Update();
        }
    }
    finish_direct_layout();
    if (landmark_focus_pending_ && landmark_visible_) {
        auto* window=static_cast<UiWindow*>(kept_element("landmark-create"));
        if (!window->IsClassSet("opening") || window->IsClassSet("revealing"))
            if (kept_element("landmark-name")->Focus(true)) landmark_focus_pending_=false;
    }
    if (location_notice_until_!=std::chrono::steady_clock::time_point{} && now>=location_notice_until_) {
        kept_element("location-status")->SetClass("gone",true); location_notice_until_={};
    }
    auto* history=kept_element("chat-history");
    history->SetScrollTop(history->GetScrollHeight());
    const double layout_ms = diagnostics || profile ? std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-now).count() : 0.;
    if (profile) update_timings_.context += layout_ms;
    update_ms_ = update_first_ms_+layout_ms;
}

std::vector<Ui::FileStamp> Ui::scan_files() const
{
    std::vector<FileStamp> result;
    std::error_code error;
    std::uintmax_t total = 0;
    std::filesystem::recursive_directory_iterator end;
    for (std::filesystem::recursive_directory_iterator it(document_path_.parent_path(),std::filesystem::directory_options::skip_permission_denied,error);
         !error && it != end; it.increment(error)) {
        const auto extension = it->path().extension();
        if (extension != ".rml" && extension != ".rcss" && extension != ".png" && extension != ".jpg") continue;
        if (!it->is_regular_file(error)) { if (error) return {}; else continue; }
        if (result.size() >= 1024) return {};
        const auto modified = it->last_write_time(error);
        if (error) break;
        const auto size = it->file_size(error);
        if (error || size > 8 * 1024 * 1024 || size > 32 * 1024 * 1024 - total) return {};
        total += size;
        result.emplace_back(it->path(),modified,size);
    }
    if (error) return {};
    std::sort(result.begin(),result.end());
    return result;
}

bool Ui::reload()
{
    if (ime_.IsComposing()) return false;
    const auto files = scan_files();
    if (files.empty()) return false;
    for (const auto& [path, modified, size] : files) {
        (void)modified; (void)size;
        if ((path.extension() == ".png" || path.extension() == ".jpg") && !renderer_.valid_image(path)) return false;
    }
    std::array<Rml::String,9> drafts;
    struct WipeDrafts { std::array<Rml::String,9>& values; ~WipeDrafts() {
        for (auto& value : values) if (!value.empty()) SecureZeroMemory(value.data(),value.size());
    } } wipe_drafts{drafts};
    constexpr std::array<const char*,9> input_ids{"draft","password","token","chat-input","location-input","inventory-search","friends-search","landmark-name","landmark-description"};
    Rml::String focused;
    bool reduce_motion = false, reduce_transparency = false, remember_login = false, show_fps = false, shoulder = false, look_targets = false, shadows = true;
    FrameStats frame_stats;
    RenderStats render_stats;
    std::vector<std::pair<Rml::String,UiWindow::State>> windows;
    std::string texture_ratio="0";
    float shape_scroll=0;
    GraphicsSettings graphics;
    int selection_start = 0, selection_end = 0;
    if (document_) {
        texture_ratio=static_cast<Rml::ElementFormControlSelect*>(kept_element("texture-viewer-ratio"))->GetValue();
        shape_scroll=kept_element("shape-sliders")->GetScrollTop();
        graphics=graphics_settings();
        for (std::size_t i = 0; i < input_ids.size(); ++i)
            drafts[i] = dynamic_cast<Rml::ElementFormControlInput*>(kept_element(input_ids[i]))->GetValue();
        for (auto& [peer,conversation]:direct_messages_) if (conversation.window) {
            conversation.draft=text_field(dm_control(conversation.window,"dm-live-draft"))->GetValue();
            remember_direct_scroll(conversation);
        }
        keep_group_drafts();
        if (auto* focus = context_->GetFocusElement()) focused = focus->GetId();
        if (auto* focus = dynamic_cast<Rml::ElementFormControlInput*>(context_->GetFocusElement()))
            focus->GetSelection(&selection_start,&selection_end,nullptr);
        reduce_motion = kept_element("reduce-motion")->HasAttribute("checked");
        reduce_transparency = kept_element("reduce-transparency")->HasAttribute("checked");
        remember_login = kept_element("remember-login")->HasAttribute("checked");
        shoulder = shoulder_camera();
        shadows = sun_shadows();
        look_targets=show_look_targets();
        show_fps = kept_element("show-frame-rate")->HasAttribute("checked");
        frame_stats = static_cast<UiFrameGraph*>(kept_element("fps-hud"))->Stats();
        render_stats = static_cast<UiFrameGraph*>(kept_element("fps-hud"))->Rendering();
        Rml::ElementList elements;
        document_->GetElementsByTagName(elements,"prism-window");
        for (auto* element : elements) windows.emplace_back(element->GetId(),static_cast<UiWindow*>(element)->SaveState());
    }
    system_.loading = true; system_.invalid = false;
    Rml::Factory::ClearTemplateCache();
    const auto load_document = [&](Rml::Context* context) {
        auto* document = context->LoadDocument(document_path_.generic_string());
        if (document && style_sample_) {
            std::ifstream file(document_path_.parent_path()/"style-sample.rml",std::ios::binary);
            if (!file) { document->Close(); return static_cast<Rml::ElementDocument*>(nullptr); }
            auto sample = document->CreateElement("div");
            sample->SetInnerRML(std::string(std::istreambuf_iterator<char>{file},{}));
            auto* hud=document->GetElementById("hud-page");
            if (!hud) { document->Close(); return static_cast<Rml::ElementDocument*>(nullptr); }
            hud->AppendChild(std::move(sample));
        }
        return document;
    };
    Rml::Factory::ClearStyleSheetCache();
    Rml::ReleaseTextures(&probe_);
    probe_.invalid = false;
    auto* probe_context = Rml::CreateContext("prism-reload-probe",{int(width_),int(height_)},&probe_);
    if (!probe_context) { system_.loading = false; return false; }
    probe_context->SetDensityIndependentPixelRatio(float(GetDpiForWindow(window_))/96.f);
    auto* probe_document = load_document(probe_context);
    if (probe_document) {
        probe_document->Show(Rml::ModalFlag::None,Rml::FocusFlag::None,Rml::ScrollFlag::None);
        probe_context->Update();
        probe_context->Render();
    }
    const bool probe_ok = probe_document && !probe_.invalid && !system_.invalid;
    Rml::RemoveContext("prism-reload-probe");
    if (!probe_ok) { system_.loading = false; return false; }
    auto* candidate = load_document(context_);
    const char* const required[]{"settings","settings-toggle","settings-close","clear-asset-cache","reduce-motion","reduce-transparency","remember-login","login-accounts","login-add","login-fields","login-start-last","login-start-home","login-start-place",
        "login-transit","login-transit-image","login-wait-name","login-wait-avatar","login-wait-place","login-wait-state","login-grid","grid-summary","grid-online","grid-items",
        "login","login-toggle","login-close","login-entry","login-mfa","login-terms","login-wait","login-status","login-page","hud-page","prepare-page","prepare-panel","prepare-fill",
        "challenge-text","login-submit","logout","login-cancel","show-frame-rate","performance-start","performance-stop","performance-open","performance-status","performance-notice","fps-hud","chat-input","chat-history","chat-status","location-home","menu-me","menu-world","menu-me-popup","menu-world-popup","menu-home","menu-landmark","menu-region-environment","menu-sunrise","menu-midday","menu-sunset","menu-midnight","menu-time-of-day","menu-midday-legacy","menu-pause-clouds","menu-my-environments","menu-personal-lighting","environment","day-time","day-time-fine","location-input","location-status"};
    bool complete = candidate != nullptr;
    if (candidate) {
        for (const auto* id : required) complete = complete && candidate->GetElementById(id);
        for (const auto* id : {"notifications-toggle","notifications-count","notification-list","notification-status","notification-tab-0","notification-tab-1","notification-tab-2","notification-tab-3","notification-count-0","notification-count-1","notification-count-2","notification-count-3","notification-countdown","notification-collapse","notification-delete"}) complete = complete && candidate->GetElementById(id);
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("notifications"));
        complete = complete && candidate->GetElementById("chat-history-toggle") && dynamic_cast<UiWindow*>(candidate->GetElementById("chat-history-window")) && candidate->GetElementById("chat-nearby") && candidate->GetElementById("chat-transcript");
        for (const auto* id : {"dm-live","dm-live-windows","dm-live-typing","dm-live-send","dm-live-chiclets","dm-live-history","dm-live-status","dm-live-draft","dm-view-profile","dm-teleport-offer","dm-teleport-request","dm-invitation","dm-invitation-label","dm-invitation-accept","dm-invitation-decline","dm-room","dm-room-people","dm-room-history","dm-room-status","dm-room-draft","dm-room-emoji","dm-room-send","dm-room-count","dm-room-toggle","dm-room-info","dm-room-add","group-page-chat","group-page-mute","avatar-group-mute","dm-add-person","dm-add-friend","dm-friend-request","dm-friend-accept","dm-friend-decline","friends-status","money-balance","parcel-music-toggle","settings-link-audio","settings-page-audio"}) complete = complete && candidate->GetElementById(id);
        for (const auto* id:{"parcel-music-volume","parcel-music-quick-volume","now-playing-volume","audio-master-volume","audio-sfx-volume","audio-gesture-volume","audio-voice-volume","audio-ui-volume"})
            complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(id));
        for (const auto* id:{"parcel-music-dock","parcel-music-controls","parcel-music-mute","now-playing","now-playing-title","now-playing-station","now-playing-time","now-playing-toggle"})
            complete=complete && candidate->GetElementById(id);
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("ao")) && dynamic_cast<UiWindow*>(candidate->GetElementById("ao-firestorm"));
        for(const char* id:{"dock-ao","dock-ao-enabled","ao-enabled","ao-sets","ao-activate","ao-new","ao-remove-set","ao-more","ao-menu","ao-create-row","ao-new-name","ao-create","ao-create-cancel","ao-none","ao-loading","ao-empty-new","ao-empty-import","ao-columns","ao-states","ao-title","ao-animations","ao-empty","ao-empty-add","ao-empty-add-label","ao-actions","ao-play","ao-up","ao-down","ao-group","ao-remove-animation","ao-previous","ao-next","ao-add","ao-add-label","ao-sits","ao-cycle","ao-seconds","ao-random","ao-entry","ao-entry-option","ao-import","ao-export-card","ao-status","ao-firestorm-list","ao-firestorm-status"})
            complete = complete && candidate->GetElementById(id);
        for (const auto* id : {"friends","friends-list","friends-all","friends-online","friends-search","dock-friends","dock-friends-count","dock-inventory"}) complete = complete && candidate->GetElementById(id);
        for (const auto* id : {"dock-outfits","outfits","outfits-gallery","outfits-list-tab","outfits-wearing","outfits-body","outfits-inventory","outfits-save-row","outfits-name","outfits-save-as","outfits-save-confirm","outfits-save-cancel","outfits-status","outfits-edit"}) complete = complete && candidate->GetElementById(id);
        for(const char* id:{"outfits-collections","collections-panel","collections-categories","collections-new-category","collections-rename-category","collections-delete-category","collections-gallery","collections-name-row","collections-name","collections-name-save","collections-name-cancel","collections-sets","collections-editor","collections-set-name","collections-items","collections-add-item","collections-save-set","collections-cancel-set","collections-new-set","collections-edit-set","collections-delete-set","collections-photo","collections-wear","collections-remove","collections-category-actions","collections-set-actions"})complete=complete && candidate->GetElementById(id);
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("outfits"));
        for(const auto* id:{"outfit-item-menu","outfit-item-find-original","outfit-item-edit","outfit-items-add","outfit-items-remove","outfit-header-menu"})complete=complete && candidate->GetElementById(id);
        for(const auto* id:{"outfits-toolbar","outfits-new","outfits-manage"})complete=complete && candidate->GetElementById(id);
        for (const auto* id : {"inventory-all","inventory-recent","inventory-recent-range","inventory-worn","inventory-favorites","inventory-star","inventory-folder-header"}) complete = complete && candidate->GetElementById(id);
        for (const auto* id:emoji_controls) {
            auto* control=candidate->GetElementById(id);
            complete=complete && control && control->GetNumChildren()==2 &&
                control->GetChild(0)->IsClassSet("emoji-toggle") && control->GetChild(1)->IsClassSet("emoji-picker");
        }
        for (const auto* id : {"location-favorite","top-favorites","landmark-create","landmark-name","landmark-description","landmark-location","landmark-status","landmark-save","landmark-cancel"}) complete = complete && candidate->GetElementById(id);
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("landmark-create"));
        for (const auto* id : {"landmark-info-image","landmark-info-name","landmark-info-parcel","landmark-info-place","landmark-info-description","landmark-info-status","landmark-info-close","landmark-info-teleport"}) complete = complete && candidate->GetElementById(id);
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("landmark-info"));
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("friends"));
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("parcel-info")) && candidate->GetElementById("location-info") && candidate->GetElementById("menu-about-land");
        complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById("dm-live")) && dynamic_cast<Rml::ElementFormControlTextArea*>(candidate->GetElementById("dm-live-draft"));
        for (const char* id : {"settings","login","inventory","streaming","resource-monitor"}) complete = complete && dynamic_cast<UiWindow*>(candidate->GetElementById(id));
        complete = complete && candidate->GetElementById("monitor-pause") && candidate->GetElementById("monitor-open");
        for (const char* id : {"streaming-unavailable","streaming-content","streaming-rows","streaming-fetch-queued","streaming-fetch-active",
                               "streaming-decode-queued","streaming-decode-active","streaming-failure-section","streaming-failures","streaming-more",
                               "streaming-particles","streaming-held"})
            complete = complete && candidate->GetElementById(id);
        complete = complete && dynamic_cast<UiFrameGraph*>(candidate->GetElementById("fps-hud"));
        for (const auto* id : input_ids) complete = complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(id));
        for (const auto* id : {"mfa-submit","mfa-cancel","terms-accept","terms-decline","inventory-upload","inventory-upload-menu","inventory-display","inventory-display-menu","inventory-item-menu","inventory-attachment-action","inventory-menu-edit","inventory-replace-outfit","inventory-add-outfit","inventory-remove-outfit","inventory-add-new","inventory-new-menu","inventory-new-folder","inventory-folder-name","inventory-pins","inventory-tree","inventory-tree-top","inventory-tree-rows","inventory-tree-bottom","inventory-list","inventory-list-up","inventory-list-top","inventory-list-rows","inventory-list-bottom","inventory-status","inventory-retry"}) complete = complete && candidate->GetElementById(id);
        for (const auto* id : {"settings-group-general","settings-group-performance","settings-group-graphics","settings-group-interface",
                               "settings-link-storage","settings-link-account","settings-link-frame","settings-link-accessibility","settings-link-overlays","settings-link-keybindings","settings-page-keybindings","keybindings-rows","keybindings-reset","settings-link-costs","settings-page-costs","feature-cost-rows","feature-cost-total",
                               "settings-page-storage","settings-page-account","settings-page-frame","settings-page-accessibility","settings-page-overlays"})
            complete = complete && candidate->GetElementById(id);
        complete = complete && candidate->GetElementById("shoulder-camera") && candidate->GetElementById("camera-smoothing-value") &&
            candidate->GetElementById("camera-smoothing-reset") && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById("camera-smoothing"));
        complete = complete && candidate->GetElementById("sun-shadows") && candidate->GetElementById("settings-link-detail") && candidate->GetElementById("settings-page-detail");
        for(const auto* id:{"settings-link-chat","settings-page-chat","chat-color-reset"})complete=complete && candidate->GetElementById(id);
        complete=complete && candidate->GetElementById("settings-link-water") && candidate->GetElementById("settings-page-water") && candidate->GetElementById("water-reset") && candidate->GetElementById("water-planar-reflections") && candidate->GetElementById("water-cloud-reflections");
        complete=complete && candidate->GetElementById("settings-link-antialiasing") && candidate->GetElementById("settings-page-antialiasing") &&
            dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById("taa-sharpen")) && candidate->GetElementById("taa-sharpen-value");
        complete=complete && candidate->GetElementById("settings-link-resolution") && candidate->GetElementById("settings-page-resolution") &&
            dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById("shading-rate-threshold")) && candidate->GetElementById("shading-rate-threshold-value");
        complete=complete && candidate->GetElementById("settings-link-shadows") && candidate->GetElementById("settings-page-shadows") && candidate->GetElementById("shadow-reset");
        for(const auto& control:probe_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        for(const auto& control:shadow_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        for(const auto& control:water_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-bloom") && candidate->GetElementById("settings-page-bloom") && candidate->GetElementById("bloom-reset");
        for(const auto& control:bloom_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-hdr") && candidate->GetElementById("settings-page-hdr") && candidate->GetElementById("hdr-reset") && candidate->GetElementById("hdr");
        for(const auto& control:hdr_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-dof") && candidate->GetElementById("settings-page-dof") && candidate->GetElementById("dof-reset");
        for(const auto& control:depth_of_field_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-ambient-occlusion") && candidate->GetElementById("settings-page-ambient-occlusion") && candidate->GetElementById("ambient-occlusion-reset");
        for(const auto& control:ambient_occlusion_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-ssgi") && candidate->GetElementById("settings-page-ssgi") && candidate->GetElementById("ssgi-reset");
        for(const auto& control:screen_gi_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-ssr") && candidate->GetElementById("settings-page-ssr") && candidate->GetElementById("ssr-reset");
        for(const auto& control:screen_reflection_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-skin") && candidate->GetElementById("settings-page-skin") && candidate->GetElementById("skin-reset");
        for(const auto& control:skin_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-hair") && candidate->GetElementById("settings-page-hair") && candidate->GetElementById("hair-reset") && candidate->GetElementById("hair-show");
        for(const auto& control:hair_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-avatar-physics") && candidate->GetElementById("settings-page-avatar-physics") && candidate->GetElementById("avatar-physics-reset");
        for(const auto& control:avatar_physics_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-volumetric-fog") && candidate->GetElementById("settings-page-volumetric-fog") && candidate->GetElementById("volumetric-fog-reset");
        complete=complete && candidate->GetElementById("settings-link-motion-blur") && candidate->GetElementById("settings-page-motion-blur") && candidate->GetElementById("motion-blur-reset");
        for(const auto& control:motion_blur_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-post-processing") && candidate->GetElementById("settings-page-post-processing") && candidate->GetElementById("post-reset") && candidate->GetElementById("sun-flare");
        for(const auto& control:post_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        for(const auto& control:sun_flare_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        for(const auto& control:volumetric_fog_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-physical-sky") && candidate->GetElementById("settings-page-physical-sky") && candidate->GetElementById("physical-sky-reset");
        for(const auto& control:physical_sky_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-clouds") && candidate->GetElementById("settings-page-clouds") && candidate->GetElementById("clouds-reset") &&
            dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("cloud-mode")) && dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("cloud-quality"));
        for(const auto& control:cloud_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        complete=complete && candidate->GetElementById("settings-link-rez") && candidate->GetElementById("settings-page-rez") && candidate->GetElementById("rez-reset") && candidate->GetElementById("rez-replay") &&
            dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("rez-style"));
        for(const auto& control:rez_controls)complete=complete && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(control.id)) && candidate->GetElementById(Rml::String(control.id)+"-value");
        for(const auto& choice:graphics_choices)complete=complete && dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById(choice.control));
        complete=complete && dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("graphics-preset"));
        for(const auto& preference:toggle_preferences)complete=complete && candidate->GetElementById(preference.control);
        complete=complete && dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("antialiasing")) &&
            dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("aa-resolution-scale")) && candidate->GetElementById("aa-resolution-scaling");
        complete = complete && candidate->GetElementById("show-look-targets") && dynamic_cast<UiLookTargets*>(candidate->GetElementById("look-targets"));
        for(const auto* id:{"avatar-profile","avatar-view-profile","profile-image","profile-life-image","profile-pick-image","profile-name","profile-username","profile-member","profile-partner","profile-about","profile-life","profile-groups","profile-picks-list","profile-pick-name","profile-pick-description","profile-pick-location","profile-pick-teleport","profile-message","profile-offer","profile-tab-main","profile-tab-picks","profile-tab-life","profile-page-main","profile-page-picks","profile-page-life","profile-status","profile-retry"})complete=complete && candidate->GetElementById(id);
        for(const auto* id:{"hover-height","avatar-hover-height","hover-height-slider","hover-height-value","hover-height-status"})complete=complete && candidate->GetElementById(id);
        for(const auto* id:{"avatar-edit-shape","shape-sliders","shape-parts","shape-status","shape-height","shape-female","shape-male","shape-revert","shape-save"})complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("shape-editor"));
        for(const auto* id:{"physics-parts","physics-help","physics-sliders","physics-status","physics-revert","physics-save"})complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("physics-editor"));
        for(const auto* id:{"dock-translate","translate-enabled","translate-about","translate-dot","translate-state-text","translate-progress","translate-progress-fill","translate-progress-text","chat-translate","dm-translate"})complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("translate"));
        for(const auto* id:{"dock-poses","poses-list","poses-previous","poses-next"})complete=complete && candidate->GetElementById(id);
        complete=complete && candidate->GetElementById("menu-photo-mode") && candidate->GetElementById("dock-photo-mode");
        for(const auto* id:{"menu-camera-controls","camera-orbit","camera-zoom","camera-pan"})complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("camera-controls"));
        for(const auto* id:{"dock-radar","radar-search","radar-summary","radar-list","radar-mini-enabled","radar-vip-toggle","radar-vip-editor","radar-vip-input","radar-vip-add","radar-vip-list","radar-mini","radar-mini-grip","radar-mini-menu","radar-mini-lock","radar-mini-near","radar-mini-far","menu-minimap","minimap-canvas","minimap-world","minimap-cone","minimap-self","minimap-menu","minimap-lock"})complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("radar")) && dynamic_cast<UiWindow*>(candidate->GetElementById("minimap"));
        for(const auto* id:{"dock-groups","groups-search","groups-list","groups-count","groups-list-view","groups-page","group-back","group-page-insignia","group-page-name","group-page-founder","group-page-members","group-page-charter","group-page-enrollment","group-page-content","group-page-mine","group-page-title","group-page-notices","group-page-listed","group-page-activate","group-page-status","group-page-leave","group-page-join","group-page-join-note","group-page-join-button","group-page-confirm","group-confirm-text","group-confirm-ok","group-confirm-cancel","group-tabs","group-tab-general","group-tab-members","group-tab-roles","group-tab-notices","group-view-general","group-view-members","group-view-roles","group-view-notices","group-members-search","group-members-list","group-members-count","group-roles-list","group-notices-list","group-notices-new","group-notice-compose","group-notice-subject","group-notice-message","group-notice-send","group-notice-cancel","top-fps"})complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("groups"));
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("poses"));
        for(const auto* id:{"rlv-enabled","menu-restrictions","restrictions-list","restrictions-empty"})complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("restrictions"));
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("pose-studio")) && candidate->GetElementById("menu-pose-studio") && candidate->GetElementById("pose-bones");
        for (const auto* id:{"profile-open-image","profile-open-life-image","profile-open-pick-image"})
            complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("animation-viewer"));
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("build"));
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("texture-picker")) &&
                 dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById("picker-search")) && dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById("picker-live"));
        for(const auto* id:{"picker-target","picker-source-recent","picker-source-inventory","picker-source-library","picker-source-local","picker-source-scene",
                            "picker-count-recent","picker-count-inventory","picker-count-library","picker-count-local","picker-count-scene","picker-quick","picker-pipette",
                            "picker-view-grid","picker-view-list","picker-context","picker-add-files","picker-grid","picker-footnote","picker-preview-image",
                            "picker-preview-status","picker-name","picker-meta","picker-note","picker-copy-uuid","picker-remove-file","picker-was","picker-revert",
                            "picker-cancel","picker-use"})
            complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("object-delete"));
        for(const auto* id:{"animation-viewer-name","animation-viewer-status","animation-play-local","animation-play-world","animation-scrub","animation-pause","animation-nudge-back","animation-nudge-forward","animation-progress","animation-time","animation-pause-ao"}) complete=complete && candidate->GetElementById(id);
        complete=complete && dynamic_cast<UiWindow*>(candidate->GetElementById("texture-viewer")) &&
                 dynamic_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("texture-viewer-ratio"));
        for (const auto* id:{"texture-viewer-name","texture-viewer-date","texture-viewer-stage","texture-viewer-status","texture-viewer-image"})
            complete=complete && candidate->GetElementById(id);
        for(const auto* id:{"nameplates","avatar-menu","avatar-menu-name","avatar-send-message","avatar-add-friend","avatar-voice","avatar-voice-volume","avatar-voice-value","avatar-voice-mute","object-menu","object-menu-edit","object-menu-detach","object-menu-show-inventory","object-menu-map","object-menu-teleport","object-menu-owner","object-menu-copy","object-menu-block","object-menu-sit","stand-up","dock-build","build-tool-edit","build-tool-create","object-menu-delete","object-delete-message","object-delete-confirm","object-delete-cancel"})
            complete=complete && candidate->GetElementById(id);
        for(const auto* id:{"object-menu-pay","object-menu-buy","object-commerce","object-commerce-owner","object-commerce-name","object-commerce-sale",
                            "object-commerce-amount-row","object-commerce-amount","object-commerce-presets","object-commerce-status",
                            "object-commerce-confirm","object-commerce-cancel","object-commerce-preset-0","object-commerce-preset-1",
                            "object-commerce-preset-2","object-commerce-preset-3"})
            complete=complete && candidate->GetElementById(id);
        for (const auto* id : {"password","token"}) {
            auto* control = candidate->GetElementById(id);
            complete = complete && control && control->GetAttribute<Rml::String>("type","") == "password";
        }
        auto* remember = candidate->GetElementById("remember-login");
        complete = complete && dynamic_cast<Rml::ElementFormControlInput*>(remember) &&
                   remember->GetAttribute<Rml::String>("type","") == "checkbox";
    }
    if (complete && !system_.invalid) {
        for (std::size_t i = 0; i < input_ids.size(); ++i)
            dynamic_cast<Rml::ElementFormControlInput*>(candidate->GetElementById(input_ids[i]))->SetValue(drafts[i]);
        if (document_) {
            if (kept_element("parcel-music-autoplay")->HasAttribute("checked"))
                candidate->GetElementById("parcel-music-autoplay")->SetAttribute("checked","");
            for (const auto& [id, checked] : {std::pair{"reduce-motion",reduce_motion},std::pair{"reduce-transparency",reduce_transparency},
                                              std::pair{"shoulder-camera",shoulder},std::pair{"sun-shadows",shadows},std::pair{"show-look-targets",look_targets},std::pair{"remember-login",remember_login},std::pair{"show-frame-rate",show_fps}}) {
                auto* control = candidate->GetElementById(id);
                if (checked) control->SetAttribute("checked","");
                else control->RemoveAttribute("checked");
            }
            // Every saved toggle keeps its state through a reload, not only the ones above.
            for (const auto& preference : toggle_preferences) {
                auto* control = candidate->GetElementById(preference.control);
                if (kept_element(preference.control)->HasAttribute("checked")) control->SetAttribute("checked","");
                else control->RemoveAttribute("checked");
            }
        }
        for (const char* id : {"performance-start","performance-stop","performance-open","settings-toggle","clear-asset-cache","inventory-upload","inventory-attachment-action","inventory-menu-edit","inventory-menu-open","inventory-menu-teleport","inventory-menu-gesture","inventory-replace-outfit","inventory-add-outfit","inventory-remove-outfit","inventory-add-new","inventory-menu-favorite","inventory-menu-play","inventory-menu-share","inventory-menu-copy-uuid","inventory-menu-copy-asset","inventory-menu-upload","inventory-menu-attach-to","inventory-menu-attach-hud","inventory-menu-cut","inventory-menu-copy","inventory-menu-paste","inventory-menu-paste-link","inventory-menu-rename","inventory-menu-delete","inventory-menu-empty-trash","inventory-menu-restore","inventory-menu-empty-lost","inventory-menu-duplicate","inventory-menu-group","inventory-menu-ungroup","inventory-menu-to-inventory","inventory-edit-confirm","inventory-edit-cancel","inventory-retry","inventory-search-clear","inventory-menu-find-original","login-toggle","login-submit","mfa-submit","mfa-cancel","location-home","menu-self","menu-me","menu-world","menu-home","menu-landmark","menu-region-environment","menu-sunrise","menu-midday","menu-sunset","menu-midnight","menu-time-of-day","menu-midday-legacy","menu-pause-clouds","menu-my-environments","menu-personal-lighting","inventory-menu-env-use","inventory-menu-env-apply-parcel","inventory-menu-env-apply-region",
                               "terms-accept","terms-decline","login-cancel","login-add","login-start-last","login-start-home","login-start-place","logout","parcel-music-toggle","parcel-music-mute"}) candidate->GetElementById(id)->AddEventListener("click",this);
        for(const char* control:{"day-time","day-time-fine"})candidate->GetElementById(control)->AddEventListener("change",this);
        candidate->GetElementById("environment")->AddEventListener("windowclose",this);
        for(const char* id:top_menus)candidate->GetElementById(id)->AddEventListener("mouseover",this);
        for(const char* id:{"menu-build","menu-show-transparent","menu-show-lights","menu-show-probes","menu-dev","menu-dev-agent"})candidate->GetElementById(id)->AddEventListener("click",this);
        show_lights_=UserPrefs::Get("build.show_lights",false);show_probes_=UserPrefs::Get("build.show_probes",false);
        candidate->GetElementById("menu-show-lights")->SetClass("selected",show_lights_);candidate->GetElementById("menu-show-probes")->SetClass("selected",show_probes_);
        for(const auto& action:dev_action_items)candidate->GetElementById(action.id)->AddEventListener("click",this);
        for(const auto& control:water_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        for(const auto& control:bloom_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        for(const auto& control:hdr_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("hdr-reset")->AddEventListener("click",this);
        candidate->GetElementById("hdr-reset")->AddEventListener("focus",this);
        for(const auto& control:depth_of_field_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("dof-reset")->AddEventListener("click",this);
        candidate->GetElementById("dof-reset")->AddEventListener("focus",this);
        candidate->GetElementById("bloom-reset")->AddEventListener("click",this);
        candidate->GetElementById("bloom-reset")->AddEventListener("focus",this);
        candidate->GetElementById("bloom-automatic")->AddEventListener("focus",this);
        for(const auto& control:ambient_occlusion_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("ambient-occlusion-reset")->AddEventListener("click",this);
        candidate->GetElementById("ambient-occlusion-reset")->AddEventListener("focus",this);
        for(const auto& control:screen_gi_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("ssgi-reset")->AddEventListener("click",this);
        candidate->GetElementById("ssgi-reset")->AddEventListener("focus",this);
        for(const auto& control:screen_reflection_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("ssr-reset")->AddEventListener("click",this);
        candidate->GetElementById("ssr-reset")->AddEventListener("focus",this);
        for(const auto& control:skin_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("skin-reset")->AddEventListener("click",this);
        candidate->GetElementById("skin-reset")->AddEventListener("focus",this);
        for(const auto& control:hair_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("hair-reset")->AddEventListener("click",this);
        candidate->GetElementById("hair-reset")->AddEventListener("focus",this);
        for(const auto& control:avatar_physics_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("avatar-physics-reset")->AddEventListener("click",this);
        candidate->GetElementById("avatar-physics-reset")->AddEventListener("focus",this);
        for(const auto& control:volumetric_fog_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("volumetric-fog-reset")->AddEventListener("click",this);
        candidate->GetElementById("volumetric-fog-reset")->AddEventListener("focus",this);
        for(const auto& control:motion_blur_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("motion-blur-reset")->AddEventListener("click",this);
        candidate->GetElementById("motion-blur-reset")->AddEventListener("focus",this);
        for(const auto& control:sun_flare_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        for(const auto& control:post_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("post-reset")->AddEventListener("click",this);
        candidate->GetElementById("post-reset")->AddEventListener("focus",this);
        for(const auto& control:physical_sky_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("physical-sky-reset")->AddEventListener("click",this);
        candidate->GetElementById("physical-sky-reset")->AddEventListener("focus",this);
        for(const auto& control:cloud_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        for(const char* id:{"cloud-mode","cloud-quality"}) {candidate->GetElementById(id)->AddEventListener("change",this);candidate->GetElementById(id)->AddEventListener("focus",this);}
        candidate->GetElementById("clouds-reset")->AddEventListener("click",this);
        candidate->GetElementById("clouds-reset")->AddEventListener("focus",this);
        for(const auto& control:rez_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        for(const char* id:{"rez-style","rez-reset","rez-replay"}) {candidate->GetElementById(id)->AddEventListener(Rml::String(id)=="rez-style" ? "change" : "click",this);candidate->GetElementById(id)->AddEventListener("focus",this);}
        candidate->GetElementById("taa-sharpen")->AddEventListener("change",this);
        candidate->GetElementById("taa-sharpen")->AddEventListener("focus",this);
        candidate->GetElementById("shading-rate-threshold")->AddEventListener("change",this);
        candidate->GetElementById("shading-rate-threshold")->AddEventListener("focus",this);
        for(const auto& control:probe_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        for(const auto& control:shadow_controls) {
            candidate->GetElementById(control.id)->AddEventListener("change",this);
            candidate->GetElementById(control.id)->AddEventListener("focus",this);
        }
        candidate->GetElementById("shadow-reset")->AddEventListener("click",this);
        candidate->GetElementById("shadow-reset")->AddEventListener("focus",this);
        candidate->GetElementById("water-reset")->AddEventListener("click",this);
        candidate->GetElementById("water-reset")->AddEventListener("focus",this);
        candidate->GetElementById("water-nearby-reflections")->AddEventListener("focus",this);
        candidate->GetElementById("water-planar-reflections")->AddEventListener("focus",this);
        candidate->GetElementById("water-cloud-reflections")->AddEventListener("focus",this);
        for(const auto& choice:graphics_choices)candidate->GetElementById(choice.control)->AddEventListener("change",this);
        {
            auto* preset=static_cast<Rml::ElementFormControlSelect*>(candidate->GetElementById("graphics-preset"));
            preset->RemoveAll();for(const auto& p:graphics_presets())preset->Add(p.label,p.name);preset->Add("Custom","custom");
            preset->AddEventListener("change",this);
        }
        for(const auto& preference:toggle_preferences)candidate->GetElementById(preference.control)->AddEventListener("change",this);
        for(const char* id:{"antialiasing","aa-resolution-scaling","aa-resolution-scale"})candidate->GetElementById(id)->AddEventListener("change",this);
        for (const char* id : {"show-frame-rate","remember-login","draft","password","inventory-search"})
            candidate->GetElementById(id)->AddEventListener("change",this);
        for (const char* event : {"focus","blur"}) candidate->GetElementById("inventory-search")->AddEventListener(event,this);
        for (const char* id : {"notifications-toggle","notification-tab-0","notification-tab-1","notification-tab-2","notification-tab-3","notification-collapse","notification-delete","notification-object-zoom","notification-object-map","notification-object-teleport","notification-object-owner","notification-object-copy","notification-object-block"}) candidate->GetElementById(id)->AddEventListener("click",this);
        candidate->GetElementById("notifications")->AddEventListener("windowclose",this);
        candidate->GetElementById("object-menu-detach")->AddEventListener("click",this);
        for(const auto* id:{"object-menu-sit","object-menu-zoom","object-menu-show-inventory","object-menu-map","object-menu-teleport","object-menu-owner","object-menu-copy","object-menu-block","stand-up"})
            candidate->GetElementById(id)->AddEventListener("click",this);
        bind_object_commerce(candidate);
        bind_profile(candidate);
        bind_landmark_info(candidate);
        candidate->GetElementById("texture-viewer")->AddEventListener("windowclose",this);
        candidate->GetElementById("animation-viewer")->AddEventListener("windowclose",this);
        for(const char* id:{"animation-pause","animation-nudge-back","animation-nudge-forward"})candidate->GetElementById(id)->AddEventListener("click",this);
        candidate->GetElementById("animation-progress")->AddEventListener("change",this);
        candidate->GetElementById("animation-play-local")->AddEventListener("click",this);
        candidate->GetElementById("animation-play-world")->AddEventListener("click",this);
        candidate->GetElementById("animation-pause-ao")->AddEventListener("change",this);
        bind_hover_height(candidate);
        bind_camera_controls(candidate);
        bind_keybindings(candidate);
        bind_feature_costs(candidate);
        bind_worn_attachments(candidate);
        bind_inventory_keywords(candidate);
        bind_share_picker(candidate);
        bind_inventory_filter(candidate);
        bind_compare_items(candidate);
        bind_item_properties(candidate);
        bind_texture_upload(candidate);
        bind_animation_upload(candidate);
        bind_profile_edit(candidate);
        bind_voice(candidate);
        bind_link_previews(candidate);
        bind_chat_colors(candidate);
        bind_land_lines(candidate);
        bind_shape_editor(candidate);
        bind_wearable_editor(candidate);
        bind_object_contents(candidate);
        bind_teleport_history(candidate);
        bind_money_history(candidate);
        bind_restrictions(candidate);
        bind_test_scenes(candidate);
        bind_about(candidate);
        bind_area_search(candidate);
        bind_number_fields(candidate);
        bind_search(candidate);
        bind_parcel_info(candidate);
        bind_world_map(candidate);
        bind_minimap(candidate);
        bind_delivery_toasts(candidate);
        bind_physics_editor(candidate);
        bind_script_dialog(candidate);
        bind_region_restart(candidate);
        bind_translate(candidate);
        bind_poses(candidate);
        bind_pose_studio(candidate);
        bind_photo_tools(candidate);
        bind_radar(candidate);
        bind_groups(candidate);
        bind_resource_monitor(candidate);
        bind_build(candidate);
        bind_texture_picker(candidate);
        candidate->GetElementById("chat-input")->AddEventListener("change",this);
        if (auto* suggestions=candidate->GetElementById("gesture-suggestions")) suggestions->AddEventListener("mousedown",this);
        candidate->GetElementById("chat-history-toggle")->AddEventListener("click",this);
        bind_emoji(candidate->GetElementById("chat-emoji"));
        for (const auto& [id, key] : window_geometry_preferences)
            if (auto* window=candidate->GetElementById(id)) window->AddEventListener("handledrag", this);
        for (const char* id : {"inventory-all","inventory-recent","inventory-worn","inventory-favorites","inventory-star","inventory-copy","inventory-cut","inventory-paste","inventory-delete"}) candidate->GetElementById(id)->AddEventListener("click",this);
        candidate->GetElementById("inventory-item-menu")->AddEventListener("mouseover",this);
        {
            // The toolbar's Create menu is a copy of Add new's list, its entries renamed inventory-create-<what>.
            auto* source=candidate->GetElementById("inventory-new-menu");auto* copy=candidate->GetElementById("inventory-create-menu");
            for(int i=0;i<source->GetNumChildren();++i)copy->AppendChild(source->GetChild(i)->Clone());
            Rml::ElementList copies;copy->GetElementsByTagName(copies,"button");
            for(auto* option:copies)option->SetId("inventory-create-"+option->GetAttribute<Rml::String>("data-new",""));
            for(auto* menu:{source,copy,candidate->GetElementById("inventory-attach-menu"),candidate->GetElementById("inventory-hud-menu")}) {Rml::ElementList options;menu->GetElementsByTagName(options,"button");for(auto* option:options)option->AddEventListener("click",this);}
            candidate->GetElementById("inventory-create")->AddEventListener("click",this);
            candidate->GetElementById("inventory-display")->AddEventListener("click",this);
        }
        for (const char* id : {"inventory-pins","inventory-tree","inventory-list"}) {candidate->GetElementById(id)->AddEventListener("scroll",this); candidate->GetElementById(id)->AddEventListener("mousedown",this);}
        for (const char* event : {"dblclick","dragover","dragout","dragdrop"}) candidate->GetElementById("inventory-list-up")->AddEventListener(event,this);
        for (const char* event : {"dragover","dragout","dragdrop"}) candidate->GetElementById("inventory-list")->AddEventListener(event,this);
        for (const char* id : {"performance-start","performance-stop","performance-open","draw-distance","object-detail","avatar-detail","max-full-avatars","scene-batch","asset-cache",
                              "sun-shadows","contact-shadows","projector-shadow-soft","shadow-cache-middle","projector-shadow-contact","reflection-probes","ambient-occlusion","ssgi","ssr","skin-shading","skin-outfit","skin-hair-shadows","skin-show","hair-shading","hair-styled","hair-show","avatar-physics","avatar-physics-others","volumetric-fog","motion-blur","motion-blur-camera","motion-blur-objects","sun-flare","physical-sky","physical-sky-matched","automatic-exposure","antialiasing","aa-resolution-scaling","aa-resolution-scale","resolution-scaling","resolution-scale","frame-generation","frame-generator","variable-rate-shading","vsync","hdr"})
            candidate->GetElementById(id)->AddEventListener("focus",this);
        for (const char* id : {"settings","login","inventory","streaming"}) candidate->GetElementById(id)->AddEventListener("windowclose",this);
        for (const char* name : {"settings-link"}) {
            Rml::ElementList items; candidate->GetElementsByClassName(items,name);
            for (auto* item : items) item->AddEventListener("click",this);
        }
        if (auto* dm = candidate->GetElementById("dm-preview")) {
            dm->AddEventListener("windowclose",this);
            dm->AddEventListener("windowaction",this);
            Rml::ElementList chips; candidate->GetElementById("dm-chiclets")->GetElementsByClassName(chips,"dm-chiclet");
            for (auto* chip : chips) chip->AddEventListener("click",this);
        }
        candidate->GetElementById("location-input")->AddEventListener("focus",this);
        candidate->GetElementById("location-input")->AddEventListener("blur",this);

        bind_ao(candidate);
        for (const char* id : {"dock-outfits","outfits-gallery","outfits-list-tab","outfits-wearing","outfits-inventory","outfits-save-as","outfits-save-confirm","outfits-save-cancel","outfits-edit","outfits-new"}) candidate->GetElementById(id)->AddEventListener("click",this);
        for (const char* id : {"dock-logo","dock-map"}) candidate->GetElementById(id)->AddEventListener("click",this);
        candidate->GetElementById("outfits-manage")->AddEventListener("change",this);
        for(const auto* id:{"outfit-item-find-original","outfit-item-edit","outfit-items-add","outfit-items-remove"})candidate->GetElementById(id)->AddEventListener("click",this);
        Rml::ElementList outfit_header_actions;candidate->GetElementsByClassName(outfit_header_actions,"outfit-header-action");
        for(auto* button:outfit_header_actions)button->AddEventListener("click",this);
        candidate->GetElementById("outfits-body")->AddEventListener("scroll",this);
        for(const char* id:{"outfits-collections","collections-new-category","collections-rename-category","collections-delete-category","collections-gallery","collections-name-save","collections-name-cancel","collections-add-item","collections-save-set","collections-cancel-set","collections-new-set","collections-edit-set","collections-delete-set","collections-photo","collections-wear","collections-remove"})candidate->GetElementById(id)->AddEventListener("click",this);
        candidate->GetElementById("collections-categories")->AddEventListener("change",this);
        for(const char* id:{"outfits-name","collections-name","collections-set-name"})candidate->GetElementById(id)->AddEventListener("keydown",this);
        candidate->GetElementById("collections-editor")->AddEventListener("windowclose",this);
        {Rml::ElementList actions;candidate->GetElementsByClassName(actions,"collection-set-action");for(auto* button:actions)button->AddEventListener("click",this);}
        for(const char* id:{"ci-wear","ci-remove","ci-find","ci-unset"})candidate->GetElementById(id)->AddEventListener("click",this);
        for(const char* type:{"dragover","dragout","dragdrop"})candidate->GetElementById("collections-items")->AddEventListener(type,this);
        candidate->GetElementById("outfits")->AddEventListener("windowclose",this);
        for (const char* id : {"dock-friends","dock-inventory","friends-all","friends-online","friends-blocked"}) candidate->GetElementById(id)->AddEventListener("click",this);
        candidate->GetElementById("friends-search")->AddEventListener("change",this);
        candidate->GetElementById("friends")->AddEventListener("windowclose",this);
        bind_friends(candidate);
        for (const char* id : {"location-favorite","landmark-save","landmark-cancel"}) candidate->GetElementById(id)->AddEventListener("click",this);
        candidate->GetElementById("landmark-create")->AddEventListener("windowclose",this);
        Rml::ElementList sound_windows;
        candidate->GetElementsByTagName(sound_windows,"prism-window");
        for (auto* element : sound_windows) if (auto* window=dynamic_cast<UiWindow*>(element))
            window->SetSoundCallback([this](bool open) { if (ui_sound_) ui_sound_(open ? UiSound::window_open : UiSound::window_close); });
        candidate->Show(Rml::ModalFlag::None,Rml::FocusFlag::None,Rml::ScrollFlag::None);
        context_->Update();
    }
    system_.loading = false;
    if (!complete || system_.invalid) {
        if (candidate) candidate->Close();
        context_->Update();
        return false;
    }
    const bool first_load = !document_;
    if (document_) {
        close_friend_request();
        document_->Close();
        Rml::ReleaseTextures(&renderer_);
    }
    commerce_dialog_.reset();commerce_target_.reset();commerce_target_live_={};
    commerce_properties_.reset();commerce_prices_.reset();
    object_menu_drag_press_.reset();
    document_ = candidate;window_tray_serial_.reset();kept_elements_.clear();kept_named_.clear();keybindings_revision_=~0ull;
    color_picker_->bind(document_);
    script_editor_->bind(document_);
    notecard_editor_->bind(document_);
    bind_environment(document_);
    for (auto& [peer,conversation]:direct_messages_) {
        conversation.window=nullptr;
        conversation.rendered_messages=0;conversation.folded=0;conversation.reveal_height=-1.f;
    }
    for (auto& [peer,conversation]:direct_messages_)
        if (conversation.opened) create_direct_window(peer,conversation);
    rebind_group_chats();
    streaming_rows_.clear(); streaming_failures_.clear(); next_streaming_refresh_={};
    if (first_load) restore_preferences();
    else {set_graphics_settings(graphics);set_camera_smoothing(camera_smoothing_);}
    sync_music_controls();
    for (const auto* id:{"parcel-music-volume","parcel-music-quick-volume","now-playing-volume","audio-master-volume","audio-sfx-volume","audio-gesture-volume","audio-voice-volume","audio-ui-volume"})
        kept_element(id)->AddEventListener("change",this);
    for (const auto* id:{"now-playing-title","now-playing-station","now-playing-toggle"}) kept_element(id)->AddEventListener("click",this);
    for (const auto* id:{"parcel-music-volume","parcel-music-autoplay","audio-master-volume","audio-sfx-volume","audio-gesture-volume","audio-voice-volume","audio-ui-volume"})
        kept_element(id)->AddEventListener("focus",this);
    for (const auto* id:audio_mute_ids) kept_element(id)->AddEventListener("click",this);
    for (const auto* id:{"parcel-music-settings-mute","parcel-music-mixer"}) kept_element(id)->AddEventListener("click",this);
    if (auto* popup=kept_element("menu-self-popup")) for (int i=0;i<popup->GetNumChildren();++i) if (auto* item=popup->GetChild(i);item->HasAttribute("data-forward")) item->AddEventListener("click",this);
    kept_element("camera-smoothing")->AddEventListener("change",this);
    kept_element("camera-smoothing-reset")->AddEventListener("click",this);
    for (const auto* id:{"camera-smoothing","camera-smoothing-reset"})
        kept_element(id)->AddEventListener("focus",this);
    outfits_revision_=UINT64_MAX; outfits_refresh_={};
    clear_inventory_drag();
    inventory_revision_=UINT64_MAX; inventory_folder_offset_=inventory_item_offset_=SIZE_MAX; inventory_visible_rows_=0; inventory_refresh_={};
    performance_state_=-2;
    document_->SetClass("test-preview",test_preview_);
    render_settings_navigation();
    refresh_login_accounts();
    render_grid_status();
    render_release_check();
    if (focused!="location-input") show_location_name();
    rlv_names_held_=0; // what a restriction greys is grey again with the next frame
    render_chat();
    if (money_balance_) text("money-balance","L$ "+strings::format_integer_with_commas(*money_balance_));
    update_parcel_music();
    favorites_signature_.clear(); favorites_refresh_={};
    render_direct_messages();
    render_notifications();
    render_friends();
    render_profile();
    render_texture_viewer();
    if(shape_visible_)render_shape_editor();
    if(physics_visible_)render_physics_editor();
    teleport_status_shown_.reset();
    fold_dock(dock_folded_,false);
    if(money_history_.open) {static_cast<UiWindow*>(kept_element("money-history"))->SetOpen(true,false);render_money_history();}
    if(teleport_history_.open) {static_cast<UiWindow*>(kept_element("teleport-history"))->SetOpen(true,false);render_teleport_history();}
    if(restrictions_open_) {static_cast<UiWindow*>(kept_element("restrictions"))->SetOpen(true,false);render_restrictions();}
    render_test_scenes();
    if(test_scenes_.window_open)static_cast<UiWindow*>(kept_element("test-scenes"))->SetOpen(true,false);
    if(about_open_) {static_cast<UiWindow*>(kept_element("about"))->SetOpen(true,false);render_about();}
    if(licenses_open_) {static_cast<UiWindow*>(kept_element("licenses"))->SetOpen(true,false);render_licenses();}
    if(area_search_.open) {static_cast<UiWindow*>(kept_element("area-search"))->SetOpen(true,false);sync_area_search_controls();}
    if(search_.open) {static_cast<UiWindow*>(kept_element("search"))->SetOpen(true,false);kept_element("dock-search")->SetClass("selected",true);show_search_tab(search_.tab);}
    if(parcel_info_.open) {static_cast<UiWindow*>(kept_element("parcel-info"))->SetOpen(true,false);select_parcel_info_page(parcel_info_.page);}
    if(parcel_scripts_.open) {static_cast<UiWindow*>(kept_element("parcel-scripts"))->SetOpen(true,false);parcel_scripts_.shown.reset();}
    if(world_map_.open) {static_cast<UiWindow*>(kept_element("world-map"))->SetOpen(true,false);world_map_.tiles_shown.clear();world_map_.dirty=true;render_world_map_footer();}
    if(wearable_editor_.open) {wearable_editor_.items_shown.clear();static_cast<UiWindow*>(kept_element("wearable-editor"))->SetOpen(true,false);render_wearable_editor();}
    static_cast<Rml::ElementFormControlSelect*>(kept_element("texture-viewer-ratio"))->SetValue(texture_ratio);
    sync_hover_height(hover_value_);
    apply_settings(false);
    auto* graph=static_cast<UiFrameGraph*>(kept_element("fps-hud"));
    graph->SetRendering(render_stats);graph->SetStats(frame_stats);
    apply_session();
    context_->Update();
    for (const auto& [id,state] : windows)
        if (auto* window = dynamic_cast<UiWindow*>(kept_element(id))) window->RestoreState(state);
    apply_settings(false);
    context_->Update();
    if (layout_texture_viewer()) context_->Update();
    if (shape_visible_) kept_element("shape-sliders")->SetScrollTop(shape_scroll);
    if (!focused.empty()) if (auto* element = kept_element(focused)) {
        restoring_location_=true;
        element->Focus();
        restoring_location_=false;
        if (auto* input = dynamic_cast<Rml::ElementFormControlInput*>(element)) input->SetSelectionRange(selection_start,selection_end);
    }
    for (const auto& [id,state] : windows)
        if (auto* window=dynamic_cast<UiWindow*>(kept_element(id))) window->SetClass("window-focused",state.open && state.focused);
    if (!direct_messages_.empty()) render_direct_messages();
    kept_element("notifications-toggle")->SetClass("active",static_cast<UiWindow*>(kept_element("notifications"))->IsOpen());
    if (style_sample_ && std::none_of(windows.begin(),windows.end(),[](const auto& saved) { return saved.first=="dm-preview"; })) {
        if (auto* dm=dynamic_cast<UiWindow*>(kept_element("dm-preview"))) { dm->SetOpen(false,false); dm->SetOpen(true,false); }
    }
    ++revision_;
    return true;
}

bool Ui::show_style_sample()
{
    if (style_sample_) return true;
    style_sample_ = true;
    if (reload()) return true;
    style_sample_ = false;
    return false;
}

bool Ui::hud_visible() const { return test_preview_ || style_sample_ || !session_ || session_state_==session::State::online; }

void Ui::show_frame_rate(bool visible)
{
    auto* preference=kept_element("show-frame-rate");
    if (visible) preference->SetAttribute("checked",""); else preference->RemoveAttribute("checked");
    apply_settings();
}

void Ui::record_frame(double interval_ms)
{
    if (fps_visible_) static_cast<UiFrameGraph*>(kept_element("fps-hud"))->Sample(interval_ms);
    // The top bar's frame rate: the average over about half a second.
    if (interval_ms > 0 && interval_ms < 5000) { ++top_fps_frames_; top_fps_ms_ += interval_ms; }
    if (top_fps_ms_ >= 500) {
        if (auto* fps = kept_element("top-fps")) text(fps, std::to_string(std::lround(top_fps_frames_ * 1000.0 / top_fps_ms_)) + " FPS");
        top_fps_frames_ = 0; top_fps_ms_ = 0;
    }
}

void Ui::record_render_stats(const RenderStats& stats) {
    if(fps_visible_) static_cast<UiFrameGraph*>(kept_element("fps-hud"))->SetRendering(stats);
}
RenderStats Ui::render_stats() const {return static_cast<UiFrameGraph*>(kept_element("fps-hud"))->Rendering();}

void Ui::reset_frame_stats() { static_cast<UiFrameGraph*>(kept_element("fps-hud"))->Clear(); }

bool Ui::inventory_keyboard_active() const
{
    if (!inventory_visible_ || !hud_visible() || teleport_error_document_ || friend_request_document_) return false;
    auto* panel=kept_element("inventory");
    if (!panel->IsClassSet("window-focused")) return false;
    auto* focused=context_->GetFocusElement();
    if (!focused || focused==document_ || focused==context_->GetRootElement() ||
        focused->GetTagName()=="body" || focused->GetId()=="dock-inventory") return true;
    if (focus_keys()==FocusKeys::typing) return false;
    for (auto* element=focused;element;element=element->GetParentNode()) if (element==panel) return true;
    return false;
}

std::vector<UiWindow*> Ui::open_windows() const
{
    // Every open window that can be closed, in stacking order: the top one was opened or used most recently.
    std::vector<UiWindow*> windows;
    for (int i=0;context_ && i<context_->GetNumDocuments();++i) {
        auto* document=context_->GetDocument(i);if (!document || !document->IsVisible()) continue;
        Rml::ElementList found;document->GetElementsByTagName(found,"prism-window");
        for (auto* element:found) {
            auto* window=dynamic_cast<UiWindow*>(element);
            if (!window || !window->IsOpen() || !window->IsVisible(true)) continue;
            const auto& id=window->GetId();
            if (id=="login" || id=="sample-glass" || id=="dm-preview") continue;
            Rml::ElementList close;window->GetElementsByClassName(close,"window-close");
            if (close.empty() || !close.front()->IsVisible(true)) continue;
            windows.push_back(window);
        }
    }
    const auto order=[](Rml::Element* window){const auto* property=window->GetLocalProperty("z-index");return property?property->Get<float>():0.f;};
    std::stable_sort(windows.begin(),windows.end(),[&](auto* a,auto* b){return order(a)<order(b);});
    return windows;
}

void Ui::close_windows(bool all)
{
    // The mini-map stays: only its own close button or the World menu closes it.
    const auto closable=[this]{auto list=open_windows();std::erase_if(list,[](auto* window){return window->GetId()=="minimap";});return list;};
    auto windows=closable();if (windows.empty()) return;
    const auto close=[](UiWindow* window){Rml::ElementList button;window->GetElementsByClassName(button,"window-close");if (!button.empty()) button.front()->Click();};
    if (all) {for (auto it=windows.rbegin();it!=windows.rend();++it) close(*it);return;}
    const auto focused=std::find_if(windows.begin(),windows.end(),[](auto* window){return window->IsClassSet("window-focused");});
    close(focused!=windows.end()?*focused:windows.back());
    // The next window in the stack takes focus, so Ctrl+W can be pressed again to work down it.
    if (const auto rest=closable();!rest.empty()) {rest.back()->Activate();rest.back()->Focus();}
}

bool Ui::inventory_hotkey_ready(WPARAM key) const
{
    // Over the Outfits window they work with the Inventory window closed too.
    if ((key!='E' && key!='T') || !context_ || !document_ || !(inventory_visible_ || outfits_visible_) || !hud_visible() || teleport_error_document_ || friend_request_document_ || !inventory_model_) return false;
    const bool control=GetKeyState(VK_CONTROL)&0x8000,shift=GetKeyState(VK_SHIFT)&0x8000,alt=GetKeyState(VK_MENU)&0x8000;
    if (!(key=='E' && control && shift && !alt) && (control || shift || alt)) return false;
    // Typing in a field (the inventory search, a rename, chat) keeps its letters.
    if (focus_keys()==FocusKeys::typing) return false;
    const auto* inventory=document_->GetElementById("inventory");const auto* outfits=document_->GetElementById("outfits");
    for (const auto* element=context_->GetHoverElement();element;element=element->GetParentNode())
        if ((inventory_visible_ && element==inventory) || (outfits_visible_ && element==outfits)) return true;
    return false;
}

bool Ui::inventory_keys() const
{
    if (!inventory_visible_ || !context_ || !document_ || !hud_visible() || teleport_error_document_ || friend_request_document_ || !inventory_model_) return false;
    if (focus_keys()==FocusKeys::typing) return false;
    // Focused with the mouse elsewhere too: Delete then acts on the contents' selection.
    const auto* inventory=document_->GetElementById("inventory");
    if (inventory && inventory->IsClassSet("window-focused")) return true;
    for (const auto* element=context_->GetHoverElement();element;element=element->GetParentNode()) if (element==inventory) return true;
    return false;
}

bool Ui::inventory_hotkey(WPARAM key)
{
    if (!inventory_hotkey_ready(key)) return false;
    const bool all=key=='E' && (GetKeyState(VK_CONTROL)&0x8000);
    auto* panel=kept_element("inventory");auto* hover=context_->GetHoverElement();
    bool in_outfits=false;for (auto* element=hover;element && element!=panel;element=element->GetParentNode()) if (element->GetId()=="outfits") {in_outfits=true;break;}
    if (in_outfits) {
        // Outfits: E opens or closes the outfit under the mouse in the list (Ctrl+Shift+E closes it); T wears or removes the
        // item under the mouse, or removes everything worn from the outfit under the mouse.
        if (all) {outfits_collapsed_=true;outfit_item_selection_.clear();outfits_revision_=UINT64_MAX;outfits_refresh_={};return true;}
        Rml::Element* row=nullptr;
        for (auto* element=hover;element && element->GetId()!="outfits";element=element->GetParentNode())
            if ((element->IsClassSet("outfit-item") || element->IsClassSet("outfit-choice")) && element->HasAttribute("data-id")) {row=element;break;}
        if (!row) return true;
        const auto id=row->GetAttribute<Rml::String>("data-id","");
        const bool outfit=row->IsClassSet("outfit-choice");
        if (key=='T') {inventory_hotkey_wear(id,outfit,true);return true;}
        if (outfit && outfits_tab_==1) {
            if (id!=outfits_selected_) outfit_item_selection_.clear();
            outfits_collapsed_=id==outfits_selected_?!outfits_collapsed_:false;outfits_selected_=id;
            kept_element("outfit-item-menu")->SetClass("gone",true);kept_element("outfit-header-menu")->SetClass("gone",true);
            outfits_revision_=UINT64_MAX;outfits_refresh_={};
        }
        return true;
    }
    if (all) {inventory_model_->roll_up_all(inventory_tab_);inventory_revision_=UINT64_MAX;inventory_refresh_={};return true;}
    // The row under the mouse, in whichever column it is: a folder in the tree, or an item or folder in the contents.
    Rml::Element* row=nullptr;
    for (auto* element=hover;element && element!=panel;element=element->GetParentNode())
        if (element->IsClassSet("inventory-row") || element->IsClassSet("inventory-folder") || element->IsClassSet("inventory-expander")) {row=element;break;}
    const auto id=row?row->GetAttribute<Rml::String>("data-id",""):Rml::String{};
    if (id.empty()) return true;
    const bool folder=!row->IsClassSet("inventory-row") || row->GetAttribute<Rml::String>("data-kind","")=="folder";
    if (key=='T') {inventory_hotkey_wear(id,folder);return true;}
    if (!folder) return true;
    if (row->IsClassSet("inventory-pinned")) inventory_model_->toggle_pin(id);
    else if (!inventory_model_->roll_up(id,inventory_tab_)) inventory_model_->toggle(id,inventory_tab_);
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
    return true;
}

void Ui::inventory_hotkey_wear(const std::string& id,bool folder,bool outfits)
{
    const auto notice=[&](const char* message) {
        if (outfits) {outfits_message_=message;outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
        inventory_notice_=message;inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};
    };
    if (!session_ || !inventory_model_) return;
    const auto request=[](const session::InventoryItem& item)->std::optional<session::AttachmentItem> {
        const auto item_id=session::parse_uuid(item.id),owner=session::parse_uuid(item.owner);
        if (!item_id || !owner) return {};
        session::AttachmentItem value{*item_id,*owner,item.flags,item.group_mask,item.everyone_mask,item.next_owner_mask,item.name,item.description};
        value.inventory_type=(item.inventory_type=="attach" || item.inventory_type=="17")?17:6;
        return value;
    };
    const auto clothing_type=[](const session::InventoryItem& item){return item.type=="clothing" || item.type=="5";};
    if (folder) {
        // Everything worn from the folder and its subfolders comes off; body parts stay, as they can only be replaced.
        std::vector<session::AttachmentAction> detach;bool ok=true,any=false;
        for (const auto& item:inventory_model_->folder_wearables(id)) {
            const bool clothing=clothing_type(item);
            if (clothing?!(clothing_ready_ && worn_clothing_.contains(item.id)):!(attachments_ready_ && attached_items_.contains(item.id))) continue;
            any=true;auto value=request(item);if (!value) {ok=false;continue;}
            if (clothing) ok=request_clothing(std::move(*value),false) && ok;
            else detach.push_back({std::move(*value),false});
        }
        if (!detach.empty()) ok=request_attachments(std::move(detach)) && ok;
        if (!any) notice("Nothing in that folder is worn");
        else if (!ok) notice("Some items could not be removed");
        return;
    }
    if (const auto clothing=inventory_model_->clothing(id)) {
        const bool bodypart=clothing->type=="bodypart" || clothing->type=="13",worn=worn_clothing_.contains(clothing->id);
        if (bodypart && worn) return;
        auto value=request(*clothing);
        if (!clothing_ready_ || !value || !request_clothing(std::move(*value),bodypart || !worn)) notice("Clothing request unavailable");
        return;
    }
    if (const auto attachment=inventory_model_->attachment(id)) {
        auto value=request(*attachment);
        if (!attachments_ready_) {notice("Wait for your attachments to finish loading");return;}
        if (!value || !request_attachment(std::move(*value),!attached_items_.contains(attachment->id))) notice("Attachment request failed");
    }
}

void Ui::inventory_type_select(wchar_t character)
{
    if (!inventory_model_) return;
    const auto now=std::chrono::steady_clock::now();
    if (now-inventory_prefix_time_>std::chrono::seconds(1) || inventory_prefix_.size()>=64) inventory_prefix_.clear();
    inventory_prefix_time_=now;
    const bool low=character>=0xdc00 && character<=0xdfff;
    const bool pending=!inventory_prefix_.empty() && inventory_prefix_.back()>=0xd800 && inventory_prefix_.back()<0xdc00;
    if (low && !pending) return;
    if (!low && pending) inventory_prefix_.pop_back();
    inventory_prefix_+=character;
    const auto prefix=RmlWin32::ConvertToUTF8(inventory_prefix_);
    if (prefix.empty()) return;
    const auto match=inventory_model_->view(0,0,0,inventory_tab_,{prefix,inventory_contents_active_}).match;
    if (!match) return;
    inventory_selection_.clear();
    if (inventory_contents_active_) {
        inventory_selection_.insert(std::string(match->folder?"f:":"i:")+match->id);
        if (inventory_tab_!=InventoryTab::all) {
            inventory_model_->enter(match->folder?match->id:match->parent,inventory_tab_);
            inventory_reveal_folder_=true;
        }
    } else {
        inventory_model_->select(match->id,inventory_tab_);
        if (inventory_tab_==InventoryTab::all) kept_element("inventory-list")->SetScrollTop(0);
    }
    auto* pane=kept_element(inventory_contents_active_?"inventory-list":"inventory-tree");
    reveal_inventory_row(*pane,match->index+(inventory_contents_active_?inventory_list_lead():0),(inventory_contents_active_?inventory_item_height:inventory_folder_height)*
                         context_->GetDensityIndependentPixelRatio());
    inventory_revision_=UINT64_MAX;
    inventory_refresh_={};
}

std::set<std::string> Ui::inventory_star_selection(const std::string& folder) const
{
    std::set<std::string> ids;
    if (inventory_contents_active_) {
        for (const auto& key:inventory_selection_) ids.insert(key.substr(2));
    } else if (!folder.empty()) ids.insert(folder);
    return ids;
}

void Ui::refresh_inventory()
{
    if (!document_ || inventory_updating_) return;
    if (std::exchange(build_contents_blurred_,false)) end_contents_rename(false);
    if (std::exchange(inventory_edit_blurred_,false) && inventory_edit_mode_=="rename") close_inventory_edit();
    sync_inventory_keywords(); // the owner may not be known when the inventory first appears
    sync_inventory_recent();
    auto current=session_ ? session_->inventory() : std::shared_ptr<session::Inventory>{};
    if (current!=inventory_model_) {
        inventory_model_=std::move(current); inventory_revision_=UINT64_MAX;worn_revision_=UINT64_MAX;sync_inventory_keywords();sync_inventory_recent();if (inventory_model_) inventory_model_->set_filter(inventory_filter_);
        outfits_selected_.clear();outfits_name_action_.clear();outfits_name_target_.clear();outfit_editing_=false;collection_category_.clear();collection_set_.clear();outfit_follow_ups_.clear();collection_initialized_=false;collection_editing_=false;outfits_revision_=UINT64_MAX;outfits_refresh_={};
        kept_element("outfits-save-row")->SetClass("gone",true);outfits_collapsed_=false;
        outfit_item_selection_.clear();kept_element("outfit-item-menu")->SetClass("gone",true);
        kept_element("outfit-header-menu")->SetClass("gone",true);
        for (const auto& id:outfit_photos_ready_) renderer_.remove_avatar_image("outfit-photo-"+id+".png");
        outfit_photos_.clear();outfit_photos_ready_.clear();
        inventory_selection_.clear(); inventory_double_click_.clear();
        clear_inventory_drag();
        inventory_prefix_.clear(); inventory_contents_active_=false;
        inventory_reveal_folder_=false;
        inventory_folder_offset_=inventory_item_offset_=SIZE_MAX; inventory_visible_rows_=0; inventory_refresh_={};
        if (inventory_model_) {
            inventory_model_->set_folders_by_name(kept_element("inventory-folders-by-name")->HasAttribute("checked"));
            inventory_model_->set_equipped(attached_items_);
            inventory_model_->search(static_cast<Rml::ElementFormControlInput*>(kept_element("inventory-search"))->GetValue());
        }
    }
    // An active gesture moved to the Trash (by any means) is deactivated, as the reference viewer does.
    if (inventory_model_ && session_state_==session::State::online && gesture_chat_.active_items && gesture_chat_.set_active &&
        inventory_model_->revision()!=gesture_trash_revision_) {
        gesture_trash_revision_=inventory_model_->revision();
        for (const auto& item:gesture_chat_.active_items()) if (inventory_model_->in_trash(item)) gesture_chat_.set_active(item,"",false);
    }
    // An edit the server refused has been undone in the inventory; say why, whether or not the window is open.
    if (inventory_model_) if (auto notice=inventory_model_->take_notice()) {
        inventory_notice_=std::move(*notice);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
        inventory_revision_=UINT64_MAX;inventory_refresh_={};
    }
    // What is worn, kept current whether or not this window is open: the Outfits window shows and acts on it too. Ready
    // only while the Current Outfit is loaded; what is shown as worn stays put while it is fetched again.
    if (!inventory_model_) {clothing_ready_=false;worn_clothing_.clear();worn_revision_=UINT64_MAX;}
    else if (const auto revision=inventory_model_->revision();revision!=worn_revision_) {
        worn_revision_=revision;
        clothing_ready_=inventory_model_->worn_clothing().has_value(); worn_clothing_=inventory_model_->shown_worn_clothing().value_or(std::set<std::string>{});
    }
    if (!inventory_visible_) return;
    const auto now=std::chrono::steady_clock::now(); if (now<inventory_refresh_) return;
    if (inventory_model_) {
        // A folder being renamed as it is made keeps its row (and the field in it) once the server names it.
        if (inventory_edit_mode_=="rename" && inventory_edit_targets_.size()==1) {
            const auto made=*inventory_edit_targets_.begin(),real=inventory_model_->resolve(made);
            if (real!=made) {
                inventory_edit_targets_={real};
                for (const char* pane:{"inventory-list-rows","inventory-tree-rows"}) {
                    auto* rows=kept_element(pane);
                    for (int i=0;rows && i<rows->GetNumChildren();++i) {
                        auto* row=rows->GetChild(i);if (row->GetAttribute<Rml::String>("data-id","")!=made) continue;
                        row->SetAttribute("data-id",real);
                        for (int c=0;c<row->GetNumChildren();++c) if (row->GetChild(c)->GetAttribute<Rml::String>("data-id","")==made) row->GetChild(c)->SetAttribute("data-id",real);
                    }
                }
            }
        }
        // A folder made here and selected keeps its selection once the server names it.
        for (auto it=inventory_selection_.begin();it!=inventory_selection_.end();) {
            if (!it->starts_with("f:")) {++it;continue;}
            const auto real="f:"+inventory_model_->resolve(it->substr(2));
            if (real==*it) {++it;continue;}
            it=inventory_selection_.erase(it); inventory_selection_.insert(real);
        }
        auto worn=attached_items_; worn.insert(worn_clothing_.begin(),worn_clothing_.end()); inventory_model_->set_equipped(worn);
    }
    auto* tree=kept_element("inventory-tree"); auto* list=kept_element("inventory-list");
    const float ratio=context_->GetDensityIndependentPixelRatio();
    const auto folder_offset=std::size_t(std::max(0.f,tree->GetScrollTop())/(inventory_folder_height*ratio));
    const auto item_offset=std::size_t(std::max(0.f,list->GetScrollTop()-float(inventory_list_lead())*inventory_item_height*ratio)/(inventory_item_height*ratio));
    const auto visible=std::max(tree->GetClientHeight()/(inventory_folder_height*ratio),list->GetClientHeight()/(inventory_item_height*ratio));
    const auto visible_rows=std::clamp(std::size_t(std::max(visible,1.f))+8,std::size_t(16),std::size_t(256));
    const auto model_revision=inventory_model_?inventory_model_->revision():0;
    if (inventory_revision_==model_revision && folder_offset==inventory_folder_offset_ && item_offset==inventory_item_offset_ && visible_rows==inventory_visible_rows_) return;
    inventory_refresh_=now+std::chrono::milliseconds(100);
    session::InventoryView view;
    if (inventory_model_) {
        view=inventory_model_->view(folder_offset,item_offset,visible_rows,inventory_tab_);
    } else view.status="Inventory unavailable";
    inventory_revision_=view.revision; inventory_folder_offset_=folder_offset; inventory_item_offset_=item_offset;
    inventory_visible_rows_=visible_rows;
    render_inventory(view);
    if (std::exchange(inventory_reveal_folder_,false) && view.selected_folder_index) {
        // Expanded ancestors can add rows below the previous scroll range.
        context_->Update();
        reveal_inventory_row(*tree,*view.selected_folder_index,inventory_folder_height*ratio);
    }
    if (const auto row=std::exchange(inventory_reveal_item_,std::nullopt)) {
        context_->Update();
        reveal_inventory_row(*list,*row+inventory_list_lead(),inventory_item_height*ratio);
    }
    if (!inventory_rename_new_.empty()) {
        const auto id=inventory_model_?inventory_model_->resolve(inventory_rename_new_):std::string{};
        bool drawn=false;auto* rows=kept_element("inventory-list-rows");
        for (int i=0;rows && i<rows->GetNumChildren() && !drawn;++i) drawn=rows->GetChild(i)->GetAttribute<Rml::String>("data-id","")==id;
        if (drawn) {
            inventory_rename_new_.clear();inventory_context_pane_="inventory-list-rows";inventory_context_row_=id;
            open_inventory_edit("rename",{id});
        } else if (id.empty() || now>=inventory_rename_new_until_) inventory_rename_new_.clear();
        else inventory_refresh_={}; // the scroll to it draws the row on the next pass
    }
}

void Ui::wear_outfit(bool collection,bool remove,bool add,bool edited,bool selected_items)
{
    auto model=session_?session_->inventory():std::shared_ptr<session::Inventory>{};
    const auto folder=!wear_folder_override_.empty()?wear_folder_override_:collection?collection_set_:edited && model?model->current_outfit().value_or(""):outfits_selected_;
    auto snapshot=model?model->outfit_wear_snapshot(folder,!wear_folder_override_.empty()):std::optional<session::OutfitWearSnapshot>{};
    if (!session_ || !model || model->outfit_busy() || !attachments_ready_ || !snapshot || (!outfits_wear_folder_.empty() || wearing_.busy())) {
        outfits_message_="Outfit is unavailable or still loading";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    // An outfit or set just made here is not on the server yet: the outfit link and the collection state need its id.
    if (model->placeholder(folder) || (collection && model->placeholder(collection_category_))) {
        outfits_message_="That is still being saved; try again in a moment";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    // Attachments: what the avatar has on, not what the Current Outfit folder lists. The two drift apart (a detach whose
    // link stayed, an attach whose link has not gone in yet), and waiting for them to agree could wait for good.
    std::erase_if(snapshot->current,[](const auto& item){return item.type=="object" || item.type=="6";});
    for(const auto& id:attached_items_)if(auto item=model->attachment(id))snapshot->current.push_back(std::move(*item));
    std::vector<std::string> reorder_items;
    if(selected_items) {
        std::set<std::string> ids;for(const auto& item:outfit_item_targets(remove))ids.insert(item.id);
        std::erase_if(snapshot->desired,[&](const auto& item){return !ids.contains(item.id);});
        if(snapshot->desired.empty()){outfits_message_="No selected items need changing";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
    }
    if(edited) {
        snapshot->desired.clear();std::map<unsigned,unsigned> layers;std::set<unsigned> bodyparts;
        for(const auto& [id,name]:collection_draft_)if(collection_checked_.contains(id)) {
            auto item=model->clothing(id);if(!item)item=model->attachment(id);
            if(!item || ((item->type=="bodypart" || item->type=="13") && !bodyparts.insert(item->flags&255).second)){outfits_message_="Choose available items and one body part of each type";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
            item->sort_key="@"+std::to_string((item->flags&255)*100+layers[item->flags&255]++);snapshot->desired.push_back(*item);
        }
    } else if(snapshot->desired.empty()) {outfits_message_="This outfit is empty";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
    if((collection || add || edited) && !remove && !selected_items)for(const auto& item:snapshot->desired)if(item.type=="clothing" || item.type=="5")reorder_items.push_back(item.id);
    if(!collection && (add || remove))snapshot->desired=session::merge_outfit_items(snapshot->current,snapshot->desired,remove);
    std::string final_state,pending_state;
    if(collection) try {
        using Json=nlohmann::json;
        auto state=UserPrefs::GetForAccount(model->account_id(),"PrismCollectionsState",Json::object());
        if(!state.is_object())state=Json::object();if(!state.contains("categories") || !state["categories"].is_object())state["categories"]=Json::object();
        std::set<std::string> managed;try {if(state.contains("managed"))for(const auto& value:state["managed"])if(value.is_string())managed.insert(value.get<std::string>());}catch(...) {outfits_message_="Collection state is invalid";outfits_revision_=UINT64_MAX;return;}
        auto& categories=state["categories"];if(categories.contains(collection_category_))for(const auto& value:categories[collection_category_].value("items",Json::array()))if(value.is_string())managed.insert(value.get<std::string>());
        std::vector<std::string> applying;for(const auto& item:snapshot->desired)applying.push_back(item.id);
        if(remove){managed.insert(applying.begin(),applying.end());if(categories.contains(collection_category_) && categories[collection_category_].value("set",std::string{})==folder)categories.erase(collection_category_);applying.clear();}
        else categories[collection_category_]={{"set",folder},{"items",applying}};
        std::set<std::string> wanted;for(const auto& [key,value]:categories.items())if(value.is_object())for(const auto& id:value.value("items",Json::array()))if(id.is_string())wanted.insert(id.get<std::string>());
        std::set<std::string> next;for(const auto& id:managed)if(wanted.contains(id))next.insert(id);next.insert(applying.begin(),applying.end());
        for(const auto& id:managed)if((attached_items_.contains(id) || clothing_worn(id)) && !may_take_off(id))next.insert(id); // stays on: a collection's to take off still
        std::vector<session::InventoryItem> combined;
        for(const auto& item:snapshot->current)if(!managed.contains(item.id) || wanted.contains(item.id) || item.type=="bodypart" || item.type=="13")combined.push_back(item);
        if(!remove)combined=session::merge_outfit_items(combined,snapshot->desired,false);
        snapshot->desired=std::move(combined);state["managed"]=Json::array();for(const auto& id:next)state["managed"].push_back(id);final_state=state.dump();
        for(const auto& id:managed)if(!next.contains(id))state["managed"].push_back(id);
        pending_state=state.dump();
    } catch(const nlohmann::json::exception&) {outfits_message_="Collection state is invalid";outfits_revision_=UINT64_MAX;return;}
    unsigned total_layers=0;
    for(const auto& item:snapshot->desired)if(item.type=="clothing" || item.type=="5") {if(++total_layers>60){outfits_message_="Outfit exceeds the clothing layer limit";outfits_revision_=UINT64_MAX;return;}}
    std::set<std::string> desired;
    for(const auto& item:snapshot->desired)desired.insert(item.id);
    std::set<std::string> current;for(const auto& item:snapshot->current)current.insert(item.id);
    // What changes: what is worn and not wanted comes off (body parts are replaced, never taken off), what is wanted and
    // not worn goes on. InventoryManager changes the outfit folder, then detaches and attaches.
    InventoryManager::Change change;
    for(const auto& item:snapshot->current)if(!desired.contains(item.id) && item.type!="bodypart" && item.type!="13")change.take_off.push_back(item.id);
    for(const auto& item:snapshot->desired)if(!current.contains(item.id))change.wear.push_back(item.id);
    const bool replace_base=!collection && !remove && !add && !edited && !selected_items;
    if(replace_base)change.outfit=folder;
    (void)pending_state;(void)reorder_items;
    if(change.wear.empty() && change.take_off.empty() && !replace_base)outfits_message_="Outfit is already worn";
    else if(!wearing_.apply(std::move(change)))outfits_message_="Your outfit can't be changed right now";
    else outfits_message_.clear();
    if(!final_state.empty() && (outfits_message_.empty() || outfits_message_=="Outfit is already worn") &&
       !UserPrefs::SaveForAccount(model->account_id(),"PrismCollectionsState",nlohmann::json::parse(final_state)))outfits_message_="Could not save collection state";
    if(edited){outfit_editing_=false;collection_editing_=false;}
    outfits_revision_=UINT64_MAX;outfits_refresh_={};
}

// Every wear, take off, attach and detach goes through InventoryManager (inventory_manager.h).
bool Ui::request_attachment(session::AttachmentItem item,bool attach)
{
    if (!session_ || session_state_!=session::State::online) return false;
    const auto id=session::inventory_uuid(item.id);
    // Something worn that the inventory does not hold (a temporary attachment, or an item whose folder has not loaded
    // yet) is detached directly. Its outfit link, if it has one, goes once the detach shows
    // (CircuitCallbacks::attachments_detached).
    if (!attach && inventory_model_ && !inventory_model_->attachment(id)) {
        if(!may_take_off(id)) {inventory_notice_=session::gate_refusal;inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};return true;}
        return session_->attachment_action(std::move(item),false);
    }
    return attach ? wearing_.wear({id}) : wearing_.take_off({id});
}

bool Ui::request_attachments(std::vector<session::AttachmentAction> actions)
{
    if (!session_ || session_state_!=session::State::online) return false;
    InventoryManager::Change change;
    for (const auto& action:actions) (action.attach ? change.wear : change.take_off).push_back(session::inventory_uuid(action.item.id));
    return wearing_.apply(std::move(change));
}

bool Ui::request_clothing_or_attachment(const std::string& item,bool wear)
{
    if (!session_ || session_state_!=session::State::online) return false;
    return wear ? wearing_.wear({item}) : wearing_.take_off({item});
}

bool Ui::request_clothing(session::AttachmentItem item,bool wear)
{
    if (!session_ || session_state_!=session::State::online) return false;
    const auto id=session::inventory_uuid(item.id);
    return wear ? wearing_.wear({id}) : wearing_.take_off({id});
}

void Ui::update_outfit_wear()
{
    if(outfits_wear_folder_.empty())return;
    const auto fail=[&](const char* message){if(session_ && outfits_reorder_waiting_)session_->cancel_outfit_reorder();outfits_reorder_only_=false;worn_pending_order_.clear();outfits_wear_folder_.clear();outfits_wear_queue_.clear();outfits_wear_pending_.reset();outfits_reorder_items_.clear();outfits_reorder_waiting_=false;collection_commit_.clear();outfits_message_=message;outfits_revision_=UINT64_MAX;outfits_refresh_={};};
    auto model=session_?session_->inventory():std::shared_ptr<session::Inventory>{};
    if(!model || !session_ || session_state_!=session::State::online){fail("Outfit update interrupted; check your worn items");return;}
    if(outfits_wear_pending_) {
        if(std::chrono::steady_clock::now()>=outfits_wear_deadline_){fail("Outfit update timed out; check your worn items");return;}
        auto snapshot=model->outfit_wear_snapshot(outfits_wear_folder_);if(!snapshot)return;
        const auto& [action,clothing]=*outfits_wear_pending_;const auto id=session::inventory_uuid(action.item.id);
        const bool linked=std::any_of(snapshot->current.begin(),snapshot->current.end(),[&](const auto& item){return item.id==id;});
        if(linked!=action.attach || (!clothing && (!attachments_ready_ || attached_items_.contains(id)!=action.attach)))return;
        outfits_wear_pending_.reset();
    }
    if(outfits_wear_queue_.empty() && outfits_reorder_items_.size()>1) {
        if(!outfits_reorder_waiting_) {auto snapshot=model->outfit_wear_snapshot(outfits_wear_folder_);if(!snapshot){if(std::chrono::steady_clock::now()>=outfits_wear_deadline_)fail("Outfit did not finish loading; check your worn items");return;}std::vector<std::string> all_clothing;for(const auto& item:snapshot->current)if(item.type=="clothing" || item.type=="5")all_clothing.push_back(item.id);if(!session_->reorder_outfit(outfits_reorder_items_,std::move(all_clothing))){fail("Could not reorder layers; check your worn items");return;}outfits_reorder_waiting_=true;outfits_wear_deadline_=std::chrono::steady_clock::now()+std::chrono::seconds(45);return;}
        auto result=session_->poll_outfit_reorder();if(!result){if(std::chrono::steady_clock::now()>=outfits_wear_deadline_)fail("Layer ordering timed out; check your worn items");return;}
        if(!*result){fail("Could not reorder layers; check your worn items");return;}
        outfits_reorder_items_.clear();outfits_reorder_waiting_=false;
    }
    if (outfits_wear_queue_.empty() && std::exchange(outfits_replace_base_, false)) {
        ao::Edit edit;
        edit.kind = ao::Edit::outfit_set_base;
        edit.set = std::move(outfits_wear_folder_);
        outfits_wear_folder_.clear();
        outfits_reorder_items_.clear();
        outfits_message_ = model->edit_outfit(std::move(edit)) ? "Updating active outfit..." : "Outfit worn, but the active outfit could not be updated";
        outfits_revision_ = UINT64_MAX;
        outfits_refresh_ = {};
        return;
    }
    if(outfits_wear_queue_.empty()){outfits_wear_folder_.clear();outfits_reorder_items_.clear();outfits_reorder_waiting_=false;if(!collection_commit_.empty()){if(!UserPrefs::SaveForAccount(model->account_id(),"PrismCollectionsState",nlohmann::json::parse(collection_commit_)))outfits_message_="Applied, but collection state could not be saved";else outfits_message_="Set applied";collection_commit_.clear();}else outfits_message_=outfits_reorder_only_?"Layers reordered":"Outfit applied";outfits_reorder_only_=false;outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
    auto next=std::move(outfits_wear_queue_.front());outfits_wear_queue_.pop_front();
    const bool accepted=next.second?request_clothing(next.first.item,next.first.attach):request_attachment(next.first.item,next.first.attach);
    if(!accepted){fail("Outfit request failed; check your worn items");return;}
    outfits_wear_pending_=std::move(next);outfits_wear_deadline_=std::chrono::steady_clock::now()+std::chrono::seconds(45);
}

void Ui::resolve_outfit_ids()
{
    if (!inventory_model_) return;
    const auto resolve=[&](std::string& id) {if (!id.empty()) id=inventory_model_->resolve(id);};
    for (auto* id:{&outfits_selected_,&outfits_name_target_,&collection_category_,&collection_set_,&editing_target_,&editing_category_,
                   &collection_selection_set_,&collection_menu_set_,&outfit_photo_.folder}) resolve(*id);
    std::set<std::string> expanded;for (auto id:collection_expanded_) {resolve(id);expanded.insert(std::move(id));}
    collection_expanded_=std::move(expanded);
    for (auto it=collection_contents_.begin();it!=collection_contents_.end();) {
        const auto real=inventory_model_->resolve(it->first);
        if (real==it->first) {++it;continue;}
        auto node=collection_contents_.extract(it++); node.key()=real; collection_contents_.insert(std::move(node));
    }
}

void Ui::refresh_outfits()
{
    if (!document_) return;
    if (!outfits_visible_) {
        kept_element("outfit-item-menu")->SetClass("gone",true);
        kept_element("outfit-header-menu")->SetClass("gone",true);
        kept_element("collection-set-menu")->SetClass("gone",true);
        if (!outfit_photos_.empty()) {
            Rml::ElementList images;document_->GetElementsByClassName(images,"outfit-photo");
            for (auto* image:images) image->SetAttribute("src","outfits-default.png");
            for (const auto& id:outfit_photos_ready_) renderer_.remove_avatar_image("outfit-photo-"+id+".png");
            outfit_photos_.clear();outfit_photos_ready_.clear();
        }
        return;
    }
    const auto now=std::chrono::steady_clock::now(); if (now<outfits_refresh_) return;
    outfits_refresh_=now+std::chrono::milliseconds(250);
    auto model=session_?session_->inventory():std::shared_ptr<session::Inventory>{};
    // Edits show at once (Inventory::edit_outfit); from the server's answers only what it refused is said. One it
    // refused has been undone in the inventory already.
    if (model) while (auto result=model->poll_outfit_result()) {
        auto follow=outfit_follow_ups_.extract(result->ticket);
        // Making a just-saved outfit the active one: the service's own wording speaks of a wear.
        if (!result->success && !result->message.empty())
            outfits_message_=follow && follow.mapped().action=="active-outfit" ? "Outfit saved, but it could not be made the active outfit" : result->message;
        else if (follow && (follow.mapped().action=="delete-category" || follow.mapped().action=="delete-set")) try {
            const auto category=model->resolve(follow.mapped().category),set=model->resolve(follow.mapped().set);
            using Json=nlohmann::json;auto state=UserPrefs::GetForAccount(model->account_id(),"PrismCollectionsState",Json::object());
            if(state.is_object() && state.contains("categories") && state["categories"].is_object()) {
                auto& categories=state["categories"];auto it=categories.find(category);
                if(it!=categories.end() && (follow.mapped().action=="delete-category" || (it->is_object() && it->value("set",std::string{})==set)))categories.erase(it);
                std::set<std::string> wanted;for(const auto& [key,value]:categories.items())if(value.is_object())for(const auto& id:value.value("items",Json::array()))if(id.is_string())wanted.insert(id.get<std::string>());
                Json managed=Json::array();if(state.contains("managed") && state["managed"].is_array())for(const auto& id:state["managed"])if(id.is_string() && wanted.contains(id.get<std::string>()))managed.push_back(id);
                state["managed"]=std::move(managed);if(!UserPrefs::SaveForAccount(model->account_id(),"PrismCollectionsState",state))outfits_message_="Deleted, but collection state could not be saved";
            }
        } catch(const nlohmann::json::exception&) {outfits_message_="Deleted, but collection state is invalid";}
        outfits_revision_=UINT64_MAX;
    }
    if (model) resolve_outfit_ids();
    if (model) {
        auto worn=attached_items_; auto clothing=model->shown_worn_clothing();
        if (clothing) worn.insert(clothing->begin(),clothing->end());
        model->set_equipped(worn);
    }
    if(outfits_tab_==3 && model && !collection_initialized_ && !model->outfit_busy()) {collection_initialized_=true;ao::Edit edit;edit.kind=ao::Edit::collection_initialize;if(!model->edit_outfit(std::move(edit)))collection_initialized_=false;}
    const auto view=model?model->outfits(outfits_selected_,outfits_tab_==2):session::OutfitsView{};
    if(!kept_element("outfit-item-menu")->IsClassSet("gone") && !update_outfit_item_menu())kept_element("outfit-item-menu")->SetClass("gone",true);
    if(!kept_element("outfit-header-menu")->IsClassSet("gone") && !update_outfit_header_menu())kept_element("outfit-header-menu")->SetClass("gone",true);
    if (outfits_revision_!=view.revision) {
    outfits_revision_=view.revision;
    for (const auto& [id,tab]:{std::pair{"outfits-gallery",0},std::pair{"outfits-list-tab",1},std::pair{"outfits-wearing",2},std::pair{"outfits-collections",3}})
        kept_element(id)->SetClass("selected",outfits_tab_==tab);
    auto* body=kept_element("outfits-body");if(outfits_tab_!=1){body->SetInnerRML("");body->SetAttribute("data-list","");}body->SetClass("gallery",outfits_tab_==0);body->SetClass("gone",outfits_tab_==3);
    kept_element("outfits-toolbar")->SetClass("gone",outfits_tab_==3);
    for(const auto* id:{"outfits-new","outfits-manage"})kept_element(id)->SetClass("gone",outfits_tab_==2);
    for(const auto* id:{"outfits-edit","outfits-inventory"})kept_element(id)->SetClass("gone",outfits_tab_!=2);
    kept_element("collections-panel")->SetClass("gone",outfits_tab_!=3);
    if(outfits_tab_==3 || collection_editing_)render_collections();
    if(auto* editor=static_cast<UiWindow*>(kept_element("collections-editor"))) {
        if(editor->IsOpen()!=collection_editing_)editor->SetOpen(collection_editing_);
        const std::string title=outfit_editing_?"Edit outfit":editing_target_.empty()?"New set":"Edit set";
        if(editor->GetAttribute<Rml::String>("title","")!=title)editor->SetAttribute("title",title);
    }
    const auto label=[&](Rml::Element* parent,const std::string& value){parent->AppendChild(document_->CreateTextNode(value));};
    if(outfits_tab_==1)render_outfit_list(view);
    else if (outfits_tab_==0) for (const auto& folder:view.outfits) {
        auto button=document_->CreateElement("button");button->SetClassNames("flat outfit-card outfit-choice");
        button->SetClass("selected",folder.id==outfits_selected_);button->SetAttribute("data-id",folder.id);button->AddEventListener("click",this);button->AddEventListener("dblclick",this);button->AddEventListener("mousedown",this);
        if (outfits_tab_==0) {auto image=document_->CreateElement("img");image->SetClass("outfit-photo",true);image->SetAttribute("data-photo",folder.thumbnail);image->SetAttribute("src",outfit_photos_ready_.contains(folder.thumbnail)?"outfit-photo-"+folder.thumbnail+".png":"outfits-default.png");button->AppendChild(std::move(image));auto span=document_->CreateElement("span");label(span.get(),folder.name);button->AppendChild(std::move(span));}
        else label(button.get(),folder.name);
        body->AppendChild(std::move(button));
    }
    else if(outfits_tab_==2) render_worn_list(view);
    const bool selected=std::any_of(view.outfits.begin(),view.outfits.end(),[&](const auto& folder){return folder.id==outfits_selected_;});
    auto* open=kept_element("outfits-inventory");
    if (model && (outfits_tab_==2 || selected)) open->RemoveAttribute("disabled"); else open->SetAttribute("disabled","");
    // Edits queue behind each other (Inventory::edit_outfit); only a wear in progress holds them back.
    const bool busy=!model || !outfits_wear_folder_.empty() || wearing_.busy();
    for (const auto* id:{"outfits-save-as","outfits-save-confirm","outfits-new"}) {auto* button=kept_element(id);if (busy) button->SetAttribute("disabled","");else button->RemoveAttribute("disabled");}
    auto* manage=kept_element("outfits-manage");if(busy || !selected || outfits_tab_==2)manage->SetAttribute("disabled","");else manage->RemoveAttribute("disabled");
    auto* edit=kept_element("outfits-edit");if(busy || (outfits_tab_!=2 && (!selected || !view.selected_ready)))edit->SetAttribute("disabled","");else edit->RemoveAttribute("disabled");
    text("outfits-status",outfits_message_);
    }
    std::set<std::string> visible_photos;
    Rml::ElementList images;document_->GetElementsByClassName(images,"outfit-photo");
    auto* body=kept_element(outfits_tab_==3?"collections-sets":"outfits-body");
    const auto top=body->GetAbsoluteOffset(Rml::BoxArea::Padding).y;
    const auto bottom=top+body->GetClientHeight();
    for (auto* image:images) {
        const auto id=image->GetAttribute<Rml::String>("data-photo","");auto uuid=session::parse_uuid(id);
        const auto image_top=image->GetAbsoluteOffset(Rml::BoxArea::Border).y;
        const bool visible=(outfits_tab_==0 || (outfits_tab_==3 && collection_gallery_ && !collection_editing_)) && assets_ && uuid && *uuid!=session::Uuid{} && image_top<bottom && image_top+image->GetBox().GetSize(Rml::BoxArea::Border).y>top;
        if (!visible) {image->SetAttribute("src","outfits-default.png");continue;}
        visible_photos.insert(id);
        if (outfit_photos_ready_.contains(id)) {image->SetAttribute("src","outfit-photo-"+id+".png");continue;}
        auto& handle=outfit_photos_[id];if (!handle) handle=assets_.request_texture(*uuid,{25,256,texture::Sampling::srgb_mips});
        auto photo=handle.snapshot();if (photo.state!=texture::State::ready || !photo.image) continue;
        const auto name="outfit-photo-"+id+".png";renderer_.set_avatar_image(name,photo.image);outfit_photos_ready_.insert(id);image->SetAttribute("src",name);
    }
    for (auto it=outfit_photos_.begin();it!=outfit_photos_.end();) {
        if (visible_photos.contains(it->first)) {++it;continue;}
        renderer_.remove_avatar_image("outfit-photo-"+it->first+".png");outfit_photos_ready_.erase(it->first);it=outfit_photos_.erase(it);
    }
}

void Ui::render_outfit_list(const session::OutfitsView& view)
{
    std::erase_if(outfit_item_selection_,[&](const auto& id){return std::none_of(view.items.begin(),view.items.end(),[&](const auto& item){return item.id==id;});});
    auto* body=kept_element("outfits-body");
    // Rebuilt only when what the list shows changes; worn and pending states are updated on the rows otherwise.
    {
        std::string key=outfits_selected_+(outfits_collapsed_ ? "|c|" : "|o|")+view.active_outfit+'|';
        for(const auto& folder:view.outfits)key+=folder.id+'/'+folder.name+'/'+std::to_string(folder.created_at)+'\n';
        for(const auto& item:view.items)key+=item.id+'/'+item.name+(outfit_item_selection_.contains(item.id) ? "*" : "")+';';
        if(body->GetAttribute<Rml::String>("data-list","")=="outfits" && key==outfit_list_key_){update_outfit_rows(body,"outfit-item");return;}
        outfit_list_key_=key;body->SetAttribute("data-list","outfits");
    }
    body->SetInnerRML("");
    auto folders = view.outfits;
    std::stable_sort(folders.begin(), folders.end(), [](const auto& a, const auto& b) {
        return a.created_at > b.created_at;
    });
    for(const auto& folder:folders) {
        const bool selected=folder.id==outfits_selected_,expanded=selected && !outfits_collapsed_;
        const bool active = folder.id==view.active_outfit;
        auto section=document_->CreateElement("div");section->SetClass("outfit-section",true);section->SetClass("selected",selected);section->SetClass("expanded",expanded);
        auto header=document_->CreateElement("button");header->SetClassNames("outfit-header outfit-choice");header->SetAttribute("data-id",folder.id);header->SetAttribute("aria-expanded",expanded?"true":"false");header->AddEventListener("click",this);header->AddEventListener("dblclick",this);header->AddEventListener("mousedown",this);
        header->SetClass("worn", active);
        if (active) {
            header->SetAttribute("aria-current", "true");
            header->SetAttribute("title", "Currently worn outfit");
        }
        auto chevron=document_->CreateElement("img");chevron->SetClass("outfit-chevron",true);chevron->SetAttribute("src",expanded?"inventory-icons/chevron-down.png":"inventory-icons/chevron-right.png");header->AppendChild(std::move(chevron));
        auto icon=document_->CreateElement("img");icon->SetClass("outfit-header-icon",true);icon->SetAttribute("src","inventory-icons/shirt.png");header->AppendChild(std::move(icon));
        auto name=document_->CreateElement("span");name->SetClass("outfit-header-name",true);name->AppendChild(document_->CreateTextNode(folder.name));header->AppendChild(std::move(name));
        const auto timestamp = static_cast<std::time_t>(folder.created_at);
        std::tm date{};
        char date_label[24];
        if (timestamp>0 && localtime_s(&date, &timestamp)==0 &&
            std::strftime(date_label, sizeof(date_label), "%m/%d/%y %H:%M", &date)) {
            auto label = document_->CreateElement("span");
            label->SetClass("outfit-header-date", true);
            label->AppendChild(document_->CreateTextNode(date_label));
            header->AppendChild(std::move(label));
        }
        section->AppendChild(std::move(header));
        if(expanded) {
            auto contents=document_->CreateElement("div");contents->SetClass("outfit-contents",true);
            const auto worn_clothing = inventory_model_ ? inventory_model_->shown_worn_clothing() : std::nullopt;
            for(const auto& item:view.items) {
                auto row=document_->CreateElement("button");row->SetClassNames("flat outfit-item");row->SetAttribute("title",item.name);row->SetAttribute("data-id",item.id);
                row->SetClass("selected",outfit_item_selection_.contains(item.id));row->AddEventListener("click",this);row->AddEventListener("mousedown",this);
                std::optional<session::InventoryItem> resolved;
                if(inventory_model_ && (item.type=="link" || item.type=="24")){resolved=inventory_model_->clothing(item.id);if(!resolved)resolved=inventory_model_->attachment(item.id);}
                const auto& target = resolved ? *resolved : item;
                row->SetAttribute("data-target",target.id);
                row->SetClass("attached", attached_items_.contains(target.id) || (worn_clothing && worn_clothing->contains(target.id)));
                auto icon=document_->CreateElement("img");icon->SetClass("outfit-item-icon",true);icon->SetAttribute("src",inventory_item_icon(target));row->AppendChild(std::move(icon));
                if(wear_pending(target.id)){auto spinner=document_->CreateElement("span");spinner->SetClass("wear-pending",true);row->AppendChild(std::move(spinner));}
                auto name=document_->CreateElement("span");name->SetClass("outfit-item-name",true);name->AppendChild(document_->CreateTextNode(item.name));row->AppendChild(std::move(name));contents->AppendChild(std::move(row));
            }
            section->AppendChild(std::move(contents));
        }
        body->AppendChild(std::move(section));
    }
}

void Ui::render_worn_list(const session::OutfitsView& view)
{
    auto* body=kept_element("outfits-body");body->SetInnerRML("");body->SetAttribute("data-list","worn");
    static constexpr std::array<const char*,17> wearables{"Shape","Skin","Hair","Eyes","Shirt","Pants","Shoes","Socks","Jacket","Gloves","Undershirt","Underpants","Skirt","Alpha","Tattoo","Physics","Universal"};
    // The Current Outfit link's "@TTNN" description: layer NN of wearable type TT, 0 innermost. -1 when the link has none.
    const auto layer=[](const session::InventoryItem& item) {
        const auto& key=item.sort_key;
        if(key.size()<2 || key.size()>5 || key[0]!='@' || !std::all_of(key.begin()+1,key.end(),[](unsigned char c){return c>='0' && c<='9';}))return -1;
        return std::stoi(key.substr(1))%100;
    };
    struct Group {std::string title;std::vector<session::InventoryItem> items;bool layered=false;};
    std::map<int,Group> groups; // 0 body parts, 4-16 clothing by wearable type, 100 attachments
    for(const auto& item:view.items) {
        const unsigned type=item.flags&255;
        const bool body_part=item.type=="bodypart" || item.type=="13",clothing=(item.type=="clothing" || item.type=="5") && type>=4 && type<wearables.size();
        const int key=body_part?0:clothing?int(type):100;
        auto& group=groups[key];group.title=key==0?"Body parts":key==100?"Attachments":wearables[type];group.layered=clothing;group.items.push_back(item);
    }
    const auto now=std::chrono::steady_clock::now();
    if(now>=worn_pending_until_)worn_pending_order_.clear();
    const bool busy=!inventory_model_ || inventory_model_->outfit_busy() || (!outfits_wear_folder_.empty() || wearing_.busy()) || session_state_!=session::State::online;
    // Groups read top to bottom as the bake paints them, outermost first (avatar_lad.xml layer order): Alpha masks last,
    // then Jacket, Skirt, Shirt and Pants, Shoes, Socks, Gloves, Underpants, Undershirt, Universal, Tattoo, over the skin.
    static constexpr std::array<int,17> paint_rank{0,0,0,0,4,4,6,7,2,8,10,9,3,1,12,14,0};
    const auto rank=[&](int key){return key==0?13:key==15?14:key==100?15:key==16?11:paint_rank[std::size_t(key)];};
    std::vector<std::pair<int,Group*>> ordered;for(auto& [key,group]:groups)ordered.emplace_back(key,&group);
    std::ranges::stable_sort(ordered,{},[&](const auto& entry){return rank(entry.first);});
    for(auto& [key,group_pointer]:ordered) {
        auto& group=*group_pointer;
        auto& items=group.items;
        const auto by_name=[](const auto& a,const auto& b){return a.name!=b.name?a.name<b.name:a.id<b.id;};
        if(key==0)std::sort(items.begin(),items.end(),[&](const auto& a,const auto& b){return (a.flags&255)!=(b.flags&255)?(a.flags&255)<(b.flags&255):by_name(a,b);});
        else if(key==100)std::sort(items.begin(),items.end(),by_name);
        // Outermost layer first; links without a layer go last.
        else std::sort(items.begin(),items.end(),[&](const auto& a,const auto& b){const auto la=layer(a),lb=layer(b);return la!=lb?la>lb:by_name(a,b);});
        if(group.layered && !worn_pending_order_.empty() && worn_pending_order_.size()==items.size() &&
           std::all_of(items.begin(),items.end(),[&](const auto& item){return std::ranges::find(worn_pending_order_,item.id)!=worn_pending_order_.end();})) {
            std::vector<std::string> current;for(const auto& item:items)current.push_back(item.id);
            if(current==worn_pending_order_)worn_pending_order_.clear();
            else std::sort(items.begin(),items.end(),[&](const auto& a,const auto& b){return std::ranges::find(worn_pending_order_,a.id)<std::ranges::find(worn_pending_order_,b.id);});
        }
        const bool movable=group.layered && items.size()>1 && !busy && std::all_of(items.begin(),items.end(),[&](const auto& item){return layer(item)>=0;});
        auto section=document_->CreateElement("div");section->SetClass("worn-group",true);
        auto title=document_->CreateElement("div");title->SetClass("worn-group-title",true);
        auto name=document_->CreateElement("span");name->SetClass("worn-group-name",true);name->AppendChild(document_->CreateTextNode(group.title));title->AppendChild(std::move(name));
        if(group.layered && items.size()>1){auto hint=document_->CreateElement("span");hint->SetClass("worn-group-hint",true);hint->AppendChild(document_->CreateTextNode(movable?"Outermost first - drag to reorder":"Outermost first"));title->AppendChild(std::move(hint));}
        section->AppendChild(std::move(title));
        auto list=document_->CreateElement("div");list->SetClass("worn-group-items",true);
        for(const auto& item:items) {
            auto row=document_->CreateElement("div");row->SetClassNames("outfit-item worn-item");row->SetAttribute("data-id",item.id);row->SetAttribute("title",item.name);
            if(movable){row->SetClass("movable",true);row->SetProperty("drag","drag");for(const char* event:{"dragstart","drag","dragend"})row->AddEventListener(event,this);}
            row->SetClass("selected",outfit_item_selection_.contains(item.id));row->AddEventListener("click",this);row->AddEventListener("mousedown",this);
            auto icon=document_->CreateElement("img");icon->SetClass("outfit-item-icon",true);icon->SetAttribute("src",inventory_item_icon(item));row->AppendChild(std::move(icon));
            if(wear_pending(item.id)){auto spinner=document_->CreateElement("span");spinner->SetClass("wear-pending",true);row->AppendChild(std::move(spinner));}
            auto label=document_->CreateElement("span");label->SetClass("outfit-item-name",true);label->AppendChild(document_->CreateTextNode(item.name));row->AppendChild(std::move(label));
            if(const auto point=attachment_points_.find(item.id);key==100 && point!=attachment_points_.end()) {
                if(const auto where=attachment_point_label(point->second);!where.empty()){auto place=document_->CreateElement("span");place->SetClass("worn-item-point",true);place->AppendChild(document_->CreateTextNode(where));row->AppendChild(std::move(place));}
            }
            list->AppendChild(std::move(row));
        }
        section->AppendChild(std::move(list));body->AppendChild(std::move(section));
    }
}

bool Ui::worn_drag_event(Rml::Event& event)
{
    const auto& type=event.GetType();
    if(type!="dragstart" && type!="drag" && type!="dragend")return false;
    auto* row=event.GetCurrentElement();
    if(!row || (!row->IsClassSet("worn-item") && !row->IsClassSet("collection-item")))return false;
    auto* list=row->GetParentNode();if(!list)return true;
    std::vector<Rml::Element*> others;int original=0;
    for(int i=0;i<list->GetNumChildren();++i){auto* other=list->GetChild(i);if(other==row){original=int(others.size());continue;}others.push_back(other);other->SetClass("drop-before",false);other->SetClass("drop-after",false);}
    // Where the row lands among the others: after every row whose middle is above the pointer.
    const auto mouse_y=event.GetParameter<float>("mouse_y",0.f);int index=0;
    for(auto* other:others){const auto top=other->GetAbsoluteOffset(Rml::BoxArea::Border).y;if(mouse_y>top+other->GetBox().GetSize(Rml::BoxArea::Border).y*.5f)++index;}
    if(type=="dragstart"){row->SetClass("dragging",true);return true;}
    if(type=="drag") {
        if(index!=original && !others.empty()){if(index<int(others.size()))others[index]->SetClass("drop-before",true);else others.back()->SetClass("drop-after",true);}
        return true;
    }
    row->SetClass("dragging",false);
    if(index==original)return true;
    std::vector<std::string> order;for(auto* other:others)order.push_back(other->GetAttribute<Rml::String>("data-id",""));
    order.insert(order.begin()+index,row->GetAttribute<Rml::String>("data-id",""));
    if(row->IsClassSet("collection-item")) {
        std::vector<std::pair<std::string,std::string>> draft;
        for(const auto& id:order)for(const auto& entry:collection_draft_)if(entry.first==id){draft.push_back(entry);break;}
        if(draft.size()==collection_draft_.size())collection_draft_=std::move(draft);
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return true;
    }
    reorder_worn_layers(std::move(order));
    return true;
}

void Ui::reorder_worn_layers(std::vector<std::string> outer_to_inner)
{
    auto model=session_?session_->inventory():std::shared_ptr<session::Inventory>{};
    const auto cof=model?model->current_outfit():std::optional<std::string>{};
    if(!session_ || !model || !cof || model->outfit_busy() || (!outfits_wear_folder_.empty() || wearing_.busy()) || session_state_!=session::State::online || outer_to_inner.size()<2) {
        outfits_message_="Layers cannot be reordered right now";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    // The outfit pipeline reorders the Current Outfit links, then asks the server to rebake.
    const auto now=std::chrono::steady_clock::now();
    worn_pending_order_=outer_to_inner;worn_pending_until_=now+std::chrono::seconds(20);
    outfits_reorder_items_=std::move(outer_to_inner);outfits_reorder_waiting_=false;outfits_reorder_only_=true;outfits_replace_base_=false;
    outfits_wear_queue_.clear();outfits_wear_pending_.reset();outfits_wear_folder_=*cof;outfits_wear_deadline_=now+std::chrono::seconds(45);
    outfits_message_="Reordering layers...";outfits_revision_=UINT64_MAX;outfits_refresh_={};
}

void Ui::render_collections()
{
    auto* panel=kept_element("collections-panel");if(!inventory_model_ || !panel)return;
    auto view=inventory_model_->collections(collection_category_,collection_set_);
    if(!std::any_of(view.categories.begin(),view.categories.end(),[&](const auto& f){return f.id==collection_category_;})) {collection_category_=view.categories.empty()?"":view.categories.front().id;collection_set_.clear();view=inventory_model_->collections(collection_category_,collection_set_);}
    if(!std::any_of(view.sets.begin(),view.sets.end(),[&](const auto& f){return f.id==collection_set_;}))collection_set_.clear();
    auto* categories=static_cast<Rml::ElementFormControlSelect*>(kept_element("collections-categories"));
    std::string listed;for(const auto& category:view.categories)listed+=category.id+'\n'+category.name+'\n';
    if(listed!=collection_categories_shown_){collection_categories_shown_=listed;categories->RemoveAll();if(view.categories.empty())categories->Add("No categories","");for(const auto& category:view.categories)categories->Add(Rml::StringUtilities::EncodeRml(category.name),category.id);}
    if(categories->GetValue()!=collection_category_)categories->SetValue(collection_category_);
    if(view.categories.empty())categories->SetAttribute("disabled","");else categories->RemoveAttribute("disabled");
    auto* rows=kept_element("collections-sets");rows->SetClass("gone",false);
    rows->SetClass("gallery",collection_gallery_);text("collections-gallery",collection_gallery_?"List":"Gallery");
    std::string active;try {auto state=UserPrefs::GetForAccount(inventory_model_->account_id(),"PrismCollectionsState",nlohmann::json::object());if(state.contains("categories") && state["categories"].contains(collection_category_))active=state["categories"][collection_category_].value("set",std::string{});}catch(const nlohmann::json::exception&) {}
    // What each open set shows: its contents (edits waiting included), or while its folder loads again what it last held.
    std::map<std::string,std::optional<std::vector<session::InventoryItem>>> set_contents;
    if(!collection_gallery_)for(const auto& set:view.sets) {
        if(!collection_expanded_.contains(set.id))continue;
        const auto now_view=set.id==collection_set_ ? view : inventory_model_->collections(collection_category_,set.id);
        std::optional<std::vector<session::InventoryItem>> items;
        if(now_view.selected_ready){collection_contents_[set.id]=now_view.items;items=now_view.items;}
        else if(const auto kept=collection_contents_.find(set.id);kept!=collection_contents_.end())items=kept->second;
        set_contents[set.id]=std::move(items);
    }
    std::string key=std::string(collection_gallery_ ? "g" : "l")+'|'+active+'|'+collection_set_+'|';
    for(const auto& set:view.sets) {
        key+=set.id+'/'+set.name+'/'+set.thumbnail+(collection_gallery_ && outfit_photos_ready_.contains(set.thumbnail) ? "*" : "")+'/';
        if(const auto found=set_contents.find(set.id);found!=set_contents.end()){key+='[';if(found->second)for(const auto& item:*found->second)key+=item.id+','+item.name+';';else key+="loading";key+=']';}
        key+='\n';
    }
    if(key==collection_list_key_)update_outfit_rows(rows,"collection-entry");
    else {
    collection_list_key_=key;rows->SetInnerRML("");
    if(collection_gallery_)for(const auto& set:view.sets){auto button=document_->CreateElement("button");button->SetClassNames("flat outfit-card collection-set collection-drop");
        button->SetAttribute("data-set",set.id);for(const char* type:{"dragover","dragout","dragdrop"})button->AddEventListener(type,this);button->SetClass("selected",set.id==collection_set_);button->SetAttribute("data-id",set.id);
        auto image=document_->CreateElement("img");image->SetClass("outfit-photo",true);image->SetAttribute("data-photo",set.thumbnail);image->SetAttribute("src",outfit_photos_ready_.contains(set.thumbnail)?"outfit-photo-"+set.thumbnail+".png":"outfits-default.png");button->AppendChild(std::move(image));auto label=document_->CreateElement("span");label->AppendChild(document_->CreateTextNode(set.name+(set.id==active?" (Active)":"")));button->AppendChild(std::move(label));
        button->AddEventListener("click",this);button->AddEventListener("dblclick",this);button->AddEventListener("mousedown",this);rows->AppendChild(std::move(button));}
    // The list: each set a header, as My Outfits shows outfits, that folds out to what it holds (worn items in bold).
    else for(const auto& set:view.sets) {
        const bool selected=set.id==collection_set_,expanded=collection_expanded_.contains(set.id);
        auto section=document_->CreateElement("div");section->SetClass("outfit-section",true);section->SetClass("selected",selected);section->SetClass("expanded",expanded);
        section->SetClass("collection-drop",true);section->SetAttribute("data-set",set.id);for(const char* type:{"dragover","dragout","dragdrop"})section->AddEventListener(type,this);
        auto header=document_->CreateElement("button");header->SetClassNames("outfit-header collection-set");header->SetAttribute("data-id",set.id);header->SetAttribute("aria-expanded",expanded?"true":"false");
        header->SetClass("worn",set.id==active);if(set.id==active)header->SetAttribute("title","The set this category last wore");
        for(const char* type:{"click","dblclick","mousedown"})header->AddEventListener(type,this);
        auto chevron=document_->CreateElement("img");chevron->SetClass("outfit-chevron",true);chevron->SetAttribute("src",expanded?"inventory-icons/chevron-down.png":"inventory-icons/chevron-right.png");header->AppendChild(std::move(chevron));
        auto icon=document_->CreateElement("img");icon->SetClass("outfit-header-icon",true);icon->SetAttribute("src","inventory-icons/shirt.png");header->AppendChild(std::move(icon));
        auto name=document_->CreateElement("span");name->SetClass("outfit-header-name",true);name->AppendChild(document_->CreateTextNode(set.name));header->AppendChild(std::move(name));
        section->AppendChild(std::move(header));
        if(expanded) {
            auto contents=document_->CreateElement("div");contents->SetClass("outfit-contents",true);
            const auto worn_clothing=inventory_model_->shown_worn_clothing();
            const auto& shown_set=set_contents[set.id];
            if(!shown_set){auto row=document_->CreateElement("div");row->SetClassNames("outfit-item collection-entry");auto label=document_->CreateElement("span");label->SetClass("outfit-item-name",true);label->AppendChild(document_->CreateTextNode("Loading..."));row->AppendChild(std::move(label));contents->AppendChild(std::move(row));}
            else for(const auto& item:*shown_set) {
                // A set holds links: what they point at says what it is and whether it is worn.
                const bool link=item.type=="link" || item.type=="24";const auto target_id=!link ? item.id : item.linked.empty() ? item.asset : item.linked;
                auto target=inventory_model_->clothing(target_id);if(!target)target=inventory_model_->attachment(target_id);
                const auto& shown=target ? *target : item;
                auto row=document_->CreateElement("div");row->SetClassNames("outfit-item collection-entry");row->SetAttribute("title",item.name);
                row->SetAttribute("data-id",shown.id);row->SetAttribute("data-target",shown.id);row->SetAttribute("data-set",set.id);row->AddEventListener("mousedown",this);row->AddEventListener("click",this);
                row->SetClass("selected",set.id==collection_selection_set_ && collection_selection_.contains(shown.id));
                row->SetClass("attached",attached_items_.contains(shown.id) || (worn_clothing && worn_clothing->contains(shown.id)));
                auto picture=document_->CreateElement("img");picture->SetClass("outfit-item-icon",true);picture->SetAttribute("src",inventory_item_icon(shown));row->AppendChild(std::move(picture));
                if(wear_pending(shown.id)){auto spinner=document_->CreateElement("span");spinner->SetClass("wear-pending",true);row->AppendChild(std::move(spinner));}
                auto label=document_->CreateElement("span");label->SetClass("outfit-item-name",true);label->AppendChild(document_->CreateTextNode(item.name));row->AppendChild(std::move(label));
                contents->AppendChild(std::move(row));
            }
            section->AppendChild(std::move(contents));
        }
        rows->AppendChild(std::move(section));
    }
    }
    text("collections-save-set",outfit_editing_?(outfits_tab_==2?"Apply":"Save outfit"):"Save set");
    auto* items=kept_element("collections-items");items->SetInnerRML("");
    if(collection_editing_) {
        // Worn items in bold with "worn" at the right; rows drag into order (worn_drag_event).
        auto worn=attached_items_;worn.insert(worn_clothing_.begin(),worn_clothing_.end());
        for(const auto& [id,name]:collection_draft_) {
            auto row=document_->CreateElement("div");row->SetClass("collection-item",true);row->SetClass("worn",worn.contains(id));row->SetAttribute("data-id",id);row->SetAttribute("title",name);
            row->SetProperty("drag","drag");for(const char* type:{"dragstart","drag","dragend"})row->AddEventListener(type,this);
            auto input=document_->CreateElement("input");input->SetAttribute("type","checkbox");input->SetAttribute("data-id",id);input->SetClass("collection-check",true);if(collection_checked_.contains(id))input->SetAttribute("checked","");input->AddEventListener("change",this);row->AppendChild(std::move(input));
            auto item=inventory_model_->clothing(id);if(!item)item=inventory_model_->attachment(id);
            if(item){auto icon=document_->CreateElement("img");icon->SetClass("collection-item-icon",true);icon->SetAttribute("src",inventory_item_icon(*item));row->AppendChild(std::move(icon));}
            auto label=document_->CreateElement("span");label->SetClass("collection-item-name",true);label->AppendChild(document_->CreateTextNode(name));row->AppendChild(std::move(label));
            if(worn.contains(id)){auto mark=document_->CreateElement("span");mark->SetClass("collection-item-worn",true);mark->AppendChild(document_->CreateTextNode("worn"));row->AppendChild(std::move(mark));}
            items->AppendChild(std::move(row));
        }
    }
    // Edits queue behind each other (Inventory::edit_outfit); only a wear in progress holds them back.
    const bool busy=!outfits_wear_folder_.empty() || wearing_.busy(),wear_busy=busy || inventory_model_->outfit_busy();
    for(const auto* id:{"collections-save-set","collections-add-item","collections-new-category"}){auto* control=kept_element(id);if(busy)control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");}
    for(const auto* id:{"collections-rename-category","collections-delete-category","collections-new-set"}){auto* control=kept_element(id);if(busy || collection_category_.empty())control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");}
    for(const auto* id:{"collections-edit-set","collections-delete-set","collections-photo"}){auto* control=kept_element(id);if(busy || collection_set_.empty())control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");}
    for(const auto* id:{"collections-wear","collections-remove"}){auto* control=kept_element(id);if(wear_busy || collection_set_.empty())control->SetAttribute("disabled","");else control->RemoveAttribute("disabled");}
    if(!view.selected_ready)kept_element("collections-edit-set")->SetAttribute("disabled","");
}

void Ui::place_outfits_menu(Rml::Element* menu,Rml::Event& event)
{
    menu->SetClass("gone",false);context_->Update();
    auto* content=static_cast<UiWindow*>(kept_element("outfits"))->Content();
    const auto origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content->GetBox().GetSize(Rml::BoxArea::Padding),menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    const auto x=std::clamp(float(event.GetParameter<int>("mouse_x",0))-origin.x,0.f,std::max(0.f,size.x-menu_size.x));
    const auto y=std::clamp(float(event.GetParameter<int>("mouse_y",0))-origin.y,0.f,std::max(0.f,size.y-menu_size.y));
    menu->SetProperty("left",std::to_string(x)+"px");menu->SetProperty("top",std::to_string(y)+"px");
}

void Ui::open_outfit_photo_picker(const std::string& folder)
{
    if(!inventory_model_ || folder.empty())return;
    auto& p=outfit_photo_;p={};p.folder=folder;
    std::string thumbnail;
    for(const auto& outfit:inventory_model_->outfits(folder,false).outfits)if(outfit.id==folder){p.name=outfit.name;thumbnail=outfit.thumbnail;}
    if(p.name.empty())for(const auto& set:inventory_model_->collections(collection_category_,collection_set_).sets)if(set.id==folder){p.name=set.name;thumbnail=set.thumbnail;}
    if(auto id=session::parse_uuid(thumbnail))p.was=*id;
    open_texture_picker(picker::Target::outfit_photo);
}

// The picker previews nothing on the outfit: the photo is saved once, when the picker is closed with a texture chosen.
picker::Reply Ui::outfit_photo_picker(picker::Request::Action action,const session::Uuid& texture)
{
    auto& p=outfit_photo_;picker::Reply reply;
    switch(action) {
    case picker::Request::Action::open: reply.current=p.was;reply.subject=p.name.empty()?"Outfit photo":p.name;break;
    case picker::Request::Action::apply: p.picked=texture;break;
    case picker::Request::Action::revert: p.picked.reset();break;
    case picker::Request::Action::close:
        if(p.picked && *p.picked!=p.was && inventory_model_) {
            ao::Edit edit;edit.kind=ao::Edit::outfit_photo;edit.set=p.folder;edit.asset=session::inventory_uuid(*p.picked);
            const auto queued=inventory_model_->edit_outfit(std::move(edit));
            outfits_message_=queued?std::string{}:queued.refusal;
            outfits_revision_=UINT64_MAX;outfits_refresh_={};
        }
        p.picked.reset();break;
    }
    return reply;
}

bool Ui::outfits_extra_event(Rml::Event& event)
{
    auto* current=event.GetCurrentElement();if(!current)return false;
    const auto& id=current->GetId();const auto type=event.GetType();
    const auto refresh=[&]{outfits_revision_=UINT64_MAX;outfits_refresh_={};};
    // Enter saves and Escape cancels in the window's name boxes.
    if(type=="keydown" && (id=="outfits-name" || id=="collections-name" || id=="collections-set-name")) {
        const auto key=event.GetParameter<int>("key_identifier",0);
        if(key!=Rml::Input::KI_RETURN && key!=Rml::Input::KI_ESCAPE)return true;
        const bool enter=key==Rml::Input::KI_RETURN;
        const char* target=id=="outfits-name"?(enter?"outfits-save-confirm":"outfits-save-cancel"):
            id=="collections-name"?(enter?"collections-name-save":"collections-name-cancel"):(enter?"collections-save-set":"collections-cancel-set");
        event.StopPropagation();
        if(auto* button=kept_element(target);!button->HasAttribute("disabled"))button->Click();
        return true;
    }
    if(id=="collections-editor" && type=="windowclose"){collection_editing_=false;outfit_editing_=false;refresh();return true;}
    // Double-click an outfit to wear it.
    if(type=="dblclick" && current->IsClassSet("outfit-choice") && event.GetParameter<int>("button",0)==0) {
        outfits_selected_=current->GetAttribute<Rml::String>("data-id","");wear_outfit();return true;
    }
    // Collection sets: double-click adds the set to what is worn; right-click opens the set's menu.
    if(current->IsClassSet("collection-set") && (type=="dblclick" || type=="mousedown")) {
        const bool left=event.GetParameter<int>("button",0)==0;
        if(type=="mousedown" && left)return true;
        if(type=="dblclick" && !left)return true;
        collection_set_=current->GetAttribute<Rml::String>("data-id","");refresh();
        if(type=="dblclick"){wear_outfit(true,false);return true;}
        if(!inventory_model_)return true;
        const bool busy=!outfits_wear_folder_.empty() || wearing_.busy(),wear_busy=busy || inventory_model_->outfit_busy();
        const bool ready=inventory_model_->collections(collection_category_,collection_set_).selected_ready;
        auto* menu=kept_element("collection-set-menu");Rml::ElementList buttons;menu->GetElementsByClassName(buttons,"collection-set-action");
        for(auto* button:buttons) {
            const auto target=button->GetAttribute<Rml::String>("data-target","");
            const bool disabled=(target=="collections-wear" || target=="collections-remove" ? wear_busy : busy) || (target=="collections-edit-set" && !ready);
            if(disabled)button->SetAttribute("disabled","");else button->RemoveAttribute("disabled");
        }
        kept_element("outfit-item-menu")->SetClass("gone",true);kept_element("outfit-header-menu")->SetClass("gone",true);
        place_outfits_menu(menu,event);hold_menu("collection-set-menu",event);return true;
    }
    // Inventory dragged onto a collection set (its section in the list, its card) or the set editor's list: added to it.
    if((type=="dragover" || type=="dragout" || type=="dragdrop") && (current->IsClassSet("collection-drop") || id=="collections-items")) {
        if(inventory_drag_.empty() || !inventory_model_)return true;
        auto* ghost=inventory_drag_ghost();
        if(type=="dragover"){current->SetClass("drop-hover",true);ghost->SetClass("can-drop",true);ghost->SetClass("no-drop",false);return true;}
        if(type=="dragout"){if(event.GetTargetElement()==current){current->SetClass("drop-hover",false);ghost->SetClass("can-drop",false);}return true;}
        current->SetClass("drop-hover",false);
        // What can go in a set: clothing, body parts and objects; a folder brings its own.
        std::vector<std::pair<std::string,std::string>> adding;std::set<std::string> seen;
        const auto take=[&](const session::InventoryItem& item){if(seen.insert(item.id).second)adding.emplace_back(item.id,item.name);};
        for(const auto& dragged:inventory_drag_) {
            auto item=inventory_model_->clothing(dragged);if(!item)item=inventory_model_->attachment(dragged);
            if(item){take(*item);continue;}
            if(const auto folder=inventory_model_->outfit_wear_snapshot(dragged,true))for(const auto& inside:folder->desired)take(inside);
        }
        clear_inventory_drag();event.StopPropagation();
        if(adding.empty()){outfits_message_="Only clothing, body parts and objects go in a set";refresh();return true;}
        if(id=="collections-items") {
            for(const auto& [item,name]:adding){if(std::none_of(collection_draft_.begin(),collection_draft_.end(),[&](const auto& e){return e.first==item;}))collection_draft_.emplace_back(item,name);collection_checked_.insert(item);}
            refresh();return true;
        }
        const auto set=current->GetAttribute<Rml::String>("data-set","");
        const auto view=inventory_model_->collections(collection_category_,set);
        if(!view.selected_ready){outfits_message_="That set is still loading; try again in a moment";refresh();return true;}
        ao::Edit edit;edit.kind=ao::Edit::collection_save_set;edit.item=collection_category_;edit.set=set;
        for(const auto& s:view.sets)if(s.id==set)edit.name=s.name;
        std::set<std::string> kept;
        for(const auto& entry:view.items) {
            const bool link=entry.type=="link" || entry.type=="24";
            const auto target=!link ? entry.id : entry.linked.empty() ? entry.asset : entry.linked;
            if(kept.insert(target).second)edit.items.push_back(target);
        }
        const auto before=edit.items.size();
        for(const auto& [item,name]:adding)if(kept.insert(item).second)edit.items.push_back(item);
        if(edit.items.size()==before){outfits_message_="Those are already in the set";refresh();return true;}
        if(const auto queued=inventory_model_->edit_outfit(std::move(edit));!queued)outfits_message_=queued.refusal;
        else {collection_expanded_.insert(set);outfits_message_.clear();}
        refresh();return true;
    }
    // An item in an open collection set: wear it or take it off, find it in the inventory, or take it out of the set.
    // Items in an open collection set are selected as anywhere else: a click selects one, Ctrl adds or removes one, Shift selects
    // the rows from the last click (within one set). The menu then acts on everything selected.
    const auto show_collection_selection=[&] {
        Rml::ElementList rows;kept_element("collections-sets")->GetElementsByClassName(rows,"collection-entry");
        for(auto* row:rows)row->SetClass("selected",row->GetAttribute<Rml::String>("data-set","")==collection_selection_set_ &&
                                                     collection_selection_.contains(row->GetAttribute<Rml::String>("data-id","")));
    };
    if(current->IsClassSet("collection-entry") && type=="click") {
        if(event.GetParameter<int>("button",0)!=0)return true;
        const auto item=current->GetAttribute<Rml::String>("data-id",""),set=current->GetAttribute<Rml::String>("data-set","");
        if(item.empty())return true;
        if(set!=collection_selection_set_){collection_selection_.clear();collection_selection_set_=set;collection_selection_anchor_.clear();}
        const bool control=event.GetParameter<int>("ctrl_key",0),shift=event.GetParameter<int>("shift_key",0);
        std::vector<std::string> order;
        {Rml::ElementList rows;kept_element("collections-sets")->GetElementsByClassName(rows,"collection-entry");
         for(auto* row:rows)if(row->GetAttribute<Rml::String>("data-set","")==set && row->HasAttribute("data-id"))order.push_back(row->GetAttribute<Rml::String>("data-id",""));}
        const auto from=std::find(order.begin(),order.end(),collection_selection_anchor_),to=std::find(order.begin(),order.end(),item);
        if(shift && from!=order.end() && to!=order.end()) {
            if(!control)collection_selection_.clear();
            collection_selection_.insert(std::min(from,to),std::max(from,to)+1);
        } else {
            if(control){if(!collection_selection_.erase(item))collection_selection_.insert(item);}
            else collection_selection_={item};
            collection_selection_anchor_=item;
        }
        show_collection_selection();kept_element("collection-item-menu")->SetClass("gone",true);
        event.StopPropagation();return true;
    }
    if(current->IsClassSet("collection-entry") && type=="mousedown") {
        if(event.GetParameter<int>("button",0)!=1 || !inventory_model_)return true;
        const auto item=current->GetAttribute<Rml::String>("data-id",""),set=current->GetAttribute<Rml::String>("data-set","");
        if(item.empty())return true;
        // A right press outside the selection selects only what it pressed.
        if(set!=collection_selection_set_ || !collection_selection_.contains(item)){collection_selection_set_=set;collection_selection_={item};collection_selection_anchor_=item;show_collection_selection();}
        collection_menu_item_=item;collection_menu_set_=set;
        bool any_worn=false,any_unworn=false,wear=false,take_off=false;
        for(const auto& selected:collection_selection_) {
            const bool worn=attached_items_.contains(selected) || clothing_worn(selected);
            const auto clothing=inventory_model_->clothing(selected);
            const bool bodypart=clothing && (clothing->type=="bodypart" || clothing->type=="13");
            if(worn && !bodypart){any_worn=true;take_off|=may_take_off(selected);}
            if(!worn){any_unworn=true;wear|=may_wear(selected);}
        }
        const bool several=collection_selection_.size()>1;
        kept_element("ci-wear")->SetClass("gone",!any_unworn);kept_element("ci-remove")->SetClass("gone",!any_worn);
        for(const auto& [name,enabled]:{std::pair{"ci-wear",wear},std::pair{"ci-remove",take_off}})
            if(auto* button=kept_element(name);enabled)button->RemoveAttribute("disabled");else button->SetAttribute("disabled","");
        kept_element("ci-find")->SetClass("gone",several || !inventory_model_->resolve_item(item));
        text(kept_element("ci-unset"),several ? "Remove Selected" : "Remove from Set");
        for(const char* other:{"outfit-item-menu","outfit-header-menu","collection-set-menu"})kept_element(other)->SetClass("gone",true);
        auto* menu=kept_element("collection-item-menu");place_outfits_menu(menu,event);hold_menu("collection-item-menu",event);
        event.StopPropagation();return true;
    }
    if((id=="ci-wear" || id=="ci-remove" || id=="ci-find" || id=="ci-unset") && type=="click") {
        if(current->HasAttribute("disabled"))return true;
        kept_element("collection-item-menu")->SetClass("gone",true);
        const auto set=collection_menu_set_;
        const std::vector<std::string> selected(collection_selection_.begin(),collection_selection_.end());
        if(selected.empty())return true;
        if(id=="ci-wear" || id=="ci-remove") {
            std::vector<std::string> items;
            for(const auto& item:selected)if((attached_items_.contains(item) || clothing_worn(item))==(id=="ci-remove"))items.push_back(item);
            const bool done=session_ && session_state_==session::State::online && (id=="ci-wear" ? wearing_.wear(items) : wearing_.take_off(items));
            if(!done)outfits_message_=id=="ci-wear" ? "That can't be worn right now" : "That can't be taken off right now";
        }
        else if(id=="ci-find"){auto* find=kept_element("outfit-item-find-original");find->SetAttribute("data-id",selected.front());find->Click();}
        else if(inventory_model_) {
            // The set saved again without them (its links are rewritten, as the set editor saves a set).
            const auto view=inventory_model_->collections(collection_category_,set);
            ao::Edit edit;edit.kind=ao::Edit::collection_save_set;edit.item=collection_category_;edit.set=set;
            for(const auto& s:view.sets)if(s.id==set)edit.name=s.name;
            for(const auto& entry:view.items) {
                const bool link=entry.type=="link" || entry.type=="24";
                const auto target=!link ? entry.id : entry.linked.empty() ? entry.asset : entry.linked;
                if(!collection_selection_.contains(target))edit.items.push_back(target);
            }
            if(!view.selected_ready)outfits_message_="That set is still loading; try again in a moment";
            else if(const auto queued=inventory_model_->edit_outfit(std::move(edit));!queued)outfits_message_=queued.refusal;
            else {collection_selection_.clear();outfits_message_.clear();}
        }
        refresh();return true;
    }
    if(current->IsClassSet("collection-set-action")) {
        kept_element("collection-set-menu")->SetClass("gone",true);
        if(!current->HasAttribute("disabled"))kept_element(current->GetAttribute<Rml::String>("data-target",""))->Click();
        return true;
    }
    // Photos come from the texture picker.
    if(id=="collections-photo" && type=="click") {if(!collection_set_.empty())open_outfit_photo_picker(collection_set_);return true;}
    if(current->IsClassSet("outfit-header-action") && current->GetAttribute<Rml::String>("data-action","")=="outfits-photo") {
        if(!update_outfit_header_menu() || current->HasAttribute("disabled"))return true;
        kept_element("outfit-header-menu")->SetClass("gone",true);open_outfit_photo_picker(outfits_selected_);return true;
    }
    // Deleting asks first.
    if((id=="collections-delete-category" || id=="collections-delete-set") && type=="click" && !outfits_delete_confirmed_ && inventory_model_) {
        const auto view=inventory_model_->collections(collection_category_,collection_set_);
        const bool set=id=="collections-delete-set";std::string name;
        for(const auto& folder:set?view.sets:view.categories)if(folder.id==(set?collection_set_:collection_category_))name=folder.name;
        if(name.empty())return true;
        confirm_action(set?"Delete set":"Delete category",set?"Move the set \""+name+"\" to Trash?":"Move the category \""+name+"\" and every set in it to Trash?","Delete",
            [this,target=std::string(id)]{outfits_delete_confirmed_=true;kept_element(target)->Click();outfits_delete_confirmed_=false;});
        return true;
    }
    const bool manage_delete=(id=="outfits-manage" && type=="change" && static_cast<Rml::ElementFormControlSelect*>(current)->GetValue()=="delete") ||
        (current->IsClassSet("outfit-header-action") && current->GetAttribute<Rml::String>("data-manage","")=="delete");
    if(manage_delete) {
        if(id=="outfits-manage")static_cast<Rml::ElementFormControlSelect*>(current)->SetValue("");
        else if(!update_outfit_header_menu() || current->HasAttribute("disabled"))return true;
        kept_element("outfit-header-menu")->SetClass("gone",true);
        if(!inventory_model_ || outfits_selected_.empty())return true;
        std::string name;for(const auto& outfit:inventory_model_->outfits(outfits_selected_,false).outfits)if(outfit.id==outfits_selected_)name=outfit.name;
        confirm_action("Move outfit to Trash","Move the outfit \""+name+"\" to Trash?","Move to Trash",[this,target=outfits_selected_] {
            if(!inventory_model_ || !outfits_wear_folder_.empty() || wearing_.busy()){outfits_message_="Wait for the outfit change to finish";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
            ao::Edit edit;edit.kind=ao::Edit::outfit_delete;edit.set=target;
            if(const auto queued=inventory_model_->edit_outfit(std::move(edit));!queued)outfits_message_=queued.refusal;
            else {if(outfits_selected_==target)outfits_selected_.clear();outfits_message_.clear();kept_element("outfits-save-row")->SetClass("gone",true);}
            outfits_revision_=UINT64_MAX;outfits_refresh_={};
        });
        return true;
    }
    return false;
}

// Worn (bold) and on its way (the pending mark) for every row of `row_class` in `list` that names its item in data-target.
void Ui::update_outfit_rows(Rml::Element* list,const char* row_class)
{
    if(!list)return;
    Rml::ElementList rows;list->GetElementsByClassName(rows,row_class);
    for(auto* row:rows) {
        const auto target=row->GetAttribute<Rml::String>("data-target","");if(target.empty())continue;
        // Shown as worn from what was last seen loaded: the Current Outfit is fetched again after every change.
        row->SetClass("attached",attached_items_.contains(target) || worn_clothing_.contains(target));
        const bool pending=wear_pending(target);
        Rml::Element* mark=nullptr;for(int i=0;i<row->GetNumChildren();++i)if(row->GetChild(i)->IsClassSet("wear-pending"))mark=row->GetChild(i);
        if(pending && !mark){auto spinner=document_->CreateElement("span");spinner->SetClass("wear-pending",true);row->InsertBefore(std::move(spinner),row->GetNumChildren()>1 ? row->GetChild(1) : nullptr);}
        else if(!pending && mark)row->RemoveChild(mark);
    }
}

bool Ui::update_outfit_header_menu()
{
    if(!inventory_model_)return false;
    const auto view=inventory_model_->outfits(outfits_selected_,false);
    const auto folder=std::find_if(view.outfits.begin(),view.outfits.end(),[&](const auto& item){return item.id==outfits_selected_;});
    if(folder==view.outfits.end())return false;
    const auto snapshot=inventory_model_->outfit_wear_snapshot(outfits_selected_);
    const auto clothing=inventory_model_->worn_clothing();auto worn=attached_items_;if(clothing)worn.insert(clothing->begin(),clothing->end());
    const bool ready=snapshot && clothing && attachments_ready_;
    bool missing=false,removable=false,may_add=false,may_remove=false;
    if(ready)for(const auto& item:snapshot->desired) {
        if(!worn.contains(item.id)) {missing=true;may_add=may_add || may_wear(item.id,0,false);}
        else if(item.type!="bodypart" && item.type!="13") {removable=true;may_remove=may_remove || may_take_off(item.id);}
    }
    const bool busy=!outfits_wear_folder_.empty() || wearing_.busy(),wear_busy=busy || inventory_model_->outfit_busy();
    Rml::ElementList buttons;kept_element("outfit-header-menu")->GetElementsByClassName(buttons,"outfit-header-action");
    for(auto* button:buttons) {
        const auto action=button->GetAttribute<Rml::String>("data-action","");bool visible=true;
        bool enabled=!(action=="outfits-wear" || action=="outfits-add" || action=="outfits-remove" ? wear_busy : busy);
        if(action=="outfits-wear")enabled&=ready && !snapshot->desired.empty();
        else if(action=="outfits-add"){visible=missing;enabled&=may_add;}
        else if(action=="outfits-remove"){visible=removable;enabled&=may_remove;}
        else if(action=="outfits-edit")enabled&=view.selected_ready;
        else if(action=="outfits-clear-photo")visible=!folder->thumbnail.empty();
        else if(action=="outfits-save-changes")enabled&=ready;
        else if(action=="outfits-inventory")enabled=true;
        button->SetClass("gone",!visible);
        if(enabled)button->RemoveAttribute("disabled");else button->SetAttribute("disabled","");
    }
    return true;
}

void Ui::outfit_header_context(Rml::Event& event)
{
    auto* menu=kept_element("outfit-header-menu");menu->SetClass("gone",true);
    if(!update_outfit_header_menu())return;
    menu->SetClass("gone",false);context_->Update();
    auto* content=static_cast<UiWindow*>(kept_element("outfits"))->Content();
    const auto origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content->GetBox().GetSize(Rml::BoxArea::Padding),menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    const auto x=std::clamp(float(event.GetParameter<int>("mouse_x",0))-origin.x,0.f,std::max(0.f,size.x-menu_size.x));
    const auto y=std::clamp(float(event.GetParameter<int>("mouse_y",0))-origin.y,0.f,std::max(0.f,size.y-menu_size.y));
    menu->SetProperty("left",std::to_string(x)+"px");menu->SetProperty("top",std::to_string(y)+"px");
}

std::vector<session::InventoryItem> Ui::outfit_item_targets(bool remove) const
{
    std::vector<session::InventoryItem> result;
    if(!inventory_model_)return result;
    const auto worn_clothing=inventory_model_->worn_clothing();std::set<std::string> seen;
    for(const auto& source:inventory_model_->outfits(outfits_selected_,outfits_tab_==2).items) {
        if(!outfit_item_selection_.contains(source.id))continue;
        auto item=inventory_model_->clothing(source.id);const bool clothing=bool(item);
        if(!item)item=inventory_model_->attachment(source.id);
        if(!item || (clothing?!worn_clothing.has_value():!attachments_ready_) || !seen.insert(item->id).second)continue;
        const bool worn=clothing?worn_clothing->contains(item->id):attached_items_.contains(item->id);
        if(worn!=remove || (remove && (item->type=="bodypart" || item->type=="13")))continue;
        result.push_back(std::move(*item));
    }
    return result;
}

bool Ui::update_outfit_item_menu()
{
    auto* find=kept_element("outfit-item-find-original");
    const auto original=inventory_model_ ? inventory_model_->resolve_item(find->GetAttribute<Rml::String>("data-id","")) : std::nullopt;
    bool available=original && !original->parent.empty();
    find->SetClass("gone",!available);
    const auto attachment=original && inventory_model_ ? inventory_model_->attachment(original->id) : std::nullopt;
    const bool editable=worn_wearable_editor(find->GetAttribute<Rml::String>("data-id","")).has_value() ||
        (attachment && attachments_ready_ && edit_worn_ && attached_items_.contains(attachment->id));
    kept_element("outfit-item-edit")->SetClass("gone",!editable);available|=editable;
    const bool busy=!session_ || !inventory_model_ || inventory_model_->outfit_busy() || (!outfits_wear_folder_.empty() || wearing_.busy());
    for(const auto& [id,remove]:{std::pair{"outfit-items-add",false},std::pair{"outfit-items-remove",true}}) {
        const auto targets=outfit_item_targets(remove);const bool has_items=!targets.empty();available|=has_items;
        auto* button=kept_element(id);button->SetClass("gone",!has_items);
        const bool allowed=std::any_of(targets.begin(),targets.end(),[&](const auto& item){return remove ? may_take_off(item.id) : may_wear(item.id);});
        if(busy || !allowed)button->SetAttribute("disabled","");else button->RemoveAttribute("disabled");
    }
    return available;
}

void Ui::outfit_item_context(Rml::Event& event)
{
    auto* menu=kept_element("outfit-item-menu");menu->SetClass("gone",true);
    kept_element("outfit-item-find-original")->SetAttribute("data-id",event.GetCurrentElement()->GetAttribute<Rml::String>("data-id",""));
    if(!update_outfit_item_menu())return;
    menu->SetClass("gone",false);
    context_->Update();
    auto* content=static_cast<UiWindow*>(kept_element("outfits"))->Content();
    const auto origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content->GetBox().GetSize(Rml::BoxArea::Padding);
    const auto menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    const auto x=std::clamp(float(event.GetParameter<int>("mouse_x",0))-origin.x,0.f,std::max(0.f,size.x-menu_size.x));
    const auto y=std::clamp(float(event.GetParameter<int>("mouse_y",0))-origin.y,0.f,std::max(0.f,size.y-menu_size.y));
    menu->SetProperty("left",std::to_string(x)+"px");menu->SetProperty("top",std::to_string(y)+"px");
    hold_menu("outfit-item-menu",event);
}

void Ui::inventory_context(const std::string& id,bool folder,bool content,Rml::Event& event)
{
    auto* menu=kept_element("inventory-item-menu"); menu->SetClass("gone",true);
    open_inventory_submenu(nullptr);
    if (!inventory_model_ || !session_) return;
    const auto item=folder?std::optional<session::InventoryItem>{}:inventory_model_->attachment(id);
    const auto clothing=folder?std::optional<session::InventoryItem>{}:inventory_model_->clothing(id);
    const bool can_clothing=clothing && clothing_ready_;
    const auto outfit=folder?inventory_model_->outfit(id):std::optional<std::vector<session::InventoryItem>>{};
    const bool has_outfit=attachments_ready_ && outfit && !outfit->empty();
    const bool worn=has_outfit && std::any_of(outfit->begin(),outfit->end(),[&](const auto& i){return attached_items_.contains(i.id);});
    kept_element("inventory-attachment-action")->SetClass("gone",(!item || !attachments_ready_) && !can_clothing);
    // A worn attachment can be opened in build mode from here, where it is hard to click on in the world; the worn
    // shape and physics open their editors, which edit what is worn.
    // Wearables offer Edit always, greyed out until worn, as the reference viewer does: the editor works on the worn layer.
    const bool wearable=clothing && (clothing->flags&255)<=16,worn_wearable=worn_wearable_editor(id).has_value();
    auto* edit_entry=kept_element("inventory-menu-edit");
    edit_entry->SetClass("gone",!wearable && !worn_wearable && (!item || !attachments_ready_ || !edit_worn_ || !attached_items_.contains(item->id)));
    if(wearable && !worn_wearable)edit_entry->SetAttribute("disabled","");else edit_entry->RemoveAttribute("disabled");
    kept_element("inventory-replace-outfit")->SetClass("gone",!has_outfit);
    kept_element("inventory-add-outfit")->SetClass("gone",!has_outfit);
    kept_element("inventory-remove-outfit")->SetClass("gone",!worn);
    {
        // Greyed when nothing in the folder may be changed; what may not be is left out when it is done.
        const auto set=[&](const char* name,bool enabled){auto* button=kept_element(name);if(enabled)button->RemoveAttribute("disabled");else button->SetAttribute("disabled","");};
        const bool wear=has_outfit && std::any_of(outfit->begin(),outfit->end(),[&](const auto& i){return may_wear(i.id,0,false);});
        set("inventory-replace-outfit",wear);set("inventory-add-outfit",wear);
        set("inventory-remove-outfit",worn && std::any_of(outfit->begin(),outfit->end(),[&](const auto& i){return attached_items_.contains(i.id) && may_take_off(i.id);}));
    }
    auto* source=event.GetCurrentElement();
    auto* source_row=source->IsClassSet("inventory-row")?source:(source->IsClassSet("inventory-folder") || source->IsClassSet("inventory-expander"))?source->GetParentNode():nullptr;
    inventory_context_pane_=source_row?source_row->GetParentNode()->GetId():Rml::String{};
    inventory_context_row_=source_row?source_row->GetAttribute<Rml::String>("data-id",""):Rml::String{};
    const auto raw_type=folder?std::string{}:event.GetCurrentElement()->GetAttribute<Rml::String>("data-type","");
    const auto resolved=folder?std::optional<session::InventoryItem>{}:inventory_model_->resolve_item(id);
    const auto type=resolved?resolved->type:raw_type;
    const auto is=[&](std::initializer_list<const char*> names){return std::any_of(names.begin(),names.end(),[&](const char* name){return type==name;});};
    const auto trash=folder?inventory_model_->folder_for_asset(14):std::nullopt;
    const auto show=[&](const char* element,bool visible){kept_element(element)->SetClass("gone",!visible);};
    // Open only where it opens a window: landmarks, textures and snapshots, animations, scripts. (Double-click still wears objects.)
    // Settings items (skies, water, days): shown for me, or on the parcel or region where the agent may change them; not from the Trash.
    const bool settings_item=!folder && resolved && is({"settings","56"}) && environment_control_ && !inventory_model_->in_trash(id) && !inventory_model_->in_trash(resolved->id);
    show("inventory-menu-open",settings_item || (!folder && is({"landmark","3","texture","0","animation","animatn","20","lsltext","10"})));
    show("inventory-menu-env-use",settings_item && session_state_==session::State::online);
    show("inventory-menu-env-apply-parcel",settings_item && environment_control_->can_change_parcel());
    show("inventory-menu-env-apply-region",settings_item && environment_control_->can_change_region());
    show("inventory-menu-teleport",!folder && is({"landmark","3"}));
    // Play: a sound to you alone, an animation previewed on you alone (the Animation window), a gesture as its keys would.
    const bool online=session_state_==session::State::online;
    show("inventory-menu-play",!folder && resolved && !resolved->asset.empty() && (is({"sound","1"}) && asset_sound_ || is({"animatn","20"}) && animation_preview_ ||
                                                                                 is({"gesture","21"}) && gesture_chat_.play && online));
    // Gestures are switched on and off on the item a link names, as the reference viewer.
    const bool gesture_item=!folder && resolved && is({"gesture","21"}) && gesture_chat_.set_active && session_state_==session::State::online;
    show("inventory-menu-gesture",gesture_item);
    if (gesture_item) text("inventory-menu-gesture",gesture_chat_.active && gesture_chat_.active(resolved->id)?"Deactivate":"Activate");
    show("inventory-add-new",folder);
    show("inventory-menu-upload",folder && online && inventory_model_->can_create(id));
    show("inventory-menu-find-original",raw_type=="link" || raw_type=="24" || raw_type=="link_f" || raw_type=="25");
    show("inventory-menu-empty-trash",trash && session::inventory_uuid(*trash)==id);
    show("inventory-menu-delete",!(trash && session::inventory_uuid(*trash)==id));
    inventory_context_item_=id; inventory_context_folder_=folder;
    inventory_paste_target_=folder?id:event.GetCurrentElement()->GetAttribute<Rml::String>("data-parent","");
    // As a file explorer: right-clicking a row outside the selection selects that row alone; one inside it keeps the
    // selection (the menu acts on all of it); empty space in the contents clears it (the menu acts on the folder shown).
    if (content && source_row) {
        if (const auto key=std::string(folder?"f:":"i:")+id;!inventory_selection_.contains(key)) {inventory_selection_={key};inventory_contents_active_=true;}
    } else if (content) inventory_selection_.clear();
    const auto targets=inventory_context_targets();
    const auto enable=[&](const char* element,bool enabled){auto* button=kept_element(element);if (enabled) button->RemoveAttribute("disabled"); else button->SetAttribute("disabled","");};
    const auto favorite=inventory_model_->favorite_state(targets);
    text("inventory-menu-favorite",favorite.value_or(false)?"Remove from Favorites":"Add to Favorites");
    {
        // Attach to: objects not worn yet, at a point of the avatar or the HUD.
        const auto attach=inventory_attachment_targets();
        const bool attachable=!folder && is({"object","6"}) && online && attachments_ready_ && !attach.items.empty() && !attach.detach;
        show("inventory-menu-attach-to",attachable);show("inventory-menu-attach-hud",attachable);
        show("inventory-menu-share",online && !targets.empty());
        show("inventory-menu-copy-uuid",!targets.empty());
        // The asset id only of what you may copy, change and give away, as the reference viewer.
        constexpr std::uint32_t full=0x8000|0x4000|0x2000;
        const bool assets=!targets.empty() && std::all_of(targets.begin(),targets.end(),[&](const auto& target) {
            const auto item=inventory_model_->resolve_item(target);
            return item && !item->asset.empty() && item->asset!=session::inventory_uuid(session::Uuid{}) && (item->owner_mask&full)==full;
        });
        show("inventory-menu-copy-asset",assets);
    }
    {compare::Kind compared;std::string why;kept_element("inventory-menu-compare")->SetClass("gone",!(composites_ && clothing_ready_ && !compare_selection(compared,why).empty()));}
    enable("inventory-menu-favorite",favorite.has_value());
    const bool create=folder && inventory_model_->can_create(id);
    {Rml::ElementList options;kept_element("inventory-new-menu")->GetElementsByTagName(options,"button");
     for (auto* option:options) if (create) option->RemoveAttribute("disabled"); else option->SetAttribute("disabled","");}
    const bool editable=std::all_of(targets.begin(),targets.end(),[&](const auto& target){return inventory_model_->can_rename(target);});
    const bool trashed=std::all_of(targets.begin(),targets.end(),[&](const auto& target){return inventory_model_->in_trash(target);});
    const auto trash_id=inventory_model_->trash_folder();
    enable("inventory-menu-cut",editable);
    enable("inventory-menu-copy",inventory_model_->copyable(targets,inventory_model_->root_id())>0);
    enable("inventory-menu-paste",!inventory_clipboard_.empty() && (inventory_clipboard_cut_?inventory_model_->can_move(inventory_clipboard_,inventory_paste_target_):
                                                                   inventory_model_->copyable(inventory_clipboard_,inventory_paste_target_)>0));
    enable("inventory-menu-paste-link",!inventory_clipboard_.empty() && inventory_model_->can_link(inventory_clipboard_,inventory_paste_target_));
    enable("inventory-menu-rename",targets.size()==1 && editable);
    enable("inventory-menu-properties",targets.size()==1);
    // Delete moves to Trash; inside Trash it deletes permanently after confirmation.
    text("inventory-menu-delete",trashed?"Delete Permanently":"Delete");
    enable("inventory-menu-delete",trashed || (trash_id && inventory_model_->can_move(targets,*trash_id)));
    enable("inventory-menu-empty-trash",true);
    show("inventory-menu-restore",trashed);
    show("inventory-menu-empty-lost",folder && inventory_model_->folder_type(id)==16);
    const auto held=folder && inventory_model_->folder_type(id)==16 ? inventory_model_->children(id) : std::nullopt;
    enable("inventory-menu-empty-lost",trash_id && (!held || !held->empty()));
    show("inventory-menu-duplicate",!trashed && std::any_of(targets.begin(),targets.end(),[&](const auto& target) {
        const auto parent=inventory_model_->parent_of(target);return parent && inventory_model_->copyable({target},*parent)>0;
    }));
    show("inventory-menu-group",inventory_model_->can_group(targets));
    show("inventory-menu-ungroup",folder && targets.size()==1 && inventory_model_->can_ungroup(id));
    show("inventory-menu-to-inventory",std::all_of(targets.begin(),targets.end(),[&](const auto& target){return inventory_model_->under(target,session::received_items_type);}) &&
                                       inventory_model_->can_move(targets,inventory_model_->root_id()));
    if (clothing) text("inventory-attachment-action",(clothing->type=="bodypart" || clothing->type=="13")?"Wear":(worn_clothing_.contains(clothing->id)?"Take Off":"Wear"));
    else {
        // The option acts on every selected attachment, so it also shows when the right-clicked entry is not one itself.
        const auto attach=inventory_attachment_targets();
        kept_element("inventory-attachment-action")->SetClass("gone",attach.items.empty() || !attachments_ready_);
        if (!attach.items.empty()) text("inventory-attachment-action",attach.detach?"Detach":"Attach");
        enable("inventory-attachment-action",std::any_of(attach.items.begin(),attach.items.end(),[&](const auto& one){return attach.detach ? may_take_off(one.id) : may_wear(one.id);}));
        for (const char* points:{"inventory-attach-menu","inventory-hud-menu"}) {
            Rml::ElementList options;kept_element(points)->GetElementsByTagName(options,"button");
            for (auto* option:options) if (option->HasAttribute("data-point")) {
                const auto point=std::uint8_t(std::clamp(option->GetAttribute<int>("data-point",0),1,55));
                const bool open=attach.detach || std::any_of(attach.items.begin(),attach.items.end(),[&](const auto& one){return may_wear(one.id,point);});
                if (open) option->RemoveAttribute("disabled"); else option->SetAttribute("disabled","");
                option->SetClass("unavailable",!open);
            }
        }
    }
    if (clothing) enable("inventory-attachment-action",worn_clothing_.contains(clothing->id) && clothing->type!="bodypart" && clothing->type!="13" ? may_take_off(clothing->id) : may_wear(clothing->id));
    {
        // Show original: a link, or anything listed in Favorites or Worn, reveals the real entry in All.
        const bool listed=inventory_tab_==InventoryTab::favorites || inventory_tab_==InventoryTab::worn;
        const auto original=folder?std::optional<session::InventoryItem>{}:inventory_model_->resolve_item(id);
        const bool link=raw_type=="link" || raw_type=="24" || raw_type=="link_f" || raw_type=="25";
        show("inventory-menu-find-original",(listed || link) && (folder?inventory_tab_==InventoryTab::favorites:original.has_value() && !original->parent.empty()));
        enable("inventory-menu-find-original",true);
    }
    // Options that cannot run are left out instead of greyed; Add new goes with its submenu.
    show("inventory-add-new",create);
    Rml::ElementList options; menu->GetElementsByTagName(options,"button");
    for (auto* option:options) option->SetClass("unavailable",option->HasAttribute("disabled"));
    layout_menu_groups(menu);
    menu->SetClass("gone",false);
    context_->Update();
    auto* content_element=static_cast<UiWindow*>(kept_element("inventory"))->Content();
    const auto origin=content_element->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content_element->GetBox().GetSize(Rml::BoxArea::Padding);
    const auto menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    // The Add new submenu finds its own room (open_inventory_submenu).
    const float x=std::clamp(float(event.GetParameter<int>("mouse_x",0))-origin.x+2.f,0.f,std::max(0.f,size.x-menu_size.x));
    const float y=std::clamp(float(event.GetParameter<int>("mouse_y",0))-origin.y+2.f,0.f,std::max(0.f,size.y-menu_size.y));
    menu->SetProperty("left",std::to_string(x)+"px");menu->SetProperty("top",std::to_string(y)+"px");
    hold_menu("inventory-item-menu",event);
    if (!folder) {inventory_revision_=UINT64_MAX;inventory_refresh_={};}
}

const char* Ui::inventory_icon(const session::InventoryItem& item) {return inventory_item_icon(item);}
const char* Ui::inventory_icon(std::int64_t folder_type) {return inventory_folder_icon(folder_type,false);}
std::size_t Ui::inventory_list_lead() const {auto* up=kept_element("inventory-list-up");return up && !up->IsClassSet("gone") ? 1 : 0;}

void Ui::open_inventory_edit(std::string mode,std::set<std::string> targets)
{
    close_inventory_edit();
    inventory_edit_mode_=std::move(mode); inventory_edit_targets_=std::move(targets);
    if (inventory_edit_mode_=="rename") {
        // The name is edited in place: the field takes the label's spot in the row the menu was opened on.
        const auto target=inventory_edit_targets_.empty()?std::string{}:*inventory_edit_targets_.begin();
        const auto find=[&](const Rml::String& pane,const Rml::String& row_id)->Rml::Element* {
            auto* rows=kept_element(pane);
            for (int i=0;rows && i<rows->GetNumChildren();++i) {
                auto* row=rows->GetChild(i);
                if (!row_id.empty() && row->GetAttribute<Rml::String>("data-id","")!=row_id) continue;
                if (row->IsClassSet("inventory-row")) {if (row->GetAttribute<Rml::String>("data-id","")==target) return row->GetChild(0)->GetChild(1);}
                else if (row->IsClassSet("inventory-tree-row") && row->GetChild(1)->GetAttribute<Rml::String>("data-id","")==target) return row->GetChild(1)->GetChild(1);
            }
            return nullptr;
        };
        auto* label=inventory_context_pane_.empty()?nullptr:find(inventory_context_pane_,inventory_context_row_);
        for (const char* pane:{"inventory-list-rows","inventory-tree-rows","inventory-pins"}) if (!label) label=find(pane,{});
        if (!label || !inventory_model_) {
            close_inventory_edit();
            inventory_notice_="Scroll the entry into view to rename it";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
            return;
        }
        auto field=document_->CreateElement("input");
        field->SetId("inventory-edit-name");field->SetAttribute("type","text");field->SetAttribute("maxlength","63");field->SetAttribute("aria-label","Name");
        auto* host=label->GetParentNode();
        auto* input=static_cast<Rml::ElementFormControlInput*>(host->InsertBefore(std::move(field),label->GetNextSibling()));
        host->SetClass("renaming",true);
        input->AddEventListener("blur",this);
        const auto name=inventory_model_->name(target).value_or("");
        input->SetValue(name);
        // Focus needs the field laid out first.
        context_->Update();
        input->Focus(); input->SetSelectionRange(0,int(name.size()));
        inventory_edit_blurred_=false;
        return;
    }
    std::string label;
    if (inventory_edit_mode_=="purge") label=inventory_edit_targets_.size()==1?"Delete permanently? This cannot be undone.":"Delete "+std::to_string(inventory_edit_targets_.size())+" entries permanently? This cannot be undone.";
    else if (inventory_edit_mode_=="empty-trash") label="Empty Trash? Everything in it is deleted permanently.";
    text("inventory-edit-label",label);
    kept_element("inventory-edit-row")->SetClass("gone",false);
    // Focus needs the row laid out; an element that is still display:none cannot take focus.
    context_->Update();
    kept_element("inventory-edit-cancel")->Focus();
}

void Ui::close_inventory_edit()
{
    inventory_edit_mode_.clear(); inventory_edit_targets_.clear();
    kept_element("inventory-edit-row")->SetClass("gone",true);
    if (auto* input=kept_element("inventory-edit-name")) {
        auto* host=input->GetParentNode();
        host->SetClass("renaming",false); host->RemoveChild(input);
    }
    inventory_edit_blurred_=false;
}

void Ui::inventory_clipboard_action(char action,const std::set<std::string>& targets)
{
    if (!inventory_model_) return;
    const auto notice=[&](std::string message) {
        inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
        inventory_revision_=UINT64_MAX;inventory_refresh_={};
    };
    const auto entries=[](std::size_t n){return std::to_string(n)+(n==1?" entry":" entries");};
    if (action=='X' || action=='C') {
        if (targets.empty()) return;
        inventory_clipboard_=targets; inventory_clipboard_cut_=action=='X';
        notice(std::string(inventory_clipboard_cut_?"Cut ":"Copied ")+entries(targets.size()));
        return;
    }
    if (inventory_clipboard_.empty()) {notice("Nothing to paste");return;}
    // Folders made here since they were cut or copied may have their server ids by now.
    {std::set<std::string> resolved;for (const auto& id:inventory_clipboard_) resolved.insert(inventory_model_->resolve(id));inventory_clipboard_=std::move(resolved);}
    inventory_paste_target_=inventory_model_->resolve(inventory_paste_target_);
    if (inventory_clipboard_cut_) {
        if (inventory_model_->move(inventory_clipboard_,inventory_paste_target_)) inventory_clipboard_.clear();
        else notice("Could not move here");
        return;
    }
    // The copies show at once; one the region does not make is taken out again, with a notice.
    const auto copied=inventory_model_->copy(inventory_clipboard_,inventory_paste_target_);
    if (!copied) notice("Could not copy here");
    else if (copied<inventory_clipboard_.size()) notice("Copied "+std::to_string(copied)+" of "+entries(inventory_clipboard_.size())+"; folders, links and no-copy items are skipped");
}

void Ui::inventory_clipboard_selection(char action)
{
    if (!inventory_model_) return;
    std::set<std::string> targets;for (const auto& key:inventory_selection_) targets.insert(key.substr(2));
    if (targets.empty() && !inventory_contents_active_) if (auto open=inventory_model_->view(0,0,0,inventory_tab_).selected;!open.empty()) targets.insert(open);
    if (action=='V') {
        inventory_paste_target_=!inventory_contents_active_ && inventory_selection_.size()==1 && inventory_selection_.begin()->starts_with("f:")
            ? inventory_selection_.begin()->substr(2) : inventory_model_->view(0,0,0,inventory_tab_).selected;
    }
    inventory_clipboard_action(action,targets);
}

void Ui::inventory_menu_action(const std::string& id)
{
    const auto notice=[&](std::string message) {
        inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    };
    const auto done=[&] {inventory_revision_=UINT64_MAX;inventory_refresh_={};};
    if (id=="inventory-edit-cancel") {close_inventory_edit();return;}
    if (id=="inventory-edit-confirm") {
        if (!inventory_model_ || inventory_edit_mode_.empty()) {close_inventory_edit();return;}
        bool ok=false;
        if (inventory_edit_mode_=="rename" && inventory_edit_targets_.size()==1) {
            auto* input=static_cast<Rml::ElementFormControlInput*>(kept_element("inventory-edit-name"));
            ok=input && inventory_model_->rename(*inventory_edit_targets_.begin(),input->GetValue());
        }
        else if (inventory_edit_mode_=="purge") ok=inventory_model_->purge(inventory_edit_targets_);
        else if (inventory_edit_mode_=="empty-trash") ok=inventory_model_->empty_trash();
        if (!ok) notice(inventory_edit_mode_=="rename"?"Could not rename":"Could not delete");
        close_inventory_edit(); document_->Focus(); done(); return;
    }
    if (kept_element(id.c_str())->HasAttribute("disabled")) return;
    kept_element("inventory-item-menu")->SetClass("gone",true);
    if (!inventory_model_) return;
    const auto targets=inventory_context_targets();
    if (id=="inventory-menu-cut" || id=="inventory-menu-copy" || id=="inventory-menu-paste") {
        inventory_clipboard_action(id=="inventory-menu-cut"?'X':id=="inventory-menu-copy"?'C':'V',targets);
    } else if (id=="inventory-menu-paste-link") {
        {std::set<std::string> resolved;for (const auto& clip:inventory_clipboard_) resolved.insert(inventory_model_->resolve(clip));inventory_clipboard_=std::move(resolved);}
        if (!inventory_model_->link(inventory_clipboard_,inventory_model_->resolve(inventory_paste_target_))) notice("Could not link here");
    } else if (id=="inventory-menu-rename") {
        open_inventory_edit("rename",targets);
    } else if (id=="inventory-menu-delete") {
        inventory_delete(targets);
    } else if (id=="inventory-menu-empty-trash") open_inventory_edit("empty-trash",{});
    else if (id=="inventory-menu-restore") inventory_restore(targets);
    else if (id=="inventory-menu-empty-lost") inventory_empty_lost(inventory_context_item_);
    else if (id=="inventory-menu-duplicate") inventory_duplicate(targets);
    else if (id=="inventory-menu-group") {
        const auto parent=targets.empty() ? std::nullopt : inventory_model_->parent_of(*targets.begin());
        if (const auto made=inventory_model_->group(targets);made.empty()) notice("Could not make a folder from these");
        else show_new_inventory_folder(made,*parent);
    }
    else if (id=="inventory-menu-ungroup") {if (targets.empty() || !inventory_model_->ungroup(*targets.begin())) notice("Could not ungroup it");else inventory_selection_.clear();}
    else if (id=="inventory-menu-to-inventory") {if (!inventory_model_->move(targets,inventory_model_->root_id())) notice("Could not move to My Inventory");else inventory_selection_.clear();}
    done();
}

void Ui::inventory_delete(const std::set<std::string>& targets)
{
    const auto notice=[&](std::string message) {
        inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};
    };
    if (!inventory_model_ || targets.empty()) return;
    const bool trashed=std::all_of(targets.begin(),targets.end(),[&](const auto& target){return inventory_model_->in_trash(target);});
    if (trashed) {open_inventory_edit("purge",targets);return;}
    TrashMove move;move.at=std::chrono::steady_clock::now();
    for (const auto& target:targets) if (const auto parent=inventory_model_->parent_of(target);parent && !parent->empty()) move.entries.emplace_back(target,*parent);
    const auto trash=inventory_model_->trash_folder();
    if (!trash || !inventory_model_->move(targets,*trash)) {notice("Could not move to Trash");return;}
    for (const auto& target:targets) inventory_selection_.erase("i:"+target),inventory_selection_.erase("f:"+target);
    if (!move.entries.empty()) {inventory_trash_moves_.push_back(std::move(move));while (inventory_trash_moves_.size()>10) inventory_trash_moves_.pop_front();}
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

void Ui::inventory_duplicate(const std::set<std::string>& targets)
{
    // Each beside its original, as the reference viewer's Ctrl+D. Folders, links and what may not be copied are left out.
    std::map<std::string,std::set<std::string>> by_parent;
    for (const auto& target:targets) if (const auto parent=inventory_model_->parent_of(target);parent && !parent->empty()) by_parent[*parent].insert(target);
    std::size_t made=0;for (const auto& [parent,ids]:by_parent) made+=inventory_model_->copy(ids,parent);
    inventory_notice_=made==0 ? "Nothing here can be duplicated" : made<targets.size() ? "Duplicated "+std::to_string(made)+" of "+std::to_string(targets.size()) : std::string{};
    if (!inventory_notice_.empty()) inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

// Back to the folder each was deleted from, when that was this session and the folder is still there; else to the system
// folder for its kind, where the reference viewer always puts it.
void Ui::inventory_restore(const std::set<std::string>& targets)
{
    if (!inventory_model_ || targets.empty()) return;
    std::map<std::string,std::set<std::string>> by_parent;
    for (const auto& target:targets) {
        std::string home;
        for (auto move=inventory_trash_moves_.rbegin();move!=inventory_trash_moves_.rend() && home.empty();++move)
            for (const auto& [id,parent]:move->entries) if (inventory_model_->resolve(id)==target) {home=inventory_model_->resolve(parent);break;}
        if (home.empty() || inventory_model_->in_trash(home) || !inventory_model_->can_move({target},home)) home=inventory_model_->default_folder(target);
        by_parent[home].insert(target);
    }
    bool ok=true;for (const auto& [parent,ids]:by_parent) ok=inventory_model_->move(ids,parent) && ok;
    inventory_selection_.clear();
    inventory_notice_=ok ? "Restored "+std::to_string(targets.size())+(targets.size()==1?" entry":" entries") : "Could not restore everything";
    inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

// To Trash, where the reference viewer deletes for good: what an object was returned as may have no other copy, and
// Ctrl+Z brings it back.
void Ui::inventory_empty_lost(const std::string& folder)
{
    const auto notice=[&](std::string message) {inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);};
    const auto held=inventory_model_->children(folder);const auto trash=inventory_model_->trash_folder();
    if (!held) {notice("Lost and Found is still loading");return;}
    if (!trash) {notice("Could not move to Trash");return;}
    TrashMove move;move.at=std::chrono::steady_clock::now();
    bool ok=true;std::set<std::string> part;std::size_t left=held->size();
    for (const auto& id:*held) {
        part.insert(id);--left;
        if (part.size()<256 && left) continue;
        if (inventory_model_->move(part,*trash)) for (const auto& moved:part) move.entries.emplace_back(moved,folder);
        else ok=false;
        part.clear();
    }
    if (!move.entries.empty()) {inventory_trash_moves_.push_back(std::move(move));while (inventory_trash_moves_.size()>10) inventory_trash_moves_.pop_front();}
    inventory_selection_.clear();
    notice(ok ? "Lost and Found moved to Trash" : "Could not move everything to Trash");
}

void Ui::show_new_inventory_folder(const std::string& made,const std::string& parent)
{
    // The new folder is shown in the contents, selected, and renamed in place once its row is drawn.
    if (inventory_tab_!=InventoryTab::all || inventory_selected_folder_!=parent) {
        inventory_tab_=InventoryTab::all;inventory_model_->enter(parent,InventoryTab::all);inventory_reveal_folder_=true;
        kept_element("inventory-list")->SetScrollTop(0);
    }
    inventory_selection_={"f:"+made};inventory_selection_anchor_="f:"+made;inventory_contents_active_=true;inventory_double_click_.clear();
    inventory_reveal_item_=inventory_model_->content_index(made);
    inventory_rename_new_=made;inventory_rename_new_until_=std::chrono::steady_clock::now()+std::chrono::seconds(5);
}

std::set<std::string> Ui::inventory_key_targets() const
{
    bool tree=false;
    for (auto* element=context_->GetHoverElement();element;element=element->GetParentNode()) {
        const auto& id=element->GetId();
        if (id=="inventory-list") break;
        if (id=="inventory-tree" || id=="inventory-pins") {tree=true;break;}
    }
    std::set<std::string> targets;
    // Over the tree: the folders Ctrl/Shift-clicked there, or else the open folder. Over the contents: their selection.
    if (tree && (inventory_contents_active_ || inventory_selection_.empty())) {
        if (const auto selected=inventory_model_->view(0,0,0,inventory_tab_).selected;!selected.empty()) targets.insert(selected);
    }
    else for (const auto& key:inventory_selection_) targets.insert(key.substr(2));
    return targets;
}

void Ui::inventory_delete_hotkey()
{
    if (!inventory_model_) return;
    const auto targets=inventory_key_targets();
    if (targets.empty()) {inventory_notice_="Select something to delete";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};return;}
    inventory_delete(targets);
}

void Ui::undo_inventory_trash()
{
    const auto notice=[&](std::string message) {
        inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};
    };
    if (!inventory_model_) return;
    if (!inventory_undo_queue_.empty()) {notice("Still putting back the last undo");return;}
    // Moves whose entries have all left Trash (deleted, or moved out by hand) are dropped.
    while (!inventory_trash_moves_.empty()) {
        auto move=std::move(inventory_trash_moves_.back());inventory_trash_moves_.pop_back();
        std::map<std::string,std::set<std::string>> by_parent;
        for (const auto& [shown_id,shown_parent]:move.entries) {
            // Folders made here have the server's ids by now.
            const auto id=inventory_model_->resolve(shown_id),parent=inventory_model_->resolve(shown_parent);
            if (inventory_model_->in_trash(id) && !inventory_model_->in_trash(parent)) by_parent[parent].insert(id);
        }
        if (by_parent.empty()) {
            // A move still on its way to Trash is not lost: try again shortly.
            if (std::chrono::steady_clock::now()-move.at<std::chrono::seconds(15)) {inventory_trash_moves_.push_back(std::move(move));notice("Still moving to Trash; try again in a moment");return;}
            continue;
        }
        std::size_t count=0;for (auto& [parent,ids]:by_parent) {count+=ids.size();inventory_undo_queue_.emplace_back(std::move(ids),parent);}
        inventory_undo_deadline_=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        notice("Restored "+std::to_string(count)+(count==1?" entry from Trash":" entries from Trash"));
        update_inventory_undo();
        return;
    }
    notice("Nothing to undo");
}

void Ui::update_inventory_undo()
{
    // The inventory takes one move at a time; each folder's entries go back once the previous move is accepted.
    while (!inventory_undo_queue_.empty() && inventory_model_) {
        if (std::chrono::steady_clock::now()>=inventory_undo_deadline_) {
            inventory_undo_queue_.clear();inventory_notice_="Could not put everything back from Trash";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
            inventory_revision_=UINT64_MAX;inventory_refresh_={};return;
        }
        auto& [ids,parent]=inventory_undo_queue_.front();
        std::erase_if(ids,[&](const auto& id){return !inventory_model_->in_trash(id);});
        if (!ids.empty() && !inventory_model_->move(ids,parent)) return;
        inventory_undo_queue_.pop_front();inventory_revision_=UINT64_MAX;inventory_refresh_={};
    }
}

std::set<std::string> Ui::inventory_context_targets() const
{
    // A right-clicked item that is part of the selection acts on the whole selection.
    const auto key=std::string(inventory_context_folder_?"f:":"i:")+inventory_context_item_;
    if (!inventory_selection_.contains(key)) return {inventory_context_item_};
    std::set<std::string> ids;
    for (const auto& selected:inventory_selection_) ids.insert(selected.substr(2));
    return ids;
}

Ui::InventoryAttachmentTargets Ui::inventory_attachment_targets() const
{
    InventoryAttachmentTargets result;
    if (!inventory_model_ || inventory_context_folder_) return result;
    std::vector<session::InventoryItem> all;std::set<std::string> seen;
    for (const auto& id:inventory_context_targets()) if (auto item=inventory_model_->attachment(id)) if (seen.insert(item->id).second) all.push_back(std::move(*item));
    const auto clicked=inventory_model_->attachment(inventory_context_item_);
    result.detach=clicked?attached_items_.contains(clicked->id):std::any_of(all.begin(),all.end(),[&](const auto& item){return attached_items_.contains(item.id);});
    for (auto& item:all) if (attached_items_.contains(item.id)==result.detach) result.items.push_back(std::move(item));
    return result;
}

void Ui::show_inventory_original(const std::string& id)
{
    if (!inventory_model_) return;
    const auto notice=[&](const char* message) {inventory_notice_=message;inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};};
    std::string folder=id,item_id;
    if (!inventory_context_folder_) {
        const auto original=inventory_model_->resolve_item(id);
        if (!original) {notice("The original is not in your inventory");return;}
        if (original->type=="link_f" || original->type=="25") folder=original->linked.empty()?original->asset:original->linked;
        else {folder=original->parent;item_id=original->id;}
    }
    if (folder.empty()) {notice("The original is not in your inventory");return;}
    // The search could hide the original, so it is cleared; the folders above it open and the entry is selected and scrolled to.
    static_cast<Rml::ElementFormControlInput*>(kept_element("inventory-search"))->SetValue("");
    inventory_model_->search("");
    inventory_model_->enter(folder,InventoryTab::all);
    inventory_tab_=InventoryTab::all;
    inventory_prefix_.clear();inventory_selection_.clear();inventory_double_click_.clear();
    inventory_contents_active_=!item_id.empty();
    if (!item_id.empty()) {inventory_selection_.insert("i:"+item_id);inventory_reveal_item_=inventory_model_->content_index(item_id);}
    kept_element("inventory-list")->SetScrollTop(0);
    kept_element("inventory-item-menu")->SetClass("gone",true);
    inventory_reveal_folder_=true;
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

void Ui::open_inventory_create_menu()
{
    auto* menu=kept_element("inventory-create-menu");
    kept_element("inventory-upload-menu")->SetClass("gone",true);kept_element("inventory-item-menu")->SetClass("gone",true);
    if (!menu->IsClassSet("gone")) {menu->SetClass("gone",true);return;}
    const auto folder=inventory_selected_folder_.empty() && inventory_model_?inventory_model_->root_id():inventory_selected_folder_;
    const bool create=inventory_model_ && inventory_model_->can_create(folder);
    Rml::ElementList options;menu->GetElementsByTagName(options,"button");
    for (auto* option:options) {
        if (create) option->RemoveAttribute("disabled"); else option->SetAttribute("disabled","");
        option->SetClass("unavailable",!create);
    }
    if (!create) {
        inventory_notice_="Nothing can be made in this folder; select one of your own folders";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
        inventory_revision_=UINT64_MAX;inventory_refresh_={};return;
    }
    menu->SetClass("gone",false);
}

void Ui::inventory_new(Rml::Element* option)
{
    bool toolbar=false;for (auto* parent=option;parent;parent=parent->GetParentNode()) toolbar=toolbar || parent->GetId()=="inventory-create-menu";
    kept_element("inventory-item-menu")->SetClass("gone",true);kept_element("inventory-create-menu")->SetClass("gone",true);
    if (option->HasAttribute("disabled") || !inventory_model_) return;
    const auto notice=[&](std::string message) {inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);};
    const auto what=option->GetAttribute<Rml::String>("data-new","");
    const auto folder=toolbar?(inventory_selected_folder_.empty()?inventory_model_->root_id():inventory_selected_folder_):inventory_context_item_;
    constexpr std::pair<const char*,session::Inventory::NewItem> items[]{{"script",session::Inventory::NewItem::script},
        {"notecard",session::Inventory::NewItem::notecard},{"gesture",session::Inventory::NewItem::gesture},{"material",session::Inventory::NewItem::material},
        {"sky",session::Inventory::NewItem::sky},{"water",session::Inventory::NewItem::water},{"day",session::Inventory::NewItem::day}};
    bool handled=false;
    if (what=="folder") {
        handled=true;
        if (const auto made=inventory_model_->create_folder(folder);made.empty()) notice("Could not create folder");
        else show_new_inventory_folder(made,folder);
    }
    for (const auto& [name,kind]:items) if (what==name) {handled=true;if (!inventory_model_->create_item(folder,kind)) notice("Could not create the item here");}
    if (const auto* kind=session::wearable_kind(std::string_view(what)); !handled && kind) {
        const auto target=session::parse_uuid(folder);
        if (!session_ || !shape_definition_) notice("New wearables can't be made here");
        else if (!target || !inventory_model_->can_create(folder)) notice("Could not create the item here");
        else if (inventory_creating_) notice("Another new wearable is still being made");
        else {
            session::WearableCreate create;create.wearable=kind->type;create.folder=*target;
            create.parameters=avatar::default_weights(*shape_definition_,kind->key);
            if (session_->create_wearable(std::move(create))) {inventory_creating_=true;notice("Making "+std::string(kind->name)+"...");}
            else notice("Another new wearable is still being made");
        }
    }
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

bool Ui::play_animation_viewer(int mode)
{
    if(animation_asset_==session::Uuid{} || !animation_preview_)return false;
    if(mode==2 && (!session_ || !session_->start_animation(animation_asset_))) {
        text("animation-viewer-status","Animation could not be played");return false;
    }
    animation_mode_=mode;animation_preview_(animation_asset_);
    // Playing in world, the AO steps aside until the preview stops (without changing its saved state).
    if(mode==2 && ao_controller_.enabled() && UserPrefs::Get("animation.pause-ao",true)){ao_controller_.enable(false);animation_paused_ao_=true;}
    text(mode==1?"animation-play-local":"animation-play-world","Stop");
    return true;
}

void Ui::play_inventory_item(const std::string& id)
{
    const auto item=inventory_model_?inventory_model_->resolve_item(id):std::optional<session::InventoryItem>{};
    if (!item) return;
    const auto& t=item->type;
    if ((t=="sound" || t=="1") && asset_sound_) {if (const auto asset=session::parse_uuid(item->asset)) asset_sound_(*asset);return;}
    if (t=="animatn" || t=="20") {
        // The Animation window opens on it and previews it on you alone; Play Inworld is there for everyone to see.
        inventory_action(id);
        if (animation_mode_!=1) {stop_animation_preview();play_animation_viewer(1);}
        return;
    }
    if ((t=="gesture" || t=="21") && gesture_chat_.play && !gesture_chat_.play(item->asset)) {
        inventory_notice_="Gesture could not be played";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};
    }
}

void Ui::open_inventory_submenu(const char* option)
{
    static constexpr std::pair<const char*,const char*> submenus[]{{"inventory-add-new","inventory-new-menu"},{"inventory-menu-attach-to","inventory-attach-menu"},{"inventory-menu-attach-hud","inventory-hud-menu"}};
    Rml::Element* submenu=nullptr;Rml::Element* anchor=nullptr;
    for (const auto& [owner,id]:submenus) {
        auto* element=kept_element(id);const bool mine=option && std::string_view(option)==owner;
        if (!mine) {element->SetClass("gone",true);continue;}
        if (!element->IsClassSet("gone")) return;
        submenu=element;anchor=kept_element(owner);
    }
    if (!submenu) return;
    submenu->SetClass("gone",false);
    auto* menu=kept_element("inventory-item-menu");
    auto* content=static_cast<UiWindow*>(kept_element("inventory"))->Content();
    const float dp=context_->GetDensityIndependentPixelRatio();
    context_->Update(); // the submenu's size
    // Absolute offsets resolve against the menu's padding box. Right of the menu where it fits, else left of it; level with
    // Add new (shifted up by its own border and padding so the rows line up), moved up as far as it must to stay in the window.
    const auto base=menu->GetAbsoluteOffset(Rml::BoxArea::Padding),origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding);
    const auto area=content->GetBox().GetSize(Rml::BoxArea::Padding),own=submenu->GetBox().GetSize(Rml::BoxArea::Border);
    const float right=menu->GetBox().GetSize(Rml::BoxArea::Padding).x-14.f*dp,left=14.f*dp-own.x; // overlapping it as before
    const float room_right=origin.x+area.x-(base.x+right+own.x),room_left=base.x+left-origin.x;
    float x=room_right>=0.f || room_right>=room_left ? right : left;
    x=std::clamp(x,origin.x-base.x,std::max(origin.x-base.x,origin.x+area.x-own.x-base.x));
    float y=anchor->GetAbsoluteOffset(Rml::BoxArea::Border).y-base.y-5.f*dp;
    y=std::clamp(y,origin.y-base.y,std::max(origin.y-base.y,origin.y+area.y-own.y-base.y));
    submenu->SetProperty("left",std::to_string(x)+"px");submenu->SetProperty("top",std::to_string(y)+"px");
}

void Ui::render_inventory(const session::InventoryView& view)
{
    inventory_updating_=true;
    inventory_selected_folder_=view.selected;
    const bool filtered=inventory_tab_!=InventoryTab::all;
    kept_element("inventory-all")->SetClass("active",!filtered);
    kept_element("inventory-recent")->SetClass("active",inventory_tab_==InventoryTab::recent);
    kept_element("inventory-recent-range")->SetClass("gone",inventory_tab_!=InventoryTab::recent);
    kept_element("inventory-worn")->SetClass("active",inventory_tab_==InventoryTab::worn);
    kept_element("inventory-favorites")->SetClass("active",inventory_tab_==InventoryTab::favorites);
    kept_element("inventory-folder-header")->SetClass("gone",filtered);
    text("inventory-folder-name",view.selected_name.empty()?"Inventory":view.selected_name);
    auto* folder_rows=kept_element("inventory-tree-rows"); auto* item_rows=kept_element("inventory-list-rows");
    const auto folder_offset=inventory_folder_offset_,item_offset=inventory_item_offset_;
    const auto spacer=[&](const char* id,std::size_t rows,unsigned height) {
        auto* element=kept_element(id);
        const auto value=std::to_string(rows*height)+"dp";
        if (element->GetAttribute<Rml::String>("data-height","")!=value) {
            element->SetAttribute("data-height",value); element->SetProperty("height",value);
        }
    };
    spacer("inventory-tree-top",std::min(folder_offset,view.folder_total),inventory_folder_height);
    spacer("inventory-tree-bottom",view.folder_total-std::min(view.folder_total,folder_offset+view.folders.size()),inventory_folder_height);
    spacer("inventory-list-top",std::min(item_offset,view.item_total),inventory_item_height);
    spacer("inventory-list-bottom",view.item_total-std::min(view.item_total,item_offset+view.contents.size()),inventory_item_height);
    const auto append=[&](Rml::Element* parent,const char* tag,const char* classes="") {
        auto child=document_->CreateElement(tag); child->SetClassNames(classes); return parent->AppendChild(std::move(child));
    };
    const auto attribute=[](Rml::Element* element,const char* name,const std::string& value) {
        if (element->GetAttribute<Rml::String>(name,"")!=value) element->SetAttribute(name,value);
    };
    const auto label=[&](Rml::Element* element,const std::string& value) {
        auto* text=dynamic_cast<Rml::ElementText*>(element->GetFirstChild());
        if (text && element->GetNumChildren()==1) text->SetText(value);
        else {element->SetInnerRML("");element->AppendChild(document_->CreateTextNode(value));}
    };
    // A name with the parts that hold the user's keywords coloured: folders on a box, items in text colour (not in the system
    // Objects and Clothing folders, whose item names are left alone).
    const auto mark=[&](Rml::Element* element,const std::string& value,bool folder,const std::string& parent) {
        const auto& words=folder ? inventory_keywords_.folder_words : inventory_keywords_.priority_words;
        const auto found=words.empty() || (!folder && inventory_model_ && !inventory_keywords::promotes_in_folder(inventory_model_->folder_type(parent))) ? std::vector<std::pair<std::size_t,std::size_t>>{} : inventory_keywords::ranges(value,words);
        // Unchanged (the same name, the same words marked): left as it is, so the row is not rebuilt.
        std::string shown=value;for (const auto& [begin,length]:found) shown+="|"+std::to_string(begin)+","+std::to_string(length);
        if (!found.empty()) shown+="|"+(folder ? inventory_keywords_.folder_color : inventory_keywords_.priority_color);
        if (element->GetAttribute<Rml::String>("data-shown","")==shown && element->HasChildNodes()) return;
        element->SetAttribute("data-shown",shown);
        if (found.empty()) {label(element,value);return;}
        const auto& color=folder ? inventory_keywords_.folder_color : inventory_keywords_.priority_color;
        std::string style=folder ? "background-color: "+color+"; color: " : "color: "+color;
        if (folder) {unsigned char rgb[3]{};inventory_keywords::parse_color(color,rgb);style+=inventory_keywords::contrasting_text(rgb);}
        std::string rml;std::size_t at=0;
        for (const auto& [begin,length]:found) {
            rml+=Rml::StringUtilities::EncodeRml(value.substr(at,begin-at));
            rml+=std::string("<span class=\"inventory-keyword")+(folder ? " folder" : "")+"\" style=\""+style+"\">"+Rml::StringUtilities::EncodeRml(value.substr(begin,length))+"</span>";
            at=begin+length;
        }
        rml+=Rml::StringUtilities::EncodeRml(value.substr(at));
        element->SetInnerRML(rml);
    };
    // RmlUi silently ends a drag whose element leaves the document, so the row a drag began on is only hidden while it is
    // scrolled out of view, and comes back if scrolled to again.
    auto* drag_source=inventory_drag_.empty() ? nullptr : inventory_drag_source_.get();
    const auto sync_rows=[&](Rml::Element* parent,const auto& values,auto key,auto update) {
        std::unordered_set<std::string> wanted;
        for (const auto& value:values) wanted.insert(key(value));
        std::unordered_map<std::string,Rml::Element*> retained;
        for (int i=parent->GetNumChildren()-1;i>=0;--i) {
            auto* child=parent->GetChild(i); const auto id=child->GetAttribute<Rml::String>("data-id","");
            const bool dragged=drag_source && (drag_source==child || drag_source->GetParentNode()==child);
            if (wanted.contains(id)) {retained.emplace(id,child);if (child->HasAttribute("data-drag-kept")) {child->RemoveAttribute("data-drag-kept");child->RemoveProperty("display");}}
            else if (dragged) {if (!child->HasAttribute("data-drag-kept")) {child->SetAttribute("data-drag-kept","");child->SetProperty("display","none");}}
            else parent->RemoveChild(child);
        }
        int index=0;
        for (const auto& value:values) {
            const auto& id=key(value); auto found=retained.find(id);
            auto* row=found==retained.end() ? nullptr : found->second;
            auto* before=parent->GetChild(index++);
            if (!row) {
                auto added=document_->CreateElement("div"); added->SetAttribute("data-id",id); row=added.get();
                parent->InsertBefore(std::move(added),before);
            } else if (row!=before) parent->InsertBefore(parent->RemoveChild(row),before);
            update(row,value);
        }
    };
    // Green count of worn items in a folder and everything below it; hidden at zero.
    const auto worn_count=[&](Rml::Element* badge,unsigned worn) {
        badge->SetClass("gone",!worn);
        if (worn) label(badge,std::to_string(worn));
    };
    // Background loads must not replace the element between mouse-down and mouse-up.
    const auto render_folder=[&](Rml::Element* row,const auto& entry,bool pinned,bool pin_root) {
        if (!row->HasChildNodes()) {
            row->SetClass("inventory-tree-row",true);
            auto* expand=append(row,"button","flat inventory-expander"); append(expand,"img");
            auto* button=append(row,"button","flat inventory-folder");
            attribute(append(button,"img"),"src","inventory-icons/folder.png"); append(button,"span","inventory-label");
            for (auto* control:{expand,button}) {control->SetAttribute("data-id",entry.folder.id);control->AddEventListener("click",this);}
            button->AddEventListener("dblclick",this); button->AddEventListener("mousedown",this);button->SetProperty("drag","drag-drop");button->SetAttribute("data-kind","folder");
            for (auto* control:{expand,button}) {
                control->SetClass("inventory-pinned",pinned);
                control->SetAttribute("data-kind","folder");
                for (const char* event:{"dragover","dragout","dragdrop"}) control->AddEventListener(event,this);
            }
            for (const char* event:{"dragstart","drag","dragend"}) button->AddEventListener(event,this);
            if (pin_root) attribute(append(button,"img","small-icon"),"src","inventory-icons/star-accent.png");
            append(button,"span","inventory-worn gone");
        }
        const auto indent=std::to_string(std::min(entry.depth,20u)*12)+"dp";
        if (row->GetAttribute<Rml::String>("data-indent","")!=indent) {row->SetAttribute("data-indent",indent);row->SetProperty("padding-left",indent);}
        auto* expand=row->GetChild(0);auto* button=row->GetChild(1);
        expand->SetClass("no-children",!entry.has_children);
        attribute(expand,"title",entry.expanded?"Collapse":"Expand");
        attribute(expand->GetFirstChild(),"src",entry.expanded?"inventory-icons/chevron-down.png":"inventory-icons/chevron-right.png");
        row->SetClass("inventory-cut",inventory_clipboard_cut_ && inventory_clipboard_.contains(entry.folder.id));
        button->SetClass("selected",!inventory_contents_active_ && !inventory_selection_.empty() ? inventory_selection_.contains("f:"+entry.folder.id) : entry.selected);attribute(button->GetChild(0),"src",inventory_folder_icon(entry.folder.preferred_type,entry.expanded));mark(button->GetChild(1),entry.folder.name,true,{});
        worn_count(button->GetLastChild(),entry.folder.worn);
    };
    sync_rows(folder_rows,view.folders,[](const auto& entry)->const std::string& {return entry.folder.id;},
              [&](Rml::Element* row,const auto& entry) {render_folder(row,entry,false,false);});
    auto* pins=kept_element("inventory-pins");
    pins->SetClass("gone",view.pinned_folders.empty());
    sync_rows(pins,view.pinned_folders,[](const auto& pin) {return pin.first+"/"+pin.second.folder.id;},
              [&](Rml::Element* row,const auto& pin) {render_folder(row,pin.second,true,pin.second.depth==0);});
    sync_rows(item_rows,view.contents,[](const auto& value) {return std::visit([](const auto& entry){return entry.id;},value);},[&](Rml::Element* row,const auto& value) {
        if (!row->HasChildNodes()) {
            row->SetClass("inventory-row",true);row->SetProperty("drag","drag-drop");
            auto* name=append(row,"span","inventory-name"); append(name,"img");append(name,"span","inventory-label");append(name,"span","wear-pending gone");
            append(row,"span","inventory-worn gone");append(row,"span","inventory-point gone");append(row,"span","inventory-date");
            for (const char* event:{"click","dblclick","mousedown","dragstart","drag","dragend","dragover","dragout","dragdrop"})
                row->AddEventListener(event,this);
        }
        const auto* folder=std::get_if<session::InventoryFolder>(&value);
        const auto* item=std::get_if<session::InventoryItem>(&value);
        const auto key=std::string(folder?"f:":"i:")+(folder?folder->id:item->id);
        attribute(row,"data-kind",folder?"folder":"item");
        attribute(row,"data-type",item?item->type:"");
        attribute(row,"data-parent",item?item->parent:"");
        row->SetClass("selected",inventory_contents_active_ && inventory_selection_.contains(key));
        row->SetClass("inventory-cut",inventory_clipboard_cut_ && inventory_clipboard_.contains(key.substr(2)));
        auto* name=row->GetChild(0);
        // An active gesture (or a link to one) says so after its name, as the reference viewer.
        bool active_gesture=false;
        if (item && gesture_chat_.active) {
            const bool link=item->type=="link" || item->type=="24";
            if (item->type=="gesture" || item->type=="21") active_gesture=gesture_chat_.active(item->id);
            else if (link && inventory_model_) if (const auto base=inventory_model_->resolve_item(item->id);base && (base->type=="gesture" || base->type=="21"))
                active_gesture=gesture_chat_.active(base->id);
        }
        attribute(name->GetChild(0),"src",folder?inventory_folder_icon(folder->preferred_type,false):inventory_item_icon(*item));
        if (folder) mark(name->GetChild(1),folder->name,true,{});
        else mark(name->GetChild(1),active_gesture?item->name+" (active)":item->name,false,item->parent);
        row->SetClass("active-gesture",active_gesture);
        const auto resolved=item && inventory_model_?inventory_model_->attachment(item->id):std::optional<session::InventoryItem>{};
        attribute(row,"data-attachment",resolved?resolved->id:"");
        const auto clothing=item && inventory_model_?inventory_model_->clothing(item->id):std::optional<session::InventoryItem>{};
        row->SetClass("attached",(resolved && attached_items_.contains(resolved->id)) || (clothing && worn_clothing_.contains(clothing->id)));
        // The spinner is the name's last child: a rename field goes in after the label, before it.
        name->GetLastChild()->SetClass("gone",!((resolved && wear_pending(resolved->id)) || (clothing && wear_pending(clothing->id))));
        worn_count(row->GetChild(1),folder?folder->worn:0);
        // Where a worn attachment sits, at the right edge in dimmer text.
        const auto point=resolved?attachment_points_.find(resolved->id):attachment_points_.end();
        const auto where=point!=attachment_points_.end()?attachment_point_label(point->second):std::string{};
        auto* place=row->GetChild(2);place->SetClass("gone",where.empty());if(!where.empty())label(place,where);
        label(row->GetChild(3),inventory_date(folder?folder->created_at:item->created_at));
    });
    // ".." above the contents opens the folder above the one shown (All tab, not searching); entries dropped on it move there.
    const bool searching=!static_cast<Rml::ElementFormControlInput*>(kept_element("inventory-search"))->GetValue().empty();
    const auto parent=inventory_model_ && inventory_tab_==session::InventoryTab::all && !searching ? inventory_model_->parent_of(view.selected) : std::nullopt;
    const bool up=parent && inventory_model_->name(*parent);
    auto* up_row=kept_element("inventory-list-up");up_row->SetClass("gone",!up);attribute(up_row,"data-id",up?*parent:"");
    // A rename whose row scrolled away or was replaced ends with it.
    if (inventory_edit_mode_=="rename" && !kept_element("inventory-edit-name")) close_inventory_edit();
    auto status=view.status;
    if (!inventory_notice_.empty()) status=inventory_notice_;
    else if (inventory_model_) {const auto count=strings::format_integer_with_commas(std::int64_t(view.loaded_items))+(view.loaded_items==1?" item":" items");status=status.empty()?count:status+" · "+count;}
    text("inventory-status",status);
    kept_element("inventory-search-clear")->SetClass("gone",static_cast<Rml::ElementFormControlInput*>(kept_element("inventory-search"))->GetValue().empty());
    const auto favorite=inventory_model_?inventory_model_->favorite_state(inventory_star_selection(view.selected)):std::nullopt;
    auto* star=kept_element("inventory-star");
    if (favorite) star->RemoveAttribute("disabled"); else star->SetAttribute("disabled","");
    {const bool chosen=!inventory_selection_.empty() || (!inventory_contents_active_ && !view.selected.empty());
     for (const auto& [button,on]:{std::pair{"inventory-copy",chosen},{"inventory-cut",chosen},{"inventory-paste",!inventory_clipboard_.empty()},{"inventory-delete",!inventory_selection_.empty()}}) {
         auto* element=kept_element(button);if (on) {if (element->HasAttribute("disabled")) element->RemoveAttribute("disabled");} else if (!element->HasAttribute("disabled")) element->SetAttribute("disabled","");
     }}
    const bool starred=favorite.value_or(false);
    attribute(star,"title",starred?"Remove from favorites":"Add to favorites");
    attribute(star,"aria-label",starred?"Remove from favorites":"Add to favorites");
    attribute(star,"aria-pressed",starred?"true":"false");
    attribute(star->GetFirstChild(),"src",starred?"inventory-icons/star-accent.png":"inventory-icons/star.png");
    kept_element("inventory-retry")->SetClass("gone",view.status!="Some folders failed to load");
    inventory_updating_=false;
}

void Ui::render_settings_navigation()
{
    for (const char* name : {"settings-group","settings-link","settings-page"}) {
        Rml::ElementList elements; document_->GetElementsByClassName(elements,name);
        for (auto* element : elements) {
            const auto group=element->GetAttribute<Rml::String>("data-group","");
            const auto page=element->GetAttribute<Rml::String>("data-page","");
            if (element->IsClassSet("settings-group")) element->SetClass("open",group==settings_group_);
            else if (element->IsClassSet("settings-link")) element->SetClass("selected",page==settings_page_);
            else element->SetClass("gone",page!=settings_page_);
        }
    }
}

void Ui::select_settings_page(const Rml::String& page, const Rml::String& group)
{
    // The page column scrolls on its own; the window's contents do not.
    if (page!=settings_page_) kept_element("settings-pages")->SetScrollTop(0.f);
    settings_page_=page; settings_group_=group; render_settings_navigation();
}

void Ui::restore_preferences()
{
    restoring_preferences_ = true;
    fold_dock(UserPrefs::Get("dock.folded",false),false);
    const auto volume=UserPrefs::Get("audio.music_volume",.5f);
    music_volume_=std::isfinite(volume)?std::clamp(volume,0.f,1.f):.5f;
    music_muted_=UserPrefs::Get("audio.music_muted",false);
    for (std::size_t i=0;i<audio_volume_keys.size();++i) {
        const auto value=UserPrefs::Get(audio_volume_keys[i],1.f);
        audio_volumes_[i]=std::isfinite(value)?std::clamp(value,0.f,1.f):1.f;
        audio_muted_[i]=UserPrefs::Get(audio_mute_keys[i],false);
    }
    set_camera_smoothing(UserPrefs::Get(camera_smoothing_key,default_camera_smoothing));
    for(const auto& choice:graphics_choices)
        static_cast<Rml::ElementFormControlSelect*>(kept_element(choice.control))->SetValue(
            graphics_value(graphics_choice(choice,UserPrefs::Get(choice.key,choice.fallback))));
    auto settings=graphics_settings();
    settings.time_of_day=lighting::preset_from_name(UserPrefs::Get<std::string>(time_of_day_key,"region")); // "region" and unknown names follow the region
    for(const auto& control:water_controls)settings.water.*control.member=UserPrefs::Get(control.key,control.fallback);
    settings.water.nearby_reflections=UserPrefs::Get("graphics.water.nearby_reflections",true);
    settings.water.planar_reflections=UserPrefs::Get("graphics.water.planar_reflections",true);
    settings.water.cloud_reflections=UserPrefs::Get("graphics.water.cloud_reflections",true);
    settings.taa_sharpen=UserPrefs::Get("graphics.taa_sharpen",1.f);
    settings.shading_rate_threshold=UserPrefs::Get("graphics.shading_rate_threshold",.02f);
    for(const auto& control:shadow_controls)settings.shadows.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:probe_controls)settings.probes.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:bloom_controls)settings.bloom.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:hdr_controls)settings.hdr.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:depth_of_field_controls)settings.depth_of_field.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:ambient_occlusion_controls)settings.ambient_occlusion.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:screen_gi_controls)settings.screen_gi.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:screen_reflection_controls)settings.screen_reflections.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:skin_controls)settings.skin.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:hair_controls)settings.hair.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:avatar_physics_controls)settings.avatar_physics.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:volumetric_fog_controls)settings.volumetric_fog.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:motion_blur_controls)settings.motion_blur.*control.member=UserPrefs::Get(control.key,UserPrefs::Get("graphics.motion_blur.strength",control.fallback));
    settings.motion_blur.enabled=UserPrefs::Get("graphics.motion_blur.enabled",true);
    settings.motion_blur.camera=UserPrefs::Get("graphics.motion_blur.camera",false);
    settings.motion_blur.objects=UserPrefs::Get("graphics.motion_blur.objects",true);
    for(const auto& control:post_controls)settings.post.*control.member=UserPrefs::Get(control.key,control.fallback);
    for(const auto& control:sun_flare_controls)settings.sun_flare.*control.member=UserPrefs::Get(control.key,control.fallback);
    settings.sun_flare.enabled=UserPrefs::Get("graphics.sun_flare.enabled",true);
    for(const auto& control:physical_sky_controls)settings.physical_sky_look.*control.member=UserPrefs::Get(control.key,control.fallback);
    load_cloud_settings(settings.clouds);
    load_rez_settings(settings.rez);
    // Scaling with neither method saved ran temporal antialiasing underneath; the drop-down says so.
    settings.dlss=UserPrefs::Get("graphics.dlss",true);
    settings.temporal_aa=UserPrefs::Get("graphics.temporal_aa",false) || (!settings.dlss && UserPrefs::Get("graphics.resolution_scaling",false));
    set_graphics_settings(settings);
    for (const auto& preference : toggle_preferences) {
        auto* control = kept_element(preference.control);
        if (UserPrefs::Get(preference.key,preference.default_value)) control->SetAttribute("checked","");
        else control->RemoveAttribute("checked");
    }
    if(kept_element("resolution-scaling")->HasAttribute("checked"))kept_element("aa-resolution-scaling")->SetAttribute("checked","");
    else kept_element("aa-resolution-scaling")->RemoveAttribute("checked");
    for (const auto& [id, key] : window_geometry_preferences)
        if (auto* window=dynamic_cast<UiWindow*>(kept_element(id))) window->RestoreGeometry(UserPrefs::Get(key, std::array<float,4>{}));
    restoring_preferences_ = false;
}

void Ui::apply_settings(bool animate)
{
    update_cache_button();
    update_performance_capture();
    const bool reduced_motion = kept_element("reduce-motion")->HasAttribute("checked");
    const bool opaque = kept_element("reduce-transparency")->HasAttribute("checked");
    document_->SetClass("reduced-motion",reduced_motion);
    document_->SetClass("opaque",opaque);
    // The Dev menu is for development: hidden unless Settings > Interface > Overlays shows it.
    const bool dev_menu=kept_element("show-dev-menu")->HasAttribute("checked");
    kept_element("menu-dev-item")->SetClass("gone",!dev_menu);
    apply_rlv();
    // Test scenes (ui_test_scenes.cpp): on the login screen and in the Dev menu while there are any.
    kept_element("login-scenes")->SetClass("gone",!dev_menu || test_scenes_.scenes.empty());
    kept_element("menu-dev-test-scenes")->SetClass("gone",test_scenes_.scenes.empty());
    for(const char* id:{"settings-link-costs","render-thread-row","performance-capture","performance-status","skin-debug","hair-debug","keys-developer"})if(auto* e=kept_element(id))e->SetClass("gone",!dev_menu);
    if(!dev_menu && settings_page_=="costs")select_settings_page("ambient-occlusion","graphics");
    if(settings_visible_)show_graphics_preset(graphics_settings()); // a toggle elsewhere in Settings may have left the preset
    if(!dev_menu && !kept_element("menu-dev-popup")->IsClassSet("gone")) {kept_element("menu-dev-popup")->SetClass("gone",true);sync_top_menus();}
    kept_element("inventory")->SetClass("show-dates",kept_element("inventory-show-dates")->HasAttribute("checked"));
    if (inventory_model_) inventory_model_->set_folders_by_name(kept_element("inventory-folders-by-name")->HasAttribute("checked"));
    // Friends only matters once others' nameplates are off.
    const bool others_shown=kept_element("nameplate-others")->HasAttribute("checked");
    if(auto* friends=kept_element("nameplate-friends")) {
        if(others_shown)friends->SetAttribute("disabled","");else friends->RemoveAttribute("disabled");
        friends->GetParentNode()->SetClass("unavailable",others_shown);
    }
    const bool show_fps=kept_element("show-frame-rate")->HasAttribute("checked");
    auto* graph=static_cast<UiFrameGraph*>(kept_element("fps-hud"));
    if (show_fps && !fps_visible_) graph->Clear();
    fps_visible_=show_fps;
    graph->SetClass("gone",!show_fps);
    // Whatever asked for them, the button, a key, a link or an offer kept: an object forbids the inventory (RLV).
    if (rlv_held(rlv::Behaviour::showinv)) inventory_visible_=outfits_visible_=false;
    for (const auto& [id, visible] : {std::pair{"settings",settings_visible_},std::pair{"login",test_preview_ ? login_visible_ : login_page_live_ || !hud_visible()},std::pair{"inventory",inventory_visible_},std::pair{"streaming",streaming_visible_},std::pair{"friends",friends_visible_},std::pair{"avatar-profile",profile_visible_},std::pair{"hover-height",hover_visible_},std::pair{"shape-editor",shape_visible_},std::pair{"physics-editor",physics_visible_},std::pair{"build",build_visible_},std::pair{"landmark-create",landmark_visible_},std::pair{"landmark-info",landmark_info_.visible},std::pair{"ao",ao_visible_},std::pair{"ao-firestorm",ao_firestorm_visible_},std::pair{"outfits",outfits_visible_},std::pair{"translate",translate_visible_},std::pair{"poses",poses_visible_},std::pair{"pose-studio",pose_visible_},std::pair{"radar",radar_visible_},std::pair{"groups",groups_visible_},std::pair{"environment",time_visible_},std::pair{"camera-controls",camera_controls_visible_}}) {
        auto* panel = static_cast<UiWindow*>(kept_element(id));
        if (id==std::string_view("inventory") && visible && !panel->IsOpen()) {
            if (inventory_selection_.empty()) inventory_contents_active_=false;
            inventory_prefix_.clear();
            inventory_revision_=UINT64_MAX;
            inventory_refresh_={};
            if (animate) document_->Focus();
        }
        if (!(visible && panel->IsMinimized())) panel->SetOpen(visible,animate); // a minimized window stays so
        panel->SetClass("reduced-motion",reduced_motion);
        panel->SetClass("opaque",opaque);
    }
    kept_element("dock-outfits")->SetClass("selected",outfits_visible_);
    kept_element("dock-build")->SetClass("selected",build_visible_);
    kept_element("dock-translate")->SetClass("selected",translate_visible_);
    kept_element("dock-ao")->SetClass("selected",ao_visible_);ao_dirty_=true; // its Add button follows the inventory window
    kept_element("dock-poses")->SetClass("selected",poses_visible_);
    kept_element("dock-radar")->SetClass("selected",radar_visible_);
    kept_element("radar-mini")->SetClass("gone",!radar_mini_visible_);
    kept_element("dock-groups")->SetClass("selected",groups_visible_);
    if(auto* box=kept_element("radar-mini-enabled")){if(radar_mini_visible_!=box->HasAttribute("checked")){if(radar_mini_visible_)box->SetAttribute("checked","");else box->RemoveAttribute("checked");}}
    kept_element("dock-friends")->SetClass("selected",friends_visible_);
    kept_element("dock-inventory")->SetClass("selected",inventory_visible_);
}

void Ui::open_settings()
{
    kept_element("menu-me-popup")->SetClass("gone",true);
    kept_element("menu-world-popup")->SetClass("gone",true);
    kept_element("menu-build-popup")->SetClass("gone",true);
    kept_element("menu-dev-popup")->SetClass("gone",true);
    kept_element("menu-help-popup")->SetClass("gone",true);
    settings_visible_=true;
    login_visible_=false;
    document_->Focus();
    apply_settings();
    kept_element("settings")->Focus();
}

void Ui::update_streaming()
{
    const auto now=std::chrono::steady_clock::now();
    if (!streaming_visible_ || now<next_streaming_refresh_) return;
    next_streaming_refresh_=now+std::chrono::milliseconds(250);
    const bool available=bool(assets_);
    kept_element("streaming-unavailable")->SetClass("gone",available);
    kept_element("streaming-content")->SetClass("gone",!available);
    if (!available) return;
    const auto report=assets_.report();
    const auto pipeline=assets_.stats();
    const std::pair<const char*,const streaming::AssetSummary*> groups[]{
        {"Textures",&report.textures},{"Meshes",&report.meshes},{"PBR materials",&report.materials},
        {"Legacy materials",&report.legacy},{"Animations",&report.animations}
    };
    std::string rows,failures;
    std::size_t pending=0,ready=0,failed=0,shown=0;
    const auto row=[&](const char* name,std::size_t p,std::size_t r,std::size_t f,const char* extra="") {
        return std::string("<div class=\"streaming-row ")+extra+"\"><span class=\"streaming-name\">"+name+
            "</span><span>"+std::to_string(p)+"</span><span>"+std::to_string(r)+"</span><span>"+std::to_string(f)+"</span></div>";
    };
    for(const auto& [name,summary]:groups) {
        rows+=row(name,summary->pending,summary->ready,summary->failed);
        pending+=summary->pending; ready+=summary->ready; failed+=summary->failed;
        for(const auto& failure:summary->failures) {
            failures+="<div class=\"streaming-failure\"><div>"+std::string(name)+" · <span class=\"streaming-failure-reason\">"+
                streaming_failure(failure.reason)+(failure.retryable ? " (retryable)" : "")+
                (failure.diagnostic.empty() ? "" : " \xc2\xb7 "+Rml::StringUtilities::EncodeRml(failure.diagnostic))+"</span></div><div class=\"streaming-id\">"+
                session::inventory_uuid(failure.id)+"</div></div>";
            ++shown;
        }
    }
    rows+=row("Total",pending,ready,failed,"streaming-total");
    if(rows!=streaming_rows_) {kept_element("streaming-rows")->SetInnerRML(rows);streaming_rows_=std::move(rows);}
    if(failures!=streaming_failures_) {kept_element("streaming-failures")->SetInnerRML(failures);streaming_failures_=std::move(failures);}
    kept_element("streaming-failure-section")->SetClass("gone",!failed);
    text("streaming-more",failed>shown ? std::to_string(failed-shown)+" more" : "");
    text("streaming-fetch-queued",std::to_string(pipeline.fetch_queued));
    text("streaming-fetch-active",std::to_string(pipeline.fetching));
    text("streaming-decode-queued",std::to_string(pipeline.decode_queued));
    text("streaming-decode-active",std::to_string(pipeline.decoding));
    // Script particles, stage by stage: a system that is expected and not seen shows where it stopped.
    std::string particles;
    const auto stage=[&](const char* name,const std::string& value,bool part=false) {
        particles+=std::string("<div class=\"streaming-row")+(part ? " streaming-part" : "")+"\"><span class=\"streaming-name\">"+name+
            "</span><span>"+value+"</span></div>";
    };
    const auto count=[&](const char* name,std::size_t value,bool part=false) {stage(name,std::to_string(value),part);};
    const auto& p=particle_readout_;
    if(!p.live) stage("No world","");
    else {
        count("Systems received",p.sources);count("On worn prims",p.worn,true);count("Ribbons",p.ribbons,true);
        count("Systems not readable",p.unreadable);
        count("Placed",p.placed);count("At a prim with nothing drawn",p.undrawn,true);
        count("Not placed: worn",p.lost_worn);count("Not placed: in world",p.lost_world);count("Not placed: on a HUD",p.hud);
        count("Emitting",p.emitting);
        count("Particles alive",p.particles);count("Drawn",p.drawn,true);count("Waiting for image",p.waiting,true);
        stage("Burst rate",std::to_string(std::lround(std::clamp(p.burst_rate,0.f,1.f)*100))+"%");
    }
    if(particles!=streaming_particles_) {kept_element("streaming-particles")->SetInnerRML(particles);streaming_particles_=std::move(particles);}
    const auto held=held_avatars_.empty() ? std::string("<div class=\"streaming-row\"><span class=\"streaming-name\">None</span></div>") : held_avatars_;
    if(held!=streaming_held_) {kept_element("streaming-held")->SetInnerRML(held);streaming_held_=held;}
}

void Ui::set_held_avatars(std::span<const avatar::HeldAvatar> held)
{
    if (!streaming_visible_) return;
    std::string rml;
    for(const auto& avatar:held)
        rml+="<div class=\"streaming-failure\"><div>"+Rml::StringUtilities::EncodeRml(person_name(avatar.id,avatar.name.empty() ? std::string("(name not known)") : avatar.name))+
            " · <span class=\"streaming-failure-reason\">"+Rml::StringUtilities::EncodeRml(avatar.reason)+"</span></div><div class=\"streaming-id\">"+
            session::inventory_uuid(avatar.id)+"</div></div>";
    held_avatars_=std::move(rml);
}

void Ui::text(const char* id, const std::string& value)
{
    text(kept_element(id),value);
}

void Ui::text(Rml::Element* element,const std::string& value)
{
    if (element->GetNumChildren()==1) if (auto* text=dynamic_cast<Rml::ElementText*>(element->GetFirstChild())) {
        text->SetText(value); return;
    }
    while (auto* child = element->GetFirstChild()) element->RemoveChild(child);
    element->AppendChild(document_->CreateTextNode(value));
}

void Ui::linked_text(Rml::Element* element,const std::string& value,bool interactive)
{
    bool pending=false;
    element->SetInnerRML(strings::linkify_slurls(value,link_names(),&pending,landmark_names()));
    Rml::ElementList links;element->GetElementsByClassName(links,"slurl-link");
    for(auto* link:links){
        if(interactive){link->AddEventListener("click",this);link->AddEventListener("keydown",this);}
        else {link->SetProperty("pointer-events","none");link->SetProperty("cursor","default");link->SetProperty("text-decoration","none");}
    }
    std::erase_if(pending_links_,[&](const auto& entry){return !entry.first || entry.first.get()==element;});
    if(pending) {
        if(pending_links_.size()>=256)pending_links_.erase(pending_links_.begin());
        pending_links_.emplace_back(element->GetObserverPtr(),value);
    }
}

strings::LandmarkNameLookup Ui::landmark_names() const
{
    if(!inventory_model_)return {};
    return [this](const session::Uuid& id)->std::optional<std::string> {
        if(!inventory_model_)return {};
        const auto item=inventory_model_->resolve_item(session::inventory_uuid(id));
        if(!item || (item->type!="landmark" && item->type!="3"))return {};
        return item->name.empty()?std::string{"Landmark"}:item->name;
    };
}

strings::LinkNameLookup Ui::link_names() const
{
    auto names=session_?session_->avatar_names():std::shared_ptr<session::AvatarNames>{};
    if(!names)return {};
    return [this,names](const session::Uuid& id)->std::optional<strings::LinkName> {
        if(rlv_ && person_hidden(id))return strings::LinkName{listed_name(id,{}),{}};
        auto name=names->get(id);if(!name)return {};
        return strings::LinkName{name->display_is_default?std::string{}:name->display,name->username};
    };
}

// Avatar-name link labels start as "Loading..."; re-render them once the names arrive.
void Ui::refresh_pending_links()
{
    if(pending_links_.empty())return;
    const auto now=std::chrono::steady_clock::now();
    if(now<pending_links_check_)return;
    pending_links_check_=now+std::chrono::milliseconds(500);
    const auto names=link_names();
    auto pending=std::move(pending_links_);pending_links_.clear();
    for(auto& [element,value]:pending) {
        if(!element)continue;
        bool waiting=false;strings::linkify_slurls(value,names,&waiting);
        if(waiting)pending_links_.emplace_back(std::move(element),std::move(value));
        else linked_text(element.get(),value);
    }
}

void Ui::fill_login(const SavedLogin& login)
{
    std::string password(reinterpret_cast<const char*>(login.password.data()),login.password.size());
    struct Wipe { std::string& value; ~Wipe() { if (!value.empty()) SecureZeroMemory(value.data(),value.size()); } } wipe{password};
    struct Guard { bool& value; explicit Guard(bool& flag) : value(flag) { value = true; } ~Guard() { value = false; } } guard(setting_login_fields_);
    dynamic_cast<Rml::ElementFormControlInput*>(kept_element("draft"))->SetValue(login.username);
    dynamic_cast<Rml::ElementFormControlInput*>(kept_element("password"))->SetValue(password);
}

void Ui::apply_session()
{
    using session::State;
    const bool mfa = session_state_ == State::mfa;
    const bool terms = session_state_ == State::tos || session_state_ == State::critical;
    // The entry form stays in its panel while the panel is away in transit, so it slides out and back whole.
    for (const auto& [id, visible] : {std::pair{"login-entry",!mfa && !terms},std::pair{"login-mfa",mfa},std::pair{"login-terms",terms}})
        kept_element(id)->SetClass("gone",!visible);
    apply_login_page();
    const bool hud=hud_visible();
    kept_element("hud-page")->SetClass("gone",preparing_ || !hud);
    kept_element("prepare-page")->SetClass("gone",!preparing_);
    kept_element("logout")->SetClass("gone",session_state_!=State::online);
    apply_settings();
    std::string status;
    switch (session_state_) {
        case State::offline: case State::authenticating: case State::connecting: case State::online: case State::logging_out: break;
        case State::failed:
            switch (session_failure_) {
                case session::Failure::invalid_input: status = "Check login details"; break;
                case session::Failure::rejected: status = "Login rejected"; break;
                case session::Failure::secure_connection: status = "Secure connection failed"; break;
                case session::Failure::timeout: status = "Connection timed out"; break;
                case session::Failure::disconnected: status = "Disconnected"; break;
                case session::Failure::world_overflow: status = "Update queue full"; break;
                default: status = "Connection failed"; break;
            }
            break;
        case State::mfa: case State::tos: case State::critical: break;
    }
    const auto storage_error = login_memory_.error();
    if (storage_error != LoginStorageError::none) {
        if (!status.empty()) status += " · ";
        status += storage_error == LoginStorageError::load ? "Could not load saved login" :
                  storage_error == LoginStorageError::save ? "Could not save login" : "Could not remove saved login";
    }
    text("login-status",status);
    kept_element("login-status")->SetClass("none",status.empty());
    text("challenge-text",challenge_);
}

void Ui::save_notifications()
{
    if (notifications_account_.empty()) return;
    nlohmann::json data=nlohmann::json::array();
    for (const auto& entry:notifications_) {
        const auto& n=entry.notification;
        if (n.kind==session::Notification::Kind::script_dialog || n.kind==session::Notification::Kind::script_question) continue;
        data.push_back({{"category",int(n.category)},{"kind",int(n.kind)},{"message",n.message},{"sender",session::inventory_uuid(n.sender)},
            {"transaction",session::inventory_uuid(n.transaction)},{"group",session::inventory_uuid(n.group)},{"item",session::inventory_uuid(n.item)},{"experience",session::inventory_uuid(n.experience)}, {"name",n.name},{"subject",n.subject},
            {"attachment",n.attachment},{"fee",n.fee},{"asset_type",n.asset_type},{"dialog",n.dialog},{"timestamp",n.timestamp},{"offline",n.offline},{"has_attachment",n.has_attachment},{"from_group",n.from_group}});
    }
    text("notification-status",UserPrefs::SaveForAccount(notifications_account_,"notifications",data)?"":"Notifications could not be saved");
}

void Ui::sync_notifications_account()
{
    if (!session_) return;
    const auto agent=session_->hover_height().avatar;
    if (agent==session::Uuid{}) return;
    const auto account=session::inventory_uuid(agent); if (account!=notifications_account_) load_notifications(account);
}

void Ui::load_notifications(const std::string& account)
{
    for(const auto& [group,portrait]:notification_groups_)if(portrait.ready)renderer_.remove_avatar_image(portrait.image);
    notifications_account_=account; notifications_.clear();notification_new_={};notification_groups_.clear();clear_script_dialogs();
    load_friend_favorites();load_sit_hover();
    const auto data=UserPrefs::GetForAccount(account,"notifications",nlohmann::json::array());
    if (data.is_array()) for (const auto& item:data) {
        if (notifications_.size()>=1024) break;
        try {
            session::Notification n; const int category=item.at("category").get<int>(),kind=item.at("kind").get<int>();
            if (category<0 || category>3 || kind<0 || kind>9) continue;
            n.category=session::Notification::Category(category); n.kind=session::Notification::Kind(kind); n.message=item.at("message").get<std::string>();
            n.sender=session::parse_uuid(item.value("sender",std::string{})).value_or(session::Uuid{});
            n.transaction=session::parse_uuid(item.value("transaction",std::string{})).value_or(session::Uuid{});
            n.group=session::parse_uuid(item.value("group",std::string{})).value_or(session::Uuid{});
            n.item=session::parse_uuid(item.value("item",std::string{})).value_or(session::Uuid{});
            n.experience=session::parse_uuid(item.value("experience",std::string{})).value_or(session::Uuid{});
            if(n.kind==session::Notification::Kind::script_question || n.kind==session::Notification::Kind::script_dialog)continue;
            n.name=item.value("name",std::string{}); n.subject=item.value("subject",std::string{}); n.attachment=item.value("attachment",std::string{});
            n.fee=item.value("fee",0); n.asset_type=item.value("asset_type",-1); n.dialog=item.value("dialog",std::uint8_t(0)); n.timestamp=item.value("timestamp",0u);
            n.offline=item.value("offline",false); n.has_attachment=item.value("has_attachment",false); n.from_group=item.value("from_group",false);
            if (n.message.size()>4096 || n.name.size()>255 || n.subject.size()>4096 || n.attachment.size()>4096) continue;
            if (n.kind==session::Notification::Kind::friendship && n.sender!=session::Uuid{})
                receive_direct_message({n.sender,n.name,n.message,session::DirectMessage::Kind::friendship_offer});
            notifications_.push_back({std::move(n),true});
        } catch (const nlohmann::json::exception&) { continue; }
    }
    render_notifications();
}

void Ui::update_notification_images()
{
    const auto now=std::chrono::steady_clock::now();
    std::set<session::Uuid> groups;
    for(const auto& entry:notifications_)if(entry.notification.group!=session::Uuid{})groups.insert(entry.notification.group);
    std::erase_if(notification_groups_,[&](const auto& entry){if(groups.contains(entry.first))return false;if(entry.second.ready)renderer_.remove_avatar_image(entry.second.image);return true;});
    for(const auto& group:groups)notification_groups_.try_emplace(group);
    for(const auto& profile:session_->poll_group_profiles()) {
        search_group_profile(profile);group_page_profile(profile);
        const auto it=notification_groups_.find(profile.group);if(it==notification_groups_.end())continue;
        auto& portrait=it->second;
        if(!portrait.received || portrait.asset!=profile.image) {portrait.asset=profile.image;portrait.texture={};portrait.ready=false;}
        portrait.received=true;
    }
    unsigned requests=0;bool changed=false;
    for(auto& [group,portrait]:notification_groups_) {
        if(!portrait.received && now>=portrait.retry && requests<4) {
            ++requests;session_->request_group_profile(group);portrait.retry=now+std::chrono::seconds(30);
        }
        if(portrait.received && portrait.asset!=session::Uuid{} && !portrait.texture && !portrait.ready && assets_)
            portrait.texture=assets_.request_texture(portrait.asset,{15,64,texture::Sampling::srgb_mips});
        if(portrait.texture && !portrait.ready) {
            const auto image=portrait.texture.snapshot();
            if(image.state==texture::State::ready && image.image) {
                portrait.image="notification-group-"+session::inventory_uuid(group)+".png";
                renderer_.set_avatar_image(portrait.image,image.image);portrait.ready=true;changed=true;
            }
        }
    }
    if(changed && document_) {
        Rml::ElementList icons;kept_element("notification-list")->GetElementsByClassName(icons,"notification-icon");
        for(auto* icon:icons)if(auto group=session::parse_uuid(icon->GetAttribute<Rml::String>("data-group","")))
            if(auto it=notification_groups_.find(*group);it!=notification_groups_.end())icon->SetAttribute("src",it->second.image);
    }
}

namespace {
// An asset type as a word in a sentence: "offered you a notecard", "Keep notecard".
const char* asset_type_word(std::int32_t type) {
    switch(type) {
    case 0:return "texture";case 1:return "sound";case 2:return "calling card";case 3:return "landmark";case 5:return "clothing item";case 6:return "object";
    case 7:return "notecard";case 8:return "folder";case 10:return "script";case 13:return "body part";case 20:return "animation";case 21:return "gesture";
    case 49:return "mesh";case 56:return "environment setting";case 57:return "material";default:return "item";
    }
}
std::string with_article(const std::string& word) {return (std::string_view("aeiou").find(word.front())!=std::string_view::npos ? "an " : "a ")+word;}
// An offered item as the simulator names it: in single quotes and, from a scripted object, followed by "( <SLURL of the object> )".
struct OfferedItem { std::string name,location; };
OfferedItem offered_item(std::string text) {
    const auto trim=[](std::string& value) {
        while(!value.empty() && std::isspace(static_cast<unsigned char>(value.back())))value.pop_back();
        value.erase(0,std::min(value.find_first_not_of(" \t\r\n"),value.size()));
    };
    OfferedItem out;trim(text);
    if(!text.empty() && text.back()==')')if(const auto open=text.rfind('(');open!=std::string::npos) {
        auto url=text.substr(open+1,text.size()-open-2);trim(url);
        if(session::parse_slurl(url)){out.location=std::move(url);text.erase(open);trim(text);}
    }
    if(text.size()>=2 && text.front()=='\'' && text.back()=='\'')text=text.substr(1,text.size()-2);
    out.name=std::move(text);return out;
}
// Where an object's message came from: the region sends "Region/x/y/z" with it (the reference viewer's object inspector
// puts secondlife:// before it). map_link opens the place window from a notification.
struct ObjectPlace {std::string region,slurl,map_link,label;std::array<float,3> spot{};};
std::optional<ObjectPlace> object_place(const std::string& bucket) {
    if(bucket.empty() || bucket.find("://")!=std::string::npos)return {};
    ObjectPlace out;out.slurl="secondlife://"+bucket;
    const auto place=session::parse_slurl(out.slurl);if(!place || place->region.empty())return {};
    out.region=place->region;out.spot={place->position[0],place->position[1],place->position[2]};
    std::string region;
    for(const unsigned char c:place->region) {
        if(std::isalnum(c) || c=='-' || c=='.' || c=='_' || c=='~')region+=char(c);
        else {char hex[4];std::snprintf(hex,sizeof hex,"%%%02X",c);region+=hex;}
    }
    const auto x=int(std::lround(out.spot[0])),y=int(std::lround(out.spot[1])),z=int(std::lround(out.spot[2]));
    out.map_link="secondlife:///app/worldmap/"+region+"/"+std::to_string(x)+"/"+std::to_string(y)+"/"+std::to_string(z);
    out.label=place->region+" ("+std::to_string(x)+", "+std::to_string(y)+", "+std::to_string(z)+")";
    return out;
}
bool object_message(const session::Notification& n) {
    return n.kind==session::Notification::Kind::information && n.dialog==19 && n.transaction!=session::Uuid{};
}
}

// Each tab's count is a tag beside its name, lit while something in it is new.
void Ui::render_notification_tabs()
{
    for (int i=0;i<4;++i) {
        const auto count=std::count_if(notifications_.begin(),notifications_.end(),[i](const auto& entry){return int(entry.notification.category)==i;});
        kept_element("notification-tab-"+std::to_string(i))->SetClass("selected",notification_tab_==i);
        auto* tag=kept_element("notification-count-"+std::to_string(i));
        text(tag,count>99?"99+":std::to_string(count));
        tag->SetClass("gone",count==0);tag->SetClass("new",notification_new_[std::size_t(i)]);
    }
}

void Ui::render_notifications()
{
    if (!document_) return;
    direct_dirty_=true;
    auto* badge=kept_element("notifications-count");
    text("notifications-count",notifications_.size()>99?"99+":std::to_string(notifications_.size()));
    badge->SetClass("gone",notifications_.empty());
    render_notification_tabs();
    auto* list=kept_element("notification-list"); list->SetInnerRML("");
    for (std::size_t i=notifications_.size();i>0;--i) {
        const auto& entry=notifications_[i-1]; if (int(entry.notification.category)!=notification_tab_) continue;
        auto row=document_->CreateElement("div"); row->SetClass("notification-row",true);
        row->SetClass("notification-invitation",entry.notification.kind==session::Notification::Kind::friendship || entry.notification.kind==session::Notification::Kind::group_invitation || entry.notification.kind==session::Notification::Kind::calling_card);
        // What is shown may have names and places taken out of it (RLV); what is kept, and what the buttons act on, may not.
        std::optional<session::Notification> censored;
        if(rlv_ && rlv_->any()) {
            censored=entry.notification;
            for(auto* part:{&censored->name,&censored->subject,&censored->message,&censored->attachment})*part=readable(*part);
        }
        const auto& notification=censored ? *censored : entry.notification;
        // Each row: a short plain heading saying what happened, a byline of who and where (links), the text if it adds anything, then the item and actions.
        using NoticeKind=session::Notification::Kind;
        const bool offer=notification.kind==NoticeKind::inventory_offer;
        // An inventory offer reads "<who> offered you a <type>": the agent for a person's offer, the object for a scripted one, with its owner and place below.
        const auto offered=offer?offered_item(notification.attachment.empty()?notification.message:notification.attachment):OfferedItem{};
        const std::string type_word=asset_type_word(notification.asset_type);
        const auto& name=notification.name;
        const std::string who=name.empty()?"Someone":name;
        std::string heading=!notification.subject.empty()?notification.subject:name,content=notification.message;
        const auto dialog=notification.dialog;
        if(notification.kind==NoticeKind::group_invitation)heading=name.empty()?"Group invitation":"Group invitation from "+name;
        else if(notification.kind==NoticeKind::group_notice){if(notification.subject.empty())heading="Group notice";}
        else if(notification.kind==NoticeKind::friendship)heading=who+" wants to be your friend";
        else if(notification.kind==NoticeKind::calling_card){heading=who+" offered you a calling card";content.clear();}
        else if(notification.kind==NoticeKind::friendship_ended){heading=name.empty()?"A friendship ended":"Friendship with "+name+" ended";content.clear();}
        else if(dialog==195){heading=name.empty()?"Teleport offered":"\""+name+"\" offers a teleport";content=notification.attachment;}
        else if(dialog==194){heading=name.empty()?"Web page offered":"\""+name+"\" wants to open a web page";content+="\n"+notification.attachment;}
        else if(dialog==28){heading=name.empty()?"Web page offered":name+" sent a web page";content+="\n"+notification.attachment;}
        // A scripted object's message: what it says is the heading (a short first line), and the object is named below it.
        else if(object_message(notification)) {
            const auto line=content.find('\n');const auto first=content.substr(0,line);
            if(first.empty() || first.size()>120 || first.find("://")!=std::string::npos)heading="Object message";
            else {heading=first;content=line==std::string::npos?std::string{}:content.substr(line+1);}
        }
        // The result of an offer of ours: the message is the whole sentence and starts with the name.
        else if(notification.kind==NoticeKind::information && !name.empty() && content.starts_with(name+" ") && content.size()<=160 && content.find('\n')==std::string::npos){heading=content;content.clear();}
        else if(!offer && heading.empty()) {
            // Text alone: a short line is the heading and is not repeated; longer text, or text with a link, goes below a plain label.
            static const char* labels[]={"System message","Transaction","Invitation","Group message"};
            const auto line=content.find('\n');const auto first=content.substr(0,line);
            if(first.empty() || first.size()>120 || first.find("://")!=std::string::npos)heading=labels[int(notification.category)];
            else {heading=first;content=line==std::string::npos?std::string{}:content.substr(line+1);}
        }
        if(offer){heading=std::string(dialog==9?(name.empty()?"An object":"Object \""+name+"\""):who)+" offered you "+with_article(type_word);content.clear();}
        const std::string byline=offer?(notification.dialog==9 && !notification.subject.empty()?"Owned by "+notification.subject:std::string{}):((!notification.subject.empty() || notification.kind==NoticeKind::group_notice) && !notification.name.empty()?notification.name:std::string{});
        auto icon=document_->CreateElement("img");icon->SetClass("notification-icon",true);
        icon->SetAttribute("src",notification.category==session::Notification::Category::group?"dock/people.png":notification.category==session::Notification::Category::invitations?"dm/avatar-fallback.png":"chat-bubble.png");
        if(notification.group!=session::Uuid{})icon->SetAttribute("data-group",session::inventory_uuid(notification.group));
        if(auto group=notification_groups_.find(notification.group);group!=notification_groups_.end())icon->SetAttribute("src",group->second.image);
        row->AppendChild(std::move(icon));
        auto column=document_->CreateElement("div");column->SetClass("notification-content",true);
        auto* content_ptr=column.get();
        auto head=document_->CreateElement("div"); head->SetClass("notification-row-head",true);
        // The person behind the notification, when it comes from one (not an object, a group or the system): their name opens their profile.
        session::Uuid person{};
        std::string person_name=notification.name;
        // A scripted object's offer: its sender is the object's owner, named in the "Owned by" line.
        const bool owner_offer=offer && notification.dialog==9;
        if(owner_offer && !notification.subject.empty() && notification.sender!=session::Uuid{}){person=notification.sender;person_name=notification.subject;}
        else {
            const bool human=notification.kind==NoticeKind::group_notice || notification.kind==NoticeKind::friendship || notification.kind==NoticeKind::calling_card ||
                notification.kind==NoticeKind::friendship_ended || (offer && notification.dialog!=9) ||
                (notification.kind==NoticeKind::information && (notification.dialog==5 || notification.dialog==6 || notification.dialog==10 || notification.dialog==11 || notification.dialog==39 || notification.dialog==40));
            if(human && !notification.name.empty() && notification.sender!=session::Uuid{} && notification.sender!=notification.group)person=notification.sender;
        }
        const auto person_link=[&](const std::string& text) {
            auto span=document_->CreateElement("span");span->SetClass("notification-person",true);
            span->SetAttribute("data-id",session::inventory_uuid(person));span->SetAttribute("data-name",person_name);span->SetAttribute("title","View profile");
            span->AppendChild(document_->CreateTextNode(text));return span;
        };
        auto title=document_->CreateElement("button"); title->SetClass("notification-row-title",true); title->SetAttribute("data-index",int(i-1));
        if(const auto at=heading.find(person_name);person!=session::Uuid{} && !owner_offer && !person_name.empty() && at!=std::string::npos) {
            if(at)title->AppendChild(document_->CreateTextNode(heading.substr(0,at)));
            title->AppendChild(person_link(person_name))->AddEventListener("click",this);
            if(heading.size()>at+person_name.size())title->AppendChild(document_->CreateTextNode(heading.substr(at+person_name.size())));
        } else title->AppendChild(document_->CreateTextNode(heading));
        auto* title_ptr=head->AppendChild(std::move(title)); title_ptr->AddEventListener("click",this);
        title_ptr->SetAttribute("aria-expanded",entry.expanded?"true":"false");
        if(notification.timestamp) {
            const auto now=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            const auto age=std::max<int64_t>(0,now-notification.timestamp);
            auto time=document_->CreateElement("span");time->SetClass("notification-time",true);
            time->AppendChild(document_->CreateTextNode(age<60?"now":age<3600?std::to_string(age/60)+"m":age<86400?std::to_string(age/3600)+"h":std::to_string(age/86400)+"d"));head->AppendChild(std::move(time));
        }
        auto close=document_->CreateElement("button"); close->SetClass("notification-row-close",true); close->SetAttribute("data-index",int(i-1)); close->SetAttribute("title","Delete notification"); if(entry.pending)close->SetAttribute("disabled",""); close->AppendChild(document_->CreateTextNode("×"));
        auto* close_ptr=head->AppendChild(std::move(close)); close_ptr->AddEventListener("click",this); content_ptr->AppendChild(std::move(head));
        if(!byline.empty() || !offered.location.empty()) {
            auto sender=document_->CreateElement("div");sender->SetClass("notification-sender",true);
            if(person!=session::Uuid{} && byline==person_name)sender->AppendChild(person_link(byline))->AddEventListener("click",this);
            else if(owner_offer && person!=session::Uuid{} && byline=="Owned by "+person_name) {sender->AppendChild(document_->CreateTextNode("Owned by "));sender->AppendChild(person_link(person_name))->AddEventListener("click",this);}
            else if(!byline.empty())sender->AppendChild(document_->CreateTextNode(byline));
            // Where the offering object is: a location link, not the raw address the simulator appends to the item's name.
            if(!offered.location.empty()) {
                if(!byline.empty())sender->AppendChild(document_->CreateTextNode(" · "));
                auto place=document_->CreateElement("span");place->SetClass("notification-place",true);linked_text(place.get(),offered.location);sender->AppendChild(std::move(place));
            }
            content_ptr->AppendChild(std::move(sender));
        }
        if(object_message(notification)) {
            auto line=document_->CreateElement("div");line->SetClass("notification-sender",true);
            auto link=document_->CreateElement("span");link->SetClass("notification-object",true);link->SetAttribute("data-index",int(i-1));
            link->AppendChild(document_->CreateTextNode(name.empty()?"Unnamed object":name));
            auto* element=line->AppendChild(std::move(link));element->AddEventListener("click",this);element->AddEventListener("mousedown",this);
            content_ptr->AppendChild(std::move(line));
            if(entry.object_info) {
                // Its owner (a person or a group) and where it is, as links: a profile, and the place window.
                std::string info;
                if(notification.sender!=session::Uuid{}) {
                    const auto owner=session::inventory_uuid(notification.sender);
                    if(notification.from_group) {
                        const auto group=session_ ? session_->group_name(notification.sender) : std::nullopt;
                        info="Owned by [secondlife:///app/group/"+owner+"/about "+(group && !group->empty() ? *group : std::string("a group"))+"]";
                    } else info="Owned by secondlife:///app/agent/"+owner+"/about";
                }
                if(const auto place=object_place(notification.attachment))info+=(info.empty()?"":" · ")+std::string("[")+place->map_link+" "+place->label+"]";
                auto details=document_->CreateElement("div");details->SetClass("notification-sender",true);
                auto* shown=content_ptr->AppendChild(std::move(details));linked_text(shown,info.empty()?"Its owner and place are unknown":info);
            }
        }
        // The group a notification concerns, by name: a link to its profile.
        if(notification.group!=session::Uuid{}) {
            const auto group_name=session_ ? session_->group_name(notification.group) : std::nullopt;
            auto line=document_->CreateElement("div");line->SetClass("notification-sender",true);
            auto link=document_->CreateElement("span");link->SetClass("notification-group",true);
            link->SetAttribute("data-group",session::inventory_uuid(notification.group));link->SetAttribute("title","View group");
            link->AppendChild(document_->CreateTextNode(group_name && !group_name->empty() ? *group_name : std::string("Group")));
            line->AppendChild(std::move(link))->AddEventListener("click",this);content_ptr->AppendChild(std::move(line));
        }
        // Block, for an offer or for what an object sent.
        const auto add_block=[&](Rml::Element* actions) {
            if(entry.pending || (offer && dialog==4 && notification.sender==session::Uuid{}) || (offer && dialog==9 && notification.name.empty()))return;
            auto button=document_->CreateElement("button");button->SetClass("notification-block",true);button->SetAttribute("data-index",int(i-1));
            button->AppendChild(document_->CreateTextNode("Block"));actions->AppendChild(std::move(button))->AddEventListener("click",this);
        };
        {
            auto body=document_->CreateElement("div"); body->SetClass("notification-body",true);body->SetClass("collapsed",!entry.expanded && notification.kind!=session::Notification::Kind::script_question);
            if(!content.empty()) {linked_text(body.get(),content); content_ptr->AppendChild(std::move(body));}
            if (dialog==28 || dialog==194 || dialog==195) {
                auto actions=document_->CreateElement("div");actions->SetClass("notification-item-actions",true);
                auto button=document_->CreateElement("button");button->SetClass(dialog==195?"notification-teleport":"notification-open-url",true);button->SetClass("notification-primary",true);
                button->SetAttribute("data-index",int(i-1));button->AppendChild(document_->CreateTextNode(dialog==195?"Teleport":"Open page"));
                actions->AppendChild(std::move(button))->AddEventListener("click",this);
                if(dialog==194)add_block(actions.get());
                content_ptr->AppendChild(std::move(actions));
            }
            if(notification.kind==NoticeKind::information && dialog==19 && notification.transaction!=session::Uuid{}) {
                auto actions=document_->CreateElement("div");actions->SetClass("notification-item-actions",true);add_block(actions.get());content_ptr->AppendChild(std::move(actions));
            }
            if(entry.notification.kind==session::Notification::Kind::experience_permission) {
                auto actions=document_->CreateElement("div");actions->SetClass("notification-item-actions",true);
                for(int choice=0;choice<3;++choice) {
                    auto button=document_->CreateElement("button");button->SetClass("notification-response",true);button->SetAttribute("data-index",int(i-1));button->SetAttribute("data-choice",choice);
                    if(entry.pending)button->SetAttribute("disabled","");
                    button->AppendChild(document_->CreateTextNode(choice==0?"Allow experience":choice==1?"Block experience":"Forget experience"));auto* element=actions->AppendChild(std::move(button));element->AddEventListener("click",this);
                }
                content_ptr->AppendChild(std::move(actions));
            }
            if (entry.notification.kind==session::Notification::Kind::calling_card || entry.notification.kind==session::Notification::Kind::friendship || entry.notification.kind==session::Notification::Kind::group_invitation || (entry.notification.kind==session::Notification::Kind::group_notice && entry.notification.has_attachment) || entry.notification.kind==session::Notification::Kind::inventory_offer) {
                auto actions=document_->CreateElement("div"); actions->SetClass("notification-item-actions",true);
                if(notification.has_attachment || notification.kind==session::Notification::Kind::inventory_offer) {
                    actions->SetClass("notification-attachment",true);
                    session::InventoryItem item;item.type=std::to_string(notification.asset_type);
                    auto image=document_->CreateElement("img");image->SetAttribute("src",inventory_item_icon(item));actions->AppendChild(std::move(image));
                    auto label=document_->CreateElement("span");label->SetClass("notification-attachment-name",true);label->AppendChild(document_->CreateTextNode(offer?(offered.name.empty()?"Unnamed "+type_word:offered.name):notification.attachment.empty()?"Attachment":notification.attachment));actions->AppendChild(std::move(label));
                }
                for (bool accept:{true,false}) {
                    auto button=document_->CreateElement("button"); button->SetClass("notification-response",true); button->SetAttribute("data-index",int(i-1)); button->SetAttribute("data-accept",accept);button->SetClass("notification-primary",accept);
                    if (entry.pending) button->SetAttribute("disabled","");
                    const auto label=accept?(entry.notification.kind==session::Notification::Kind::group_invitation?(entry.notification.fee>0?"Join (L$"+std::to_string(entry.notification.fee)+")":"Join"):((entry.notification.kind==session::Notification::Kind::friendship || entry.notification.kind==session::Notification::Kind::calling_card)?"Accept":"Keep "+type_word)):"Decline";
                    button->AppendChild(document_->CreateTextNode(label)); auto* element=actions->AppendChild(std::move(button)); element->AddEventListener("click",this);
                }
                if (offer) add_block(actions.get());
                if (entry.notification.experience!=session::Uuid{}) {
                    auto button=document_->CreateElement("button");button->SetClass("notification-response",true);button->SetAttribute("data-index",int(i-1));button->SetAttribute("data-block-experience",true);
                    if(entry.pending)button->SetAttribute("disabled","");
                    button->AppendChild(document_->CreateTextNode("Block experience"));auto* element=actions->AppendChild(std::move(button));element->AddEventListener("click",this);
                }
                content_ptr->AppendChild(std::move(actions));
            }
        }
        if(!entry.status.empty()) {
            auto status=document_->CreateElement("div");status->SetClass("notification-entry-status",true);status->AppendChild(document_->CreateTextNode(entry.status));content_ptr->AppendChild(std::move(status));
        }
        row->AppendChild(std::move(column));
        list->AppendChild(std::move(row));
    }
}

void Ui::bind_emoji(Rml::Element* control)
{
    const std::pair<const char*,const char*> emojis[]{
        {"😀","Grinning face"},{"😂","Tears of joy"},{"😊","Smiling face"},{"😍","Heart eyes"},
        {"😎","Sunglasses"},{"😢","Crying face"},{"👍","Thumbs up"},{"👋","Waving hand"},
        {"🎉","Party popper"},{"🔥","Fire"},{"💜","Purple heart"},{"🤔","Thinking face"},
    };
    auto* document=control->GetOwnerDocument();
    control->GetChild(0)->AddEventListener("click",this);
    auto* picker=control->GetChild(1);
    for (const auto& [glyph,label]:emojis) {
        auto option=document->CreateElement("button");
        option->SetClassNames("flat emoji-option");
        option->SetAttribute("data-emoji",glyph);
        option->SetAttribute("title",label);
        option->SetAttribute("aria-label",label);
        option->AppendChild(document->CreateTextNode(glyph));
        picker->AppendChild(std::move(option))->AddEventListener("click",this);
    }
}

void Ui::create_direct_window(const session::Uuid& peer,DirectConversation& conversation)
{
    const auto id=session::inventory_uuid(peer);
    const auto suffix="-"+id;
    auto* host=kept_element("dm-live-windows");
    if (auto* closed=host->GetElementById("dm-live"+suffix)) host->RemoveChild(closed);
    auto clone=kept_element("dm-live")->Clone();
    auto* window=static_cast<UiWindow*>(clone.get());
    window->SetId("dm-live"+suffix);
    window->SetAttribute("data-dm-peer",id);
    for (const char* control:{"dm-live-draft","dm-live-history","dm-live-status","dm-live-typing","dm-emoji","dm-live-send",
         "dm-view-profile","dm-teleport-offer","dm-teleport-request","dm-invitation","dm-invitation-label","dm-invitation-accept","dm-invitation-decline",
         "dm-add-friend","dm-add-person","dm-friend-request","dm-friend-accept","dm-friend-decline","dm-translate","dm-more","dm-more-menu","dm-zoom","dm-pay","dm-block"}) {
        window->GetElementById(control)->SetId(std::string(control)+suffix);
    }
    host->AppendChild(std::move(clone));
    conversation.window=window;
    auto* draft=text_field(dm_control(window,"dm-live-draft"));
    draft->SetValue(conversation.draft);fit_direct_draft(draft);
    draft->SetAttribute("data-placeholder",draft->GetAttribute<Rml::String>("placeholder",""));
    for (const char* event:{"change","focus","blur"}) draft->AddEventListener(event,this);
    auto* emoji=dm_control(window,"dm-emoji");
    emoji->SetAttribute("data-input",draft->GetId());
    bind_emoji(emoji);
    for (const char* control:{"dm-live-send","dm-view-profile","dm-teleport-offer","dm-teleport-request","dm-invitation-accept","dm-invitation-decline",
                             "dm-add-friend","dm-add-person","dm-friend-accept","dm-friend-decline","dm-more","dm-zoom","dm-pay","dm-block"})
        dm_control(window,control)->AddEventListener("click",this);
    // Inventory dropped on the window is offered to the person (ui_give_pay.cpp).
    for (const char* event:{"dragover","dragout","dragdrop"}) window->AddEventListener(event,this);
    for (const char* event:{"windowclose","windowaction","mousedown"}) window->AddEventListener(event,this);
    {
        auto* history=dm_control(window,"dm-live-history");
        for (const char* event:{"mousedown","dragstart","drag","dragend","mouseup"}) history->AddEventListener(event,this);
        history->AddEventListener("click",this,true); // before a link in it, to keep a drag from following it
    }
    window->SetSoundCallback([this](bool open) { if (ui_sound_) ui_sound_(open?UiSound::window_open:UiSound::window_close); });
    bind_direct_translate(peer,window);
    if (!conversation.opened) {
        const auto count=std::count_if(direct_messages_.begin(),direct_messages_.end(),[](const auto& item){return item.second.opened;});
        conversation.cascade_offset=24*(count%5);
    }
    const auto offset=conversation.cascade_offset;
    if (offset) {
        const float dp=context_->GetDensityIndependentPixelRatio();
        window->SetProperty("top",std::to_string(std::clamp(float(height_)/dp-550.f,100.f,100.f+offset))+"dp");
        if (width_/dp>700.f) window->SetProperty("left",std::to_string(24+offset)+"dp");
    }
}

void Ui::clear_direct_messages()
{
    auto* host=kept_element("dm-live-windows");
    // All but the windows they are cloned from.
    for (int i=host->GetNumChildren()-1;i>=0;--i) if (auto* child=host->GetChild(i);child->HasAttribute("data-dm-peer") || child->HasAttribute("data-room")) host->RemoveChild(child);
    direct_messages_.clear();clear_group_chats();
    clear_link_previews();
    direct_dirty_=false;
    render_direct_messages();
}

void Ui::render_direct_messages()
{
    if (!document_) return;
    auto* chips=kept_element("dm-live-chiclets");
    if (!chips) return;
    chips->SetInnerRML("");
    for (const auto& [id,conversation] : direct_messages_) {
        auto button=document_->CreateElement("button"); button->SetClass("dm-chiclet",true);
        button->SetClass("active",conversation.window && conversation.window->IsOpen());
        button->SetAttribute("data-id",session::inventory_uuid(id)); button->SetAttribute("title",listed_name(id,conversation.name));
        auto portrait=document_->CreateElement("span"); portrait->SetClass("dm-chiclet-portrait",true);
        auto image=document_->CreateElement("img"); image->SetAttribute("src",person_hidden(id)?std::string("dm/avatar-fallback.png"):conversation.image); portrait->AppendChild(std::move(image)); button->AppendChild(std::move(portrait));
        if (conversation.unread) {
            auto badge=document_->CreateElement("span"); badge->SetClass("dm-unread",true);
            badge->AppendChild(document_->CreateTextNode(conversation.unread>99?"99+":std::to_string(conversation.unread))); button->AppendChild(std::move(badge));
        }
        auto* chip=chips->AppendChild(std::move(button)); chip->AddEventListener("click",this);
    }
    render_room_chiclets(chips);
    const auto self=session_?session_->hover_height().avatar:session::Uuid{};
    for (auto& [peer,conversation]:direct_messages_) {
        auto* window=conversation.window;
        if (!window) continue;
        const auto shown_name=listed_name(peer,conversation.name),shown_image=person_hidden(peer)?std::string("dm/avatar-fallback.png"):conversation.image;
        if (window->GetAttribute<Rml::String>("title","")!=shown_name) window->SetAttribute("title",shown_name);
        if (window->GetAttribute<Rml::String>("icon","")!=shown_image) window->SetAttribute("icon",shown_image);
        const auto* friend_request=incoming_friend_request(peer);
        dm_control(window,"dm-add-friend")->SetClass("gone",peer==self || is_friend(peer));
        dm_control(window,"dm-friend-request")->SetClass("gone",!friend_request);
        for (const auto* control:{"dm-friend-accept","dm-friend-decline"}) {
            auto* button=dm_control(window,control);
            if (friend_request && friend_request->pending) button->SetAttribute("disabled","");
            else button->RemoveAttribute("disabled");
        }
        dm_control(window,"dm-invitation")->SetClass("gone",!conversation.invitation);
        if (conversation.invitation) {
            const bool request=conversation.invitation->kind==session::DirectMessage::Kind::teleport_request;
            text(dm_control(window,"dm-invitation-label"),request?"Teleport request":"Teleport offer");
            text(dm_control(window,"dm-invitation-accept"),request?"Send offer":"Teleport");
        }
        if (conversation.rendered_messages==conversation.messages.size()) continue;
        remember_direct_scroll(conversation);
        auto* history=dm_control(window,"dm-live-history");
        for (;conversation.rendered_messages<conversation.messages.size();++conversation.rendered_messages) {
            const auto& [outgoing,message]=conversation.messages[conversation.rendered_messages];
            auto row=document_->CreateElement("div"); row->SetClass("dm-row",true); row->SetClass(outgoing?"outgoing":"incoming",true);
            const bool past=conversation.rendered_messages<conversation.history;
            row->SetClass("past",past);
            // The saved history ends with a rule; what follows is this session's.
            if (past && conversation.rendered_messages+1==conversation.history) row->SetAttribute("data-rule-after","1");
            if (conversation.notices.contains(conversation.rendered_messages)) {
                row->SetClass("incoming",false); row->SetClass("notice",true);
                auto line=document_->CreateElement("div"); line->SetClass("dm-notice",true); line->SetAttribute("data-msg",int(conversation.rendered_messages)); line->AppendChild(document_->CreateTextNode(readable(message)));
                row->AppendChild(std::move(line)); history->AppendChild(std::move(row)); continue;
            }
            auto bubble=document_->CreateElement("prism-chat-bubble"); bubble->SetClass("dm-message",true); bubble->SetAttribute("data-msg",int(conversation.rendered_messages)); bubble->SetClass(outgoing?"outgoing":"incoming",true);
            if (const auto original=conversation.originals.find(conversation.rendered_messages);original!=conversation.originals.end()) {
                // Sent as a translation: the translation, then what was typed in its own colour.
                auto sent=document_->CreateElement("span"); linked_text(sent.get(),message); bubble->AppendChild(std::move(sent));
                auto typed=document_->CreateElement("span"); typed->SetClass("dm-original",true);
                typed->AppendChild(document_->CreateTextNode(" ("+original->second+")")); bubble->AppendChild(std::move(typed));
            } else linked_text(bubble.get(),message);
            if (const auto translation=conversation.translations.find(conversation.rendered_messages);translation!=conversation.translations.end())
                add_direct_translation(bubble.get(),translation->second);
            auto previews=link_preview_row(peer,outgoing,*bubble);
            // When it came, beside the bubble while the pointer is over it.
            auto& when=conversation.times[conversation.rendered_messages];
            if (!when) when=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            auto stamp=document_->CreateElement("span"); stamp->SetClass("dm-time",true);
            {
                const std::time_t seconds=std::time_t(when),today=std::time(nullptr);std::tm at{},now_tm{};localtime_s(&at,&seconds);localtime_s(&now_tm,&today);
                char buffer[32];
                std::strftime(buffer,sizeof(buffer),at.tm_year==now_tm.tm_year && at.tm_yday==now_tm.tm_yday ? "%H:%M" : at.tm_year==now_tm.tm_year ? "%b %d, %H:%M" : "%b %d %Y, %H:%M",&at);
                stamp->AppendChild(document_->CreateTextNode(buffer));
            }
            const bool rule_after=row->HasAttribute("data-rule-after");
            if (outgoing) row->AppendChild(std::move(stamp));
            row->AppendChild(std::move(bubble));
            if (!outgoing) row->AppendChild(std::move(stamp));
            history->AppendChild(std::move(row));
            if (previews) history->AppendChild(std::move(previews));
            if (rule_after) {auto rule=document_->CreateElement("div"); rule->SetClass("dm-history-rule",true); history->AppendChild(std::move(rule));}
        }
        // Following the end: the oldest rows are out of layout from the start (fold_direct_history), so opening a long
        // conversation does not lay all of it out first.
        if (conversation.scroll_at_bottom)
            for (constexpr int kept=60;conversation.folded<history->GetNumChildren()-kept;++conversation.folded)
                history->GetChild(conversation.folded)->SetClass("dm-folded",true);
        conversation.scroll_pending=true;
    }
}
// An incoming message's translation into the viewer's language, after its text in its own colour.
void Ui::add_direct_translation(Rml::Element* bubble,const std::string& translation)
{
    auto span=document_->CreateElement("span"); span->SetClass("dm-translation",true);
    span->AppendChild(document_->CreateTextNode(" "+translation)); bubble->AppendChild(std::move(span));
}
void Ui::remember_direct_scroll(ChatView& conversation)
{
    if (conversation.scroll_pending || !conversation.window->IsOpen()) return;
    auto* history=dm_control(conversation.window,"dm-live-history");
    if (history->GetClientHeight()<=0.f) return;
    conversation.scroll=history->GetScrollTop();
    // Still following the last text in (it can grow for a few frames after it is placed): at the bottom, whatever a
    // measure taken while it grows says. Otherwise within a few pixels of the end counts.
    if (std::chrono::steady_clock::now()<conversation.stick_until && conversation.scroll_at_bottom) return;
    conversation.scroll_at_bottom=history->GetScrollHeight()-history->GetClientHeight()-conversation.scroll<=8.f;
}
void Ui::finish_direct_layout()
{
    if (!document_) return;
    auto* host=kept_element("dm-live-windows");
    for (int i=host->GetNumChildren()-1;i>=0;--i) {
        auto* window=host->GetChild(i);
        if (window->IsClassSet("dm-closed")) host->RemoveChild(window);
    }
    const auto finish=[&](ChatView& conversation) {
        auto* window=conversation.window;
        if (!window || !window->IsOpen()) return;
        // A resize or a new message may have moved the text: the selection's boxes are placed again after a layout of the
        // window. On every frame, the search for the history's bubbles was 4% of the main thread (2026-12-20).
        if (conversation.sel_anchor && conversation.sel_painted_layout!=window->LayoutSerial()) {
            conversation.sel_painted_layout=window->LayoutSerial(); paint_direct_selection(conversation);
        }
        if (conversation.scroll_pending) {
            auto* history=dm_control(window,"dm-live-history");
            if (history->GetClientHeight()>0.f) {
                history->SetScrollTop(conversation.scroll_at_bottom?history->GetScrollHeight():conversation.scroll);
                conversation.scroll_pending=false;
                if (conversation.scroll_at_bottom) conversation.stick_until=std::chrono::steady_clock::now()+std::chrono::milliseconds(700);
            }
        } else if (conversation.scroll_at_bottom && std::chrono::steady_clock::now()<conversation.stick_until) {
            auto* history=dm_control(window,"dm-live-history");
            history->SetScrollTop(history->GetScrollHeight());
        }
        fold_direct_history(conversation);
        if (conversation.focus_pending && (!window->IsClassSet("opening") || window->IsClassSet("revealing"))) {
            if (dm_control(window,"dm-live-draft")->Focus(true)) conversation.focus_pending=false;
        }
    };
    for (auto& [peer,conversation]:direct_messages_) finish(conversation);
    for (auto& [id,room]:group_chats_) finish(room);
}
// After the layout: rows far above the view leave it while the history follows its end, and older ones come back,
// a few at a time, as it is scrolled near its top.
void Ui::fold_direct_history(ChatView& conversation)
{
    auto* history=dm_control(conversation.window,"dm-live-history");
    const float client=history->GetClientHeight();
    if (client<=0.f) return;
    const int rows=history->GetNumChildren();
    conversation.folded=std::min(conversation.folded,rows);
    if (conversation.reveal_height>=0.f) {
        // Rows came back above in this layout: what was in view stays there.
        history->SetScrollTop(history->GetScrollTop()+history->GetScrollHeight()-conversation.reveal_height);
        conversation.reveal_height=-1.f;
        return;
    }
    const float top=history->GetScrollTop();
    if (conversation.folded>0 && top<client) {
        const int from=std::max(0,conversation.folded-40);
        for (int i=from;i<conversation.folded;++i) history->GetChild(i)->SetClass("dm-folded",false);
        conversation.folded=from;conversation.reveal_height=history->GetScrollHeight();
        return;
    }
    // At the end, rows more than three views above leave the layout; the layout keeps the scroll at the end.
    if (history->GetScrollHeight()-client-top>8.f) return;
    const float limit=history->GetAbsoluteOffset(Rml::BoxArea::Border).y-3.f*client;
    for (;conversation.folded<rows-1;++conversation.folded) {
        auto* row=history->GetChild(conversation.folded);
        if (row->GetAbsoluteOffset(Rml::BoxArea::Border).y+row->GetBox().GetSize(Rml::BoxArea::Border).y>=limit) break;
        row->SetClass("dm-folded",true);
    }
}
void Ui::open_direct_message(const session::Uuid& peer,const std::string& name,bool focus_input)
{
    if (peer==session::Uuid{}) return;
    if (!rlv_may_open(peer)) {refuse_rlv("Message"); return;}
    if (!direct_messages_.contains(peer)) if (const auto* request=incoming_friend_request(peer)) {
        const auto& n=request->notification;
        receive_direct_message({n.sender,n.name,n.message,session::DirectMessage::Kind::friendship_offer});
    }
    auto [opened_it,created]=direct_messages_.try_emplace(peer);
    auto& conversation=opened_it->second;
    if (created) load_direct_history(peer,conversation);
    if (conversation.offer_only && (!rlv_ || rlv::may_start_im(*rlv_,peer))) conversation.offer_only=false;
    if (conversation.name.empty()) conversation.name=real_name(peer,name);
    if (!conversation.window) create_direct_window(peer,conversation);
    auto* window=conversation.window;
    const bool animate=!conversation.opened;
    if (!window->IsOpen() && !animate && ui_sound_) ui_sound_(UiSound::window_open);
    if (window->IsOpen()) window->Focus();
    else {
        window->SetOpen(true,animate);
        conversation.scroll_pending=true;
    }
    conversation.opened=true;
    conversation.unread=0;
    conversation.focus_pending=focus_input;
    if (focus_input) for (auto& [other_id,other]:direct_messages_)
        if (other_id!=peer) other.focus_pending=false;
    if (focus_input) for (auto& [id,room]:group_chats_) room.focus_pending=false;
    direct_dirty_=true;
}
void Ui::send_direct_message(const session::Uuid& peer)
{
    auto it=direct_messages_.find(peer);
    if (it==direct_messages_.end()) return;
    auto& conversation=it->second;
    auto* input=text_field(dm_control(conversation.window,"dm-live-draft"));
    auto value=input->GetValue();
    // Blank lines around the message are dropped; a message of nothing but them is not sent.
    while (!value.empty() && (value.back()=='\n' || value.back()==' ')) value.pop_back();
    while (!value.empty() && value.front()=='\n') value.erase(value.begin());
    if (value.empty()) return;
    auto* status=dm_control(conversation.window,"dm-live-status");
    // The composer is greyed by the next frame; a line sent before that, or not sent by it, stops here.
    if (rlv_ && (!rlv::may_send_im(*rlv_,peer) || (conversation.offer_only && !rlv::may_start_im(*rlv_,peer)))) { text(status,std::string(session::gate_refusal)); return; }
    if (session_ && translate_outgoing_dm(peer,value)) {
        stop_direct_typing(peer,conversation); input->SetValue(""); fit_direct_draft(input); text(status,"Translating…"); return;
    }
    if (!session_ || !session_->send_direct_message(peer,value)) { text(status,"Message not sent"); return; }
    stop_direct_typing(peer,conversation);
    if (ui_sound_) ui_sound_(UiSound::dm_send);
    conversation.messages.emplace_back(true,value);
    // Answering goes to the end of the conversation, wherever it was scrolled.
    conversation.scroll_at_bottom=true;conversation.stick_until=std::chrono::steady_clock::now()+std::chrono::milliseconds(700);
    input->SetValue("");fit_direct_draft(input);
    text(status,"");
    render_direct_messages();
}
void Ui::fit_direct_draft(Rml::Element* draft)
{
    auto* field=text_field(draft);if (!field) return;
    const auto value=field->GetValue();
    const auto lines=std::clamp<std::ptrdiff_t>(std::count(value.begin(),value.end(),'\n')+1,1,6);
    // In dp, from direct-message.rcss (18dp lines, 12dp of padding and border), so it is right before the first layout too.
    if (lines==1) draft->RemoveProperty("height");
    else draft->SetProperty("height",std::to_string(12+18*lines)+"dp");
}
void Ui::stop_direct_typing(const session::Uuid& peer,DirectConversation& conversation)
{
    conversation.typing_edit={};
    if (conversation.typing_sent!=std::chrono::steady_clock::time_point{}) {
        if (session_) session_->set_direct_typing(peer,false);
        conversation.typing_sent={};
    }
}
void Ui::update_direct_typing()
{
    using namespace std::chrono_literals;
    const auto now=std::chrono::steady_clock::now();
    for (auto& [peer,conversation]:direct_messages_) {
        auto* window=conversation.window;
        if (!window) continue;
        auto* indicator=dm_control(window,"dm-live-typing");
        const bool remote=window->IsOpen() && conversation.remote_typing_until>now;
        indicator->SetClass("visible",remote);
        if (remote) text(indicator->GetChild(0),listed_name(peer,conversation.name)+" is typing ");
        const bool local=window->IsOpen() && now-conversation.typing_edit<3s;
        if (!local) stop_direct_typing(peer,conversation);
        else if (now-conversation.typing_sent>=4s && session_ && session_->set_direct_typing(peer,true))
            conversation.typing_sent=now;
    }
}
bool Ui::direct_message_event(Rml::Event& event)
{
    auto* current=event.GetCurrentElement();
    const auto peer=dm_peer(current);
    if (!peer) return false;
    auto it=direct_messages_.find(*peer);
    if (it==direct_messages_.end()) return false;
    auto& conversation=it->second;
    auto* window=conversation.window;
    if (current->GetOwnerDocument()!=document_ || !window) return false;
    if (current==dm_control(window,"dm-live-history") && direct_selection_event(event,conversation,current)) return true;
    const auto type=event.GetType();
    if (current==window && (type=="dragover" || type=="dragout" || type=="dragdrop")) return direct_drop_event(event,*peer,conversation);
    if (current==window) {
        if (type=="mousedown") {
            for (auto& [other_id,other]:direct_messages_) if (other_id!=*peer) other.focus_pending=false;
            for (auto& [id,room]:group_chats_) room.focus_pending=false;
            if (conversation.unread) {
                conversation.unread=0;
                direct_dirty_=true;
            }
        } else if (type=="windowaction") {
            remember_direct_scroll(conversation);
            window->SetOpen(false);
            conversation.focus_pending=false;
            stop_direct_typing(*peer,conversation);
            direct_dirty_=true;
        } else if (type=="windowclose") {
            stop_direct_typing(*peer,conversation);
            if (conversation.portrait_set) renderer_.remove_avatar_image(conversation.image);
            // The close event is still running on this window. Remove it after dispatch.
            window->SetClass("dm-closed",true);
            direct_messages_.erase(it);
            render_direct_messages();
        }
        return true;
    }
    const auto& id=current->GetId();
    if (id.starts_with("dm-live-draft-")) {
        if (type=="focus") current->RemoveAttribute("placeholder");
        if (type=="blur") current->SetAttribute("placeholder",current->GetAttribute<Rml::String>("data-placeholder",""));
        if (type=="change") fit_direct_draft(current);
        if (type=="blur" || text_field(current)->GetValue().empty())
            stop_direct_typing(*peer,conversation);
        else if (type=="change" && context_->GetFocusElement()==current && window->IsOpen())
            conversation.typing_edit=std::chrono::steady_clock::now();
        return true;
    }
    if (type!="click" || current->HasAttribute("disabled")) return true;
    auto* status=dm_control(window,"dm-live-status");
    if (id.starts_with("dm-live-send-")) send_direct_message(*peer);
    else if (id.starts_with("dm-view-profile-")) open_profile(*peer,conversation.name);
    else if (id.starts_with("dm-more-") && !id.starts_with("dm-more-menu-")) {
        auto* menu=dm_control(window,"dm-more-menu");menu->SetClass("gone",!menu->IsClassSet("gone"));
        text(dm_control(window,"dm-block"),is_blocked(*peer)?"Unblock":"Block");
        // Zoom In only while they are drawn nearby (the radar's avatars).
        const bool nearby=zoom_avatar_ && !rlv_held(rlv::Behaviour::shownearby) && std::any_of(radar_avatars_.begin(),radar_avatars_.end(),[&](const RadarAvatar& avatar){return avatar.id==*peer;});
        dm_control(window,"dm-zoom")->SetClass("gone",!nearby || !camera_focus_allowed());
    }
    else if (id.starts_with("dm-block-")) {
        dm_control(window,"dm-more-menu")->SetClass("gone",true);
        // Blocking closes the conversation: nothing more comes from them.
        toggle_block(*peer,conversation.name,[this,person=*peer](bool blocked) {
            if (!blocked) return;
            if (const auto it=direct_messages_.find(person);it!=direct_messages_.end() && it->second.window) {
                auto* closing=it->second.window;closing->SetOpen(false);closing->DispatchEvent("windowclose",{});
            }
        });
    }
    else if (id.starts_with("dm-zoom-")) {dm_control(window,"dm-more-menu")->SetClass("gone",true);if (zoom_avatar_) zoom_avatar_(*peer);}
    else if (id.starts_with("dm-pay-")) {dm_control(window,"dm-more-menu")->SetClass("gone",true);open_pay_avatar(*peer,conversation.name);}
    else if (id.starts_with("dm-add-friend-")) open_friend_request(*peer,conversation.name);
    else if (id.starts_with("dm-add-person-")) // a new group chat of the three; this conversation stays between two
        open_person_picker("Start a group chat",[this,first=*peer](const session::Uuid& person,const std::string&) {if (person!=first) start_conference({first,person});});
    else if (id.starts_with("dm-friend-")) {
        if (auto* entry=incoming_friend_request(*peer)) {
            session::NotificationResponse response;
            response.accept=id.starts_with("dm-friend-accept-");
            respond_to_notification(*entry,std::move(response));
            text(status,entry->status);
            render_direct_messages();
        }
    }
    else if (id.starts_with("dm-teleport-")) {
        const bool request=id.starts_with("dm-teleport-request-");
        const bool sent=send_teleport_invitation(*peer,request);
        text(status,sent?std::string():invitation_error(*peer,request));
    } else if (id.starts_with("dm-invitation-") && conversation.invitation && session_) {
        const auto& invitation=*conversation.invitation;
        std::string error;
        if (id.starts_with("dm-invitation-decline-")) {
            if (!session_->decline_teleport(*peer,invitation.invitation)) error="Decline could not be sent";
        } else if (invitation.kind==session::DirectMessage::Kind::teleport_request) {
            if (!send_teleport_invitation(*peer,false)) error=invitation_error(*peer,false,"Teleport offer could not be sent");
        } else error=session_->teleport_lure(*peer,invitation.invitation);
        if (error.empty()) conversation.invitation.reset();
        text(status,error);
        render_direct_messages();
    }
    return true;
}
void Ui::receive_direct_message(session::DirectMessage message)
{
    if (message.kind==session::DirectMessage::Kind::teleport_declined) return;
    if (message.kind==session::DirectMessage::Kind::typing_start || message.kind==session::DirectMessage::Kind::typing_stop) {
        if (auto it=direct_messages_.find(message.peer);!message.offline && it!=direct_messages_.end()) {
            it->second.remote_typing_until=message.kind==session::DirectMessage::Kind::typing_start
                ? std::chrono::steady_clock::now()+std::chrono::seconds(8) : std::chrono::steady_clock::time_point{};
        }
        return;
    }
    auto [conversation_it, new_conversation]=direct_messages_.try_emplace(message.peer);
    auto& conversation=conversation_it->second;
    if (new_conversation) load_direct_history(message.peer,conversation);
    if (message.kind==session::DirectMessage::Kind::message) conversation.offer_only=false; else if (new_conversation) conversation.offer_only=true;
    // A teleport offer or request sounds as a new message does: it waits on an answer.
    const bool lure=message.kind==session::DirectMessage::Kind::teleport_offer || message.kind==session::DirectMessage::Kind::teleport_request;
    if ((message.kind==session::DirectMessage::Kind::message || lure) && ui_sound_ && kept_element("message-sounds")->HasAttribute("checked") && (!message.offline || !offline_dm_notified_)) {
        if (message.offline) offline_dm_notified_=true;
        ui_sound_(message.offline || new_conversation || lure ? UiSound::dm_new : UiSound::dm_reply);
    }
    if (conversation.name.empty()) conversation.name=message.name.empty()?session::inventory_uuid(message.peer):message.name;
    if(message.kind==session::DirectMessage::Kind::teleport_offer || message.kind==session::DirectMessage::Kind::teleport_request) {
        conversation.invitation=message;
        conversation.messages.emplace_back(false,(message.kind==session::DirectMessage::Kind::teleport_offer?"Teleport offer":"Teleport request")+(message.message.empty()?std::string{}:"\n"+message.message));
    } else if (message.kind==session::DirectMessage::Kind::friendship_offer) {
        conversation.messages.emplace_back(false,message.message.empty()?"Friend request":"Friend request\n"+message.message);
    } else {
        conversation.messages.emplace_back(false,std::move(message.message));
        translate_incoming_dm(message.peer,conversation);
    }
    if (message.kind==session::DirectMessage::Kind::message) conversation.remote_typing_until={};
    auto* window=conversation.window;
    if (!window || !window->IsOpen() || !window->IsClassSet("window-focused")) ++conversation.unread;
    // A message while the viewer is in the background flashes its taskbar button until the viewer is brought forward.
    if (message.kind==session::DirectMessage::Kind::message && window_ && GetForegroundWindow()!=window_) {
        FLASHWINFO flash{sizeof(FLASHWINFO),window_,FLASHW_TRAY | FLASHW_TIMERNOFG,0,0};
        FlashWindowEx(&flash);
    }
    direct_dirty_=true;
}

void Ui::update_direct_messages()
{
    for (auto& message : session_->poll_direct_messages()) if (!rlv_ || rlv_receives(message)) receive_direct_message(std::move(message));
    save_direct_histories();
    bool changed=false;
    for (auto& profile : session_->poll_avatar_profiles()) {
        if (profile_edit_.open && !profile_edit_.loaded && profile.avatar==session_->hover_height().avatar) load_profile_edit(profile);
        group_chat_profile(profile);
        const auto talked=direct_messages_.find(profile.avatar);
        const bool status_only=talked!=direct_messages_.end() && std::exchange(talked->second.status_pending,false);
        // One asked for a DM window's online dot leaves a profile already shown as it is.
        if(profile.avatar==profile_avatar_ && !(status_only && profile_ready_)) {profile_data_=profile;profile_ready_=true;profile_deadline_={};profile_images_={};profile_images_set_={};render_profile();if(profile_tab_=="picks" && profile_pick_id_==session::Uuid{} && !profile_data_.picks.empty())select_profile_pick(profile_data_.picks.front().first);}
        if (talked!=direct_messages_.end()) { talked->second.profile_received=true; talked->second.profile_image=profile.image; talked->second.online=profile.online; }
        if (auto it=friend_details_.find(profile.avatar);it!=friend_details_.end()) { it->second.profile_received=true; it->second.profile_image=profile.image; friends_refresh_={}; }
    }
    for (auto& [id,conversation] : direct_messages_) {
        if (!conversation.profile_received && (!conversation.requested || std::chrono::steady_clock::now()>=conversation.profile_retry)) {
            conversation.requested=session_->request_avatar_profile(id);
            if (conversation.requested) {conversation.status_asked=std::chrono::steady_clock::now();conversation.profile_retry=conversation.status_asked+std::chrono::seconds(30);}
        }
        // The online dot: a friend as the friends list has them (one who hides their status shows none), anyone else as their profile says.
        if (auto* window=conversation.window) {
            const bool open=window->IsOpen();
            if (open) {
                const auto now=std::chrono::steady_clock::now();
                const auto buddy=std::find_if(friends_snapshot_.entries.begin(),friends_snapshot_.entries.end(),[&](const auto& b){return b.id==id;});
                const bool known=buddy!=friends_snapshot_.entries.end();
                const bool other=friends_snapshot_.available && !known; // until the list is in, a friend looks like anyone else
                if (other && now-conversation.status_asked>=std::chrono::seconds(conversation.status_open ? 60 : 10) && session_->request_avatar_profile(id)) {
                    conversation.status_asked=now;conversation.status_pending=true;
                }
                window->SetClass("peer-online",(known ? buddy->online : other && conversation.online.value_or(false)) && !person_hidden(id));
            }
            conversation.status_open=open;
        }
        if (conversation.profile_image!=session::Uuid{} && !conversation.portrait && !conversation.portrait_set && assets_)
            conversation.portrait=assets_.request_texture(conversation.profile_image,{30,128,texture::Sampling::srgb_mips});
        if (auto names=session_->avatar_names()) if (auto name=names->get(id);name && !name->display.empty() && conversation.name!=name->display) { conversation.name=name->display; changed=true; }
        if (conversation.portrait && !conversation.portrait_set) {
            auto image=conversation.portrait.snapshot();
            if (image.state==texture::State::ready && image.image) {
                const auto filename="dm-profile-"+session::inventory_uuid(id)+".png";
                renderer_.set_avatar_image(filename,image.image); conversation.image=filename; conversation.portrait_set=true; changed=true;
            }
        }
    }
    if (changed || direct_dirty_) { direct_dirty_=false; render_direct_messages(); }
    update_direct_typing();
}

bool Ui::is_friend(const session::Uuid& peer) const
{
    return std::any_of(friends_snapshot_.entries.begin(),friends_snapshot_.entries.end(),[&](const auto& buddy){return buddy.id==peer;});
}

Ui::NotificationEntry* Ui::incoming_friend_request(const session::Uuid& peer)
{
    if (is_friend(peer)) return nullptr;
    const auto it=std::find_if(notifications_.begin(),notifications_.end(),[&](const auto& entry) {
        return entry.notification.kind==session::Notification::Kind::friendship && entry.notification.sender==peer;
    });
    return it==notifications_.end()?nullptr:&*it;
}

// A friend with an open DM window going online or offline adds a status line to that conversation. The first list (login), friends added or removed, and conversations without a window add nothing.
void Ui::note_friend_presence(const session::Session::FriendsSnapshot& before,const session::Session::FriendsSnapshot& after)
{
    if (!before.available || !after.available) return;
    for (const auto& now:after.entries) {
        const auto was=std::find_if(before.entries.begin(),before.entries.end(),[&](const auto& buddy){return buddy.id==now.id;});
        if (was==before.entries.end() || was->online==now.online) continue;
        if (!friend_favorite_notices_ || is_favorite_friend(now.id)) push_friend_toast(now.id,now.online);
        const auto it=direct_messages_.find(now.id); if (it==direct_messages_.end() || !it->second.window) continue;
        auto& conversation=it->second;
        conversation.notices.insert(conversation.messages.size());
        conversation.messages.emplace_back(false,(conversation.name.empty()?session::inventory_uuid(now.id):conversation.name)+(now.online?" is online":" is offline"));
        direct_dirty_=true;
    }
}

void Ui::render_favorites(const session::FavoritesView& view)
{
    auto* bar=kept_element("top-favorites"); if (!bar) return;
    bar->SetInnerRML("");
    for (const auto& item:view.entries) {
        auto button=document_->CreateElement("button"); button->SetClassNames("flat favorite-location");
        button->SetAttribute("data-asset",item.asset); button->SetAttribute("title",item.name);
        const auto asset=session::parse_uuid(item.asset);
        if (!asset || *asset==session::Uuid{}) button->SetAttribute("disabled","");
        button->AppendChild(document_->CreateTextNode(item.name));
        auto* control=bar->AppendChild(std::move(button)); control->AddEventListener("click",this);
    }
}
void Ui::update_favorites()
{
    const auto now=std::chrono::steady_clock::now();
    if (landmark_visible_) {
        const auto location=landmark_location();
        if (location!=landmark_display_location_) {landmark_display_location_=location;text("landmark-location",location.empty()?"Location unavailable":location);}
    }
    if (auto result=session_->poll_landmark_result()) {
        landmark_pending_=false; if (!place_hidden()) kept_element("location-favorite")->RemoveAttribute("disabled"); kept_element("landmark-save")->RemoveAttribute("disabled");
        if (result->saved) {
            landmark_visible_=false; landmark_focus_pending_=false;apply_settings(false); text("location-status",result->message);
            kept_element("location-status")->SetClass("gone",false); location_notice_until_=now+std::chrono::seconds(3);
        } else if (landmark_visible_) text("landmark-status",result->message);
        else { text("location-status",result->message); kept_element("location-status")->SetClass("gone",false);location_notice_until_=now+std::chrono::seconds(8); }
        favorites_refresh_={};
    }
    if (now<favorites_refresh_) return;
    favorites_refresh_=now+std::chrono::milliseconds(500);
    const auto model=session_->inventory(); const auto view=model?model->favorites():session::FavoritesView{};
    std::string signature=view.folder; for (const auto& item:view.entries) {signature+='\0';signature+=item.id;signature+='\0';signature+=item.name;signature+='\0';signature+=item.asset;}
    if (signature!=favorites_signature_) {favorites_signature_=std::move(signature);render_favorites(view);}
}
void Ui::open_landmark()
{
    if (landmark_pending_) return;
    if (place_hidden()) {refuse_rlv("Landmark");return;}
    if (!session_ || session_state_!=session::State::online || location_url().empty()) {text("location-status","Current location unavailable");kept_element("location-status")->SetClass("gone",false);location_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(3);return;}
    auto* name=static_cast<Rml::ElementFormControlInput*>(kept_element("landmark-name")); name->SetValue(region_name_);
    static_cast<Rml::ElementFormControlInput*>(kept_element("landmark-description"))->SetValue("");
    landmark_display_location_=landmark_location();text("landmark-location",landmark_display_location_);text("landmark-status","");
    restore_window("landmark-create");landmark_visible_=true;landmark_focus_pending_=true;apply_settings();
}
void Ui::save_landmark()
{
    if (landmark_pending_) return;
    if (!session_ || location_url().empty()) {text("landmark-status","Current location unavailable");return;}
    auto name=static_cast<Rml::ElementFormControlInput*>(kept_element("landmark-name"))->GetValue();
    const auto first=name.find_first_not_of(" \t\r\n"), last=name.find_last_not_of(" \t\r\n");
    name=first==std::string::npos?region_name_:name.substr(first,last-first+1);
    auto description=static_cast<Rml::ElementFormControlInput*>(kept_element("landmark-description"))->GetValue();
    const auto error=session_->create_favorite_landmark(std::move(name),std::move(description));
    if (!error.empty()) {text("landmark-status",error);return;}
    landmark_pending_=true; text("landmark-status","Saving...");
    kept_element("landmark-save")->SetAttribute("disabled",""); kept_element("location-favorite")->SetAttribute("disabled","");
}

void Ui::set_parcel_music(ParcelMusic& music)
{
    parcel_music_=&music;
    sync_music_controls();
    update_parcel_music();
}

void Ui::hide_gesture_suggestions()
{
    gesture_suggestions_.clear(); gesture_selected_=0;
    if (auto* list=kept_element("gesture-suggestions")) { list->SetInnerRML(""); list->SetClass("gone",true); }
}

void Ui::render_gesture_suggestions()
{
    auto* list=kept_element("gesture-suggestions");
    if (!list) return;
    list->SetInnerRML("");
    if (gesture_suggestions_.empty()) { list->SetClass("gone",true); return; }
    for (std::size_t i=0;i<gesture_suggestions_.size();++i) {
        const auto& [name,replace]=gesture_suggestions_[i];
        auto row=document_->CreateElement("div");
        row->SetClass("gesture-suggestion",true); row->SetClass("selected",i==gesture_selected_);
        row->SetAttribute("data-trigger",name);
        auto trigger=document_->CreateElement("span"); trigger->SetClass("gesture-trigger",true);
        trigger->AppendChild(document_->CreateTextNode(name));
        row->AppendChild(std::move(trigger));
        if (!replace.empty()) {
            auto said=document_->CreateElement("span"); said->SetClass("gesture-replace",true);
            said->AppendChild(document_->CreateTextNode(replace));
            row->AppendChild(std::move(said));
        }
        list->AppendChild(std::move(row));
    }
    list->SetClass("gone",false);
}

void Ui::update_gesture_suggestions()
{
    if (gesture_completing_) return;
    auto* chat=dynamic_cast<Rml::ElementFormControlInput*>(kept_element("chat-input"));
    if (!chat || !gesture_chat_.suggest) return;
    const auto typed=chat->GetValue();
    // As the reference viewer: a slash command, one word, being typed.
    if (typed.size()<2 || typed[0]!='/' || typed.find(' ')!=Rml::String::npos) { hide_gesture_suggestions(); return; }
    const auto rows=gesture_chat_.suggest(typed);
    const auto previous=gesture_suggestions_.empty() ? std::string{} : gesture_suggestions_[std::min(gesture_selected_,gesture_suggestions_.size()-1)].first;
    gesture_suggestions_.clear(); gesture_selected_=0;
    for (const auto& row:rows) {
        if (row.first==previous) gesture_selected_=gesture_suggestions_.size();
        gesture_suggestions_.push_back(row);
    }
    render_gesture_suggestions();
    if (!std::exchange(gesture_complete_allowed_,false) || !gesture_chat_.complete) return;
    const auto completed=gesture_chat_.complete(typed);
    if (!completed || completed->size()<=typed.size()) return;
    // The user's part stays as typed; what completes it is selected, so the next character replaces it.
    gesture_completing_=true;
    chat->SetValue(typed+completed->substr(typed.size()));
    chat->SetSelectionRange(int(Rml::StringUtilities::LengthUTF8(typed)),int(Rml::StringUtilities::LengthUTF8(*completed)));
    gesture_completing_=false;
}

void Ui::accept_gesture_suggestion(const std::string& trigger)
{
    auto* chat=dynamic_cast<Rml::ElementFormControlInput*>(kept_element("chat-input"));
    if (!chat || trigger.empty()) return;
    gesture_completing_=true;
    chat->SetValue(trigger+" ");
    const int end=int(Rml::StringUtilities::LengthUTF8(chat->GetValue()));
    chat->SetSelectionRange(end,end);
    gesture_completing_=false;
    hide_gesture_suggestions();
    chat->Focus(true);
}

AudioVolumes Ui::audio_volumes() const
{
    const auto volume=[&](std::size_t i){return audio_muted_[i]?0.f:audio_volumes_[i];};
    return {volume(0),volume(1),volume(2),music_muted_?0.f:music_volume_,volume(3),volume(4)};
}

void Ui::sync_music_controls(Rml::Element* edited)
{
    const bool restoring=std::exchange(restoring_preferences_,true);
    const auto value=slider_value(music_volume_);
    for (const auto* id:{"parcel-music-volume","parcel-music-quick-volume","now-playing-volume"}) {
        auto* slider=static_cast<Rml::ElementFormControlInput*>(kept_element(id));
        if (slider!=edited) slider->SetValue(value);
    }
    text("parcel-music-volume-value",percent_value(music_volume_));
    for (std::size_t i=0;i<audio_volume_ids.size();++i) {
        auto* slider=static_cast<Rml::ElementFormControlInput*>(kept_element(audio_volume_ids[i]));
        if (slider!=edited) slider->SetValue(slider_value(audio_volumes_[i]));
        text(kept_element(std::string(audio_volume_ids[i])+"-value"),percent_value(audio_volumes_[i]));
        auto* mute=kept_element(audio_mute_ids[i]);mute->SetClass("muted",audio_muted_[i]);mute->SetAttribute("title",audio_muted_[i]?"Unmute":"Mute");
    }
    {auto* mute=kept_element("parcel-music-settings-mute");mute->SetClass("muted",music_muted_);mute->SetAttribute("title",music_muted_?"Unmute":"Mute");}
    restoring_preferences_=restoring;
    auto* mute=kept_element("parcel-music-mute");
    mute->SetClass("muted",music_muted_);
    mute->SetAttribute("aria-pressed",music_muted_?"true":"false");
    const auto* label=music_muted_?"Unmute parcel music":"Mute parcel music";
    mute->SetAttribute("title",label);
    mute->SetAttribute("aria-label",label);
    if (parcel_music_) parcel_music_->set_volume(music_muted_?0.f:music_volume_);
}

void Ui::update_parcel_music()
{
    if (parcel_music_) {
        const bool autoplay=kept_element("parcel-music-autoplay")->HasAttribute("checked");
        parcel_music_->set_url(session_?session_->parcel_music_url():std::string{},autoplay);
        parcel_music_->update();
    }
    update_now_playing();
    auto* button=kept_element("parcel-music-toggle");
    const int state=!parcel_music_ || !parcel_music_->available()?0:parcel_music_->active()?2:parcel_music_->failed()?3:1;
    if (button->GetAttribute<int>("data-music-state",-1)==state) return;
    button->SetAttribute("data-music-state",state);
    button->SetClass("playing",state==2);
    if (state==0) button->SetAttribute("disabled","");
    else button->RemoveAttribute("disabled");
    const auto* label=state==2?"Stop parcel music":state==3?"Retry parcel music":"Play parcel music";
    button->SetAttribute("title",label);
    button->SetAttribute("aria-label",label);
}

// What can be done about an object that sent a message: where it is, who owns it, and blocking it. Zoom In only while it is in view.
void Ui::open_notification_object_menu(const session::Uuid& object,float x,float y)
{
    const auto found=std::find_if(notifications_.begin(),notifications_.end(),[&](const auto& entry){return object_message(entry.notification) && entry.notification.transaction==object;});
    if(found==notifications_.end())return;
    const auto& n=found->notification;const bool place=object_place(n.attachment).has_value();
    notification_menu_object_=object;
    kept_element("notification-object-zoom")->SetClass("gone",!(locate_object_ && zoom_object_ && locate_object_(object)));
    kept_element("notification-object-map")->SetClass("gone",!place);
    kept_element("notification-object-teleport")->SetClass("gone",!place);
    kept_element("notification-object-owner")->SetClass("gone",n.sender==session::Uuid{});
    text("notification-object-owner",n.from_group?"Owner's Group":"Owner's Profile");
    kept_element("notification-object-block")->SetClass("gone",found->pending!=0);
    auto* menu=kept_element("notification-object-menu");
    menu->SetClass("gone",false);context_->Update();
    auto* content=static_cast<UiWindow*>(kept_element("notifications"))->Content();
    const auto origin=content->GetAbsoluteOffset(Rml::BoxArea::Padding),size=content->GetBox().GetSize(Rml::BoxArea::Padding),menu_size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    menu->SetProperty("left",std::to_string(std::clamp(x-origin.x,0.f,std::max(0.f,size.x-menu_size.x)))+"px");
    menu->SetProperty("top",std::to_string(std::clamp(y-origin.y,0.f,std::max(0.f,size.y-menu_size.y)))+"px");
}

// A click on an object's name in chat. Standing in the world it gets the menu a right click on it opens (with Zoom In),
// which the frame puts up once it is selected (take_object_menu_request); one the agent wears gets that of its attachments.
// Gone, out of range or worn by someone else, it still has what the chat line knows of it.
void Ui::open_chat_object_menu(std::uint64_t serial,int x,int y,bool held)
{
    const auto line=std::ranges::find(chat_history_,serial,&ChatLine::serial);
    if(line==chat_history_.end())return;
    hide_object_menu();
    const auto& chat=line->chat;const auto found=find_chat_object_ ? find_chat_object_(chat.source) : ChatObject{};
    ChatSpeaker speaker{chat.source,chat.owner,chat.name,{},found.group_owned,found.key || found.worn};
    if(!line->region.empty()) {
        char at[96];std::snprintf(at,sizeof at,"/%.0f/%.0f/%.0f",chat.position[0],chat.position[1],chat.position[2]);
        speaker.place=line->region+at;
    }
    chat_menu_next_=std::move(speaker);
    if(found.key) {chat_menu_request_=AreaMenu{*found.key,x,y,held};return;}
    if(found.worn)show_object_menu(x,y,[this,id=chat.source] {return chat_worn_item_ ? chat_worn_item_(id) : std::nullopt;},held);
    else show_object_menu(x,y,{},held);
    chat_menu_only_=!found.worn && chat_menu_;
    allow_object_edit(false);
}

// The object menu's options that are only there from chat. Where it spoke is only of use once it is not in sight.
void Ui::show_chat_menu_items()
{
    const auto* speaker=chat_menu_ ? &*chat_menu_ : nullptr;
    const bool place=speaker && !speaker->here && !place_hidden() && object_place(speaker->place);
    kept_element("object-menu-map")->SetClass("gone",!place);kept_element("object-menu-teleport")->SetClass("gone",!place);
    kept_element("object-menu-owner")->SetClass("gone",!speaker || speaker->owner==session::Uuid{});
    text("object-menu-owner",speaker && speaker->group_owned ? "Owner's Group" : "Owner's Profile");
    kept_element("object-menu-copy")->SetClass("gone",!speaker);kept_element("object-menu-block")->SetClass("gone",!speaker);
    text("object-menu-block",speaker && session_ && session_->blocked_object(speaker->id,speaker->name) ? "Unblock" : "Block");
}

bool Ui::chat_object_menu_event(Rml::Event& event)
{
    const auto id=event.GetCurrentElement()->GetId();
    if(id!="object-menu-map" && id!="object-menu-teleport" && id!="object-menu-owner" && id!="object-menu-copy" && id!="object-menu-block")return false;
    if(event.GetType()!="click" || !chat_menu_)return true;
    const auto speaker=*chat_menu_;const auto place=object_place(speaker.place);
    hide_object_menu();
    if(id=="object-menu-map") {if(place)find_on_world_map(place->region,place->spot);}
    else if(id=="object-menu-teleport") {if(place && session_)if(const auto error=session_->teleport(place->slurl);!error.empty())show_teleport_error(error);}
    else if(id=="object-menu-owner") {if(speaker.group_owned)open_group_profile(speaker.owner);else open_profile(speaker.owner);}
    else if(id=="object-menu-copy")Rml::GetSystemInterface()->SetClipboardText(session::inventory_uuid(speaker.id));
    else if(session_ && session_->blocked_object(speaker.id,speaker.name)) {
        // Blocked by its id, by its name, or both.
        const bool by_id=session_->unblock(speaker.id),by_name=session_->unblock({},speaker.name);
        if(by_id || by_name) {friends_dirty_=true;friends_refresh_={};}
    } else {
        session::Notification n;n.kind=session::Notification::Kind::information;n.dialog=19;n.transaction=speaker.id;n.name=speaker.name;
        block_from_notification(n);
    }
    return true;
}

void Ui::test_object_notification()
{
    session::Notification n;n.dialog=19;n.name="Example Chat Relay";n.message="within 100m, you can disable by /999 off";
    n.sender=session_ && session_->agent_id()!=session::Uuid{} ? session_->agent_id() : *session::parse_uuid("6f1e2d3c-4b5a-4968-8776-a5b4c3d2e1f0");
    n.transaction=*session::parse_uuid("a3c1a1e2-5f7b-4c3e-9d2a-0b6c1e2f3a4b");n.attachment="Example Region/128/96/23";
    n.timestamp=std::uint32_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    notifications_.push_back({std::move(n),true});
    show_incoming_notification(session::Notification::Category::system,std::chrono::steady_clock::now());render_notifications();
}

void Ui::show_incoming_notification(session::Notification::Category category,std::chrono::steady_clock::time_point now)
{
    notification_new_[std::size_t(category)]=true;
    auto* window=static_cast<UiWindow*>(kept_element("notifications"));
    if (window->IsOpen() && !notification_popup_) return;
    notification_tab_=int(category);
    window->SetOpen(true);
    kept_element("notifications-toggle")->SetClass("active",true);
    notification_popup_=true;
    notification_close_at_=now+notification_stay();
}

void Ui::update_notification_popup(std::chrono::steady_clock::time_point now)
{
    // Whether it was opened by an incoming notification or by the toggle, it closes once the cursor has been outside it for a while
    // (notification_stay); the bar along its top runs down with the time left.
    // Coming back, or typing in a field inside it, restarts the count.
    auto* window=static_cast<UiWindow*>(kept_element("notifications"));
    if (!window->IsOpen()) {notification_close_at_={};notification_popup_=false;return;}
    bool inside=false;
    for (auto* hit=context_->GetHoverElement();hit && !inside;hit=hit->GetParentNode()) inside=hit==window || hit==kept_element("notifications-toggle");
    if (auto* focus=context_->GetFocusElement();!inside && focus && focus_keys()==FocusKeys::typing)
        for (auto* node=focus;node && !inside;node=node->GetParentNode()) inside=node==window;
    auto* bar=kept_element("notification-countdown");
    bar->SetClass("counting",!inside);
    if (inside) {
        notification_close_at_={};
        if (std::exchange(notification_new_[std::size_t(notification_tab_)],false)) render_notification_tabs();
        return;
    }
    if (notification_close_at_==std::chrono::steady_clock::time_point{}) notification_close_at_=now+notification_stay();
    // A transform, so the window is not laid out every frame.
    const float left=std::clamp(std::chrono::duration<float>(notification_close_at_-now)/std::chrono::duration<float>(notification_stay()),0.f,1.f);
    bar->SetProperty("transform","scaleX("+std::to_string(left)+")");
    if (now>=notification_close_at_) {
        window->SetOpen(false);
        kept_element("notifications-toggle")->SetClass("active",false);
        notification_close_at_={};notification_popup_=false;
    }
}

void Ui::service_session()
{
    const auto now=std::chrono::steady_clock::now();
    update_notification_popup(now);
    update_release_check();
    if (chat_transcript_stale_ && static_cast<UiWindow*>(kept_element("chat-history-window"))->IsOpen()) render_chat();
    update_chat(now);
    update_parcel_music();
    update_translate();
    update_link_previews();
    update_radar();
    update_chat_nearby();
    update_groups();
    update_rlv(now); // before anything else that was said is read
    if (!session_) return;
    const auto balance=session_->money_balance();
    if (balance!=money_balance_) {
        money_balance_=balance;
        text("money-balance",balance?"L$ "+strings::format_integer_with_commas(*balance):"L$ —");
    }
    update_favorites();
    update_landmark_info();
    sync_notifications_account();
    update_notification_images();
    if(auto names=session_->avatar_names()) {
        bool changed=false;unsigned requested=0;
        for(auto& entry:notifications_) if(entry.notification.name.empty() && (entry.notification.kind==session::Notification::Kind::calling_card || entry.notification.kind==session::Notification::Kind::friendship_ended)) {
            if(++requested>32)break;
            if(auto name=names->get(entry.notification.sender);name && !name->display.empty()){entry.notification.name=name->display;changed=true;}
        }
        // Inventory offers: the offering agent's name (display name with the username when it differs), or for a scripted object its owner's, once the lookup answers.
        unsigned offers=0;
        for(auto& entry:notifications_) if(entry.notification.kind==session::Notification::Kind::inventory_offer && !entry.name_resolved && entry.notification.sender!=session::Uuid{}) {
            if(++offers>32)break;
            const auto name=names->get(entry.notification.sender); if(!name || name->display.empty())continue;
            auto& target=entry.notification.dialog==9?entry.notification.subject:entry.notification.name;
            target=name->display_is_default || name->username.empty()?name->display:name->display+" ("+name->username+")";
            entry.name_resolved=true;changed=true;
        }
        if(changed){save_notifications();render_notifications();}
    }
    auto incoming_notifications=session_->poll_notifications();
    if (!incoming_notifications.empty()) { for (auto& notification:incoming_notifications) {
        if (rlv_ && !rlv_notifies(notification)) continue;
        if (queue_script_dialog(notification)) continue;
        // A notice opened on a group's page is shown there; one with an attachment also comes here, to be accepted.
        if (group_notice_arrived(notification) && !notification.has_attachment) continue;
        if (notification.kind==session::Notification::Kind::region_restart) {show_region_restart(notification.name,notification.seconds);continue;}
        if (notification.message.starts_with("/Region restart cancelled") || notification.message.starts_with("Region restart cancelled")) {close_region_restart();continue;}
        const bool friend_request=notification.kind==session::Notification::Kind::friendship;
        const auto duplicate=(friend_request || notification.transaction!=session::Uuid{}) && std::any_of(notifications_.begin(),notifications_.end(),[&](const auto& entry){return entry.notification.kind==notification.kind && entry.notification.sender==notification.sender && entry.notification.transaction==notification.transaction;});
        if (duplicate) continue;
        if (friend_request) receive_direct_message({notification.sender,notification.name,notification.message,session::DirectMessage::Kind::friendship_offer});
        // What came of an offer or a payment shows in the conversation with that person, when there is one.
        if (notification.dialog==5 || notification.dialog==6) add_direct_notice(notification.sender,notification.message);
        if (notification.category==session::Notification::Category::transactions && notification.sender!=session::Uuid{}) add_direct_notice(notification.sender,notification.message);
        if (notification.dialog==39 || notification.dialog==40) {
            receive_direct_message({notification.sender,notification.name,notification.message});
            if (notification.dialog==39) friends_refresh_={};
        }
        const auto category=notification.category;
        // Only instant messages carry a time, and only offline ones a real one: the rest are stamped as they arrive.
        if(!notification.timestamp)notification.timestamp=std::uint32_t(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
        notifications_.push_back({std::move(notification),true});
        show_incoming_notification(category,now);
    } save_notifications(); render_notifications(); }
    update_region_restart();
    update_compare_items();
    update_animation_upload();
    update_profile_edit();
    // Group names arrive after the notifications that name them.
    if (document_ && std::chrono::steady_clock::now()-group_links_checked_>std::chrono::milliseconds(500)) {
        group_links_checked_=std::chrono::steady_clock::now();
        Rml::ElementList links;kept_element("notification-list")->GetElementsByClassName(links,"notification-group");
        for (auto* link:links) if (const auto group=session::parse_uuid(link->GetAttribute<Rml::String>("data-group",""))) if (const auto name=session_->group_name(*group);name && !name->empty())
            if (auto* label=dynamic_cast<Rml::ElementText*>(link->GetFirstChild());label && label->GetText()!=*name) label->SetText(*name);
    }
    for (const auto [token,sent]:session_->poll_notification_responses()) {
        if (script_dialog_response(token,sent)) continue;
        auto it=std::find_if(notifications_.begin(),notifications_.end(),[&](const auto& entry){return entry.pending==token;});
        if (it==notifications_.end()) continue;
        if (it->notification.kind==session::Notification::Kind::friendship) {
            if (auto dm=direct_messages_.find(it->notification.sender);dm!=direct_messages_.end() && dm->second.window)
                text(dm_control(dm->second.window,"dm-live-status"),sent?"":"Response could not be sent");
        }
        if (!sent) {it->pending=0;it->status="Response could not be sent";}
        else if(it->notification.kind==session::Notification::Kind::experience_permission || (it->notification.kind==session::Notification::Kind::script_question && it->notification.experience!=session::Uuid{} && (it->pending_accept || it->pending_block))) {
            const bool management=it->notification.kind==session::Notification::Kind::experience_permission;
            const auto decision=management?it->pending_choice:it->pending_block?1:0;
            it->notification.kind=session::Notification::Kind::experience_permission;it->notification.subject.clear();it->notification.name.clear();
            it->notification.message=std::string(decision==0?"Experience allowed":decision==1?"Experience blocked":"Experience forgotten")+"\n"+session::inventory_uuid(it->notification.experience);
            it->pending=0;it->status.clear();
        }
        else if (it->notification.kind==session::Notification::Kind::group_notice) {it->notification.has_attachment=false;it->notification.transaction={};it->pending=0;it->status="Attachment response sent";}
        else {
            if (it->notification.kind==session::Notification::Kind::friendship && it->pending_accept) {
                session_->friendship_accepted(it->notification.sender);
                friends_refresh_={};
            }
            if (rlv_parts_ && it->notification.kind==session::Notification::Kind::inventory_offer) rlv_parts_->wardrobe.offer_answered(it->notification,it->pending_accept);
            if (it->notification.kind==session::Notification::Kind::inventory_offer && it->notification.dialog==4 && !it->pending_accept) if (auto inventory=session_->inventory()) inventory->refresh_item_parent(it->notification.item);
            notifications_.erase(it);
        }
        save_notifications();render_notifications();
    }
    update_friends();
    update_group_chats();
    update_direct_messages();
    update_profile();
    refresh_pending_links();
    update_hover_height();
    update_shape_editor();
    update_wearable_editor();
    update_worn_shape();
    update_object_contents();
    update_teleport_status();
    update_teleport_history();
    update_money_history();
    update_area_search();
    update_search();
    update_parcel_info();
    update_world_map();
    update_minimap();
    update_friend_toasts();
    update_delivery_toasts();
    update_item_properties();
    sync_top_menus();
    update_self_picture();
    update_login();
    update_dock_peek();
    update_number_fields();
    if (dock_roll_until_!=std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now()>=dock_roll_until_) {
        dock_roll_until_={};kept_element("viewer-dock")->SetClass("dock-rolling",false);
    }
    update_physics_editor();
    update_wearable_save();
    auto messages=session_->poll_local_chat();
    if (!messages.empty()) {
        bool heard=false;
        for (auto& chat : messages) {if (rlv_ && !rlv_hears(chat)) continue; if (chat_observer_) chat_observer_(chat); append_chat(std::move(chat),now);heard=true;}
        if (heard) render_chat();
    }
    const auto previous_state = session_state_;
    bool changed = false;
    for (auto& event : session_->poll(session_capacity_ ? session_capacity_() : SIZE_MAX)) {
        if (session_sink_) session_sink_(event);
        changed = process_session_event(event) || changed;
    }
    if (changed) {
        apply_session();
        if (session_state_==session::State::offline || session_state_==session::State::failed) {
            reset_rlv();
            static_cast<UiWindow*>(kept_element("chat-history-window"))->SetOpen(false,false);
            chat_history_.clear();
            render_chat();
            offline_dm_notified_=false;
            close_friend_request();
            hover_visible_=false;static_cast<UiWindow*>(kept_element("hover-height"))->SetOpen(false,false);
            if(shape_visible_)close_shape_editor();
            static_cast<UiWindow*>(kept_element("shape-editor"))->SetOpen(false,false);
            if(physics_visible_)close_physics_editor();
            static_cast<UiWindow*>(kept_element("physics-editor"))->SetOpen(false,false);
            close_generic_wearable_editor();
            close_object_contents();
            if(world_map_.open){close_world_map();static_cast<UiWindow*>(kept_element("world-map"))->SetOpen(false,false);}
            clear_script_dialogs();close_region_restart();
            build_visible_=false;static_cast<UiWindow*>(kept_element("build"))->SetOpen(false,false);
            close_texture_picker(true);
            close_object_delete();
            static_cast<UiWindow*>(kept_element("texture-viewer"))->SetOpen(false,false);
            clear_texture_viewer();
            close_animation_upload();
            stop_animation_preview();animation_asset_={};static_cast<UiWindow*>(kept_element("animation-viewer"))->SetOpen(false,false);
            profile_visible_=false;profile_avatar_={};profile_data_={};profile_pick_={};profile_images_={};profile_images_set_={};profile_ready_=false;profile_pick_ready_=false;
            notifications_.clear(); notifications_account_.clear(); notification_tab_=0; notification_new_={}; notification_close_at_={}; notification_popup_=false; static_cast<UiWindow*>(kept_element("notifications"))->SetOpen(false,false); render_notifications();
            clear_direct_messages(); friend_details_.clear(); self_picture_set_=false; kept_element("self-portrait")->GetFirstChild()->SetAttribute("src","dm/avatar-fallback.png"); friends_snapshot_={}; kept_element("dock-friends-count")->SetClass("gone",true); friends_visible_=false; groups_visible_=false; clear_groups(); friends_selection_.clear(); friends_anchor_={}; friends_list_key_.clear(); friends_order_.clear(); friends_adding_=false; friends_search_query_.reset(); friends_search_shown_.clear(); friends_dirty_=true; landmark_visible_=false;landmark_pending_=false;landmark_focus_pending_=false;favorites_signature_.clear();favorites_refresh_={};kept_element("top-favorites")->SetInnerRML("");kept_element("landmark-save")->RemoveAttribute("disabled");kept_element("location-favorite")->RemoveAttribute("disabled"); notification_groups_.clear();renderer_.clear_avatar_images();
            static_cast<UiWindow*>(kept_element("avatar-profile"))->SetOpen(false,false);
        }
        if (previous_state != session_state_) {
            if (hud_visible() && !test_preview_) { settings_visible_=false; apply_settings(); document_->Focus(); return; }
            if (!login_visible_ && test_preview_) return;
            if (session_state_==session::State::offline || session_state_==session::State::failed) { focus_login(); return; }
            const char* focus = session_state_ == session::State::mfa ? "token" :
                                (session_state_ == session::State::tos || session_state_ == session::State::critical) ? "terms-decline" :
                                session_state_ == session::State::online ? "logout" : "login-cancel";
            kept_element(focus)->Focus(keyboard_navigating_);
        }
    }
}

std::string Ui::location_url() const
{
    if (region_name_.empty() || !region_position_ || place_hidden()) return {};
    static constexpr char hex[]="0123456789ABCDEF";
    std::string url="https://maps.secondlife.com/secondlife/";
    for (const unsigned char c : region_name_) {
        if ((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='-' || c=='_' || c=='.' || c=='~') url+=char(c);
        else { url+='%'; url+=hex[c>>4]; url+=hex[c&15]; }
    }
    for (float value : *region_position_) url+="/"+std::to_string(std::lround(value));
    return url;
}
std::string Ui::landmark_location() const
{
    if (region_name_.empty() || !region_position_ || place_hidden()) return {};
    return region_name_+" ("+std::to_string(std::lround((*region_position_)[0]))+", "+
        std::to_string(std::lround((*region_position_)[1]))+", "+std::to_string(std::lround((*region_position_)[2]))+")";
}

void Ui::set_location_position(const session::Vec3& position)
{
    if (std::all_of(position.begin(),position.end(),[](float v){return std::isfinite(v) && std::abs(v)<10000000.f;})) region_position_=position;
}

void Ui::observe_location(const session::Event& event)
{
    bool changed=false;
    if (event.world) {
        if (const auto* region=std::get_if<session::Region>(&*event.world)) {
            if (region_name_!=region->name) region_position_.reset();
            changed=region_name_!=region->name; region_name_=region->name; ao_water_=region->water_height; agent_region_=*region;
        } else if (const auto* movement=std::get_if<session::Movement>(&*event.world)) set_location_position(movement->position);
    } else if (!event.counters && !event.capability_update &&
               (event.state==session::State::offline || event.state==session::State::failed || event.state==session::State::authenticating)) {
        changed=!region_name_.empty(); region_name_.clear(); region_position_.reset(); agent_region_={};
    }
    if (!changed) return;
    if (place_hidden()) visit_places(); // before anything says its name
    show_location_name();
}

// The Prism logo folds the dock's buttons up into it, and down again.
// The avatar menu (a nameplate's right click, or the own picture on the top bar) for `avatar`, at (x, y).
bool Ui::open_spell_menu(Rml::Vector2f point)
{
    auto* hit=context_->GetElementAtPoint(point);
    while (hit && !text_field(hit)) hit=hit->GetParentNode();
    auto* check=hit ? dynamic_cast<UiSpellcheck*>(hit->GetNextSibling()) : nullptr;
    const auto word=check ? check->HitTest(point) : std::nullopt;
    if (!word) return false;
    spell_target_=SpellTarget{hit->GetObserverPtr(),word->word,word->begin,word->end};
    auto* menu=kept_element("spell-menu");
    while (menu->GetNumChildren()) menu->RemoveChild(menu->GetFirstChild());
    const auto option=[&](const std::string& label,const char* action,bool suggestion) {
        auto button=document_->CreateElement("button");button->SetClass("flat",true);button->SetClass("spell-suggestion",suggestion);
        button->SetAttribute("data-action",action);button->SetAttribute("data-word",label);
        button->AppendChild(document_->CreateTextNode(label));button->AddEventListener("click",this);
        return menu->AppendChild(std::move(button));
    };
    const auto suggestions=spelling_suggestions(word->word,5);
    for (const auto& suggestion:suggestions) option(suggestion,"replace",true);
    if (suggestions.empty()) option("No suggestions","",false)->SetAttribute("disabled","");
    auto rule=document_->CreateElement("div");rule->SetClass("land-menu-rule",true);menu->AppendChild(std::move(rule));
    option("Add to dictionary","add",false);
    option("Ignore","ignore",false);
    hit->Focus();
    menu->SetClass("gone",false);context_->Update();
    const auto size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    menu->SetProperty("left",std::to_string(std::clamp(point.x,0.f,std::max(0.f,float(width_)-size.x)))+"px");
    menu->SetProperty("top",std::to_string(std::clamp(point.y-size.y,0.f,std::max(0.f,float(height_)-size.y)))+"px");
    return true;
}

void Ui::spell_menu_event(Rml::Element* option)
{
    kept_element("spell-menu")->SetClass("gone",true);
    if (!spell_target_) return;
    const auto target=*std::exchange(spell_target_,std::nullopt);
    const auto action=option->GetAttribute<Rml::String>("data-action","");
    if (action=="add") spelling_add(target.word);
    else if (action=="ignore") spelling_ignore(target.word);
    else if (action=="replace") {
        auto* input=text_field(target.input.get());if (!input) return;
        auto value=input->GetValue();
        // Only while the word is still where it was.
        if (target.end>value.size() || value.compare(target.begin,target.end-target.begin,target.word)!=0) return;
        const auto replacement=option->GetAttribute<Rml::String>("data-word","");
        value.replace(target.begin,target.end-target.begin,replacement);
        input->SetValue(value);input->Focus();
        const int caret=Rml::StringUtilities::ConvertByteOffsetToCharacterOffset(value,int(target.begin+replacement.size()));
        text_field_select(input,caret,caret);
    }
}

void Ui::open_avatar_menu(const std::string& avatar,const std::string& real,float x,float y)
{
    auto* menu=kept_element("avatar-menu");
    // Someone whose name an object hides keeps what tells nothing of who they are.
    const auto whose=session::parse_uuid(avatar);
    const bool hidden=whose && person_hidden(*whose,false);
    const auto name=hidden ? person_name(*whose,real) : real;
    menu->SetAttribute("data-avatar",avatar);menu->SetAttribute("data-stranger",hidden);
    menu->SetAttribute("data-name",name.empty()?avatar:name);
    text("avatar-menu-name",name.empty()?avatar:name);
    const auto self=session_?session_->hover_height().avatar:session::Uuid{};
    for(const char* own:{"avatar-hover-height","avatar-edit-shape","avatar-stop-animations","avatar-edit-profile"})
        kept_element(own)->SetClass("gone",self==session::Uuid{} || avatar!=session::inventory_uuid(self));
    kept_element("avatar-zoom")->SetClass("gone",self!=session::Uuid{} && avatar==session::inventory_uuid(self));
    auto* add_friend=kept_element("avatar-add-friend");
    const auto peer=session::parse_uuid(avatar);
    add_friend->SetClass("gone",hidden || (peer && *peer==self));
    for (const char* control:{"avatar-view-profile","avatar-send-message"}) kept_element(control)->SetClass("gone",hidden);
    if (!peer || is_friend(*peer)) add_friend->SetAttribute("disabled","");
    else add_friend->RemoveAttribute("disabled");
    auto* favorite=kept_element("avatar-favorite");
    favorite->SetClass("gone",hidden || !peer || !is_friend(*peer));
    text(favorite,peer && is_favorite_friend(*peer)?"Remove from Favorites":"Add to Favorites");
    auto* block=kept_element("avatar-block");
    block->SetClass("gone",!peer || *peer==self);
    text(block,peer && is_blocked(*peer)?"Unblock":"Block");
    show_room_mute(whose.value_or(session::Uuid{}));
    menu->SetClass("gone",false);show_avatar_voice();context_->Update();
    const auto size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    menu->SetProperty("left",std::to_string(std::clamp(x,0.f,std::max(0.f,float(width_)-size.x)))+"px");
    menu->SetProperty("top",std::to_string(std::clamp(y,0.f,std::max(0.f,float(height_)-size.y)))+"px");
    menu->RemoveAttribute("data-pinned");
}

// The own avatar's profile picture on the top bar, requested and set as the friends' pictures are.
void Ui::update_self_picture()
{
    if (!session_ || self_picture_set_) return;
    const auto self=session_->hover_height().avatar;if (self==session::Uuid{}) return;
    auto& detail=friend_details_[self];
    const auto now=std::chrono::steady_clock::now();
    if (!detail.profile_received && (!detail.requested || now>=detail.profile_retry)) {detail.requested=session_->request_avatar_profile(self);if (detail.requested) detail.profile_retry=now+std::chrono::seconds(30);}
    if (detail.profile_image!=session::Uuid{} && !detail.portrait && !detail.portrait_set && assets_) detail.portrait=assets_.request_texture(detail.profile_image,{15,64,texture::Sampling::srgb_mips});
    if (detail.portrait && !detail.portrait_set) if (auto image=detail.portrait.snapshot();image.state==texture::State::ready && image.image) {
        const auto filename="friend-profile-"+session::inventory_uuid(self)+".png";renderer_.set_avatar_image(filename,image.image);detail.image=filename;detail.portrait_set=true;
    }
    if (detail.portrait_set && !detail.image.empty()) {kept_element("self-portrait")->GetFirstChild()->SetAttribute("src",detail.image);self_picture_set_=true;}
}

void Ui::toggle_show_transparent()
{
    if (!show_transparent_ && rlv_parts_ && rlv_parts_->vision.forbids_transparent()) {refuse_rlv("Show Transparent");return;}
    show_transparent_=!show_transparent_;
    sync_top_menus();
}

// The top bar's menu buttons show as a tab joined to their menu while it is open.
void Ui::sync_top_menus()
{
    if (!document_) return;
    for (const char* menu:top_menus)
        // By name: kept_element(const char*) keeps by the pointer, and a temporary's pointer names a different menu at each
        // turn of this loop, so every turn searched the whole document (3% of the main thread, 2026-12-20).
        kept_element(menu)->SetClass("open",!kept_element(std::string(menu)+"-popup")->IsClassSet("gone"));
    kept_element("menu-show-transparent")->SetClass("selected",show_transparent_);
    kept_element("menu-show-lights")->SetClass("selected",show_lights_);
    kept_element("menu-show-probes")->SetClass("selected",show_probes_);
    kept_element("menu-property-lines")->SetClass("selected",property_lines_);
    kept_element("menu-parcel-walls")->SetClass("selected",parcel_walls_);
}

// World > Property Lines and Parcel Walls, and Settings > General > Ban lines, each kept in the preferences.
void Ui::bind_land_lines(Rml::ElementDocument* document)
{
    property_lines_=UserPrefs::Get("world.property_lines",false);
    parcel_walls_=UserPrefs::Get("world.parcel_walls",false);
    const auto mode=UserPrefs::Get("world.ban_lines",std::string("collision"));
    ban_lines_=mode=="off" ? 0 : mode=="nearby" ? 2 : 1;
    for(const char* id:{"menu-property-lines","menu-parcel-walls"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("menu-property-lines")->SetClass("selected",property_lines_);
    document->GetElementById("menu-parcel-walls")->SetClass("selected",parcel_walls_);
    if(auto* select=dynamic_cast<Rml::ElementFormControlSelect*>(document->GetElementById("ban-lines"))) {
        select->AddEventListener("change",this);
        land_lines_syncing_=true;select->SetValue(ban_lines_==0 ? "off" : ban_lines_==2 ? "nearby" : "collision");land_lines_syncing_=false;
    }
}
bool Ui::land_lines_event(Rml::Event& event)
{
    auto* element=event.GetCurrentElement();
    if(!element)return false;
    const auto& id=element->GetId();
    if(event.GetType()=="click" && (id=="menu-property-lines" || id=="menu-parcel-walls")) {
        kept_element("menu-world-popup")->SetClass("gone",true);
        auto& value=id=="menu-property-lines" ? property_lines_ : parcel_walls_;
        value=!value;UserPrefs::Save(id=="menu-property-lines" ? "world.property_lines" : "world.parcel_walls",value);
        sync_top_menus();return true;
    }
    if(event.GetType()!="change" || id!="ban-lines")return false;
    if(land_lines_syncing_)return true;
    const auto value=static_cast<Rml::ElementFormControlSelect*>(element)->GetValue();
    if(value=="off" || value=="collision" || value=="nearby") {ban_lines_=value=="off" ? 0 : value=="nearby" ? 2 : 1;UserPrefs::Save("world.ban_lines",value);}
    return true;
}

void Ui::fold_dock(bool folded,bool animate)
{
    dock_folded_=folded;dock_peek_=false;dock_peek_armed_=!animate;
    if (!document_) return;
    auto* dock=kept_element("viewer-dock");
    dock->SetClass("dock-folded",folded);dock->SetClass("dock-peek",false);
    const bool moving=animate && !document_->IsClassSet("reduced-motion");
    dock->SetClass("dock-rolling",moving);
    dock_roll_until_=moving ? std::chrono::steady_clock::now()+std::chrono::milliseconds(300) : std::chrono::steady_clock::time_point{};
    kept_element("dock-logo")->SetAttribute("title",std::string(folded ? "Unfold the dock" : "Fold the dock"));
    if (animate) UserPrefs::Save("dock.folded",folded);
}

void Ui::update_dock_peek()
{
    if (!dock_folded_ || !document_ || !context_) return;
    auto* dock=kept_element("viewer-dock");
    bool over=false;for (auto* element=context_->GetHoverElement();element && !over;element=element->GetParentNode()) over=element==dock;
    const auto now=std::chrono::steady_clock::now();
    if (!over) dock_peek_armed_=true;
    if (over && dock_peek_armed_) dock_peek_hold_=now+std::chrono::milliseconds(250);
    const bool peek=now<dock_peek_hold_;
    if (peek==dock_peek_) return;
    dock_peek_=peek;dock->SetClass("dock-peek",peek);
    const bool moving=!document_->IsClassSet("reduced-motion");
    dock->SetClass("dock-rolling",moving);
    dock_roll_until_=moving ? now+std::chrono::milliseconds(300) : std::chrono::steady_clock::time_point{};
}

void Ui::set_time_of_day(std::optional<lighting::Preset> preset,bool save)
{
    // A preset, or the shared environment chosen, replaces the person's own (environment_control.h): one or the other.
    // Photo mode's are for its pictures only: they set the person's own aside, and leaving brings it back as it was.
    if(environment_control_) {
        const bool pictures=photo_document_ && !save;
        if(save || (!pictures && preset && preset!=time_of_day_))environment_control_->clear_local();
        environment_control_->set_local_suppressed(pictures && (preset || photo_.shared));
    }
    time_of_day_=preset;environment_menu_key_=~0ull;
    if(save && photo_document_) {photo_.time_before=preset;photo_.day_before.reset();photo_.shared=false;}
    if(auto* item=kept_element(time_of_day_menu(std::nullopt)))item->SetClass("selected",!preset);
    for(const auto p:lighting::presets)if(auto* item=kept_element(time_of_day_menu(p)))item->SetClass("selected",p==preset);
    if(save)UserPrefs::Save(time_of_day_key,preset ? std::string(lighting::preset_name(*preset)) : std::string("region"));
    // Choosing a time of day leaves the Time of Day window's own time; its sliders then follow the sky shown.
    if(save)set_day_position(std::nullopt);
}
// The Time of Day window's choice: a point of the day cycle in place of the time of day, or none to leave it.
void Ui::set_day_position(std::optional<float> position)
{
    day_position_=position;
    kept_element("environment")->SetClass("custom",bool(position));
    environment_menu_key_=~0ull;
    if(!position)return;
    if(auto* item=kept_element(time_of_day_menu(std::nullopt)))item->SetClass("selected",false);
    for(const auto p:lighting::presets)if(auto* item=kept_element(time_of_day_menu(p)))item->SetClass("selected",false);
}
// The Time of Day window's labels: the day position as a clock over the cycle, and the fine slider's minutes.
void Ui::show_day_time(float position,float fine)
{
    const int seconds=int(std::lround(position*86400))%86400;
    // Written only when it reads differently: any text set lays out the whole interface.
    const auto show=[&](std::size_t which,const char* id,const char* text) {if(day_labels_[which]!=text){day_labels_[which]=text;kept_element(id)->SetInnerRML(text);}};
    char text[32];std::snprintf(text,sizeof text,"%02d:%02d:%02d",seconds/3600,seconds/60%60,seconds%60);
    show(0,"day-time-value",text);
    std::snprintf(text,sizeof text,"%+.1f min",fine);
    show(1,"day-time-fine-value",text);
}
// The sky's place in the day, each frame (main.cpp): while no time of its own is chosen, the window's sliders
// follow it, the fine one back at zero. They move by the slider's own steps, the clock beside them twice a second.
void Ui::follow_day_position(float position)
{
    follow_photo_day(position);
    if(day_position_ || !environment_window_->showing_time())return;
    const auto now=std::chrono::steady_clock::now();
    const bool moved=std::abs(position-day_slider_)>=.0005f || day_fine_!=0;
    if(!moved && now<day_labels_at_)return;
    if(moved) {
        const bool restoring=restoring_preferences_;restoring_preferences_=true;
        static_cast<Rml::ElementFormControlInput*>(kept_element("day-time"))->SetValue(std::to_string(position));
        static_cast<Rml::ElementFormControlInput*>(kept_element("day-time-fine"))->SetValue("0");
        restoring_preferences_=restoring;
        day_slider_=position;day_fine_=0;
    }
    day_labels_at_=now+std::chrono::milliseconds(500);
    show_day_time(position,0);
}

void Ui::teleport_home()
{
    kept_element("menu-me-popup")->SetClass("gone",true);
    const auto error=session_?session_->teleport_home():"You must be connected to teleport.";
    if(!error.empty())show_teleport_error(error);else document_->Focus();
}

void Ui::submit_teleport()
{
    const auto value=static_cast<Rml::ElementFormControlInput*>(kept_element("location-input"))->GetValue();
    const auto error=session_ ? session_->teleport(value) : "You must be connected to teleport.";
    if (!error.empty()) show_teleport_error(error);
    else document_->Focus();
}

void Ui::show_teleport_error(const std::string& reason, const char* title)
{
    if (!teleport_error_document_) {
        teleport_error_document_=context_->LoadDocument((document_path_.parent_path()/"teleport-error.rml").generic_string());
        check(teleport_error_document_!=nullptr,"teleport error dialog could not be loaded");
        if (ui_sound_) ui_sound_(UiSound::window_open);
        teleport_error_document_->GetElementById("teleport-error-ok")->AddEventListener("click",this);
        teleport_error_document_->GetElementById("teleport-error-open")->AddEventListener("click",this);
        teleport_error_document_->GetElementById("teleport-error-dialog")->AddEventListener("windowclose",this);
    }
    teleport_error_document_->GetElementById("teleport-error-dialog")->SetAttribute("title",title);
    teleport_error_document_->GetElementById("teleport-error-open")->SetClass("gone",true);notice_folder_.clear();
    auto* element=teleport_error_document_->GetElementById("teleport-error-reason");
    while (auto* child=element->GetFirstChild()) element->RemoveChild(child);
    element->AppendChild(teleport_error_document_->CreateTextNode(readable(reason)));
    teleport_error_document_->Show(Rml::ModalFlag::Modal);
    context_->Update();
    teleport_error_document_->GetElementById("teleport-error-ok")->Focus();
}

void Ui::show_crash_notice(const std::filesystem::path& report)
{
    show_teleport_error("Its crash report is in the logs folder.","Prism closed unexpectedly");
    notice_folder_=report.parent_path();
    teleport_error_document_->GetElementById("teleport-error-open")->SetClass("gone",false);
}

void Ui::close_teleport_error()
{
    if (!teleport_error_document_) return;
    if (ui_sound_) ui_sound_(UiSound::window_close);
    teleport_error_document_->Close(); teleport_error_document_=nullptr; notice_folder_.clear();
    document_->Focus();
    if(graphics_notice_waiting_) {graphics_notice_waiting_=false;offer_graphics_reset();}
}

void Ui::offer_graphics_reset()
{
    if(UserPrefs::Get(graphics_notice_seen_key,0)>=graphics_notice)return;
    // Nothing of the person's to reset: the new defaults are already what they see.
    if(!UserPrefs::Any("graphics.")) {UserPrefs::Save(graphics_notice_seen_key,graphics_notice);return;}
    if(teleport_error_document_) {graphics_notice_waiting_=true;return;}
    show_graphics_notice();
    UserPrefs::Save(graphics_notice_seen_key,graphics_notice);
}

void Ui::show_graphics_notice()
{
    if(graphics_notice_document_)return;
    auto* modal=context_->LoadDocument((document_path_.parent_path()/"graphics-notice.rml").generic_string());
    check(modal!=nullptr,"graphics notice could not be loaded");
    graphics_notice_document_=modal;
    if (ui_sound_) ui_sound_(UiSound::window_open);
    modal->SetClass("opaque",document_->IsClassSet("opaque"));
    for(const char* id:{"graphics-notice-no","graphics-notice-yes"})modal->GetElementById(id)->AddEventListener("click",this);
    modal->GetElementById("graphics-notice-dialog")->AddEventListener("windowclose",this);
    text(modal->GetElementById("graphics-notice-message"),graphics_notice_message);
    modal->Show(Rml::ModalFlag::Modal);
    context_->Update();
    modal->GetElementById("graphics-notice-no")->Focus();
}

void Ui::close_graphics_notice()
{
    if(!graphics_notice_document_)return;
    if (ui_sound_) ui_sound_(UiSound::window_close);
    graphics_notice_document_->Close();graphics_notice_document_=nullptr;
    document_->Focus();
}

void Ui::reset_graphics_preferences()
{
    if(!UserPrefs::Remove("graphics."))return;
    restore_preferences();
    // Resolution scaling follows DLSS again, as on a first run.
    if(const auto support=graphics_support_) {graphics_support_.reset();set_graphics_support(*support);}
    apply_settings();
}

void Ui::open_friend_request(const session::Uuid& peer,const std::string& name)
{
    if (friend_request_document_ || peer==session::Uuid{} || is_friend(peer) ||
        (session_ && peer==session_->hover_height().avatar)) return;
    auto* modal=context_->LoadDocument((document_path_.parent_path()/"friend-request.rml").generic_string());
    check(modal!=nullptr,"friend request dialog could not be loaded");
    friend_request_document_=modal;
    friend_request_peer_=peer;
    modal->SetClass("opaque",document_->IsClassSet("opaque"));
    modal->GetElementById("friend-request-dialog")->AddEventListener("windowclose",this);
    for (const auto* id:{"friend-request-cancel","friend-request-send"})
        modal->GetElementById(id)->AddEventListener("click",this);
    text(modal->GetElementById("friend-request-question"),"Send a friend request to "+listed_name(peer,name)+"?");
    auto* input=static_cast<Rml::ElementFormControlInput*>(modal->GetElementById("friend-request-message"));
    input->SetValue("Would you like to be my friend?");
    modal->Show(Rml::ModalFlag::Modal);
    context_->Update();
    input->Focus();
    if (ui_sound_) ui_sound_(UiSound::window_open);
}

void Ui::close_friend_request()
{
    if (!friend_request_document_) return;
    friend_request_document_->Close();
    friend_request_document_=nullptr;
    friend_request_peer_={};
    document_->Focus();
    if (ui_sound_) ui_sound_(UiSound::window_close);
}

void Ui::append_chat(session::LocalChat chat, std::chrono::steady_clock::time_point received)
{
    if (rlv_ && chat.source_type==1) meet_person(chat.source,chat.name);
    if (chat_history_.size()>=200) chat_history_.pop_front();
    chat_history_.push_back({std::move(chat),received,++chat_serial_});chat_history_.back().region=region_name_;
    translate_incoming_chat(chat_history_.back());
}

void Ui::render_chat()
{
    auto* history=kept_element("chat-history");
    auto* window=static_cast<UiWindow*>(kept_element("chat-history-window"));
    auto* transcript=kept_element("chat-transcript");
    const bool follow=window->IsOpen() && transcript->GetScrollTop()+transcript->GetClientHeight()>=transcript->GetScrollHeight()-1.f;
    const auto self=session_ ? session_->hover_height().avatar : session::Uuid{};
    const auto render_lines=[&](Rml::Element* pane, size_t limit) {
        while (auto* child=pane->GetFirstChild()) pane->RemoveChild(child);
        for (size_t i=chat_history_.size()-std::min(limit,chat_history_.size()); i<chat_history_.size(); ++i) {
            const auto& chat=chat_history_[i].chat;
            auto row=document_->CreateElement("div");
            // Coloured by who or what speaks and how (Second Life's colours): an object's llOwnerSay, llRegionSayTo
            // and script errors each their own, the own avatar's lines apart from others', chat on another channel apart.
            const char* kind=chat.channel!=0 ? "channel" : chat.source_type==0 ? "system" :
                chat.source_type==2 ? (chat.type==6 ? "error" : chat.type==8 ? "owner" : chat.type==9 ? "direct" : "object") :
                (self!=session::Uuid{} && chat.source==self) ? "self" : "agent";
            row->SetClass(std::string("chat-")+kind,true);
            row->SetClass("chat-friend",std::string_view(kind)=="agent" && is_friend(chat.source) && !person_hidden(chat.source,false));
            // "/me waves" is "Name waves", in italics; a whisper or shout says so.
            const bool emote=chat.message.starts_with("/me ") || chat.message.starts_with("/me'");
            row->SetClass("chat-emote",emote);row->SetClass("chat-shout",!emote && chat.type==2);
            if (chat.channel!=0) {
                auto channel=document_->CreateElement("span"); channel->SetClass("chat-channel-tag",true);
                channel->AppendChild(document_->CreateTextNode("/"+std::to_string(chat.channel)+" ")); row->AppendChild(std::move(channel));
            }
            auto name=document_->CreateElement("span"); name->SetClass("chat-name",true);
            // An avatar's name: a click opens their profile, a right press their nameplate's menu. An object's: its menu, by either.
            const bool person=chat.source_type==1 && chat.source!=session::Uuid{},object=chat.source_type==2 && chat.source!=session::Uuid{};
            // A resident's words are left as they are; what objects and the system say may hold names and places an object hides.
            const auto shown=[&](const std::string& said) {return person ? said : readable(said);};
            const auto speaker=person ? person_name(chat.source,chat.name) : readable(chat.name);
            auto* said_by=name.get();
            if ((person || object) && !speaker.empty()) {
                auto link=document_->CreateElement("span"); link->SetClass("chat-name-link",true);
                if (object) link->SetAttribute("data-object",std::to_string(chat_history_[i].serial));
                else {link->SetAttribute("data-id",session::inventory_uuid(chat.source)); link->SetAttribute("data-name",speaker);}
                link->AppendChild(document_->CreateTextNode(speaker));
                for (const char* type:{"click","mousedown"}) link->AddEventListener(type,this);
                name->AppendChild(std::move(link));
                if (!emote) name->AppendChild(document_->CreateTextNode(chat.type==0 ? " whispers: " : chat.type==2 ? " shouts: " : ": "));
            } else said_by->AppendChild(document_->CreateTextNode(emote ? speaker : speaker+(chat.type==0 ? " whispers: " : chat.type==2 ? " shouts: " : ": ")));
            row->AppendChild(std::move(name));
            // Landmark links read as links in both views, but only the history window's are clickable.
            auto message=document_->CreateElement("span"); message->SetClass("chat-message",true);
            linked_text(message.get(),shown(emote ? chat.message.substr(3) : chat.message),pane!=history); row->AppendChild(std::move(message));
            if (!chat_history_[i].original.empty()) {
                auto original=document_->CreateElement("span"); original->SetClass("chat-original",true);
                original->AppendChild(document_->CreateTextNode(" ("+shown(chat_history_[i].original)+")"));
                row->AppendChild(std::move(original));
            }
            if (!chat_history_[i].translation.empty()) {
                auto translation=document_->CreateElement("span"); translation->SetClass("chat-translation",true);
                translation->AppendChild(document_->CreateTextNode(" ("+shown(chat_history_[i].translation)+")"));
                row->AppendChild(std::move(translation));
            }
            color_chat_row(row.get());
            pane->AppendChild(std::move(row));
        }
    };
    render_lines(history,20);
    // The history window's rows are made while it is open, and when it opens (chat_transcript_stale_). Closed, every
    // line of chat made all of them again, up to two hundred, and the HUD laid them out: 2.5 ms of the session's
    // update and 4 ms of layout for one line after ten minutes at a busy place (2026-12-06).
    chat_transcript_stale_=!window->IsOpen();
    if (!chat_transcript_stale_) render_lines(transcript,chat_history_.size());
    update_chat(std::chrono::steady_clock::now());
    if (follow) {
        context_->Update();
        transcript->SetScrollTop(transcript->GetScrollHeight());
    }
}

void Ui::update_chat(std::chrono::steady_clock::time_point now)
{
    using namespace std::chrono_literals;
    auto* history=kept_element("chat-history");
    while (auto* row=history->GetFirstChild()) {
        const auto& oldest=chat_history_[chat_history_.size()-history->GetNumChildren()];
        if (now-oldest.received<11s) break;
        history->RemoveChild(row);
    }
    const auto first=chat_history_.size()-history->GetNumChildren();
    for (size_t i=first; i<chat_history_.size(); ++i) {
        const auto age=now-chat_history_[i].received;
        if (age>=10s) {
            const float opacity=std::clamp(1.f-std::chrono::duration<float>(age-10s).count(),0.f,1.f);
            history->GetChild(static_cast<int>(i-first))->SetProperty(Rml::PropertyId::Opacity,Rml::Property(opacity,Rml::Unit::NUMBER));
        }
    }
}

bool Ui::process_session_event(session::Event& event)
{
    if (event.teleport_error) { last_teleport_error_=*event.teleport_error;++teleport_errors_; show_teleport_error(*event.teleport_error); return false; }
    if (event.world || event.capability_update) return false;
    if (event.counters) { traffic_ = event.traffic; return true; }
    const bool disconnected=event.state==session::State::failed && (session_state_==session::State::online || event.disconnect_reason);
    if (event.state == session::State::online || event.state == session::State::failed || event.state == session::State::offline)
        dynamic_cast<Rml::ElementFormControlInput*>(kept_element("token"))->SetValue("");
    if (event.state == session::State::online) login_memory_.online();
    else if (event.state == session::State::failed) login_memory_.failed();
    else if (event.state == session::State::offline) {
        const auto current = dynamic_cast<Rml::ElementFormControlInput*>(kept_element("draft"))->GetValue();
        if (auto saved = login_memory_.offline(current)) fill_login(*saved);
    }
    const auto state_before = session_state_;
    session_state_ = event.state; session_failure_ = event.failure; challenge_ = std::move(event.challenge);
    if (session_state_==session::State::online) { if (state_before!=session::State::online) login_arrived(); }
    else if (session_state_==session::State::failed || session_state_==session::State::offline)
        login_returned(session_state_==session::State::failed && (session_failure_==session::Failure::rejected || session_failure_==session::Failure::invalid_input));
    // The title names who is logged in ("Prism - First Last"; "Resident", the last name of newer accounts, left off).
    {
        std::string name=session_state_==session::State::online && session_ ? session_->agent_name() : std::string();
        if (name.size()>9 && _stricmp(name.c_str()+name.size()-9," resident")==0) name.resize(name.size()-9);
        std::wstring title=L"Prism";
        if (!name.empty()) {title+=L" - ";const int size=MultiByteToWideChar(CP_UTF8,0,name.data(),int(name.size()),nullptr,0);const auto at=title.size();title.resize(at+size);MultiByteToWideChar(CP_UTF8,0,name.data(),int(name.size()),title.data()+at,size);}
        SetWindowTextW(window_,title.c_str());
    }
    if (disconnected) show_teleport_error(event.failure==session::Failure::world_overflow ?
        std::string("Disconnected because incoming region updates could not be processed.") :
        !event.disconnect_reason ? std::string("The connection to Second Life was lost.") :
        event.disconnect_reason->empty() ? std::string("Second Life ended the session without giving a reason.") :
        "Second Life ended the session: "+*event.disconnect_reason,"Disconnected");
    else if (session_state_==session::State::failed && session_failure_==session::Failure::rejected &&
             challenge_.find_first_not_of(" \t\r\n")!=std::string::npos) show_teleport_error(challenge_,"Could not log in");
    return true;
}

bool Ui::render(nvrhi::ICommandList* commands, nvrhi::IFramebuffer* framebuffer, nvrhi::ITexture* scene,
                nvrhi::ITimerQuery* blur_timer, unsigned width, unsigned height, bool profile)
{
    renderer_.begin(commands,framebuffer,width,height,scene,blur_timer,blur_enabled_,
                    kept_element("reduce-transparency")->HasAttribute("checked"),profile);
    context_->Render();
    renderer_.end();
    return renderer_.blurred();
}

void Ui::respond_to_notification(NotificationEntry& entry,session::NotificationResponse response)
{
    if (entry.pending) return;
    response.notification=entry.notification;
    response.token=notification_next_token_++;
    if (response.accept && (entry.notification.kind==session::Notification::Kind::friendship ||
                            entry.notification.kind==session::Notification::Kind::calling_card)) {
        if (auto inventory=session_?session_->inventory():nullptr)
            response.folder=inventory->folder_for_asset(2).value_or(session::Uuid{});
    }
    if (session_ && session_->respond_notification(response)) {
        entry.pending=response.token;
        entry.pending_accept=response.accept;
        entry.pending_block=response.block_experience;
        entry.pending_choice=response.choice;
        entry.status="Sending...";
    } else entry.status=entry.notification.offline?"Offline invitation response is unavailable":"Response could not be sent";
    render_notifications();
}

Rml::Element* Ui::inventory_drag_ghost()
{
    if (auto* ghost=kept_element("inventory-drag-ghost")) return ghost;
    auto created=document_->CreateElement("div"); created->SetId("inventory-drag-ghost"); created->SetClassNames("gone");
    return document_->AppendChild(std::move(created));
}

void Ui::show_inventory_drag_ghost(Rml::Element* source,const std::string& id,bool folder)
{
    auto* ghost=inventory_drag_ghost();
    while (ghost->GetNumChildren()) ghost->RemoveChild(ghost->GetChild(0));
    // The grabbed entry leads; other selected entries follow in selection order.
    std::vector<std::pair<std::string,bool>> entries{{id,folder}};
    for (const auto& other:inventory_drag_) if (other!=id && entries.size()<3) entries.emplace_back(other,inventory_selection_.contains("f:"+other));
    const auto icon_of=[&](Rml::Element* element)->std::string {
        Rml::ElementList images; if (element) element->GetElementsByTagName(images,"img");
        for (auto* image:images) if (!image->IsClassSet("small-icon")) return image->GetAttribute<Rml::String>("src","");
        return {};
    };
    const auto find_row=[&](const std::string& key)->Rml::Element* {
        for (const char* list:{"inventory-list-rows","inventory-tree-rows","inventory-pins"}) {
            auto* rows=kept_element(list);
            for (int i=0;i<rows->GetNumChildren();++i) {
                auto* row=rows->GetChild(i);
                if (row->GetAttribute<Rml::String>("data-id","")==key) return row;
                if (row->GetNumChildren()>1 && row->GetChild(1)->GetAttribute<Rml::String>("data-id","")==key) return row->GetChild(1);
            }
        }
        return nullptr;
    };
    for (int depth=0;depth<int(entries.size());++depth) {
        const auto& [key,is_folder]=entries[std::size_t(depth)];
        auto icon=icon_of(depth==0?source:find_row(key));
        if (icon.empty()) icon=is_folder?"inventory-icons/folder.png":icon_of(source);
        auto card=document_->CreateElement("div"); card->SetClassNames("drag-card depth-"+std::to_string(depth));
        auto image=document_->CreateElement("img"); image->SetAttribute("src",icon); card->AppendChild(std::move(image));
        auto label=document_->CreateElement("span");
        label->AppendChild(document_->CreateTextNode(inventory_model_?inventory_model_->name(key).value_or(""):std::string{}));
        card->AppendChild(std::move(label)); ghost->AppendChild(std::move(card));
    }
    const auto count=inventory_drag_.size();
    if (count>1) {
        auto badge=document_->CreateElement("div"); badge->SetClassNames("drag-count");
        badge->AppendChild(document_->CreateTextNode(std::to_string(count))); ghost->AppendChild(std::move(badge));
    }
    ghost->SetClass("can-drop",false); ghost->SetClass("no-drop",false);
    ghost->SetClass("gone",false); ghost->SetClass("visible",false);
}

void Ui::move_inventory_drag_ghost(Rml::Event& event)
{
    auto* ghost=kept_element("inventory-drag-ghost");
    if (!ghost || ghost->IsClassSet("gone")) return;
    // Sit just below and right of the pointer so the drop target under it stays visible.
    const float ratio=context_->GetDensityIndependentPixelRatio();
    inventory_drag_at_={event.GetParameter<int>("mouse_x",-1),event.GetParameter<int>("mouse_y",-1)};
    const float x=event.GetParameter<float>("mouse_x",0.f)+16.f*ratio, y=event.GetParameter<float>("mouse_y",0.f)+14.f*ratio;
    ghost->SetProperty("left",std::to_string(x)+"px"); ghost->SetProperty("top",std::to_string(y)+"px");
    // Over a nameplate: dropping offers the inventory to that person.
    Rml::Element* plate=nullptr;
    if(build_contents_drag_.empty() && nameplate_at(inventory_drag_at_[0],inventory_drag_at_[1]))
        for(auto* at=context_->GetElementAtPoint({float(inventory_drag_at_[0]),float(inventory_drag_at_[1])});at;at=at->GetParentNode()) if(at->IsClassSet("nameplate")){plate=at;break;}
    if(plate!=drop_nameplate_.get()) {
        if(auto* old=drop_nameplate_.get()){old->SetClass("drop-hover",false);ghost->SetClass("can-drop",false);}
        if(plate){plate->SetClass("drop-hover",true);ghost->SetClass("can-drop",true);ghost->SetClass("no-drop",false);}
        drop_nameplate_=plate ? plate->GetObserverPtr() : Rml::ObserverPtr<Rml::Element>{};
    }
    // Start the fade-in only once placed, so the preview never flashes at the corner.
    ghost->SetClass("visible",true);
}

void Ui::clear_inventory_drag()
{
    if (auto* ghost=document_?kept_element("inventory-drag-ghost"):nullptr) {ghost->SetClass("gone",true);ghost->SetClass("visible",false);}
    if (document_) {
        document_->SetClass("inventory-dragging",false);
        Rml::ElementList hovered;document_->GetElementsByClassName(hovered,"drop-hover");for (auto* element:hovered) element->SetClass("drop-hover",false);
        if (auto* list=kept_element("inventory-list")) list->SetClass("inventory-drop-target",false);
    }
    drop_nameplate_.reset();
    if (inventory_drag_.empty() && build_contents_drag_.empty()) return;
    inventory_drag_.clear();build_contents_drag_.clear();inventory_drag_source_.reset();
    inventory_revision_=UINT64_MAX; // a row kept for the drag goes
    Rml::ElementList targets;
    kept_element("inventory")->GetElementsByClassName(targets,"inventory-drop-target");
    for (auto* target:targets) target->SetClass("inventory-drop-target",false);
}

bool Ui::inventory_drag_event(Rml::Event& event)
{
    const auto& type=event.GetType();
    if (type!="dragstart" && type!="drag" && type!="dragend" && type!="dragover" && type!="dragout" && type!="dragdrop") return false;
    auto* row=event.GetCurrentElement();
    // The contents pane: dropped on a folder row (".." included), entries go into that folder, which the row handles;
    // anywhere else in the pane, into the folder the pane shows. Inventory::can_move refuses a folder dropped into
    // itself, below itself, or where it already is.
    if (row->GetId()=="inventory-list") {
        if (type!="dragover" && type!="dragout" && type!="dragdrop") return false;
        if (type=="dragout") {if (event.GetTargetElement()==row) row->SetClass("inventory-drop-target",false);return true;}
        bool on_folder=false;
        for (auto* at=event.GetTargetElement();at && at!=row;at=at->GetParentNode())
            if (at->IsClassSet("inventory-row") && at->GetAttribute<Rml::String>("data-kind","")=="folder") {on_folder=true;break;}
        if (on_folder) {row->SetClass("inventory-drop-target",false);return true;}
        const auto& target=inventory_selected_folder_;
        // Rows of an object's contents (the Build window) go into the folder too.
        const bool contents=!build_contents_drag_.empty();
        const bool can=contents ? inventory_tab_==InventoryTab::all && !target.empty() && contents_drag_accepts(target) : inventory_model_ && !inventory_drag_.empty() && session_state_==session::State::online && inventory_tab_==InventoryTab::all &&
            !target.empty() && inventory_model_->can_move(inventory_drag_,target);
        if (type=="dragover") {
            row->SetClass("inventory-drop-target",can);
            if (contents || !inventory_drag_.empty()) {auto* ghost=inventory_drag_ghost();ghost->SetClass("can-drop",can);ghost->SetClass("no-drop",!can);}
            return true;
        }
        row->SetClass("inventory-drop-target",false);
        if (contents) {if (can) drop_contents_in(target);}
        else if (can && inventory_model_->move(inventory_drag_,target)) {inventory_selection_.clear();inventory_revision_=UINT64_MAX;inventory_refresh_={};}
        clear_inventory_drag();
        return true;
    }
    const bool content=row->IsClassSet("inventory-row");
    if (!content && !row->IsClassSet("inventory-folder") && !row->IsClassSet("inventory-expander")) return false;
    const auto id=row->GetAttribute<Rml::String>("data-id","");
    const bool folder=row->GetAttribute<Rml::String>("data-kind","")=="folder";
    if (type=="dragstart") {
        clear_inventory_drag();
        if (id.empty() || !inventory_model_ || session_state_!=session::State::online) return true;
        const auto key=std::string(folder?"f:":"i:")+id;
        if (inventory_selection_.contains(key)) {
            for (const auto& selected:inventory_selection_) inventory_drag_.insert(selected.substr(2));
        } else inventory_drag_.insert(id);
        inventory_double_click_.clear();
        inventory_drag_source_=row->GetObserverPtr();
        if (!inventory_drag_.empty()) document_->SetClass("inventory-dragging",true);
        show_inventory_drag_ghost(row,id,folder);
        move_inventory_drag_ghost(event);
    } else if (type=="drag") move_inventory_drag_ghost(event);
    else if (type=="dragend") {
        // Let go over the world rather than a window: the items are offered to the world (objects are rezzed there).
        const int x=int(event.GetParameter<float>("mouse_x",-1.f)),y=int(event.GetParameter<float>("mouse_y",-1.f));
        if (const auto person=inventory_drag_.empty() ? std::nullopt : nameplate_at(x,y)) {
            // On a nameplate: offered to that person, as dropping on their DM window does.
            const std::vector<std::string> items(inventory_drag_.begin(),inventory_drag_.end());
            clear_inventory_drag();
            std::string who;
            if(const auto names=session_ ? session_->avatar_names() : nullptr)if(const auto found=names->get(*person))who=person_name(*person,found->display.empty() ? found->username : found->display);
            if(const auto refused=offer_inventory(*person,who,items);!refused.empty() && !static_cast<UiWindow*>(kept_element("object-delete"))->IsOpen())
                confirm_action("Give inventory",refused,"OK",[]{});
        } else if (world_drop_ && !inventory_drag_.empty() && session_state_==session::State::online && x>=0 && y>=0 && scene_at(x,y)) {
            const std::vector<std::string> items(inventory_drag_.begin(),inventory_drag_.end());
            clear_inventory_drag();
            world_drop_(items,x,y);
        } else clear_inventory_drag();
    }
    else if (type=="dragout") {
        row->SetClass("inventory-drop-target",false);
        if (auto* ghost=kept_element("inventory-drag-ghost")) {ghost->SetClass("can-drop",false);ghost->SetClass("no-drop",false);}
    }
    else if (folder && !build_contents_drag_.empty()) {
        const bool can=contents_drag_accepts(id);
        if (type=="dragover") {
            row->SetClass("inventory-drop-target",can);
            auto* ghost=inventory_drag_ghost(); ghost->SetClass("can-drop",can); ghost->SetClass("no-drop",!can);
        } else {
            if (can) drop_contents_in(id);
            clear_inventory_drag();
            event.StopPropagation();
        }
    }
    else if (folder && inventory_model_ && !inventory_drag_.empty() && session_state_==session::State::online) {
        if (type=="dragover") {
            const bool can=inventory_model_->can_move(inventory_drag_,id);
            row->SetClass("inventory-drop-target",can);
            auto* ghost=inventory_drag_ghost(); ghost->SetClass("can-drop",can); ghost->SetClass("no-drop",!can);
        }
        else {
            if (inventory_model_->move(inventory_drag_,id)) {
                inventory_selection_.clear();
                inventory_revision_=UINT64_MAX;inventory_refresh_={};
            }
            clear_inventory_drag();
            event.StopPropagation();
        }
    }
    return true;
}

void Ui::ProcessEvent(Rml::Event& event)
{
    // The inline rename field sits inside a row; its clicks and drags must not select or drag that row.
    if (auto* target=event.GetTargetElement();target && target->GetId()=="inventory-edit-name") {
        if (event.GetType()=="blur" && target==kept_element("inventory-edit-name")) inventory_edit_blurred_=true;
        return;
    }
    if (window_tray_event(event)) return;
    if (camera_controls_event(event)) return;
    if (texture_upload_event(event)) return;
    if (inventory_drag_event(event)) return;
    if (worn_drag_event(event)) return;
    if(object_commerce_event(event))return;
    if (hover_height_event(event)) return;
    if (keybindings_event(event)) return;
    if (feature_costs_event(event)) return;
    if (worn_attachments_event(event)) return;
    if (inventory_keywords_event(event)) return;
    if (chat_colors_event(event)) return;
    if (share_picker_event(event)) return;
    if (inventory_filter_event(event)) return;
    if (compare_items_event(event)) return;
    if (item_properties_event(event)) return;
    if (animation_upload_event(event)) return;
    if (profile_edit_event(event)) return;
    if (outfits_extra_event(event)) return;
    if (voice_event(event)) return;
    if (link_preview_event(event)) return;
    if (land_lines_event(event)) return;
    if (login_event(event)) return;
    if (shape_editor_event(event)) return;
    if (wearable_editor_event(event)) return;
    if (object_contents_event(event)) return;
    if (teleport_history_event(event)) return;
    if (money_history_event(event)) return;
    if (restrictions_event(event)) return;
    if (test_scenes_event(event)) return;
    if (about_event(event)) return;
    if (area_search_event(event)) return;
    if (search_event(event)) return;
    if (parcel_info_event(event)) return;
    if (world_map_event(event)) return;
    if (minimap_event(event)) return;
    if (delivery_toast_event(event)) return;
    if (physics_editor_event(event)) return;
    if (script_dialog_event(event)) return;
    if (region_restart_event(event)) return;
    if (translate_event(event)) return;
    if (poses_event(event)) return;
    if (pose_studio_event(event)) return;
    if (photo_tools_event(event)) return;
    if (animation_scrub_event(event)) return;
    if (radar_event(event)) return;
    if (people_list_event(event)) return;
    if (groups_event(event)) return;
    if (friends_event(event)) return;
    if (event.GetType()=="click" && event.GetCurrentElement() && event.GetCurrentElement()->GetParentNode()==kept_element("spell-menu")) {
        spell_menu_event(event.GetCurrentElement());return;
    }
    if (event.GetCurrentElement() && event.GetCurrentElement()->IsClassSet("chat-name-link")) {
        auto* link=event.GetCurrentElement();
        if (const auto object=link->GetAttribute<Rml::String>("data-object","");!object.empty()) {
            const bool right=event.GetType()=="mousedown" && event.GetParameter<int>("button",0)==1;
            if (right || (event.GetType()=="click" && event.GetParameter<int>("button",0)==0)) {
                open_chat_object_menu(std::strtoull(object.c_str(),nullptr,10),int(event.GetParameter<float>("mouse_x",0.f)),int(event.GetParameter<float>("mouse_y",0.f)),right);
                event.StopPropagation();
            }
            return;
        }
        const auto avatar=link->GetAttribute<Rml::String>("data-id",""),name=link->GetAttribute<Rml::String>("data-name","");
        if (event.GetType()=="click" && event.GetParameter<int>("button",0)==0) {
            if (const auto id=session::parse_uuid(avatar)) open_profile(*id,name);
        } else if (event.GetType()=="mousedown" && event.GetParameter<int>("button",0)==1) {
            // Held, it can be released on an option, as on a nameplate; it stays open though the nameplate is not in view.
            const float x=event.GetParameter<float>("mouse_x",0.f),y=event.GetParameter<float>("mouse_y",0.f);
            open_avatar_menu(avatar,name,x,y);kept_element("avatar-menu")->SetAttribute("data-pinned","1");
            avatar_menu_held_=true;avatar_menu_press_={x,y};
            event.StopPropagation();
        }
        return;
    }
    if (resource_monitor_event(event)) return;
    if (build_event(event)) return;
    if (texture_picker_event(event)) return;
    if (profile_event(event)) return;
    if (landmark_info_event(event)) return;
    if (ao_event(event)) return;
    auto* current=event.GetCurrentElement();
    const auto& current_id=current->GetId();
    if (current_id=="friend-request-cancel" || (current_id=="friend-request-dialog" && event.GetType()=="windowclose")) {
        close_friend_request();
        return;
    }
    if (current_id=="friend-request-send" && friend_request_document_) {
        auto* input=static_cast<Rml::ElementFormControlInput*>(friend_request_document_->GetElementById("friend-request-message"));
        const auto message=input->GetValue();
        if (session_ && session_->send_friend_request(friend_request_peer_,message)) {
            if (auto dm=direct_messages_.find(friend_request_peer_);dm!=direct_messages_.end()) {
                dm->second.messages.emplace_back(true,message.empty()?"Friend request":"Friend request\n"+message);
                direct_dirty_=true;
            }
            close_friend_request();
        } else text(friend_request_document_->GetElementById("friend-request-status"),"Friend request could not be sent");
        return;
    }
    const auto outfit_action=current->IsClassSet("outfit-header-action")?current->GetAttribute<Rml::String>("data-action",""):current->GetId();
    if(current->IsClassSet("outfit-header-action")) {
        if(!update_outfit_header_menu() || current->HasAttribute("disabled") || current->IsClassSet("gone"))return;
        kept_element("outfit-header-menu")->SetClass("gone",true);
    }
    if (current->GetId()=="animation-viewer" && event.GetType()=="windowclose") {
        stop_animation_preview();animation_asset_={};return;
    }
    if (current->GetId()=="animation-pause-ao" && event.GetType()=="change") {
        UserPrefs::Save("animation.pause-ao",current->HasAttribute("checked"));return;
    }
    if ((current->GetId()=="animation-play-local" || current->GetId()=="animation-play-world") && event.GetType()=="click") {
        const int mode=current->GetId()=="animation-play-local" ? 1 : 2;
        const bool stop=animation_mode_==mode;
        stop_animation_preview();
        text("animation-viewer-status","");
        if(!stop)play_animation_viewer(mode);
        return;
    }
    if (current->GetId()=="texture-viewer" && event.GetType()=="windowclose") {
        clear_texture_viewer();
        return;
    }
    if(current->IsClassSet("slurl-link")) {
        if(event.GetType()!="click" && !(event.GetType()=="keydown" && event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN))return;
        const auto url=current->GetAttribute<Rml::String>("href","");
        event.StopPropagation();
        if(auto app=strings::parse_app_link(url)) {
            using Kind=strings::AppLink::Kind;
            if(app->kind==Kind::agent) {
                const auto names=link_names();const auto name=names?names(app->id):std::nullopt;
                const auto label=name?(name->display.empty()?name->username:name->display):session::inventory_uuid(app->id);
                if(app->action=="im")open_direct_message(app->id,label,true);
                else if(app->action=="requestfriend")open_friend_request(app->id,label);
                else open_profile(app->id,name?label:std::string{});
            }
            else if(app->kind==Kind::group) {
                const auto* label=current->GetFirstChild()?dynamic_cast<Rml::ElementText*>(current->GetFirstChild()):nullptr;
                const std::string name=label?label->GetText():std::string{};
                open_group_profile(app->id,name.starts_with("secondlife:")?std::string{}:name);
            }
            // A place opens the place window (where it is, and Teleport).
            else if((app->kind==Kind::location || app->kind==Kind::object) && !app->location.empty())open_place_info(app->location);
            else if(app->kind==Kind::window) {
                // A landmark in the user's inventory opens the landmark window (place details and Teleport), not the inventory.
                if(app->action=="inventory" && app->id!=session::Uuid{} && landmark_names() && landmark_names()(app->id)){inventory_action(session::inventory_uuid(app->id));return;}
                if(app->action=="inventory"){restore_window("inventory");inventory_visible_=true;}
                else if(app->action=="outfits"){restore_window("outfits");outfits_visible_=true;outfits_refresh_={};}
                else if(app->action=="people"){restore_window("friends");friends_visible_=true;friends_refresh_={};friends_dirty_=true;}
                if(app->action=="settings")open_settings();else apply_settings();
            }
        }
        else if(session::parse_slurl(url))open_place_info(url);
        else if(strings::web_url(url)) {
            // No built-in browser yet, so web links go to the system's default browser.
            const int length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,url.data(),int(url.size()),nullptr,0);
            std::wstring wide(std::size_t(std::max(length,0)),L'\0');
            if(length>0 && MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,url.data(),int(url.size()),wide.data(),length)==length)
                ShellExecuteW(window_,L"open",wide.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        }
        return;
    }

    if((!outfits_wear_folder_.empty() || wearing_.busy()) && (current->GetId()=="inventory-attachment-action" || current->GetId()=="inventory-replace-outfit" || current->GetId()=="inventory-add-outfit" || current->GetId()=="inventory-remove-outfit")) {
        outfits_message_="Wait for the current outfit operation";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if(current->IsClassSet("nameplate") && event.GetType()=="mousedown") {
        if(depth_hit_test_ && !depth_hit_test_(int(event.GetParameter<float>("mouse_x",0.f)),int(event.GetParameter<float>("mouse_y",0.f)),current->GetAttribute<float>("data-depth",0.f)))return;
        if(event.GetParameter<int>("button",0)==1) {
            const auto avatar=current->GetAttribute<Rml::String>("data-id","");
            const auto& name=static_cast<Rml::ElementText*>(current->GetChild(1)->GetFirstChild())->GetText();
            avatar_menu_held_=true;
            avatar_menu_press_={event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f)};
            open_avatar_menu(avatar,name,event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f));
            event.StopPropagation();
        }
        return;
    }
    if (current->GetId()=="chat-history-toggle") {toggle_chat_history();return;}
    if (current->GetId()=="gesture-suggestions" && event.GetType()=="mousedown") {
        for (auto* row=event.GetTargetElement(); row && row!=current; row=row->GetParentNode())
            if (row->HasAttribute("data-trigger")) {
                accept_gesture_suggestion(row->GetAttribute<Rml::String>("data-trigger",""));
                event.StopPropagation(); break;
            }
        return;
    }
    if (current->GetId()=="chat-input" && event.GetType()=="change") update_gesture_suggestions();
    if (current->GetId()=="chat-input" && event.GetType()=="change") {
        if (hud_visible() && context_->GetFocusElement()==current &&
            !static_cast<Rml::ElementFormControlInput*>(current)->GetValue().empty())
            last_typing_=std::chrono::steady_clock::now();
        return;
    }
    if (current->IsClassSet("emoji-toggle")) {
        if (current->HasAttribute("disabled")) return;
        auto* control=current->GetParentNode();
        auto* picker=control->GetChild(1);
        const bool open=picker->IsClassSet("gone");
        show_emoji_picker(control,open);
        if (open) {
            context_->Update();
            picker->GetFirstChild()->Focus(keyboard_navigating_);
        }
        return;
    }
    if (current->IsClassSet("emoji-option")) {
        auto* control=current->GetParentNode()->GetParentNode();
        const auto input_id=control->GetAttribute<Rml::String>("data-input","");
        auto* input=kept_element(input_id);
        const auto glyph=current->GetAttribute<Rml::String>("data-emoji","");
        show_emoji_picker(control,false);
        if (input && input->Focus(true)) context_->ProcessTextInput(glyph);
        return;
    }
    if (current->IsClassSet("favorite-location")) {
        const auto asset=session::parse_uuid(current->GetAttribute<Rml::String>("data-asset",""));
        if (asset && *asset!=session::Uuid{}) open_landmark_info(*asset,current->GetAttribute<Rml::String>("title",""));
        else show_teleport_error("This landmark is unavailable.");
        return;
    }
    if(std::ranges::find(top_menus,current->GetId())!=std::end(top_menus)) {
        auto* popup=kept_element((current->GetId()+"-popup").c_str());
        bool any_open=false;
        for(const char* menu:top_menus){auto* other=kept_element((std::string(menu)+"-popup").c_str());if(other!=popup && !other->IsClassSet("gone")){any_open=true;other->SetClass("gone",true);}}
        // As in a desktop menu bar: while one menu is open, pointing at another opens it instead.
        if(event.GetType()=="mouseover"){if(any_open)popup->SetClass("gone",false);}
        else popup->SetClass("gone",!popup->IsClassSet("gone"));
        sync_top_menus();return;
    }
    if(current->GetId()=="menu-show-transparent") {kept_element("menu-build-popup")->SetClass("gone",true);sync_top_menus();toggle_show_transparent();return;}
    if(const bool lights=current->GetId()=="menu-show-lights";lights || current->GetId()=="menu-show-probes") {
        auto& value=lights ? show_lights_ : show_probes_;
        value=!value;UserPrefs::Save(lights ? "build.show_lights" : "build.show_probes",value);
        kept_element("menu-build-popup")->SetClass("gone",true);sync_top_menus();return;
    }
    if(current->GetId()=="menu-dev-agent") {
        kept_element("menu-dev-popup")->SetClass("gone",true);sync_top_menus();
        if(agent_control_)agent_control_->set_enabled(!agent_control_->enabled());
        update_agent_control();return;
    }
    for(const auto& action:dev_action_items)if(current->GetId()==action.id) {
        kept_element("menu-dev-popup")->SetClass("gone",true);sync_top_menus();
        run_dev_action(action.name);return;
    }
    if(current->GetId()=="menu-landmark") {kept_element("menu-world-popup")->SetClass("gone",true);open_landmark();return;}
    if(current->GetId()=="menu-time-of-day") {kept_element("menu-world-popup")->SetClass("gone",true);open_environment(int(EnvironmentWindow::Tab::now));return;}
    if(current->GetId()=="menu-my-environments") {kept_element("menu-world-popup")->SetClass("gone",true);open_environment(int(EnvironmentWindow::Tab::inventory));return;}
    if(current->GetId()=="menu-personal-lighting") {kept_element("menu-world-popup")->SetClass("gone",true);open_environment(int(EnvironmentWindow::Tab::adjust));return;}
    if(current->GetId()=="menu-midday-legacy") {kept_element("menu-world-popup")->SetClass("gone",true);if(choose_environment())environment_control_->apply_local_asset(std::string(environment::Control::legacy_midday_asset),environment::Kind::sky,"Midday (Legacy)");return;}
    if(current->GetId()=="menu-pause-clouds") {environment_control_->set_clouds_paused(!environment_control_->clouds_paused());return;}
    if(current->GetId()=="environment" && event.GetType()=="windowclose") {time_visible_=false;apply_settings();return;}
    if(current->GetId()==time_of_day_menu(std::nullopt)) {kept_element("menu-world-popup")->SetClass("gone",true);choose_time_of_day(std::nullopt);return;}
    for(const auto preset:lighting::presets)if(current->GetId()==time_of_day_menu(preset)) {
        kept_element("menu-world-popup")->SetClass("gone",true);choose_time_of_day(preset);return;
    }
    if (current->GetId()=="location-favorite") {open_landmark();return;}
    if (current->GetId()=="landmark-save") {save_landmark();return;}
    if (current->GetId()=="landmark-cancel" || (current->GetId()=="landmark-create" && event.GetType()=="windowclose")) {landmark_visible_=false;landmark_focus_pending_=false;apply_settings();return;}
    const auto notification_id=current->GetId();
    if (notification_id=="notifications-toggle") { notification_close_at_={}; notification_popup_=false; auto* window=static_cast<UiWindow*>(kept_element("notifications")); window->SetOpen(!window->IsOpen()); current->SetClass("active",window->IsOpen()); return; }
    if (notification_id=="notifications" && event.GetType()=="windowclose") { notification_close_at_={}; notification_popup_=false; kept_element("notifications-toggle")->SetClass("active",false); return; }
    if (notification_id.rfind("notification-tab-",0)==0) { notification_tab_=notification_id.back()-'0'; render_notifications(); return; }
    if (notification_id=="notification-collapse" || notification_id=="notification-delete") {
        if (notification_id=="notification-delete") std::erase_if(notifications_,[this](const auto& entry){return !entry.pending && int(entry.notification.category)==notification_tab_;});
        else for (auto& entry:notifications_) if (int(entry.notification.category)==notification_tab_) entry.expanded=false;
        save_notifications(); render_notifications(); return;
    }
    if (current->IsClassSet("notification-teleport")) {
        const int index=current->GetAttribute<int>("data-index",-1);
        if(index>=0 && std::size_t(index)<notifications_.size() && session_) {
            const auto error=session_->teleport(notifications_[index].notification.attachment);
            if(!error.empty())show_teleport_error(error);
        }
        return;
    }
    if (current->IsClassSet("notification-open-url")) {
        const int index=current->GetAttribute<int>("data-index",-1);
        if (index>=0 && std::size_t(index)<notifications_.size()) {
            auto& entry=notifications_[index];const auto& url=entry.notification.attachment;
            if (!session::parse_mesh_capability_utf8(url)) entry.status="This address cannot be opened";
            else {const std::wstring wide(url.begin(),url.end()); if (INT_PTR(ShellExecuteW(window_,L"open",wide.c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32) entry.status="The address could not be opened"; else {notifications_.erase(notifications_.begin()+index);save_notifications();}}
            render_notifications();
        }
        return;
    }
    if (current->IsClassSet("notification-block")) {
        const int index=current->GetAttribute<int>("data-index",-1);
        if (event.GetType()=="click" && index>=0 && std::size_t(index)<notifications_.size() && !notifications_[index].pending) block_from_notification(notifications_[index].notification);
        return;
    }
    if (current->IsClassSet("notification-response")) {
        const int index=current->GetAttribute<int>("data-index",-1);
        if (index>=0 && std::size_t(index)<notifications_.size() && !notifications_[index].pending) {
            auto& entry=notifications_[index]; session::NotificationResponse response; response.accept=current->GetAttribute<bool>("data-accept",false);
            response.choice=current->GetAttribute<int>("data-choice",-1);
            response.block_experience=current->GetAttribute<bool>("data-block-experience",false);
            auto inventory=session_?session_->inventory():nullptr;
            if (entry.notification.kind==session::Notification::Kind::inventory_offer && entry.notification.dialog==4 && !response.accept && inventory) response.folder=inventory->folder_for_asset(14).value_or(session::Uuid{});
            else if (response.accept && (entry.notification.kind==session::Notification::Kind::group_notice || (entry.notification.kind==session::Notification::Kind::inventory_offer && entry.notification.dialog==9)) && inventory) response.folder=inventory->folder_for_asset(entry.notification.asset_type).value_or(session::Uuid{});
            if (entry.notification.kind==session::Notification::Kind::inventory_offer && entry.notification.dialog==4 && response.accept) {
                if (rlv_parts_) rlv_parts_->wardrobe.offer_answered(entry.notification,true);
                notifications_.erase(notifications_.begin()+index);restore_window("inventory");inventory_visible_=true;apply_settings();save_notifications();render_notifications();return;
            }
            respond_to_notification(entry,std::move(response));
        }
        return;
    }
    if (current->IsClassSet("notification-group")) {
        event.StopPropagation();
        if(event.GetType()=="click")if(auto group=session::parse_uuid(current->GetAttribute<Rml::String>("data-group","")))open_group_profile(*group);
        return;
    }
    if (current->IsClassSet("notification-object")) {
        event.StopPropagation();
        const int index=current->GetAttribute<int>("data-index",-1);
        if(index<0 || std::size_t(index)>=notifications_.size())return;
        auto& entry=notifications_[index];
        if(event.GetType()=="click" && event.GetParameter<int>("button",0)==0) {entry.object_info=!entry.object_info;render_notifications();}
        else if(event.GetType()=="mousedown" && event.GetParameter<int>("button",0)==1) {
            open_notification_object_menu(entry.notification.transaction,event.GetParameter<float>("mouse_x",0.f),event.GetParameter<float>("mouse_y",0.f));
            hold_menu("notification-object-menu",event);
        }
        return;
    }
    if (notification_id.starts_with("notification-object-") && event.GetType()=="click") {
        kept_element("notification-object-menu")->SetClass("gone",true);
        const auto object=std::exchange(notification_menu_object_,std::nullopt);
        const auto found=object ? std::find_if(notifications_.begin(),notifications_.end(),[&](const auto& entry){return object_message(entry.notification) && entry.notification.transaction==*object;}) : notifications_.end();
        if(found==notifications_.end())return;
        const auto n=found->notification;const auto place=object_place(n.attachment);
        if(notification_id=="notification-object-zoom") {if(locate_object_ && zoom_object_)if(const auto key=locate_object_(*object))zoom_object_(*key);}
        else if(notification_id=="notification-object-map") {if(place)find_on_world_map(place->region,place->spot);}
        else if(notification_id=="notification-object-teleport") {if(place && session_)if(const auto error=session_->teleport(place->slurl);!error.empty())show_teleport_error(error);}
        else if(notification_id=="notification-object-owner") {if(n.from_group)open_group_profile(n.sender);else open_profile(n.sender);}
        else if(notification_id=="notification-object-copy")Rml::GetSystemInterface()->SetClipboardText(session::inventory_uuid(*object));
        else if(notification_id=="notification-object-block" && !found->pending)block_from_notification(n);
        return;
    }
    if (current->IsClassSet("notification-person")) {
        // Not the row's own click, which opens or closes it.
        event.StopPropagation();
        if(event.GetType()=="click")if(auto avatar=session::parse_uuid(current->GetAttribute<Rml::String>("data-id","")))open_profile(*avatar,current->GetAttribute<Rml::String>("data-name",""));
        return;
    }
    if (current->IsClassSet("notification-row-title") || current->IsClassSet("notification-row-close")) {
        const int index=current->GetAttribute<int>("data-index",-1);
        if (index>=0 && std::size_t(index)<notifications_.size()) { if (current->IsClassSet("notification-row-close")) { if (!notifications_[index].pending) notifications_.erase(notifications_.begin()+index); } else notifications_[index].expanded=!notifications_[index].expanded; save_notifications(); render_notifications(); }
        return;
    }
    if (current->GetId()=="dock-outfits") {if (restore_window("outfits")) return;outfits_visible_=!outfits_visible_;outfits_refresh_={};apply_settings();return;}
    if (current->GetId()=="dock-logo" && event.GetType()=="click") {fold_dock(!dock_folded_);return;}
    if (current->GetId()=="dock-map" && event.GetType()=="click") {
        if (restore_window("world-map")) return;
        if (world_map_.open) {close_world_map();static_cast<UiWindow*>(kept_element("world-map"))->SetOpen(false);} else open_world_map();
        return;
    }
    if (current->GetId()=="outfits" && event.GetType()=="windowclose") {outfits_visible_=false;apply_settings();return;}
    if (current->GetId()=="outfits-gallery" || current->GetId()=="outfits-list-tab" || current->GetId()=="outfits-wearing" || current->GetId()=="outfits-collections") {
        outfit_item_selection_.clear();kept_element("outfit-item-menu")->SetClass("gone",true);
        kept_element("outfit-header-menu")->SetClass("gone",true);
        outfit_editing_=false;collection_editing_=false;kept_element("collections-set-name")->SetClass("gone",false);kept_element("outfits-save-row")->SetClass("gone",true);
        outfits_tab_=current->GetId()=="outfits-gallery"?0:current->GetId()=="outfits-list-tab"?1:current->GetId()=="outfits-wearing"?2:3;
        if(outfits_tab_==3 && inventory_model_ && !collection_initialized_ && !inventory_model_->outfit_busy()){collection_initialized_=true;ao::Edit edit;edit.kind=ao::Edit::collection_initialize;if(!inventory_model_->edit_outfit(std::move(edit)))collection_initialized_=false;}
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if (current->IsClassSet("outfit-choice")) {
        const bool right=event.GetType()=="mousedown" && event.GetParameter<int>("button",0)==1;
        if(!right && (event.GetType()!="click" || event.GetParameter<int>("button",0)!=0))return;
        const auto id=current->GetAttribute<Rml::String>("data-id","");
        if(id!=outfits_selected_)outfit_item_selection_.clear();
        kept_element("outfit-item-menu")->SetClass("gone",true);
        kept_element("outfit-header-menu")->SetClass("gone",true);
        if(!right)outfits_collapsed_=outfits_tab_==1 && id==outfits_selected_?!outfits_collapsed_:false;
        else if(id!=outfits_selected_)outfits_collapsed_=true;
        outfits_selected_=id;outfits_revision_=UINT64_MAX;outfits_refresh_={};
        if(right)outfit_header_context(event);return;
    }
    if(current->IsClassSet("outfit-item") && current->HasAttribute("data-id")) {
        const bool right=event.GetType()=="mousedown" && event.GetParameter<int>("button",0)==1;
        const bool left=event.GetType()=="click" && event.GetParameter<int>("button",0)==0;
        if(!left && !right)return;
        kept_element("outfit-header-menu")->SetClass("gone",true);
        const auto id=current->GetAttribute<Rml::String>("data-id","");
        Rml::ElementList rows;kept_element("outfits-body")->GetElementsByClassName(rows,"outfit-item");
        // Click selects one, Ctrl adds or removes one, Shift selects the rows from the last click (Ctrl+Shift adds them);
        // a right press outside the selection selects only that row.
        const bool control=event.GetParameter<int>("ctrl_key",0),shift=event.GetParameter<int>("shift_key",0);
        if(right){if(!outfit_item_selection_.contains(id)){outfit_item_selection_={id};outfit_item_anchor_=id;}}
        else {
            std::vector<std::string> order;for(auto* row:rows)if(row->HasAttribute("data-id"))order.push_back(row->GetAttribute<Rml::String>("data-id",""));
            const auto from=std::find(order.begin(),order.end(),outfit_item_anchor_),to=std::find(order.begin(),order.end(),id);
            if(shift && from!=order.end() && to!=order.end()) {
                if(!control)outfit_item_selection_.clear();
                outfit_item_selection_.insert(std::min(from,to),std::max(from,to)+1);
            } else {
                if(control){if(!outfit_item_selection_.erase(id))outfit_item_selection_.insert(id);}
                else outfit_item_selection_={id};
                outfit_item_anchor_=id;
            }
        }
        for(auto* row:rows)row->SetClass("selected",outfit_item_selection_.contains(row->GetAttribute<Rml::String>("data-id","")));
        if(right)outfit_item_context(event);else kept_element("outfit-item-menu")->SetClass("gone",true);
        event.StopPropagation();return;
    }
    const auto open_inventory_folder=[&](const std::string& id) {
        static_cast<Rml::ElementFormControlInput*>(kept_element("inventory-search"))->SetValue("");
        inventory_model_->search("");
        inventory_model_->enter(id,InventoryTab::all);
        inventory_tab_=InventoryTab::all;
        inventory_contents_active_=false;
        inventory_prefix_.clear();inventory_selection_.clear();inventory_double_click_.clear();
        kept_element("inventory-list")->SetScrollTop(0);
        inventory_reveal_folder_=true;
        inventory_revision_=UINT64_MAX;inventory_refresh_={};
    };
    if(current->GetId()=="outfit-item-edit") {
        kept_element("outfit-item-menu")->SetClass("gone",true);
        const auto id=kept_element("outfit-item-find-original")->GetAttribute<Rml::String>("data-id","");
        if(open_wearable_editor(id) || !inventory_model_)return;
        const auto original=inventory_model_->resolve_item(id);
        const auto item=inventory_model_->attachment(original?original->id:id);
        const auto worn=item?session::parse_uuid(item->id):std::nullopt;
        if(worn && edit_worn_ && edit_worn_(*worn))set_build_mode(true);
        else {outfits_message_="That attachment is not drawn in the world, so it cannot be edited";outfits_revision_=UINT64_MAX;outfits_refresh_={};}
        return;
    }
    if(current->GetId()=="outfit-item-find-original") {
        kept_element("outfit-item-menu")->SetClass("gone",true);
        if(!inventory_model_) return;
        const auto item=inventory_model_->resolve_item(current->GetAttribute<Rml::String>("data-id",""));
        if(!item || item->parent.empty()) return;
        open_inventory_folder(item->parent);
        restore_window("inventory");inventory_visible_=true;
        apply_settings();
        kept_element("inventory")->Focus();
        return;
    }
    if(current->GetId()=="outfit-items-add" || current->GetId()=="outfit-items-remove") {
        kept_element("outfit-item-menu")->SetClass("gone",true);
        const bool remove=current->GetId()=="outfit-items-remove";
        if(!session_ || session_state_!=session::State::online) {wear_outfit(false,remove,!remove,false,true);return;}
        bool accepted=true;
        for(const auto& item:outfit_item_targets(remove)) {
            const auto id=session::parse_uuid(item.id),owner=session::parse_uuid(item.owner);
            if(!id || !owner) {accepted=false;continue;}
            const bool clothing=item.type=="clothing" || item.type=="5" || item.type=="bodypart" || item.type=="13";
            session::AttachmentItem action{*id,*owner,item.flags,item.group_mask,item.everyone_mask,item.next_owner_mask,item.name,item.description};
            action.inventory_type=clothing?18:(item.inventory_type=="attach" || item.inventory_type=="17"?17:6);
            if(!(clothing?request_clothing(action,!remove):request_attachment(action,!remove))) accepted=false;
        }
        if(!accepted)outfits_message_="Item request failed";
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if(current->GetId()=="outfits-body" && event.GetType()=="scroll") {kept_element("outfit-item-menu")->SetClass("gone",true);kept_element("outfit-header-menu")->SetClass("gone",true);return;}
    if(current->GetId()=="collections-gallery"){collection_gallery_=!collection_gallery_;outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
    if(current->GetId()=="collections-categories" && event.GetType()=="change") {collection_category_=static_cast<Rml::ElementFormControlSelect*>(current)->GetValue();collection_set_.clear();collection_editing_=false;outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
    if(current->IsClassSet("collection-set")){const auto id=current->GetAttribute<Rml::String>("data-id","");if(!collection_gallery_ && !collection_expanded_.erase(id))collection_expanded_.insert(id);collection_set_=id;outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
    if(current->IsClassSet("collection-check")){auto id=current->GetAttribute<Rml::String>("data-id","");if(current->HasAttribute("checked"))collection_checked_.insert(id);else collection_checked_.erase(id);return;}
    if(current->GetId()=="collections-new-category" || current->GetId()=="collections-rename-category") {
        collection_name_action_=current->GetId()=="collections-new-category"?"create":"rename";auto* input=static_cast<Rml::ElementFormControlInput*>(kept_element("collections-name"));input->SetValue("");kept_element("collections-name-row")->SetClass("gone",false);input->Focus();return;
    }
    if(current->GetId()=="collections-name-cancel"){kept_element("collections-name-row")->SetClass("gone",true);return;}
    if(current->GetId()=="collections-name-save" || current->GetId()=="collections-delete-category" || current->GetId()=="collections-delete-set") {
        if(!inventory_model_ || !outfits_wear_folder_.empty() || wearing_.busy()){outfits_message_="Wait for the outfit change to finish";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
        ao::Edit edit;edit.item=collection_category_;edit.set=collection_set_;std::string action;
        if(current->GetId()=="collections-name-save"){edit.kind=collection_name_action_=="create"?ao::Edit::collection_create_category:ao::Edit::collection_rename_category;edit.name=static_cast<Rml::ElementFormControlInput*>(kept_element("collections-name"))->GetValue();action=collection_name_action_=="create"?"category":"rename";}
        else {edit.kind=current->GetId()=="collections-delete-set"?ao::Edit::collection_delete_set:ao::Edit::collection_delete_category;action=current->GetId()=="collections-delete-set"?"delete-set":"delete-category";}
        const auto queued=inventory_model_->edit_outfit(std::move(edit));
        if(!queued)outfits_message_=queued.refusal;
        else {
            outfits_message_.clear();kept_element("collections-name-row")->SetClass("gone",true);
            // The collection state forgets a deleted category or set once the server has deleted it (refresh_outfits).
            if(action=="delete-category" || action=="delete-set")outfit_follow_ups_[queued.ticket]={action,collection_category_,collection_set_};
            if(action=="category"){collection_category_=queued.created;collection_set_.clear();}
            else if(action=="delete-category"){collection_category_.clear();collection_set_.clear();}
            else if(action=="delete-set")collection_set_.clear();
        }
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if(current->GetId()=="collections-new-set" || current->GetId()=="collections-edit-set") {
        if(!inventory_model_ || !outfits_wear_folder_.empty() || wearing_.busy())return;
        if(current->GetId()=="collections-edit-set" && !inventory_model_->collections(collection_category_,collection_set_).selected_ready){outfits_message_="Set is still loading";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
        const bool existing=current->GetId()=="collections-edit-set";restore_window("collections-editor");outfit_editing_=false;kept_element("collections-set-name")->SetClass("gone",false);collection_editing_=true;collection_draft_.clear();collection_checked_.clear();
        auto view=inventory_model_->collections(collection_category_,collection_set_);auto* name=static_cast<Rml::ElementFormControlInput*>(kept_element("collections-set-name"));name->SetValue("");
        if(existing){for(const auto& set:view.sets)if(set.id==collection_set_)name->SetValue(set.name);for(const auto& item:view.items){auto id=item.linked.empty()?item.asset:item.linked;if(!id.empty() && collection_checked_.insert(id).second)collection_draft_.emplace_back(id,item.name);}}
        else collection_set_.clear();
        editing_target_=collection_set_;editing_category_=collection_category_;
        auto worn=inventory_model_->outfits({},true);for(const auto& item:worn.items)if(std::none_of(collection_draft_.begin(),collection_draft_.end(),[&](const auto& entry){return entry.first==item.id;}))collection_draft_.emplace_back(item.id,item.name);
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if(current->GetId()=="collections-cancel-set"){collection_editing_=false;outfit_editing_=false;kept_element("collections-set-name")->SetClass("gone",false);outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
    if(current->GetId()=="collections-add-item") {
        auto key=inventory_selection_.size()==1?*inventory_selection_.begin():std::string{};auto id=key.starts_with("i:")?key.substr(2):std::string{};
        auto item=inventory_model_?inventory_model_->clothing(id):std::optional<session::InventoryItem>{};if(!item && inventory_model_)item=inventory_model_->attachment(id);
        if(!item){outfits_message_="Select clothing or an attachment in Inventory";restore_window("inventory");inventory_visible_=true;apply_settings();}
        else {if(std::none_of(collection_draft_.begin(),collection_draft_.end(),[&](const auto& entry){return entry.first==item->id;}))collection_draft_.emplace_back(item->id,item->name);collection_checked_.insert(item->id);}
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if(current->GetId()=="collections-save-set") {
        if(!inventory_model_ || !outfits_wear_folder_.empty() || wearing_.busy()){outfits_message_="Wait for the outfit change to finish";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
        if(outfit_editing_ && outfits_tab_==2){wear_outfit(false,false,false,true);return;}
        ao::Edit edit;edit.kind=outfit_editing_?ao::Edit::outfit_edit:ao::Edit::collection_save_set;edit.item=editing_category_;edit.set=editing_target_;edit.name=static_cast<Rml::ElementFormControlInput*>(kept_element("collections-set-name"))->GetValue();
        for(const auto& [id,name]:collection_draft_)if(collection_checked_.contains(id))edit.items.push_back(id);
        const bool new_set=!outfit_editing_ && editing_target_.empty();
        const auto queued=inventory_model_->edit_outfit(std::move(edit));
        if(!queued)outfits_message_=queued.refusal;
        else {outfits_message_.clear();collection_editing_=false;outfit_editing_=false;if(new_set)collection_set_=queued.created;}
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if(current->GetId()=="collections-photo") {
        auto key=inventory_selection_.size()==1?*inventory_selection_.begin():std::string{};if(!key.starts_with("i:")){outfits_message_="Select a texture in Inventory";restore_window("inventory");inventory_visible_=true;apply_settings();}
        else if(inventory_model_) {ao::Edit edit;edit.kind=ao::Edit::outfit_photo;edit.set=collection_set_;edit.item=key.substr(2);const auto queued=inventory_model_->edit_outfit(std::move(edit));outfits_message_=queued?std::string{}:queued.refusal;}
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if(current->GetId()=="collections-wear" || current->GetId()=="collections-remove") {wear_outfit(true,current->GetId()=="collections-remove");return;}
    if (outfit_action=="outfits-edit") {
        if(!inventory_model_)return;restore_window("collections-editor");outfit_editing_=true;collection_editing_=true;collection_draft_.clear();collection_checked_.clear();
        auto view=inventory_model_->outfits(outfits_selected_,false);
        if(outfits_tab_==2){auto snapshot=inventory_model_->outfit_wear_snapshot(inventory_model_->current_outfit().value_or(""));view.selected_ready=bool(snapshot);if(snapshot){view.items=snapshot->current;for(auto& item:view.items)item.description=item.sort_key;}}
        if(!view.selected_ready){outfit_editing_=false;collection_editing_=false;outfits_message_="Outfit is still loading";outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
        editing_target_=outfits_selected_;editing_category_.clear();
        std::stable_sort(view.items.begin(),view.items.end(),[](const auto& a,const auto& b){return a.description<b.description;});for(const auto& link:view.items) {auto id=(link.type=="link" || link.type=="24")?(link.linked.empty()?link.asset:link.linked):link.id;auto item=inventory_model_->clothing(id);if(!item)item=inventory_model_->attachment(id);if(item && collection_checked_.insert(item->id).second)collection_draft_.emplace_back(item->id,item->name);}
        static_cast<Rml::ElementFormControlInput*>(kept_element("collections-set-name"))->SetValue("");kept_element("collections-set-name")->SetClass("gone",true);
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if (outfit_action=="outfits-wear") {wear_outfit();return;}
    if (outfit_action=="outfits-add" || outfit_action=="outfits-remove") {wear_outfit(false,outfit_action=="outfits-remove",outfit_action=="outfits-add");return;}
    if (current->GetId()=="outfits-save-as" || current->GetId()=="outfits-new") {outfits_name_action_=current->GetId()=="outfits-new"?"create":"save-as";outfits_name_target_.clear();static_cast<Rml::ElementFormControlInput*>(kept_element("outfits-name"))->SetValue("");kept_element("outfits-save-row")->SetClass("gone",false);kept_element("outfits-name")->Focus();return;}
    if(outfit_action=="outfits-manage" && (event.GetType()=="change" || current->IsClassSet("outfit-header-action"))) {
        auto* control=static_cast<Rml::ElementFormControlSelect*>(kept_element("outfits-manage"));auto action=current->IsClassSet("outfit-header-action")?current->GetAttribute<Rml::String>("data-manage",""):control->GetValue();if(action.empty())return;control->SetValue("");
        if(!inventory_model_ || !outfits_wear_folder_.empty() || wearing_.busy() || outfits_selected_.empty())return;
        if(action=="rename" || action=="duplicate") {
            outfits_name_action_=action;outfits_name_target_=outfits_selected_;auto view=inventory_model_->outfits(outfits_selected_,false);
            for(const auto& outfit:view.outfits)if(outfit.id==outfits_selected_)static_cast<Rml::ElementFormControlInput*>(kept_element("outfits-name"))->SetValue(outfit.name+(action=="duplicate"?" (copy)":""));
            kept_element("outfits-save-row")->SetClass("gone",false);kept_element("outfits-name")->Focus();
        } else if(action=="delete") {
            ao::Edit edit;edit.kind=ao::Edit::outfit_delete;edit.set=outfits_selected_;
            if(const auto queued=inventory_model_->edit_outfit(std::move(edit));!queued)outfits_message_=queued.refusal;
            else {outfits_selected_.clear();outfits_message_.clear();kept_element("outfits-save-row")->SetClass("gone",true);}
        }
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if (current->GetId()=="outfits-save-cancel") {kept_element("outfits-save-row")->SetClass("gone",true);return;}
    if (outfit_action=="outfits-save-confirm" || outfit_action=="outfits-photo" || outfit_action=="outfits-clear-photo" || outfit_action=="outfits-save-changes") {
        if(!inventory_model_ || !outfits_wear_folder_.empty() || wearing_.busy())return;
        ao::Edit edit;
        if (current->GetId()=="outfits-save-confirm") {
            edit.kind=outfits_name_action_=="create"?ao::Edit::outfit_create:outfits_name_action_=="rename"?ao::Edit::outfit_rename:outfits_name_action_=="duplicate"?ao::Edit::outfit_duplicate:ao::Edit::outfit_save_as;edit.set=outfits_name_target_;edit.name=static_cast<Rml::ElementFormControlInput*>(kept_element("outfits-name"))->GetValue();
        } else if(outfit_action=="outfits-save-changes") {edit.kind=ao::Edit::outfit_save_changes;edit.set=outfits_selected_;}
        else if(outfit_action=="outfits-clear-photo"){edit.kind=ao::Edit::outfit_photo;edit.set=outfits_selected_;}
        else {
            edit.kind=ao::Edit::outfit_photo;edit.set=outfits_selected_;
            if (inventory_selection_.size()==1 && inventory_selection_.begin()->starts_with("i:")) edit.item=inventory_selection_.begin()->substr(2);
            if (edit.item.empty()) {outfits_message_="Select a texture in Inventory";restore_window("inventory");inventory_visible_=true;apply_settings();outfits_revision_=UINT64_MAX;outfits_refresh_={};return;}
        }
        const auto kind=edit.kind;
        const auto queued=inventory_model_->edit_outfit(std::move(edit));
        if (!queued) outfits_message_=queued.refusal;
        else {
            outfits_message_.clear();kept_element("outfits-save-row")->SetClass("gone",true);
            // A new outfit shows selected in the list at once; one saved from what is worn becomes the active outfit
            // (queued behind it, so it goes out once the server has the outfit).
            if(!queued.created.empty()){outfits_selected_=queued.created;outfits_tab_=1;outfits_collapsed_=false;}
            if(kind==ao::Edit::outfit_save_as) {
                ao::Edit base;base.kind=ao::Edit::outfit_set_base;base.set=queued.created;
                if(const auto active=inventory_model_->edit_outfit(std::move(base)))outfit_follow_ups_[active.ticket]={"active-outfit",{},{}};
                else outfits_message_="Outfit saved, but it could not be made the active outfit";
            }
        }
        outfits_revision_=UINT64_MAX;outfits_refresh_={};return;
    }
    if (outfit_action=="outfits-inventory") {
        if (inventory_model_ && !outfits_selected_.empty() && outfits_tab_!=2) {inventory_tab_=InventoryTab::all;inventory_model_->enter(outfits_selected_);}
        else if (outfits_tab_==2) inventory_tab_=InventoryTab::worn;
        restore_window("inventory");inventory_visible_=true;inventory_revision_=UINT64_MAX;inventory_refresh_={};apply_settings();return;
    }
    if (current->GetId()=="dock-friends") { if (restore_window("friends")) return; friends_visible_=!friends_visible_; friends_refresh_={}; friends_dirty_=true; apply_settings(); return; }
    if (current->GetId()=="dock-inventory") { if (restore_window("inventory")) return; inventory_visible_=!inventory_visible_; apply_settings(); return; }
    if (current->GetId()=="friends" && event.GetType()=="windowclose") { friends_visible_=false; apply_settings(); return; }
    if (current->IsClassSet("dm-chiclet") && current->HasAttribute("data-id")) {
        const auto peer=session::parse_uuid(current->GetAttribute<Rml::String>("data-id",""));
        if (current->IsClassSet("room")) {if (const auto it=peer ? group_chats_.find(*peer) : group_chats_.end();it!=group_chats_.end()) open_room(it->second,true);}
        else if (peer)
            if (auto it=direct_messages_.find(*peer);it!=direct_messages_.end())
                open_direct_message(*peer,it->second.name);
        return;
    }
    if (current->GetId()=="avatar-group-mute") {mute_in_room(current);return;}
    if (current->GetId().starts_with("dm-") && (group_chat_event(event) || direct_message_event(event))) return;

    if (current->IsClassSet("dm-chiclet")) {
        auto* window=static_cast<UiWindow*>(kept_element("dm-preview"));
        const auto person=current->GetAttribute<Rml::String>("data-person","");
        const bool close=window->IsOpen() && window->GetAttribute<Rml::String>("data-person","")==person;
        Rml::ElementList chips,threads,drafts;
        kept_element("dm-chiclets")->GetElementsByClassName(chips,"dm-chiclet");
        document_->GetElementsByClassName(threads,"dm-thread");
        document_->GetElementsByClassName(drafts,"dm-draft");
        for (auto* chip : chips) chip->SetClass("active",!close && chip==current);
        if (close) { window->SetOpen(false); return; }
        for (auto* thread : threads) thread->SetClass("gone",thread->GetAttribute<Rml::String>("data-person","")!=person);
        for (auto* draft : drafts) draft->SetClass("gone",draft->GetAttribute<Rml::String>("data-person","")!=person);
        window->SetAttribute("data-person",person);
        window->SetAttribute("title",current->GetAttribute<Rml::String>("title",""));
        Rml::ElementList portraits; current->GetElementsByTagName(portraits,"img");
        window->SetAttribute("icon",portraits.empty()?"dm/avatar-fallback.png":portraits[0]->GetAttribute<Rml::String>("src","dm/avatar-fallback.png"));
        Rml::ElementList badges; current->GetElementsByClassName(badges,"dm-unread");
        for (auto* badge : badges) badge->SetClass("gone",true);
        window->SetOpen(true,false);
        return;
    }
    if (current->GetId()=="dm-preview" && (event.GetType()=="windowclose" || event.GetType()=="windowaction")) {
        if (event.GetType()=="windowaction") static_cast<UiWindow*>(current)->SetOpen(false);
        Rml::ElementList chips; kept_element("dm-chiclets")->GetElementsByClassName(chips,"dm-chiclet");
        for (auto* chip : chips) {
            if (event.GetType()=="windowclose" && chip->GetAttribute<Rml::String>("data-person","")==current->GetAttribute<Rml::String>("data-person","")) chip->GetParentNode()->RemoveChild(chip);
            else chip->SetClass("active",false);
        }
        return;
    }
    // ".." goes up a folder, with the folder it came from selected and in view.
    if (current->GetId()=="inventory-list-up") {
        const auto parent=current->GetAttribute<Rml::String>("data-id","");
        if (event.GetType()=="dblclick" && event.GetParameter<int>("button",0)==0 && inventory_model_ && !parent.empty()) {
            const auto from=inventory_model_->view(0,0,0).selected;
            open_inventory_folder(parent);
            inventory_contents_active_=true;inventory_selection_={"f:"+from};inventory_reveal_item_=inventory_model_->content_index(from);
        }
        return;
    }
    if (current->IsClassSet("inventory-row")) {
        const auto id=current->GetAttribute<Rml::String>("data-id","");
        const bool folder=current->GetAttribute<Rml::String>("data-kind","")=="folder";
        const auto key=std::string(folder?"f:":"i:")+id;
        if (event.GetType()=="mousedown" && event.GetParameter<int>("button",0)==1) {
            inventory_context(id,folder,true,event);
        } else if (event.GetType()=="dblclick" && event.GetParameter<int>("button",0)==0) {
            if (folder && inventory_model_) {
                open_inventory_folder(id);
                inventory_double_click_=key;
            } else if (!folder) inventory_action(id);
        } else if (event.GetType()=="click" && event.GetParameter<int>("button",0)==0) {
            const bool suppress=inventory_double_click_==key || (!inventory_drag_.empty() && inventory_selection_.contains(key));
            inventory_double_click_.clear();
            if (!suppress) {
                inventory_contents_active_=true;
                // Recent and Worn list the selected folder's entries, so clicking an item no longer moves to its folder.
                if (folder && inventory_tab_!=InventoryTab::all && inventory_model_) {
                    inventory_model_->enter(id,inventory_tab_);
                    inventory_reveal_folder_=true;
                    inventory_refresh_={};
                }
                // Ctrl adds or removes one row; Shift selects every row from the last clicked one (Ctrl+Shift adds that range).
                const bool control=event.GetParameter<int>("ctrl_key",0),shift=event.GetParameter<int>("shift_key",0);
                bool ranged=false;
                if (shift && !inventory_selection_anchor_.empty() && inventory_model_) {
                    const auto all=inventory_model_->view(0,0,std::size_t(1)<<20,inventory_tab_).contents;
                    std::vector<std::string> keys;keys.reserve(all.size());
                    for (const auto& entry:all) {
                        const auto* entry_folder=std::get_if<session::InventoryFolder>(&entry);
                        keys.push_back(entry_folder?"f:"+entry_folder->id:"i:"+std::get<session::InventoryItem>(entry).id);
                    }
                    const auto from=std::find(keys.begin(),keys.end(),inventory_selection_anchor_),to=std::find(keys.begin(),keys.end(),key);
                    if (from!=keys.end() && to!=keys.end()) {
                        if (!control) inventory_selection_.clear();
                        inventory_selection_.insert(std::min(from,to),std::max(from,to)+1);ranged=true;
                    }
                }
                if (!ranged) {
                    // A Shift range that cannot be placed (no earlier click, or rows the folder listing does not hold) adds the row.
                    if (shift) inventory_selection_.insert(key);
                    else if (control) {if (!inventory_selection_.erase(key)) inventory_selection_.insert(key);}
                    else {inventory_selection_.clear();inventory_selection_.insert(key);}
                    inventory_selection_anchor_=key;
                }
                inventory_revision_=UINT64_MAX; inventory_refresh_={};
                auto* rows=kept_element("inventory-list-rows");
                for (int i=0;i<rows->GetNumChildren();++i) {
                    auto* row=rows->GetChild(i);
                    const auto kind=row->GetAttribute<Rml::String>("data-kind","");
                    row->SetClass("selected",inventory_selection_.contains(std::string(kind=="folder"?"f:":"i:")+row->GetAttribute<Rml::String>("data-id","")));
                }
            }
        }
        return;
    }
    if (current->IsClassSet("inventory-folder") || current->IsClassSet("inventory-expander")) {
        if (event.GetType()=="mousedown") {
            if (event.GetParameter<int>("button",0)==1) inventory_context(current->GetAttribute<Rml::String>("data-id",""),true,false,event);
            return;
        }
        if(event.GetParameter<int>("button",0)!=0)return;
        if (inventory_model_) {
            const auto id=current->GetAttribute<Rml::String>("data-id","");
            const bool expand=current->IsClassSet("inventory-expander");
            if (!expand) inventory_contents_active_=false;
            if (!expand && event.GetType()=="click" && !inventory_drag_.empty()) return;
            // Ctrl adds or removes a folder and Shift selects every folder row from the last one clicked, starting from the
            // open folder; neither opens the folder. The menu and drags then act on all of them.
            const bool control=event.GetParameter<int>("ctrl_key",0),shift=event.GetParameter<int>("shift_key",0);
            if (!expand && event.GetType()=="click" && (control || shift)) {
                const auto key="f:"+id;
                if (inventory_selection_.empty())
                    if (const auto open=inventory_model_->view(0,0,0,inventory_tab_).selected;!open.empty()) {
                        inventory_selection_.insert("f:"+open);
                        if (inventory_tree_anchor_.empty()) inventory_tree_anchor_=open;
                    }
                bool ranged=false;
                if (shift && !inventory_tree_anchor_.empty()) {
                    const auto rows=inventory_model_->view(0,0,std::size_t(1)<<20,inventory_tab_).folders;
                    const auto at=[&](const std::string& folder){return std::find_if(rows.begin(),rows.end(),[&](const auto& row){return row.folder.id==folder;});};
                    auto from=at(inventory_tree_anchor_),to=at(id);
                    if (from!=rows.end() && to!=rows.end()) {
                        if (!control) inventory_selection_.clear();
                        if (to<from) std::swap(from,to);
                        for (auto row=from;row<=to;++row) inventory_selection_.insert("f:"+row->folder.id);
                        ranged=true;
                    }
                }
                if (!ranged) {
                    if (shift) inventory_selection_.insert(key);
                    else if (!inventory_selection_.erase(key)) inventory_selection_.insert(key);
                    inventory_tree_anchor_=id;
                }
                inventory_revision_=UINT64_MAX; inventory_refresh_={};
                return;
            }
            if (!expand) {inventory_selection_.clear();inventory_tree_anchor_=id;}
            if (expand || event.GetType()=="dblclick") {
                if (current->IsClassSet("inventory-pinned")) inventory_model_->toggle_pin(id);
                else inventory_model_->toggle(id,inventory_tab_);
            }
            if (!expand) {
                if (event.GetType()=="click") inventory_model_->select(id,inventory_tab_);
                if (inventory_tab_==InventoryTab::all) kept_element("inventory-list")->SetScrollTop(0);
            }
            inventory_revision_=UINT64_MAX; inventory_refresh_={};
        }
        return;
    }
    if (current->IsClassSet("settings-link")) {
        select_settings_page(current->GetAttribute<Rml::String>("data-page",""),current->GetAttribute<Rml::String>("data-group",""));
        return;
    }
    if(chat_object_menu_event(event))return;
    const auto& id = event.GetCurrentElement()->GetId();
    if(id=="object-menu-zoom" && event.GetType()=="click") {
        const auto key=object_menu_zoom_;
        hide_object_menu();
        if(key && zoom_object_)zoom_object_(*key);
        return;
    }
    if(id=="object-menu-sit" && event.GetType()=="click") {
        const auto target=sit_action_ ? sit_action_() : std::nullopt;
        hide_object_menu();
        if(session_ && target)session_->request_seat({*target});
        return;
    }
    if(id=="stand-up" && event.GetType()=="click") {
        if(session_ && stand_target_)session_->request_seat({*stand_target_,true});
        else if(session_ && ground_sitting_)session_->request_ground_seat(true);
        return;
    }
    if(id=="object-menu-detach" && event.GetType()=="click") {
        if(!object_menu_detach_item_ || current->HasAttribute("disabled"))return;
        const auto item=object_menu_detach_item_();
        hide_object_menu();
        if(item && item->id!=session::Uuid{} && session_)request_attachment(*item,false);
        return;
    }
    if(id=="object-menu-show-inventory" && event.GetType()=="click") {
        if(!object_menu_detach_item_ || current->HasAttribute("disabled"))return;
        const auto item=object_menu_detach_item_();
        hide_object_menu();
        if(!item || item->id==session::Uuid{})return;
        restore_window("inventory");inventory_visible_=true;apply_settings();
        inventory_context_folder_=false;show_inventory_original(session::inventory_uuid(item->id));
        kept_element("inventory")->Focus();
        return;
    }
    if(id=="water-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.water={};set_graphics_settings(settings);
        for(const auto& control:water_controls)UserPrefs::Save(control.key,settings.water.*control.member);
        UserPrefs::Save("graphics.water.nearby_reflections",true);UserPrefs::Save("graphics.water.planar_reflections",true);UserPrefs::Save("graphics.water.cloud_reflections",true);return;
    }
    if(id=="dof-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.depth_of_field={};set_graphics_settings(settings);
        for(const auto& control:depth_of_field_controls)UserPrefs::Save(control.key,settings.depth_of_field.*control.member);
        return;
    }
    if(id=="hdr-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.hdr={};set_graphics_settings(settings);
        for(const auto& control:hdr_controls)UserPrefs::Save(control.key,settings.hdr.*control.member);
        UserPrefs::Save("graphics.hdr.enabled",settings.hdr.enabled);return;
    }
    if(id=="bloom-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.bloom={};set_graphics_settings(settings);
        for(const auto& control:bloom_controls)UserPrefs::Save(control.key,settings.bloom.*control.member);
        UserPrefs::Save("graphics.bloom.automatic",settings.bloom.automatic);return;
    }
    if(id=="shadow-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.shadows={};settings.sun_shadows=true;set_graphics_settings(settings);
        for(const auto& control:shadow_controls)UserPrefs::Save(control.key,settings.shadows.*control.member);
        UserPrefs::Save("graphics.sun_shadows",true);UserPrefs::Save("graphics.contact_shadows",settings.shadows.contact);
        UserPrefs::Save("graphics.shadows.projector_soft",settings.shadows.projector_soft);UserPrefs::Save("graphics.shadows.cache_middle",settings.shadows.cache_middle);UserPrefs::Save("graphics.shadows.projector_contact",settings.shadows.projector_contact);return;
    }
    if(id=="ambient-occlusion-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.ambient_occlusion={};set_graphics_settings(settings);
        for(const auto& control:ambient_occlusion_controls)UserPrefs::Save(control.key,settings.ambient_occlusion.*control.member);
        UserPrefs::Save("graphics.ambient_occlusion.enabled",settings.ambient_occlusion.enabled);return;
    }
    if(id=="ssgi-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.screen_gi={};set_graphics_settings(settings);
        for(const auto& control:screen_gi_controls)UserPrefs::Save(control.key,settings.screen_gi.*control.member);
        UserPrefs::Save("graphics.ssgi.enabled",settings.screen_gi.enabled);return;
    }
    if(id=="ssr-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.screen_reflections={};settings.probes={};set_graphics_settings(settings);
        for(const auto& control:probe_controls)UserPrefs::Save(control.key,settings.probes.*control.member);
        for(const auto& control:screen_reflection_controls)UserPrefs::Save(control.key,settings.screen_reflections.*control.member);
        UserPrefs::Save("graphics.ssr.enabled",settings.screen_reflections.enabled);return;
    }
    if(id=="motion-blur-reset" && event.GetType()=="click") {
        // The look returns to its defaults; whether motion blur is on stays as it was.
        auto settings=graphics_settings();const bool enabled=settings.motion_blur.enabled;
        settings.motion_blur={};settings.motion_blur.enabled=enabled;set_graphics_settings(settings);
        for(const auto& control:motion_blur_controls)UserPrefs::Save(control.key,settings.motion_blur.*control.member);
        UserPrefs::Save("graphics.motion_blur.camera",true);UserPrefs::Save("graphics.motion_blur.objects",true);return;
    }
    if(id=="post-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.sun_flare={};settings.post={};set_graphics_settings(settings);
        for(const auto& control:post_controls)UserPrefs::Save(control.key,settings.post.*control.member);
        for(const auto& control:sun_flare_controls)UserPrefs::Save(control.key,settings.sun_flare.*control.member);
        UserPrefs::Save("graphics.sun_flare.enabled",settings.sun_flare.enabled);return;
    }
    if(id=="volumetric-fog-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.volumetric_fog={};set_graphics_settings(settings);
        for(const auto& control:volumetric_fog_controls)UserPrefs::Save(control.key,settings.volumetric_fog.*control.member);
        UserPrefs::Save("graphics.volumetric_fog.enabled",settings.volumetric_fog.enabled);return;
    }
    if(id=="physical-sky-reset" && event.GetType()=="click") {
        // The look returns to its tuned defaults; whether the physical sky is on stays as it was.
        auto settings=graphics_settings();settings.physical_sky_look={};set_graphics_settings(settings);
        for(const auto& control:physical_sky_controls)UserPrefs::Save(control.key,settings.physical_sky_look.*control.member);
        UserPrefs::Save("graphics.physical_sky.matched",settings.physical_sky_look.matched);return;
    }
    if(id=="clouds-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.clouds={};set_graphics_settings(settings);
        save_cloud_settings(settings.clouds);return;
    }
    if(event.GetType()=="change" && (id=="cloud-mode" || id=="cloud-quality" || std::ranges::any_of(cloud_controls,[&](const CloudControl& c) {return id==c.id;}))) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        save_cloud_settings(settings.clouds);
        set_graphics_settings(settings);return;
    }
    if(id=="rez-replay" && event.GetType()=="click") {if(replay_rez_)replay_rez_();return;}
    if(id=="rez-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.rez={};set_graphics_settings(settings);
        save_rez_settings(settings.rez);return;
    }
    if(event.GetType()=="change" && (id=="rez-style" || std::ranges::any_of(rez_controls,[&](const RezControl& c) {return id==c.id;}))) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        save_rez_settings(settings.rez);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="focus" && (id.find("rez-")==0 || id.find("cloud-")==0 || id=="clouds-reset")) {
        Rml::ScrollIntoViewOptions options;options.behavior=Rml::ScrollBehavior::Instant;
        options.vertical=Rml::ScrollAlignment::Nearest;options.horizontal=Rml::ScrollAlignment::Nearest;
        current->ScrollIntoView(options);return;
    }
    if(id=="skin-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.skin={};set_graphics_settings(settings);
        for(const auto& control:skin_controls)UserPrefs::Save(control.key,settings.skin.*control.member);
        UserPrefs::Save("graphics.skin.enabled",settings.skin.enabled);UserPrefs::Save("graphics.skin.outfit",settings.skin.outfit);
        UserPrefs::Save("graphics.skin.hair_shadows",settings.skin.hair_shadows);return;
    }
    if(id=="hair-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.hair={};set_graphics_settings(settings);
        for(const auto& control:hair_controls)UserPrefs::Save(control.key,settings.hair.*control.member);
        UserPrefs::Save("graphics.hair.enabled",settings.hair.enabled);UserPrefs::Save("graphics.hair.styled",settings.hair.styled);return;
    }
    if(id=="avatar-physics-reset" && event.GetType()=="click") {
        auto settings=graphics_settings();settings.avatar_physics={};set_graphics_settings(settings);
        for(const auto& control:avatar_physics_controls)UserPrefs::Save(control.key,settings.avatar_physics.*control.member);
        UserPrefs::Save("graphics.avatar_physics.enabled",settings.avatar_physics.enabled);UserPrefs::Save("graphics.avatar_physics.others",settings.avatar_physics.others);return;
    }
    if(id=="camera-smoothing" && event.GetType()=="change" && !restoring_preferences_) {
        const auto text=static_cast<Rml::ElementFormControlInput*>(current)->GetValue();
        float value=default_camera_smoothing;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
        camera_smoothing_=parsed.ec==std::errc{} && parsed.ptr==text.data()+text.size() ? bounded_camera_smoothing(value) : default_camera_smoothing;
        kept_element("camera-smoothing-value")->SetInnerRML(slider_value(camera_smoothing_)+" s");
        UserPrefs::Save(camera_smoothing_key,camera_smoothing_);return;
    }
    if(id=="camera-smoothing-reset" && event.GetType()=="click") {
        restoring_preferences_=true;
        set_camera_smoothing(default_camera_smoothing);
        restoring_preferences_=false;
        UserPrefs::Save(camera_smoothing_key,default_camera_smoothing);return;
    }
    if (now_playing_event(event)) return;
    if (id=="parcel-music-toggle") {
        if (parcel_music_ && session_ && !current->HasAttribute("disabled")) {
            const bool stopping=parcel_music_->active();
            parcel_music_->set_url(session_->parcel_music_url(),false);
            if (!stopping || parcel_music_->active()) parcel_music_->toggle();
            update_parcel_music();
        }
        return;
    }
    for (std::size_t i=0;i<audio_mute_ids.size();++i) if (id==audio_mute_ids[i]) {
        audio_muted_[i]=!audio_muted_[i];UserPrefs::Save(audio_mute_keys[i],audio_muted_[i]);sync_music_controls();return;
    }
    if (id=="parcel-music-mixer") {open_settings();select_settings_page("audio","general");return;}
    // The avatar tab's items run the own-avatar entries of the avatar menu, pointed at oneself.
    if (const auto forward=current->GetAttribute<Rml::String>("data-forward","");!forward.empty()) {
        kept_element("menu-self-popup")->SetClass("gone",true);sync_top_menus();
        const auto self=session_?session_->hover_height().avatar:session::Uuid{};
        if (self==session::Uuid{}) return;
        std::string name;
        if (auto names=session_->avatar_names()) if (const auto found=names->get(self)) name=found->display;
        auto* menu=kept_element("avatar-menu");const auto avatar=session::inventory_uuid(self);
        menu->SetAttribute("data-avatar",avatar);menu->SetAttribute("data-name",name.empty()?avatar:name);
        if (auto* target=kept_element(forward.c_str())) target->Click();
        return;
    }
    if (id=="parcel-music-mute" || id=="parcel-music-settings-mute") {
        music_muted_=!music_muted_;
        UserPrefs::Save("audio.music_muted",music_muted_);
        sync_music_controls();
        return;
    }
    if (event.GetType()=="change") for (std::size_t i=0;i<audio_volume_ids.size();++i) if (id==audio_volume_ids[i]) {
        if (restoring_preferences_) return;
        const auto value=static_cast<Rml::ElementFormControlInput*>(current)->GetValue();
        float volume=0;
        const auto parsed=std::from_chars(value.data(),value.data()+value.size(),volume);
        if (parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && std::isfinite(volume)) {
            audio_volumes_[i]=std::clamp(volume,0.f,1.f);
            UserPrefs::Save(audio_volume_keys[i],audio_volumes_[i]);
            text(kept_element(std::string(audio_volume_ids[i])+"-value"),percent_value(audio_volumes_[i]));
        }
        return;
    }
    if ((id=="parcel-music-volume" || id=="parcel-music-quick-volume" || id=="now-playing-volume") && event.GetType()=="change") {
        if (restoring_preferences_) return;
        const auto value=static_cast<Rml::ElementFormControlInput*>(current)->GetValue();
        float volume=0;
        const auto parsed=std::from_chars(value.data(),value.data()+value.size(),volume);
        if (parsed.ec==std::errc{} && parsed.ptr==value.data()+value.size() && std::isfinite(volume)) {
            music_volume_=std::clamp(volume,0.f,1.f);
            sync_music_controls(current);
            UserPrefs::Save("audio.music_volume",music_volume_);
        }
        return;
    }
    if(event.GetType()=="change")for(const auto& control:probe_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.probes.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:shadow_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.shadows.*control.member);
        set_graphics_settings(settings);return;
    }
    if(id=="taa-sharpen" && event.GetType()=="change") {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save("graphics.taa_sharpen",settings.taa_sharpen);
        set_graphics_settings(settings);return;
    }
    if(id=="shading-rate-threshold" && event.GetType()=="change") {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save("graphics.shading_rate_threshold",settings.shading_rate_threshold);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:depth_of_field_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.depth_of_field.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:hdr_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.hdr.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:bloom_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.bloom.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:ambient_occlusion_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.ambient_occlusion.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:screen_gi_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.screen_gi.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:screen_reflection_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.screen_reflections.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:motion_blur_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.motion_blur.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:post_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.post.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:sun_flare_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.sun_flare.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:volumetric_fog_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.volumetric_fog.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:physical_sky_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.physical_sky_look.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:skin_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.skin.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:hair_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.hair.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change")for(const auto& control:avatar_physics_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.avatar_physics.*control.member);
        set_graphics_settings(settings);return;
    }
    if(event.GetType()=="change" && (id=="day-time" || id=="day-time-fine")) {
        if(restoring_preferences_ || !choose_environment())return;
        const auto value=[&](const char* control,float fallback) {
            const auto text=static_cast<Rml::ElementFormControlInput*>(kept_element(control))->GetValue();
            float v=fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),v);
            return parsed.ec==std::errc{} && std::isfinite(v) ? v : fallback;
        };
        // The fine slider moves the time by up to an hour either way of the coarse one.
        const float coarse=std::clamp(value("day-time",.5f),0.f,1.f),fine=std::clamp(value("day-time-fine",0.f),-60.f,60.f);
        float position=coarse+fine/1440;position-=std::floor(position);
        day_slider_=coarse;day_fine_=fine;
        set_day_position(position);show_day_time(position,fine);
        return;
    }
    if(event.GetType()=="change")for(const auto& control:water_controls)if(id==control.id) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(control.key,settings.water.*control.member);
        set_graphics_settings(settings);return;
    }
    // Antialiasing and resolution scaling go together: picking a method turns scaling on, None turns it off, and
    // scaling with no method picks temporal. The Antialiasing page has its own copies of the two scaling controls.
    if(event.GetType()=="change" && (id=="antialiasing" || id=="resolution-scaling" || id=="resolution-scale" || id=="aa-resolution-scaling" || id=="aa-resolution-scale")) {
        if(restoring_preferences_)return;
        restoring_preferences_=true;
        if(id=="aa-resolution-scaling") {
            auto* scaling=kept_element("resolution-scaling");
            if(current->HasAttribute("checked"))scaling->SetAttribute("checked","");else scaling->RemoveAttribute("checked");
        }
        if(id=="aa-resolution-scale")
            static_cast<Rml::ElementFormControlSelect*>(kept_element("resolution-scale"))->SetValue(static_cast<Rml::ElementFormControlSelect*>(current)->GetValue());
        restoring_preferences_=false;
        auto settings=graphics_settings();
        if(id=="antialiasing")settings.resolution_scaling=settings.temporal_aa || settings.dlss;
        else if(settings.resolution_scaling && !settings.dlss)settings.temporal_aa=true;
        UserPrefs::Save("graphics.temporal_aa",settings.temporal_aa);UserPrefs::Save("graphics.dlss",settings.dlss);
        UserPrefs::Save("graphics.resolution_scaling",settings.resolution_scaling);UserPrefs::Save("graphics.resolution_scale",settings.resolution_scale);
        set_graphics_settings(settings);apply_settings();return;
    }
    if(event.GetType()=="change" && id=="graphics-preset") {
        // The options are made in code, so the drop-down picks one as a document being loaded first updates.
        if(restoring_preferences_ || current->GetOwnerDocument()!=document_)return;
        auto settings=graphics_settings();
        if(const auto* preset=graphics_preset(static_cast<Rml::ElementFormControlSelect*>(current)->GetValue())) {
            apply_graphics_preset(settings,*preset);
            for(const auto& [key,value]:preset->values)if(const auto* setting=agent_setting(key))UserPrefs::Save(key,setting->get(settings));
        }
        set_graphics_settings(settings);apply_settings();return;
    }
    if(event.GetType()=="change")for(const auto& choice:graphics_choices)if(id==choice.control) {
        if(restoring_preferences_)return;
        const auto settings=graphics_settings();
        UserPrefs::Save(choice.key,settings.*choice.member);
        set_graphics_settings(settings);return;
    }
    if (event.GetType()=="change") for (const auto& preference : toggle_preferences) {
        if (id==preference.control) {
            if (restoring_preferences_) return;
            UserPrefs::Save(preference.key,current->HasAttribute("checked"));
            if (id=="parcel-music-autoplay" && current->HasAttribute("checked") && parcel_music_ && session_) {
                parcel_music_->set_url(session_->parcel_music_url(),false);
                if (!parcel_music_->active()) parcel_music_->toggle();
                update_parcel_music();
            }
            apply_settings(); return;
        }
    }
    if (event.GetType()=="handledrag") for (const auto& [window, key] : window_geometry_preferences) {
        if (id!=window) continue;
        // Resolve right/bottom anchoring and size limits before saving the resulting rectangle.
        context_->Update();
        UserPrefs::Save(key, static_cast<UiWindow*>(current)->Geometry());
        return;
    }
    if (id=="inventory-all" || id=="inventory-recent" || id=="inventory-worn" || id=="inventory-favorites") {
        const auto tab=id=="inventory-all"?InventoryTab::all:id=="inventory-recent"?InventoryTab::recent:
            id=="inventory-worn"?InventoryTab::worn:InventoryTab::favorites;
        if (inventory_tab_==tab) return;
        inventory_tab_=tab; inventory_reveal_folder_=false;
        inventory_prefix_.clear();
        inventory_selection_.clear(); inventory_double_click_.clear();
        kept_element("inventory-tree")->SetScrollTop(0);
        kept_element("inventory-list")->SetScrollTop(0);
        kept_element("inventory-item-menu")->SetClass("gone",true);
        inventory_revision_=UINT64_MAX; inventory_refresh_={};
        return;
    }
    if (id=="inventory-copy" || id=="inventory-cut" || id=="inventory-paste") {
        if (!current->HasAttribute("disabled")) inventory_clipboard_selection(id=="inventory-copy"?'C':id=="inventory-cut"?'X':'V');
        return;
    }
    if (id=="inventory-delete") {
        if (!current->HasAttribute("disabled")) {std::set<std::string> targets;for (const auto& key:inventory_selection_) targets.insert(key.substr(2));inventory_delete(targets);}
        return;
    }
    if (id=="inventory-star") {
        if (inventory_model_) {
            const auto folder=inventory_contents_active_?std::string{}:inventory_model_->view(0,0,0,inventory_tab_).selected;
            if (inventory_model_->toggle_favorites(inventory_star_selection(folder))) {
                current->SetAttribute("disabled","");
                inventory_refresh_={};
            }
        }
        return;
    }
    if (id=="inventory-pins" || id=="inventory-tree" || id=="inventory-list") {
        if (event.GetType()=="scroll") { if (!inventory_updating_) {inventory_refresh_={};kept_element("inventory-item-menu")->SetClass("gone",true);} }
        else if (event.GetType()=="mousedown") {
            auto* target=event.GetTargetElement();
            while (target && target!=current && !target->IsClassSet("inventory-row") && !target->IsClassSet("inventory-folder") && !target->IsClassSet("inventory-expander")) target=target->GetParentNode();
            // The tree and the contents keep one selection between them: moving to the other pane starts a new one
            // (opening or closing a branch of the tree leaves it alone).
            if (!(target && target->IsClassSet("inventory-expander")) && std::exchange(inventory_contents_active_,id=="inventory-list")!=inventory_contents_active_)
                inventory_selection_.clear();
            inventory_prefix_.clear();
            inventory_revision_=UINT64_MAX; inventory_refresh_={};
            if (target==current) {
                if (event.GetParameter<int>("button",0)==0) {inventory_selection_.clear();inventory_revision_=UINT64_MAX;inventory_refresh_={};}
                else if (inventory_tab_==InventoryTab::all && id=="inventory-list" && event.GetParameter<int>("button",0)==1 && inventory_model_) inventory_context(inventory_model_->view(0,0,0).selected,true,true,event);
            }
        }
        return;
    }
    if (id=="inventory-search") {
        if (event.GetType()=="focus") {current->RemoveAttribute("placeholder");return;}
        if (event.GetType()=="blur") {current->SetAttribute("placeholder",current->GetAttribute<Rml::String>("data-placeholder",""));return;}
        inventory_prefix_.clear();
        if (inventory_model_) inventory_model_->search(static_cast<Rml::ElementFormControlInput*>(current)->GetValue());
        if (inventory_tab_==InventoryTab::all) kept_element("inventory-tree")->SetScrollTop(0);
        else {
            inventory_selection_.clear();
            kept_element("inventory-list")->SetScrollTop(0);
        }
        inventory_revision_=UINT64_MAX; inventory_refresh_={}; return;
    }
    if (id=="inventory-search-clear") {
        auto* input=static_cast<Rml::ElementFormControlInput*>(kept_element("inventory-search"));
        input->SetValue("");
        inventory_prefix_.clear();
        if (inventory_model_) inventory_model_->search("");
        if (inventory_tab_==InventoryTab::all) kept_element("inventory-tree")->SetScrollTop(0);
        else {inventory_selection_.clear();kept_element("inventory-list")->SetScrollTop(0);}
        current->SetClass("gone",true);
        input->Focus();
        inventory_revision_=UINT64_MAX; inventory_refresh_={}; return;
    }
    if (id=="inventory-menu-find-original") {
        if (current->HasAttribute("disabled")) return;
        kept_element("inventory-item-menu")->SetClass("gone",true);
        show_inventory_original(inventory_context_item_);
        return;
    }
    if (id=="inventory-retry") { if (inventory_model_) inventory_model_->retry(); inventory_refresh_={}; return; }
    if (current->HasAttribute("data-new")) {if (event.GetType()=="click") inventory_new(current); return;}
    if (id=="inventory-create") {open_inventory_create_menu(); return;}
    if (id=="inventory-display") {auto* menu=kept_element("inventory-display-menu");menu->SetClass("gone",!menu->IsClassSet("gone"));return;}
    if (id=="inventory-add-new" || id=="inventory-menu-attach-to" || id=="inventory-menu-attach-hud") {open_inventory_submenu(id.c_str()); return;}
    if (current->HasAttribute("data-point")) {
        if (current->HasAttribute("disabled")) return;
        // Attach to a point: every selected object not worn, added to what is there already.
        kept_element("inventory-item-menu")->SetClass("gone",true);
        const auto point=std::uint8_t(std::clamp(current->GetAttribute<int>("data-point",0),1,55));
        const auto attach=inventory_attachment_targets();bool ok=session_ && session_state_==session::State::online && !attach.detach && !attach.items.empty();
        for (const auto& item:attach.items) if (ok) ok=wearing_.wear_at(item.id,point);
        if (!ok) {inventory_notice_="Attachment request failed";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};}
        return;
    }
    if (id=="inventory-menu-play" || id=="inventory-menu-share" || id=="inventory-menu-copy-uuid" || id=="inventory-menu-copy-asset" || id=="inventory-menu-upload") {
        kept_element("inventory-item-menu")->SetClass("gone",true);
        if (!inventory_model_) return;
        const auto targets=inventory_context_targets();
        const auto notice=[&](std::string message){inventory_notice_=std::move(message);inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};};
        if (id=="inventory-menu-play") play_inventory_item(inventory_context_item_);
        else if (id=="inventory-menu-share") open_share_picker({targets.begin(),targets.end()});
        else if (id=="inventory-menu-upload") open_texture_upload(inventory_context_item_);
        else {
            // One id a line, in the order the entries were picked out.
            std::string ids;const bool asset=id=="inventory-menu-copy-asset";
            for (const auto& target:targets) {
                const auto item=asset?inventory_model_->resolve_item(target):std::optional<session::InventoryItem>{};
                const auto value=asset?(item?item->asset:std::string{}):inventory_model_->resolve(target);
                if (!value.empty()) ids+=(ids.empty()?"":"\n")+value;
            }
            if (ids.empty()) return;
            Rml::GetSystemInterface()->SetClipboardText(ids);
            notice(targets.size()==1?(asset?"Asset UUID copied":"UUID copied"):std::to_string(targets.size())+(asset?" asset UUIDs copied":" UUIDs copied"));
        }
        return;
    }
    if (id=="inventory-item-menu" && event.GetType()=="mouseover") {
        // Hovering opens the submenu so a held right press can travel into it; other top-level options close it.
        auto* option=event.GetTargetElement();
        while (option && option!=current && option->GetTagName()!="button") option=option->GetParentNode();
        bool inside=false;for (auto* parent=option;parent && parent!=current;parent=parent->GetParentNode()) inside=inside || parent->IsClassSet("inventory-new-menu");
        if (option && option!=current && !inside) {
            const auto& hovered=option->GetId();
            open_inventory_submenu(hovered=="inventory-add-new" || hovered=="inventory-menu-attach-to" || hovered=="inventory-menu-attach-hud" ? hovered.c_str() : nullptr);
        }
        return;
    }
    if (id=="inventory-menu-favorite") {
        if (current->HasAttribute("disabled")) return;
        kept_element("inventory-item-menu")->SetClass("gone",true);
        if (!inventory_model_ || !inventory_model_->toggle_favorites(inventory_context_targets())) {inventory_notice_="Could not update favorites";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);}
        inventory_revision_=UINT64_MAX; inventory_refresh_={}; return;
    }
    if (id=="inventory-menu-gesture") {
        kept_element("inventory-item-menu")->SetClass("gone",true);
        const auto item=inventory_model_?inventory_model_->resolve_item(inventory_context_item_):std::optional<session::InventoryItem>{};
        if (!item || !gesture_chat_.set_active) return;
        const bool on=!(gesture_chat_.active && gesture_chat_.active(item->id));
        if (!gesture_chat_.set_active(item->id,item->asset,on)) {
            inventory_notice_=on?"Could not activate gesture":"Could not deactivate gesture";
            inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
        }
        gestures_changed(); return;
    }
    // Open does what a double-click does (a landmark shows its place floater); Teleport goes straight to the landmark.
    if (id=="inventory-menu-env-use" || id=="inventory-menu-env-apply-parcel" || id=="inventory-menu-env-apply-region") {
        kept_element("inventory-item-menu")->SetClass("gone",true);
        environment_item_action(id,inventory_context_item_);return;
    }
    if (id=="inventory-menu-open" || id=="inventory-menu-teleport") {
        kept_element("inventory-item-menu")->SetClass("gone",true);
        const auto target=inventory_context_item_;
        if (id=="inventory-menu-open") {inventory_action(target);return;}
        const auto item=inventory_model_?inventory_model_->resolve_item(target):std::optional<session::InventoryItem>{};
        const auto asset=item?session::parse_uuid(item->asset):std::optional<session::Uuid>{};
        const std::string error=asset && *asset!=session::Uuid{}?(session_?session_->teleport_landmark(*asset):std::string("You must be connected to teleport.")):std::string("This landmark is unavailable.");
        if (!error.empty()) show_teleport_error(error);
        return;
    }
    if (id=="inventory-menu-cut" || id=="inventory-menu-copy" || id=="inventory-menu-paste" || id=="inventory-menu-paste-link" ||
        id=="inventory-menu-rename" || id=="inventory-menu-delete" || id=="inventory-menu-empty-trash" ||
        id=="inventory-menu-restore" || id=="inventory-menu-empty-lost" || id=="inventory-menu-duplicate" || id=="inventory-menu-group" || id=="inventory-menu-ungroup" || id=="inventory-menu-to-inventory" ||
        id=="inventory-edit-confirm" || id=="inventory-edit-cancel") {inventory_menu_action(id);return;}
    if (id=="inventory-replace-outfit" || id=="inventory-add-outfit" || id=="inventory-remove-outfit") {
        if (current->HasAttribute("disabled")) return;
        kept_element("inventory-item-menu")->SetClass("gone",true);
        const bool done=id=="inventory-remove-outfit" ? wearing_.take_off_folder(inventory_context_item_) : wearing_.wear_folder(inventory_context_item_,id=="inventory-add-outfit");
        if (!done) {inventory_notice_="That folder is still loading or holds nothing to wear";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};}
        return;
    }
    if (id=="inventory-menu-edit") {
        if (current->HasAttribute("disabled")) return;
        kept_element("inventory-item-menu")->SetClass("gone",true);
        if (open_wearable_editor(inventory_context_item_)) return;
        const auto item=inventory_model_?inventory_model_->attachment(inventory_context_item_):std::optional<session::InventoryItem>{};
        const auto worn=item?session::parse_uuid(item->id):std::nullopt;
        if (worn && edit_worn_ && edit_worn_(*worn)) set_build_mode(true);
        else {inventory_notice_="That attachment is not drawn in the world, so it cannot be edited";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};}
        return;
    }
    if (id=="inventory-attachment-action") {
        if (current->HasAttribute("disabled")) return;
        kept_element("inventory-item-menu")->SetClass("gone",true);
        const auto clothing=inventory_model_?inventory_model_->clothing(inventory_context_item_):std::optional<session::InventoryItem>{};
        if (clothing) {
            const bool bodypart=clothing->type=="bodypart" || clothing->type=="13";
            if (bodypart && worn_clothing_.contains(clothing->id)) return;
            const auto item_id=session::parse_uuid(clothing->id),owner=session::parse_uuid(clothing->owner);
            bool ok=false;
            if (item_id && owner && session_ && clothing_ready_) {
                session::AttachmentItem action{*item_id,*owner,clothing->flags,clothing->group_mask,clothing->everyone_mask,clothing->next_owner_mask,clothing->name,clothing->description};
                ok=request_clothing(std::move(action),bodypart || !worn_clothing_.contains(clothing->id));
            }
            if (!ok) {inventory_notice_="Clothing request unavailable";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};}
            return;
        }
        // Every selected attachment that is worn (Detach) or every one that is not (Attach) goes in one request.
        const auto attach=inventory_attachment_targets();
        std::vector<session::AttachmentAction> actions;bool valid=session_ && !attach.items.empty();
        for (const auto& item:attach.items) {
            const auto item_id=session::parse_uuid(item.id),owner=session::parse_uuid(item.owner);
            if (!item_id || !owner) {valid=false;break;}
            session::AttachmentItem action{*item_id,*owner,item.flags,item.group_mask,item.everyone_mask,item.next_owner_mask,item.name,item.description};
            action.inventory_type=(item.inventory_type=="attach" || item.inventory_type=="17")?17:6;
            actions.push_back({std::move(action),!attach.detach});
        }
        if (!session_ || attach.items.empty()) {inventory_notice_="Attachment unavailable";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};return;}
        if (valid) valid=actions.size()==1?request_attachment(std::move(actions[0].item),actions[0].attach):request_attachments(std::move(actions));
        if (!valid) {inventory_notice_="Attachment request failed";inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);inventory_revision_=UINT64_MAX;inventory_refresh_={};}
        return;
    }
    if (event.GetType()=="focus" && (id=="performance-start" || id=="performance-stop" || id=="performance-open" ||
        id=="parcel-music-volume" || id=="parcel-music-autoplay" || id=="now-playing-show" || id=="message-sounds" || id.find("audio-")==0 ||
        id=="camera-smoothing" || id=="camera-smoothing-reset" ||
        id=="draw-distance" || id=="object-detail" || id=="avatar-detail" || id=="max-full-avatars" || id=="scene-batch" || id=="asset-cache" ||id=="sun-shadows" ||
        id=="reflection-probes" || id.find("probe-")==0 || id.find("shadow-")==0 || id.find("contact-shadow")==0 || id.find("projector-shadow")==0 || id.find("ambient-occlusion")==0 || id.find("ssgi")==0 || id.find("ssr")==0 || id.find("skin-")==0 || id.find("hair-")==0 || id.find("avatar-physics")==0 || id.find("volumetric-fog")==0 || id.find("motion-blur")==0 || id.find("sun-flare")==0 || id.find("post-")==0 || id.find("physical-sky")==0 || id=="automatic-exposure" || id=="antialiasing" || id.find("aa-resolution-")==0 || id=="taa-sharpen" || id.find("resolution-")==0 || id=="vsync" || id.find("water-")==0 || id.find("bloom-")==0 || id.find("hdr")==0 || id.find("dof-")==0)) {
        Rml::ScrollIntoViewOptions options;options.behavior=Rml::ScrollBehavior::Instant;
        options.vertical=Rml::ScrollAlignment::Nearest;options.horizontal=Rml::ScrollAlignment::Nearest;
        current->ScrollIntoView(options);return;
    }
    if (id=="graphics-notice-yes" || id=="graphics-notice-no" || (id=="graphics-notice-dialog" && event.GetType()=="windowclose")) {
        close_graphics_notice();
        if(id=="graphics-notice-yes")reset_graphics_preferences();
        return;
    }
    if (id=="teleport-error-open") { if (!notice_folder_.empty()) ShellExecuteW(window_,L"open",notice_folder_.c_str(),nullptr,nullptr,SW_SHOWNORMAL); close_teleport_error(); return; }
    if (id=="teleport-error-ok" || (id=="teleport-error-dialog" && event.GetType()=="windowclose")) { close_teleport_error(); return; }
    if (id=="location-input") {
        auto* input=static_cast<Rml::ElementFormControlInput*>(event.GetCurrentElement());
        if (event.GetType()=="focus" && !restoring_location_) {
            const auto url=location_url(); input->SetValue(url);
            input->SetSelectionRange(0,int(url.size()));
            kept_element("location-status")->SetClass("gone",true); location_notice_until_={};
        } else if (event.GetType()=="blur") show_location_name(true);
        return;
    }
    if (id=="performance-start" || id=="performance-stop") {toggle_performance_capture();return;}
    if (id=="performance-open" && performance_capture_ && performance_capture_->state()==PerformanceCapture::State::saved) {
        if (INT_PTR(ShellExecuteW(window_,L"open",performance_capture_->directory().c_str(),nullptr,nullptr,SW_SHOWNORMAL))<=32)
            text("performance-status","Could not open capture folder");
        return;
    }
    if (id=="location-home" || id=="menu-home") { teleport_home(); return; }
    if (id=="inventory-upload") {
        auto* menu=kept_element("inventory-upload-menu");
        menu->SetClass("gone",!menu->IsClassSet("gone")); return;
    }
    if (id == "settings-toggle") {
        if (click_sound_) click_sound_();
        open_settings();
        return;
    } else if (id == "settings" && event.GetType() == "windowclose") settings_visible_ = false;
    else if (id == "inventory" && event.GetType() == "windowclose") {
        clear_inventory_drag();
        inventory_visible_ = false; kept_element("inventory-upload-menu")->SetClass("gone",true);kept_element("inventory-create-menu")->SetClass("gone",true);kept_element("inventory-item-menu")->SetClass("gone",true);kept_element("inventory-display-menu")->SetClass("gone",true);kept_element("inventory-filter-menu")->SetClass("gone",true);
    }
    else if (id == "streaming" && event.GetType() == "windowclose") streaming_visible_ = false;
    else if (id == "clear-asset-cache" && clear_cache_ && !cache_clear_result_.valid()) {
        cache_clear_result_=clear_cache_(); cache_clear_label_="Clearing...";
        cache_clear_message_until_={}; update_cache_button();
    }
    else if (id == "login-toggle") {
        login_visible_ = !login_visible_; if (login_visible_) { settings_visible_ = false; }
    } else if (id == "login" && event.GetType() == "windowclose") login_visible_ = false;
    else if (id == "remember-login" && !setting_login_fields_) {
        login_memory_.set_enabled(kept_element("remember-login")->HasAttribute("checked"));
        refresh_login_accounts();apply_session();
    } else if (id == "draft" && !setting_login_fields_) {
        auto* name = dynamic_cast<Rml::ElementFormControlInput*>(kept_element("draft"));
        if (login_memory_.username_changed(name->GetValue())) {
            setting_login_fields_ = true;
            dynamic_cast<Rml::ElementFormControlInput*>(kept_element("password"))->SetValue("");
            setting_login_fields_ = false;
        }
    } else if (id == "password" && !setting_login_fields_) login_memory_.password_changed();
    else if (session_ && id == "login-submit" && (session_state_ == session::State::offline || session_state_ == session::State::failed)) {
        auto* name = dynamic_cast<Rml::ElementFormControlInput*>(kept_element("draft"));
        auto* password = dynamic_cast<Rml::ElementFormControlInput*>(kept_element("password"));
        auto account = name->GetValue();
        const auto first = account.find_first_not_of(" \t");
        const auto last = account.find_last_not_of(" \t");
        if (first == Rml::String::npos) account.clear(); else account = account.substr(first,last-first+1);
        const bool stale_password = login_memory_.username_changed(account);
        setting_login_fields_ = true;
        name->SetValue(account);
        if (stale_password) password->SetValue("");
        setting_login_fields_ = false;
        const bool remember = kept_element("remember-login")->HasAttribute("checked");
        if (remember != login_memory_.enabled()) login_memory_.set_enabled(remember);
        begin_login(account,password->GetValue(),login_home_);
    } else if (session_ && id == "mfa-submit" && session_state_ == session::State::mfa) {
        auto* token = dynamic_cast<Rml::ElementFormControlInput*>(kept_element("token"));
        auto value = token->GetValue(); token->SetValue(""); session_->answer(true,std::move(value));
        session_state_ = session::State::authenticating; apply_session();
    } else if (session_ && (id == "mfa-cancel" || id == "terms-decline")) {
        dynamic_cast<Rml::ElementFormControlInput*>(kept_element("token"))->SetValue("");
        login_memory_.failed(); session_->answer(false);
    }
    else if (session_ && id == "terms-accept" && (session_state_ == session::State::tos || session_state_ == session::State::critical)) {
        session_->answer(true); session_state_ = session::State::authenticating; apply_session();
    }
    else if (session_ && id == "login-cancel") { login_memory_.failed(); session_->cancel(); }
    else if (id == "logout") request_logout();
    apply_settings();
    if (id == "settings" && !settings_visible_) kept_element("menu-me")->Focus(keyboard_navigating_);
    if ((id == "login" && !login_visible_) || (id == "login-toggle" && !login_visible_)) kept_element("login-toggle")->Focus(keyboard_navigating_);
}

void Ui::update_cache_button()
{
    if(!document_) return;
    const auto now=std::chrono::steady_clock::now();
    if(cache_clear_result_.valid() && cache_clear_result_.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        bool cleared=false; try {cleared=cache_clear_result_.get();} catch(...) {}
        cache_clear_label_=cleared ? "Cleared" : "Retry";
        cache_clear_message_until_=now+std::chrono::seconds(4);
    }
    if(cache_clear_message_until_!=std::chrono::steady_clock::time_point{} && now>=cache_clear_message_until_) {
        cache_clear_label_="Clear"; cache_clear_message_until_={};
    }
    auto* button=kept_element("clear-asset-cache");
    if(button->GetInnerRML()!=cache_clear_label_) button->SetInnerRML(cache_clear_label_);
    const bool disabled=!clear_cache_ || cache_clear_result_.valid();
    if(disabled!=button->HasAttribute("disabled")) {
        if(disabled) button->SetAttribute("disabled",""); else button->RemoveAttribute("disabled");
    }
}

bool Ui::layout_within_window() const
{
    for (const char* id : {"money-balance", "settings"}) {
        auto* element = kept_element(id);
        const auto position = element->GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto size = element->GetBox().GetSize(Rml::BoxArea::Border);
        if (position.x < 0 || position.y < 0 || size.x <= 0 || size.y <= 0 ||
            position.x + size.x > float(width_) || position.y + size.y > float(height_)) return false;
    }
    return true;
}

}

namespace prism {
void Ui::set_performance_capture(PerformanceCapture* capture,std::function<void()> start) {
    performance_capture_=capture;start_performance_capture_=std::move(start);performance_state_=-2;update_performance_capture();
}
void Ui::toggle_performance_capture() {
    if (!performance_capture_) return;
    if (performance_capture_->recording()) performance_capture_->stop();
    else if (!performance_capture_->busy() && start_performance_capture_) start_performance_capture_();
    update_performance_capture();
}
// The login screen's submit, after the account and remembering are settled: `account` as typed ("first last",
// "first.last" or a username).
void Ui::begin_login(const std::string& account,std::string password,bool home) {
    auto separator = account.find_first_of(" \t");
    const bool dotted = separator == std::string::npos && (separator = account.find('.')) != std::string::npos;
    session::LoginInput input;
    input.first = account.substr(0,separator);
    if (separator == std::string::npos) input.last = "Resident";
    else {
        const auto last_start = dotted ? separator+1 : account.find_first_not_of(" \t",separator);
        if (last_start != std::string::npos) input.last = account.substr(last_start);
    }
    input.password = session::login_password_hash(password); // what is sent, and saved if remembered
    if (!password.empty()) SecureZeroMemory(password.data(),password.size());
    input.start = !login_place_.empty() ? login_place_ : home ? "home" : "last";
    session_account_ = account; login_transit_account_ = account; login_transit_home_ = home && login_place_.empty(); login_transit_place_ = login_place_region_; login_transit_region_.clear(); login_transit_preview_ = false;
    login_memory_.begin(account,input.password);
    setting_login_fields_ = true; dynamic_cast<Rml::ElementFormControlInput*>(kept_element("password"))->SetValue(""); setting_login_fields_ = false;
    login_memory_.password_changed();
    traffic_ = {}; challenge_.clear();
    session_state_ = session::State::authenticating; session_failure_ = session::Failure::none; apply_session();
    reset_rlv();
    session_->start(std::move(input));
}
std::string Ui::start_saved_login(const std::string& account,bool home) {
    if(!session_)return "This viewer has no session";
    if(session_state_!=session::State::offline && session_state_!=session::State::failed)return "A login is already under way or online";
    if(!account.empty()) {
        const auto saved=login_memory_.accounts();
        if(std::find(saved.begin(),saved.end(),account)==saved.end())return "No saved login for "+account;
    }
    auto login=account.empty() ? login_memory_.load() : login_memory_.select(account);
    if(!login)return account.empty() ? "No saved login" : "No saved login for "+account;
    fill_login(*login); // the login screen shows the account, as when it is picked there
    std::string password(reinterpret_cast<const char*>(login->password.data()),login->password.size());
    begin_login(login->username,std::move(password),home);
    return {};
}
std::vector<std::string> Ui::dev_actions() {
    std::vector<std::string> names;
    for(const auto& action:dev_action_items)names.emplace_back(action.name);
    // Not on the Dev menu, which the login screen does not have (ui_login.cpp).
    for(const char* name:{"login_sample","login_transit","login_leave","link_preview_sample","layout_reuse","dm_sample","chat_object_sample","group_chat_sample","profile_sample","update_sample","ao_sample","money_history_sample","now_playing_sample","animation_upload_sample","texture_upload_sample","contents_sample"})names.emplace_back(name);
    return names;
}
namespace {bool layout_reuse_on=true;}
Ui::LayoutReuse Ui::layout_reuse() {
    std::size_t formatted=0,reused=0;Rml::Element::GetLayoutReuseCounts(formatted,reused);
    return {layout_reuse_on,formatted,reused};
}
bool Ui::run_dev_action(std::string_view name) {
    if(name=="texture_upload_sample")return load_texture_upload(std::filesystem::path(PRISM_ANIMATION_SAMPLE).parent_path().parent_path()/"ui"/"login-assets"/"background.png",{});
    if(name=="contents_sample")return show_contents_sample();
    if(name=="animation_upload_sample")return load_animation_upload(std::filesystem::path(PRISM_ANIMATION_SAMPLE));
    if(name=="layout_reuse") {layout_reuse_on=!layout_reuse_on;Rml::Element::SetLayoutReuse(layout_reuse_on);return true;}
    // A long conversation without a login, to measure layout with: 300 lines from both sides, then one more a run, as a
    // message arriving adds one.
    if(name=="dm_sample") {
        const auto peer=*session::parse_uuid("5b0e7c1a-2d4f-4e6a-9b3c-8f1d2e3a4b5d");
        auto& conversation=direct_messages_[peer];
        if(conversation.name.empty())conversation.name="Long conversation sample";
        for(std::size_t left=conversation.messages.empty() ? 300 : 1;left;--left) {
            const auto n=conversation.messages.size();
            std::string line="Line "+std::to_string(n+1);
            for(std::size_t words=n*7%40;words;--words)line+=" and some more words";
            conversation.messages.emplace_back(n%3==0,std::move(line));
        }
        open_direct_message(peer,conversation.name);render_direct_messages();conversation.window->SetClass("peer-online",true);return true;
    }
    if(name=="chat_object_sample") { // an object's line in nearby chat, which keeps what the menu on its name shows
        session::LocalChat line;line.name="Example Doorbell";line.message="Someone is at the door.";line.source_type=2;line.type=1;line.audible=1;
        line.source=*session::parse_uuid("a3c1a1e2-5f7b-4c3e-9d2a-0b6c1e2f3a4b");line.owner=*session::parse_uuid("6f1e2d3c-4b5a-4968-8776-a5b4c3d2e1f0");line.position={128,96,23};
        append_chat(line,std::chrono::steady_clock::now());chat_history_.back().region="Example Region";render_chat();return true;
    }
    if(name=="profile_sample") { // a profile with a partner, without a login
        open_profile(*session::parse_uuid("5b0e7c1a-2d4f-4e6a-9b3c-8f1d2e3a4b5e"),"Profile sample");
        profile_data_.partner=*session::parse_uuid("5b0e7c1a-2d4f-4e6a-9b3c-8f1d2e3a4b5f");
        profile_data_.member_since="2009-04-12T00:00:00Z";profile_data_.about="Builds lighthouses.";
        render_profile();return true;
    }
    if(name=="group_chat_sample") {group_chat_sample();return true;}
    if(name=="ao_sample") {ao_sample();return true;}
    if(name=="money_history_sample") {test_money_history();return true;}
    if(name=="now_playing_sample") {
        if(now_playing_sample_)now_playing_sample_.reset();else now_playing_sample_=std::chrono::steady_clock::now();
        update_now_playing();return true;
    }
    if(name=="friend_toast_online" || name=="friend_toast_offline") {test_friend_toast(name=="friend_toast_online");return true;}
    if(name=="delivery_toast") {test_delivery_toast();return true;}
    if(name=="link_preview_sample") {test_link_previews();return true;}
    if(name=="object_notification") {test_object_notification();return true;}
    if(name=="rebuild_shaders" && rebuild_shaders_) {rebuild_shaders_();return true;}
    if(name=="graphics_notice") {show_graphics_notice();return true;}
    if(name=="clear_window_geometry") {
        for(const auto& [id,key]:window_geometry_preferences) {
            UserPrefs::Save(key,nullptr);
            if(auto* window=dynamic_cast<UiWindow*>(kept_element(id)))window->ResetGeometry();
        }
        return true;
    }
    if(name=="vram_limit") {memory::simulate_vram(next_dev_limit(dev_vram_limits,memory::simulated_vram()));update_agent_control();return true;}
    if(name=="ram_limit") {memory::simulate_ram(next_dev_limit(dev_ram_limits,memory::simulated_ram()));update_agent_control();return true;}
    if(name=="update_sample") {update_version_=update_version_.empty() ? "9.9.9" : "";render_release_check();return true;}
    if(name=="login_sample") {set_login_sample(!login_sample_);return true;}
    if(name=="login_transit") {set_login_transit_preview(!login_transit_preview_);return true;}
    // The fade into the world on arrival, held for a few seconds over the scene, then back to the entry form.
    if(name=="login_leave") {set_login_transit_preview(true);login_leave_until_=std::chrono::steady_clock::now()+std::chrono::seconds(4);apply_session();return true;}
    return false;
}
void Ui::set_preparing(std::optional<std::pair<std::size_t,std::size_t>> progress) {
    if(!document_)return;
    const bool on=progress && progress->second;
    if(on!=preparing_) {
        preparing_=on;
        if(on) {if(auto* focus=context_->GetFocusElement())focus->Blur();prepare_since_=std::chrono::steady_clock::now();}
        apply_session();
        if(!on)focus_login();
    }
    // Black alone for the first second: a build from the driver's cache is over by then, and its panel would flash by.
    if(on) {
        const bool early=std::chrono::steady_clock::now()-prepare_since_<std::chrono::seconds(1);
        if(auto* panel=kept_element("prepare-panel");panel->IsClassSet("gone")!=early)panel->SetClass("gone",early);
    }
    const int percent=on ? int(100*progress->first/progress->second) : -1;
    if(percent==prepare_percent_)return;
    prepare_percent_=percent;
    if(on)kept_element("prepare-fill")->SetProperty("width",std::to_string(percent)+"%");
}
void Ui::update_agent_control() {
    if(!document_)return;
    if(const auto shown=memory::simulated_vram()^(memory::simulated_ram()<<1);shown!=dev_limits_shown_) {
        dev_limits_shown_=shown;
        if(kept_element("menu-dev-vram-value")) {text("menu-dev-vram-value",dev_limit_label(memory::simulated_vram()));text("menu-dev-ram-value",dev_limit_label(memory::simulated_ram()));}
    }
    const int state=!agent_control_ ? -1 : !agent_control_->enabled() ? 0 : agent_control_->connected() ? 2 : 1;
    if(state==agent_state_)return;
    agent_state_=state;
    if(auto* item=kept_element("menu-dev-agent")) {item->SetClass("selected",state>0);item->SetClass("gone",state<0);}
    if(auto* pill=kept_element("agent-pill"))pill->SetClass("gone",state!=2);
}
void Ui::update_performance_capture() {
    if (!document_) return;
    auto* notice=kept_element("performance-notice");
    if (performance_notice_until_!=std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now()>=performance_notice_until_) {
        notice->SetClass("gone",true);performance_notice_until_={};
    }
    const int state=performance_capture_ ? int(performance_capture_->state()) : -1;
    const auto status=performance_capture_ ? performance_capture_->status() : std::string{};
    if (state==performance_state_ && status==performance_status_) return;
    const bool busy=performance_capture_ && performance_capture_->busy();
    if (state!=performance_state_) {
        using State=PerformanceCapture::State;
        const char* label=state==int(State::recording) ? "Profiling" : busy ? "Saving profile" :
            state==int(State::saved) ? "Profile saved" : state==int(State::failed) ? "Profile failed" : "";
        text("performance-notice",label);notice->SetClass("gone",!label[0]);
        notice->SetClass("failed",state==int(State::failed));
        performance_notice_until_=label[0] && !busy ? std::chrono::steady_clock::now()+std::chrono::seconds(3) : std::chrono::steady_clock::time_point{};
    }
    for (const auto& [id,enabled]:{std::pair{"performance-start",performance_capture_ && !busy},
         std::pair{"performance-stop",performance_capture_ && performance_capture_->recording()},
         std::pair{"performance-open",performance_capture_ && performance_capture_->state()==PerformanceCapture::State::saved}}) {
        auto* button=kept_element(id);
        if (!button) continue;
        if (enabled && button->HasAttribute("disabled")) button->RemoveAttribute("disabled");
        else if (!enabled && !button->HasAttribute("disabled")) button->SetAttribute("disabled",true);
    }
    if (state!=performance_state_ || status!=performance_status_) text("performance-status",status);
    performance_state_=state;performance_status_=status;
}
}
