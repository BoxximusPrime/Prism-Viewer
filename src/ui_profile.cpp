#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <stdexcept>

namespace prism {
void Ui::bind_profile(Rml::ElementDocument* document) {
    for(const auto* id:{"avatar-view-profile","avatar-zoom","avatar-send-message","avatar-add-friend","avatar-favorite","avatar-block","profile-message","profile-add-friend","profile-offer","profile-block","profile-tab-main","profile-tab-picks","profile-tab-life","profile-pick-teleport","profile-retry","profile-groups-toggle",
                        "profile-open-image","profile-open-life-image","profile-open-pick-image"})
        document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("avatar-profile")->AddEventListener("windowclose",this);
}
// Groups start folded under a one-line header, so About gets the page.
void Ui::set_profile_groups_open(bool open) {
    kept_element("profile-groups")->SetClass("gone",!open);
    kept_element("profile-groups-chevron")->SetAttribute("src",open?"inventory-icons/chevron-down.png":"inventory-icons/chevron-right.png");
}
void Ui::open_profile(const session::Uuid& avatar,const std::string& name) {
    if(avatar==session::Uuid{})return;
    if(person_hidden(avatar)){refuse_rlv("Profile");return;} // from a list, a link or a name in chat
    for(const auto& image:{profile_data_.image,profile_data_.first_life_image,profile_pick_.image})renderer_.remove_avatar_image("avatar-profile-"+session::inventory_uuid(image)+".png");
    profile_avatar_=avatar;profile_name_=name.empty()?session::inventory_uuid(avatar):name;profile_username_.clear();
    profile_data_={};profile_pick_={};profile_pick_id_={};profile_ready_=false;profile_pick_ready_=false;profile_tab_="main";
    profile_images_={};profile_images_set_={};profile_pick_deadline_={};profile_visible_=true;
    const bool requested=session_ && session_->request_avatar_profile(avatar);
    profile_deadline_=requested?std::chrono::steady_clock::now()+std::chrono::seconds(25):std::chrono::steady_clock::time_point{};
    render_profile();text("profile-status",requested?"Loading profile...":"Profile unavailable while offline");
    kept_element("profile-retry")->SetClass("gone",requested);
    set_profile_groups_open(false);
    for(const auto* id:{"profile-about","profile-life","profile-groups","profile-picks-list","profile-pick-description"})kept_element(id)->SetScrollTop(0);
    apply_settings();
    static_cast<UiWindow*>(kept_element("avatar-profile"))->Focus();
}
void Ui::render_profile() {
    if(!document_ || !kept_element("avatar-profile"))return;
    text("profile-name",profile_name_);text("profile-username",profile_username_);
    kept_element("profile-edit-open")->SetClass("gone",!session_ || profile_avatar_!=session_->hover_height().avatar);
    kept_element("profile-block")->SetClass("gone",!session_ || profile_avatar_==session_->hover_height().avatar);
    text("profile-block",is_blocked(profile_avatar_)?"Unblock":"Block");
    auto* add_friend=kept_element("profile-add-friend");
    add_friend->SetClass("gone",!session_ || profile_avatar_==session_->hover_height().avatar);
    if(is_friend(profile_avatar_))add_friend->SetAttribute("disabled","");else add_friend->RemoveAttribute("disabled");
    linked_text(kept_element("profile-about"),profile_data_.about);linked_text(kept_element("profile-life"),profile_data_.first_life);
    text("profile-member",profile_data_.member_since.empty()?"":"Member since "+profile_data_.member_since.substr(0,10)+[&]{const auto age=strings::account_age(profile_data_.member_since,std::chrono::floor<std::chrono::days>(std::chrono::system_clock::now()));return age.empty()?std::string():" ("+age+")";}());
    // A link with the name filled in when it arrives, as a group's founder has.
    const bool partnered=profile_data_.partner!=session::Uuid{};auto* partner=kept_element("profile-partner");
    linked_text(partner,partnered ? "Partner: secondlife:///app/agent/"+session::inventory_uuid(profile_data_.partner)+"/about" : std::string());
    partner->SetClass("gone",!partnered);
    for(const auto* tab:{"main","picks","life"}) {
        kept_element(std::string("profile-tab-")+tab)->SetClass("selected",profile_tab_==tab);
        kept_element(std::string("profile-page-")+tab)->SetClass("gone",profile_tab_!=tab);
    }
    kept_element("profile-groups-toggle")->SetClass("gone",profile_data_.groups.empty());text("profile-groups-count",std::to_string(profile_data_.groups.size()));
    auto* groups=kept_element("profile-groups");groups->SetInnerRML("");
    for(const auto& name:profile_data_.groups){auto row=document_->CreateElement("div");row->AppendChild(document_->CreateTextNode(name));groups->AppendChild(std::move(row));}
    auto* picks=kept_element("profile-picks-list");const auto scroll=picks->GetScrollTop();picks->SetInnerRML("");
    for(const auto& [id,name]:profile_data_.picks) {
        auto row=document_->CreateElement("button");row->SetClassNames("flat profile-pick-row");row->SetClass("selected",id==profile_pick_id_);
        row->SetAttribute("data-pick",session::inventory_uuid(id));row->AppendChild(document_->CreateTextNode(readable(name)));row->AddEventListener("click",this);picks->AppendChild(std::move(row));
    }
    picks->SetScrollTop(scroll);
    text("profile-pick-name",readable(profile_pick_.name));linked_text(kept_element("profile-pick-description"),readable(profile_pick_.description));text("profile-pick-location",readable(profile_pick_.region));
    auto* teleport=kept_element("profile-pick-teleport");
    if(profile_pick_ready_ && !profile_pick_.region.empty())teleport->RemoveAttribute("disabled");else teleport->SetAttribute("disabled","");
    const char* images[]{"profile-image","profile-life-image","profile-pick-image"};
    const session::Uuid ids[]{profile_data_.image,profile_data_.first_life_image,profile_pick_.image};
    for(unsigned i=0;i<3;++i) {
        auto* image=kept_element(images[i]);
        if(!profile_images_set_[i])image->SetAttribute("src","dm/avatar-fallback.png");
        else image->SetAttribute("src","avatar-profile-"+session::inventory_uuid(ids[i])+".png");
        auto* button=image->GetParentNode();
        const bool available=ids[i]!=session::Uuid{};
        if (available) button->RemoveAttribute("disabled"); else button->SetAttribute("disabled","");
        if(i)button->SetClass("gone",!available);
    }
    if(profile_ready_) {
        const bool waiting=profile_tab_=="picks" && profile_pick_deadline_!=std::chrono::steady_clock::time_point{};
        text("profile-status",waiting?"Loading pick...":profile_tab_=="picks" && profile_data_.picks.empty()?(profile_data_.extended?"No picks":"Picks unavailable on this connection"):"");
        kept_element("profile-retry")->SetClass("gone",true);
    }
}
void Ui::select_profile_pick(const session::Uuid& id) {
    const auto found=std::find_if(profile_data_.picks.begin(),profile_data_.picks.end(),[&](const auto& pick){return pick.first==id;});if(found==profile_data_.picks.end())return;
    if(profile_pick_.image!=profile_data_.image && profile_pick_.image!=profile_data_.first_life_image)renderer_.remove_avatar_image("avatar-profile-"+session::inventory_uuid(profile_pick_.image)+".png");
    profile_pick_id_=id;profile_pick_={};profile_pick_.name=found->second;profile_pick_ready_=false;profile_images_[2]={};profile_images_set_[2]=false;
    const bool requested=session_ && session_->request_avatar_pick(profile_avatar_,id);
    profile_pick_deadline_=requested?std::chrono::steady_clock::now()+std::chrono::seconds(25):std::chrono::steady_clock::time_point{};
    render_profile();text("profile-status",requested?"Loading pick...":"Pick unavailable while offline");
    kept_element("profile-retry")->SetClass("gone",requested);kept_element("profile-pick-description")->SetScrollTop(0);
}
void Ui::update_profile() {
    for(auto& pick:session_->poll_avatar_picks())if(profile_edit_.open && session_ && pick.avatar==session_->hover_height().avatar)load_profile_edit_pick(pick);else if(pick.avatar==profile_avatar_ && pick.id==profile_pick_id_) {
        profile_pick_=std::move(pick);profile_pick_ready_=true;profile_pick_deadline_={};profile_images_[2]={};profile_images_set_[2]=false;render_profile();
    }
    if(!profile_visible_)return;
    if(auto names=session_->avatar_names())if(auto name=names->get(profile_avatar_)) {
        if(!name->display.empty() && profile_name_!=name->display){profile_name_=name->display;text("profile-name",profile_name_);}
        if(profile_username_!=name->username){profile_username_=name->username;text("profile-username",profile_username_);}
    }
    const session::Uuid ids[]{profile_data_.image,profile_data_.first_life_image,profile_pick_.image};
    const char* elements[]{"profile-image","profile-life-image","profile-pick-image"};
    for(unsigned i=0;i<3;++i) {
        if(ids[i]==session::Uuid{} || profile_images_set_[i] || !assets_)continue;
        if(!profile_images_[i])profile_images_[i]=assets_.request_texture(ids[i],{25,512,texture::Sampling::srgb_mips});
        auto image=profile_images_[i].snapshot();if(image.state!=texture::State::ready || !image.image)continue;
        const auto filename="avatar-profile-"+session::inventory_uuid(ids[i])+".png";renderer_.set_avatar_image(filename,image.image);
        kept_element(elements[i])->SetAttribute("src",filename);profile_images_set_[i]=true;
    }
    const auto now=std::chrono::steady_clock::now();
    for(auto* deadline:{&profile_deadline_,&profile_pick_deadline_})if(*deadline!=std::chrono::steady_clock::time_point{} && now>=*deadline) {
        *deadline={};text("profile-status","Could not load this profile content");kept_element("profile-retry")->SetClass("gone",false);
    }
}
bool Ui::profile_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto id=element->GetId();
    if(id=="avatar-zoom") {
        auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
        if(const auto avatar=session::parse_uuid(menu->GetAttribute<Rml::String>("data-avatar",""));avatar && zoom_avatar_)zoom_avatar_(*avatar);
        return true;
    }
    if(id=="avatar-view-profile" || id=="avatar-send-message" || id=="avatar-add-friend" || id=="avatar-favorite" || id=="avatar-block") {
        if (element->HasAttribute("disabled")) return true;
        auto* menu=kept_element("avatar-menu");menu->SetClass("gone",true);
        const auto target=menu->GetAttribute<Rml::String>("data-avatar","");
        if(auto avatar=session::parse_uuid(target)) {
            const auto name=menu->GetAttribute<Rml::String>("data-name",target);
            if(id=="avatar-view-profile")open_profile(*avatar,name);
            else if(id=="avatar-add-friend")open_friend_request(*avatar,name);
            else if(id=="avatar-favorite")set_favorite_friends({*avatar},!is_favorite_friend(*avatar));
            else if(id=="avatar-block")toggle_block(*avatar,name,[this](bool){if(profile_visible_)render_profile();});
            else open_direct_message(*avatar,name,true);
        }
        return true;
    }
    if(element->IsClassSet("friend-profile")) {if(auto avatar=session::parse_uuid(element->GetAttribute<Rml::String>("data-id","")))open_profile(*avatar,friend_details_[*avatar].name);return true;}
    if(id=="avatar-profile" && event.GetType()=="windowclose"){profile_visible_=false;profile_images_={};profile_images_set_={};return true;}
    if(id=="profile-open-image") {open_texture_viewer(profile_data_.image,"Profile Photo");return true;}
    if(id=="profile-open-life-image") {open_texture_viewer(profile_data_.first_life_image,"First Life Photo");return true;}
    if(id=="profile-open-pick-image") {open_texture_viewer(profile_pick_.image,profile_pick_.name.empty()?"Pick Photo":profile_pick_.name);return true;}
    if(id=="profile-groups-toggle"){set_profile_groups_open(kept_element("profile-groups")->IsClassSet("gone"));return true;}
    if(id=="profile-block"){toggle_block(profile_avatar_,profile_name_,[this](bool){render_profile();});return true;}
    if(id=="profile-add-friend"){if(!element->HasAttribute("disabled"))open_friend_request(profile_avatar_,profile_name_);return true;}
    if(id=="profile-message"){open_direct_message(profile_avatar_,profile_name_,true);return true;}
    if(id=="profile-offer"){text("profile-status",send_teleport_invitation(profile_avatar_,false)?std::string():invitation_error(profile_avatar_,false,"Teleport offer could not be sent"));return true;}
    if(id=="profile-retry") {if(profile_tab_=="picks" && profile_pick_id_!=session::Uuid{})select_profile_pick(profile_pick_id_);else open_profile(profile_avatar_,profile_name_);return true;}
    if(id=="profile-tab-main" || id=="profile-tab-picks" || id=="profile-tab-life") {
        profile_tab_=id.substr(12);render_profile();
        if(profile_tab_=="picks" && profile_pick_id_==session::Uuid{} && !profile_data_.picks.empty())select_profile_pick(profile_data_.picks.front().first);
        return true;
    }
    if(element->IsClassSet("profile-pick-row")){if(auto pick=session::parse_uuid(element->GetAttribute<Rml::String>("data-pick","")))select_profile_pick(*pick);return true;}
    if(id=="profile-pick-teleport") {
        if(!profile_pick_ready_ || profile_pick_.region.empty())return true;
        std::string url="secondlife://";constexpr char hex[]="0123456789ABCDEF";
        for(unsigned char c:profile_pick_.region) {if(std::isalnum(c) || c=='-' || c=='_' || c=='.' || c=='~')url+=char(c);else{url+='%';url+=hex[c>>4];url+=hex[c&15];}}
        url+="/"+std::to_string(int(std::fmod(profile_pick_.global[0],256.)))+"/"+std::to_string(int(std::fmod(profile_pick_.global[1],256.)))+"/"+std::to_string(int(std::min(profile_pick_.global[2],1048576.)));
        text("profile-status",session_?session_->teleport(url,true):"You must be connected to teleport.");return true;
    }
    return false;
}
}
