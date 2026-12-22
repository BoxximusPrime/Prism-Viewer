#include "ui.h"
#include "ui_elements.h"
#include "session_teleport.h"
#include <RmlUi/Core.h>
#include <cmath>
#include <stdexcept>

namespace prism {
namespace {
std::string place_text(const std::string& region,const session::Vec3& position) {
    const auto number=[](float value){return std::to_string(int(std::lround(value)));};
    return (region.empty()?std::string{}:region+" ")+"("+number(position[0])+", "+number(position[1])+", "+number(position[2])+")";
}
std::string snapshot_file(const session::Uuid& image) { return "landmark-info-"+session::inventory_uuid(image)+".png"; }
}
void Ui::bind_landmark_info(Rml::ElementDocument* document) {
    for(const auto* id:{"landmark-info-teleport","landmark-info-close"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("landmark-info")->AddEventListener("windowclose",this);
}
void Ui::open_landmark_info(const session::Uuid& asset,const std::string& name) {
    if(asset==session::Uuid{})return;
    if(landmark_info_.image_set)renderer_.remove_avatar_image(landmark_info_.image);
    landmark_info_=LandmarkInfoState{};landmark_info_.visible=true;landmark_info_.asset=asset;landmark_info_.name=name.empty()?"Landmark":name;
    const bool requested=session_ && session_->request_landmark_info(asset);
    landmark_info_.deadline=requested?std::chrono::steady_clock::now()+std::chrono::seconds(30):std::chrono::steady_clock::time_point{};
    render_landmark_info();text("landmark-info-status",requested?"Loading place details...":"Place details are unavailable while offline");
    kept_element("landmark-info-description")->SetScrollTop(0);
    apply_settings();
    static_cast<UiWindow*>(kept_element("landmark-info"))->Focus();
}
void Ui::open_place_info(const std::string& slurl) {
    const auto place=session::parse_slurl(slurl);
    if(!place || place->region.empty())return;
    if(landmark_info_.image_set)renderer_.remove_avatar_image(landmark_info_.image);
    landmark_info_=LandmarkInfoState{};landmark_info_.visible=true;landmark_info_.slurl=slurl;landmark_info_.name=place->region;
    landmark_info_.asset=session::Session::place_key(place->region,place->position);
    const bool requested=session_ && session_->request_place_info(place->region,place->position);
    landmark_info_.deadline=requested?std::chrono::steady_clock::now()+std::chrono::seconds(30):std::chrono::steady_clock::time_point{};
    render_landmark_info();text("landmark-info-status",requested?"Loading place details...":"Place details are unavailable while offline");
    kept_element("landmark-info-description")->SetScrollTop(0);
    apply_settings();
    static_cast<UiWindow*>(kept_element("landmark-info"))->Focus();
}
void Ui::close_landmark_info() {
    if(landmark_info_.image_set)renderer_.remove_avatar_image(landmark_info_.image);
    landmark_info_=LandmarkInfoState{};apply_settings();
}
void Ui::render_landmark_info() {
    if(!document_ || !kept_element("landmark-info"))return;
    const auto& info=landmark_info_;
    text("landmark-info-name",readable(info.name));
    const bool named=info.ready && !info.data.parcel.name.empty() && info.data.parcel.name!=info.name;
    text("landmark-info-parcel",named?readable(info.data.parcel.name):"");kept_element("landmark-info-parcel")->SetClass("gone",!named);
    text("landmark-info-place",info.ready?readable(place_text(info.data.parcel.sim,info.data.position)):"");
    text("landmark-info-description",info.ready?readable(info.data.parcel.description):"");
    auto* image=kept_element("landmark-info-image");
    if(info.image_set)image->SetAttribute("src",info.image);
    image->SetClass("gone",!info.image_set);
}
void Ui::apply_landmark_info(const session::Session::LandmarkInfo& info) {
    if(!landmark_info_.visible || info.asset!=landmark_info_.asset)return;
    landmark_info_.deadline={};
    if(!info.ok) {text("landmark-info-status",info.error.empty()?"Place details are unavailable":info.error);return;}
    landmark_info_.data=info;landmark_info_.ready=true;
    render_landmark_info();text("landmark-info-status","");kept_element("landmark-info-description")->SetScrollTop(0);
}
void Ui::update_landmark_info() {
    if(!session_)return;
    for(const auto& info:session_->poll_landmark_info()){apply_landmark_info(info);map_place_reply(info);}
    if(!landmark_info_.visible)return;
    if(session_state_==session::State::offline || session_state_==session::State::failed){close_landmark_info();return;}
    const auto& snapshot=landmark_info_.data.parcel.snapshot;
    if(landmark_info_.ready && !landmark_info_.image_set && snapshot!=session::Uuid{} && assets_) {
        if(!landmark_info_.texture)landmark_info_.texture=assets_.request_texture(snapshot,{25,512,texture::Sampling::srgb_mips});
        if(auto image=landmark_info_.texture.snapshot();image.state==texture::State::ready && image.image) {
            landmark_info_.image=snapshot_file(snapshot);renderer_.set_avatar_image(landmark_info_.image,image.image);landmark_info_.image_set=true;render_landmark_info();
        }
    }
    if(landmark_info_.deadline!=std::chrono::steady_clock::time_point{} && std::chrono::steady_clock::now()>=landmark_info_.deadline) {
        landmark_info_.deadline={};text("landmark-info-status","Place details did not arrive. You can still teleport.");
    }
}
void Ui::teleport_landmark_info() {
    const auto error=!session_ ? std::string("You must be connected to teleport.") : landmark_info_.slurl.empty() ? session_->teleport_landmark(landmark_info_.asset) : session_->teleport(landmark_info_.slurl,true);
    if(!error.empty()){show_teleport_error(error);return;}
    close_landmark_info();
}
bool Ui::landmark_info_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();
    if(id=="landmark-info-close" || (id=="landmark-info" && event.GetType()=="windowclose")){close_landmark_info();return true;}
    if(id=="landmark-info-teleport"){teleport_landmark_info();return true;}
    return false;
}
}
