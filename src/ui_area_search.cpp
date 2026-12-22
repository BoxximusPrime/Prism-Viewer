// Area Search (World menu): the world's objects near the agent, found by name and description (area_search.h has the
// query) and filtered by Payable, Scripted, For sale, Owned by me or a chosen owner, within a radius. The main loop lists
// the linkset roots in range once a second; names, descriptions, owners and sale come from ObjectProperties, which the
// simulator sends for objects the viewer selects: roots are selected and let go again in batches, nearest first, up to 762
// outstanding per region (Firestorm's window, refilled once about half have come back), each asked up to three times
// with 30 seconds for a reply. The person's own build selection is never let go. Hovering a row outlines its linkset;
// a right click opens the object menu for it. The list draws only the rows in view, as it can hold thousands.
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
constexpr auto request_timeout=std::chrono::seconds(30);
constexpr unsigned max_attempts=3;
constexpr std::size_t max_outstanding=762,refill_below=383;
constexpr unsigned row_height=24;
std::string encode(std::string_view text) {return Rml::StringUtilities::EncodeRml(std::string(text));}
Rml::ElementFormControlInput* input(Rml::Element* element) {return dynamic_cast<Rml::ElementFormControlInput*>(element);}
std::string trim(std::string text) {
    const auto first=text.find_first_not_of(" \t\r\n"),last=text.find_last_not_of(" \t\r\n");
    return first==std::string::npos ? std::string{} : text.substr(first,last-first+1);
}
std::string metres_text(float metres) {char text[24];std::snprintf(text,sizeof(text),"%.1f",metres);return text;}
}

void Ui::bind_area_search(Rml::ElementDocument* document) {
    document->GetElementById("menu-area-search")->AddEventListener("click",this);
    document->GetElementById("area-search")->AddEventListener("windowclose",this);
    for(const char* id:{"as-query","as-radius","as-fuzzy","as-payable","as-scripted","as-for-sale","as-mine"})document->GetElementById(id)->AddEventListener("change",this);
    for(const char* id:{"as-owner-choose","as-owner-clear","as-refresh","as-owner-results"})document->GetElementById(id)->AddEventListener("click",this);
    document->GetElementById("as-owner-input")->AddEventListener("keydown",this);
    auto* list=document->GetElementById("as-list");
    for(const char* type:{"mousedown","scroll"})list->AddEventListener(type,this);
    Rml::ElementList headers;document->GetElementById("as-header")->GetElementsByClassName(headers,"as-sort");
    for(auto* header:headers)header->AddEventListener("click",this);
    area_search_.offset=SIZE_MAX;area_search_.shown.clear();area_search_.owner_shown.clear();
}

// After the HUD is loaded again, its controls show what the search still holds.
void Ui::sync_area_search_controls() {
    auto& a=area_search_;
    a.query.parse(area_search::fold(trim(a.query_text)));
    input(kept_element("as-query"))->SetValue(a.query_text);
    input(kept_element("as-radius"))->SetValue(std::to_string(int(a.radius)));
    const auto check=[&](const char* id,bool on){auto* e=kept_element(id);if(on)e->SetAttribute("checked","");else e->RemoveAttribute("checked");};
    check("as-fuzzy",a.fuzzy);check("as-payable",a.payable);check("as-scripted",a.scripted);check("as-for-sale",a.for_sale);check("as-mine",a.mine);
    text("as-owner-name",a.owner==session::Uuid{} ? std::string("Anyone") : listed_name(a.owner,a.owner_name));
    if(a.owner==session::Uuid{})kept_element("as-owner-clear")->SetAttribute("disabled","");else kept_element("as-owner-clear")->RemoveAttribute("disabled");
    Rml::ElementList headers;kept_element("as-header")->GetElementsByClassName(headers,"as-sort");
    for(auto* header:headers)header->SetClass("selected",header->GetAttribute<int>("data-column",-1)==a.column);
    a.offset=SIZE_MAX;a.shown.clear();filter_area_search();render_area_search(true);
}

void Ui::open_area_search() {
    auto& a=area_search_;
    kept_element("menu-world-popup")->SetClass("gone",true);
    if(!a.open){a.open=true;refresh_area_search();}
    auto* window=static_cast<UiWindow*>(kept_element("area-search"));
    window->SetOpen(true);window->Activate();
    sync_area_search_controls();
}

// Everything is learnt again, the unavailable asked for anew.
void Ui::refresh_area_search() {
    auto& a=area_search_;
    a.entries.clear();a.rows.clear();a.next_scan={};a.next_request={};a.request=true;a.dirty=true;
}

bool Ui::area_search_scan_due() {
    auto& a=area_search_;
    if(!a.open)return false;
    const auto now=Clock::now();
    if(now<a.next_scan)return false;
    a.next_scan=now+std::chrono::seconds(1);return true;
}

void Ui::set_area_objects(std::vector<area_search::Object> objects,std::uint64_t agent_region,const SelectionKey& selected) {
    auto& a=area_search_;
    if(agent_region!=a.region){a.region=agent_region;a.entries.clear();}
    a.selected=selected;
    const auto scan=++a.scan;
    for(auto& object:objects) {
        if(object.root.id==session::Uuid{})continue;
        auto& entry=a.entries[object.root.id];
        entry.object=std::move(object);entry.seen=scan;
    }
    std::erase_if(a.entries,[&](const auto& item){return item.second.seen!=scan;});
    a.request=true;
    filter_area_search();
}

void Ui::request_area_properties() {
    auto& a=area_search_;
    if(!session_)return;
    const auto now=Clock::now();
    std::map<std::uint64_t,std::size_t> outstanding;
    std::map<std::uint64_t,std::vector<AreaSearchEntry*>> wanted;
    for(auto& [id,entry]:a.entries) {
        if(entry.ready || !entry.object.root.region || !entry.object.root.local)continue;
        if(entry.attempts && now-entry.requested<request_timeout)++outstanding[entry.object.root.region];
        else if(entry.attempts<max_attempts)wanted[entry.object.root.region].push_back(&entry);
    }
    for(auto& [region,entries]:wanted) {
        auto& out=outstanding[region];
        if(out>refill_below)continue;
        // Nearest first; one slow region does not hold up its neighbours.
        std::sort(entries.begin(),entries.end(),[](const AreaSearchEntry* x,const AreaSearchEntry* y){return x->object.metres<y->object.metres;});
        session::PropertyRequest request;request.region=region;
        std::size_t taken=0;
        for(const auto* entry:entries) {
            if(out+taken>=max_outstanding)break;
            request.roots.push_back(entry->object.root.local);++taken;
        }
        if(a.selected.root)
            for(const auto& [id,entry]:a.entries)if(entry.object.key==a.selected && entry.object.root.region==region)request.keep.push_back(entry.object.root.local);
        if(!session_->request_properties(std::move(request)))continue;
        for(std::size_t i=0;i<taken;++i){entries[i]->requested=now;++entries[i]->attempts;}
        out+=taken;
    }
}

void Ui::note_area_properties(const session::ObjectProperties& properties) {
    auto& a=area_search_;
    if(!a.open)return;
    const auto found=a.entries.find(properties.id);
    if(found==a.entries.end())return;
    auto& entry=found->second;
    entry.owner=properties.owner;entry.name=properties.name;entry.description=properties.description;
    entry.folded_name=area_search::fold(entry.name);entry.folded_description=area_search::fold(entry.description);
    entry.for_sale=properties.sale_type!=session::sale_not;entry.ready=true;
    a.request=true;a.dirty=true;
}

bool Ui::area_search_only(const session::Uuid& id,const SelectionKey& selected) const {
    const auto& a=area_search_;
    if(!a.open)return false;
    const auto found=a.entries.find(id);
    return found!=a.entries.end() && (!selected.root || found->second.object.key!=selected);
}

void Ui::filter_area_search() {
    auto& a=area_search_;
    a.dirty=false;a.rows.clear();
    const auto now=Clock::now();
    std::size_t loading=0,unavailable=0;
    const bool has_query=a.query.valid() && !a.query.empty();
    for(const auto& [id,entry]:a.entries) {
        if(!entry.ready){if(entry.attempts>=max_attempts && now-entry.requested>=request_timeout)++unavailable;else ++loading;}
        const auto flags=entry.object.flags;
        if(!a.query.valid() || (a.payable && !(flags&world::object_takes_money_flag)) || (a.scripted && !(flags&world::object_scripted_flag)) ||
           (a.mine && !(flags&world::object_you_owner_flag)) || (a.owner!=session::Uuid{} && (!entry.ready || entry.owner!=a.owner)) ||
           (a.for_sale && (!entry.ready || !entry.for_sale)) || (has_query && !entry.ready) ||
           !a.query.matches(entry.folded_name,entry.folded_description,a.fuzzy))continue;
        a.rows.push_back(&entry);
    }
    const auto flag_order=[](const AreaSearchEntry& e){return int(bool(e.object.flags&world::object_takes_money_flag))*4+int(bool(e.object.flags&world::object_scripted_flag))*2+int(e.ready && e.for_sale);};
    std::stable_sort(a.rows.begin(),a.rows.end(),[&](const AreaSearchEntry* x,const AreaSearchEntry* y) {
        int order=0;
        if(a.column==1)order=x->name.compare(y->name);
        else if(a.column==2)order=x->description.compare(y->description);
        else if(a.column==3)order=flag_order(*y)-flag_order(*x);
        if(order==0)order=x->object.metres<y->object.metres ? -1 : x->object.metres>y->object.metres ? 1 : 0;
        return a.descending ? order>0 : order<0;
    });
    a.status=!a.query.valid() ? "Invalid query: check quotes, parentheses, and AND / OR / NOT operands."
        : !session_ || !a.region ? "Log in to search nearby objects."
        : std::to_string(a.rows.size())+" of "+std::to_string(a.entries.size())+" objects \xC2\xB7 "+std::to_string(loading)+" loading \xC2\xB7 "+std::to_string(unavailable)+" unavailable";
    text("as-status",a.status);
    a.offset=SIZE_MAX;
}

void Ui::render_area_search(bool force) {
    auto& a=area_search_;
    auto* list=kept_element("as-list");
    if(!list || !context_)return;
    const float ratio=context_->GetDensityIndependentPixelRatio(),row=row_height*ratio;
    const auto offset=std::size_t(std::max(0.f,list->GetScrollTop())/row);
    const auto visible=std::clamp(std::size_t(std::max(list->GetClientHeight()/row,1.f))+8,std::size_t(16),std::size_t(256));
    if(!force && offset==a.offset && visible==a.visible)return;
    a.offset=offset;a.visible=visible;
    const auto now=Clock::now();
    const std::size_t first=std::min(offset,a.rows.size()),last=std::min(a.rows.size(),first+visible);
    std::string rml;
    for(std::size_t i=first;i<last;++i) {
        const auto& entry=*a.rows[i];
        const bool failed=!entry.ready && entry.attempts>=max_attempts && now-entry.requested>=request_timeout;
        const std::string name=entry.ready ? (entry.name.empty() ? "(Unnamed)" : readable(entry.name)) : failed ? "Unavailable (Refresh to retry)" : "Loading...";
        std::string flags;
        if(entry.object.flags&world::object_takes_money_flag)flags+="Payable ";
        if(entry.object.flags&world::object_scripted_flag)flags+="Scripted ";
        if(entry.ready && entry.for_sale)flags+="For sale";
        const auto id=session::inventory_uuid(entry.object.root.id);
        rml+="<div class=\"as-item"+std::string(entry.object.root.id==a.chosen ? " selected" : "")+"\" data-id=\""+id+"\">"
             "<span class=\"as-metres\">"+metres_text(entry.object.metres)+"</span><span class=\"as-name\">"+encode(name)+"</span>"
             "<span class=\"as-desc\">"+encode(readable(entry.description))+"</span><span class=\"as-flags\">"+flags+"</span></div>";
    }
    if(rml!=a.shown){a.shown=rml;kept_element("as-list-rows")->SetInnerRML(rml);}
    const auto spacer=[&](const char* id,std::size_t rows) {
        auto* element=kept_element(id);const auto value=std::to_string(rows*row_height)+"dp";
        if(element->GetAttribute<Rml::String>("data-height","")!=value){element->SetAttribute("data-height",value);element->SetProperty("height",value);}
    };
    spacer("as-list-top",first);spacer("as-list-bottom",a.rows.size()-last);
}

void Ui::set_area_owner(const session::Uuid& owner,std::string name) {
    auto& a=area_search_;
    a.owner=owner;a.owner_name=owner==session::Uuid{} ? std::string{} : name.empty() ? session::inventory_uuid(owner) : std::move(name);
    if(owner!=session::Uuid{}){a.mine=false;kept_element("as-mine")->RemoveAttribute("checked");}
    text("as-owner-name",owner==session::Uuid{} ? std::string("Anyone") : listed_name(owner,a.owner_name));
    if(owner==session::Uuid{})kept_element("as-owner-clear")->SetAttribute("disabled","");else kept_element("as-owner-clear")->RemoveAttribute("disabled");
    filter_area_search();render_area_search(true);
}

// The resident search under Choose: its results, as they come.
void Ui::render_area_owner_results() {
    auto& a=area_search_;
    if(!session_ || !a.owner_query)return;
    const auto search=session_->avatar_search();
    std::string key=search.query==*a.owner_query ? (search.done ? "d" : "w") : "x";
    if(search.query==*a.owner_query)for(const auto& [id,name]:search.results)key+=session::inventory_uuid(id)+name+';';
    if(key==a.owner_shown)return;
    a.owner_shown=key;
    std::string rml;
    if(key=="x"){}
    else if(!search.done)rml="<div class=\"as-owner-note\">Searching...</div>";
    else if(search.results.empty())rml="<div class=\"as-owner-note\">No one found</div>";
    else for(const auto& [id,name]:search.results)
        rml+="<button class=\"flat as-owner-result\" data-id=\""+session::inventory_uuid(id)+"\" data-name=\""+encode(name)+"\">"+encode(name)+"</button>";
    kept_element("as-owner-results")->SetInnerRML(rml);
}

void Ui::update_area_search() {
    auto& a=area_search_;
    if(!a.open || !document_)return;
    const auto now=Clock::now();
    if(a.dirty && now>=a.next_filter){a.next_filter=now+std::chrono::milliseconds(250);filter_area_search();}
    if(a.request && now>=a.next_request){a.request=false;a.next_request=now+std::chrono::milliseconds(250);request_area_properties();}
    render_area_search(a.offset==SIZE_MAX);
    render_area_owner_results();
}

std::optional<SelectionKey> Ui::hovered_area_object() const {
    const auto& a=area_search_;
    if(!a.open || !context_ || !kept_element("object-menu")->IsClassSet("gone"))return {};
    for(const auto* element=context_->GetHoverElement();element;element=element->GetParentNode())
        if(element->IsClassSet("as-item")) {
            const auto id=session::parse_uuid(element->GetAttribute<Rml::String>("data-id",""));
            const auto found=id ? a.entries.find(*id) : a.entries.end();
            if(found==a.entries.end())return {};
            return found->second.object.key;
        }
    return {};
}

bool Ui::area_search_event(Rml::Event& event) {
    auto& a=area_search_;
    auto* element=event.GetCurrentElement();
    const auto& id=element->GetId();
    const auto type=event.GetType();
    if(id=="menu-area-search"){if(type=="click")open_area_search();return true;}
    if(id=="area-search") {
        if(type=="windowclose") {
            a.open=false;a.entries.clear();a.rows.clear();a.menu.reset();a.owner_query.reset();
            a.shown.clear();kept_element("as-list-rows")->SetInnerRML("");
        }
        return true;
    }
    if(!id.starts_with("as-") && !element->IsClassSet("as-sort"))return false;
    const auto checked=[&]{return element->HasAttribute("checked");};
    if(id=="as-query" && type=="change") {
        a.query_text=input(element)->GetValue();a.query.parse(area_search::fold(trim(a.query_text)));
        filter_area_search();render_area_search(true);return true;
    }
    if(id=="as-radius" && type=="change") {
        const auto value=std::strtof(trim(input(element)->GetValue()).c_str(),nullptr);
        if(std::isfinite(value) && value>=1){a.radius=std::min(value,4096.f);a.next_scan={};}
        return true;
    }
    if(type=="change") {
        bool* option=id=="as-fuzzy" ? &a.fuzzy : id=="as-payable" ? &a.payable : id=="as-scripted" ? &a.scripted : id=="as-for-sale" ? &a.for_sale : id=="as-mine" ? &a.mine : nullptr;
        if(option) {
            *option=checked();
            if(id=="as-mine" && a.mine && a.owner!=session::Uuid{}){set_area_owner({},{});return true;}
            filter_area_search();render_area_search(true);return true;
        }
    }
    if(id=="as-refresh" && type=="click"){refresh_area_search();return true;}
    if(id=="as-owner-clear" && type=="click"){if(!element->HasAttribute("disabled"))set_area_owner({},{});return true;}
    if(id=="as-owner-choose" && type=="click") {
        auto* picker=kept_element("as-owner-picker");const bool open=picker->IsClassSet("gone");
        picker->SetClass("gone",!open);element->SetClass("selected",open);
        if(open)kept_element("as-owner-input")->Focus();
        return true;
    }
    if(id=="as-owner-input" && type=="keydown") {
        const auto key=event.GetParameter<int>("key_identifier",0);
        if(key==Rml::Input::KI_ESCAPE){kept_element("as-owner-choose")->Click();return true;}
        if(key!=Rml::Input::KI_RETURN)return true;
        const auto name=trim(input(element)->GetValue());
        a.owner_shown.clear();
        if(name.size()<3){a.owner_query.reset();kept_element("as-owner-results")->SetInnerRML("<div class=\"as-owner-note\">Type at least three letters</div>");return true;}
        a.owner_query=session_ ? session_->search_avatars(name) : std::nullopt;
        if(!a.owner_query)kept_element("as-owner-results")->SetInnerRML("<div class=\"as-owner-note\">Search is unavailable right now</div>");
        else render_area_owner_results();
        return true;
    }
    if(id=="as-owner-results" && type=="click") {
        for(auto* at=event.GetTargetElement();at && at!=element;at=at->GetParentNode())
            if(at->IsClassSet("as-owner-result")) {
                if(const auto owner=session::parse_uuid(at->GetAttribute<Rml::String>("data-id",""))) {
                    set_area_owner(*owner,at->GetAttribute<Rml::String>("data-name",""));
                    kept_element("as-owner-picker")->SetClass("gone",true);kept_element("as-owner-choose")->SetClass("selected",false);
                }
                break;
            }
        return true;
    }
    if(element->IsClassSet("as-sort") && type=="click") {
        const int column=element->GetAttribute<int>("data-column",0);
        if(column==a.column)a.descending=!a.descending;else{a.column=column;a.descending=false;}
        Rml::ElementList headers;kept_element("as-header")->GetElementsByClassName(headers,"as-sort");
        for(auto* header:headers)header->SetClass("selected",header==element);
        filter_area_search();render_area_search(true);return true;
    }
    if(id=="as-list") {
        if(type=="scroll"){render_area_search(false);return true;}
        if(type=="mousedown")
            for(auto* at=event.GetTargetElement();at && at!=element;at=at->GetParentNode())
                if(at->IsClassSet("as-item")) {
                    const auto object=session::parse_uuid(at->GetAttribute<Rml::String>("data-id",""));
                    const auto found=object ? a.entries.find(*object) : a.entries.end();
                    if(found==a.entries.end())break;
                    // The rows stay as they are while their own event runs: only the selection moves.
                    a.chosen=*object;a.shown.clear();
                    if(auto* rows=kept_element("as-list-rows"))for(int i=0;i<rows->GetNumChildren();++i)rows->GetChild(i)->SetClass("selected",rows->GetChild(i)==at);
                    if(event.GetParameter<int>("button",0)==1)
                        a.menu=AreaMenu{found->second.object.key,int(event.GetParameter<float>("mouse_x",0.f)),int(event.GetParameter<float>("mouse_y",0.f))};
                    break;
                }
        return true;
    }
    return false;
}
}
