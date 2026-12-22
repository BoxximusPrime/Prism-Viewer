// Friends coming online and going offline: a small card beside the dock that drops in from above, shows the friend's
// picture and names (display name over user name, or one line when they are the same), and fades away after a few
// seconds. Several stack, newest on top. Nothing is shown for the wave of friends reported just after login.
#include "ui.h"
#include <RmlUi/Core.h>
#include <algorithm>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr std::chrono::milliseconds toast_life{5000},toast_fade{350};
constexpr std::size_t toast_limit=4;
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
}

void Ui::push_friend_toast(const session::Uuid& id,bool online) {
    if(!document_ || Clock::now()<friend_toasts_quiet_until_)return;
    // The same friend again (back online at once, say): the old card goes.
    for(auto& toast:friend_toasts_)if(toast.id==id && !toast.leaving){toast.leaving=true;toast.until=Clock::now();}
    FriendToast toast;toast.id=id;toast.online=online;toast.number=++friend_toast_counter_;toast.until=Clock::now()+toast_life;
    // The picture comes from the profile, as the Friends window gets it.
    auto& detail=friend_details_[id];
    if(!detail.profile_received && !detail.requested && session_)detail.requested=session_->request_avatar_profile(id);
    auto* list=kept_element("friend-toasts");
    auto card=document_->CreateElement("div");card->SetClass("friend-toast",true);card->SetClass(online ? "online" : "offline",true);
    card->SetAttribute("id","friend-toast-"+std::to_string(toast.number));card->SetAttribute("data-id",session::inventory_uuid(id));
    card->AddEventListener("click",this);
    card->SetInnerRML("<div class=\"friend-toast-picture\"><img src=\"dm/avatar-fallback.png\"/><span class=\"friend-toast-dot\"></span></div>"
                      "<div class=\"friend-toast-names\"><span class=\"friend-toast-name\"></span><span class=\"friend-toast-user\"></span></div>"
                      "<span class=\"friend-toast-state\">"+std::string(online ? "Online" : "Offline")+"</span>");
    list->InsertBefore(std::move(card),list->GetFirstChild());
    friend_toasts_.push_back(std::move(toast));
    // Too many at once: the oldest go first.
    std::size_t showing=0;for(auto it=friend_toasts_.rbegin();it!=friend_toasts_.rend();++it)if(!it->leaving && ++showing>toast_limit){it->leaving=true;it->until=Clock::now();}
    update_friend_toasts();
}

void Ui::test_friend_toast(bool online) {
    session::Uuid id{};
    for(const auto& buddy:friends_snapshot_.entries)if(buddy.online || id==session::Uuid{})id=buddy.id;
    if(id==session::Uuid{}){id[0]=0x7e;id[15]=0x57;auto& detail=friend_details_[id];if(detail.name.empty() || detail.name==session::inventory_uuid(id))detail.name="Example Friend";detail.profile_received=true;}
    const auto quiet=std::exchange(friend_toasts_quiet_until_,{});
    push_friend_toast(id,online);
    friend_toasts_quiet_until_=quiet;
}

void Ui::update_friend_toasts() {
    if(!document_ || friend_toasts_.empty())return;
    const auto now=Clock::now();
    auto names=session_ ? session_->avatar_names() : std::shared_ptr<session::AvatarNames>{};
    for(auto it=friend_toasts_.begin();it!=friend_toasts_.end();) {
        auto& toast=*it;
        auto* card=document_->GetElementById("friend-toast-"+std::to_string(toast.number));
        if(!card){it=friend_toasts_.erase(it);continue;}
        if(!toast.leaving && now>=toast.until){toast.leaving=true;toast.until=now;}
        if(toast.leaving) {
            card->SetClass("leaving",true);
            if(now>=toast.until+toast_fade || document_->IsClassSet("reduced-motion")){card->GetParentNode()->RemoveChild(card);it=friend_toasts_.erase(it);continue;}
        }
        // Names, as they become known: the display name over the user name, or one line when there is no other name.
        std::string display,user;
        if(names)if(const auto name=names->get(toast.id)){display=name->display;user=name->username;}
        if(display.empty())if(const auto found=friend_details_.find(toast.id);found!=friend_details_.end() && found->second.name!=session::inventory_uuid(toast.id))display=found->second.name;
        if(display.empty())display=user.empty() ? "A friend" : user;
        const bool stranger=person_hidden(toast.id);
        if(stranger){display=person_name(toast.id,display);user.clear();}
        if(user==display)user.clear();
        const auto shown=display+'\n'+user;
        if(toast.names!=shown) {
            toast.names=shown;
            Rml::ElementList parts;card->GetElementsByClassName(parts,"friend-toast-name");if(!parts.empty())parts[0]->SetInnerRML(encode(display));
            parts.clear();card->GetElementsByClassName(parts,"friend-toast-user");
            if(!parts.empty()){parts[0]->SetInnerRML(encode(user));parts[0]->SetClass("gone",user.empty());}
        }
        // The picture, once the profile names it and it has loaded.
        if(!toast.picture && !stranger) {
            auto& detail=friend_details_[toast.id];
            if(detail.profile_image!=session::Uuid{} && !detail.portrait && !detail.portrait_set && assets_)detail.portrait=assets_.request_texture(detail.profile_image,{15,64,texture::Sampling::srgb_mips});
            if(detail.portrait && !detail.portrait_set)if(auto image=detail.portrait.snapshot();image.state==texture::State::ready && image.image) {
                const auto filename="friend-profile-"+session::inventory_uuid(toast.id)+".png";renderer_.set_avatar_image(filename,image.image);detail.image=filename;detail.portrait_set=true;
            }
            if(detail.portrait_set && !detail.image.empty()) {
                Rml::ElementList pictures;card->GetElementsByTagName(pictures,"img");
                if(!pictures.empty())pictures[0]->SetAttribute("src",detail.image);
                toast.picture=true;
            }
        }
        ++it;
    }
}
}
