// Search (World menu, the dock): the legacy directory, a tab each for people, groups, places, land sales, events and
// classifieds (session_directory.h). The selected result's details show beside the list; a person opens in the
// profile window instead.
#include "ui.h"
#include "ui_elements.h"
#include "teleport_history.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <format>

namespace prism {
namespace {
using Kind=session::DirectoryKind;
using Clock=std::chrono::steady_clock;
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
int number(std::string_view text) {int value=0;while(!text.empty() && text.front()==' ')text.remove_prefix(1);std::from_chars(text.data(),text.data()+text.size(),value);return value;}
std::string trimmed(std::string text) {
    while(!text.empty() && text.back()==' ')text.pop_back();
    while(!text.empty() && text.front()==' ')text.erase(text.begin());
    return text;
}
std::string lower(std::string_view text) {std::string out(text);for(auto& c:out)c=char(std::tolower(static_cast<unsigned char>(c)));return out;}

struct Column { const char* key; const char* label; const char* style; };
std::vector<Column> columns(Kind kind) {
    switch(kind) {
    case Kind::people: return {{"name","Name","name"}};
    case Kind::groups: return {{"name","Name","name"},{"members","Members","num"}};
    case Kind::places: return {{"name","Name","name"},{"traffic","Traffic","num"}};
    case Kind::land: return {{"name","Name","name"},{"price","L$","num"},{"area","Area","num"},{"per_meter","L$/m\xC2\xB2","num"}};
    case Kind::events: return {{"name","Name","name"},{"time","Time (SLT)","date"}};
    case Kind::classifieds: return {{"name","Name","name"},{"price","L$","num"}};
    }
    return {};
}
// The order a tab starts in: "" keeps the server's.
std::pair<std::string,bool> default_sort(Kind kind) {
    switch(kind) {
    case Kind::people: return {"name",true};
    case Kind::places: return {"traffic",false};
    case Kind::land: return {"per_meter",true};
    case Kind::events: return {"time",true};
    default: return {"",true};
    }
}
bool descending_first(std::string_view key) {return key=="traffic" || key=="members";}
std::int32_t page_size(Kind kind) {return kind==Kind::events ? session::directory_event_page : session::directory_page;}
float per_meter(const session::DirectoryResult& r) {return r.auction ? 1.f : r.area>0 ? float(r.price)/float(r.area) : 0.f;}
std::string cell(Kind kind,const session::DirectoryResult& r,std::string_view key) {
    if(key=="name")return r.name;
    if(key=="members")return std::to_string(r.members);
    if(key=="traffic")return std::to_string(std::lround(r.score));
    if(key=="price")return kind==Kind::land && r.auction ? std::string("Auction") : std::to_string(r.price);
    if(key=="area")return std::to_string(r.area);
    if(key=="per_meter")return std::format("{:.1f}",per_meter(r));
    if(key=="time")return r.date;
    return {};
}
const char* icon(Kind kind,const session::DirectoryResult& r) {
    switch(kind) {
    case Kind::people: return "inventory-icons/prism/Inv_CallingCard.png";
    case Kind::groups: return "dock/people.png";
    case Kind::places: return r.for_sale || r.auction ? "inventory-icons/tag.png" : "inventory-icons/prism/Inv_Landmark.png";
    case Kind::land: return "inventory-icons/tag.png";
    case Kind::events: return "inventory-icons/prism/Inv_SettingsDay.png";
    case Kind::classifieds: return "inventory-icons/prism/Inv_Notecard.png";
    }
    return "";
}
std::uint32_t land_sort_flag(std::string_view key) {
    if(key=="name")return session::dfq_name_sort;
    if(key=="price")return session::dfq_price_sort;
    if(key=="area")return session::dfq_area_sort;
    if(key=="per_meter")return session::dfq_per_meter_sort;
    return 0;
}
constexpr const char* classified_categories[]={"Any","Shopping","Land Rental","Property Rental","Special Attraction","New Products","Employment","Wanted","Service","Personal"};
std::array<float,3> local_of(const std::array<double,3>& global) {
    return {float(std::fmod(global[0],256.)),float(std::fmod(global[1],256.)),float(global[2])};
}
std::array<double,3> global_of(const session::Vec3& v) {return {double(v[0]),double(v[1]),double(v[2])};}
std::string place_slurl(const std::string& sim,const std::array<double,3>& global) {
    const auto local=local_of(global);
    history::Place place;place.region=sim;place.x=local[0];place.y=local[1];place.z=local[2];
    return history::slurl(place);
}
std::string place_text(const std::string& sim,const std::array<double,3>& global) {
    const auto local=local_of(global);
    return sim+" ("+std::to_string(std::lround(local[0]))+", "+std::to_string(std::lround(local[1]))+", "+std::to_string(std::lround(local[2]))+")";
}
std::string rating_text(std::uint32_t event_flags) {
    return event_flags&session::event_adult ? "Adult" : event_flags&session::event_mature ? "Moderate" : "General";
}
std::string day_label(int day) {
    if(day==0)return "Today";
    try {
        const auto* pacific=std::chrono::locate_zone("America/Los_Angeles");
        const std::chrono::zoned_time when(pacific,std::chrono::system_clock::now()+std::chrono::days(day));
        return std::format("{:%a %b %d}",std::chrono::floor<std::chrono::days>(when.get_local_time()));
    } catch(const std::exception&) {return (day>0 ? "+" : "")+std::to_string(day)+" days";}
}
std::string field(std::string_view label,std::string_view value) {
    return "<div class=\"sr-field\"><span>"+encode(label)+"</span><span>"+encode(value)+"</span></div>";
}
std::string action(std::string_view name,std::string_view label,bool primary=false) {
    return "<button class=\"sr-action"+std::string(primary ? " primary" : "")+"\" data-action=\""+std::string(name)+"\">"+encode(label)+"</button>";
}
// Where a tab's ratings are saved: each tab has its own, as in the old viewer.
std::string ratings_key(Kind kind) {
    switch(kind) {
    case Kind::groups: return "search.ratings.groups";
    case Kind::places: return "search.ratings.places";
    case Kind::land: return "search.ratings.land";
    case Kind::events: return "search.ratings.events";
    case Kind::classifieds: return "search.ratings.classifieds";
    default: return {};
    }
}
std::string image_file(const session::Uuid& id) {return "search-"+session::inventory_uuid(id)+".png";}
}

void Ui::bind_search(Rml::ElementDocument* document) {
    for(const char* id:{"menu-search","dock-search","sr-go","sr-prev","sr-next","sr-day-back","sr-day-forward"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("search")->AddEventListener("windowclose",this);
    for(const char* id:{"sr-text","sr-price","sr-area"})document->GetElementById(id)->AddEventListener("keydown",this);
    for(const char* id:{"sr-place-category","sr-land-type","sr-event-category","sr-classified-category","sr-event-mode","sr-pg","sr-mature","sr-adult","sr-limit-price","sr-limit-area"})
        document->GetElementById(id)->AddEventListener("change",this);
    Rml::ElementList tabs;document->GetElementById("search")->GetElementsByClassName(tabs,"sr-tab");
    for(auto* tab:tabs)tab->AddEventListener("click",this);
    for(std::size_t i=0;i<search_.tabs.size();++i)if(const auto key=ratings_key(Kind(i));!key.empty()) {
        auto& t=search_.tabs[i];
        const auto saved=UserPrefs::Get(key,std::array<bool,3>{t.pg,t.mature,t.adult});
        t.pg=saved[0];t.mature=saved[1];t.adult=saved[2];
    }
}

void Ui::open_search() {
    search_.open=true;
    auto* window=static_cast<UiWindow*>(kept_element("search"));
    window->SetOpen(true);window->Activate();
    show_search_tab(search_.tab);
    kept_element("dock-search")->SetClass("selected",true);
    if(search_.tab!=Kind::land)kept_element("sr-text")->Focus();
}

void Ui::close_search() {
    read_search_controls();
    search_.open=false;
    if(search_.image_set)renderer_.remove_avatar_image(search_.image);
    search_.image_set=false;search_.image_asset={};search_.texture={};
    kept_element("dock-search")->SetClass("selected",false);
}

void Ui::show_search_tab(Kind kind) {
    // Details belong to the tab they were asked for; the other tab's selection asks again.
    if(kind!=search_.tab){read_search_controls();clear_search_detail();}
    search_.tab=kind;
    Rml::ElementList tabs;kept_element("search")->GetElementsByClassName(tabs,"sr-tab");
    for(auto* tab:tabs)tab->SetClass("selected",tab->GetAttribute<int>("data-tab",-1)==int(kind));
    sync_search_controls();
    render_search_results();
    select_search_result(search_.tabs[std::size_t(kind)].selected);
}

// The controls show the tab's own query; reading them back keeps it when the tab changes.
void Ui::read_search_controls() {
    auto& t=search_.tabs[std::size_t(search_.tab)];
    const auto input=[&](const char* id){return static_cast<Rml::ElementFormControlInput*>(kept_element(id))->GetValue();};
    const auto select=[&](const char* id){return static_cast<Rml::ElementFormControlSelect*>(kept_element(id))->GetValue();};
    const auto checked=[&](const char* id){return kept_element(id)->HasAttribute("checked");};
    t.text=input("sr-text");
    switch(search_.tab) {
    case Kind::places: t.category=number(select("sr-place-category"));break;
    case Kind::land: t.land_type=number(select("sr-land-type"));t.limit_price=checked("sr-limit-price");t.limit_area=checked("sr-limit-area");t.price=input("sr-price");t.area=input("sr-area");break;
    case Kind::events: t.category=number(select("sr-event-category"));t.upcoming=select("sr-event-mode")!="date";break;
    case Kind::classifieds: t.category=number(select("sr-classified-category"));break;
    default: break;
    }
    if(search_.tab!=Kind::people){t.pg=checked("sr-pg");t.mature=checked("sr-mature");t.adult=checked("sr-adult");}
}

void Ui::sync_search_controls() {
    const auto kind=search_.tab;const auto& t=search_.tabs[std::size_t(kind)];
    search_.syncing=true;
    const auto show=[&](const char* id,bool visible){kept_element(id)->SetClass("gone",!visible);};
    const auto input=[&](const char* id,const std::string& value){auto* e=static_cast<Rml::ElementFormControlInput*>(kept_element(id));if(e->GetValue()!=value)e->SetValue(value);};
    const auto select=[&](const char* id,const std::string& value){auto* e=static_cast<Rml::ElementFormControlSelect*>(kept_element(id));if(e->GetValue()!=value)e->SetValue(value);};
    const auto check=[&](const char* id,bool on){auto* e=kept_element(id);if(on!=e->HasAttribute("checked")){if(on)e->SetAttribute("checked","");else e->RemoveAttribute("checked");}};
    input("sr-text",t.text);
    show("sr-text-box",kind!=Kind::land);
    show("sr-place-category",kind==Kind::places);show("sr-land-type",kind==Kind::land);
    show("sr-event-category",kind==Kind::events);show("sr-classified-category",kind==Kind::classifieds);
    show("sr-options",kind!=Kind::people);
    show("sr-land-limits",kind==Kind::land);show("sr-event-when",kind==Kind::events);
    if(kind==Kind::places)select("sr-place-category",std::to_string(t.category==0 ? -1 : t.category));
    if(kind==Kind::land) {select("sr-land-type",std::to_string(t.land_type));check("sr-limit-price",t.limit_price);check("sr-limit-area",t.limit_area);input("sr-price",t.price);input("sr-area",t.area);}
    if(kind==Kind::events) {select("sr-event-category",std::to_string(t.category));select("sr-event-mode",t.upcoming ? "upcoming" : "date");}
    if(kind==Kind::classifieds)select("sr-classified-category",std::to_string(t.category));
    for(const char* id:{"sr-day-back","sr-day","sr-day-forward"})kept_element(id)->SetClass("sr-gone",t.upcoming);
    text("sr-day",day_label(t.day));
    if(kind!=Kind::people){check("sr-pg",t.pg);check("sr-mature",t.mature);check("sr-adult",t.adult);}
    search_.syncing=false;
}

void Ui::run_search(std::int32_t start) {
    read_search_controls();
    const auto kind=search_.tab;auto& t=search_.tabs[std::size_t(kind)];
    const auto fail=[&](std::string message){t.message=std::move(message);render_search_results();};
    auto words=trimmed(t.text);
    session::DirectoryQuery q;q.kind=kind;q.start=std::max(0,start);
    std::uint32_t ratings=(t.pg ? session::dfq_inc_pg : 0u)|(t.mature ? session::dfq_inc_mature : 0u)|(t.adult ? session::dfq_inc_adult : 0u);
    if(kind!=Kind::people && !ratings)return fail("Choose at least one rating.");
    switch(kind) {
    case Kind::people: {
        // The directory ignores one-letter words.
        std::string kept;std::size_t at=0;
        while(at<words.size()) {
            auto end=words.find(' ',at);if(end==std::string::npos)end=words.size();
            if(end-at>=2){if(!kept.empty())kept+=' ';kept+=words.substr(at,end-at);}
            at=end+1;
        }
        if(kept.size()<3)return fail("Enter at least 3 characters.");
        q.text=std::move(kept);q.flags=session::dfq_people;break;
    }
    case Kind::groups:
        if(words.size()<3)return fail("Enter at least 3 characters.");
        q.text=std::move(words);q.flags=session::dfq_groups|(t.mature || t.adult ? ratings : session::dfq_filter_mature);break;
    case Kind::places:
        if(words.size()<3)return fail("Enter at least 3 characters.");
        q.text=std::move(words);q.category=t.category==0 ? -1 : t.category;q.flags=ratings|session::dfq_dwell_sort;break;
    case Kind::land: {
        q.flags=ratings;
        if(t.pg && !t.mature)q.flags|=session::dfq_pg_sims_only;
        if(!t.pg && t.mature)q.flags|=session::dfq_mature_sims_only;
        const auto [key,ascending]=t.sort.empty() ? default_sort(kind) : std::pair{t.sort,t.ascending};
        q.flags|=land_sort_flag(key)|(ascending ? session::dfq_sort_asc : 0u);
        if(t.limit_price){q.flags|=session::dfq_limit_price;q.price=std::max(0,number(t.price));}
        if(t.limit_area){q.flags|=session::dfq_limit_area;q.area=std::max(0,number(t.area));}
        q.land_type=t.land_type==1 ? session::land_auction : t.land_type==2 ? session::land_mainland : t.land_type==3 ? session::land_estate : session::land_all;
        break;
    }
    case Kind::events:
        q.text=(t.upcoming ? std::string("u") : std::to_string(t.day))+"|"+std::to_string(t.category)+"|"+words;
        q.flags=session::dfq_date_events|ratings;break;
    case Kind::classifieds:
        q.text=std::move(words);q.category=t.category;q.flags=session::classified_query_flags(t.pg,t.mature,t.adult);break;
    }
    const auto first=q.start;
    const auto id=session_ ? session_->search_directory(std::move(q)) : std::optional<session::Uuid>{};
    if(!id)return fail("Search is unavailable while offline.");
    t.query=*id;t.start=first;t.found={};t.found.query=*id;t.shown.clear();t.more=false;t.searched=true;t.selected=-1;t.message.clear();t.sent=Clock::now();
    clear_search_detail();render_search_results();render_search_detail();
}

// The page shown: the first page_size rows (one more says there is a next page), in the tab's order.
void Ui::sort_search_results() {
    const auto kind=search_.tab;auto& t=search_.tabs[std::size_t(kind)];
    const auto& rows=t.found.results;const auto page=std::size_t(page_size(kind));
    t.shown.clear();
    if(kind==Kind::land) {
        // Auctions all come on the first page and do not count towards it.
        std::size_t sales=0;
        for(std::size_t i=0;i<rows.size();++i){if(!rows[i].auction && ++sales>page)continue;t.shown.push_back(i);}
        t.more=sales>page;
    } else {
        for(std::size_t i=0;i<rows.size() && i<page;++i)t.shown.push_back(i);
        t.more=rows.size()>page;
    }
    const auto [key,ascending]=t.sort.empty() ? default_sort(kind) : std::pair{t.sort,t.ascending};
    if(key.empty())return;
    const auto less=[&](std::size_t a,std::size_t b) {
        const auto& x=rows[a];const auto& y=rows[b];
        if(key=="members")return x.members<y.members;
        if(key=="traffic")return x.score<y.score;
        if(key=="price")return x.price<y.price;
        if(key=="area")return x.area<y.area;
        if(key=="per_meter")return per_meter(x)<per_meter(y);
        if(key=="time")return x.time<y.time;
        return lower(x.name)<lower(y.name);
    };
    std::stable_sort(t.shown.begin(),t.shown.end(),[&](std::size_t a,std::size_t b){return ascending ? less(a,b) : less(b,a);});
}

void Ui::render_search_results() {
    if(!document_ || !kept_element("search"))return;
    const auto kind=search_.tab;auto& t=search_.tabs[std::size_t(kind)];
    sort_search_results();
    const auto [key,ascending]=t.sort.empty() ? default_sort(kind) : std::pair{t.sort,t.ascending};
    const auto cols=columns(kind);
    std::string head="<span class=\"sr-c icon\"></span>";
    for(const auto& c:cols)head+="<button class=\"flat sr-c sr-sort "+std::string(c.style)+(key==c.key ? " sorted" : "")+"\" data-sort=\""+c.key+"\">"+encode(c.label)+
        (key==c.key ? (ascending ? " \xE2\x96\xB4" : " \xE2\x96\xBE") : "")+"</button>";
    auto* header=kept_element("sr-head");header->SetInnerRML(head);
    Rml::ElementList elements;header->GetElementsByClassName(elements,"sr-sort");for(auto* e:elements)e->AddEventListener("click",this);
    std::string rml;
    // Places are read as in the world (RLV); people are shown by the name that was searched for, which says no more than
    // that: a stand-in here would tell that they are around.
    const auto told=[&](const std::string& value){return kind==Kind::people ? value : readable(value);};
    for(const auto index:t.shown) {
        const auto& row=t.found.results[index];
        rml+="<div class=\"sr-row"+std::string(int(index)==t.selected ? " selected" : "")+"\" data-index=\""+std::to_string(index)+"\" title=\""+encode(told(row.name))+"\">"
             "<img src=\""+icon(kind,row)+"\"/>";
        for(const auto& c:cols)rml+="<span class=\"sr-c "+std::string(c.style)+"\">"+encode(told(cell(kind,row,c.key)))+"</span>";
        rml+="</div>";
    }
    const bool waiting=t.searched && !t.found.replied && t.message.empty();
    if(t.shown.empty()) {
        const auto note=!t.message.empty() ? t.message : waiting ? std::string("Searching...") : t.searched ? std::string("None found.") : std::string();
        if(!note.empty())rml="<div class=\"sr-empty\">"+encode(note)+"</div>";
    }
    auto* list=kept_element("sr-list");list->SetInnerRML(rml);
    elements.clear();list->GetElementsByClassName(elements,"sr-row");
    for(auto* e:elements)for(const char* type:{"click","dblclick"})e->AddEventListener(type,this);
    std::string count;
    if(t.found.status&session::directory_banned_word)count="A word in this search is not allowed.";
    else if(!t.shown.empty())count=(t.more ? ">" : "")+std::to_string(t.shown.size())+" found";
    text("sr-count",count);kept_element("sr-count")->SetClass("warning",(t.found.status&session::directory_banned_word)!=0);
    kept_element("sr-prev")->SetClass("gone",!(t.searched && t.start>0));
    kept_element("sr-next")->SetClass("gone",!(t.searched && t.more));
}

void Ui::clear_search_detail() {
    search_.detail.reset();search_.group.reset();search_.detail_pending=false;
    if(search_.image_set)renderer_.remove_avatar_image(search_.image);
    search_.image_set=false;search_.image_asset={};search_.texture={};
}

void Ui::select_search_result(int index) {
    const auto kind=search_.tab;auto& t=search_.tabs[std::size_t(kind)];
    const bool same=index==t.selected && index>=0;
    if(index<0 || std::size_t(index)>=t.found.results.size()) {t.selected=-1;clear_search_detail();render_search_detail();return;}
    const auto& row=t.found.results[std::size_t(index)];
    if(!same || (!search_.detail && !search_.group && !search_.detail_pending)) {
        clear_search_detail();
        t.selected=index;search_.detail_sent=Clock::now();
        session::DirectoryDetailRequest request;request.id=row.id;
        switch(kind) {
        case Kind::people: break;
        case Kind::groups:
            search_.group=session::GroupProfileImage{};search_.group->group=row.id;search_.group->name=row.name;search_.group->members=row.members;
            search_.detail_pending=session_ && session_->request_group_profile(row.id);break;
        case Kind::places: case Kind::land:
            request.kind=session::DirectoryDetailRequest::Kind::parcel;search_.detail_pending=session_ && session_->request_directory_detail(request);break;
        case Kind::events:
            request.kind=session::DirectoryDetailRequest::Kind::event;request.event=row.event;search_.detail_pending=session_ && session_->request_directory_detail(request);break;
        case Kind::classifieds:
            request.kind=session::DirectoryDetailRequest::Kind::classified;search_.detail_pending=session_ && session_->request_directory_detail(request);break;
        }
    }
    Rml::ElementList rows;kept_element("sr-list")->GetElementsByClassName(rows,"sr-row");
    for(auto* e:rows)e->SetClass("selected",e->GetAttribute<int>("data-index",-1)==index);
    render_search_detail();
}

void Ui::render_search_detail() {
    if(!document_ || !kept_element("search"))return;
    auto* pane=kept_element("sr-detail");
    const auto kind=search_.tab;const auto& t=search_.tabs[std::size_t(kind)];
    if(kind==Kind::people || t.selected<0 || std::size_t(t.selected)>=t.found.results.size()) {pane->SetClass("gone",true);pane->SetInnerRML("");return;}
    pane->SetClass("gone",false);
    const auto& row=t.found.results[std::size_t(t.selected)];
    const auto picture=[&](const session::Uuid& asset,bool square) {
        if(asset==session::Uuid{})return std::string();
        const std::string cls=square ? "sr-picture square" : "sr-picture";
        return "<div class=\""+cls+"\">"+(search_.image_set && search_.image_asset==asset ? "<img src=\""+search_.image+"\"/>" : std::string())+"</div>";
    };
    const auto description=[&](const std::string& text){return text.empty() ? std::string() : "<div class=\"sr-text\">"+encode(readable(text))+"</div>";};
    std::string rml;
    const auto* parcel=search_.detail ? std::get_if<session::ParcelInfo>(&*search_.detail) : nullptr;
    const auto* event=search_.detail ? std::get_if<session::EventInfo>(&*search_.detail) : nullptr;
    const auto* classified=search_.detail ? std::get_if<session::ClassifiedInfo>(&*search_.detail) : nullptr;
    const bool place_actions=parcel || event || classified;
    if(kind==Kind::groups && search_.group) {
        const auto& g=*search_.group;
        rml+=picture(g.image,true);
        rml+="<div class=\"sr-title\">"+encode(g.name.empty() ? row.name : g.name)+"</div>";
        rml+=field("Members",std::to_string(g.members ? g.members : row.members));
        if(g.founder!=session::Uuid{}) {
            rml+=field("Enrollment",g.open ? (g.fee>0 ? "Open, L$"+std::to_string(g.fee) : std::string("Open")) : std::string("By invitation"));
            if(g.mature)rml+=field("Content","Moderate");
            rml+=description(g.charter);
            rml+="<div class=\"sr-actions\">"+action("founder","Founder's Profile")+"</div>";
        } else rml+="<div class=\"sr-status\">"+std::string(search_.detail_pending ? "Loading..." : "Details did not arrive.")+"</div>";
    } else if(parcel) {
        rml+=picture(parcel->snapshot,false);
        rml+="<div class=\"sr-title\">"+encode(readable(parcel->name.empty() ? row.name : parcel->name))+"</div>";
        rml+="<div class=\"sr-subtitle\">"+encode(readable(place_text(parcel->sim,global_of(parcel->global))))+"</div>";
        if(kind==Kind::land)rml+=field("Price",row.auction ? std::string("Auction") : "L$"+std::to_string(row.price));
        rml+=field("Area",std::to_string(kind==Kind::land && row.area ? row.area : parcel->area)+" m\xC2\xB2");
        if(kind==Kind::places)rml+=field("Traffic",std::to_string(std::lround(row.score)));
        rml+=description(parcel->description);
    } else if(event) {
        rml+="<div class=\"sr-title\">"+encode(readable(event->name))+"</div>";
        rml+="<div class=\"sr-subtitle\">"+encode(readable(place_text(event->sim,event->global)))+"</div>";
        rml+=field("When",event->date);
        rml+=field("Duration",std::to_string(event->duration/60)+":"+std::format("{:02}",event->duration%60));
        if(!event->category.empty())rml+=field("Category",event->category);
        rml+=field("Cover",event->cover ? "L$"+std::to_string(event->amount) : std::string("None"));
        rml+=field("Rating",rating_text(event->flags));
        rml+=description(event->description);
    } else if(classified) {
        rml+=picture(classified->snapshot,false);
        rml+="<div class=\"sr-title\">"+encode(readable(classified->name))+"</div>";
        rml+="<div class=\"sr-subtitle\">"+encode(readable((classified->parcel_name.empty() ? std::string() : classified->parcel_name+", ")+place_text(classified->sim,classified->global)))+"</div>";
        if(classified->category<std::size(classified_categories) && classified->category)rml+=field("Category",classified_categories[classified->category]);
        rml+=field("Listing","L$"+std::to_string(classified->price));
        rml+=description(classified->description);
    } else {
        rml+="<div class=\"sr-title\">"+encode(row.name)+"</div>";
        rml+="<div class=\"sr-status\">"+std::string(search_.detail_pending ? "Loading..." : session_ ? "Details did not arrive." : "Details are unavailable while offline.")+"</div>";
    }
    if(place_actions) {
        rml+="<div class=\"sr-actions\">"+action("teleport","Teleport",true)+action("map","Map");
        if(classified && classified->creator!=session::Uuid{})rml+=action("creator","Profile");
        if(event && event->creator!=session::Uuid{})rml+=action("creator","Host");
        rml+="</div>";
    }
    const auto scroll=pane->GetScrollTop();
    pane->SetInnerRML(rml);pane->SetScrollTop(scroll);
    Rml::ElementList elements;pane->GetElementsByClassName(elements,"sr-action");for(auto* e:elements)e->AddEventListener("click",this);
}

void Ui::search_group_profile(const session::GroupProfileImage& profile) {
    if(!search_.group || search_.group->group!=profile.group)return;
    search_.group=profile;search_.detail_pending=false;
    if(search_.open)render_search_detail();
}

void Ui::update_search() {
    if(!session_)return;
    const auto kind=search_.tab;auto& t=search_.tabs[std::size_t(kind)];
    for(auto& detail:session_->poll_directory_details()) {
        if(!search_.detail_pending || t.selected<0 || std::size_t(t.selected)>=t.found.results.size())continue;
        const auto& row=t.found.results[std::size_t(t.selected)];
        const bool wanted=std::visit([&](const auto& d) {
            using T=std::decay_t<decltype(d)>;
            if constexpr(std::is_same_v<T,session::ParcelInfo>) return (kind==Kind::places || kind==Kind::land) && d.parcel==row.id;
            else if constexpr(std::is_same_v<T,session::EventInfo>) return kind==Kind::events && d.id==row.event;
            else return kind==Kind::classifieds && d.id==row.id;
        },detail);
        if(!wanted)continue;
        search_.detail=std::move(detail);search_.detail_pending=false;
        if(search_.open)render_search_detail();
    }
    if(!search_.open)return;
    const auto revision=session_->directory_revision();
    if(revision!=search_.revision) {
        search_.revision=revision;
        for(std::size_t k=0;k<session::directory_kinds;++k) {
            auto& tab=search_.tabs[k];
            if(tab.query==session::Uuid{})continue;
            auto found=session_->directory_search(Kind(k));
            if(found.query!=tab.query)continue; // an older search, or the session went away
            if(found.replied==tab.found.replied && found.results.size()==tab.found.results.size() && found.status==tab.found.status)continue;
            tab.found=std::move(found);
            if(Kind(k)==kind)render_search_results();
        }
    }
    if(t.searched && !t.found.replied && t.message.empty() && Clock::now()-t.sent>std::chrono::seconds(20)) {t.message="The search did not answer.";render_search_results();}
    if(search_.detail_pending && Clock::now()-search_.detail_sent>std::chrono::seconds(15)) {search_.detail_pending=false;render_search_detail();}
    // The selected result's picture: a place's or classified's snapshot, a group's insignia.
    session::Uuid wanted{};
    if(search_.group)wanted=search_.group->image;
    else if(search_.detail) {
        if(const auto* p=std::get_if<session::ParcelInfo>(&*search_.detail))wanted=p->snapshot;
        else if(const auto* c=std::get_if<session::ClassifiedInfo>(&*search_.detail))wanted=c->snapshot;
    }
    if(wanted!=search_.image_asset) {
        if(search_.image_set)renderer_.remove_avatar_image(search_.image);
        search_.image_set=false;search_.texture={};search_.image_asset=wanted;
    }
    if(wanted!=session::Uuid{} && !search_.image_set && assets_) {
        if(!search_.texture)search_.texture=assets_.request_texture(wanted,{25,512,texture::Sampling::srgb_mips});
        if(auto image=search_.texture.snapshot();image.state==texture::State::ready && image.image) {
            search_.image=image_file(wanted);renderer_.set_avatar_image(search_.image,image.image);search_.image_set=true;render_search_detail();
        }
    }
}

bool Ui::search_event(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    if(id=="menu-search" || id=="dock-search") {
        if(type=="click") {
            kept_element("menu-world-popup")->SetClass("gone",true);
            if(id=="dock-search" && restore_window("search"))return true;
            if(id=="dock-search" && search_.open){close_search();static_cast<UiWindow*>(kept_element("search"))->SetOpen(false);}
            else open_search();
        }
        return true;
    }
    if(id=="search") {if(type=="windowclose")close_search();return type=="windowclose";}
    auto& t=search_.tabs[std::size_t(search_.tab)];
    if(current->IsClassSet("sr-tab")) {if(type=="click")show_search_tab(Kind(std::clamp(current->GetAttribute<int>("data-tab",0),0,int(session::directory_kinds)-1)));return true;}
    if(id=="sr-go") {if(type=="click")run_search(0);return true;}
    if(id=="sr-prev") {if(type=="click")run_search(std::max(0,t.start-page_size(search_.tab)));return true;}
    if(id=="sr-next") {if(type=="click")run_search(t.start+page_size(search_.tab));return true;}
    if(id=="sr-day-back" || id=="sr-day-forward") {if(type=="click"){t.day+=id=="sr-day-back" ? -1 : 1;text("sr-day",day_label(t.day));run_search(0);}return true;}
    if(id=="sr-text" || id=="sr-price" || id=="sr-area") {
        if(type=="keydown" && event.GetParameter<int>("key_identifier",0)==Rml::Input::KI_RETURN)run_search(0);
        return true;
    }
    if(id=="sr-place-category" || id=="sr-land-type" || id=="sr-event-category" || id=="sr-classified-category" || id=="sr-event-mode" ||
       id=="sr-pg" || id=="sr-mature" || id=="sr-adult" || id=="sr-limit-price" || id=="sr-limit-area") {
        if(type=="change" && !search_.syncing) {
            read_search_controls();
            if(id=="sr-pg" || id=="sr-mature" || id=="sr-adult")
                if(const auto key=ratings_key(search_.tab);!key.empty())UserPrefs::Save(key,std::array<bool,3>{t.pg,t.mature,t.adult});
            if(id=="sr-event-mode") {sync_search_controls();run_search(0);}
        }
        return true;
    }
    if(current->IsClassSet("sr-sort")) {
        if(type=="click") {
            const auto key=current->GetAttribute<Rml::String>("data-sort","name");
            const auto [shown,ascending]=t.sort.empty() ? default_sort(search_.tab) : std::pair{t.sort,t.ascending};
            t.ascending=shown==key ? !ascending : !descending_first(key);t.sort=key;
            // Land is sorted by the server, which pages in that order.
            if(search_.tab==Kind::land && t.searched)run_search(0);else render_search_results();
        }
        return true;
    }
    if(current->IsClassSet("sr-row")) {
        const auto index=current->GetAttribute<int>("data-index",-1);
        if(type=="click" && event.GetParameter<int>("button",0)==0) {
            select_search_result(index);
            if(search_.tab==Kind::people && index>=0 && std::size_t(index)<t.found.results.size())open_profile(t.found.results[std::size_t(index)].id,t.found.results[std::size_t(index)].name);
        }
        return true;
    }
    if(current->IsClassSet("sr-action")) {
        if(type!="click")return true;
        const auto name=current->GetAttribute<Rml::String>("data-action","");
        std::string sim;std::array<double,3> global{};session::Uuid person{};
        if(search_.detail) {
            if(const auto* p=std::get_if<session::ParcelInfo>(&*search_.detail)){sim=p->sim;global=global_of(p->global);}
            else if(const auto* e=std::get_if<session::EventInfo>(&*search_.detail)){sim=e->sim;global=e->global;person=e->creator;}
            else if(const auto* c=std::get_if<session::ClassifiedInfo>(&*search_.detail)){sim=c->sim;global=c->global;person=c->creator;}
        }
        if(search_.group)person=search_.group->founder;
        if(name=="teleport" && !sim.empty()) {
            const auto error=session_ ? session_->teleport(place_slurl(sim,global)) : std::string("You must be connected to teleport.");
            if(!error.empty())show_teleport_error(error);
        } else if(name=="map" && !sim.empty()) find_on_world_map(sim,local_of(global));
        else if((name=="founder" || name=="creator") && person!=session::Uuid{}) open_profile(person);
        return true;
    }
    return false;
}
}
