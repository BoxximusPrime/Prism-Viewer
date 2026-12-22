// Marketplace deliveries: a card at the top right for each folder or item that lands in Received Items, with its name,
// who it came from, and a button that opens the Inventory at it. Cards stay until closed or followed; several stack,
// newest on top. The Inventory model notices the arrivals (Inventory::take_deliveries).
#include "ui.h"
#include "ui_elements.h"
#include "inventory.h"
#include "rlv.h"
#include <RmlUi/Core.h>
#include <algorithm>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr std::size_t delivery_limit=4;
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
}

void Ui::bind_delivery_toasts(Rml::ElementDocument* document) {
    document->GetElementById("delivery-toasts")->AddEventListener("click",this);
}

void Ui::push_delivery_toast(const session::InventoryDelivery& delivery) {
    if(!document_)return;
    DeliveryToast toast;toast.number=++delivery_toast_counter_;toast.id=delivery.id;toast.folder=delivery.folder;
    if(const auto from=session::parse_uuid(delivery.from);from && *from!=session::Uuid{})toast.from=*from;
    auto* list=kept_element("delivery-toasts");
    auto card=document_->CreateElement("div");card->SetClass("delivery-toast",true);
    card->SetAttribute("id","delivery-toast-"+std::to_string(toast.number));
    card->SetInnerRML("<div class=\"delivery-toast-head\"><img src=\"inventory-icons/box.png\"/><span class=\"delivery-toast-kicker\">Marketplace delivery</span>"
                      "<button class=\"flat delivery-toast-close\" title=\"Close\">&#x2715;</button></div>"
                      "<div class=\"delivery-toast-name\">"+encode(delivery.name.empty() ? "New item" : delivery.name)+"</div>"
                      "<div class=\"delivery-toast-from gone\"></div>"
                      "<button class=\"delivery-toast-show\">Show in Inventory</button>");
    list->InsertBefore(std::move(card),list->GetFirstChild());
    delivery_toasts_.push_back(std::move(toast));
    // Too many at once: the oldest go.
    while(delivery_toasts_.size()>delivery_limit) {
        if(auto* old=document_->GetElementById("delivery-toast-"+std::to_string(delivery_toasts_.front().number)))old->GetParentNode()->RemoveChild(old);
        delivery_toasts_.erase(delivery_toasts_.begin());
    }
    update_delivery_toasts();
}

void Ui::test_delivery_toast() {
    session::InventoryDelivery delivery;delivery.name="Example Marketplace Item";delivery.folder=true;
    if(session_)delivery.from=session::inventory_uuid(session_->agent_id());
    push_delivery_toast(delivery);
}

void Ui::update_delivery_toasts() {
    if(!document_)return;
    const auto now=Clock::now();
    if(inventory_model_ && now>=delivery_poll_) {
        delivery_poll_=now+std::chrono::milliseconds(250);
        for(const auto& delivery:inventory_model_->take_deliveries())push_delivery_toast(delivery);
    }
    if(delivery_toasts_.empty())return;
    auto names=session_ ? session_->avatar_names() : std::shared_ptr<session::AvatarNames>{};
    for(auto& toast:delivery_toasts_) {
        if(toast.named || toast.from==session::Uuid{})continue;
        std::string name;
        if(names)if(const auto found=names->get(toast.from))name=listed_name(toast.from,found->display.empty() ? found->username : found->display);
        if(name.empty() && session_)if(const auto group=session_->group_name(toast.from))name=*group;
        if(name.empty())continue;
        toast.named=true;
        if(auto* card=document_->GetElementById("delivery-toast-"+std::to_string(toast.number))) {
            Rml::ElementList parts;card->GetElementsByClassName(parts,"delivery-toast-from");
            if(!parts.empty()){parts[0]->SetInnerRML("from <span class=\"delivery-toast-who\">"+encode(name)+"</span>");parts[0]->SetClass("gone",false);}
        }
    }
}

bool Ui::delivery_toast_event(Rml::Event& event) {
    if(event.GetCurrentElement()->GetId()!="delivery-toasts")return false;
    if(event.GetType()!="click")return true;
    Rml::Element* button=nullptr;Rml::Element* card=nullptr;
    for(auto* at=event.GetTargetElement();at && at!=event.GetCurrentElement();at=at->GetParentNode()) {
        if(!button && (at->IsClassSet("delivery-toast-show") || at->IsClassSet("delivery-toast-close")))button=at;
        if(at->IsClassSet("delivery-toast")){card=at;break;}
    }
    if(!button || !card)return true;
    const auto number=card->GetId().substr(std::string_view("delivery-toast-").size());
    const auto found=std::ranges::find_if(delivery_toasts_,[&](const DeliveryToast& t){return std::to_string(t.number)==number;});
    if(button->IsClassSet("delivery-toast-show") && found!=delivery_toasts_.end()) {
        if(rlv_held(rlv::Behaviour::showinv)){refuse_rlv("Inventory");return true;}
        restore_window("inventory");inventory_visible_=true;apply_settings();
        if(!found->id.empty()){inventory_context_folder_=found->folder;show_inventory_original(found->id);}
    }
    if(found!=delivery_toasts_.end())delivery_toasts_.erase(found);
    card->GetParentNode()->RemoveChild(card);
    return true;
}
}
