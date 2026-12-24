// Photo mode, from the World menu or its key: the rest of the interface gives way to a document of its own
// (ui/photo-mode.rml). Its controls keep to the edges of the screen (the lens on the left, the light on the right, the
// shutter along the bottom) and stay out of sight until the pointer comes near; while a slider is dragged only that
// slider is left. main.cpp reads the lens (photo_fov, photo_yaw, photo_pitch, photo_roll), the look (photo_grade),
// Eye contact (photo_eye_contact) and world_frozen(), and hands the next frame, drawn
// without the interface, to photo_frame() when the shutter asks (photo_wanted). With the transparent background
// (photo_cutout) the renderer draws the avatar alone over a grid and the picture keeps the rest transparent. The
// aperture opens the lens's depth of field (photo_aperture): it focuses on what the camera looks at until a click in
// the picture, or the focus control, puts the focus somewhere else. Full resolution (photo_full_resolution) has the
// scene drawn at the window's size while the mode is open, where resolution scaling would draw it smaller. Leaving
// puts the lens, the light and the freeze back as they were.
#include "ui.h"
#include "environment_control.h"
#include "ui_environment.h"
#include "ui_color_picker.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include "picture_file.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <shlobj.h>
#include <shellapi.h>
#include <objbase.h>
#include <charconv>
#include <cmath>
#include <format>
#include <numbers>
namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
// The lens as millimetres in front of a frame 24 mm tall. The view's usual 60 degrees is about 21 mm.
constexpr float shortest_focal=12.f,longest_focal=200.f;
const float normal_focal=12.f/std::tan(std::numbers::pi_v<float>/6.f);
float focal_at(float slider) {return shortest_focal*std::pow(longest_focal/shortest_focal,std::clamp(slider,0.f,1.f));}
float slider_at(float focal) {return std::log(focal/shortest_focal)/std::log(longest_focal/shortest_focal);}
// The aperture, as an f-number: the control opens it from f/22 to f/0.1, far wider than a real lens, since a short
// lens blurs little at any real aperture. At the control's start there is no depth of field at all.
constexpr float narrowest_stop=22.f,widest_stop=.1f;
float stop_at(float slider) {return narrowest_stop*std::pow(widest_stop/narrowest_stop,std::clamp(slider,0.f,1.f));}
std::string stop_label(float slider) {
    if(!(slider>0))return "Off";
    const float stop=stop_at(slider);
    return stop>=9.95f ? std::format("f/{:.0f}",stop) : stop>=.995f ? std::format("f/{:.1f}",stop) : std::format("f/{:.2f}",stop);
}
// The focus control's distances, metres.
constexpr float nearest_focus=.2f,farthest_focus=250.f;
float focus_at(float slider) {return nearest_focus*std::pow(farthest_focus/nearest_focus,std::clamp(slider,0.f,1.f));}
float focus_slider(float metres) {return std::log(std::clamp(metres,nearest_focus,farthest_focus)/nearest_focus)/std::log(farthest_focus/nearest_focus);}
std::string focus_label(float metres) {
    return metres>=9.95f ? std::format("{:.0f} m",metres) : metres>=.995f ? std::format("{:.1f} m",metres) : std::format("{:.2f} m",metres);
}
// The picture's shape, width over height; 0 is the window's own.
struct Shape {const char* label;float ratio;};
constexpr Shape shapes[]{{"Window",0},{"16:9",16.f/9},{"3:2",1.5f},{"4:3",4.f/3},{"1:1",1},{"4:5",.8f},{"9:16",9.f/16}};
enum Guide {guide_none,guide_thirds,guide_golden,guide_centre,guide_diagonals,guide_count};
struct Rect {unsigned x,y,width,height;};
// The largest rectangle of that shape in the view, centred.
Rect frame_rect(unsigned width,unsigned height,float ratio) {
    if(ratio<=0 || !width || !height)return {0,0,width,height};
    unsigned w=width,h=height;
    if(float(width)/float(height)>ratio)w=std::clamp(unsigned(std::lround(height*ratio)),1u,width);
    else h=std::clamp(unsigned(std::lround(width/ratio)),1u,height);
    return {(width-w)/2,(height-h)/2,w,h};
}
float number(Rml::Element* input,float fallback) {
    const auto text=static_cast<Rml::ElementFormControlInput*>(input)->GetValue();
    float v=fallback;const auto parsed=std::from_chars(text.data(),text.data()+text.size(),v);
    return parsed.ec==std::errc{} && std::isfinite(v) ? v : fallback;
}
std::string px(float value) {return std::to_string(int(std::lround(value)))+"px";}
// Pictures\Prism; empty when Windows names no Pictures folder.
std::filesystem::path photo_folder() {
    PWSTR found=nullptr;std::filesystem::path folder;
    if(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Pictures,KF_FLAG_CREATE,nullptr,&found)))folder=std::filesystem::path(found)/L"Prism";
    CoTaskMemFree(found);
    return folder;
}
constexpr const char* photo_buttons[]{"photo-lens","photo-light","photo-freeze","photo-aspect","photo-guides","photo-shutter","photo-backdrop","photo-huds",
    "photo-folder","photo-exit","photo-env-region","photo-env-sunrise","photo-env-midday","photo-env-sunset","photo-env-midnight",
    "photo-focal-value","photo-aperture-value","photo-focus-value","photo-yaw-value","photo-pitch-value","photo-roll-value","photo-time-value",
    "photo-look","photo-effects","photo-eyes","photo-pose","photo-full","photo-clouds","photo-sky-prev","photo-sky-next","photo-water-prev","photo-water-next",
    "photo-day-prev","photo-day-next","photo-sky-name","photo-water-name","photo-day-name"};
constexpr std::pair<const char*,environment::Kind> photo_picks[]{{"sky",environment::Kind::sky},{"water",environment::Kind::water},{"day",environment::Kind::day}};
constexpr const char* photo_sliders[]{"photo-focal","photo-aperture","photo-focus","photo-yaw","photo-pitch","photo-roll","photo-time"};
// A look control's slider stands at log2 of a logarithmic value.
float grade_slider(const PhotoGradeControl& control,float value) {return control.logarithmic ? std::log2(value) : value;}
std::string grade_label(const PhotoGradeControl& control,float value) {
    return !control.logarithmic && control.minimum<0 ? std::format("{:+.2f}",value+0.f) : std::format("{:.2f}",value);
}
}

void Ui::bind_photo_tools(Rml::ElementDocument* document) {
    for(const char* id:{"menu-photo-mode","dock-photo-mode"})document->GetElementById(id)->AddEventListener("click",this);
    document->SetClass("photo-mode",photo_mode());document->SetClass("photo-environment",photo_mode() && photo_.env_shown);
    // The interface's files changed while the mode was open: its document is read again too, as it stands.
    if(photo_document_) {photo_document_->Close();photo_document_=nullptr;load_photo_document();}
}
float Ui::photo_fov() const {return 2.f*std::atan(12.f/(photo_mode() ? photo_.focal : normal_focal));}
float Ui::photo_roll() const {return photo_mode() ? photo_.roll*std::numbers::pi_v<float>/180.f : 0.f;}
float Ui::photo_yaw() const {return photo_mode() ? photo_.yaw*std::numbers::pi_v<float>/180.f : 0.f;}
float Ui::photo_pitch() const {return photo_mode() ? photo_.pitch*std::numbers::pi_v<float>/180.f : 0.f;}
float Ui::photo_aperture() const {return photo_mode() && photo_.aperture>0 ? stop_at(photo_.aperture) : 0.f;}

PhotoGrade Ui::photo_grade() const {
    auto grade=photo_.grade;
    const auto rect=frame_rect(width_,height_,shapes[photo_.aspect].ratio);
    if(width_ && height_) {grade.frame_x=float(rect.width)/float(width_);grade.frame_y=float(rect.height)/float(height_);}
    return grade;
}

void Ui::load_photo_document() {
    photo_document_=context_->LoadDocument((document_path_.parent_path()/"photo-mode.rml").generic_string());
    if(!photo_document_)return;
    for(const char* id:photo_buttons)if(auto* element=photo_document_->GetElementById(id))element->AddEventListener("click",this);
    for(const char* id:photo_sliders)if(auto* element=photo_document_->GetElementById(id))
        for(const char* type:{"change","mousedown"})element->AddEventListener(type,this);
    for(const auto& control:photo_grade_controls) {
        const Rml::String id=control.id;
        if(auto* element=photo_document_->GetElementById(id))for(const char* type:{"change","mousedown"})element->AddEventListener(type,this);
        for(const auto& button:{id+"-reset",id+"-value"})if(auto* element=photo_document_->GetElementById(button))element->AddEventListener("click",this);
    }
    photo_document_->Show(Rml::ModalFlag::None,Rml::FocusFlag::None);
    photo_.width=photo_.height=0;photo_.adjusting=false;
    photo_document_->SetClass("bare",photo_.bare);
    sync_photo_controls();
}
void Ui::open_photo_mode() {
    if(photo_document_ || !hud_visible() || teleport_error_document_ || friend_request_document_)return;
    if(!pictures_allowed()) {refuse_rlv("Photo mode");return;}
    // The picture's shape, guide and look are kept from the last visit; the lens starts as the view was.
    const int aspect=photo_.aspect,guide=photo_.guide;const auto grade=photo_.grade;
    photo_={};photo_.aspect=aspect;photo_.guide=guide;
    // What Settings has as well starts as it is there, and is for the pictures only: leaving goes back to Settings' own.
    const auto post=bounded_post_settings(graphics_settings().post);
    photo_.start=post_grade({},post);photo_.grade=post_grade(grade,post);
    photo_.focal=normal_focal;photo_.day=sky_day_position_;
    photo_.full=UserPrefs::Get("photo.full_resolution",true);
    photo_.time_before=time_of_day_;photo_.day_before=day_position_;
    photo_.intro_until=Clock::now()+std::chrono::milliseconds(2600);
    load_photo_document();
    if(!photo_document_)return;
    document_->SetClass("photo-mode",true);
    if(auto* focused=context_->GetFocusElement();focused && focused!=document_ && focused->GetOwnerDocument()==document_)focused->Blur();
    if(ui_sound_)ui_sound_(UiSound::window_open);
}
void Ui::close_photo_mode() {
    if(!photo_document_)return;
    // The Environment window goes with the mode when it was opened from here. First, with its pickers: closing them can
    // still change the sky.
    if(std::exchange(photo_.env_shown,false)) {
        color_picker_->cancel();
        if(texture_picker_.open && texture_picker_.target==picker::Target::environment)close_texture_picker(true);
        if(std::exchange(photo_.env_opened,false)) {environment_window_->close();time_visible_=false;apply_settings();}
    }
    // The sky goes back while this still counts as photo mode, so nothing of the person's own environment is dropped.
    photo_.shared=false;set_time_of_day(photo_.time_before,false);set_day_position(photo_.day_before);
    photo_document_->Close();photo_document_=nullptr;
    environment().set_local_suppressed(false);
    if(std::exchange(photo_.env_picked,false)) {
        // Also drops an item still loading, so it can't arrive after this.
        if(photo_.local_before)environment().set_local(*photo_.local_before,true);else environment().clear_local(0);
        photo_.local_before.reset();
    }
    document_->SetClass("photo-mode",false);document_->SetClass("photo-environment",false);
    if(world_frozen_)toggle_world_freeze();
    photo_.shot=false;
    document_->Focus();
    if(ui_sound_)ui_sound_(UiSound::window_close);
}

// The person's own environment as it is before this mode's first change to it, for leaving to put back.
void Ui::hold_photo_environment() {
    if(!std::exchange(photo_.env_picked,true) && environment().local())photo_.local_before=std::make_shared<environment::Layer>(*environment().local());
}
// The Environment window over the picture, at its list of one kind. What is chosen there is for the pictures only.
void Ui::open_photo_environment(int kind) {
    hold_photo_environment();
    if(!environment_window_->is_open())photo_.env_opened=true;
    photo_.env_shown=true;document_->SetClass("photo-environment",true);
    time_visible_=true;apply_settings();
    environment_window_->show_items(environment::Kind(kind));
}

// The values beside the sliders and the lit buttons, from the state.
void Ui::show_photo_values() {
    auto* d=photo_document_;if(!d)return;
    text(d->GetElementById("photo-focal-value"),std::format("{} mm",std::lround(photo_.focal)));
    text(d->GetElementById("photo-aperture-value"),stop_label(photo_.aperture));
    text(d->GetElementById("photo-yaw-value"),std::format("{:.1f}\xC2\xB0",photo_.yaw+0.f));
    text(d->GetElementById("photo-pitch-value"),std::format("{:.1f}\xC2\xB0",photo_.pitch+0.f));
    text(d->GetElementById("photo-roll-value"),std::format("{}\xC2\xB0",std::lround(photo_.roll)));
    for(const auto& control:photo_grade_controls) {
        const float value=photo_.grade.*control.member;const Rml::String id=control.id;
        text(d->GetElementById(id+"-value"),grade_label(control,value));
        d->GetElementById(id+"-reset")->SetClass("idle",value==photo_.start.*control.member);
    }
    d->GetElementById("photo-eyes")->SetClass("on",photo_.eyes);
    // Full resolution shows only where resolution scaling would draw the scene smaller.
    auto* full=d->GetElementById("photo-full");
    full->SetClass("on",photo_.full);full->SetClass("gone",!kept_element("resolution-scaling")->HasAttribute("checked"));
    d->GetElementById("photo-pose")->SetClass("on",pose_visible_);
    const int minutes=int(std::lround(photo_.day*1440))%1440;
    text(d->GetElementById("photo-time-value"),std::format("{:02}:{:02}",minutes/60,minutes%60));
    text(d->GetElementById("photo-aspect"),shapes[photo_.aspect].label);
    d->GetElementById("photo-freeze")->SetClass("on",world_frozen_);
    d->GetElementById("photo-clouds")->SetClass("on",environment().clouds_paused());
    d->GetElementById("photo-guides")->SetClass("on",photo_.guide!=guide_none);
    d->GetElementById("photo-backdrop")->SetClass("on",photo_.cutout);
    d->GetElementById("photo-huds")->SetClass("on",!huds_hidden_);
    d->GetElementById("photo-env-region")->SetClass("on",!day_position_ && !time_of_day_ && (photo_.shared || !environment().local()));
    for(const auto preset:lighting::presets)
        d->GetElementById("photo-env-"+Rml::String(lighting::preset_name(preset)))->SetClass("on",!day_position_ && time_of_day_==preset);
}
// As show_photo_values, and the sliders are put where the state is.
void Ui::sync_photo_controls() {
    auto* d=photo_document_;if(!d)return;
    photo_.syncing=true;
    const auto set=[&](const char* id,float value) {static_cast<Rml::ElementFormControlInput*>(d->GetElementById(id))->SetValue(std::to_string(value));};
    set("photo-focal",slider_at(photo_.focal));set("photo-aperture",photo_.aperture);set("photo-roll",photo_.roll);set("photo-time",photo_.day);
    set("photo-yaw",photo_.yaw);set("photo-pitch",photo_.pitch);
    for(const auto& control:photo_grade_controls)set(control.id,grade_slider(control,photo_.grade.*control.member));
    photo_.syncing=false;
    photo_.focus_shown=-1;photo_.focus_text.clear(); // the focus control follows the distance main.cpp shows (show_photo_focus)
    show_photo_values();
}
// The distance the lens focuses at, from main.cpp each frame: the focus control shows it, and follows it unless it
// is the one being moved.
void Ui::show_photo_focus(float metres) {
    auto* d=photo_document_;if(!d || !(metres>0))return;
    if(auto label=focus_label(metres);label!=photo_.focus_text) {text(d->GetElementById("photo-focus-value"),label);photo_.focus_text=std::move(label);}
    const float place=focus_slider(metres);
    if(photo_.adjusting || std::abs(place-photo_.focus_shown)<.002f)return;
    photo_.focus_shown=place;
    photo_.syncing=true;
    static_cast<Rml::ElementFormControlInput*>(d->GetElementById("photo-focus"))->SetValue(std::to_string(place));
    photo_.syncing=false;
}
void Ui::photo_focus_picked(int x,int y,bool surface) {
    auto* d=photo_document_;if(!d)return;
    if(surface)photo_.focus_mode=PhotoFocus::point;
    else {photo_.focus_mode=PhotoFocus::manual;photo_.focus=farthest_focus;}
    auto* mark=d->GetElementById("photo-focus-mark");
    mark->SetProperty("left",px(float(x)));mark->SetProperty("top",px(float(y)));
    photo_.mark_until=Clock::now()+std::chrono::milliseconds(260);
    if(ui_sound_)ui_sound_(UiSound::click);
}

bool Ui::photo_tools_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();if(!element)return false;
    const auto& id=element->GetId();const auto& type=event.GetType();
    if(id=="menu-photo-mode" || id=="dock-photo-mode") {kept_element("menu-world-popup")->SetClass("gone",true);open_photo_mode();return true;}
    auto* d=photo_document_;
    if(!d || element->GetOwnerDocument()!=d)return false;
    if(type=="mousedown") {
        // A slider taken hold of: until the button is let go (update_photo_mode) only its control is shown.
        if(event.GetParameter<int>("button",0)!=0)return true;
        photo_.adjusting=true;d->SetClass("adjusting",true);
        for(auto* up=element->GetParentNode();up;up=up->GetParentNode())if(up->IsClassSet("photo-control")) {up->SetClass("active",true);break;}
        for(auto* up=element->GetParentNode();up;up=up->GetParentNode())if(up->IsClassSet("photo-tool")) {up->SetClass("holding",true);break;}
        return true;
    }
    if(type=="change") {
        if(photo_.syncing)return true;
        if(id=="photo-focal")photo_.focal=focal_at(number(element,slider_at(normal_focal)));
        else if(id=="photo-aperture")photo_.aperture=std::clamp(number(element,0.f),0.f,1.f);
        else if(id=="photo-focus") {photo_.focus=focus_at(number(element,.5f));photo_.focus_mode=PhotoFocus::manual;}
        else if(id=="photo-roll")photo_.roll=std::clamp(number(element,0.f),-180.f,180.f);
        else if(id=="photo-yaw")photo_.yaw=std::clamp(number(element,0.f),-45.f,45.f);
        else if(id=="photo-pitch")photo_.pitch=std::clamp(number(element,0.f),-30.f,30.f);
        else for(const auto& control:photo_grade_controls)if(id==control.id) {
            const float slider=number(element,grade_slider(control,photo_.start.*control.member));
            photo_.grade.*control.member=control.logarithmic ? std::exp2(slider) : slider;
            photo_.grade=bounded_photo_grade(photo_.grade);
        }
        else if(id=="photo-time" && choose_environment()) {photo_.day=std::clamp(number(element,.5f),0.f,1.f);set_day_position(photo_.day);}
        show_photo_values();
        return true;
    }
    if(type!="click")return true;
    if(id=="photo-lens" || id=="photo-light" || id=="photo-look" || id=="photo-effects") {
        // A click keeps the tool's panel open (and its rail in sight) until it is clicked again.
        auto* tool=element->GetParentNode();const bool pin=!tool->IsClassSet("pinned");
        Rml::ElementList tools;d->GetElementsByClassName(tools,"photo-tool");
        for(auto* other:tools)other->SetClass("pinned",false);
        for(const char* edge:{"photo-left","photo-right"})d->GetElementById(edge)->SetClass("open",false);
        tool->SetClass("pinned",pin);
        if(pin)for(auto* up=tool->GetParentNode();up;up=up->GetParentNode())if(up->IsClassSet("photo-edge")) {up->SetClass("open",true);break;}
        return true;
    }
    // A value clicked goes back to where it started.
    if(id=="photo-focal-value") {photo_.focal=normal_focal;sync_photo_controls();return true;}
    if(id=="photo-aperture-value") {photo_.aperture=0;sync_photo_controls();return true;}
    if(id=="photo-focus-value") {photo_.focus_mode=PhotoFocus::automatic;return true;}
    if(id=="photo-roll-value") {photo_.roll=0;sync_photo_controls();return true;}
    if(id=="photo-yaw-value") {photo_.yaw=0;sync_photo_controls();return true;}
    if(id=="photo-pitch-value") {photo_.pitch=0;sync_photo_controls();return true;}
    for(const auto& control:photo_grade_controls)if(id==Rml::String(control.id)+"-reset" || id==Rml::String(control.id)+"-value") {
        photo_.grade.*control.member=photo_.start.*control.member;sync_photo_controls();return true;
    }
    // The sky a script set without holding it gives way to one chosen here; held, this mode is closed.
    if((id=="photo-time-value" || id.starts_with("photo-env-") || id.ends_with("-prev") || id.ends_with("-next")) && !choose_environment())return true;
    if(id=="photo-time-value") {set_day_position(std::nullopt);show_photo_values();return true;}
    if(id.starts_with("photo-env-")) {
        // A time of day for the pictures only: nothing is saved, and leaving puts the sky back.
        set_day_position(std::nullopt);
        photo_.shared=id=="photo-env-region";
        set_time_of_day(photo_.shared ? std::nullopt : lighting::preset_from_name(id.substr(10)),false);
        show_photo_values();
        return true;
    }
    for(const auto& [key,kind]:photo_picks)if(id.starts_with(std::string("photo-")+key+"-") && (id.ends_with("-prev") || id.ends_with("-next"))) {
        // A settings item applied to me, as the Environment window's quick picks do, in place of this mode's time of day.
        // Like the rest of this mode's sky, leaving puts back the person's own environment as it was.
        hold_photo_environment();
        set_day_position(std::nullopt);photo_.shared=false;set_time_of_day(std::nullopt,false);
        environment_window_->step_pick(kind,id.ends_with("-next") ? 1 : -1);
        show_photo_values();
        return true;
    }
    for(const auto& [key,kind]:photo_picks)if(id==std::string("photo-")+key+"-name") {open_photo_environment(int(kind));return true;}
    if(id=="photo-clouds") {environment().set_clouds_paused(!environment().clouds_paused());show_photo_values();return true;}
    if(id=="photo-freeze") {toggle_world_freeze();return true;}
    if(id=="photo-aspect") {photo_.aspect=(photo_.aspect+1)%int(std::size(shapes));show_photo_values();return true;}
    if(id=="photo-guides") {cycle_photo_guide();return true;}
    if(id=="photo-shutter") {take_photo();return true;}
    if(id=="photo-backdrop") {toggle_photo_backdrop();return true;}
    if(id=="photo-huds") {huds_hidden_=!huds_hidden_;show_photo_values();return true;}
    if(id=="photo-eyes") {photo_.eyes=!photo_.eyes;show_photo_values();return true;}
    if(id=="photo-full") {photo_.full=!photo_.full;UserPrefs::Save("photo.full_resolution",photo_.full);show_photo_values();return true;}
    if(id=="photo-folder") {
        const auto folder=photo_folder();std::error_code ignored;
        if(!folder.empty() && (std::filesystem::create_directories(folder,ignored),std::filesystem::is_directory(folder,ignored)))
            ShellExecuteW(window_,L"open",folder.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
        return true;
    }
    if(id=="photo-exit") {close_photo_mode();return true;}
    return true;
}

void Ui::toggle_world_freeze() {
    world_frozen_=!world_frozen_;
    show_photo_values();
}
void Ui::cycle_photo_guide() {photo_.guide=(photo_.guide+1)%guide_count;show_photo_values();}
void Ui::toggle_photo_controls() {
    photo_.bare=!photo_.bare;
    if(photo_document_)photo_document_->SetClass("bare",photo_.bare);
}
void Ui::toggle_photo_backdrop() {photo_.cutout=!photo_.cutout;show_photo_values();}
void Ui::take_photo() {if(photo_document_)photo_.shot=true;}

// The sky's place in the day (follow_day_position): the time slider follows it while it has not been moved.
void Ui::follow_photo_day(float position) {
    sky_day_position_=position;
    if(day_position_)position=*day_position_; // the Environment window's sliders can choose it too
    if(!photo_document_ || photo_.adjusting || std::abs(position-photo_.day)<.0005f)return;
    photo_.day=position;sync_photo_controls();
}

// Each frame while the mode is open: which controls the pointer has brought out, and the frame and guides.
void Ui::update_photo_mode() {
    // Saves finish on their own threads, photo mode open or not; one that failed is said.
    for(auto save=photo_saves_.begin();save!=photo_saves_.end();) {
        if(save->wait_for(std::chrono::seconds(0))!=std::future_status::ready) {++save;continue;}
        const bool saved=save->get();save=photo_saves_.erase(save);
        if(!saved)show_teleport_error("The photo could not be saved in "+photo_folder().string()+".","Photo not saved");
    }
    auto* d=photo_document_;if(!d)return;
    const auto now=Clock::now();
    const bool held=(GetKeyState(VK_LBUTTON)&0x8000)!=0;
    // The sky, water and day shown: an item applied arrives a moment after its arrow, or from elsewhere.
    for(const auto& [key,kind]:photo_picks) {
        const auto name=environment_window_->pick_name(kind);auto* shown=d->GetElementById(std::string("photo-")+key+"-name");
        shown->SetClass("none",name.empty());
        text(shown,name.empty() ? kind==environment::Kind::sky ? "Sky" : kind==environment::Kind::water ? "Water" : "Day" : name);
    }
    if(photo_.adjusting && !held) {
        // The slider was let go: the controls come back, and the keyboard goes back to the world.
        photo_.adjusting=false;d->SetClass("adjusting",false);
        Rml::ElementList marked;
        d->GetElementsByClassName(marked,"active");for(auto* element:marked)element->SetClass("active",false);
        marked.clear();d->GetElementsByClassName(marked,"holding");for(auto* element:marked)element->SetClass("holding",false);
        d->Focus();
    }
    // The pointer near an edge brings out that edge's controls; moving at all shows where they are for a moment.
    // A drag that began in the world (the camera) leaves them as they were.
    POINT cursor{};
    const bool inside=GetCursorPos(&cursor) && ScreenToClient(window_,&cursor) && cursor.x>=0 && cursor.y>=0 &&
        cursor.x<LONG(width_) && cursor.y<LONG(height_) && GetForegroundWindow()==window_;
    const bool world_drag=!photo_.adjusting && (held || (GetKeyState(VK_RBUTTON)&0x8000)!=0) && [&] {
        for(auto* hit=context_->GetHoverElement();hit;hit=hit->GetParentNode())if(hit->IsClassSet("photo-edge"))return false;
        return true;
    }();
    if(!world_drag) {
        const float reach=110.f*context_->GetDensityIndependentPixelRatio();
        d->SetClass("near-left",inside && cursor.x<reach);
        d->SetClass("near-right",inside && cursor.x>=float(width_)-reach);
        d->SetClass("near-bottom",inside && cursor.y>=float(height_)-reach);
        if(inside && (cursor.x!=photo_.pointer[0] || cursor.y!=photo_.pointer[1]))photo_.awake_until=now+std::chrono::milliseconds(1600);
    }
    photo_.pointer={int(cursor.x),int(cursor.y)};
    d->SetClass("awake",now<photo_.awake_until);
    d->SetClass("intro",now<photo_.intro_until);
    d->SetClass("flash",now<photo_.flash_until);
    d->SetClass("focused",now<photo_.mark_until);

    if(photo_.width==width_ && photo_.height==height_ && photo_.laid_aspect==photo_.aspect && photo_.laid_guide==photo_.guide)return;
    photo_.width=width_;photo_.height=height_;photo_.laid_aspect=photo_.aspect;photo_.laid_guide=photo_.guide;
    const auto rect=frame_rect(width_,height_,shapes[photo_.aspect].ratio);
    const float x=float(rect.x),y=float(rect.y),w=float(rect.width),h=float(rect.height),W=float(width_),H=float(height_);
    const auto place=[&](const char* id,float left,float top,float width,float height) {
        auto* element=d->GetElementById(id);
        element->SetProperty("left",px(left));element->SetProperty("top",px(top));
        element->SetProperty("width",px(width));element->SetProperty("height",px(height));
    };
    place("photo-crop-top",0,0,W,y);place("photo-crop-bottom",0,y+h,W,H-y-h);
    place("photo-crop-left",0,y,x,h);place("photo-crop-right",x+w,y,W-x-w,h);
    place("photo-frame",x,y,w,h);
    d->GetElementById("photo-frame")->SetClass("cropped",photo_.aspect!=0);
    // Two lines each way at most, and the two diagonals.
    const auto line=[&](const char* id,const char* side,float at,bool shown) {
        auto* element=d->GetElementById(id);
        element->SetProperty("display",shown ? "block" : "none");
        if(shown)element->SetProperty(side,px(at));
    };
    const int guide=photo_.guide;
    const float first=guide==guide_thirds ? 1.f/3 : guide==guide_golden ? .382f : .5f;
    const bool lines=guide==guide_thirds || guide==guide_golden || guide==guide_centre,pair=lines && guide!=guide_centre;
    line("photo-guide-v1","left",w*first,lines);line("photo-guide-v2","left",w*(1-first),pair);
    line("photo-guide-h1","top",h*first,lines);line("photo-guide-h2","top",h*(1-first),pair);
    const float length=std::sqrt(w*w+h*h),slope=std::atan2(h,w)*180.f/std::numbers::pi_v<float>;
    for(const auto& [id,turn]:{std::pair{"photo-guide-d1",slope},std::pair{"photo-guide-d2",-slope}}) {
        auto* element=d->GetElementById(id);
        element->SetProperty("display",guide==guide_diagonals ? "block" : "none");
        element->SetProperty("width",px(length));element->SetProperty("margin-left",px(-length/2));
        element->SetProperty("transform","rotate("+std::to_string(turn)+"deg)");
    }
}

// The frame the shutter asked for, without the interface: cut to the picture's shape and written to Pictures\Prism
// on a thread of its own. With the transparent background its alpha is how much of each pixel the avatar covers.
void Ui::photo_frame(std::span<const std::uint8_t> rgba,unsigned width,unsigned height) {
    photo_.shot=false;
    if(!width || !height || rgba.size()!=std::size_t(width)*height*4)return;
    const auto folder=photo_folder();if(folder.empty())return;
    const auto rect=frame_rect(width,height,shapes[photo_.aspect].ratio);
    std::vector<std::uint8_t> picture(std::size_t(rect.width)*rect.height*4);
    for(unsigned row=0;row<rect.height;++row)
        std::copy_n(rgba.data()+(std::size_t(rect.y+row)*width+rect.x)*4,std::size_t(rect.width)*4,picture.data()+std::size_t(row)*rect.width*4);
    SYSTEMTIME time{};GetLocalTime(&time);
    const auto name=std::format(L"Prism {:04}-{:02}-{:02} {:02}.{:02}.{:02}.{:03}.png",time.wYear,time.wMonth,time.wDay,time.wHour,time.wMinute,time.wSecond,time.wMilliseconds);
    photo_saves_.push_back(std::async(std::launch::async,[folder,name,picture=std::move(picture),rect,cutout=photo_.cutout] {
        std::error_code ignored;std::filesystem::create_directories(folder,ignored);
        const bool com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
        bool saved=false;
        try {saved=write_picture(folder/name,picture,rect.width,rect.height,false,.88f,cutout);} catch(const std::exception&) {}
        if(com)CoUninitialize();
        return saved;
    }));
    photo_.flash_until=Clock::now()+std::chrono::milliseconds(90);
    if(ui_sound_)ui_sound_(UiSound::click);
}
}
