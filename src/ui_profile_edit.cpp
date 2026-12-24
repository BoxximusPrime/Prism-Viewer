#include "ui.h"
#include "ui_elements.h"
#include "inventory.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include <RmlUi/Core/StringUtilities.h>
#include <algorithm>
#include <cmath>
#include <random>
// Edit Profile: the agent's own profile, apart from the profile window so the result can be seen as others see it. Every
// change waits for Save: the text and pictures go to the AgentProfile capability, picks as PickInfoUpdate and PickDelete.
// Pictures are chosen in the texture picker (its "profile" target routes here instead of to an object).
namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr const char* image_elements[]{"pe-image-img","pe-life-image-img","pe-pick-image-img"};
std::string encode(const std::string& text) {return Rml::StringUtilities::EncodeRml(text);}
std::string value_of(Rml::Element* element) {
    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(element))return input->GetValue();
    if(auto* area=dynamic_cast<Rml::ElementFormControlTextArea*>(element))return area->GetValue();
    return {};
}
void set_value(Rml::Element* element,const std::string& value) {
    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(element)){if(input->GetValue()!=value)input->SetValue(value);}
    else if(auto* area=dynamic_cast<Rml::ElementFormControlTextArea*>(element)){if(area->GetValue()!=value)area->SetValue(value);}
}
}

void Ui::bind_profile_edit(Rml::ElementDocument* document) {
    document->GetElementById("profile-edit")->AddEventListener("windowclose",this);
    for(const char* id:{"avatar-edit-profile","profile-edit-open","pe-tab-main","pe-tab-picks","pe-tab-life","pe-image","pe-life-image","pe-pick-image",
                        "pe-pick-add","pe-pick-remove","pe-cancel","pe-save","pe-picks-list"})document->GetElementById(id)->AddEventListener("click",this);
    for(const char* id:{"pe-image","pe-life-image","pe-pick-image"})for(const char* type:{"dragover","dragout","dragdrop"})document->GetElementById(id)->AddEventListener(type,this);
    for(const char* id:{"pe-about","pe-life","pe-pick-name","pe-pick-description"})document->GetElementById(id)->AddEventListener("change",this);
    if(profile_edit_.open)render_profile_edit();
}

void Ui::open_profile_edit() {
    if(!session_ || !document_)return;
    auto& edit=profile_edit_;
    auto* window=static_cast<UiWindow*>(kept_element("profile-edit"));
    if(edit.open){window->Focus();return;}
    edit=ProfileEditState{};edit.open=true;
    const auto self=session_->hover_height().avatar;
    const bool asked=self!=session::Uuid{} && session_->request_avatar_profile(self);
    edit.deadline=asked ? Clock::now()+std::chrono::seconds(20) : Clock::time_point{};
    window->SetOpen(true);window->Focus();
    render_profile_edit();
    text("pe-status",asked ? "Loading your profile..." : "Your profile can't be loaded right now.");
}

// The profile as the server last said it; picks are asked for one by one.
void Ui::load_profile_edit(const session::AvatarProfileImage& profile) {
    auto& edit=profile_edit_;
    edit.loaded=true;edit.deadline={};edit.original=profile;
    edit.about=profile.about;edit.life=profile.first_life;edit.image=profile.image;edit.life_image=profile.first_life_image;
    edit.picks.clear();edit.removed.clear();edit.selected=-1;
    const auto self=session_ ? session_->hover_height().avatar : session::Uuid{};
    for(const auto& [id,name]:profile.picks) {
        ProfileEditPick pick;pick.id=id;pick.name=name;
        if(session_)session_->request_avatar_pick(self,id);
        edit.picks.push_back(std::move(pick));
    }
    if(!edit.picks.empty())edit.selected=0;
    text("pe-status",profile.extended ? "" : "This connection shows only part of your profile.");
    render_profile_edit();
}

void Ui::load_profile_edit_pick(const session::AvatarPick& loaded) {
    for(auto& pick:profile_edit_.picks)if(pick.id==loaded.id && !pick.changed) {
        pick.name=loaded.name;pick.description=loaded.description;pick.image=loaded.image;pick.region=loaded.region;pick.global=loaded.global;pick.loaded=true;
        pick.original_name=loaded.name;pick.original_description=loaded.description;pick.original_image=loaded.image;
        render_profile_edit();return;
    }
}

bool Ui::profile_edit_dirty() const {
    const auto& e=profile_edit_;
    if(!e.loaded)return false;
    if(e.about!=e.original.about || e.life!=e.original.first_life || e.image!=e.original.image || e.life_image!=e.original.first_life_image)return true;
    if(!e.removed.empty())return true;
    return std::any_of(e.picks.begin(),e.picks.end(),[](const ProfileEditPick& p){return p.fresh || p.name!=p.original_name || p.description!=p.original_description || p.image!=p.original_image;});
}

void Ui::render_profile_edit() {
    if(!document_)return;
    auto& e=profile_edit_;
    for(const char* tab:{"main","picks","life"}) {
        kept_element((std::string("pe-tab-")+tab).c_str())->SetClass("selected",e.tab==tab);
        kept_element((std::string("pe-page-")+tab).c_str())->SetClass("gone",e.tab!=tab);
    }
    set_value(kept_element("pe-about"),e.about);set_value(kept_element("pe-life"),e.life);
    std::string rml;
    for(std::size_t i=0;i<e.picks.size();++i)
        rml+="<button class=\"flat pe-pick-row"+std::string(int(i)==e.selected ? " selected" : "")+"\" data-index=\""+std::to_string(i)+"\">"+encode(e.picks[i].name.empty() ? "Untitled" : e.picks[i].name)+"</button>";
    kept_element("pe-picks-list")->SetInnerRML(rml);
    const bool has_pick=e.selected>=0 && std::size_t(e.selected)<e.picks.size();
    kept_element("pe-pick-detail")->SetClass("gone",!has_pick);
    if(has_pick) {
        const auto& pick=e.picks[std::size_t(e.selected)];
        set_value(kept_element("pe-pick-name"),pick.name);set_value(kept_element("pe-pick-description"),pick.description);
        text("pe-pick-location",pick.here ? "Where you are standing" : pick.region.empty() ? (pick.loaded ? "" : "Loading...") : pick.region);
    }
    auto* remove=kept_element("pe-pick-remove");if(has_pick)remove->RemoveAttribute("disabled");else remove->SetAttribute("disabled","");
    auto* save=kept_element("pe-save");if(profile_edit_dirty() && !e.saving)save->RemoveAttribute("disabled");else save->SetAttribute("disabled","");
    e.shown_dirty=true;
}

// Per frame: pictures as they load, the save's result, and a profile that never came.
void Ui::update_profile_edit() {
    auto& e=profile_edit_;
    if(!e.open || !document_)return;
    const session::Uuid ids[]{e.image,e.life_image,e.selected>=0 && std::size_t(e.selected)<e.picks.size() ? e.picks[std::size_t(e.selected)].image : session::Uuid{}};
    for(unsigned i=0;i<3;++i) {
        if(ids[i]!=e.shown[i]){e.shown[i]=ids[i];e.textures[i]={};e.set[i]=false;kept_element(image_elements[i])->SetAttribute("src",std::string("dm/avatar-fallback.png"));}
        if(ids[i]==session::Uuid{} || e.set[i] || !assets_)continue;
        if(!e.textures[i])e.textures[i]=assets_.request_texture(ids[i],{25,512,texture::Sampling::srgb_mips});
        auto image=e.textures[i].snapshot();if(image.state!=texture::State::ready || !image.image)continue;
        const auto filename="profile-edit-"+session::inventory_uuid(ids[i])+".png";renderer_.set_avatar_image(filename,image.image);
        kept_element(image_elements[i])->SetAttribute("src",filename);e.set[i]=true;
    }
    std::optional<std::string> saved;
    {std::lock_guard lock(profile_save_mutex_);saved.swap(profile_save_result_);}
    if(saved) {
        e.saving=false;
        if(saved->empty()) {
            // What was sent is now what the profile is.
            e.original.about=e.about;e.original.first_life=e.life;e.original.image=e.image;e.original.first_life_image=e.life_image;
            for(auto& pick:e.picks){pick.fresh=false;pick.here=false;pick.original_name=pick.name;pick.original_description=pick.description;pick.original_image=pick.image;}
            e.removed.clear();
            text("pe-status","Saved.");
            const auto self=session_ ? session_->hover_height().avatar : session::Uuid{};
            if(profile_visible_ && profile_avatar_==self)open_profile(self,profile_name_);
        } else text("pe-status",*saved);
        render_profile_edit();
    }
    if(e.deadline!=Clock::time_point{} && Clock::now()>=e.deadline){e.deadline={};text("pe-status","Your profile did not arrive. Close and try again.");}
}

void Ui::save_profile_edit() {
    auto& e=profile_edit_;
    if(!session_ || !e.loaded || e.saving || !profile_edit_dirty())return;
    // Picks go on the circuit straight away; the text and pictures by HTTP, on a thread.
    bool picks_ok=true;
    for(const auto& id:e.removed){session::PickEdit edit;edit.kind=session::PickEdit::Kind::remove;edit.id=id;picks_ok=session_->edit_pick(edit) && picks_ok;}
    for(const auto& pick:e.picks) {
        if(!pick.fresh && pick.name==pick.original_name && pick.description==pick.original_description && pick.image==pick.original_image)continue;
        session::PickEdit edit;edit.id=pick.id;edit.name=pick.name.empty() ? "Untitled" : pick.name;edit.description=pick.description;edit.snapshot=pick.image;
        edit.global=pick.global;edit.here=pick.here;edit.local=pick.local;
        picks_ok=session_->edit_pick(std::move(edit)) && picks_ok;
    }
    std::vector<session::Session::ProfileField> fields;
    if(e.about!=e.original.about)fields.push_back({"sl_about_text",e.about});
    if(e.life!=e.original.first_life)fields.push_back({"fl_about_text",e.life});
    if(e.image!=e.original.image)fields.push_back({"sl_image_id",{},true,e.image});
    if(e.life_image!=e.original.first_life_image)fields.push_back({"fl_image_id",{},true,e.life_image});
    e.saving=true;text("pe-status","Saving...");render_profile_edit();
    if(profile_save_thread_.joinable())profile_save_thread_.join();
    profile_save_thread_=std::jthread([this,session=session_,fields=std::move(fields),picks_ok](std::stop_token stop) {
        auto result=fields.empty() ? std::string() : session->save_profile(fields,stop);
        if(result.empty() && !picks_ok)result="Some picks could not be saved.";
        std::lock_guard lock(profile_save_mutex_);profile_save_result_=std::move(result);
    });
}

void Ui::close_profile_edit(bool confirmed) {
    auto& e=profile_edit_;
    if(!e.open)return;
    if(!confirmed && profile_edit_dirty()) {
        // The window closed itself; it stays up until the question is answered.
        static_cast<UiWindow*>(kept_element("profile-edit"))->SetOpen(true,false);
        confirm_action("Unsaved changes","Close without saving your profile changes?","Discard",[this]{close_profile_edit(true);});
        return;
    }
    if(texture_picker_.open && texture_picker_.target==picker::Target::profile)close_texture_picker(false);
    for(unsigned i=0;i<3;++i)if(e.set[i])renderer_.remove_avatar_image("profile-edit-"+session::inventory_uuid(e.shown[i])+".png");
    e=ProfileEditState{};
    if(auto* window=static_cast<UiWindow*>(kept_element("profile-edit"));window->IsOpen())window->SetOpen(false,false);
}

// The texture picker's "profile" target: what it shows and what it applies are the picture being edited.
picker::Reply Ui::profile_edit_picker(picker::Request::Action action,const session::Uuid& texture) {
    auto& e=profile_edit_;
    session::Uuid* slot=e.picking==0 ? &e.image : e.picking==1 ? &e.life_image :
        e.picking==2 && e.selected>=0 && std::size_t(e.selected)<e.picks.size() ? &e.picks[std::size_t(e.selected)].image : nullptr;
    if(!slot)return {"There is no picture to change."};
    picker::Reply reply;
    switch(action) {
    case picker::Request::Action::open:
        e.picking_was=*slot;reply.current=*slot;
        reply.subject=e.picking==0 ? "Profile picture" : e.picking==1 ? "First Life picture" : "Pick picture";
        break;
    case picker::Request::Action::apply: *slot=texture;render_profile_edit();break;
    case picker::Request::Action::revert: *slot=e.picking_was;render_profile_edit();break;
    case picker::Request::Action::close: break;
    }
    return reply;
}

bool Ui::profile_edit_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();const auto type=event.GetType();
    if(id=="avatar-edit-profile" || id=="profile-edit-open") {
        if(id=="avatar-edit-profile")kept_element("avatar-menu")->SetClass("gone",true);
        open_profile_edit();return true;
    }
    if(id=="profile-edit"){if(type=="windowclose")close_profile_edit(false);return true;}
    if(!id.starts_with("pe-"))return false;
    auto& e=profile_edit_;
    if(type=="change") {
        const auto value=value_of(element);
        if(id=="pe-about")e.about=value;
        else if(id=="pe-life")e.life=value;
        else if(e.selected>=0 && std::size_t(e.selected)<e.picks.size()) {
            auto& pick=e.picks[std::size_t(e.selected)];
            if(id=="pe-pick-name"){if(pick.name!=value){pick.name=value;pick.changed=true;render_profile_edit();}return true;}
            if(id=="pe-pick-description"){pick.description=value;pick.changed=true;}
        }
        auto* save=kept_element("pe-save");if(profile_edit_dirty() && !e.saving)save->RemoveAttribute("disabled");else save->SetAttribute("disabled","");
        return true;
    }
    // A texture dragged from the inventory onto a picture becomes it, as choosing it in the texture picker does.
    if(type=="dragover" || type=="dragout" || type=="dragdrop") {
        if(inventory_drag_.empty())return true;
        auto* ghost=inventory_drag_ghost();
        if(type=="dragout") {
            if(event.GetTargetElement()==element){element->SetClass("drop-hover",false);ghost->SetClass("can-drop",false);ghost->SetClass("no-drop",false);}
            return true;
        }
        std::optional<session::Uuid> texture;
        if(e.loaded && !e.saving && inventory_model_ && inventory_drag_.size()==1)
            if(const auto item=inventory_model_->resolve_item(*inventory_drag_.begin());item && (item->type=="texture" || item->type=="0") && (item->owner_mask&0x8000u))
                if(const auto asset=session::parse_uuid(item->asset);asset && *asset!=session::Uuid{})texture=asset;
        if(type=="dragover"){element->SetClass("drop-hover",texture.has_value());ghost->SetClass("can-drop",texture.has_value());ghost->SetClass("no-drop",!texture);return true;}
        element->SetClass("drop-hover",false);clear_inventory_drag();
        if(!texture)return true;
        // The picker may be open on a picture: what it applied stays.
        if(texture_picker_.open && texture_picker_.target==picker::Target::profile)close_texture_picker(true);
        e.picking=id=="pe-image" ? 0 : id=="pe-life-image" ? 1 : 2;
        profile_edit_picker(picker::Request::Action::apply,*texture);
        return true;
    }
    if(type!="click" || element->HasAttribute("disabled"))return true;
    if(id.starts_with("pe-tab-")){e.tab=id.substr(7);render_profile_edit();return true;}
    if(id=="pe-cancel"){close_profile_edit(false);return true;}
    if(id=="pe-save"){save_profile_edit();return true;}
    if(!e.loaded)return true;
    if(id=="pe-image" || id=="pe-life-image" || id=="pe-pick-image") {
        e.picking=id=="pe-image" ? 0 : id=="pe-life-image" ? 1 : 2;
        // The picker serves one picture at a time; another one picked closes the first (keeping what it applied).
        if(texture_picker_.open)close_texture_picker(true);
        open_texture_picker(picker::Target::profile);
        return true;
    }
    if(id=="pe-picks-list") {
        for(auto* at=event.GetTargetElement();at && at!=element;at=at->GetParentNode())
            if(at->IsClassSet("pe-pick-row")){e.selected=at->GetAttribute<int>("data-index",-1);render_profile_edit();break;}
        return true;
    }
    if(id=="pe-pick-add") {
        if(place_hidden()){refuse_rlv("New Pick");return true;}
        // A new pick where the agent stands, named after the region, as the reference viewer does.
        ProfileEditPick pick;pick.fresh=pick.here=pick.loaded=pick.changed=true;
        std::random_device random;for(auto& byte:pick.id)byte=std::uint8_t(random());
        pick.name=region_name_.empty() ? "New pick" : region_name_;pick.region=region_name_;
        if(region_position_)pick.local=*region_position_;
        e.picks.push_back(std::move(pick));e.selected=int(e.picks.size())-1;
        render_profile_edit();return true;
    }
    if(id=="pe-pick-remove" && e.selected>=0 && std::size_t(e.selected)<e.picks.size()) {
        const auto& pick=e.picks[std::size_t(e.selected)];
        if(!pick.fresh)e.removed.push_back(pick.id);
        e.picks.erase(e.picks.begin()+e.selected);
        e.selected=e.picks.empty() ? -1 : std::min(e.selected,int(e.picks.size())-1);
        render_profile_edit();return true;
    }
    return true;
}

}
