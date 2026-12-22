#include "ui.h"
#include "rlv_parts.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <charconv>
#include <stdexcept>

namespace prism {
namespace {
constexpr const char* presets[]{"object-commerce-preset-0","object-commerce-preset-1",
                                "object-commerce-preset-2","object-commerce-preset-3"};
constexpr std::int32_t default_presets[]{1,5,10,20};
constexpr std::int32_t hidden_amount=-1,default_amount=-2;

std::int32_t preset(const session::CommerceQuote& quote,unsigned i)
{
    return quote.buttons[i]==default_amount ? default_presets[i] : quote.buttons[i];
}

std::int32_t payment_amount(const session::CommerceQuote& quote,const Rml::String& input)
{
    std::int32_t amount=0;
    const auto [end,error]=std::from_chars(input.data(),input.data()+input.size(),amount);
    if(error!=std::errc{} || end!=input.data()+input.size() || amount<=0)return 0;
    if(quote.amount!=hidden_amount)return amount;
    for(unsigned i=0;i<quote.buttons.size();++i)if(preset(quote,i)==amount)return amount;
    return 0;
}

// Who the money goes to: the owner, or the group an object is deeded to.
session::Uuid payee(const session::CommerceQuote& quote) {return quote.owner==session::Uuid{} ? quote.group : quote.owner;}
}

void Ui::bind_object_commerce(Rml::ElementDocument* document)
{
    for(const auto* id:{"object-menu-pay","object-menu-buy","object-commerce-confirm","object-commerce-cancel"})
        document->GetElementById(id)->AddEventListener("click",this);
    for(const auto* id:presets)document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("object-commerce-amount")->AddEventListener("change",this);
    document->GetElementById("object-commerce")->AddEventListener("windowclose",this);
}

bool Ui::can_buy_object() const
{
    constexpr unsigned transfer=0x2000,copy=0x8000;
    if(!session_ || !commerce_properties_ || !commerce_properties_->sale_type || (rlv_world() && !rlv_world()->may_buy()))return false;
    const auto& sale=*commerce_properties_;
    const auto owner=payee(sale);
    return owner!=session::Uuid{} && owner!=session_->hover_height().avatar &&
           (sale.owner_permissions&transfer) && (sale.sale_type!=2 || (sale.owner_permissions&copy));
}

void Ui::inspect_object_commerce(session::CommerceTarget target,std::function<bool()> live)
{
    if(!session_ || !live())return;
    commerce_target_=target;commerce_target_live_=std::move(live);
    commerce_properties_.reset();
    session_->object_commerce({session::CommerceKind::properties,target.root});
    kept_element("object-menu-pay")->SetClass("gone",!target.takes_money || (rlv_world() && !rlv_world()->may_buy()));
    kept_element("object-menu-buy")->SetClass("gone",true);
    place_object_menu();
}

void Ui::open_object_commerce(session::CommerceKind kind,session::CommerceTarget target,std::function<bool()> live)
{
    const bool pay=kind==session::CommerceKind::pay;
    if(!session_ || !live() || (pay && !target.takes_money))return;
    if(rlv_world() && !rlv_world()->may_buy()) {refuse_rlv(pay ? "Pay" : "Buy");return;}
    commerce_dialog_=kind;
    hide_object_menu();
    commerce_target_=target;commerce_target_live_=std::move(live);
    commerce_properties_.reset();commerce_prices_.reset();commerce_changed_.clear();
    session_->poll_commerce();
    const bool requested=session_->object_commerce({session::CommerceKind::properties,target.root}) &&
        (!pay || session_->object_commerce({session::CommerceKind::prices,target.part}));
    commerce_deadline_=std::chrono::steady_clock::now()+std::chrono::seconds(8);
    auto* amount=static_cast<Rml::ElementFormControlInput*>(kept_element("object-commerce-amount"));
    amount->SetValue("");
    auto* window=static_cast<UiWindow*>(kept_element("object-commerce"));
    window->SetAttribute("title",pay?"Pay":"Buy from");
    window->SetOpen(true,false);window->Focus();
    text("object-commerce-status",requested?"Loading…":"Object details unavailable");
    render_object_commerce();
}

// The pay window for a person (the DM window's Pay): any amount, with the usual L$1, 5, 10 and 20 presets; Pay asks once more.
void Ui::open_pay_avatar(const session::Uuid& peer,const std::string& name)
{
    if(!session_ || peer==session::Uuid{})return;
    if(rlv_world() && !rlv_world()->may_pay()) {refuse_rlv("Pay");return;}
    hide_object_menu();
    commerce_target_.reset();commerce_target_live_={};
    pay_avatar_.emplace(peer,name.empty() ? session::inventory_uuid(peer) : name);
    commerce_dialog_=session::CommerceKind::pay;
    commerce_properties_.emplace();commerce_changed_.clear();
    commerce_prices_.emplace();commerce_prices_->amount=0;commerce_prices_->buttons={default_amount,default_amount,default_amount,default_amount};
    commerce_deadline_={};
    static_cast<Rml::ElementFormControlInput*>(kept_element("object-commerce-amount"))->SetValue("");
    auto* window=static_cast<UiWindow*>(kept_element("object-commerce"));
    window->SetAttribute("title","Pay");
    window->SetOpen(true,false);window->Focus();
    text("object-commerce-status","");
    render_object_commerce();
}

void Ui::close_object_commerce()
{
    commerce_dialog_.reset();pay_avatar_.reset();
    static_cast<UiWindow*>(kept_element("object-commerce"))->SetOpen(false,false);
    hide_object_menu();
}

void Ui::update_object_commerce()
{
    if(!session_)return;
    auto replies=session_->poll_commerce();
    // A window open when paying or buying was forbidden closes.
    if(commerce_dialog_ && rlv_world() && !(pay_avatar_ ? rlv_world()->may_pay() : rlv_world()->may_buy())) {close_object_commerce();return;}
    if(!commerce_target_)return;
    if(!hud_visible() || teleport_error_document_ || !commerce_target_live_()) {
        if(commerce_dialog_)close_object_commerce();
        else hide_object_menu();
        return;
    }
    bool changed=false;
    for(auto& quote:replies) {
        if(quote.region!=commerce_target_->root.region)continue;
        if(quote.kind==session::CommerceKind::properties && quote.id==commerce_target_->root.id) {
            // The open window keeps the terms it first showed, as the reference viewer does. The region sends an
            // object's details again when its owner changes them, and taking those would swap the price under a click.
            if(commerce_dialog_ && commerce_properties_) {
                const auto& shown=*commerce_properties_;const bool buy=commerce_dialog_==session::CommerceKind::buy;
                const char* now=payee(quote)!=payee(shown) ? "The owner changed" :
                    buy && quote.amount!=shown.amount ? "The price changed" :
                    buy && (quote.sale_type!=shown.sale_type || quote.owner_permissions!=shown.owner_permissions) ? "The sale changed" : nullptr;
                if(now && commerce_changed_!=now) {commerce_changed_=now;changed=true;}
            } else {commerce_properties_=std::move(quote);changed=true;}
        } else if(quote.kind==session::CommerceKind::prices && quote.id==commerce_target_->part.id &&
                  commerce_dialog_==session::CommerceKind::pay && !commerce_prices_) {
            // With no amount field and a single preset, that preset is the only choice: take it, so Pay is one click.
            std::int32_t only=0;int offered=0;
            if(quote.amount==hidden_amount)for(unsigned i=0;i<quote.buttons.size();++i)if(const auto v=preset(quote,i);v>0) {only=v;++offered;}
            if(const auto chosen=quote.amount>0 ? quote.amount : offered==1 ? only : 0;chosen>0) {
                auto* amount=static_cast<Rml::ElementFormControlInput*>(kept_element("object-commerce-amount"));
                amount->SetValue(std::to_string(chosen));
            }
            commerce_prices_=std::move(quote);changed=true;
        }
    }
    if(!commerce_dialog_) {
        if(changed) {
            kept_element("object-menu-buy")->SetClass("gone",!can_buy_object());
            place_object_menu();
        }
        return;
    }
    const bool ready=commerce_properties_ && (commerce_dialog_==session::CommerceKind::buy || commerce_prices_);
    // The owner's name comes from the name service a moment after the object's details.
    if(const auto now=std::chrono::steady_clock::now();!changed && commerce_properties_ && !commerce_owner_known_ &&
       now-commerce_owner_checked_>std::chrono::milliseconds(250)) {commerce_owner_checked_=now;changed=resolve_commerce_owner();}
    if(changed)render_object_commerce();
    if(!ready && commerce_deadline_!=std::chrono::steady_clock::time_point{} &&
       std::chrono::steady_clock::now()>=commerce_deadline_) {
        text("object-commerce-status","Object details unavailable");
        commerce_deadline_={};
    }
}

// Names who gets the money: the person paid, or the object's owner. An object's own name is whatever its owner typed,
// and a display name can copy someone else's, so the account name goes beside it.
bool Ui::resolve_commerce_owner()
{
    commerce_owner_.clear();commerce_owner_known_=false;
    if(!session_ || !commerce_properties_)return false;
    const auto person=pay_avatar_ ? pay_avatar_->first : commerce_properties_->owner;
    if(person==session::Uuid{}) {
        if(commerce_properties_->group==session::Uuid{})commerce_owner_="Unknown";
        else if(const auto group=session_->group_name(commerce_properties_->group);group && !group->empty())commerce_owner_=*group;
    } else {
        const auto names=session_->avatar_names();
        if(const auto name=names ? names->get(person) : std::nullopt;name && !(name->display.empty() && name->username.empty()))
            commerce_owner_=name->display.empty() ? name->username : name->display_is_default || name->username.empty() ? name->display :
                name->display+" ("+name->username+")";
        else if(pay_avatar_)commerce_owner_=pay_avatar_->second;
        else if(names && names->unresolved(person))commerce_owner_="Unknown";
        if(!commerce_owner_.empty())commerce_owner_=listed_name(person,commerce_owner_);
    }
    return commerce_owner_known_=!commerce_owner_.empty();
}

void Ui::render_object_commerce()
{
    const bool pay=commerce_dialog_==session::CommerceKind::pay;
    const bool known=bool(commerce_properties_);
    const bool buy_available=!pay && can_buy_object();
    const bool settled=resolve_commerce_owner() && commerce_changed_.empty();
    text("object-commerce-owner",commerce_owner_known_ ? commerce_owner_ : known ? "Loading…" : "");
    auto* name=kept_element("object-commerce-name");
    name->SetClass("gone",!known || commerce_properties_->name.empty());
    text(name,known ? readable(commerce_properties_->name) : std::string{});
    auto* sale=kept_element("object-commerce-sale");
    sale->SetClass("gone",!buy_available);
    if(buy_available) {
        constexpr const char* types[]{"","Original","Copy","Contents"};
        text("object-commerce-sale",std::string(types[commerce_properties_->sale_type])+
             " · L$"+std::to_string(commerce_properties_->amount));
    }
    auto* amount=static_cast<Rml::ElementFormControlInput*>(kept_element("object-commerce-amount"));
    kept_element("object-commerce-amount-row")->SetClass("gone",
        !pay || !commerce_prices_ || commerce_prices_->amount==hidden_amount);
    bool has_presets=false;
    for(unsigned i=0;i<std::size(presets);++i) {
        const auto value=pay && commerce_prices_ ? preset(*commerce_prices_,i) : 0;
        auto* button=kept_element(presets[i]);
        button->SetClass("gone",value<=0);
        if(value>0) {text(presets[i],"L$"+std::to_string(value));has_presets=true;}
    }
    kept_element("object-commerce-presets")->SetClass("gone",!has_presets);
    const auto value=pay && commerce_prices_ ? payment_amount(*commerce_prices_,amount->GetValue()) : 0;
    const auto confirm=pay ? (value>0 ? "Pay L$"+std::to_string(value) : "Pay") :
        (buy_available ? "Buy for L$"+std::to_string(commerce_properties_->amount) : "Buy");
    text("object-commerce-confirm",confirm);
    auto* button=kept_element("object-commerce-confirm");
    if(settled && ((pay && known && value>0) || buy_available))button->RemoveAttribute("disabled");
    else button->SetAttribute("disabled","");
    if(!commerce_changed_.empty())text("object-commerce-status",commerce_changed_);
    else if(known && (!pay || commerce_prices_)) {
        const bool no_pay=pay && !has_presets && commerce_prices_->amount==hidden_amount;
        text("object-commerce-status",no_pay ? "No payment amounts available" :
             !pay && !buy_available ? "Object is unavailable for purchase" : "");
    }
}

bool Ui::object_commerce_event(Rml::Event& event)
{
    const auto& id=event.GetCurrentElement()->GetId();
    if(id=="object-menu-pay" || id=="object-menu-buy") {
        const bool pay=id=="object-menu-pay";
        if(commerce_target_ && (pay ? commerce_target_->takes_money : can_buy_object()))
            open_object_commerce(pay ? session::CommerceKind::pay : session::CommerceKind::buy,
                                 *commerce_target_,commerce_target_live_);
        return true;
    }
    if((id=="object-commerce" && event.GetType()=="windowclose") || id=="object-commerce-cancel") {
        close_object_commerce();return true;
    }
    if(!commerce_dialog_)return false;
    auto* amount=static_cast<Rml::ElementFormControlInput*>(kept_element("object-commerce-amount"));
    for(unsigned i=0;i<std::size(presets);++i)if(id==presets[i]) {
        if(commerce_prices_)amount->SetValue(std::to_string(preset(*commerce_prices_,i)));
        render_object_commerce();return true;
    }
    if(id=="object-commerce-amount") {render_object_commerce();return true;}
    if(id!="object-commerce-confirm")return false;
    if(!commerce_owner_known_ || !commerce_changed_.empty())return true; // a disabled button still gets its clicks
    if(pay_avatar_) {
        const auto value=commerce_prices_ ? payment_amount(*commerce_prices_,amount->GetValue()) : 0;
        if(value<=0)return true;
        const auto peer=pay_avatar_->first;const auto name=commerce_owner_;
        close_object_commerce();
        confirm_action("Pay","Pay L$"+std::to_string(value)+" to "+name+"?","Pay",[this,peer,value] {
            session::CommerceCommand command;command.kind=session::CommerceKind::pay_avatar;command.object.id=peer;command.amount=value;
            // The result comes back as a transaction, and shows in the conversation then.
            if(!session_ || !session_->object_commerce(std::move(command)))add_direct_notice(peer,"The payment could not be sent.");
        });
        return true;
    }
    if(!commerce_target_ || !commerce_target_live_()) {close_object_commerce();return true;}
    if(!commerce_properties_)return true;
    session::CommerceCommand command;
    command.kind=*commerce_dialog_;
    if(command.kind==session::CommerceKind::pay) {
        if(!commerce_prices_)return true;
        command.object=commerce_target_->part;
        command.amount=payment_amount(*commerce_prices_,amount->GetValue());
        command.name=commerce_properties_->name;
        if(command.amount<=0)return true;
    } else {
        if(!can_buy_object())return true;
        command.object=commerce_target_->root;
        command.amount=commerce_properties_->amount;
        command.sale_type=commerce_properties_->sale_type;
    }
    if(session_ && session_->object_commerce(std::move(command)))close_object_commerce();
    else text("object-commerce-status","Could not queue transaction");
    return true;
}

}
