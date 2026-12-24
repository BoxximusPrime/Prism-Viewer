// Money History (Me menu): every payment the simulator reports (MoneyBalanceReply), newest first: when, to or from whom, what
// for, the amount (green in, red out) and the balance after it. Kept per account in the user's preferences. The grid sends
// no past transactions, so it holds only what happened while logged in with Prism.
#include "ui.h"
#include "ui_elements.h"
#include "string_utils.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <algorithm>
#include <ctime>

namespace prism {
namespace {
constexpr const char* money_key="PrismMoneyHistory";
constexpr std::size_t money_limit=500;
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
std::int64_t unix_now() {return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
std::string when(std::int64_t seconds) {
    const auto time=static_cast<std::time_t>(seconds);std::tm local{};char out[32];
    return !localtime_s(&local,&time) && std::strftime(out,sizeof out,"%m/%d/%y %I:%M %p",&local) ? std::string(out) : std::string{};
}
std::string lindens(std::int64_t amount) {return "L$"+strings::format_integer_with_commas(amount);}
// The transaction types that say what was paid for; the rest only have what the simulator wrote.
std::string purpose(std::uint32_t type,const std::string& item) {
    switch(type) {
    case 1002: return "Group created";
    case 1004: return "Joined a group";
    case 1101: return item.empty() ? "Upload" : "Upload: "+item;
    case 1103: case 2005: return item.empty() ? "Classified ad" : "Classified ad: "+item;
    case 5002: return "Land sale";
    case 5006: return "Land pass";
    case 5005: return item.empty() ? "Refund" : "Refund: "+item;
    case 6001: return "Land deeded to group";
    default: return item.empty() ? "Payment" : item;
    }
}
}

void Ui::bind_money_history(Rml::ElementDocument* document) {
    for(const char* id:{"menu-money-history","mh-list","mh-clear","mh-clear-yes","mh-clear-no"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("money-history")->AddEventListener("windowclose",this);
}

void Ui::save_money_history() {
    auto& h=money_history_;
    if(!h.unsaved || h.account.empty())return;
    auto out=nlohmann::json::array();
    for(const auto& e:h.entries)out.push_back({{"time",e.time},{"id",session::inventory_uuid(e.id)},{"other",session::inventory_uuid(e.other)},{"group",e.group},
        {"name",e.name},{"type",e.type},{"item",e.item},{"amount",e.amount},{"balance",e.balance}});
    UserPrefs::SaveForAccount(h.account,money_key,out);
    h.unsaved=false;h.saved=std::chrono::steady_clock::now();
}

void Ui::render_money_history() {
    auto& h=money_history_;
    if(!document_ || !h.open)return;
    h.stale=false;h.rendered=std::chrono::steady_clock::now();
    std::int64_t in=0,out=0;std::string rows;
    for(auto i=h.entries.size();i-->0;) {
        const auto& e=h.entries[i];
        (e.amount>0 ? in : out)+=std::abs(std::int64_t(e.amount));
        const bool system=e.other==session::Uuid{};
        const auto name=system ? std::string("Second Life") : e.name.empty() ? std::string("Loading\xE2\x80\xA6") : e.group ? e.name : listed_name(e.other,e.name);
        const auto what=encode(readable(purpose(e.type,e.item)));
        rows+="<div class=\"mh-row\"><span class=\"mh-time\">"+when(e.time)+"</span><span class=\"mh-who"+(system ? std::string() : " mh-link\" data-index=\""+std::to_string(i))+"\">"+encode(name)+
            "</span><span class=\"mh-what\" title=\""+what+"\">"+what+"</span><span class=\"mh-amount "+(e.amount>0 ? "mh-in\">+" : "mh-out\">-")+lindens(std::abs(std::int64_t(e.amount)))+
            "</span><span class=\"mh-balance\">"+lindens(e.balance)+"</span></div>";
    }
    auto* list=kept_element("mh-list");const auto scroll=list->GetScrollTop();
    list->SetInnerRML(rows);list->SetScrollTop(scroll);
    const bool any=!h.entries.empty();
    if(!any)h.confirming=false;
    kept_element("mh-empty")->SetClass("gone",any);
    text("mh-total-in","+"+lindens(in));text("mh-total-out","-"+lindens(out));
    auto* clear=kept_element("mh-clear");
    if(any)clear->RemoveAttribute("disabled");else clear->SetAttribute("disabled","");
    clear->SetClass("gone",h.confirming);
    for(const char* id:{"mh-clear-yes","mh-clear-no"})kept_element(id)->SetClass("gone",!h.confirming);
}

void Ui::open_money_history() {
    auto& h=money_history_;
    h.open=true;h.confirming=false;
    auto* window=static_cast<UiWindow*>(kept_element("money-history"));
    window->SetOpen(true);window->Activate();
    render_money_history();
}

// The Dev action: rows to look at without a login.
void Ui::test_money_history() {
    auto& h=money_history_;
    if(h.account.empty()) {
        const auto now=unix_now();session::Uuid person{};person[0]=1;
        h.entries={{now-90000,{},person,false,"Sample Resident",5001,"Thanks for the show",500,2500},{now-7200,{},{},false,"",1101,"",-10,2490},
            {now-3600,{},person,true,"Sample Group",1004,"",-250,2240},{now-60,{},person,false,"A Resident With Rather A Long Name",5000,"A boxed item with a name too long to fit in its column",-1240,1000}};
    }
    open_money_history();
}

void Ui::update_money_history() {
    auto& h=money_history_;
    const auto now=std::chrono::steady_clock::now();
    const auto& account=teleport_history_.account; // whose session it is, found just before
    if(account!=h.account) {
        save_money_history();
        h.account=account;h.entries.clear();h.unsaved=h.confirming=false;
        if(!account.empty())for(const auto& saved:UserPrefs::GetForAccount(account,money_key,nlohmann::json::array())) {
            try {
                MoneyHistoryState::Entry e;
                e.time=saved.at("time").get<std::int64_t>();e.id=session::parse_uuid(saved.at("id").get<std::string>()).value_or(session::Uuid{});
                e.other=session::parse_uuid(saved.at("other").get<std::string>()).value_or(session::Uuid{});e.group=saved.at("group").get<bool>();
                e.name=saved.at("name").get<std::string>();e.type=saved.at("type").get<std::uint32_t>();e.item=saved.at("item").get<std::string>();
                e.amount=saved.at("amount").get<std::int32_t>();e.balance=saved.at("balance").get<std::int32_t>();
                h.entries.push_back(std::move(e));
            } catch(const nlohmann::json::exception&) {}
        }
        render_money_history();
    }
    if(account.empty() || !session_)return;
    for(auto& t:session_->poll_money_transactions()) {
        // The simulator can report one transaction twice.
        if(t.id!=session::Uuid{} && std::any_of(h.entries.rbegin(),h.entries.rend(),[&](const auto& e){return e.id==t.id;}))continue;
        h.entries.push_back({unix_now(),t.id,t.other,t.group,{},t.type,std::move(t.item),t.paid ? -t.amount : t.amount,t.balance});
        if(h.entries.size()>money_limit)h.entries.erase(h.entries.begin());
        h.unsaved=h.stale=true;h.names_due={};
    }
    // Names come from the name service a moment later; they are kept with the entry.
    if(now>=h.names_due) {
        h.names_due=now+std::chrono::seconds(1);
        const auto names=session_->avatar_names();unsigned asked=0;
        for(auto e=h.entries.rbegin();e!=h.entries.rend() && asked<50;++e) {
            if(!e->name.empty() || e->other==session::Uuid{})continue;
            ++asked;
            if(e->group){if(auto name=session_->group_name(e->other))e->name=*name;}
            else if(names)if(auto name=names->get(e->other))e->name=name->display.empty() ? name->username : name->display;
            if(!e->name.empty())h.unsaved=h.stale=true;
        }
    }
    if(h.unsaved && now-h.saved>=std::chrono::seconds(5))save_money_history();
    if(h.stale && now-h.rendered>=std::chrono::milliseconds(500))render_money_history();
}

bool Ui::money_history_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();const auto type=event.GetType();
    auto& h=money_history_;
    if(id=="money-history") {if(type=="windowclose")h.open=h.confirming=false;return type=="windowclose";}
    if(id=="menu-money-history") {if(type=="click"){kept_element("menu-me-popup")->SetClass("gone",true);sync_top_menus();open_money_history();}return true;}
    if(!id.starts_with("mh-"))return false;
    if(type!="click")return true;
    if(id=="mh-list") {
        const auto* target=event.GetTargetElement();
        const auto index=target && target->IsClassSet("mh-link") ? target->GetAttribute<int>("data-index",-1) : -1;
        if(index<0 || std::size_t(index)>=h.entries.size())return true;
        const auto other=h.entries[std::size_t(index)].other;const auto name=h.entries[std::size_t(index)].name;
        if(h.entries[std::size_t(index)].group)open_group_profile(other,name);else open_profile(other,name);
        return true;
    }
    if(id=="mh-clear" && h.entries.empty())return true;
    h.confirming=id=="mh-clear";
    if(id=="mh-clear-yes"){h.entries.clear();h.unsaved=true;save_money_history();}
    render_money_history();
    return true;
}
}
