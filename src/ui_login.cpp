// The login screen (ui/login.rml): the saved accounts as cards, each with its profile picture and the last frame of its
// last visit; where to appear; the grid's status; and the transit view, which fills the window with that last frame
// while a login or a logout is under way and dissolves into the world on arrival. Passwords stay with LoginMemory.
#include "ui.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <shellapi.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <utility>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
// Accounts whose pictures are loaded; the rest show the fallback picture and no frame.
constexpr std::size_t pictured_accounts=12;
constexpr auto fallback_avatar="dm/avatar-fallback.png";
std::string avatar_picture(std::size_t index) {return "login-avatar-"+std::to_string(index)+".png";}
std::string preview_picture(std::size_t index) {return "login-preview-"+std::to_string(index)+".png";}
bool same_account(std::string_view a,std::string_view b) {return login_account_key(a)==login_account_key(b);}
std::int64_t unix_now() {return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();}
void without_resident(std::string& name) {if (name.size()>9 && _stricmp(name.c_str()+name.size()-9," resident")==0) name.resize(name.size()-9);}
// An account as people write it: "first.last" and "first last" as "First Last", "resident" left off.
std::string written_name(std::string_view account)
{
    std::string name; bool start=true;
    for (unsigned char c : account) {
        if (c=='.' || c==' ' || c=='\t') { if (!name.empty() && name.back()!=' ') name+=' '; start=true; continue; }
        name+=start ? char(std::toupper(c)) : char(c); start=false;
    }
    while (!name.empty() && name.back()==' ') name.pop_back();
    without_resident(name);
    return name;
}
// The checkbox reports every set of its attribute as a change by the person, which would forget or remember the account
// and rebuild the cards: the form's guard (Ui::setting_login_fields_) is held while it is set from here.
void show_remembered(Rml::Element* checkbox,bool remembered,bool& setting)
{
    if (checkbox->HasAttribute("checked")==remembered) return;
    const bool before=std::exchange(setting,true);
    if (remembered) checkbox->SetAttribute("checked",""); else checkbox->RemoveAttribute("checked");
    setting=before;
}
Rml::Element* child(Rml::ElementDocument* document,Rml::Element* parent,const char* tag,const char* classes,const std::string& text={})
{
    auto element=document->CreateElement(tag);
    if (classes[0]) element->SetClassNames(classes);
    if (!text.empty()) element->AppendChild(document->CreateTextNode(text));
    return parent->AppendChild(std::move(element));
}
}

const Ui::LoginAccount* Ui::login_account(std::string_view account) const
{
    const auto found=std::find_if(login_accounts_.begin(),login_accounts_.end(),[&](const auto& entry) { return same_account(entry.account,account); });
    return found==login_accounts_.end() ? nullptr : &*found;
}

// A saved login is what puts an account on the login screen, so only those get a card.
bool Ui::login_remembered() const { return login_memory_.enabled() && !session_account_.empty() && !login_sample_; }

// The saved accounts with their cards, the most recently seen first, and their pictures while the page can show them.
void Ui::load_login_accounts()
{
    const auto& cards=login_sample_ ? login_sample_cards_ : login_cards_;
    const auto names=login_sample_ ? cards.accounts() : login_memory_.accounts();
    for (std::size_t i=0;i<pictured_accounts;++i) { renderer_.remove_avatar_image(avatar_picture(i)); renderer_.remove_avatar_image(preview_picture(i)); }
    login_accounts_.clear();
    for (const auto& name : names) login_accounts_.push_back({name,cards.load(name)});
    std::stable_sort(login_accounts_.begin(),login_accounts_.end(),[](const auto& a,const auto& b) { return a.card.seen>b.card.seen; });
    const bool pictures=session_ && session_state_!=session::State::online;
    login_pictures_cleared_=!pictures;
    for (std::size_t i=0;pictures && i<login_accounts_.size() && i<pictured_accounts;++i) {
        auto& account=login_accounts_[i];
        if (account.card.avatar) if (auto image=cards.avatar(account.account)) { renderer_.set_avatar_image(avatar_picture(i),std::move(image)); account.avatar=avatar_picture(i); }
        if (account.card.preview) if (auto image=cards.preview(account.account)) { renderer_.set_avatar_image(preview_picture(i),std::move(image)); account.preview=preview_picture(i); }
    }
    if (!login_selected_.empty() && !login_account(login_selected_)) login_selected_.clear();
}

// Pictures are only needed while the page shows; they come back from disk when it does.
void Ui::clear_login_pictures()
{
    for (std::size_t i=0;i<pictured_accounts;++i) { renderer_.remove_avatar_image(avatar_picture(i)); renderer_.remove_avatar_image(preview_picture(i)); }
    for (auto& account : login_accounts_) { account.avatar.clear(); account.preview.clear(); }
    login_pictures_cleared_=true;
}

void Ui::refresh_login_accounts()
{
    load_login_accounts();
    render_login_accounts();
}

void Ui::render_login_accounts()
{
    auto* list=kept_element("login-accounts");
    list->SetInnerRML("");
    for (const auto& account : login_accounts_) {
        auto card=document_->CreateElement("button");
        card->SetClassNames("account");
        card->SetAttribute("data-account",account.account);
        if (!account.preview.empty()) child(document_,card.get(),"img","account-preview")->SetAttribute("src",account.preview);
        child(document_,card.get(),"div","account-shade-x");
        child(document_,card.get(),"div","account-shade-y");
        auto* row=child(document_,card.get(),"div","account-row");
        auto* face=child(document_,row,"div","account-face");
        child(document_,face,"div","account-ring");
        child(document_,child(document_,face,"div","account-clip"),"img","account-avatar")->SetAttribute("src",account.avatar.empty() ? std::string(fallback_avatar) : account.avatar);
        auto* text=child(document_,row,"div","account-text");
        child(document_,text,"div","account-name",account.card.name.empty() ? written_name(account.account) : account.card.name);
        child(document_,text,"div","account-place");
        auto* forget=child(document_,row,"button","account-forget");
        forget->SetAttribute("title","Forget this account");
        child(document_,forget,"img","")->SetAttribute("src","inventory-icons/x.png");
        child(document_,forget,"span","","Forget?");
        forget->AddEventListener("click",this);
        card->AddEventListener("click",this);
        list->AppendChild(std::move(card));
    }
    sync_login_accounts();
}

// What changes without rebuilding the cards, so the selected one opens and the last one closes in a transition.
void Ui::sync_login_accounts()
{
    auto* list=kept_element("login-accounts");
    const auto now=unix_now();
    for (int i=0;i<list->GetNumChildren();++i) {
        auto* card=list->GetChild(i);
        const auto name=card->GetAttribute<Rml::String>("data-account","");
        const auto* account=login_account(name);
        const bool selected=!login_adding_ && !login_selected_.empty() && same_account(name,login_selected_);
        card->SetClass("selected",selected);
        card->SetClass("no-preview",!account || account->preview.empty() || account->card.region.empty());
        Rml::ElementList found;
        card->GetElementsByClassName(found,"account-place");
        if (!found.empty()) {
            std::string place;
            if (selected && login_home_) place="Home";
            else if (account && !account->card.region.empty()) {
                place=account->card.region;
                if (const auto ago=time_ago(account->card.seen,now);!ago.empty()) place+=" \xC2\xB7 "+ago;
            }
            text(found.front(),place);
            found.front()->SetClass("none",place.empty());
        }
        found.clear();
        card->GetElementsByClassName(found,"account-forget");
        if (!found.empty()) found.front()->SetClass("armed",!login_forget_armed_.empty() && same_account(name,login_forget_armed_));
    }
    auto* entry=kept_element("login-entry");
    entry->SetClass("empty",login_accounts_.empty());
    // The name and password show for an account being added, and for a saved one whose password has to be typed again.
    entry->SetClass("adding",login_adding_ || login_retype_ || login_selected_.empty());
    entry->SetClass("start-home",login_home_ && login_place_.empty());
    kept_element("login-start-last")->SetClass("selected",!login_home_ && login_place_.empty());
    kept_element("login-start-home")->SetClass("selected",login_home_ && login_place_.empty());
    auto* place=kept_element("login-start-place");
    place->SetClass("gone",login_place_.empty()); place->SetClass("selected",!login_place_.empty());
    if (!login_place_.empty()) text(place,login_place_region_);
}

void Ui::select_login_account(const std::string& account)
{
    login_adding_=false; login_retype_=false; login_forget_armed_.clear();
    login_selected_=account;
    if (!login_sample_) {
        auto saved=login_memory_.select(account);
        if (saved) fill_login(*saved); else { fill_login(SavedLogin(account,"")); login_retype_=true; }
        show_remembered(kept_element("remember-login"),login_memory_.enabled(),setting_login_fields_);
    }
    sync_login_accounts();
    apply_session();
}

// The username and password form, for an account that has no card yet.
void Ui::set_login_adding(bool adding)
{
    login_adding_=adding; login_retype_=false; login_forget_armed_.clear();
    if (adding) {
        login_selected_.clear();
        login_memory_.fresh(true);
        fill_login(SavedLogin("",""));
        show_remembered(kept_element("remember-login"),login_memory_.enabled(),setting_login_fields_);
    }
    sync_login_accounts();
    apply_session();
    if (adding) kept_element("draft")->Focus(true);
}

void Ui::open_url(const std::string& url)
{
    using session::State;
    if (session_state_==State::online) {
        using Kind=strings::AppLink::Kind;
        const auto app=strings::parse_app_link(url);
        if (app && app->kind==Kind::agent && app->id!=session::Uuid{}) open_profile(app->id,{});
        else if (app && app->kind==Kind::group) open_group_profile(app->id,{});
        else if (app && (app->kind==Kind::location || app->kind==Kind::object) && !app->location.empty()) open_place_info(app->location);
        else if (session::parse_slurl(url)) open_place_info(url);
        return;
    }
    if (session_state_!=State::offline && session_state_!=State::failed) return;
    const auto app=strings::parse_app_link(url);
    const auto place=session::parse_slurl(app && !app->location.empty() ? app->location : url);
    if (!place || place->region.empty()) return;
    const auto rounded=[](float v){return std::to_string(int(std::lround(v)));};
    login_place_="uri:"+place->region+"&"+rounded(place->position[0])+"&"+rounded(place->position[1])+"&"+rounded(place->position[2]);
    login_place_region_=place->region;
    sync_login_accounts();
}

void Ui::set_login_home(bool home)
{
    const bool had_place=!login_place_.empty();
    login_place_.clear(); login_place_region_.clear();
    if (home==login_home_) { if (had_place) sync_login_accounts(); return; }
    login_home_=home;
    UserPrefs::Save("login.start",std::string(home ? "home" : "last"));
    sync_login_accounts();
}

// The saved password and the card with its pictures both go.
void Ui::forget_login_account(const std::string& account)
{
    login_forget_armed_.clear();
    if (login_sample_) { sync_login_accounts(); return; }
    const bool was_selected=login_selected_.empty() || same_account(account,login_selected_);
    login_memory_.select(account);
    login_memory_.set_enabled(false);
    login_cards_.remove(account);
    load_login_accounts();
    render_login_accounts();
    if (!was_selected) {
        // Forgetting another account leaves the selected one as it was.
        if (auto saved=login_memory_.select(login_selected_)) fill_login(*saved);
        apply_session();
    } else if (!login_accounts_.empty()) select_login_account(login_accounts_.front().account);
    else {
        login_selected_.clear(); login_adding_=false; login_retype_=false;
        login_memory_.fresh(false);
        fill_login(SavedLogin("",""));
        show_remembered(kept_element("remember-login"),false,setting_login_fields_);
        sync_login_accounts();
        apply_session();
        focus_login();
    }
}

// Where the keyboard starts on the entry form: the name or password when they show, else the button.
void Ui::focus_login()
{
    if (!document_ || hud_visible() || preparing_) return;
    auto* entry=kept_element("login-entry");
    if (entry->IsClassSet("gone") || kept_element("login-page")->IsClassSet("transit")) return;
    if (entry->IsClassSet("adding") || entry->IsClassSet("empty")) {
        const bool named=!static_cast<Rml::ElementFormControlInput*>(kept_element("draft"))->GetValue().empty();
        kept_element(named ? "password" : "draft")->Focus(true);
    } else kept_element("login-submit")->Focus(keyboard_navigating_);
}

// Enter logs in from the name, the password, a card, the button, or with nothing focused at all.
bool Ui::login_enter_submits() const
{
    auto* focus=context_->GetFocusElement();
    if (!focus || focus==document_ || focus==kept_element("draft") || focus==kept_element("password") || focus==kept_element("login-submit")) return true;
    return focus->IsClassSet("account");
}

// The page's own state: shown, in transit, or dissolving into the world it just reached.
void Ui::apply_login_page()
{
    using session::State;
    auto* page=kept_element("login-page");
    const auto now=Clock::now();
    const bool shown=!preparing_ && !hud_visible();
    // Arrival: the page stays a moment longer and fades over the world.
    if (login_page_shown_ && !shown && !preparing_ && session_ && session_state_==State::online && !kept_element("reduce-motion")->HasAttribute("checked"))
        login_leave_until_=now+std::chrono::milliseconds(1300);
    // (The dev preview of that fade runs on the page itself, and ends the transit preview it started from.)
    if (login_leave_until_!=Clock::time_point{} && ((shown && !login_transit_preview_) || preparing_ || now>=login_leave_until_)) { login_leave_until_={}; login_transit_preview_=false; }
    const bool waiting=session_state_==State::authenticating || session_state_==State::connecting || session_state_==State::logging_out || login_transit_preview_;
    const bool leaving=login_leave_until_!=Clock::time_point{};
    const bool live=shown || leaving;
    // Back from the world: the cards changed there (a new picture, a new last place), and their pictures were let go.
    if (shown && login_pictures_cleared_) refresh_login_accounts();
    if (shown && !login_page_shown_) { page->SetClass("intro",!waiting); page->SetClass("intro-settling",!waiting); login_intro_settle_until_=waiting ? Clock::time_point{} : now+std::chrono::milliseconds(750); grid_next_fetch_={}; }
    if (!live) { page->SetClass("intro",false); page->SetClass("intro-settling",false); login_intro_settle_until_={}; }
    if (login_page_live_ && !live) clear_login_pictures();
    page->SetClass("gone",!live);
    page->SetClass("leaving",leaving);
    page->SetClass("transit",waiting || leaving);
    page->SetClass("entering",session_state_==State::authenticating || session_state_==State::connecting || login_transit_preview_);
    page->SetClass("departing",session_state_==State::logging_out);
    login_page_shown_=shown; login_page_live_=live;
    if (live) render_login_transit();
}

// Who is in transit and where to: the caption bottom left, over the account's last frame when it leads there.
void Ui::render_login_transit()
{
    using session::State;
    const auto& name=login_transit_account_.empty() ? login_selected_ : login_transit_account_;
    const auto* account=login_account(name);
    const bool departing=session_state_==State::logging_out;
    const bool home=login_transit_home_ && !departing;
    text("login-wait-name",account && !account->card.name.empty() ? account->card.name : written_name(name));
    auto* avatar=kept_element("login-wait-avatar");
    const std::string picture=account && !account->avatar.empty() ? account->avatar : std::string(fallback_avatar);
    if (avatar->GetAttribute<Rml::String>("src","")!=picture) avatar->SetAttribute("src",picture);
    // The region the simulator names once it has, which may not be the one that was asked for.
    std::string place=session_state_==State::connecting || session_state_==State::online ? (place_hidden() ? std::string() : region_name_) : std::string();
    if (place.empty()) place=!login_transit_place_.empty() && !departing ? login_transit_place_ : home ? "Home" : account ? account->card.region : std::string();
    auto* place_element=kept_element("login-wait-place");
    text(place_element,place); place_element->SetClass("none",place.empty());
    text("login-wait-state",departing ? "Logging out" : session_state_==State::connecting || session_state_==State::online ? "Connecting" : "Signing in");
    const bool pictured=account && !account->preview.empty() && !home && (login_transit_place_.empty() || departing);
    auto* image=kept_element("login-transit-image");
    if (pictured && image->GetAttribute<Rml::String>("src","")!=account->preview) image->SetAttribute("src",account->preview);
    // Kept while the view fades out, so the picture does not vanish under it.
    if (pictured || !kept_element("login-page")->IsClassSet("transit")) kept_element("login-transit")->SetClass("pictured",pictured);
}

void Ui::render_grid_status()
{
    auto* grid=kept_element("login-grid");
    grid->SetClass("unloaded",!grid_status_);
    if (!grid_status_) return;
    using Level=GridStatus::Level;
    grid->SetClass("warn",grid_status_->level==Level::minor || grid_status_->level==Level::maintenance);
    grid->SetClass("bad",grid_status_->level==Level::major);
    text("grid-summary",grid_status_->description);
    text("grid-online",grid_status_->online ? strings::format_integer_with_commas(*grid_status_->online)+" online" : std::string());
    auto* items=kept_element("grid-items");
    items->SetInnerRML("");
    items->SetClass("none",grid_status_->items.empty());
    for (const auto& item : grid_status_->items) {
        auto row=document_->CreateElement("button");
        row->SetClassNames(item.maintenance ? "grid-item flat" : "grid-item flat incident");
        if (item.link.empty()) row->SetAttribute("disabled",""); else row->SetAttribute("data-link",item.link);
        if (!item.when.empty()) child(document_,row.get(),"div","grid-item-when",item.when);
        child(document_,row.get(),"div","grid-item-title",item.title);
        row->AddEventListener("click",this);
        items->AppendChild(std::move(row));
    }
}

void Ui::update_login()
{
    if (!document_) return;
    using session::State;
    const auto now=Clock::now();
    // A parting frame that never came (a minimised window draws none): leave without the picture.
    if (parting_!=Parting::none && now-parting_since_>std::chrono::milliseconds(1500)) parting_frame({},0,0);
    if (login_leave_until_!=Clock::time_point{} && now>=login_leave_until_) apply_session();
    if (login_intro_settle_until_!=Clock::time_point{} && now>=login_intro_settle_until_) { login_intro_settle_until_={}; kept_element("login-page")->SetClass("intro-settling",false); }
    if (!login_forget_armed_.empty() && now>=login_forget_until_) { login_forget_armed_.clear(); sync_login_accounts(); }
    if (grid_feed_) {
        if (login_page_shown_ && now>=grid_next_fetch_) { grid_feed_->request(); grid_next_fetch_=now+std::chrono::minutes(5); }
        if (auto status=grid_feed_->take()) { grid_status_=std::move(*status); render_grid_status(); }
    }
    // The place from a SLURL is for one login.
    if (session_state_==State::online && !login_place_.empty()) { login_place_.clear(); login_place_region_.clear(); sync_login_accounts(); }
    if (login_page_shown_ && session_state_==State::connecting && region_name_!=login_transit_region_) { login_transit_region_=region_name_; render_login_transit(); }
    // The account's profile picture, kept for its card: asked for once it is known, and only when it has changed.
    if (session_ && session_state_==State::online && !login_portrait_saved_ && assets_ && login_remembered()) {
        const auto self=session_->agent_id();
        const auto detail=friend_details_.find(self);
        if (self!=session::Uuid{} && detail!=friend_details_.end() && detail->second.profile_received) {
            const auto id=detail->second.profile_image;
            auto card=login_cards_.load(session_account_);
            if (id==session::Uuid{} || (card.avatar && card.profile_image==session::inventory_uuid(id))) login_portrait_saved_=true;
            else {
                if (!login_portrait_) login_portrait_=assets_.request_texture(id,{15,256,texture::Sampling::srgb_mips});
                const auto image=login_portrait_.snapshot();
                if (image.state==texture::State::ready && image.image) {
                    if (login_cards_.save_avatar(session_account_,*image.image)) { card.account=session_account_; card.profile_image=session::inventory_uuid(id); login_cards_.save(card); }
                    login_portrait_saved_=true; login_portrait_={};
                } else if (image.state!=texture::State::pending) { login_portrait_saved_=true; login_portrait_={}; }
            }
        }
    }
}

// Online: the account is remembered by now if it is going to be, so its card can take the name the grid gave.
void Ui::login_arrived()
{
    login_adding_=false; login_retype_=false; login_portrait_saved_=false; login_portrait_={}; login_transit_preview_=false;
    login_selected_=session_account_;
    if (!login_remembered() || !session_) return;
    auto card=login_cards_.load(session_account_);
    auto name=session_->agent_name();
    without_resident(name);
    if (name.empty() || (card.name==name && card.account==session_account_)) return;
    card.account=session_account_; card.name=name;
    login_cards_.save(card);
}

// Back on the entry form, after a login that did not get in or a visit that ended. A login empties the password, so
// the selected card's saved one fills the hidden fields again; one the grid has just turned down is typed again instead.
void Ui::login_returned(bool rejected)
{
    login_transit_preview_=false;
    if (login_sample_) return;
    if (rejected) login_retype_=true;
    else if (!login_adding_ && !login_retype_ && !login_selected_.empty()) {
        if (auto saved=login_memory_.select(login_selected_)) fill_login(*saved); else login_retype_=true;
        show_remembered(kept_element("remember-login"),login_memory_.enabled(),setting_login_fields_);
    }
    sync_login_accounts();
}

bool Ui::request_logout()
{
    if (!session_ || session_state_!=session::State::online) return false;
    if (parting_!=Parting::none) return true;
    if (!login_remembered()) { session_->logout(); session_state_=session::State::logging_out; apply_session(); return true; }
    parting_=Parting::logout; parting_since_=Clock::now();
    return true;
}

bool Ui::request_close()
{
    if (!session_ || session_state_!=session::State::online || !login_remembered()) return false;
    if (parting_==Parting::none) parting_since_=Clock::now();
    parting_=Parting::close;
    return true;
}

// The last frame of the visit, drawn without the interface (empty when there was none to draw): kept with where the
// account stood, for its card. Then the logout or the close that asked for it goes ahead.
void Ui::parting_frame(std::span<const std::uint8_t> rgba,unsigned width,unsigned height)
{
    const auto kind=std::exchange(parting_,Parting::none);
    if (kind==Parting::none) return;
    if (login_remembered() && session_ && !region_name_.empty()) {
        auto card=login_cards_.load(session_account_);
        card.account=session_account_; card.region=region_name_; card.parcel=session_->parcel_name(); card.seen=unix_now();
        // A place an object hides is not written down (RLV): the card outlives the restriction.
        if (place_hidden()) { card.region.clear(); card.parcel.clear(); card.x=card.y=card.z=0; }
        else if (region_position_) { card.x=int(std::lround((*region_position_)[0])); card.y=int(std::lround((*region_position_)[1])); card.z=int(std::lround((*region_position_)[2])); }
        if (login_cards_.save(card) && !rgba.empty()) login_cards_.save_preview(session_account_,rgba,width,height);
    }
    if (kind==Parting::close) { close_ready_=true; return; }
    if (!session_ || session_state_!=session::State::online) return;
    // The transit view shows the frame just kept, so the world seems to hold still while the account logs out.
    login_transit_account_=session_account_; login_transit_home_=false;
    session_->logout(); session_state_=session::State::logging_out;
    refresh_login_accounts();
    apply_session();
}

bool Ui::login_event(Rml::Event& event)
{
    if (event.GetType()!="click") return false;
    auto* current=event.GetCurrentElement();
    if (!current) return false;
    const auto& id=current->GetId();
    if (current->IsClassSet("account-forget")) {
        event.StopPropagation();
        auto* card=current->GetParentNode();
        while (card && !card->IsClassSet("account")) card=card->GetParentNode();
        if (!card) return true;
        const auto account=card->GetAttribute<Rml::String>("data-account","");
        if (!login_forget_armed_.empty() && same_account(account,login_forget_armed_)) forget_login_account(account);
        else { login_forget_armed_=account; login_forget_until_=Clock::now()+std::chrono::seconds(4); sync_login_accounts(); }
        return true;
    }
    if (current->IsClassSet("account")) {
        const auto account=current->GetAttribute<Rml::String>("data-account","");
        if (login_adding_ || !same_account(account,login_selected_)) { if (click_sound_) click_sound_(); select_login_account(account); focus_login(); }
        return true;
    }
    if (current->IsClassSet("grid-item")) {
        // Only the status site's own pages (parse_grid_status).
        const auto link=current->GetAttribute<Rml::String>("data-link","");
        if (link.starts_with("https://")) { const std::wstring wide(link.begin(),link.end()); ShellExecuteW(window_,L"open",wide.c_str(),nullptr,nullptr,SW_SHOWNORMAL); }
        return true;
    }
    if (id=="login-add") { set_login_adding(true); return true; }
    if (id=="login-start-last" || id=="login-start-home") { set_login_home(id=="login-start-home"); return true; }
    if (id=="login-start-place") return true;
    if (login_sample_ && id=="login-submit") { set_login_transit_preview(true); return true; }
    if (login_transit_preview_ && id=="login-cancel") { set_login_transit_preview(false); return true; }
    return false;
}

// Dev (agent control's dev_run): the page with the cards kept under accounts-sample instead of the saved logins
// (tools/login_sample_cards.py makes some), and the transit view without a login, so both can be looked at offline.
void Ui::set_login_sample(bool sample)
{
    if (sample==login_sample_) return;
    login_sample_=sample; login_transit_preview_=false; login_adding_=false; login_retype_=false; login_selected_.clear();
    if (sample) login_sample_cards_=LoginCards(UserPrefs::DefaultPath().parent_path()/"accounts-sample");
    load_login_accounts();
    if (!login_accounts_.empty()) login_selected_=login_accounts_.front().account;
    render_login_accounts();
    apply_session();
}

void Ui::set_login_transit_preview(bool preview)
{
    login_transit_preview_=preview;
    login_transit_account_=login_selected_; login_transit_home_=login_home_;
    apply_session();
}

}
