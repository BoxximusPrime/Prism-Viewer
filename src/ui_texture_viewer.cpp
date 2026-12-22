#include "ui.h"
#include "rlv.h"
#include "ui_elements.h"
#include "inventory.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <ctime>

namespace prism {
namespace {
constexpr char preview_texture[]="texture-viewer-preview.png";

std::string creation_date(std::int64_t timestamp) {
    if (timestamp<=0) return {};
    const std::time_t time=timestamp;
    std::tm date{};
    char label[16]{};
    if (gmtime_s(&date,&time)!=0 || !std::strftime(label,sizeof(label),"%Y-%m-%d",&date)) return {};
    return label;
}

const char* load_status(streaming::Status status) {
    return status.phase==streaming::Phase::pending || status.phase==streaming::Phase::preview
        ? "Loading texture..." : "Texture unavailable";
}

// For a readout that changes on every frame. Any change of text has RmlUi lay the whole interface out again (it has
// no partial layout) and the draw waits for that: 10 ms of every frame while an animation played in a busy region
// (2026-12-19). This puts the new text where the line laid out last stands, keeping the edge its alignment holds,
// and nothing is laid out; the next real layout places it as it would have. Only for one line in a box that does
// not take its size from its text. False when the text has no line yet: the caller sets it the ordinary way.
bool live_text(Rml::Element* element,const std::string& value) {
    auto* node=element->GetNumChildren()==1 ? dynamic_cast<Rml::ElementText*>(element->GetFirstChild()) : nullptr;
    if(!node || node->GetLines().size()!=1)return false;
    if(node->GetText()==value)return true;
    const auto& line=node->GetLines().front();
    const float was=float(Rml::ElementUtilities::GetStringWidth(node,line.text)),now=float(Rml::ElementUtilities::GetStringWidth(node,value));
    const auto align=element->GetComputedValues().text_align();
    const float shift=align==Rml::Style::TextAlign::Right ? was-now : align==Rml::Style::TextAlign::Center ? .5f*(was-now) : 0.f;
    const Rml::Vector2f at{line.position.x+shift,line.position.y};
    node->SuppressAutoLayout();node->SetText(value);
    node->ClearLines();node->AddLine(at,value);
    return true;
}
}

void Ui::inventory_action(const std::string& id) {
    if (!inventory_model_) return;
    const auto item=inventory_model_->resolve_item(id);
    if (!item) return;
    if (item->type=="landmark" || item->type=="3") {
        const auto asset=session::parse_uuid(item->asset);
        if (asset && *asset!=session::Uuid{}) open_landmark_info(*asset,item->name);
        else show_teleport_error("This landmark is unavailable.");
        return;
    }
    if (auto attachment=inventory_model_->attachment(id)) {
        if (!attachments_ready_ || !session_) return;
        const auto item_id=session::parse_uuid(attachment->id),owner=session::parse_uuid(attachment->owner);
        if (!item_id || !owner) return;
        session::AttachmentItem action{*item_id,*owner,attachment->flags,attachment->group_mask,attachment->everyone_mask,attachment->next_owner_mask,attachment->name,attachment->description};
        action.inventory_type=(attachment->inventory_type=="attach" || attachment->inventory_type=="17")?17:6;
        if (!request_attachment(std::move(action),!attached_items_.contains(attachment->id))) {
            inventory_notice_="Attachment request failed";
            inventory_notice_until_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
            inventory_revision_=UINT64_MAX;inventory_refresh_={};
        }
        return;
    }
    if (item->type=="animation" || item->type=="animatn" || item->type=="20") {
        if (const auto asset=session::parse_uuid(item->asset); asset && *asset!=session::Uuid{}) {
            stop_animation_preview();animation_asset_=*asset;
            text("animation-viewer-name",item->name);
            text("animation-viewer-status","");
            if(auto* pause_ao=kept_element("animation-pause-ao");UserPrefs::Get("animation.pause-ao",true))pause_ao->SetAttribute("checked","");else pause_ao->RemoveAttribute("checked");
            auto* window=static_cast<UiWindow*>(kept_element("animation-viewer"));
            window->SetOpen(true);window->Focus();
        }
        return;
    }
    if (item->type=="lsltext" || item->type=="10") {
        if (open_inventory_script_) open_inventory_script_(*item);
        return;
    }
    if (item->type=="notecard" || item->type=="7") {
        if (open_inventory_notecard_) open_inventory_notecard_(*item);
        return;
    }
    if (open_environment_item(item->id)) return;
    if (item->type!="texture" && item->type!="0") return;
    if (rlv_held(rlv::Behaviour::viewtexture)) { refuse_rlv("Texture"); return; }
    if (const auto asset=session::parse_uuid(item->asset))
        open_texture_viewer(*asset,item->name,item->created_at,true);
}

void Ui::stop_animation_preview() {
    if(animation_mode_==2 && session_) session_->finish_animation(animation_asset_);
    if(animation_paused_ao_){animation_paused_ao_=false;ao_controller_.enable(true);}
    if(animation_mode_ && animation_preview_) animation_preview_({});
    animation_mode_=0;animation_hold_.reset();animation_phase_=animation_duration_=0;animation_keys_.reset();
    if(document_) {
        text("animation-play-local","Play Local");text("animation-play-world","Play World");
        show_animation_progress();
    }
}

void Ui::set_animation_progress(std::optional<float> phase,float duration,std::shared_ptr<const std::vector<float>> keys) {
    if(!animation_mode_ || !phase)return;
    animation_phase_=animation_hold_ ? *animation_hold_ : *phase;animation_duration_=duration;animation_keys_=std::move(keys);
    show_animation_progress();
}

void Ui::show_animation_progress() {
    if(!document_)return;
    kept_element("animation-scrub")->SetClass("idle",!animation_mode_ || animation_duration_<=0);
    const auto pause=animation_hold_ ? "Play" : "Pause";
    if(kept_element("animation-pause")->GetInnerRML()!=pause)text("animation-pause",pause);
    char shown[32];std::snprintf(shown,sizeof shown,"%.2f",animation_phase_);
    if(auto* time=kept_element("animation-time");!live_text(time,shown) && time->GetInnerRML()!=shown)text(time,shown);
    char value[32];std::snprintf(value,sizeof value,"%.4f",animation_duration_>0 ? std::clamp(animation_phase_/animation_duration_,0.f,1.f) : 0.f);
    auto* slider=static_cast<Rml::ElementFormControlInput*>(kept_element("animation-progress"));
    if(slider->GetValue()!=value) {animation_progress_setting_=true;slider->SetValue(value);animation_progress_setting_=false;}
}

void Ui::hold_animation(float phase) {
    animation_hold_=animation_phase_=std::clamp(phase,0.f,std::max(0.f,animation_duration_));
    show_animation_progress();
}

// Dragging the slider or a nudge holds the animation there; Play carries on from it, Pause holds it where it is.
// A nudge steps to the next or previous key time (a frame), or a thirtieth of a second when the animation has no keys.
bool Ui::animation_scrub_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();
    if(id=="animation-progress") {
        if(event.GetType()=="change" && !animation_progress_setting_ && animation_mode_ && animation_duration_>0) {
            const auto value=static_cast<Rml::ElementFormControlInput*>(element)->GetValue();
            hold_animation(std::clamp(std::strtof(value.c_str(),nullptr),0.f,1.f)*animation_duration_);
        }
        return true;
    }
    if(id=="animation-pause") {
        if(animation_mode_ && animation_duration_>0) {if(animation_hold_)animation_hold_.reset();else animation_hold_=animation_phase_;show_animation_progress();}
        return true;
    }
    if(id=="animation-nudge-back" || id=="animation-nudge-forward") {
        if(!animation_mode_ || animation_duration_<=0)return true;
        const bool forward=id=="animation-nudge-forward";
        const float from=animation_hold_.value_or(animation_phase_);
        std::optional<float> to;
        if(animation_keys_ && !animation_keys_->empty()) {
            const auto& keys=*animation_keys_;
            if(forward) {const auto next=std::upper_bound(keys.begin(),keys.end(),from+1e-4f);to=next==keys.end() ? animation_duration_ : *next;}
            else {const auto next=std::lower_bound(keys.begin(),keys.end(),from-1e-4f);to=next==keys.begin() ? 0.f : *std::prev(next);}
        } else to=from+(forward ? 1.f : -1.f)/30.f;
        hold_animation(*to);
        return true;
    }
    return false;
}

void Ui::open_texture_viewer(const session::Uuid& asset,std::string name,std::int64_t created_at,bool inventory) {
    if (asset==session::Uuid{}) return;
    clear_texture_viewer();
    texture_viewer_.name=name.empty() ? "Texture" : std::move(name);
    texture_viewer_.date=creation_date(created_at);texture_viewer_.inventory=inventory;
    texture_viewer_.asset=assets_.request_texture(asset,{100,2048});
    auto* ratio=static_cast<Rml::ElementFormControlSelect*>(kept_element("texture-viewer-ratio"));
    ratio->SetValue("0");
    render_texture_viewer();
    center_texture_viewer();
    auto* window=static_cast<UiWindow*>(kept_element("texture-viewer"));
    window->SetOpen(true);
    window->Focus();
}

void Ui::clear_texture_viewer() {
    kept_element("texture-viewer-image")->RemoveAttribute("src");
    if (texture_viewer_.image_size.x>0) {
        Rml::ReleaseTexture(preview_texture,&renderer_);
        renderer_.remove_avatar_image(preview_texture);
    }
    texture_viewer_={};
}

void Ui::render_texture_viewer() {
    if (texture_viewer_.name.empty()) return;
    text("texture-viewer-name",texture_viewer_.name);
    text("texture-viewer-date",texture_viewer_.date);
    kept_element("texture-viewer-date")->SetClass("gone",texture_viewer_.date.empty());
    const bool ready=texture_viewer_.image_size.x>0;
    auto* image=kept_element("texture-viewer-image");
    image->SetClass("gone",!ready);
    if (ready) image->SetAttribute("src",std::string("/")+preview_texture);
    kept_element("texture-viewer-status")->SetClass("gone",ready);
    if (!ready) text("texture-viewer-status",load_status(texture_viewer_.asset.snapshot().status()));
}

void Ui::update_texture_viewer() {
    if (!texture_viewer_.asset) return;
    const auto asset=texture_viewer_.asset.snapshot();
    const auto status=asset.status();
    if (!status.final() || !asset.image) {
        text("texture-viewer-status",load_status(status));
        return;
    }
    texture_viewer_.image_size={float(asset.image->width),float(asset.image->height)};
    renderer_.set_avatar_image(preview_texture,asset.image);
    texture_viewer_.asset={};
    render_texture_viewer();
    center_texture_viewer();
}

void Ui::center_texture_viewer() {
    const Rml::Vector2f viewport=Rml::Vector2f(context_->GetDimensions())/context_->GetDensityIndependentPixelRatio();
    const auto limit=viewport*.9f;
    Rml::Vector2f size{480.f,400.f};
    const auto image=texture_viewer_.image_size;
    if (image.x>0 && image.y>0) {
        // Window padding, titlebar and texture controls in DP.
        const Rml::Vector2f chrome{30.f,106.f};
        const auto space=limit-chrome;
        const float scale=std::clamp(std::min(space.x/image.x,space.y/image.y),0.f,1.f);
        size=image*scale+chrome;
        size.x=std::max(size.x,330.f);
        size.y=std::max(size.y,220.f);
    }
    size.x=std::min(size.x,limit.x);
    size.y=std::min(size.y,limit.y);
    const auto position=(viewport-size)*.5f;
    static_cast<UiWindow*>(kept_element("texture-viewer"))->RestoreGeometry({position.x,position.y,size.x,size.y});
}

bool Ui::layout_texture_viewer() {
    if (texture_viewer_.image_size.x<=0) return false;
    auto* stage=kept_element("texture-viewer-stage");
    Rml::Vector2f size{stage->GetClientWidth(),stage->GetClientHeight()};
    const auto* select=static_cast<Rml::ElementFormControlSelect*>(kept_element("texture-viewer-ratio"));
    const float ratio=Rml::Variant(select->GetValue()).Get<float>();
    if (ratio>0) {
        size.x=std::min(size.x,size.y*ratio);
        size.y=std::min(size.y,size.x/ratio);
    }
    auto* image=kept_element("texture-viewer-image");
    const auto* width=image->GetLocalProperty(Rml::PropertyId::Width);
    const auto* height=image->GetLocalProperty(Rml::PropertyId::Height);
    if (width && height && width->Get<float>()==size.x && height->Get<float>()==size.y) return false;
    image->SetProperty(Rml::PropertyId::Width,Rml::Property(size.x,Rml::Unit::PX));
    image->SetProperty(Rml::PropertyId::Height,Rml::Property(size.y,Rml::Unit::PX));
    return true;
}
}
