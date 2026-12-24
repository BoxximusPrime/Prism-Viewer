// About Land (World menu, or the info button on the location bar): the agent's parcel, one page per tab, filled from
// ParcelProperties and the requests made when it opens (session::Session::AboutLand). What the agent may change (as the
// previous viewer decides it: owner, group powers, estate rights) is enabled; a change sends the whole parcel back
// (ParcelPropertiesUpdate) and shows as sent until the simulator answers. The location bar also shows what the parcel
// turns off.
#include "ui.h"
#include "rlv_parts.h"
#include "ui_elements.h"
#include "environment.h"
#include "inventory.h"
#include "notecard_text.h"
#include "task_inventory.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include <algorithm>
#include <cmath>
#include <ctime>
#include <charconv>
#include <cstdlib>
#include <format>
#include <tuple>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
std::string grouped(std::int64_t value) {
    auto digits=std::to_string(value<0?-value:value);
    for(auto at=std::ptrdiff_t(digits.size())-3;at>0;at-=3)digits.insert(std::size_t(at),",");
    return value<0?"-"+digits:digits;
}
std::string local_date(std::int64_t unix,bool time=false) {
    if(unix<=0)return "\xE2\x80\x94";
    const std::time_t t=unix;std::tm tm{};
    if(localtime_s(&tm,&t))return "\xE2\x80\x94";
    char buffer[64];std::strftime(buffer,sizeof buffer,time?"%a %b %d %Y %H:%M":"%a %b %d %Y",&tm);
    return buffer;
}
std::string rating(std::uint8_t access) {return access==13?"General":access==21?"Moderate":access==42?"Adult":"\xE2\x80\x94";}
// Group powers About Land checks (roles_constants.h in the reference viewer).
constexpr std::uint64_t gp_deed=1ull<<12,gp_release=1ull<<13,gp_divide_join=1ull<<15,gp_edit_land=1ull<<23,gp_set_sale=1ull<<14,gp_find_places=1ull<<17,gp_identity=1ull<<18,gp_landing=1ull<<19,
    gp_media=1ull<<20,gp_options=1ull<<22,gp_manage_allowed=1ull<<29,gp_manage_banned=1ull<<30,gp_return_group_set=1ull<<33,gp_return_non_group=1ull<<34,
    gp_environment=1ull<<46,gp_return_group_owned=1ull<<48;
constexpr std::uint32_t region_block_parcel_search=1u<<29;
constexpr std::size_t max_access_list=300,max_experience_list=24;
bool checked(Rml::Element* element) {return element && element->HasAttribute("checked");}
std::string control_value(Rml::Element* element) {return static_cast<Rml::ElementFormControl*>(element)->GetValue();}
std::optional<std::int64_t> whole_number(std::string text) {
    while(!text.empty() && text.back()==' ')text.pop_back();while(!text.empty() && text.front()==' ')text.erase(text.begin());
    std::int64_t value=0;const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    if(error!=std::errc{} || end!=text.data()+text.size())return std::nullopt;
    return value;
}
std::string trimmed(std::string text) {
    while(!text.empty() && (text.back()==' ' || text.back()=='\n' || text.back()=='\r' || text.back()=='\t'))text.pop_back();
    std::size_t first=0;while(first<text.size() && (text[first]==' ' || text[first]=='\t'))++first;
    return text.substr(first);
}
const char* const text_controls[]{"pl-name","pl-description","pl-autoreturn","pl-media-url","pl-media-description","pl-media-width","pl-media-height",
    "pl-music-url","pl-pass-price","pl-pass-hours"};
const char* const change_controls[]{"pl-deed-allow","pl-deed-contribute","pl-fly","pl-build","pl-build-group","pl-entry","pl-entry-group","pl-scripts",
    "pl-scripts-group","pl-safe","pl-no-push","pl-see-avatars","pl-show-search","pl-category","pl-moderate","pl-routing","pl-media-type","pl-media-scale",
    "pl-media-loop","pl-sound-local","pl-avatar-sounds","pl-avatar-sounds-group","pl-voice","pl-voice-local","pl-moap-local","pl-public","pl-age",
    "pl-payment","pl-group-access","pl-passes","pl-pass-to","pl-env-region","pl-env-length","pl-env-offset"};
const char* const click_controls[]{"pl-group-set","pl-deed","pl-sell","pl-sale-cancel","pl-sell-buyer-set","pl-sell-buyer-clear","pl-sell-confirm",
    "pl-sell-close","pl-buy","pl-buy-group","pl-buy-pass","pl-abandon","pl-reclaim","pl-show-owner","pl-show-group","pl-show-other","pl-return-owner","pl-return-group","pl-return-other",
    "pl-owners-refresh","pl-owners-return","pl-snapshot","pl-landing-set","pl-landing-clear","pl-media-url-set","pl-media-texture","pl-allowed-add",
    "pl-allowed-remove","pl-banned-add","pl-banned-remove","pl-experience-allow-add","pl-experience-allow-remove","pl-experience-block-add",
    "pl-experience-block-remove","pl-env-choose","pl-env-apply","pl-env-reset","pl-owner","pl-group","pl-estate-owner","pl-owners","pl-allowed",
    "pl-banned","pl-experiences-allowed","pl-experiences-blocked","pl-picker-results","pl-script-info"};
}

void Ui::bind_parcel_info(Rml::ElementDocument* document) {
    for(const char* id:{"menu-about-land","location-info"})document->GetElementById(id)->AddEventListener("click",this);
    auto* window=document->GetElementById("parcel-info");
    window->AddEventListener("windowclose",this);
    document->GetElementById("parcel-scripts")->AddEventListener("windowclose",this);document->GetElementById("ps-refresh")->AddEventListener("click",this);
    parcel_scripts_.shown.reset();
    Rml::ElementList tabs;window->GetElementsByClassName(tabs,"pl-tab");
    for(auto* tab:tabs)tab->AddEventListener("click",this);
    for(const char* id:text_controls)for(const char* event:{"blur","keydown"})document->GetElementById(id)->AddEventListener(event,this);
    // Ahead of the fields themselves, so a read-only one never sees the keys that would change it.
    for(const char* event:{"keydown","textinput"})document->GetElementById("pl-pages")->AddEventListener(event,this,true);
    for(const char* id:change_controls)document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:click_controls)document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("pl-picker-search")->AddEventListener("keydown",this);
    for(const char* id:{"land-menu-about","land-menu-go","land-menu-build","land-menu-terrain"})document->GetElementById(id)->AddEventListener("click",this);
    land_menu_point_.reset();land_menu_press_.reset();
    parcel_info_.flags_shown.reset();parcel_info_.revision.reset();
    parcel_info_.snapshot.set=parcel_info_.media.set=false;
    parcel_info_.draft.reset();parcel_info_.draft_base=nullptr;parcel_info_.pick=ParcelInfoState::Pick::none;parcel_info_.selling=false;
}

void Ui::select_parcel_info_page(const std::string& page) {
    auto& p=parcel_info_;
    if(p.page!=page)close_parcel_picker();
    p.page=page;
    auto* window=kept_element("parcel-info");
    Rml::ElementList elements;window->GetElementsByClassName(elements,"pl-tab");
    for(auto* tab:elements)tab->SetClass("selected",tab->GetAttribute<Rml::String>("data-page","")==page);
    elements.clear();window->GetElementsByClassName(elements,"pl-page");
    for(auto* element:elements)element->SetClass("gone",element->GetAttribute<Rml::String>("data-page","")!=page);
}

void Ui::open_parcel_info(bool selected) {
    auto& p=parcel_info_;
    if(!land_readable(selected)){refuse_rlv("About Land");return;}
    if(p.selected && !selected && session_ && !land_menu_point_)session_->deselect_parcel();
    p.open=true;p.selected=selected;p.asked_parcel.reset();p.revision.reset();
    p.point=selected ? land_menu_point_ : std::nullopt;p.draft.reset();p.draft_base=nullptr;p.selling=false;p.environment_dirty=false;
    p.chosen_allowed.clear();p.chosen_banned.clear();p.chosen_experiences_allowed.clear();p.chosen_experiences_blocked.clear();p.chosen_owner={};
    if(session_)session_->clear_parcel_highlight();
    close_parcel_picker();
    auto* window=static_cast<UiWindow*>(kept_element("parcel-info"));
    window->SetOpen(true);window->Activate();
    select_parcel_info_page(p.page);
    update_parcel_info();
}

std::string Ui::parcel_person_name(const session::Uuid& id,bool group) {
    if(id==session::Uuid{})return "\xE2\x80\x94";
    if(group) {if(auto name=session_->group_name(id))return *name;}
    else if(auto names=session_->avatar_names()) {if(auto name=names->get(id))return listed_name(id,name->display.empty()?name->username:name->display);}
    parcel_info_.names_pending=true;return "Loading\xE2\x80\xA6";
}

void Ui::show_parcel_thumb(ParcelInfoState::Thumb& thumb,const session::Uuid& id,const char* image_id) {
    auto* image=kept_element(image_id);
    if(thumb.id!=id) {
        if(thumb.set)renderer_.remove_avatar_image(thumb.image);
        thumb=ParcelInfoState::Thumb{};thumb.id=id;image->SetClass("gone",true);
    }
    if(id==session::Uuid{} || thumb.set || !assets_)return;
    if(!thumb.texture)thumb.texture=assets_.request_texture(id,{25,256,texture::Sampling::srgb_mips});
    if(auto snapshot=thumb.texture.snapshot();snapshot.state==texture::State::ready && snapshot.image) {
        thumb.image="parcel-info-"+session::inventory_uuid(id)+".png";
        renderer_.set_avatar_image(thumb.image,snapshot.image);thumb.set=true;
        image->SetAttribute("src",thumb.image);image->SetClass("gone",false);
    }
}

// Fills every page from what the session knows. Inputs being typed in are left alone.
void Ui::render_parcel_info(const session::Session::AboutLand& land) {
    auto& p=parcel_info_;
    p.names_pending=false;p.rendering=true;
    const auto* parcel=land.parcel.get();
    const auto& region=agent_region_;
    const auto none="\xE2\x80\x94";
    const auto value=[&](const char* id,const std::string& text_value){text(id,text_value);};
    const auto input=[&](const char* id,const std::string& text_value) {
        auto* element=kept_element(id);
        if(context_->GetFocusElement()==element)return;
        if(auto* field=dynamic_cast<Rml::ElementFormControlInput*>(element))field->SetValue(text_value);
        else if(auto* area=dynamic_cast<Rml::ElementFormControlTextArea*>(element))area->SetValue(text_value);
    };
    const auto check=[&](const char* id,bool on) {
        auto* element=kept_element(id);
        if(on!=element->HasAttribute("checked")) {if(on)element->SetAttribute("checked","");else element->RemoveAttribute("checked");}
    };
    const auto select=[&](const char* id,const std::string& choice){static_cast<Rml::ElementFormControlSelect*>(kept_element(id))->SetValue(choice);};
    const auto flag=[&](std::uint32_t bit){return parcel && (parcel->flags&bit)!=0;};
    const auto counted=[&](const auto& count){return parcel?grouped(count):std::string(none);};

    // General.
    input("pl-name",parcel?parcel->name:"");input("pl-description",parcel?parcel->description:"");
    value("pl-land-type",region.product.empty()?none:region.product);value("pl-rating",rating(region.access));
    if(parcel) {
        value("pl-owner",parcel->group_owned?parcel_person_name(parcel->owner,true)+" (group)":parcel_person_name(parcel->owner,false));
        value("pl-group",parcel->group==session::Uuid{}?"None":parcel_person_name(parcel->group,true));
    } else {value("pl-owner",none);value("pl-group",none);}
    check("pl-deed-allow",flag(session::parcel_deed_to_group));check("pl-deed-contribute",flag(session::parcel_contribute_deed));
    const bool for_sale=flag(session::parcel_for_sale);
    std::string sale="Not for sale";
    if(for_sale) {
        sale=std::format("L${}",grouped(parcel->sale_price));
        if(parcel->area>0)sale+=std::format(" (L${:.2f}/m\xC2\xB2)",double(parcel->sale_price)/parcel->area);
        if(parcel->buyer!=session::Uuid{})sale+=" to "+parcel_person_name(parcel->buyer,false);
        sale+=flag(session::parcel_sell_objects)?", objects included":", objects not included";
    }
    value("pl-sale",parcel?sale:none);
    kept_element("pl-sell")->SetClass("gone",for_sale);kept_element("pl-sale-cancel")->SetClass("gone",!for_sale);
    value("pl-claimed",parcel?local_date(parcel->claim_date):none);
    value("pl-area",parcel?grouped(parcel->area)+" m\xC2\xB2":none);
    value("pl-traffic",land.dwell?grouped(std::llround(*land.dwell)):parcel?"Loading\xE2\x80\xA6":none);

    // Covenant.
    if(land.covenant) {
        value("pl-estate",land.covenant->estate.empty()?none:land.covenant->estate);
        value("pl-estate-owner",parcel_person_name(land.covenant->owner,false));
        const bool has=land.covenant->covenant!=session::Uuid{};
        // The notecard's text, or why there is none (onCovenantLoadComplete's messages).
        std::string covenant="There is no Covenant provided for this Estate.";
        if(has && land.covenant_asset) {
            const auto card=notecard::parse(*land.covenant_asset);
            covenant=card?card->text:"Problem importing estate covenant: Covenant file format error.";
        } else if(has && land.covenant_status)
            covenant=land.covenant_status==session::transfer_unknown_source?"Estate covenant notecard is missing from database.":
                     land.covenant_status==session::transfer_no_permission?"Insufficient permissions to view estate covenant.":
                     "Unable to load estate covenant at this time.";
        else if(has)covenant="Loading\xE2\x80\xA6";
        value("pl-covenant",covenant);
        value("pl-covenant-modified",has?"Last modified "+local_date(land.covenant->timestamp,true):"");
    } else {value("pl-estate",none);value("pl-estate-owner",none);value("pl-covenant","");value("pl-covenant-modified","");}
    value("pl-region",region.name.empty()?none:region.name);
    value("pl-region-type",region.product.empty()?none:region.product);value("pl-region-rating",rating(region.access));
    const auto region_flags=region.flags.value_or(0);
    value("pl-resale",!region.flags?none:region_flags&session::region_block_land_resell?"Land in this region may not be resold.":"Land in this region may be resold.");
    value("pl-subdivide",!region.flags?none:region_flags&session::region_allow_parcel_changes?"Land in this region may be joined or subdivided.":"Land in this region may not be joined or subdivided.");

    // Objects.
    value("pl-region-capacity",parcel?std::format("{} of {} ({} available)",grouped(parcel->sim_total),grouped(parcel->sim_max),grouped(parcel->sim_max-parcel->sim_total)):none);
    value("pl-parcel-capacity",parcel?counted(parcel->max_prims):none);
    value("pl-land-impact",parcel?counted(parcel->total_prims):none);
    const bool bonus=parcel && std::abs(parcel->bonus-1.f)>.001f;
    kept_element("pl-bonus-row")->SetClass("gone",!bonus);if(bonus)value("pl-bonus",std::format("{:.2f}",parcel->bonus));
    value("pl-objects-owner",parcel?counted(parcel->owner_prims):none);value("pl-objects-group",parcel?counted(parcel->group_prims):none);
    value("pl-objects-other",parcel?counted(parcel->other_prims):none);value("pl-objects-selected",parcel?counted(parcel->selected_prims):none);
    input("pl-autoreturn",parcel?std::to_string(parcel->clean_time):"0");
    std::string rows;
    if(land.owners) {
        auto owners=*land.owners;
        std::sort(owners.begin(),owners.end(),[](const auto& a,const auto& b){return a.count>b.count;});
        for(const auto& owner:owners)
            rows+=std::format("<div class=\"pl-table-row{}\" data-id=\"{}\"><span class=\"pl-col-type{}\">{}</span><span class=\"pl-col-name\">{}</span><span class=\"pl-col-count\">{}</span><span class=\"pl-col-date\">{}</span></div>",
                owner.owner==p.chosen_owner?" selected":"",session::inventory_uuid(owner.owner),owner.online?" pl-online":"",owner.group?"Group":"Person",encode(parcel_person_name(owner.owner,owner.group)),grouped(owner.count),owner.time?local_date(owner.time):"");
    }
    kept_element("pl-owners")->SetInnerRML(rows);
    value("pl-owners-title",land.owners?std::format("Object Owners ({})",land.owners->size()):parcel?"Object Owners (Loading\xE2\x80\xA6)":"Object Owners");

    // Options.
    check("pl-fly",flag(session::parcel_allow_fly));
    check("pl-build",flag(session::parcel_create_objects_flag));check("pl-build-group",flag(session::parcel_create_group_objects));
    check("pl-entry",flag(session::parcel_all_object_entry));check("pl-entry-group",flag(session::parcel_group_object_entry));
    check("pl-scripts",flag(session::parcel_allow_other_scripts));check("pl-scripts-group",flag(session::parcel_allow_group_scripts));
    check("pl-safe",parcel && !flag(session::parcel_allow_damage));check("pl-no-push",flag(session::parcel_restrict_push));
    check("pl-see-avatars",!parcel || parcel->see_avatars);
    check("pl-show-search",flag(session::parcel_show_directory));check("pl-moderate",flag(session::parcel_mature_publish));
    if(parcel)select("pl-category",std::to_string(parcel->category));
    show_parcel_thumb(p.snapshot,parcel?parcel->snapshot:session::Uuid{},"pl-snapshot-image");
    const auto& landing=parcel?parcel->landing_point:session::Vec3{};
    value("pl-landing",!parcel?none:landing==session::Vec3{}?"None":std::format("{:.0f}, {:.0f}, {:.0f}",landing[0],landing[1],landing[2]));
    if(parcel)select("pl-routing",std::to_string(std::min<int>(parcel->landing,2)));

    // Media.
    std::string media_type="none/none";
    if(parcel && !parcel->media_url.empty()) {
        const auto& type=parcel->media_type;
        media_type=type.starts_with("text/")?"text/html":type.starts_with("audio/")?"audio/*":type.starts_with("image/")?"image/*":"video/vnd.secondlife.qt.legacy";
    }
    select("pl-media-type",media_type);
    input("pl-media-url",parcel?parcel->media_url:"");input("pl-media-description",parcel?parcel->media_description:"");
    show_parcel_thumb(p.media,parcel?parcel->media_texture:session::Uuid{},"pl-media-texture-image");
    input("pl-media-width",parcel?std::to_string(parcel->media_width):"0");input("pl-media-height",parcel?std::to_string(parcel->media_height):"0");
    check("pl-media-scale",parcel && parcel->media_scale);check("pl-media-loop",parcel && parcel->media_loop);

    // Sound.
    input("pl-music-url",parcel?parcel->music:"");
    check("pl-sound-local",flag(session::parcel_sound_local));
    check("pl-avatar-sounds",!parcel || parcel->any_sounds);check("pl-avatar-sounds-group",!parcel || parcel->group_sounds);
    check("pl-voice",flag(session::parcel_allow_voice));check("pl-voice-local",parcel && !flag(session::parcel_estate_voice));
    check("pl-moap-local",parcel && parcel->obscure_moap);

    // Access.
    const bool group_access=flag(session::parcel_access_group),pass_list=flag(session::parcel_pass_list);
    check("pl-public",parcel && !flag(session::parcel_access_list));
    check("pl-age",flag(session::parcel_deny_age_unverified) || (parcel && parcel->region_deny_age));
    check("pl-payment",flag(session::parcel_deny_anonymous) || (parcel && parcel->region_deny_anonymous));
    check("pl-group-access",group_access);
    value("pl-group-access-label",parcel && parcel->group!=session::Uuid{}?"Allow group "+parcel_person_name(parcel->group,true)+" with no restrictions":"Allow parcel group with no restrictions");
    check("pl-passes",pass_list);select("pl-pass-to",pass_list && group_access?"1":"0");
    input("pl-pass-price",parcel?std::to_string(parcel->pass_price):"");
    input("pl-pass-hours",parcel?std::format("{:g}",parcel->pass_hours):"");
    const auto now=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto list=[&](const char* list_id,const char* title_id,const char* title,const auto& entries,bool people,const std::set<session::Uuid>& chosen) {
        std::string html;
        if(entries) for(const auto& entry:*entries) {
            std::string note;
            if(entry.time>0) {
                const auto left=std::max<std::int64_t>(0,entry.time-now);
                note=left>=3600?std::format("{} h",left/3600):std::format("{} min",(left+59)/60);
            }
            std::string name;
            if(people)name=parcel_person_name(entry.id,false);
            else if(auto known=session_->experience_name(entry.id))name=*known;
            else {name="Loading\xE2\x80\xA6";p.names_pending=true;}
            html+=std::format("<div class=\"pl-list-row{}\" data-id=\"{}\"><span class=\"pl-list-name\">{}</span><span class=\"pl-list-note\">{}</span></div>",
                chosen.contains(entry.id)?" selected":"",session::inventory_uuid(entry.id),encode(name),note);
        }
        kept_element(list_id)->SetInnerRML(html);
        value(title_id,entries?std::format("{} ({})",title,entries->size()):std::string(title));
    };
    list("pl-allowed","pl-allowed-title","Always Allowed",land.allowed,true,p.chosen_allowed);
    list("pl-banned","pl-banned-title","Banned",land.banned,true,p.chosen_banned);
    list("pl-experiences-allowed","pl-experiences-allowed-title","Allowed",land.experiences_allowed,false,p.chosen_experiences_allowed);
    list("pl-experiences-blocked","pl-experiences-blocked-title","Blocked",land.experiences_blocked,false,p.chosen_experiences_blocked);

    // Environment: the region's, which is also the parcel's unless it has its own.
    check("pl-env-region",!parcel || parcel->environment_version<0);
    // The agent's parcel's own day only for that parcel; the sky altitudes always the region's (section 10).
    auto environment=session_->region_environment();
    const auto region_layer=session_->region_environment(false);
    if(environment.value && environment.source=="parcel" && (!parcel || environment.value->parcel_id!=parcel->local_id))environment=region_layer;
    const auto slider=[&](const char* id,const char* readout,int number,const std::string& shown) {
        if(p.environment_dirty)return; // an Apply not yet made keeps its sliders
        input(id,std::to_string(number));text(readout,shown);
    };
    if(const auto* env=environment.value.get()) {
        value("pl-env-day",env->day.name.empty()?"Default":env->day.name);
        const int hours=int(std::lround(env->day_length/3600.0));
        int offset=int(std::lround(env->day_offset/3600.0))%24;if(offset>12)offset-=24;
        slider("pl-env-length","pl-env-length-value",hours,std::format("{} h",hours));
        slider("pl-env-offset","pl-env-offset-value",offset,std::format("{} h",offset));
        // The sky altitudes are the region's: a parcel never sets them.
        const char* skies[]{"pl-env-sky1-value","pl-env-sky2-value","pl-env-sky3-value"};
        const auto& altitudes=region_layer.value ? region_layer.value->altitudes : env->altitudes;
        for(int i=0;i<3;++i)value(skies[i],std::format("{} m",std::lround(altitudes[i])));
    } else value("pl-env-day",none);
    p.environment_revision=environment.revision;

    // What the agent may change. Buttons that can't apply to this parcel at all are left out.
    const auto rights=parcel?land_rights(*parcel):LandRights{};
    const auto enable=[&](const char* id,bool on) {
        auto* element=kept_element(id);
        if(on==!element->HasAttribute("disabled"))return;
        if(on)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");
    };
    const auto show=[&](const char* id,bool on){kept_element(id)->SetClass("gone",!on);};
    enable("pl-name",rights.identity);enable("pl-description",rights.identity);
    enable("pl-group-set",rights.group);
    enable("pl-deed-allow",rights.deed_allow);enable("pl-deed-contribute",rights.deed_allow && flag(session::parcel_deed_to_group));
    enable("pl-deed",rights.deed);
    show("pl-sell",rights.sell && !for_sale);show("pl-sale-cancel",rights.sell && for_sale);
    if(!rights.sell || for_sale)p.selling=false;
    show("pl-sell-panel",p.selling);
    show("pl-sell-buyer-clear",p.sell_buyer!=session::Uuid{});value("pl-sell-buyer",p.sell_buyer==session::Uuid{}?std::string("Anyone"):p.sell_buyer_name);
    show("pl-buy",rights.buy);show("pl-buy-group",rights.buy_group);show("pl-buy-pass",rights.buy_pass);
    show("pl-abandon",rights.release);show("pl-reclaim",rights.reclaim);
    show("pl-script-info",session_->can_show_script_info());enable("pl-script-info",parcel!=nullptr);
    const auto counts=[&](auto count){return parcel && count>0;};
    enable("pl-show-owner",rights.return_owner && counts(parcel?parcel->owner_prims:0));enable("pl-show-group",rights.return_group && counts(parcel?parcel->group_prims:0));
    enable("pl-show-other",rights.return_other && counts(parcel?parcel->other_prims:0));
    enable("pl-return-owner",rights.return_owner && counts(parcel?parcel->owner_prims:0));
    enable("pl-return-group",rights.return_group && counts(parcel?parcel->group_prims:0));
    enable("pl-return-other",rights.return_other && counts(parcel?parcel->other_prims:0));
    const bool any_return=rights.return_owner || rights.return_group || rights.return_other;
    enable("pl-autoreturn",any_return);enable("pl-owners-refresh",any_return);enable("pl-owners-return",any_return && p.chosen_owner!=session::Uuid{});
    for(const char* id:{"pl-fly","pl-build","pl-entry","pl-scripts","pl-safe","pl-see-avatars"})enable(id,rights.options);
    // A group box is on, and fixed, while its everyone box is.
    for(const auto& [everyone,group]:{std::pair{"pl-build","pl-build-group"},std::pair{"pl-entry","pl-entry-group"},std::pair{"pl-scripts","pl-scripts-group"}}) {
        if(checked(kept_element(everyone)))check(group,true);
        enable(group,rights.options && !checked(kept_element(everyone)));
    }
    enable("pl-no-push",rights.options && !(parcel && parcel->region_push));if(parcel && parcel->region_push)check("pl-no-push",true);
    enable("pl-show-search",rights.find_places);enable("pl-category",rights.find_places);
    // Moderate content: fixed off in a General region and on in an Adult one.
    enable("pl-moderate",rights.identity && region.access==21);
    if(region.access==13)check("pl-moderate",false);else if(region.access==42)check("pl-moderate",true);
    enable("pl-snapshot",rights.identity);
    enable("pl-landing-set",rights.landing);enable("pl-landing-clear",rights.landing);enable("pl-routing",rights.landing);
    for(const char* id:{"pl-media-type","pl-media-url-set","pl-media-description","pl-media-texture","pl-media-width","pl-media-height",
                        "pl-media-scale","pl-media-loop","pl-sound-local","pl-moap-local"})enable(id,rights.media);
    // Not disabled: their text can still be selected and copied.
    for(const char* id:{"pl-media-url","pl-music-url"})kept_element(id)->SetClass("read-only",!rights.media);
    const bool region_voice=region_flags&session::region_allow_voice;
    enable("pl-voice",rights.media && region_voice);enable("pl-voice-local",rights.media && region_voice && flag(session::parcel_allow_voice));
    enable("pl-avatar-sounds",rights.options);
    if(checked(kept_element("pl-avatar-sounds")))check("pl-avatar-sounds-group",true);
    enable("pl-avatar-sounds-group",rights.options && !checked(kept_element("pl-avatar-sounds")));
    // Access: the region may fix "Anyone can visit", payment info and age.
    const bool open_access=!parcel || !parcel->region_access_override || !flag(session::parcel_access_list);
    if(parcel && !parcel->region_access_override){check("pl-public",true);check("pl-group-access",false);}
    if(parcel && parcel->region_deny_anonymous)check("pl-payment",true);
    if(parcel && parcel->region_deny_age)check("pl-age",true);
    enable("pl-public",rights.manage_allowed);
    enable("pl-payment",rights.manage_allowed && open_access && !(parcel && parcel->region_deny_anonymous));
    enable("pl-age",rights.manage_allowed && open_access && !(parcel && parcel->region_deny_age));
    const bool limited=checked(kept_element("pl-payment"))!=checked(kept_element("pl-age"));
    enable("pl-group-access",rights.manage_allowed && parcel && parcel->group!=session::Uuid{} && (!open_access || limited));
    enable("pl-passes",rights.manage_allowed && !open_access);
    for(const char* id:{"pl-pass-to","pl-pass-price","pl-pass-hours"})enable(id,rights.manage_allowed && !open_access && pass_list);
    const auto count_of=[](const auto& entries){return entries?entries->size():std::size_t(0);};
    enable("pl-allowed-add",rights.manage_allowed && land.allowed && count_of(land.allowed)<max_access_list);
    enable("pl-allowed-remove",rights.manage_allowed && !p.chosen_allowed.empty());
    enable("pl-banned-add",rights.manage_banned && land.banned && count_of(land.banned)<max_access_list);
    enable("pl-banned-remove",rights.manage_banned && !p.chosen_banned.empty());
    enable("pl-experience-allow-add",rights.options && land.experiences_allowed && count_of(land.experiences_allowed)<max_experience_list);
    enable("pl-experience-allow-remove",rights.options && !p.chosen_experiences_allowed.empty());
    enable("pl-experience-block-add",rights.options && land.experiences_blocked && count_of(land.experiences_blocked)<max_experience_list);
    enable("pl-experience-block-remove",rights.options && !p.chosen_experiences_blocked.empty());
    for(const char* id:{"pl-env-region","pl-env-choose","pl-env-length","pl-env-offset"})enable(id,rights.environment);
    enable("pl-env-apply",rights.environment && p.environment_dirty);enable("pl-env-reset",rights.environment && p.environment_dirty);
    p.rendering=false;
    p.rendered=Clock::now();
}

// The location bar's icons for what the agent can't do here, and About Land while it is open.
void Ui::update_parcel_info() {
    if(!document_)return;
    auto& p=parcel_info_;
    const auto rules=session_?session_->parcel_rules():std::optional<session::ParcelRules>{};
    const auto region_flags=agent_region_.flags.value_or(0);
    // The parcel's owner may build and run scripts whatever the parcel says.
    const bool owner=rules && rules->owner;
    std::uint32_t off=0;
    if(rules) {
        const auto missing=[&](std::uint32_t flag){return !(rules->flags&flag);};
        off|=missing(session::parcel_allow_voice)?1u:0u;
        off|=missing(session::parcel_allow_fly) || (region_flags&session::region_block_fly)?2u:0u;
        off|=(rules->flags&session::parcel_restrict_push) || (region_flags&session::region_restrict_push)?4u:0u;
        off|=!owner && missing(session::parcel_create_objects)?8u:0u;
        off|=(!owner && missing(session::parcel_allow_other_scripts)) || (region_flags&(session::region_skip_scripts|session::region_estate_skip_scripts))?16u:0u;
        off|=(rules->flags&session::parcel_allow_damage) || (region_flags&session::region_allow_damage)?32u:0u;
        off|=!rules->see_avatars?64u:0u;
    }
    const auto shown=rules?std::optional<std::uint64_t>(off):std::nullopt;
    if(shown!=p.flags_shown) {
        p.flags_shown=shown;
        const char* icons[]{"parcel-flag-voice","parcel-flag-fly","parcel-flag-push","parcel-flag-build","parcel-flag-scripts","parcel-flag-damage","parcel-flag-see"};
        for(unsigned i=0;i<std::size(icons);++i)if(auto* icon=kept_element(icons[i]))icon->SetClass("gone",!(off&(1u<<i)));
    }
    update_parcel_scripts();
    if(!p.open || !session_)return;
    auto land=session_->about_land(p.selected);
    if(auto error=session_->parcel_update_error();!error.empty()){parcel_status(std::move(error));p.draft.reset();p.revision.reset();}
    if(!p.status.empty() && Clock::now()>p.status_until){p.status.clear();kept_element("pl-status")->SetClass("gone",true);}
    // A new ParcelProperties replaces what was sent.
    if(p.draft && (!land.parcel || land.parcel.get()!=p.draft_base || land.parcel->local_id!=p.draft->local_id)){p.draft.reset();p.draft_base=nullptr;p.revision.reset();}
    if(p.pick!=ParcelInfoState::Pick::none)render_parcel_picker();
    // A new parcel underfoot is asked about again.
    // A new region asks again too: the estate, and so the covenant, may differ (LLPanelLandCovenant::refresh).
    if(land.parcel && (p.asked_parcel!=land.parcel->local_id || p.asked_region!=agent_region_.name) && session_->request_about_land(p.selected)){
        p.asked_parcel=land.parcel->local_id;p.asked_region=agent_region_.name;}
    const auto now=Clock::now();
    const bool thumbs_waiting=(p.snapshot.id!=session::Uuid{} && !p.snapshot.set) || (p.media.id!=session::Uuid{} && !p.media.set);
    const bool changed=p.revision!=land.revision || p.parcel_shown!=land.parcel.get() || p.region_shown!=agent_region_.name ||
                       p.environment_revision!=session_->region_environment().revision;
    if(changed || ((p.names_pending || thumbs_waiting) && now-p.rendered>std::chrono::milliseconds(500))) {
        p.revision=land.revision;p.parcel_shown=land.parcel.get();p.region_shown=agent_region_.name;
        p.parcel_keep=land.parcel;
        if(p.draft)land.parcel=p.draft;
        p.land=land;
        render_parcel_info(land);
    }
}

// Script Info, as the reference viewer's script_limits floater: asked for the parcel About Land shows (the point it was
// selected at, or where the agent stands), which must be in the agent's region.
void Ui::open_parcel_scripts() {
    auto& s=parcel_scripts_;
    if(!land_readable(parcel_info_.selected)){refuse_rlv("Script Info");return;}
    s.open=true;
    auto* window=static_cast<UiWindow*>(kept_element("parcel-scripts"));
    window->SetOpen(true);window->Activate();
    request_parcel_scripts();
}
void Ui::request_parcel_scripts() {
    auto& s=parcel_scripts_;const auto& p=parcel_info_;
    const auto point=p.selected?p.point:region_position_;
    s.region=agent_region_.id;s.point=point.value_or(session::Vec3{});
    s.parcel=p.parcel_keep?p.parcel_keep->name:std::string();
    s.query=session_ && point?session_->request_script_info(s.region,s.point):0;
    s.shown.reset();
    update_parcel_scripts();
}
void Ui::update_parcel_scripts() {
    auto& s=parcel_scripts_;
    if(!s.open)return;
    const auto none="\xE2\x80\x94",loading="Loading\xE2\x80\xA6";
    const auto info=session_ && s.query?session_->script_info():session::Session::ScriptInfo{};
    const bool failed=!s.query || info.query!=s.query;
    const auto key=failed?std::uint64_t(0):s.query*8+(info.done?1:0)+(info.memory_used || info.urls_used?2:0)+(info.objects?4:0);
    const auto now=Clock::now();
    if(s.shown==key && !(s.names_pending && now-s.rendered>std::chrono::seconds(1)))return;
    s.shown=key;s.rendered=now;
    text("ps-parcel",s.parcel.empty()?none:s.parcel);
    const auto waiting=failed || info.done?none:loading;
    // KB as the reference viewer counts them: bytes/1024, rounded down, and what is left of the limit.
    if(info.memory_used) {
        const auto used=*info.memory_used/1024;
        text("ps-memory",info.memory_max && *info.memory_max>0?std::format("{} KB of {} KB ({} KB available)",grouped(used),grouped(*info.memory_max/1024),grouped(*info.memory_max/1024-used))
                                                                 :grouped(used)+" KB");
    } else text("ps-memory",waiting);
    if(info.urls_used)text("ps-urls",info.urls_max?std::format("{} of {} ({} available)",grouped(*info.urls_used),grouped(*info.urls_max),grouped(*info.urls_max-*info.urls_used)):grouped(*info.urls_used));
    else text("ps-urls",waiting);
    std::string rows;
    const auto error=failed?std::string("Error requesting information"):info.error;
    if(!error.empty())rows="<div class=\"ps-note\">"+encode(error)+"</div>";
    s.names_pending=false;
    if(info.objects) {
        // Largest first; a long list is cut, since every row is laid out with the HUD.
        constexpr std::size_t max_rows=500;
        std::vector<const session::Session::ScriptObject*> sorted;
        for(const auto& o:*info.objects)sorted.push_back(&o);
        std::stable_sort(sorted.begin(),sorted.end(),[](auto* a,auto* b){return a->memory>b->memory;});
        const bool names_before=parcel_info_.names_pending;parcel_info_.names_pending=false;
        for(std::size_t i=0;i<sorted.size() && i<max_rows;++i) {
            const auto& o=*sorted[i];
            const auto owner=!o.owner_name.empty()?listed_name(o.owner,o.owner_name):parcel_person_name(o.owner,o.group_owned);
            const auto at=o.location?std::format("{:.0f}, {:.0f}, {:.0f}",(*o.location)[0],(*o.location)[1],(*o.location)[2]):std::string();
            rows+=std::format("<div class=\"pl-table-row\"><span class=\"ps-col-size\">{}</span><span class=\"ps-col-urls\">{}</span><span class=\"ps-col-name\">{}</span><span class=\"ps-col-owner\">{}</span><span class=\"ps-col-at\">{}</span></div>",
                grouped(o.memory/1024),grouped(o.urls),encode(o.name),encode(owner),at);
        }
        if(sorted.size()>max_rows)rows+=std::format("<div class=\"ps-note\">{} more</div>",grouped(std::int64_t(sorted.size()-max_rows)));
        s.names_pending=parcel_info_.names_pending;parcel_info_.names_pending=names_before;
    }
    kept_element("ps-rows")->SetInnerRML(rows);
}

// The land menu. The parcel it selected stays outlined while the menu shows, and after it while About Land shows that
// parcel, as in the previous viewer.
void Ui::show_land_menu(int x,int y,const session::Vec3& point,bool right_held) {
    if(!hud_visible() || teleport_error_document_ || friend_request_document_ || !session_)return;
    auto* menu=kept_element("land-menu");
    land_menu_point_=point;land_menu_press_.reset();if(right_held)land_menu_press_=Rml::Vector2f{float(x),float(y)};
    session_->select_parcel(point);
    menu->SetClass("gone",false);
    context_->Update();
    const auto size=menu->GetBox().GetSize(Rml::BoxArea::Border);
    menu->SetProperty("left",std::to_string(std::clamp(float(x)+2.f,0.f,std::max(0.f,float(width_)-size.x)))+"px");
    menu->SetProperty("top",std::to_string(std::clamp(float(y)+2.f,0.f,std::max(0.f,float(height_)-size.y)))+"px");
    context_->Update();
}
bool Ui::land_menu_at(int x,int y) const {
    auto* menu=kept_element("land-menu");
    if(!menu || menu->IsClassSet("gone"))return false;
    for(auto* hit=context_->GetElementAtPoint({float(x),float(y)});hit;hit=hit->GetParentNode())if(hit==menu)return true;
    return false;
}
void Ui::hide_land_menu() {
    auto* menu=kept_element("land-menu");
    land_menu_press_.reset();
    if(!menu || menu->IsClassSet("gone"))return;
    menu->SetClass("gone",true);land_menu_point_.reset();
    land_menu_closed();
}
void Ui::land_menu_closed() {
    if(!session_ || land_menu_point_ || (parcel_info_.open && parcel_info_.selected) || build_land())return;
    session_->deselect_parcel();
}

std::string Ui::parcel_area(const session::ParcelDetails& parcel) {return grouped(parcel.area)+" m\xC2\xB2";}
// About Land's and the Land tool's.
void Ui::buy_land(const session::ParcelDetails& parcel,bool for_group) {
    const auto balance=session_->money_balance();
    if(!for_group && balance && *balance<parcel.sale_price) {
        const auto message=std::format("You need L${} more to buy this parcel.",grouped(parcel.sale_price-*balance));
        parcel_status(message);set_build_message(message);return;
    }
    const auto active=session_->agent_data();
    const auto buyer=for_group?" for "+(active.group_name.empty()?std::string("your active group"):active.group_name):std::string();
    session::ParcelAction a;a.kind=session::ParcelAction::Kind::buy;a.local_id=parcel.local_id;
    a.group=active.active_group;a.group_owned=for_group;a.value=parcel.sale_price;a.area=parcel.area;
    confirm_land("Buy Land",std::format("Buy {} ({}){} for L${}? Buying it agrees to the estate covenant.",parcel.name.empty()?std::string("this parcel"):parcel.name,parcel_area(parcel),buyer,
                                        grouped(parcel.sale_price)),"Buy",std::move(a));
}
void Ui::abandon_land(const session::ParcelDetails& parcel) {
    session::ParcelAction a;a.kind=session::ParcelAction::Kind::release;a.local_id=parcel.local_id;
    confirm_land("Abandon Land",std::format("Release {}? It is removed from your holdings and no L$ is given for it.",parcel_area(parcel)),"Abandon",std::move(a));
}
void Ui::confirm_land(const char* title,const std::string& message,const char* label,session::ParcelAction a) {
    confirm_action(title,message,label,[this,a=std::move(a)] {
        if(session_ && session_->parcel_action(a)){land_changed();return;}
        parcel_status("That can't be done right now.");set_build_message("That can't be done right now.");
    });
}

bool Ui::parcel_info_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();
    const auto& id=current->GetId();const auto& type=event.GetType();
    if(id=="menu-about-land") {if(type=="click"){kept_element("menu-world-popup")->SetClass("gone",true);open_parcel_info();}return true;}
    if(id=="location-info") {
        if(type=="click") {
            auto* window=static_cast<UiWindow*>(kept_element("parcel-info"));
            if(window->IsShown()){window->SetOpen(false);parcel_info_.open=false;land_menu_closed();if(session_)session_->clear_parcel_highlight();}else open_parcel_info();
        }
        return true;
    }
    if(id=="parcel-info") {if(type=="windowclose"){parcel_info_.open=false;close_parcel_picker();land_menu_closed();if(session_)session_->clear_parcel_highlight();}return type=="windowclose";}
    if(type=="click" && (id=="land-menu-about" || id=="land-menu-go" || id=="land-menu-build" || id=="land-menu-terrain")) {
        const auto point=land_menu_point_;
        if(id=="land-menu-about")open_parcel_info(true);
        if(id=="land-menu-terrain")use_land_tool(); // before the menu goes, so its parcel stays selected
        hide_land_menu();
        if(id=="land-menu-go" && point && session_)session_->go_here(*point);
        if(id=="land-menu-build")set_build_mode(true,"create");
        return true;
    }
    if(type=="click" && current->IsClassSet("pl-tab")) {select_parcel_info_page(current->GetAttribute<Rml::String>("data-page",""));return true;}
    if(id=="parcel-scripts") {if(type=="windowclose"){parcel_scripts_.open=false;kept_element("ps-rows")->SetInnerRML("");}return type=="windowclose";}
    if(id=="ps-refresh") {
        auto& s=parcel_scripts_;
        if(type=="click" && s.open && session_){s.query=session_->request_script_info(s.region,s.point);s.shown.reset();}
        return true;
    }
    if(id=="pl-script-info") {if(type=="click" && !current->HasAttribute("disabled"))open_parcel_scripts();return true;}
    if(!id.starts_with("pl-"))return false;
    auto& p=parcel_info_;
    using Pick=ParcelInfoState::Pick;
    if(p.rendering)return true; // the controls being filled, not edited
    if(id=="pl-pages") {
        const auto* target=event.GetTargetElement();
        if(!target || !target->IsClassSet("read-only"))return true;
        const auto key=event.GetParameter<int>("key_identifier",0);
        const bool ctrl=event.GetParameter<int>("ctrl_key",0)!=0;
        if(type=="textinput" || key==Rml::Input::KI_BACK || key==Rml::Input::KI_DELETE || key==Rml::Input::KI_DECIMAL || key==Rml::Input::KI_RETURN ||
            key==Rml::Input::KI_NUMPADENTER || (ctrl && (key==Rml::Input::KI_X || key==Rml::Input::KI_V)))event.StopPropagation();
        return true;
    }
    if(id=="pl-picker-search" && type=="keydown") {
        const auto key=event.GetParameter<int>("key_identifier",0);
        if(key==Rml::Input::KI_ESCAPE){close_parcel_picker();return true;}
        if(key!=Rml::Input::KI_RETURN)return true;
        const bool experiences=p.pick==Pick::experience_allowed || p.pick==Pick::experience_blocked;
        const auto name=trimmed(control_value(current));
        p.picker_shown.clear();p.resident_query.reset();p.experience_query=0;
        if(name.size()<3 && !experiences){kept_element("pl-picker-results")->SetInnerRML("<div class=\"pl-pick-note\">Type at least three letters</div>");p.picker_shown="short";return true;}
        if(experiences)p.experience_query=session_?session_->search_experiences(name):0;
        else p.resident_query=session_?session_->search_avatars(name):std::nullopt;
        if(!p.experience_query && !p.resident_query){kept_element("pl-picker-results")->SetInnerRML("<div class=\"pl-pick-note\">Search is unavailable right now</div>");p.picker_shown="short";}
        else render_parcel_picker();
        return true;
    }
    if(type=="blur" || type=="keydown") {
        const bool commit=type=="blur" || event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN;
        if(current->IsClassSet("read-only")){if(type=="blur")p.revision.reset();}
        else if(commit && !current->HasAttribute("disabled"))commit_parcel_control(current);
        return true;
    }
    if(type=="change") {
        if(id=="pl-env-length" || id=="pl-env-offset") {
            const auto hours=whole_number(control_value(current)).value_or(0);
            text(id=="pl-env-length"?"pl-env-length-value":"pl-env-offset-value",std::format("{} h",hours));
            p.environment_dirty=true;
            for(const char* button:{"pl-env-apply","pl-env-reset"})kept_element(button)->RemoveAttribute("disabled");
            return true;
        }
        commit_parcel_control(current);return true;
    }
    if(type!="click")return false;
    if(current->HasAttribute("disabled"))return true;
    const auto parcel=p.draft?p.draft:p.parcel_keep;
    if(!parcel || !session_)return true;
    const auto& land=p.land;
    const auto target_id=[&]()->std::optional<session::Uuid> {
        for(auto* at=event.GetTargetElement();at && at!=current;at=at->GetParentNode())
            if(at->HasAttribute("data-id"))return session::parse_uuid(at->GetAttribute<Rml::String>("data-id",""));
        return std::nullopt;
    };
    const auto area=parcel_area(*parcel);
    const auto action=[&](session::ParcelAction::Kind kind){session::ParcelAction a;a.kind=kind;a.local_id=parcel->local_id;return a;};
    const auto confirm_send=[&](const char* title,const std::string& message,const char* label,session::ParcelAction a) {
        confirm_action(title,message,label,[this,a=std::move(a)]{if(!session_ || !session_->parcel_action(a))parcel_status("That can't be done right now.");});
    };
    // Links: the owner's and group's profiles.
    if(id=="pl-owner") {if(parcel->owner!=session::Uuid{}){if(parcel->group_owned)open_group_profile(parcel->owner);else open_profile(parcel->owner);}return true;}
    if(id=="pl-group") {if(parcel->group!=session::Uuid{})open_group_profile(parcel->group);return true;}
    if(id=="pl-estate-owner") {if(land.covenant && land.covenant->owner!=session::Uuid{})open_profile(land.covenant->owner);return true;}
    if(id=="pl-picker-results") {
        if(auto* at=event.GetTargetElement();at && at->IsClassSet("pl-pick") && !at->HasAttribute("disabled"))
            if(const auto picked=session::parse_uuid(at->GetAttribute<Rml::String>("data-id","")))parcel_picked(*picked,at->GetAttribute<Rml::String>("data-name",""));
        return true;
    }
    // The lists: a click picks a row (again: leaves it).
    if(id=="pl-owners") {
        if(const auto owner=target_id()) {
            p.chosen_owner=p.chosen_owner==*owner?session::Uuid{}:*owner;p.revision.reset();
            // A picked owner's objects are outlined in the world, as the reference viewer does.
            if(p.chosen_owner==session::Uuid{})session_->clear_parcel_highlight();
            else {auto a=action(session::ParcelAction::Kind::select_objects);a.type=session::return_list;a.ids={p.chosen_owner};session_->parcel_action(std::move(a));}
        }
        return true;
    }
    if(id=="pl-allowed" || id=="pl-banned" || id=="pl-experiences-allowed" || id=="pl-experiences-blocked") {
        auto& chosen=id=="pl-allowed"?p.chosen_allowed:id=="pl-banned"?p.chosen_banned:id=="pl-experiences-allowed"?p.chosen_experiences_allowed:p.chosen_experiences_blocked;
        if(const auto row=target_id()){if(!chosen.erase(*row))chosen.insert(*row);p.revision.reset();}
        return true;
    }
    // Pickers.
    const auto toggle_picker=[&](Pick pick){if(p.pick==pick)close_parcel_picker();else open_parcel_picker(pick,current);};
    if(id=="pl-group-set"){toggle_picker(Pick::group);return true;}
    if(id=="pl-allowed-add"){toggle_picker(Pick::allowed);return true;}
    if(id=="pl-banned-add"){toggle_picker(Pick::banned);return true;}
    if(id=="pl-experience-allow-add"){toggle_picker(Pick::experience_allowed);return true;}
    if(id=="pl-experience-block-add"){toggle_picker(Pick::experience_blocked);return true;}
    if(id=="pl-sell-buyer-set"){toggle_picker(Pick::buyer);return true;}
    if(id=="pl-env-choose"){toggle_picker(Pick::day);return true;}
    const auto remove_chosen=[&](Pick list,std::set<session::Uuid>& chosen){edit_parcel_list(list,{},{chosen.begin(),chosen.end()});chosen.clear();};
    if(id=="pl-allowed-remove"){remove_chosen(Pick::allowed,p.chosen_allowed);return true;}
    if(id=="pl-banned-remove"){remove_chosen(Pick::banned,p.chosen_banned);return true;}
    if(id=="pl-experience-allow-remove"){remove_chosen(Pick::experience_allowed,p.chosen_experiences_allowed);return true;}
    if(id=="pl-experience-block-remove"){remove_chosen(Pick::experience_blocked,p.chosen_experiences_blocked);return true;}
    // Ownership and sale.
    if(id=="pl-deed") {
        std::string message=std::format("Deed {} to the group {}? The group must have the land-use credits to hold it, the purchase price is not refunded, and a later sale's proceeds are split among its members.",
                                        area,parcel_person_name(parcel->group,true));
        if(parcel->flags&session::parcel_contribute_deed)message+=" The deed includes your land contribution.";
        auto a=action(session::ParcelAction::Kind::deed);a.group=parcel->group;
        confirm_send("Deed Land",message,"Deed",std::move(a));
        return true;
    }
    if(id=="pl-sell") {
        p.selling=true;p.sell_buyer={};p.sell_buyer_name.clear();
        static_cast<Rml::ElementFormControlInput*>(kept_element("pl-sell-price"))->SetValue(std::to_string(parcel->sale_price));
        kept_element("pl-sell-objects")->RemoveAttribute("checked");
        p.revision.reset();return true;
    }
    if(id=="pl-sell-close"){p.selling=false;close_parcel_picker();p.revision.reset();return true;}
    if(id=="pl-sell-buyer-clear"){p.sell_buyer={};p.sell_buyer_name.clear();p.revision.reset();return true;}
    if(id=="pl-sell-confirm") {
        const auto price=whole_number(control_value(kept_element("pl-sell-price")));
        if(!price || *price<0 || *price>INT32_MAX){parcel_status("The price must be a whole number of L$.");return true;}
        if(*price==0 && p.sell_buyer==session::Uuid{}){parcel_status("Set a price, or choose who may buy it.");return true;}
        const bool objects=checked(kept_element("pl-sell-objects"));
        const auto buyer=p.sell_buyer;const auto to=buyer==session::Uuid{}?std::string("anyone"):p.sell_buyer_name;
        confirm_action("Sell Land",std::format("Put {} up for sale for L${} to {}, {}?",area,grouped(*price),to,objects?"objects included":"objects not included"),"Sell",
            [this,price=std::int32_t(*price),objects,buyer] {
                parcel_info_.selling=false;
                edit_parcel([&](session::ParcelDetails& d) {
                    d.flags|=session::parcel_for_sale;d.sale_price=price;d.buyer=buyer;
                    if(objects)d.flags|=session::parcel_sell_objects;else d.flags&=~session::parcel_sell_objects;
                });
            });
        return true;
    }
    if(id=="pl-sale-cancel"){edit_parcel([](session::ParcelDetails& d){d.flags&=~session::parcel_for_sale;d.sale_price=0;d.buyer={};});return true;}
    if(id=="pl-buy" || id=="pl-buy-group"){buy_land(*parcel,id=="pl-buy-group");return true;}
    if(id=="pl-buy-pass") {
        confirm_send("Buy Pass",std::format("For L${} you can enter this land ('{}') for {:.2f} hours. Buy a pass?",grouped(parcel->pass_price),parcel->name,parcel->pass_hours),"Buy Pass",
                     action(session::ParcelAction::Kind::buy_pass));
        return true;
    }
    if(id=="pl-abandon"){abandon_land(*parcel);return true;}
    if(id=="pl-reclaim"){confirm_send("Reclaim Land",std::format("Reclaim {} from its owner?",area),"Reclaim",action(session::ParcelAction::Kind::reclaim));return true;}
    // Objects. Show outlines the category's objects in the world (the simulator names them in ForceObjectSelect).
    if(id=="pl-show-owner" || id=="pl-show-group" || id=="pl-show-other") {
        auto a=action(session::ParcelAction::Kind::select_objects);
        a.type=id=="pl-show-owner"?session::return_owner:id=="pl-show-group"?session::return_group:session::return_other;
        if(!session_->parcel_action(std::move(a)))parcel_status("That can't be done right now.");
        return true;
    }
    if(id=="pl-return-owner" || id=="pl-return-group" || id=="pl-return-other") {
        if(rlv_world() && !rlv_world()->may_return()) {parcel_status(std::string(session::gate_refusal));return true;}
        auto a=action(session::ParcelAction::Kind::return_objects);
        std::string message;
        if(id=="pl-return-owner"){a.type=session::return_owner;message=std::format("Return the {} objects owned by the parcel's owner to their inventory?",grouped(parcel->owner_prims));}
        else if(id=="pl-return-group"){a.type=session::return_group;message=std::format("Return the {} objects set to or deeded to the parcel's group to their owners?",grouped(parcel->group_prims));}
        else {a.type=session::return_other;message=std::format("Return the {} objects owned by others to their owners?",grouped(parcel->other_prims));}
        confirm_send("Return Objects",message,"Return",std::move(a));
        return true;
    }
    if(id=="pl-owners-refresh"){if(!session_->refresh_parcel_owners())parcel_status("That can't be done right now.");if(std::exchange(p.chosen_owner,{})!=session::Uuid{})session_->clear_parcel_highlight();return true;}
    if(id=="pl-owners-return") {
        if(p.chosen_owner==session::Uuid{})return true;
        if(rlv_world() && !rlv_world()->may_return()) {parcel_status(std::string(session::gate_refusal));return true;}
        bool group=false;std::int32_t count=0;
        if(land.owners)for(const auto& o:*land.owners)if(o.owner==p.chosen_owner){group=o.group;count=o.count;}
        auto a=action(session::ParcelAction::Kind::return_objects);a.type=session::return_list;a.ids={p.chosen_owner};
        confirm_action("Return Objects",std::format("Return the {} objects owned by {} on this parcel to their inventory?",grouped(count),parcel_person_name(p.chosen_owner,group)),"Return",
            [this,a] {
                if(!session_ || !session_->parcel_action(a)){parcel_status("That can't be done right now.");return;}
                session_->refresh_parcel_owners();parcel_info_.chosen_owner={};
            });
        return true;
    }
    // Options and media.
    if(id=="pl-snapshot" || id=="pl-media-texture"){p.texture_pending.reset();open_texture_picker(id=="pl-snapshot"?picker::Target::parcel_snapshot:picker::Target::parcel_media);return true;}
    if(id=="pl-landing-set") {
        const auto here=session_->about_land(false).parcel;
        if(!here || here->local_id!=parcel->local_id || !region_position_){parcel_status("Stand in the parcel to set its landing point.");return true;}
        auto look=region_facing_.value_or(session::Vec3{1,0,0});
        const float length=std::hypot(look[0],look[1]);
        look=length>0.001f?session::Vec3{look[0]/length,look[1]/length,0}:session::Vec3{1,0,0};
        edit_parcel([&](session::ParcelDetails& d){d.landing_point=*region_position_;d.landing_look=look;});
        return true;
    }
    if(id=="pl-landing-clear"){edit_parcel([](session::ParcelDetails& d){d.landing_point={};d.landing_look={};});return true;}
    if(id=="pl-media-url-set"){commit_parcel_control(kept_element("pl-media-url"));return true;}
    // Environment.
    if(id=="pl-env-apply") {
        session::Session::ParcelEnvironmentChange change;change.local_id=parcel->local_id;
        change.day_length=std::int32_t(whole_number(control_value(kept_element("pl-env-length"))).value_or(4))*3600;
        auto offset=std::int32_t(whole_number(control_value(kept_element("pl-env-offset"))).value_or(0));if(offset<=0)offset+=24;
        change.day_offset=offset*3600;
        if(!session_->change_parcel_environment(change))parcel_status("The parcel's environment can't be changed right now.");
        p.environment_dirty=false;p.revision.reset();return true;
    }
    if(id=="pl-env-reset"){p.environment_dirty=false;p.revision.reset();return true;}
    return false;
}

// What the agent may change on the parcel shown: isParcelModifiableByAgent and the rest, as the previous viewer has them.
Ui::LandRights Ui::land_rights(const session::ParcelDetails& parcel) {
    LandRights r;
    if(!session_)return r;
    const auto agent=session_->agent_id();
    const auto groups=session_->groups();
    const auto power_in=[&](const session::Uuid& group,std::uint64_t power) {
        if(group==session::Uuid{})return false;
        for(const auto& g:groups)if(g.id==group)return (g.powers&power)==power;
        return false;
    };
    const bool own=agent!=session::Uuid{} && parcel.owner==agent && !parcel.group_owned;
    const auto owned=[&](std::uint64_t power){return own || (parcel.group_owned && power_in(parcel.owner,power));};
    // The owner's own parcel needs its tier paid to be changed (status 0, leased).
    const auto modifiable=[&](std::uint64_t power){return own ? parcel.status==0 : owned(power);};
    const auto& region=agent_region_;
    const auto region_flags=region.flags.value_or(0);
    const bool region_owner=agent!=session::Uuid{} && region.owner==agent;
    const bool estate=region.estate_manager || region_owner;
    r.identity=modifiable(gp_identity);r.options=modifiable(gp_options);r.media=modifiable(gp_media);r.landing=modifiable(gp_landing);
    r.find_places=modifiable(gp_find_places) && !(region_flags&region_block_parcel_search) && (parcel.area>=128 || (parcel.flags&session::parcel_show_directory));
    r.manage_allowed=parcel.region_access_override && modifiable(gp_manage_allowed);r.manage_banned=modifiable(gp_manage_banned);
    r.group=modifiable(0) && !parcel.group_owned;
    const bool in_group=std::any_of(groups.begin(),groups.end(),[&](const auto& g){return g.id==parcel.group;});
    r.deed_allow=own && parcel.group!=session::Uuid{} && in_group;
    r.deed=(parcel.flags&session::parcel_deed_to_group) && parcel.group!=session::Uuid{} && power_in(parcel.group,gp_deed) && !parcel.group_owned;
    r.sell=(!(region_flags&session::region_block_land_resell) && modifiable(gp_set_sale)) || (estate && parcel.owner==region.owner);
    if(region_owner)r.reclaim=parcel.owner!=session::Uuid{} && parcel.owner!=agent;
    else r.release=owned(gp_release) || (estate && parcel.owner!=region.owner);
    r.environment=session_->can_change_parcel_environment() && parcel.region_environment_override && modifiable(gp_environment) && parcel.area>=128;
    r.return_owner=modifiable(gp_return_group_owned);r.return_group=modifiable(gp_return_group_set);r.return_other=modifiable(gp_return_non_group);
    // Buying: for sale to the agent (or to a group of theirs it is set aside for), and not theirs already. Public land is
    // claimed, not bought.
    const bool for_sale=(parcel.flags&session::parcel_for_sale) && (parcel.sale_price>0 || parcel.buyer!=session::Uuid{}) && parcel.owner!=session::Uuid{};
    const bool authorized=parcel.buyer==session::Uuid{} || parcel.buyer==agent || power_in(parcel.buyer,gp_deed|gp_set_sale);
    r.buy=for_sale && authorized && !own;
    const auto active=session_->agent_data().active_group;
    r.buy_group=for_sale && authorized && power_in(active,gp_deed) && parcel.owner!=active;
    r.buy_pass=parcel.owner!=agent && (parcel.flags&session::parcel_pass_list);
    // The Land tool. Dividing is the owner's only where the region lets parcels change; the estate's managers divide the estate's.
    const bool estate_land=estate && parcel.owner==region.owner;
    r.divide=(owned(gp_divide_join) && (estate || (region_flags&session::region_allow_parcel_changes))) || estate_land;
    r.terraform=(estate || !(region_flags&session::region_block_terraform)) &&
        (estate || parcel.owner==region.owner || owned(gp_edit_land) || (parcel.flags&session::parcel_allow_terraform));
    return r;
}

// Sends the parcel with `change` made to it; the window shows it so until the simulator answers.
void Ui::edit_parcel(const std::function<void(session::ParcelDetails&)>& change) {
    auto& p=parcel_info_;
    const auto base=p.draft?p.draft:p.parcel_keep;
    if(!session_ || !base)return;
    auto next=std::make_shared<session::ParcelDetails>(*base);change(*next);
    p.revision.reset();
    if(!session_->update_parcel(*next)){parcel_status("The parcel can't be changed right now.");return;}
    if(!p.draft)p.draft_base=p.parcel_keep.get();
    p.draft=std::move(next);
}

// A text field left, or a box or choice changed: what it says goes into the parcel.
void Ui::commit_parcel_control(Rml::Element* element) {
    auto& p=parcel_info_;
    const auto parcel=p.draft?p.draft:p.parcel_keep;
    if(!parcel || !session_)return;
    const auto& id=element->GetId();
    const auto value=control_value(element);
    const bool on=checked(element);
    using D=session::ParcelDetails;
    const auto set_flag=[](D& d,std::uint32_t bit,bool set){if(set)d.flags|=bit;else d.flags&=~bit;};
    const auto edit_if=[&](bool changed,const std::function<void(D&)>& change){if(changed)edit_parcel(change);else p.revision.reset();};
    const auto number=[&](std::int64_t low,std::int64_t high)->std::optional<std::int32_t> {
        const auto n=whole_number(value);
        if(!n || *n<low || *n>high){parcel_status(std::format("Enter a whole number from {} to {}.",low,high));p.revision.reset();return std::nullopt;}
        return std::int32_t(*n);
    };
    if(id=="pl-name") {
        // Printable ASCII without '|', as the previous viewer allows.
        std::string name;for(const char c:trimmed(value))if(c>=32 && c<127 && c!='|')name+=c;
        edit_if(name!=parcel->name,[&](D& d){d.name=name;});return;
    }
    if(id=="pl-description"){const auto text_value=value.substr(0,255);edit_if(text_value!=parcel->description,[&](D& d){d.description=text_value;});return;}
    if(id=="pl-autoreturn") {
        // Auto return has its own message (ParcelSetOtherCleanTime), in minutes.
        if(const auto minutes=number(0,INT32_MAX);minutes && *minutes!=parcel->clean_time) {
            session::ParcelAction a;a.kind=session::ParcelAction::Kind::clean_time;a.local_id=parcel->local_id;a.value=*minutes;
            if(!session_->parcel_action(std::move(a))){parcel_status("That can't be done right now.");p.revision.reset();return;}
            auto next=std::make_shared<D>(*parcel);next->clean_time=*minutes;
            if(!p.draft)p.draft_base=p.parcel_keep.get();
            p.draft=std::move(next);p.revision.reset();
        }
        return;
    }
    if(id=="pl-media-url"){const auto url=trimmed(value);edit_if(url!=parcel->media_url,[&](D& d){d.media_url=url;});return;}
    if(id=="pl-media-description"){edit_if(value!=parcel->media_description,[&](D& d){d.media_description=value;});return;}
    if(id=="pl-media-width"){if(const auto n=number(0,4096))edit_if(*n!=parcel->media_width,[&](D& d){d.media_width=*n;});return;}
    if(id=="pl-media-height"){if(const auto n=number(0,4096))edit_if(*n!=parcel->media_height,[&](D& d){d.media_height=*n;});return;}
    if(id=="pl-music-url"){const auto url=trimmed(value);edit_if(url!=parcel->music,[&](D& d){d.music=url;});return;}
    if(id=="pl-pass-price"){if(const auto n=number(1,500))edit_if(*n!=parcel->pass_price,[&](D& d){d.pass_price=*n;});return;}
    if(id=="pl-pass-hours") {
        const auto text_value=trimmed(value);char* end=nullptr;const float hours=std::strtof(text_value.c_str(),&end);
        if(text_value.empty() || *end || !(hours>=0.01f && hours<=24.f)){parcel_status("Enter the hours a pass lasts, from 0.01 to 24.");p.revision.reset();return;}
        edit_if(std::abs(hours-parcel->pass_hours)>0.001f,[&](D& d){d.pass_hours=hours;});return;
    }
    // Boxes and choices.
    struct Flag {const char* id;std::uint32_t bit;bool inverted;};
    constexpr Flag flags[]{{"pl-deed-allow",session::parcel_deed_to_group,false},{"pl-deed-contribute",session::parcel_contribute_deed,false},
        {"pl-fly",1u<<0,false},{"pl-safe",1u<<5,true},{"pl-no-push",1u<<21,false},{"pl-show-search",session::parcel_show_directory,false},
        {"pl-moderate",session::parcel_mature_publish,false},{"pl-sound-local",session::parcel_sound_local,false},{"pl-voice",1u<<29,false},
        {"pl-voice-local",1u<<30,true}};
    for(const auto& f:flags)if(id==f.id) {
        edit_parcel([&](D& d) {
            set_flag(d,f.bit,on!=f.inverted);
            if(id=="pl-deed-allow" && !on)set_flag(d,session::parcel_contribute_deed,false);
        });
        return;
    }
    // Everyone implies the group.
    struct Pair {const char* everyone;const char* group;std::uint32_t everyone_bit,group_bit;};
    constexpr Pair pairs[]{{"pl-build","pl-build-group",session::parcel_create_objects_flag,session::parcel_create_group_objects},
        {"pl-entry","pl-entry-group",session::parcel_all_object_entry,session::parcel_group_object_entry},
        {"pl-scripts","pl-scripts-group",1u<<1,1u<<25}};
    for(const auto& pair:pairs)if(id==pair.everyone || id==pair.group) {
        // Scripts may not be turned off where the region allows damage.
        if(pair.everyone_bit==(1u<<1) && !on && (agent_region_.flags.value_or(0)&session::region_allow_damage)) {
            parcel_status("Scripts can't be turned off where the region allows damage.");p.revision.reset();return;
        }
        edit_parcel([&](D& d) {
            const bool everyone=checked(kept_element(pair.everyone));
            set_flag(d,pair.everyone_bit,everyone);set_flag(d,pair.group_bit,everyone || checked(kept_element(pair.group)));
        });
        return;
    }
    if(id=="pl-see-avatars"){edit_parcel([&](D& d){d.see_avatars=on;});return;}
    if(id=="pl-avatar-sounds" || id=="pl-avatar-sounds-group") {
        edit_parcel([&](D& d){d.any_sounds=checked(kept_element("pl-avatar-sounds"));d.group_sounds=d.any_sounds || checked(kept_element("pl-avatar-sounds-group"));});
        return;
    }
    if(id=="pl-moap-local"){edit_parcel([&](D& d){d.obscure_moap=on;});return;}
    if(id=="pl-media-scale"){edit_parcel([&](D& d){d.media_scale=on;});return;}
    if(id=="pl-media-loop"){edit_parcel([&](D& d){d.media_loop=on;});return;}
    if(id=="pl-media-type"){edit_parcel([&](D& d){d.media_type=value;});return;}
    if(id=="pl-category"){if(const auto n=whole_number(value))edit_parcel([&](D& d){d.category=std::uint8_t(*n);});return;}
    if(id=="pl-routing"){if(const auto n=whole_number(value))edit_parcel([&](D& d){d.landing=std::uint8_t(*n);});return;}
    if(id=="pl-public" || id=="pl-age" || id=="pl-payment" || id=="pl-group-access" || id=="pl-passes" || id=="pl-pass-to") {
        // Access, worked out from the whole page as the previous viewer does. Passes sold to the group show as the
        // group's access with the pass list.
        const bool open=checked(kept_element("pl-public"));
        edit_parcel([&](D& d) {
            bool group=checked(kept_element("pl-group-access")) && d.group!=session::Uuid{};
            bool passes=false,payment=false,age=false;
            if(open){payment=checked(kept_element("pl-payment"));age=checked(kept_element("pl-age"));}
            else {
                passes=checked(kept_element("pl-passes"));
                if(passes && id=="pl-pass-to")group=control_value(kept_element("pl-pass-to"))=="1" && d.group!=session::Uuid{};
            }
            set_flag(d,session::parcel_access_group,group);set_flag(d,session::parcel_access_list,!open);set_flag(d,session::parcel_pass_list,passes);
            set_flag(d,session::parcel_ban_list,true);set_flag(d,session::parcel_deny_anonymous,payment);set_flag(d,session::parcel_deny_age_unverified,age);
        });
        return;
    }
    if(id=="pl-env-region") {
        p.revision.reset();
        if(on) {
            confirm_action("Use Region Environment","Use the region's environment on this parcel? Its own day cycle is removed.","Use Region",[this,local=parcel->local_id] {
                session::Session::ParcelEnvironmentChange change;change.local_id=local;change.reset=true;
                if(!session_ || !session_->change_parcel_environment(change))parcel_status("The parcel's environment can't be changed right now.");
            });
        } else open_parcel_picker(ParcelInfoState::Pick::day,kept_element("pl-env-choose"));
        return;
    }
}

// An access or experience list with entries added and taken off; the whole list is sent. Allowing someone takes them off
// the ban list and banning off the allowed list, as the previous viewer does; the same for experiences.
void Ui::edit_parcel_list(ParcelInfoState::Pick list,const std::vector<session::Uuid>& add,const std::vector<session::Uuid>& remove) {
    using Pick=ParcelInfoState::Pick;
    auto& p=parcel_info_;
    const auto parcel=p.draft?p.draft:p.parcel_keep;
    if(!parcel || !session_)return;
    const bool people=list==Pick::allowed || list==Pick::banned;
    const auto& land=p.land;
    const auto list_of=[&](Pick pick)->const std::optional<std::vector<session::ParcelAccessEntry>>& {
        return pick==Pick::allowed?land.allowed:pick==Pick::banned?land.banned:pick==Pick::experience_allowed?land.experiences_allowed:land.experiences_blocked;
    };
    const auto flag_of=[](Pick pick) {
        return pick==Pick::allowed?session::access_allowed:pick==Pick::banned?session::access_banned:pick==Pick::experience_allowed?session::access_allow_experience:session::access_block_experience;
    };
    const Pick other_list=list==Pick::allowed?Pick::banned:list==Pick::banned?Pick::allowed:list==Pick::experience_allowed?Pick::experience_blocked:Pick::experience_allowed;
    const auto& mine=list_of(list);const auto& other=list_of(other_list);
    if(!mine){parcel_status("The list is still loading.");return;}
    const auto limit=people?max_access_list:max_experience_list;
    auto entries=*mine;
    std::erase_if(entries,[&](const auto& e){return std::find(remove.begin(),remove.end(),e.id)!=remove.end();});
    for(const auto& id:add) {
        if(people && id==parcel->owner){parcel_status("The parcel's owner can't be added to its lists.");continue;}
        if(std::any_of(entries.begin(),entries.end(),[&](const auto& e){return e.id==id;}))continue;
        if(entries.size()>=limit){parcel_status(std::format("The list holds at most {}.",limit));break;}
        session::ParcelAccessEntry entry;entry.id=id;entries.push_back(entry);
    }
    const auto send=[&](Pick pick,std::vector<session::ParcelAccessEntry> list_entries) {
        session::ParcelAction a;a.kind=session::ParcelAction::Kind::access_list;a.local_id=parcel->local_id;a.type=flag_of(pick);a.entries=std::move(list_entries);
        if(!session_->parcel_action(std::move(a)))parcel_status("That can't be done right now.");
    };
    if(!add.empty() && other) {
        auto rest=*other;
        if(std::erase_if(rest,[&](const auto& e){return std::find(add.begin(),add.end(),e.id)!=add.end();}))send(other_list,std::move(rest));
    }
    send(list,std::move(entries));
    p.revision.reset();
}

void Ui::parcel_status(std::string message) {
    auto& p=parcel_info_;
    p.status=std::move(message);p.status_until=Clock::now()+std::chrono::seconds(6);
    if(!document_)return;
    text("pl-status",p.status);kept_element("pl-status")->SetClass("gone",p.status.empty());
}

// The picker under a button: the agent's groups, a resident or experience search, or the agent's environment settings.
void Ui::open_parcel_picker(ParcelInfoState::Pick pick,Rml::Element* anchor) {
    using Pick=ParcelInfoState::Pick;
    auto& p=parcel_info_;
    p.pick=pick;p.picker_shown.clear();p.resident_query.reset();p.experience_query=0;
    auto* picker=kept_element("pl-picker");auto* pages=kept_element("pl-pages");
    const bool search=pick!=Pick::group && pick!=Pick::day;
    auto* input=static_cast<Rml::ElementFormControlInput*>(kept_element("pl-picker-search"));
    input->SetValue("");input->SetClass("gone",!search);
    input->SetAttribute("placeholder",pick==Pick::experience_allowed || pick==Pick::experience_blocked?"Experience name":"Resident name");
    kept_element("pl-picker-results")->SetInnerRML(search?"<div class=\"pl-pick-note\">Type a name and press Enter</div>":"");
    picker->SetClass("gone",false);
    if(anchor) {
        const float top=anchor->GetAbsoluteOffset(Rml::BoxArea::Border).y-pages->GetAbsoluteOffset(Rml::BoxArea::Border).y+anchor->GetBox().GetSize(Rml::BoxArea::Border).y+4.f;
        const float room=pages->GetBox().GetSize(Rml::BoxArea::Border).y-280.f;
        picker->SetProperty("top",std::to_string(std::max(0.f,std::min(top,room)))+"px");
    }
    render_parcel_picker();
    if(search)input->Focus();
}

void Ui::close_parcel_picker() {
    auto& p=parcel_info_;
    p.pick=ParcelInfoState::Pick::none;p.resident_query.reset();p.experience_query=0;p.picker_shown.clear();
    if(document_)if(auto* picker=kept_element("pl-picker"))picker->SetClass("gone",true);
}

void Ui::render_parcel_picker() {
    using Pick=ParcelInfoState::Pick;
    auto& p=parcel_info_;
    if(!session_ || p.pick==Pick::none || p.picker_shown=="short")return;
    std::vector<std::tuple<session::Uuid,std::string,std::string>> rows; // id, name, why it can't be picked
    std::string note;
    if(p.pick==Pick::group) {
        rows.emplace_back(session::Uuid{},"None","");
        for(const auto& g:session_->groups())rows.emplace_back(g.id,g.name,"");
    } else if(p.pick==Pick::day) {
        if(inventory_model_) {
            const auto items=inventory_model_->settings_items();
            for(const auto& t:items.items)if(!t.trash && !t.library)if(const auto asset=session::parse_uuid(t.item.asset))rows.emplace_back(*asset,t.item.name,"");
            if(!items.complete)note="Loading\xE2\x80\xA6";
        }
        if(rows.empty() && note.empty())note="No environment settings in your inventory";
    } else if(p.pick==Pick::experience_allowed || p.pick==Pick::experience_blocked) {
        if(!p.experience_query)return;
        const auto search=session_->experience_search();
        if(search.query!=p.experience_query)return;
        if(!search.done)note="Searching\xE2\x80\xA6";else if(!search.error.empty())note=search.error;else if(search.results.empty())note="No experiences found";
        for(const auto& [id,name]:search.results)rows.emplace_back(id,name,"");
    } else {
        if(!p.resident_query)return;
        const auto search=session_->avatar_search();
        if(search.query!=*p.resident_query)return;
        if(!search.done)note="Searching\xE2\x80\xA6";else if(search.results.empty())note="No one found";
        const auto self=session_->agent_id();
        for(const auto& [id,name]:search.results)rows.emplace_back(id,name,id==self?"You":"");
    }
    std::string key=note;for(const auto& [id,name,why]:rows)key+=session::inventory_uuid(id)+name+why+';';
    if(key==p.picker_shown)return;
    p.picker_shown=key;
    std::string html;
    if(!note.empty())html+="<div class=\"pl-pick-note\">"+encode(note)+"</div>";
    for(const auto& [id,name,why]:rows)
        html+=std::format("<button class=\"flat pl-pick\" data-id=\"{}\" data-name=\"{}\"{}><span>{}</span>{}</button>",session::inventory_uuid(id),encode(name),
                          why.empty()?"":" disabled=\"\"",encode(name),why.empty()?std::string():"<span class=\"pl-muted\">"+encode(why)+"</span>");
    kept_element("pl-picker-results")->SetInnerRML(html);
}

void Ui::parcel_picked(const session::Uuid& id,const std::string& name) {
    using Pick=ParcelInfoState::Pick;
    auto& p=parcel_info_;
    const auto pick=p.pick;
    close_parcel_picker();
    switch(pick) {
    case Pick::group: edit_parcel([&](session::ParcelDetails& d){d.group=id;});break;
    case Pick::allowed: case Pick::banned: case Pick::experience_allowed: case Pick::experience_blocked: edit_parcel_list(pick,{id},{});break;
    case Pick::buyer: p.sell_buyer=id;p.sell_buyer_name=name;p.revision.reset();break;
    case Pick::day: {
        // As the previous viewer's Choose: the item's asset, with the current day length and offset.
        const auto parcel=p.draft?p.draft:p.parcel_keep;
        if(!parcel || !session_)break;
        session::Session::ParcelEnvironmentChange change;change.local_id=parcel->local_id;change.day_asset=id;change.day_name=name;
        if(inventory_model_)for(const auto& t:inventory_model_->settings_items().items)if(!t.trash && !t.library && session::parse_uuid(t.item.asset)==id) {
            change.no_modify=!(t.item.owner_mask&session::permission_modify);change.no_transfer=!(t.item.owner_mask&session::permission_transfer);break;
        }
        change.day_length=std::int32_t(whole_number(control_value(kept_element("pl-env-length"))).value_or(4))*3600;
        auto offset=std::int32_t(whole_number(control_value(kept_element("pl-env-offset"))).value_or(0));if(offset<=0)offset+=24;
        change.day_offset=offset*3600;
        if(!session_->change_parcel_environment(change))parcel_status("The parcel's environment can't be changed right now.");
        p.environment_dirty=false;p.revision.reset();
        break;
    }
    case Pick::none: break;
    }
}

// The texture picker's parcel targets: the choice shows on the thumbnail, and is sent when the picker closes with it.
picker::Reply Ui::parcel_texture_picker(picker::Request::Action action,const session::Uuid& texture) {
    auto& p=parcel_info_;
    const bool snapshot=texture_picker_.target==picker::Target::parcel_snapshot;
    const auto parcel=p.draft?p.draft:p.parcel_keep;
    if(!parcel)return {"There is no parcel to change."};
    picker::Reply reply;
    switch(action) {
    case picker::Request::Action::open:
        p.texture_was=snapshot?parcel->snapshot:parcel->media_texture;p.texture_pending.reset();
        reply.current=p.texture_was;reply.subject=snapshot?"Parcel snapshot":"Parcel media texture";
        break;
    case picker::Request::Action::apply:
        p.texture_pending=texture;
        show_parcel_thumb(snapshot?p.snapshot:p.media,texture,snapshot?"pl-snapshot-image":"pl-media-texture-image");
        break;
    case picker::Request::Action::revert: p.texture_pending.reset();p.revision.reset();break;
    case picker::Request::Action::close:
        if(p.texture_pending && *p.texture_pending!=p.texture_was) {
            const auto chosen=*p.texture_pending;
            edit_parcel([&](session::ParcelDetails& d){if(snapshot)d.snapshot=chosen;else d.media_texture=chosen;});
        }
        p.texture_pending.reset();
        break;
    }
    return reply;
}

}
