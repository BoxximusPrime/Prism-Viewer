#include "ui.h"
#include "ui_elements.h"
#include "animation_file.h"
#include "texture_upload.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <bcrypt.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <charconv>
#include <cmath>
#include <fstream>
#include <mutex>
#include <thread>
// Animation upload (Upload > Upload Animation... in the inventory window), as the reference viewer's: choose a .bvh or .anim
// file, set its priority, loop, easing, hands and face, watch it, and upload it for the price the region asks. It plays on the
// person's own avatar, seen only here, in place of the reference viewer's separate preview figure.
namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr const char* selects[]{"animation-upload-priority","animation-upload-hands","animation-upload-face"};
constexpr const char* numbers[]{"animation-upload-loop-in","animation-upload-loop-out","animation-upload-ease-in","animation-upload-ease-out"};
Rml::ElementFormControlInput* input(Rml::Element* e) {return static_cast<Rml::ElementFormControlInput*>(e);}
Rml::ElementFormControlSelect* select(Rml::Element* e) {return static_cast<Rml::ElementFormControlSelect*>(e);}
void enable(Rml::Element* e,bool on) {if(on)e->RemoveAttribute("disabled");else e->SetAttribute("disabled","");}
std::string shown(float value) {
    char text[32];std::snprintf(text,sizeof text,"%.2f",value);std::string out(text);
    while(out.back()=='0')out.pop_back();
    if(out.back()=='.')out.pop_back();
    return out;
}
// What a number box holds, or `was` while it holds no number.
float typed(const std::string& text,float low,float high,float was) {
    float value=0;const auto end=text.data()+text.size();const auto parsed=std::from_chars(text.data(),end,value);
    return parsed.ec==std::errc{} && parsed.ptr==end && std::isfinite(value) ? std::clamp(value,low,high) : was;
}
}

struct Ui::AnimationUploadState {
    animation::Clip clip;                  // as it will be uploaded
    std::vector<std::uint8_t> file_bytes;  // an .anim file's own, uploaded as they are until a setting changes
    std::string file_name;
    std::int32_t price=-1;
    bool busy=false,filling=false;
    std::optional<Clock::time_point> changed;  // a setting changed while playing: played anew once typing rests
    Clock::time_point started{};
    bool seen=false;                       // the avatar has begun the clip now shown
    std::mutex mutex;
    std::optional<session::Session::NewFileResult> price_reply,upload_reply;
    std::stop_source stop;
};

void Ui::bind_animation_upload(Rml::ElementDocument* document) {
    document->GetElementById("inventory-upload-animation")->AddEventListener("click",this);
    document->GetElementById("animation-upload")->AddEventListener("windowclose",this);
    for(const char* id:{"animation-upload-send","animation-upload-cancel","animation-upload-play"})document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:{"animation-upload-name","animation-upload-progress","animation-upload-loop"})document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:selects)document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:numbers)document->GetElementById(id)->AddEventListener("change",this);
}

void Ui::open_animation_upload() {
    using Microsoft::WRL::ComPtr;
    if(!session_ || !inventory_model_)return;
    ComPtr<IFileOpenDialog> dialog;
    if(FAILED(CoCreateInstance(CLSID_FileOpenDialog,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&dialog))))return;
    const COMDLG_FILTERSPEC types[]{{L"Animations",L"*.bvh;*.anim"},{L"All files",L"*.*"}};
    dialog->SetFileTypes(2,types);dialog->SetTitle(L"Upload an animation");
    DWORD options=0;dialog->GetOptions(&options);dialog->SetOptions(options|FOS_FILEMUSTEXIST|FOS_FORCEFILESYSTEM);
    if(FAILED(dialog->Show(window_)))return;
    ComPtr<IShellItem> item;PWSTR wide=nullptr;
    if(FAILED(dialog->GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH,&wide)))return;
    const std::filesystem::path path(wide);CoTaskMemFree(wide);
    load_animation_upload(path);
}

bool Ui::load_animation_upload(const std::filesystem::path& path) {
    const auto refuse=[&](std::string why) {
        inventory_notice_=std::move(why);inventory_notice_until_=Clock::now()+std::chrono::seconds(12);inventory_revision_=UINT64_MAX;inventory_refresh_={};return false;
    };
    std::error_code error;const auto size=std::filesystem::file_size(path,error);
    if(error)return refuse("That file could not be read.");
    if(size>64ull*1024*1024)return refuse("That file is too large.");
    std::vector<std::uint8_t> bytes(size);
    {std::ifstream file(path,std::ios::binary);if(!file.read(reinterpret_cast<char*>(bytes.data()),std::streamsize(size)))return refuse("That file could not be read.");}
    const std::string_view content(reinterpret_cast<const char*>(bytes.data()),bytes.size());
    auto state=std::make_shared<AnimationUploadState>();
    std::string note;
    const bool bvh=content.substr(0,512).find("HIERARCHY")!=content.npos;
    auto extension=path.extension().wstring();for(auto& c:extension)c=towlower(c);
    if(bvh || extension==L".bvh") {
        if(!shape_definition_)return refuse("Animations can't be read here.");
        auto read=animation::read_bvh(content,shape_definition_->skeleton);
        if(!read.error.empty())return refuse(std::move(read.error));
        state->clip=std::move(read.clip);
        if(read.ignored)note=std::to_string(read.ignored)+(read.ignored==1 ? " joint is" : " joints are")+" not in the avatar's skeleton and left out.";
    } else {
        auto read=animation::decode(bytes);
        if(read.error!=animation::DecodeError::none)return refuse("That is not an animation file Second Life can use.");
        state->clip=std::move(read.clip);
        if(bytes[0]==1)state->file_bytes=std::move(bytes);   // the old 0.1 format is written anew
    }
    close_animation_upload();stop_animation_preview();
    const auto name=path.stem().u8string();state->file_name.assign(name.begin(),name.end());
    animation_upload_=state;
    const auto& clip=state->clip;const float percent=clip.duration>0 ? 100.f/clip.duration : 0.f;
    state->filling=true;
    std::size_t cut=std::min<std::size_t>(state->file_name.size(),63);
    while(cut && cut<state->file_name.size() && (state->file_name[cut]&0xc0)==0x80)--cut;
    input(kept_element("animation-upload-name"))->SetValue(state->file_name.substr(0,cut));
    input(kept_element("animation-upload-description"))->SetValue("");
    select(kept_element("animation-upload-priority"))->SetValue(std::to_string(std::clamp(clip.priority,0,6)));
    select(kept_element("animation-upload-hands"))->SetValue(std::to_string(clip.hand_pose));
    auto face=clip.emote;for(auto& c:face)c=char(std::tolower(static_cast<unsigned char>(c)));
    select(kept_element("animation-upload-face"))->SetValue(face);
    if(auto* loop=kept_element("animation-upload-loop");clip.loop)loop->SetAttribute("checked","");else loop->RemoveAttribute("checked");
    const float values[]{clip.loop_in*percent,clip.duration>0 ? clip.loop_out*percent : 100.f,clip.ease_in,clip.ease_out};
    for(unsigned i=0;i<4;++i)input(kept_element(numbers[i]))->SetValue(shown(values[i]));
    state->filling=false;
    text("animation-upload-status",note);
    render_animation_upload();animation_upload_progress(0.f);
    auto* window=static_cast<UiWindow*>(kept_element("animation-upload"));
    window->SetOpen(true);window->Focus();
    // The price: the region says it when asked; nothing is charged until the animation is sent.
    if(session_ && inventory_model_)upload_threads_.emplace_back([state,session=session_,folder=inventory_model_->folder_for_asset(20).value_or(session::Uuid{})](std::stop_token ending) {
        std::stop_callback quit(ending,[&]{state->stop.request_stop();});
        auto reply=session->upload_new_file(texture_upload::new_file_body(folder,"Animation","",10,"animatn","animation"),{},false,std::nullopt,state->stop.get_token());
        std::lock_guard lock(state->mutex);state->price_reply=std::move(reply);
    });
    play_animation_upload({});
    return true;
}

// The settings as the window has them, into the clip.
void Ui::read_animation_settings() {
    auto& state=*animation_upload_;auto& clip=state.clip;
    const auto value=[&](const char* id){return input(kept_element(id))->GetValue();};
    if(const int priority=std::atoi(select(kept_element(selects[0]))->GetValue().c_str());priority!=clip.priority)animation::set_priority(clip,priority);
    clip.hand_pose=unsigned(std::atoi(select(kept_element(selects[1]))->GetValue().c_str()));
    clip.emote=select(kept_element(selects[2]))->GetValue();
    clip.loop=kept_element("animation-upload-loop")->HasAttribute("checked");
    if(clip.loop) {
        const float percent=clip.duration/100.f;
        const float in=typed(value(numbers[0]),0,100,0)*percent,out=typed(value(numbers[1]),0,100,100)*percent;
        clip.loop_out=std::min(out,clip.duration);clip.loop_in=std::min(in,clip.loop_out);
    } else {clip.loop_in=0;clip.loop_out=clip.duration;}
    clip.ease_in=typed(value(numbers[2]),0,60,clip.ease_in);clip.ease_out=typed(value(numbers[3]),0,60,clip.ease_out);
    state.file_bytes.clear();
}

// Plays the clip on the person's avatar from its start, or holds it at `hold` seconds. Above every other animation while it
// is watched, whatever its own priority, so all of it shows.
void Ui::play_animation_upload(std::optional<float> hold) {
    auto state=animation_upload_;if(!state || !animation_preview_)return;
    if(animation_mode_ && animation_mode_!=3)stop_animation_preview();
    auto top=state->clip;top.priority=6;for(auto& track:top.tracks)track.priority=6;
    auto stored=animation::decode(animation::encode(top));   // as it will be once stored
    session::Uuid id{};
    if(stored.error!=animation::DecodeError::none || BCryptGenRandom(nullptr,id.data(),ULONG(id.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0) {
        text("animation-upload-status","The animation could not be played.");return;
    }
    animation::show_local(id,std::make_shared<const animation::Clip>(std::move(stored.clip)));
    animation_mode_=3;animation_duration_=state->clip.duration;animation_hold_=hold;
    state->seen=false;state->started=Clock::now();state->changed.reset();
    animation_preview_(id);
    render_animation_upload();
}

// Once a frame while it plays; none when the avatar is not playing it.
void Ui::animation_upload_progress(std::optional<float> phase) {
    auto state=animation_upload_;if(!state || !document_)return;
    if(!phase) {
        // It has ended, rather than not yet begun.
        if(state->seen && !animation_hold_ && Clock::now()-state->started>std::chrono::milliseconds(250))stop_animation_preview();
        return;
    }
    if(animation_mode_==3)state->seen=true;
    const float at=animation_hold_ ? *animation_hold_ : *phase,duration=state->clip.duration;
    animation_phase_=at;
    char label[32];std::snprintf(label,sizeof label,"%.2f",at);
    if(auto* time=kept_element("animation-upload-time");!live_text(time,label) && time->GetInnerRML()!=label)text(time,label);
    char value[32];std::snprintf(value,sizeof value,"%.4f",duration>0 ? std::clamp(at/duration,0.f,1.f) : 0.f);
    if(auto* slider=input(kept_element("animation-upload-progress"));slider->GetValue()!=value) {
        const bool filling=std::exchange(state->filling,true);slider->SetValue(value);state->filling=filling;
    }
}

void Ui::render_animation_upload() {
    auto state=animation_upload_;if(!state || !document_)return;
    const auto play=animation_mode_==3 && !animation_hold_ ? "Pause" : "Play";
    if(kept_element("animation-upload-play")->GetInnerRML()!=play)text("animation-upload-play",play);
    kept_element("animation-upload-loop-points")->SetClass("gone",!kept_element("animation-upload-loop")->HasAttribute("checked"));
    text("animation-upload-send",state->price>=0 ? "Upload (L$"+std::to_string(state->price)+")" : "Upload");
    enable(kept_element("animation-upload-send"),!state->busy && state->price>=0 && !input(kept_element("animation-upload-name"))->GetValue().empty());
}

void Ui::close_animation_upload() {
    // A running upload goes on to the end (it may already be paid for); the window just stops showing it.
    auto state=std::exchange(animation_upload_,nullptr);if(!state)return;
    if(!state->busy)state->stop.request_stop();
    if(animation_mode_==3)stop_animation_preview();
    animation::show_local({},nullptr);
    if(document_)if(auto* window=static_cast<UiWindow*>(kept_element("animation-upload"));window && window->IsOpen())window->SetOpen(false,false);
}

void Ui::update_animation_upload() {
    auto state=animation_upload_;if(!state)return;
    if(state->changed && Clock::now()-*state->changed>std::chrono::milliseconds(300)) {
        state->changed.reset();if(animation_mode_==3)play_animation_upload(animation_hold_);
    }
    std::optional<session::Session::NewFileResult> price,upload;
    {std::lock_guard lock(state->mutex);price.swap(state->price_reply);upload.swap(state->upload_reply);}
    if(price) {
        if(price->ok && price->price>=0)state->price=price->price;
        else text("animation-upload-status",price->error.empty() ? "Uploads are not available here." : price->error);
        render_animation_upload();
    }
    if(!upload)return;
    state->busy=false;
    if(!upload->ok) {
        text("animation-upload-status",upload->error.empty() ? "The upload failed." : upload->error);
        render_animation_upload();return;
    }
    inventory_notice_="Uploaded "+input(kept_element("animation-upload-name"))->GetValue();inventory_notice_until_=Clock::now()+std::chrono::seconds(8);
    if(inventory_model_)if(const auto folder=inventory_model_->folder_for_asset(20))inventory_model_->item_arrived(upload->item,*folder);
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
    close_animation_upload();
}

void Ui::send_animation_upload() {
    auto state=animation_upload_;if(!state || state->busy || state->price<0 || !session_ || !inventory_model_)return;
    auto name=input(kept_element("animation-upload-name"))->GetValue();
    auto description=input(kept_element("animation-upload-description"))->GetValue();
    if(name.empty())return;
    if(const auto balance=session_->money_balance();balance && *balance<state->price) {
        text("animation-upload-status","You have L$"+std::to_string(*balance)+"; this upload costs L$"+std::to_string(state->price)+".");return;
    }
    state->busy=true;text("animation-upload-status","Uploading...");render_animation_upload();
    const auto folder=inventory_model_->folder_for_asset(20).value_or(session::Uuid{});
    auto bytes=state->file_bytes.empty() ? animation::encode(state->clip) : state->file_bytes;
    upload_threads_.emplace_back([state,session=session_,folder,name=std::move(name),description=std::move(description),bytes=std::move(bytes)](std::stop_token ending) {
        std::stop_callback quit(ending,[&]{state->stop.request_stop();});
        auto reply=session->upload_new_file(texture_upload::new_file_body(folder,name,description,state->price,"animatn","animation"),bytes,true,state->price,state->stop.get_token());
        std::lock_guard lock(state->mutex);state->upload_reply=std::move(reply);
    });
}

bool Ui::animation_upload_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();
    if(id=="inventory-upload-animation") {
        kept_element("inventory-upload-menu")->SetClass("gone",true);
        open_animation_upload();return true;
    }
    if(!id.starts_with("animation-upload"))return false;
    auto state=animation_upload_;
    if(id=="animation-upload") {if(event.GetType()=="windowclose")close_animation_upload();return true;}
    if(id=="animation-upload-cancel"){close_animation_upload();return true;}
    if(!state || state->filling)return true;
    if(id=="animation-upload-send") {if(!element->HasAttribute("disabled"))send_animation_upload();return true;}
    if(id=="animation-upload-play") {
        if(animation_mode_!=3)play_animation_upload({});
        else {if(animation_hold_)animation_hold_.reset();else animation_hold_=animation_phase_;render_animation_upload();}
        return true;
    }
    if(id=="animation-upload-progress") {
        const float at=std::clamp(std::strtof(input(element)->GetValue().c_str(),nullptr),0.f,1.f)*state->clip.duration;
        if(animation_mode_!=3)play_animation_upload(at);
        else {animation_hold_=at;render_animation_upload();}
        animation_upload_progress(at);return true;
    }
    if(id!="animation-upload-name" && !state->busy) {
        read_animation_settings();
        if(animation_mode_==3)state->changed=Clock::now();
    }
    render_animation_upload();return true;
}

}
