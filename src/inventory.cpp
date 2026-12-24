#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "inventory.h"
#include "session_gate.h"
#include "inventory_keywords.h"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cctype>
#include <charconv>
#include <ctime>
#include <fstream>
#include <unordered_set>

namespace prism::session {
std::vector<InventoryItem> merge_outfit_items(const std::vector<InventoryItem>& current,const std::vector<InventoryItem>& selected,bool remove) {
    std::set<std::string> ids;std::set<unsigned> bodyparts;
    for(const auto& item:selected){ids.insert(item.id);if(item.type=="bodypart" || item.type=="13")bodyparts.insert(item.flags&255);}
    std::vector<InventoryItem> result;
    for(const auto& item:current) {
        const bool body=item.type=="bodypart" || item.type=="13";
        if(remove ? body || !ids.contains(item.id) : !ids.contains(item.id) && !(body && bodyparts.contains(item.flags&255)))result.push_back(item);
    }
    if(!remove)result.insert(result.end(),selected.begin(),selected.end());
    return result;
}
bool protected_inventory_folder(std::int64_t type) {
    switch (type) {
    case 0: case 1: case 2: case 3: case 5: case 6: case 7: case 8: case 10: case 13:
    case 14: case 15: case 16: case 20: case 21: case 23: case 46: case 48: case 49:
    case 50: case 51: case 52: case 56: case 57: return true;
    default: return false;
    }
}
namespace {
using Object=Value::Object;
const InventoryItem& inventory_item_target(const InventoryItem& source,const std::map<std::string,InventoryItem,std::less<>>& items) {
    const auto* item=&source;std::set<std::string> seen;
    while ((item->type=="link" || item->type=="24") && seen.insert(item->id).second) {
        auto target=items.find(item->linked.empty()?item->asset:item->linked);if(target==items.end())break;item=&target->second;
    }
    return *item;
}
std::string inventory_type_key(const InventoryItem& item) {
    auto type=item.type;
    static const std::map<std::string,std::string> types{{"texture","0"},{"sound","1"},{"callcard","2"},{"landmark","3"},{"clothing","5"},{"object","6"},{"notecard","7"},{"bodypart","13"},{"animatn","20"},{"gesture","21"},{"link","24"},{"link_f","25"},{"mesh","49"},{"settings","56"},{"material","57"}};
    if(auto canonical=types.find(type);canonical!=types.end())type=canonical->second;
    if(type=="5" || type=="13")type+=":"+std::to_string(item.flags&255);
    return type;
}
const Value* field(const Object& o,std::string_view k) { const auto it=o.find(k); return it==o.end()?nullptr:&it->second; }
const Object* object(const Value* v) { return v?std::get_if<Object>(&v->data):nullptr; }
const Value::Array* array(const Value* v) { return v?std::get_if<Value::Array>(&v->data):nullptr; }
std::string string(const Value* v) {
    if (!v) return {};
    if (auto* s=std::get_if<std::string>(&v->data)) return *s;
    if (auto* n=std::get_if<std::int64_t>(&v->data)) return std::to_string(*n);
    return {};
}
std::int64_t number(const Value* v,std::int64_t fallback=-1) {
    if (v) if (auto* n=std::get_if<std::int64_t>(&v->data)) return *n;
    return fallback;
}
std::uint32_t mask(const Value* v) {
    if (v) {
        if (const auto* n=std::get_if<std::int64_t>(&v->data)) return std::uint32_t(*n);
        if (const auto* s=std::get_if<std::string>(&v->data)) if (auto b=decode_base64(*s,4); b && b->size()==4)
            return (std::uint32_t((*b)[0])<<24)|(std::uint32_t((*b)[1])<<16)|(std::uint32_t((*b)[2])<<8)|(*b)[3];
    }
    return 0;
}
std::string id(const Value* v) { auto s=string(v); auto u=parse_uuid(s); return u?inventory_uuid(*u):std::string{}; }
std::string folded(std::string s) {
    if (s.empty()) return s;
    const int size=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),nullptr,0);
    if (size>0) {
        std::wstring source(size,L'\0'); MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),int(s.size()),source.data(),size);
        const int mapped=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,source.data(),size,nullptr,0,nullptr,nullptr,0);
        if (mapped>0) {
            std::wstring lower(mapped,L'\0'); LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,source.data(),size,lower.data(),mapped,nullptr,nullptr,0);
            const int bytes=WideCharToMultiByte(CP_UTF8,0,lower.data(),mapped,nullptr,0,nullptr,nullptr);
            if (bytes>0) { std::string result(bytes,'\0'); WideCharToMultiByte(CP_UTF8,0,lower.data(),mapped,result.data(),bytes,nullptr,nullptr); return result; }
        }
    }
    for (auto& c:s) c=char(std::tolower(static_cast<unsigned char>(c))); return s;
}
std::string safe_name(const Value* v) { auto s=string(v); if (s.size()>1024 || s.find('\0')!=s.npos) return {}; return s; }
bool sort_by_date(InventorySort sort) {
    return sort==InventorySort::date_ascending || sort==InventorySort::date_descending;
}
bool date_before(std::int64_t a,std::int64_t b,InventorySort sort) {
    if (a<=0 || b<=0) return a>0;
    return sort==InventorySort::date_descending ? a>b : a<b;
}
template<class Record>
bool name_before(const Record& a,const Record& b,InventorySort sort) {
    if (a.sort_key==b.sort_key) return a.id<b.id;
    return sort==InventorySort::name_descending ? a.sort_key>b.sort_key : a.sort_key<b.sort_key;
}
// System folders lead every sort order, then Trash, then everything else.
int folder_group(std::int64_t type) { return type==14 ? 1 : protected_inventory_folder(type) ? 0 : 2; }
bool folder_before(const InventoryFolder& a,const InventoryFolder& b,InventorySort sort=InventorySort::name_ascending) {
    const int first=folder_group(a.preferred_type), second=folder_group(b.preferred_type);
    return first!=second ? first<second : name_before(a,b,sort);
}
}
bool InventorySearch::matches(std::string_view name) const {
    if (any_of.empty()) return true;
    return std::any_of(any_of.begin(),any_of.end(),[&](const auto& all){
        return std::all_of(all.begin(),all.end(),[&](const Term& term){return (name.find(term.text)!=std::string_view::npos)!=term.exclude;});
    });
}
InventorySearch parse_inventory_search(std::string_view query) {
    InventorySearch search;
    const auto trim=[](std::string_view text) {
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front()))) text.remove_prefix(1);
        while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back()))) text.remove_suffix(1);
        return text;
    };
    // A - starts an excluded term only at the start of a word, so "t-shirt" stays one term and "red -hat" excludes hat.
    const auto word_dash=[](std::string_view text,std::size_t at){return text[at]=='-' && (at==0 || std::isspace(static_cast<unsigned char>(text[at-1])));};
    const auto has_word_dash=[&](std::string_view text){for (std::size_t i=0;i<text.size();++i) if (word_dash(text,i)) return true;return false;};
    if (query.empty()) return search;
    // Without operators the whole text, spaces included, is one phrase, exactly as before operators existed.
    if (query.find_first_of("+|")==std::string_view::npos && !has_word_dash(query)) {search.any_of.push_back({{std::string(query),false}});return search;}
    std::vector<InventorySearch::Term> all;
    for (std::size_t at=0;;) {
        const auto end=query.find_first_of("+|",at);
        const auto segment=query.substr(at,end==std::string_view::npos?end:end-at);
        // Within a segment, text before the first word-start - is a phrase; each -term after it is excluded.
        std::size_t start=0;bool exclude=false;
        for (std::size_t i=0;i<=segment.size();++i) {
            if (i<segment.size() && !word_dash(segment,i)) continue;
            const auto text=trim(segment.substr(start,i-start));
            if (!text.empty()) all.push_back({std::string(text),exclude});
            start=i+1;exclude=true;
        }
        if (end==std::string_view::npos || query[end]=='|') {if (!all.empty()) search.any_of.push_back(std::move(all));all.clear();}
        if (end==std::string_view::npos) break;
        at=end+1;
    }
    return search;
}
namespace {
// The system folders kept newest first whatever the order chosen; the inventory roots and My Outfits (48) follow it.
bool newest_first(std::int64_t type) {return protected_inventory_folder(type) && type!=8 && type!=52 && type!=48;}
bool item_before(const InventoryItem& a,const InventoryItem& b,InventorySort sort) {
    if (sort_by_date(sort) && std::max(a.created_at,std::int64_t(0))!=std::max(b.created_at,std::int64_t(0)))
        return date_before(a.created_at,b.created_at,sort);
    return name_before(a,b,sort);
}
std::optional<bool> server_favorite(const Object& record) {
    const auto* favorite=field(record,"favorite");
    if (!favorite) if (const auto* metadata=object(field(record,"metadata"))) favorite=field(*metadata,"favorite");
    if (!favorite) return {};
    const auto* data=object(favorite);
    const auto* toggled=data?field(*data,"toggled"):nullptr;
    const auto* enabled=toggled?std::get_if<bool>(&toggled->data):nullptr;
    return enabled && *enabled;
}
template<class Record>
void match_prefix(InventoryView& view,const Record& record,std::size_t index,std::string_view prefix,bool folder) {
    if (!view.match && !prefix.empty() && record.sort_key.starts_with(prefix))
        view.match=InventoryView::Match{record.id,record.parent,index,folder};
}
InventoryFolder read_folder(const Object& o,const std::string& owner) {
    InventoryFolder f;
    f.id=id(field(o,"folder_id")); if (f.id.empty()) f.id=id(field(o,"category_id")); if (f.id.empty()) f.id=id(field(o,"cat_id"));
    f.parent=id(field(o,"parent_id")); f.owner=owner; f.name=safe_name(field(o,"name"));
    f.version=number(field(o,"version"));
    f.created_at=std::max<std::int64_t>(0, number(field(o,"created_at"),0));
    const auto* preferred=field(o,"type_default"); if (!preferred) preferred=field(o,"type");
    f.preferred_type=preferred?number(preferred,-2):-2; f.sort_key=folded(f.name);
    const auto metadata=[&](const Object& value) {if (auto* t=object(field(value,"thumbnail"))) f.thumbnail=id(field(*t,"asset_id"));};
    metadata(o); if (auto* m=object(field(o,"metadata"))) metadata(*m);
    f.favorite=server_favorite(o).value_or(false);
    if (f.thumbnail.empty()) f.thumbnail=id(field(o,"thumbnail_id"));
    return f;
}
std::optional<InventoryItem> read_item(const Object& o,const std::string& parent) {
    InventoryItem i; i.id=id(field(o,"item_id")); i.parent=id(field(o,"parent_id"));
    if (i.id.empty() || i.parent!=parent) return {};
    i.name=safe_name(field(o,"name")); i.description=safe_name(field(o,"desc"));
    i.type=string(field(o,"type")); i.inventory_type=string(field(o,"inv_type"));
    i.asset=id(field(o,"asset_id")); i.linked=id(field(o,"linked_id"));
    if (i.asset.empty()) if (auto shadow=parse_uuid(string(field(o,"shadow_id")))) {
        const auto magic=parse_uuid("3c115e51-04f4-523c-9fa6-98aff1034730");
        for (std::size_t n=0;n<shadow->size();++n) (*shadow)[n]^=(*magic)[n];
        i.asset=inventory_uuid(*shadow);
    }
    i.flags=mask(field(o,"flags")); i.created_at=number(field(o,"created_at"),0);
    if (auto* p=object(field(o,"permissions"))) {
        i.creator=id(field(*p,"creator_id")); i.owner=id(field(*p,"owner_id")); i.last_owner=id(field(*p,"last_owner_id")); i.group=id(field(*p,"group_id"));
        i.base_mask=mask(field(*p,"base_mask")); i.owner_mask=mask(field(*p,"owner_mask")); i.group_mask=mask(field(*p,"group_mask"));
        i.everyone_mask=mask(field(*p,"everyone_mask")); i.next_owner_mask=mask(field(*p,"next_owner_mask"));
    }
    if (auto* s=object(field(o,"sale_info"))) { i.sale_type=string(field(*s,"sale_type")); i.sale_price=number(field(*s,"sale_price"),0); }
    const auto metadata=[&](const Object& m) {
        if (auto* t=object(field(m,"thumbnail"))) i.thumbnail=id(field(*t,"asset_id"));
        if (auto* s=object(field(m,"script"))) i.runtime=safe_name(field(*s,"runtime"));
    };
    metadata(o); if (auto* m=object(field(o,"metadata"))) metadata(*m);
    i.favorite=server_favorite(o).value_or(false);
    if (i.thumbnail.empty()) i.thumbnail=id(field(o,"thumbnail_id"));
    i.sort_key=folded(i.name); return i;
}
struct FetchedFolder { InventoryFolder folder; std::optional<bool> favorite; };
struct Batch {
    std::int64_t version=-1, created_at=0;
    bool favorite=false;
    std::vector<FetchedFolder> folders;
    std::vector<InventoryItem> items;
    std::vector<InventoryItem> linked; // what its links point to, where the server sent that along
};
// The items a folder's links point to. The server sends each inside its link (_embedded.item) when asked for the
// folder's links: the reference viewer learns what is worn this way (AISAPI::FetchCOF).
void read_linked(const Object* links,std::vector<InventoryItem>& out) {
    if (!links) return;
    for (const auto& [key,value]:*links) {
        const auto* link=object(&value); const auto* embedded=link?object(field(*link,"_embedded")):nullptr;
        const auto* target=embedded?object(field(*embedded,"item")):nullptr; if (!target) continue;
        if (auto item=read_item(*target,id(field(*target,"parent_id")));item && item->linked.empty()) out.push_back(std::move(*item));
    }
}
std::optional<Batch> read_v3(const Value& value,const InventoryFolder& request) {
    const auto* folder=object(&value); if (!folder || id(field(*folder,"category_id"))!=request.id) return {};
    if (const auto* owner=field(*folder,"agent_id");owner && id(owner)!=request.owner) return {};
    if (const auto* parent=field(*folder,"parent_id");parent && id(parent)!=request.parent && !request.parent.empty()) return {};
    Batch batch; batch.version=number(field(*folder,"version")); if (batch.version<0) return {};
    batch.created_at=number(field(*folder,"created_at"),0);
    batch.favorite=server_favorite(*folder).value_or(false);
    const auto* embedded=object(field(*folder,"_embedded")); if (!embedded) return {};
    const auto* categories=object(field(*embedded,"categories")); const auto* items=object(field(*embedded,"items")); const auto* links=object(field(*embedded,"links"));
    if ((!categories || !items || !links) && !(links && (request.preferred_type==46 || request.preferred_type==47))) return {};
    if (categories) for (const auto& [key,value]:*categories) {
        const auto* o=object(&value); if (!o) return {}; auto f=read_folder(*o,request.owner);
        const auto map_id=parse_uuid(key);
        if (f.id.empty() || !map_id || f.id!=inventory_uuid(*map_id) || f.parent!=request.id || f.id==request.id) return {}; batch.folders.push_back({std::move(f),server_favorite(*o)});
    }
    const auto collect=[&](const Object* records,bool link) {
        if (!records) return true;
        for (const auto& [key,value]:*records) {
            const auto* o=object(&value); if (!o) return false; auto item=read_item(*o,request.id);
            const auto map_id=parse_uuid(key);
            if (!item || !map_id || item->id!=inventory_uuid(*map_id)) return false;
            if (link && item->type.empty()) item->type="link";
            batch.items.push_back(std::move(*item));
        }
        return true;
    };
    if (!collect(items,false) || !collect(links,true)) return {};
    read_linked(links,batch.linked);
    return batch;
}
std::optional<HttpsUrl> inventory_record_url(const HttpsUrl& base,const std::string& id,bool folder,bool children=false,bool links=false) {
    if (!parse_uuid(id)) return {};
    auto path=base.path(); const auto query_at=path.find(L'?');
    const auto query=query_at==std::wstring::npos?std::wstring{}:path.substr(query_at+1);
    if (query_at!=std::wstring::npos) path.resize(query_at);
    if (!path.empty() && path.back()==L'/') path.pop_back();
    const std::wstring suffix(id.begin(),id.end());
    path+=(folder?L"/category/":L"/item/")+suffix;
    if (links) path+=L"/links"; else if (children) path+=L"/children?depth=0";
    if (!query.empty()) path+=(children && !links?L"&":L"?")+query;
    return parse_https_url(L"https://"+base.host()+L":"+std::to_wstring(base.port())+path);
}
// Inventory failures the window can only summarize ("Some folders failed to load", a request's status), written in
// full beside the inventory cache: inventory-errors.log, and the server's reply for a folder that would not load.
void log_failure(const std::filesystem::path& cache,const std::string& text,const std::string& folder={},const HttpResult* ais=nullptr,const HttpResult* legacy=nullptr) {
    if (cache.empty()) return;
    std::error_code ec; const auto directory=cache.parent_path().parent_path(); std::filesystem::create_directories(directory/L"failures",ec);
    char stamp[32]; const auto now=std::time(nullptr); std::tm utc{}; gmtime_s(&utc,&now); std::strftime(stamp,sizeof(stamp),"%Y-%m-%d %H:%M:%SZ",&utc);
    if (std::ofstream log(directory/L"inventory-errors.log",std::ios::app|std::ios::binary);log) log<<stamp<<' '<<text<<'\n';
    for (const auto& [reply,suffix]:{std::pair{ais,"-ais.xml"},std::pair{legacy,"-fetch.xml"}}) if (reply && !reply->body.empty())
        if (std::ofstream out(directory/L"failures"/(folder+suffix),std::ios::binary|std::ios::trunc);out) out.write(reinterpret_cast<const char*>(reply->body.data()),std::streamsize(reply->body.size()));
}
}

std::string inventory_folded(std::string text) { return folded(std::move(text)); }
std::string inventory_uuid(const Uuid& id) {
    constexpr char hex[]="0123456789abcdef"; std::string s; s.reserve(36);
    for (unsigned i=0;i<16;++i) { if (i==4 || i==6 || i==8 || i==10) s+='-'; s+=hex[id[i]>>4]; s+=hex[id[i]&15]; }
    return s;
}
InventoryBootstrap inventory_bootstrap(const Value::Object& login,const Uuid& agent) {
    InventoryBootstrap out;
    const auto root=[&](const char* key,const char* value) { auto* a=array(field(login,key)); auto* o=a && a->size()==1?object(&a->front()):nullptr; return o?id(field(*o,value)):std::string{}; };
    out.root=root("inventory-root","folder_id"); out.library_root=root("inventory-lib-root","folder_id"); out.library_owner=root("inventory-lib-owner","agent_id");
    const auto collect=[&](const char* key,const std::string& owner) {
        if (auto* a=array(field(login,key)); a && a->size()<=100000) for (const auto& v:*a) if (auto* o=object(&v)) {
            auto f=read_folder(*o,owner); if (f.preferred_type==-2) f.preferred_type=-1; if (!f.id.empty() && !f.name.empty()) out.folders.push_back(std::move(f));
        }
    };
    collect("inventory-skeleton",inventory_uuid(agent)); if (!out.library_owner.empty()) collect("inventory-skel-lib",out.library_owner);
    return out;
}

Inventory::Inventory(InventoryBootstrap bootstrap,std::string agent,std::filesystem::path cache)
    : agent_(std::move(agent)),root_(std::move(bootstrap.root)),library_root_(std::move(bootstrap.library_root)),selected_(root_),cache_(std::move(cache)),
      session_started_(std::chrono::ceil<std::chrono::seconds>(std::chrono::system_clock::now()).time_since_epoch().count()) {
    for (auto& f:bootstrap.folders) { f.sort_key=folded(f.name); folders_.insert_or_assign(f.id,std::move(f)); }
    for (const auto& [key,f]:folders_) if (f.owner==agent_ && key!=root_) {folders_listed_=true;break;}
    if (!root_.empty() && !folders_.contains(root_)) folders_.emplace(root_,InventoryFolder{root_,{},agent_,"My Inventory"});
    if (!library_root_.empty() && !folders_.contains(library_root_)) folders_.emplace(library_root_,InventoryFolder{library_root_,{},bootstrap.library_owner,"Library"});
    for (auto& [key,f]:folders_) if (f.sort_key.empty()) f.sort_key=folded(f.name);
    // The last logout: noted when a session ends, else when the cache was last written, else now.
    last_logout_=session_started_;
    if (!cache_.empty()) {
        std::int64_t noted=0;std::error_code ec;
        if (std::ifstream in(logout_path());in>>noted && noted>0) last_logout_=std::min(noted,session_started_);
        else if (const auto written=std::filesystem::last_write_time(cache_,ec);!ec)
            last_logout_=std::min<std::int64_t>(session_started_,std::chrono::duration_cast<std::chrono::seconds>(std::chrono::clock_cast<std::chrono::system_clock>(written).time_since_epoch()).count());
    }
    load_cache(); expanded_.insert(root_);
    if (!cache_.empty()) log_inventory_requests((cache_.parent_path().parent_path()/L"inventory-requests.log").wstring());
    for (const auto& [id,f]:folders_) if (f.favorite && f.owner==agent_ && id!=root_) favorite_ids_.insert(id);
    for (const auto& [id,item]:items_) if (item.favorite && folders_.at(item.parent).owner==agent_) favorite_ids_.insert(id);
    for (const auto& [id,f]:folders_) if (id!=f.parent) child_folders_[f.parent].push_back(id);
    for (const auto& [id,i]:items_) child_items_[i.parent].push_back(id);
    for (auto& [p,ids]:child_folders_) std::sort(ids.begin(),ids.end(),[&](const auto& a,const auto& b){return folder_before(folders_.at(a),folders_.at(b));});
    for (auto& [p,ids]:child_items_) std::sort(ids.begin(),ids.end(),[&](const auto& a,const auto& b){return items_.at(a).sort_key<items_.at(b).sort_key;});
    for (auto& [key,f]:folders_) if (f.state!=InventoryLoad::complete) queue_locked(key,false);
    // A folder in Received Items that the cache does not hold may have been delivered since the last logout: those are
    // fetched early, and the dates of what is in them say (run).
    if (const auto inbox=inbox_locked();!inbox.empty()) {
        const auto state=folders_.at(inbox).state; inbox_loaded_=state==InventoryLoad::complete || state==InventoryLoad::stale;
        if (const auto inside=child_folders_.find(inbox);inside!=child_folders_.end() && last_logout_<session_started_)
            for (const auto& id:inside->second) if (folders_.at(id).state==InventoryLoad::unknown) {away_.insert(id);queue_locked(id,true);}
    }
    queue_locked(root_,true);
    for (const auto& [key,f]:folders_) if (f.preferred_type==46 || (f.owner==agent_ && f.preferred_type==23)) queue_locked(key,true);
    rebuild_locked();
}
void Inventory::queue_locked(const std::string& id,bool priority) {
    auto it=folders_.find(id); if (it==folders_.end() || it->second.state==InventoryLoad::complete || it->second.state==InventoryLoad::loading) return;
    if (queued_.contains(id)) { if (!priority) return; std::erase(queue_,id); }
    else queued_.insert(id);
    if (priority) queue_.push_front(id); else queue_.push_back(id);
    changed_.notify_all();
}
Inventory::FolderDates Inventory::folder_dates_locked(const std::string& id,unsigned depth) const {
    if (depth>128) return {};
    auto [entry,inserted]=folder_dates_.try_emplace(id);
    if (!inserted) return entry->second;
    FolderDates dates;
    const auto oldest=[&](std::int64_t date) {if (date>0 && (dates.oldest==0 || date<dates.oldest)) dates.oldest=date;};
    if (auto items=child_items_.find(id);items!=child_items_.end()) for (const auto& key:items->second)
        if (auto item=items_.find(key);item!=items_.end()) {dates.newest=std::max(dates.newest,item->second.created_at);oldest(item->second.created_at);}
    if (auto folders=child_folders_.find(id);folders!=child_folders_.end()) for (const auto& key:folders->second) {
        const auto inside=folder_dates_locked(key,depth+1);
        dates.newest=std::max(dates.newest,inside.newest);oldest(inside.oldest);
        if (auto folder=folders_.find(key);folder!=folders_.end()) oldest(folder->second.created_at);
    }
    entry->second=dates;
    return dates;
}
std::int64_t Inventory::folder_date_locked(const std::string& id) const {
    const auto it=folders_.find(id);
    return std::max(it!=folders_.end() ? it->second.created_at : std::int64_t{0},folder_dates_locked(id).newest);
}
// A folder sorted by date shows the date it is sorted by; otherwise its own, else its oldest contents'.
void Inventory::fill_folder_dates_locked(InventoryView& view) const {
    for (auto& value:view.contents) if (auto* folder=std::get_if<InventoryFolder>(&value)) {
        if (sort_by_date(sort_in_locked(folder->parent))) folder->created_at=folder_date_locked(folder->id);
        else if (folder->created_at<=0) folder->created_at=folder_dates_locked(folder->id).oldest;
    }
}
void Inventory::invalidate_folder_date_locked(std::string_view id) {
    for (unsigned depth=0;depth<=128 && !id.empty();++depth) {
        auto cached=folder_dates_.find(id);
        if (cached==folder_dates_.end()) break;
        folder_dates_.erase(cached);
        auto folder=folders_.find(id);
        if (folder==folders_.end()) break;
        id=folder->second.parent;
    }
}
// The items directly in the user's own system folders (Animations, Clothing, Objects, Received Items...) sort by date whatever
// the chosen order, so the newest arrival is on top: a date order keeps its direction, a name order becomes newest first.
// The inventory roots and My Outfits (48) follow the chosen order (set_folders_by_name).
InventorySort Inventory::sort_in_locked(std::string_view folder) const {
    if (sort_by_date(sort_) || folder==root_) return sort_;
    const auto it=folders_.find(folder);
    if (it==folders_.end() || it->second.owner!=agent_) return sort_;
    return newest_first(it->second.preferred_type) ? InventorySort::date_descending : sort_;
}
void Inventory::sort_items_locked(std::vector<const InventoryItem*>& items,std::string_view parent) const {
    const auto sort=sort_in_locked(parent);
    const auto folder=folders_.find(parent);
    // Not in the system folders kept newest first: what just arrived would be lost below the keyword matches.
    const bool promote=!priority_keywords_.empty() && folder!=folders_.end() && inventory_keywords::promotes_in_folder(folder->second.preferred_type) &&
        !(folder->second.owner==agent_ && newest_first(folder->second.preferred_type));
    std::sort(items.begin(),items.end(),[&](auto* a,auto* b) {
        if (promote) {
            const bool first=inventory_keywords::matches(a->name,priority_keywords_),second=inventory_keywords::matches(b->name,priority_keywords_);
            if (first!=second) return first;
        }
        return item_before(*a,*b,sort);
    });
}
void Inventory::set_priority_keywords(std::vector<std::string> keywords) {
    std::lock_guard lock(mutex_);
    if (keywords==priority_keywords_) return;
    priority_keywords_=std::move(keywords);sorted_revision_=UINT64_MAX;++revision_;
}
std::int64_t Inventory::folder_type(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto found=folders_.find(id);
    return found==folders_.end() ? -1 : found->second.preferred_type;
}
// Where the order is by date, the user's own folders sort by their newest activity, newest first, as the reference viewer does
// with "folders always by name" off; the system folders and Trash ahead of them stay by name.
void Inventory::sort_folders_locked(std::vector<std::string>& ids) const {
    std::map<std::string_view,bool,std::less<>> dated;
    const auto by_date=[&](const std::string& parent){auto [it,inserted]=dated.try_emplace(parent,false);if (inserted) it->second=sort_by_date(sort_in_locked(parent));return it->second;};
    std::sort(ids.begin(),ids.end(),[&](const auto& a,const auto& b) {
        const auto& first=folders_.at(a);
        const auto& second=folders_.at(b);
        if (!by_date(first.parent)) return folder_before(first,second);
        const int first_group=folder_group(first.preferred_type),second_group=folder_group(second.preferred_type);
        if (first_group!=second_group) return first_group<second_group;
        if (first_group==2) if (const auto first_date=folder_date_locked(a),second_date=folder_date_locked(b);first_date!=second_date)
            return date_before(first_date,second_date,InventorySort::date_descending);
        return name_before(first,second,InventorySort::name_ascending);
    });
}
void Inventory::fill_worn_locked(InventoryView& view) const {
    if (worn_revision_!=revision_) {
        worn_counts_.clear(); worn_revision_=revision_;
        const auto add=[&](std::string_view parent) {
            for (unsigned depth=0;depth<=128;++depth) {
                const auto folder=folders_.find(parent); if (folder==folders_.end()) break;
                ++worn_counts_[folder->first]; parent=folder->second.parent;
            }
        };
        if (!equipped_.empty()) {
            for (const auto& id:equipped_) if (const auto item=items_.find(id);item!=items_.end()) add(item->second.parent);
            // Links count like the rows they are drawn as: a link to a worn item is worn.
            for (const auto& [id,item]:items_) {
                if (item.type!="link" && item.type!="24") continue;
                if (equipped_.contains(item.linked.empty()?item.asset:item.linked) && !equipped_.contains(id)) add(item.parent);
            }
        }
    }
    if (worn_counts_.empty()) return;
    const auto fill=[&](InventoryFolder& folder) { if (const auto found=worn_counts_.find(folder.id);found!=worn_counts_.end()) folder.worn=found->second; };
    for (auto& row:view.folders) fill(row.folder);
    for (auto& pin:view.pinned_folders) fill(pin.second.folder);
    for (auto& value:view.contents) if (auto* folder=std::get_if<InventoryFolder>(&value)) fill(*folder);
}
void Inventory::set_folders_by_name(bool on) {
    std::lock_guard lock(mutex_);
    const auto sort=on ? InventorySort::name_ascending : InventorySort::date_descending;
    if (folders_by_name_==on && sort_==sort) return;
    folders_by_name_=on; sort_=sort;
    rebuild_locked();
}
bool Inventory::filter_passes_locked(const InventoryItem& item,std::int64_t now) const {
    if (!filter_.restricts()) return true;
    const InventoryItem* base=&item;
    if (item.type=="link" || item.type=="24") if (const auto target=items_.find(item.linked);target!=items_.end()) base=&target->second;
    if (filter_.kinds!=InventoryFilter::every_kind) {
        const auto& t=base->type;const auto is=[&](const char* name,const char* number){return t==name || t==number;};
        int kind=-1;
        if (is("texture","0")) kind=base->inventory_type=="snapshot" || base->inventory_type=="15" ? InventoryFilter::snapshot : InventoryFilter::texture;
        else if (is("sound","1")) kind=InventoryFilter::sound;
        else if (is("callcard","2")) kind=InventoryFilter::calling_card;
        else if (is("landmark","3")) kind=InventoryFilter::landmark;
        else if (is("clothing","5")) kind=InventoryFilter::clothing;
        else if (is("object","6") || is("mesh","49")) kind=InventoryFilter::object;
        else if (is("notecard","7")) kind=InventoryFilter::notecard;
        else if (is("lsltext","10")) kind=InventoryFilter::script;
        else if (is("bodypart","13")) kind=InventoryFilter::body_part;
        else if (is("animatn","20")) kind=InventoryFilter::animation;
        else if (is("gesture","21")) kind=InventoryFilter::gesture;
        else if (is("settings","56")) kind=InventoryFilter::settings;
        else if (is("material","57")) kind=InventoryFilter::material;
        if (kind<0 || !(filter_.kinds & (1u<<kind))) return false;
    }
    if (!filter_.mine || !filter_.others) {
        const bool made=base->creator==agent_;
        if (made ? !filter_.mine : !filter_.others) return false;
    }
    if (filter_.age && filter_.seconds>0) {
        if (item.created_at<=0) return false;
        const bool newer=item.created_at>=now-filter_.seconds;
        if (filter_.age>0 ? !newer : newer) return false;
    }
    return true;
}
void Inventory::set_filter(InventoryFilter filter) {
    std::lock_guard lock(mutex_);
    if (filter_==filter) return;
    filter_=filter;sorted_revision_=UINT64_MAX;
    rebuild_locked();
}
void Inventory::set_recent_range(std::int64_t seconds) {
    std::lock_guard lock(mutex_);
    if (recent_seconds_==seconds) return;
    recent_seconds_=seconds;recent_revision_=UINT64_MAX;++revision_;
}
std::filesystem::path Inventory::logout_path() const {auto path=cache_;return path.replace_extension(L".logout");}
// By the date an item carries, as Second Life's Recent tab: when it was acquired. What arrived this session counts from
// the login if its date is older (the contents of a given folder can keep theirs).
const std::vector<std::string>& Inventory::recent_ids_locked(std::int64_t now) const {
    if (recent_revision_==revision_) return recent_ids_;
    recent_ids_.clear();recent_revision_=revision_;
    const auto since=recent_seconds_>0 ? now-recent_seconds_ : last_logout_;
    for (const auto& [id,item]:items_)
        if (item.created_at>=since || (session_started_>=since && recent_items_.contains(id))) recent_ids_.push_back(id);
    return recent_ids_;
}
void Inventory::rebuild_locked() {
    tree_.clear(); selected_folder_index_.reset();
    search_paths_.clear(); search_items_.clear();
    std::unordered_set<std::string> seen;
    const bool filtering=filter_.restricts(), prune=pruned_locked();
    if (!query_.empty() || filtering) {
        const auto now=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        // A folder found by its name counts only while nothing filters items: a filter is about what the items are.
        for (auto folder=folders_.begin();folder!=folders_.end();++folder) {
            if (filtering || query_.empty() || !search_.matches(folder->second.sort_key)) continue;
            for (auto ancestor=folder;ancestor!=folders_.end() && search_paths_.insert(ancestor->first).second;
                 ancestor=folders_.find(ancestor->second.parent)) {}
        }
        // Items by name too: the folders that hold them stay in the tree, and the contents show only them.
        for (const auto& [id,item]:items_) {
            if ((!query_.empty() && !search_.matches(item.sort_key)) || !filter_passes_locked(item,now)) continue;
            search_items_.insert(id);
            for (auto ancestor=folders_.find(item.parent);ancestor!=folders_.end() && search_paths_.insert(ancestor->first).second;
                 ancestor=folders_.find(ancestor->second.parent)) {}
        }
    }
    const auto walk=[&](auto&& self,const std::string& key,unsigned depth)->void {
        auto it=folders_.find(key);
        if (it==folders_.end() || depth>128 || (prune && !search_paths_.contains(key)) || !seen.insert(key).second) return;
        const auto children=child_folders_.find(key);
        const bool has_children=children!=child_folders_.end() && std::any_of(children->second.begin(),children->second.end(),
            [&](const auto& child){return !prune || search_paths_.contains(child);});
        const bool open=query_.empty() ? expanded_.contains(key) : has_children && !search_collapsed_.contains(key);
        if (key==selected_) selected_folder_index_=tree_.size();
        tree_.push_back({it->second,depth,open,key==selected_,has_children});
        if (open && has_children) {
            auto ordered=children->second;
            if (prune) std::erase_if(ordered,[&](const auto& child){return !search_paths_.contains(child);});
            sort_folders_locked(ordered);
            for (const auto& child:ordered) self(self,child,depth+1);
        }
    };
    walk(walk,root_,0); if (!library_root_.empty()) walk(walk,library_root_,0);
    ++revision_;
}
const Inventory::FilteredTree& Inventory::filtered_tree_locked(InventoryTab tab) const {
    return filtered_trees_[static_cast<unsigned>(tab)-1];
}
Inventory::FilteredTree& Inventory::filtered_tree_locked(InventoryTab tab) {
    return filtered_trees_[static_cast<unsigned>(tab)-1];
}
void Inventory::select(std::string id,InventoryTab tab) {
    std::lock_guard lock(mutex_); if (!folders_.contains(id)) return;
    if (tab!=InventoryTab::all) {
        filtered_tree_locked(tab).selected=std::move(id);
        ++revision_; return;
    }
    selected_=std::move(id); queue_locked(selected_,true); rebuild_locked();
}
void Inventory::enter(std::string id,InventoryTab tab) {
    std::lock_guard lock(mutex_); if (!folders_.contains(id)) return;
    auto* tree=tab==InventoryTab::all?nullptr:&filtered_tree_locked(tab);
    if (tree) tree->selected=id;
    else {selected_=id; queue_locked(id,true);}
    std::unordered_set<std::string> seen;
    while (!id.empty() && seen.insert(id).second) {
        auto it=folders_.find(id); if (it==folders_.end()) break;
        if (tree) tree->collapsed.erase(id);
        else if (query_.empty()) expanded_.insert(id);
        else search_collapsed_.erase(id);
        id=it->second.parent;
    }
    if (tree) {++revision_; return;}
    rebuild_locked();
}
void Inventory::toggle(std::string id,InventoryTab tab) {
    std::lock_guard lock(mutex_); if (!folders_.contains(id)) return;
    if (tab!=InventoryTab::all) {
        auto& collapsed=filtered_tree_locked(tab).collapsed;
        if (!collapsed.erase(id)) collapsed.insert(id);
        ++revision_; return;
    }
    if (!query_.empty()) {
        if (!search_collapsed_.erase(id)) search_collapsed_.insert(id);
        rebuild_locked();
        return;
    }
    if (!expanded_.erase(id)) { expanded_.insert(id); queue_locked(id,true); } rebuild_locked();
}
bool Inventory::roll_up(std::string id,InventoryTab tab) {
    std::lock_guard lock(mutex_); if (!folders_.contains(id)) return false;
    std::vector<std::string> below;std::vector<std::string> pending{id};std::set<std::string> seen;
    while (!pending.empty()) {
        auto key=std::move(pending.back());pending.pop_back();if (!seen.insert(key).second) continue;
        if (auto children=child_folders_.find(key);children!=child_folders_.end()) pending.insert(pending.end(),children->second.begin(),children->second.end());
        below.push_back(std::move(key));
    }
    if (tab!=InventoryTab::all) {
        auto& collapsed=filtered_tree_locked(tab).collapsed;if (collapsed.contains(id)) return false;
        collapsed.insert(below.begin(),below.end());++revision_;return true;
    }
    if (!query_.empty()) {if (search_collapsed_.contains(id)) return false;search_collapsed_.insert(below.begin(),below.end());rebuild_locked();return true;}
    if (!expanded_.contains(id)) return false;
    for (const auto& key:below) expanded_.erase(key);
    rebuild_locked();return true;
}
void Inventory::roll_up_all(InventoryTab tab) {
    std::lock_guard lock(mutex_);
    const auto root=[&](const std::string& id){return id==root_ || id==library_root_;};
    if (tab!=InventoryTab::all) {auto& collapsed=filtered_tree_locked(tab).collapsed;for (const auto& [id,folder]:folders_) if (!root(id)) collapsed.insert(id);++revision_;return;}
    if (!query_.empty()) {for (const auto& [id,folder]:folders_) if (!root(id)) search_collapsed_.insert(id);rebuild_locked();return;}
    std::erase_if(expanded_,[&](const auto& id){return !root(id);});rebuild_locked();
}
void Inventory::toggle_pin(std::string id) {
    std::lock_guard lock(mutex_);
    if (!folders_.contains(id)) return;
    if (!expanded_pins_.erase(id)) {
        expanded_pins_.insert(id);
        queue_locked(id,true);
    }
    ++revision_;
}
void Inventory::search(std::string text) {
    if (text.size()>1024) text.resize(1024);
    std::lock_guard lock(mutex_);
    if (query_==text) return;
    query_=std::move(text);
    search_=parse_inventory_search(folded(query_));
    search_collapsed_.clear();
    rebuild_locked();
}
void Inventory::retry() { std::lock_guard lock(mutex_); for (auto& [key,f]:folders_) if (f.state==InventoryLoad::failed) { f.state=InventoryLoad::unknown; queue_locked(key,true); } status_="Loading"; rebuild_locked(); }
std::optional<InventoryItem> Inventory::resolve_item(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto found=items_.find(id);
    if (found==items_.end()) return {};
    const auto& item=inventory_item_target(found->second,items_);
    if (item.type=="link" || item.type=="24") return {};
    return item;
}
std::optional<std::size_t> Inventory::content_index(std::string_view id) const {
    std::lock_guard lock(mutex_);
    if (const auto folder=folders_.find(id);folder!=folders_.end()) {
        const auto siblings=child_folders_.find(folder->second.parent); if (siblings==child_folders_.end()) return {};
        auto ids=siblings->second; sort_folders_locked(ids);
        const auto at=std::find(ids.begin(),ids.end(),folder->first); if (at==ids.end()) return {};
        return std::size_t(at-ids.begin());
    }
    const auto found=items_.find(id); if (found==items_.end()) return {};
    const auto& parent=found->second.parent;
    std::vector<const InventoryItem*> items;
    if (const auto children=child_items_.find(parent);children!=child_items_.end()) for (const auto& key:children->second) if (const auto it=items_.find(key);it!=items_.end()) items.push_back(&it->second);
    sort_items_locked(items,parent);
    const auto at=std::find(items.begin(),items.end(),&found->second); if (at==items.end()) return {};
    const auto folders=child_folders_.find(parent);
    return (folders==child_folders_.end()?0:folders->second.size())+std::size_t(at-items.begin());
}
std::optional<InventoryItem> Inventory::attachment(std::string_view id) const {
    std::lock_guard lock(mutex_); std::set<std::string> seen;
    for (unsigned depth=0;depth<16;++depth) {
        const auto it=items_.find(id); if (it==items_.end() || !seen.insert(it->first).second) return {};
        const auto& item=it->second;
        if (item.type=="object" || item.type=="6") return item;
        if (item.type!="link" && item.type!="24") return {};
        id=item.linked.empty()?std::string_view(item.asset):std::string_view(item.linked);
    }
    return {};
}
std::optional<InventoryItem> Inventory::clothing(std::string_view id) const {
    std::lock_guard lock(mutex_); std::set<std::string> seen;
    for (unsigned depth=0;depth<16;++depth) {
        auto it=items_.find(id); if (it==items_.end() || !seen.insert(it->first).second) return {};
        const auto& item=it->second;
        if (item.type=="clothing" || item.type=="5" || item.type=="bodypart" || item.type=="13") return item;
        if (item.type!="link" && item.type!="24") return {};
        id=item.linked.empty()?std::string_view(item.asset):std::string_view(item.linked);
    }
    return {};
}
std::optional<std::set<std::string>> Inventory::worn_clothing() const {std::lock_guard lock(mutex_);return worn_clothing_locked();}
std::optional<std::set<std::string>> Inventory::shown_worn_clothing() const {
    std::lock_guard lock(mutex_);
    if (auto now=worn_clothing_locked()) shown_worn_=std::move(now);
    return shown_worn_;
}
std::optional<std::set<std::string>> Inventory::worn_clothing_locked() const {
    const InventoryFolder* cof=nullptr;
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==46) {cof=&folder;break;}
    if (!cof || cof->state!=InventoryLoad::complete) return {};
    std::set<std::string> result;
    if (auto children=child_items_.find(cof->id);children!=child_items_.end()) for (const auto& id:children->second) {
        auto it=items_.find(id); if (it==items_.end()) continue;
        if (it->second.type!="link" && it->second.type!="24") continue;
        const auto target=it->second.linked.empty()?it->second.asset:it->second.linked;
        auto found=items_.find(target);
        if (found!=items_.end() && (found->second.type=="clothing" || found->second.type=="5" || found->second.type=="bodypart" || found->second.type=="13")) result.insert(target);
    }
    return result;
}
std::optional<std::pair<std::int64_t,std::vector<std::string>>> Inventory::bodypart_replacements(std::string_view id) const {
    std::lock_guard lock(mutex_); const auto requested=items_.find(id);
    if (requested==items_.end() || (requested->second.type!="bodypart" && requested->second.type!="13") || requested->second.owner!=agent_ || (requested->second.flags & 255)>3) return {};
    const InventoryFolder* cof=nullptr;
    for (const auto& [key,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==46) {cof=&folder;break;}
    if (!cof || cof->state!=InventoryLoad::complete || cof->version<0) return {};
    std::vector<std::string> replacements;
    if (auto children=child_items_.find(cof->id);children!=child_items_.end()) for (const auto& key:children->second) {
        auto link=items_.find(key); if (link==items_.end()) return {};
        if (link->second.type!="link" && link->second.type!="24") continue;
        const auto linked=link->second.linked.empty()?link->second.asset:link->second.linked;
        auto target=items_.find(linked); std::set<std::string> seen;
        while (target!=items_.end() && (target->second.type=="link" || target->second.type=="24")) {
            if (!seen.insert(target->first).second || seen.size()>16) return {};
            target=items_.find(target->second.linked.empty()?target->second.asset:target->second.linked);
        }
        if (target==items_.end()) return {};
        if ((target->second.type=="bodypart" || target->second.type=="13") && (target->second.flags & 255)==(requested->second.flags & 255) && target->first!=id) replacements.push_back(linked);
    }
    return std::pair{cof->version,std::move(replacements)};
}
void Inventory::log_error(const std::string& text) const {log_failure(cache_,text);}
std::optional<std::int64_t> Inventory::current_outfit_version() const {
    std::lock_guard lock(mutex_);
    for (const auto& [key,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==46)
        return folder.state==InventoryLoad::complete && folder.version>=0 ? std::optional<std::int64_t>{folder.version} : std::nullopt;
    return {};
}
std::optional<std::set<std::string>> Inventory::outfit_link_targets() const {
    std::lock_guard lock(mutex_);
    const InventoryFolder* cof=nullptr;
    for (const auto& [key,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==46) {cof=&folder;break;}
    if (!cof || cof->state!=InventoryLoad::complete) return {};
    std::set<std::string> result;
    if (auto children=child_items_.find(cof->id);children!=child_items_.end()) for (const auto& key:children->second) {
        const auto link=items_.find(key);
        if (link!=items_.end() && (link->second.type=="link" || link->second.type=="24")) result.insert(link->second.linked.empty()?link->second.asset:link->second.linked);
    }
    return result;
}
std::optional<std::vector<InventoryItem>> Inventory::worn_wearables(unsigned wearable) const {
    std::lock_guard lock(mutex_);
    const InventoryFolder* cof=nullptr;
    for (const auto& [key,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==46) {cof=&folder;break;}
    if (!cof || cof->state!=InventoryLoad::complete) return {};
    // Clothing links carry their layer as "@<type*100+order>"; the outermost is the highest.
    std::vector<std::pair<long,InventoryItem>> worn;
    if (auto children=child_items_.find(cof->id);children!=child_items_.end()) for (const auto& key:children->second) {
        const auto link=items_.find(key); if (link==items_.end() || (link->second.type!="link" && link->second.type!="24")) continue;
        const auto& target=inventory_item_target(link->second,items_);
        // A worn item not loaded yet could be the one asked for.
        if ((target.type=="link" || target.type=="24") && (link->second.inventory_type=="wearable" || link->second.inventory_type=="18")) return {};
        const bool bodypart=target.type=="bodypart" || target.type=="13", clothing=target.type=="clothing" || target.type=="5";
        if ((!bodypart && !clothing) || (target.flags & 255)!=wearable) continue;
        long order=-1; const auto& desc=link->second.description;
        if (desc.size()>1 && desc[0]=='@') try {order=std::stol(desc.substr(1));} catch (...) {}
        worn.emplace_back(order,target);
    }
    std::stable_sort(worn.begin(),worn.end(),[](const auto& a,const auto& b){return a.first>b.first;});
    std::vector<InventoryItem> result; for (auto& [order,item]:worn) result.push_back(std::move(item));
    return result;
}
std::vector<InventoryItem> Inventory::folder_wearables(std::string_view folder) const {
    std::lock_guard lock(mutex_);
    std::vector<InventoryItem> result;std::vector<std::string> pending{std::string(folder)};std::set<std::string> visited,added;
    while (!pending.empty()) {
        auto key=std::move(pending.back());pending.pop_back();
        if (!folders_.contains(key) || !visited.insert(key).second) continue;
        if (auto children=child_folders_.find(key);children!=child_folders_.end()) pending.insert(pending.end(),children->second.begin(),children->second.end());
        if (auto items=child_items_.find(key);items!=child_items_.end()) for (const auto& id:items->second) {
            auto it=items_.find(id);std::set<std::string> links;
            while (it!=items_.end() && (it->second.type=="link" || it->second.type=="24") && links.insert(it->first).second)
                it=items_.find(it->second.linked.empty()?it->second.asset:it->second.linked);
            if (it==items_.end()) continue;
            const auto& type=it->second.type;
            if ((type=="object" || type=="6" || type=="clothing" || type=="5") && added.insert(it->first).second) result.push_back(it->second);
        }
    }
    return result;
}
std::optional<std::string> Inventory::parent_of(std::string_view id) const {
    std::lock_guard lock(mutex_);
    if (const auto folder=folders_.find(id);folder!=folders_.end()) return folder->second.parent;
    if (const auto item=items_.find(id);item!=items_.end()) return item->second.parent;
    return {};
}
std::optional<std::vector<InventoryItem>> Inventory::outfit(std::string_view folder) const {
    std::lock_guard lock(mutex_);
    std::vector<InventoryItem> result; std::vector<std::string> pending{std::string(folder)};
    std::set<std::string> visited, added;
    while (!pending.empty()) {
        auto key=std::move(pending.back()); pending.pop_back();
        auto f=folders_.find(key);
        if (f==folders_.end() || f->second.owner!=agent_ || f->second.state!=InventoryLoad::complete || !visited.insert(key).second) return {};
        if (auto children=child_folders_.find(key);children!=child_folders_.end()) pending.insert(pending.end(),children->second.begin(),children->second.end());
        if (auto items=child_items_.find(key);items!=child_items_.end()) for (const auto& id:items->second) {
            auto it=items_.find(id); std::set<std::string> links;
            while (it!=items_.end() && (it->second.type=="link" || it->second.type=="24")) {
                if (!links.insert(it->first).second) return {};
                it=items_.find(it->second.linked.empty()?it->second.asset:it->second.linked);
                if (it==items_.end()) return {};
            }
            if (it!=items_.end() && (it->second.type=="object" || it->second.type=="6") && it->second.owner==agent_ && added.insert(it->first).second) result.push_back(it->second);
        }
    }
    return result;
}
std::optional<OutfitWearSnapshot> Inventory::outfit_wear_snapshot(std::string_view folder,bool any_folder) const {
    std::lock_guard lock(mutex_);OutfitWearSnapshot snapshot;
    auto selected=folders_.find(folder);if(selected==folders_.end() || selected->second.owner!=agent_)return {};
    if(!any_folder && selected->second.preferred_type!=47 && selected->second.preferred_type!=46) {
        if(auto children=child_folders_.find(selected->first);children!=child_folders_.end() && !children->second.empty())return {};
        auto category=folders_.find(selected->second.parent);if(category==folders_.end() || category->second.owner!=agent_)return {};
        auto collections=folders_.find(category->second.parent);if(collections==folders_.end() || collections->second.name!="Collections" || collections->second.owner!=agent_)return {};
        auto prism=folders_.find(collections->second.parent);if(prism==folders_.end() || prism->second.name!="#Prism" || prism->second.parent!=root_ || prism->second.owner!=agent_)return {};
    }
    const InventoryFolder* cof=nullptr;for(const auto& [id,f]:folders_)if(f.owner==agent_ && f.preferred_type==46){cof=&f;break;}
    if(!cof || cof->state!=InventoryLoad::complete)return {};
    auto collect=[&](std::string root,std::vector<InventoryItem>& result,bool recursive) {
        std::vector<std::string> pending{std::move(root)};std::set<std::string> visited,added;
        while(!pending.empty()) {
            auto key=std::move(pending.back());pending.pop_back();auto f=folders_.find(key);
            if(f==folders_.end() || f->second.owner!=agent_ || f->second.state!=InventoryLoad::complete)return false;
            if(!visited.insert(key).second)continue;
            if(recursive)if(auto child=child_folders_.find(key);child!=child_folders_.end())pending.insert(pending.end(),child->second.begin(),child->second.end());
            if(auto child=child_items_.find(key);child!=child_items_.end())for(const auto& id:child->second) {
                auto it=items_.find(id);if(it==items_.end())return false;auto description=it->second.description;std::set<std::string> links;
                if(it->second.type=="link_f" || it->second.type=="25") {
                    if(recursive) {if(selected->second.preferred_type!=47)return false;auto target=it->second.linked.empty()?it->second.asset:it->second.linked;if(!parse_uuid(target))return false;pending.push_back(target);}
                    continue;
                }
                while(it!=items_.end() && (it->second.type=="link" || it->second.type=="24")) {
                    if(!links.insert(it->first).second || links.size()>16)return false;
                    it=items_.find(it->second.linked.empty()?it->second.asset:it->second.linked);
                }
                if(it==items_.end())return false;
                const auto& item=it->second;
                if(item.type!="object" && item.type!="6" && item.type!="clothing" && item.type!="5" && item.type!="bodypart" && item.type!="13")continue;
                if(item.owner!=agent_)return false;
                if(added.insert(item.id).second){result.push_back(item);result.back().sort_key=description;}
            }
        }
        return true;
    };
    if(!collect(std::string(folder),snapshot.desired,selected->second.preferred_type!=46) || !collect(cof->id,snapshot.current,false))return {};
    std::stable_sort(snapshot.desired.begin(),snapshot.desired.end(),[](const auto& a,const auto& b){return a.sort_key<b.sort_key;});
    // Second Life allows 60 clothing layers in total, of any mix of types.
    std::set<unsigned> bodyparts;unsigned layers=0;
    for(const auto& item:snapshot.desired) {
        const auto type=item.flags&255;
        if(item.type=="bodypart" || item.type=="13") {if(type>3 || !bodyparts.insert(type).second)return {};}
        if(item.type=="clothing" || item.type=="5") {if(type<4 || type>16 || ++layers>60)return {};}
    }
    return snapshot;
}
void Inventory::set_equipped(const std::set<std::string>& ids) {
    std::lock_guard lock(mutex_); if (equipped_!=ids) {equipped_=ids; ++revision_;}
}
std::string Inventory::create_folder(std::string_view parent) {std::lock_guard lock(mutex_); return create_folder_locked(parent);}
std::string Inventory::create_folder_locked(std::string_view parent) {
    auto it=folders_.find(parent);
    if (it==folders_.end() || it->second.owner!=agent_ || it->second.preferred_type==46 || it->second.preferred_type==14 || in_trash_locked(parent) || held_inside_locked(parent)) return {};
    Op op; op.kind=Op::Kind::create_folder; op.destination=it->first; op.name="New Folder"; op.failure="Could not create a folder";
    InventoryFolder folder; folder.id=make_id(); folder.parent=it->first; folder.owner=agent_; folder.name=op.name; folder.sort_key=folded(op.name);
    folder.state=InventoryLoad::complete; folder.created_at=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    Change change; change.kind=Change::add_folder; change.id=folder.id; change.folder=true; change.record=folder;
    op.created=folder.id; op.changes.push_back(std::move(change)); op.folders={it->first}; op.uses={it->first};
    auto id=folder.id;
    return queue_op_locked(std::move(op))!=0 ? id : std::string{};
}
std::uint64_t Inventory::create_named_folder(std::string_view parent,std::string name) {
    std::lock_guard lock(mutex_); auto it=folders_.find(parent);
    if (it==folders_.end() || it->second.owner!=agent_ || create_folders_.size()>=16 || name.empty()) return 0;
    const auto ticket=next_folder_ticket_++;
    create_folders_.push_back({it->first,std::move(name),ticket}); changed_.notify_all(); return ticket;
}
std::optional<std::string> Inventory::created_folder(std::uint64_t ticket) {
    std::lock_guard lock(mutex_); auto it=created_folders_.find(ticket);
    if (it==created_folders_.end()) return std::nullopt;
    auto id=std::move(it->second); created_folders_.erase(it); return id;
}
std::vector<Inventory::MoveEntry> Inventory::plan_move_locked(const std::set<std::string>& ids,std::string_view destination) const {
    const auto target=parse_uuid(destination);
    if (ids.empty() || ids.size()>256 || !target || *target==Uuid{}) return {};
    const auto walk=[&](std::string_view id,const auto& visit) {
        for (unsigned depth=0;depth<=128;++depth) {
            const auto folder=folders_.find(id);
            if (folder==folders_.end() || folder->second.owner!=agent_ || !visit(folder->second)) return false;
            if (id==root_) return true;
            id=folder->second.parent;
        }
        return false;
    };
    const auto managed=[](const InventoryFolder& folder) {
        return folder.preferred_type==46 || folder.preferred_type==47 || folder.preferred_type==48 ||
            (folder.preferred_type>=53 && folder.preferred_type<=55);
    };
    bool trash=false;
    if (!walk(destination,[&](const InventoryFolder& folder) {
        trash|=folder.preferred_type==14;
        return !managed(folder) && !ids.contains(folder.id);
    })) return {};
    const bool into_held=held_inside_locked(destination),into_shared=fenced_ && shared_locked(destination);
    std::vector<MoveEntry> plan;
    for (const auto& id:ids) {
        const auto uuid=parse_uuid(id);
        if (!uuid || *uuid==Uuid{}) return {};
        const auto folder=folders_.find(id);
        const auto item=items_.find(id);
        const bool category=folder!=folders_.end();
        if (category) {
            if (id==root_ || folder->second.owner!=agent_ || protected_inventory_folder(folder->second.preferred_type) || managed(folder->second)) return {};
        } else if (item==items_.end() || placeholders_.contains(id) || (!item->second.owner.empty() && item->second.owner!=agent_)) return {};
        const auto& parent=category ? folder->second.parent : item->second.parent;
        bool covered=false;
        if (!walk(parent,[&](const InventoryFolder& ancestor) {
            covered|=ids.contains(ancestor.id);
            return !managed(ancestor);
        })) return {};
        if (covered || parent==destination) continue;
        // What an object holds moves only between two folders it holds (set_held).
        const bool from_held=held_inside_locked(parent);
        if (from_held!=into_held || (category && !into_held && held_folders_.contains(id))) return {};
        if (fenced_ && (shared_locked(parent)!=into_shared || (category && id==child_named_locked(root_,"#RLV")))) return {};
        if (trash) for (const auto& worn:equipped_) {
            const auto equipped=items_.find(worn);
            if (worn==id || (category && equipped!=items_.end() && !walk(equipped->second.parent,[&](const InventoryFolder& ancestor){return ancestor.id!=id;}))) return {};
        }
        plan.push_back({id,parent,category});
    }
    return plan;
}
bool Inventory::can_move(const std::set<std::string>& ids,std::string_view destination) const {
    std::lock_guard lock(mutex_);
    return !plan_move_locked(ids,destination).empty();
}
bool Inventory::move(const std::set<std::string>& ids,std::string_view destination) {std::lock_guard lock(mutex_); return queue_move_locked(ids,destination)!=0;}
std::uint64_t Inventory::queue_move_locked(const std::set<std::string>& ids,std::string_view destination,bool follows) {
    const auto plan=plan_move_locked(ids,destination);
    if (plan.empty()) return 0;
    Op op; op.kind=Op::Kind::move; op.destination=std::string(destination); op.follows=follows;
    const auto target=folders_.find(destination);const bool trash=target!=folders_.end() && target->second.preferred_type==14;
    op.failure=plan.size()==1 ? (trash?"Could not move it to Trash":"Could not move it") : (trash?"Could not move them to Trash":"Could not move them");
    op.folders.insert(op.destination); op.uses.insert(op.destination);
    for (const auto& entry:plan) {
        Change change; change.kind=Change::parent; change.id=entry.id; change.folder=entry.folder; change.before=entry.from; change.after=op.destination;
        op.changes.push_back(std::move(change)); op.folders.insert(entry.from); op.uses.insert(entry.id);
        // A moved folder waits too: fetched now, the server would still name the folder it left.
        if (entry.folder) op.folders.insert(entry.id);
    }
    return queue_op_locked(std::move(op));
}
bool Inventory::can_group_locked(const std::set<std::string>& ids) const {
    if (ids.empty() || ids.size()>256) return false;
    const auto parent=[&](const std::string& id)->std::string_view {
        if (const auto folder=folders_.find(id);folder!=folders_.end()) return folder->second.parent;
        const auto item=items_.find(id); return item!=items_.end() ? std::string_view(item->second.parent) : std::string_view{};
    };
    const auto where=parent(*ids.begin());
    if (!can_create_locked(where)) return false;
    // Not in the outfit or marketplace folders, whose contents are theirs to arrange (plan_move_locked).
    for (const auto type:{46,47,48,53,54,55}) if (under_locked(*ids.begin(),type)) return false;
    return std::all_of(ids.begin(),ids.end(),[&](const std::string& id){return parent(id)==where && editable_locked(id) && free_locked(id);});
}
bool Inventory::can_group(const std::set<std::string>& ids) const {std::lock_guard lock(mutex_); return can_group_locked(ids);}
std::string Inventory::group(const std::set<std::string>& ids) {
    std::lock_guard lock(mutex_);
    if (!can_group_locked(ids) || ops_.size()+2>256) return {};
    const auto item=items_.find(*ids.begin());
    const std::string parent=item!=items_.end() ? item->second.parent : folders_.at(*ids.begin()).parent;
    auto made=create_folder_locked(parent);
    if (!made.empty()) queue_move_locked(ids,made); // waits for the server's folder; dropped if it is not made
    return made;
}
std::optional<std::set<std::string>> Inventory::children_locked(std::string_view id) const {
    const auto folder=folders_.find(id);
    if (folder==folders_.end() || folder->second.state!=InventoryLoad::complete) return {};
    std::set<std::string> out;
    if (const auto found=child_folders_.find(folder->first);found!=child_folders_.end()) out.insert(found->second.begin(),found->second.end());
    if (const auto found=child_items_.find(folder->first);found!=child_items_.end()) out.insert(found->second.begin(),found->second.end());
    return out;
}
std::optional<std::set<std::string>> Inventory::children(std::string_view id) const {std::lock_guard lock(mutex_); return children_locked(id);}
std::vector<std::set<std::string>> Inventory::ungroup_plan_locked(std::string_view id) const {
    const auto folder=folders_.find(id);
    if (folder==folders_.end() || !editable_locked(id) || !free_locked(id) || in_trash_locked(id)) return {};
    const auto held=children_locked(id);
    if (!held || held->empty()) return {};
    std::vector<std::set<std::string>> parts;
    for (const auto& child:*held) {if (parts.empty() || parts.back().size()==256) parts.emplace_back();parts.back().insert(child);}
    // All of it or none: what stayed behind would go to Trash with the folder.
    for (const auto& part:parts) if (plan_move_locked(part,folder->second.parent).size()!=part.size()) return {};
    return parts;
}
bool Inventory::can_ungroup(std::string_view folder) const {std::lock_guard lock(mutex_); return !ungroup_plan_locked(folder).empty();}
bool Inventory::ungroup(std::string_view id) {
    std::lock_guard lock(mutex_);
    const auto parts=ungroup_plan_locked(id);
    if (parts.empty() || ops_.size()+parts.size()+1>256) return false;
    const std::string folder(id),parent=folders_.find(id)->second.parent,trash=system_folder_locked(14);
    bool follows=false;
    for (const auto& part:parts) {if (!queue_move_locked(part,parent,follows)) return false;follows=true;}
    if (trash!=root_) queue_move_locked({folder},trash,true); // dropped with them if the region refuses a move
    return true;
}
std::string Inventory::default_folder(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto item=items_.find(id); if (item==items_.end()) return root_;
    std::int64_t type=-1; const auto key=inventory_type_key(item->second);
    std::from_chars(key.data(),key.data()+key.size(),type);
    if (type==0 && (item->second.inventory_type=="snapshot" || item->second.inventory_type=="15")) type=15;
    return type<0 ? root_ : system_folder_locked(type);
}
std::optional<InventoryMove> Inventory::take_move() {
    std::lock_guard lock(mutex_);
    if (!prepare_head_locked()) return {};
    auto& head=ops_.front();
    if (head.kind!=Op::Kind::move || head.phase!=Op::Phase::queued) return {};
    InventoryMove move; const auto destination=parse_uuid(head.destination);
    if (!destination || placeholders_.contains(head.destination)) {fail_head_locked("");return {};}
    move.destination=*destination;
    for (const auto& change:head.changes) if (const auto id=parse_uuid(change.id)) (change.folder?move.folders:move.items).push_back(*id);
    head.phase=Op::Phase::sent; head.deadline=std::chrono::steady_clock::now()+std::chrono::seconds(60);
    return move;
}
void Inventory::move_sent(bool delivered) {
    std::lock_guard lock(mutex_);
    if (ops_.empty() || ops_.front().kind!=Op::Kind::move || ops_.front().phase!=Op::Phase::sent) return;
    // A region that took the packets has made the move by the time the folders are fetched again, or soon after; the
    // fetches confirm it (held_batch_locked).
    auto& head=ops_.front();
    if (!delivered) {fail_head_locked("the region did not take it");rebuild_locked();return;}
    std::set<std::string> check{head.destination};
    for (const auto& change:head.changes) check.insert(change.before);
    enter_verify_locked(head,std::move(check),std::chrono::seconds(30));
}
bool Inventory::owned_folder_locked(std::string_view id) const {
    const auto folder=folders_.find(id);
    return folder!=folders_.end() && folder->second.owner==agent_;
}
bool Inventory::under(std::string_view id,std::int64_t type) const {std::lock_guard lock(mutex_); return under_locked(id,type);}
bool Inventory::under_locked(std::string_view id,std::int64_t type) const {
    std::string_view parent;
    if (auto item=items_.find(id);item!=items_.end()) parent=item->second.parent;
    else if (auto folder=folders_.find(id);folder!=folders_.end()) parent=folder->second.parent;
    for (unsigned depth=0;depth<=128 && !parent.empty();++depth) {
        const auto folder=folders_.find(parent);
        if (folder==folders_.end() || folder->second.owner!=agent_) return false;
        if (folder->second.preferred_type==type) return true;
        parent=folder->second.parent;
    }
    return false;
}
bool Inventory::editable_locked(std::string_view id) const {
    if (auto folder=folders_.find(id);folder!=folders_.end())
        return folder->second.owner==agent_ && folder->first!=root_ && !protected_inventory_folder(folder->second.preferred_type);
    const auto item=items_.find(id);
    return item!=items_.end() && !placeholders_.contains(id) && owned_folder_locked(item->second.parent) && (item->second.owner.empty() || item->second.owner==agent_);
}
bool Inventory::can_create(std::string_view parent) const { std::lock_guard lock(mutex_); return can_create_locked(parent); }
bool Inventory::can_create_locked(std::string_view parent) const {
    // New content never goes into the outfit system folder or anywhere under Trash.
    const auto folder=folders_.find(parent);
    return owned_folder_locked(parent) && folder->second.preferred_type!=46 && folder->second.preferred_type!=14 && !in_trash_locked(parent) && !held_inside_locked(parent);
}
std::string Inventory::system_folder_locked(std::int64_t type) const {
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==type) return id;
    return root_;
}
std::vector<std::string> Inventory::copy_plan_locked(const std::set<std::string>& ids,std::string_view destination) const {
    const auto target=folders_.find(destination); const auto agent=parse_uuid(agent_);
    if (!parse_uuid(destination) || !agent || !owned_folder_locked(destination) || target->second.preferred_type==46 || target->second.preferred_type==14 || in_trash_locked(destination) || held_inside_locked(destination) || ids.size()>256) return {};
    std::vector<std::string> plan;
    for (const auto& id:ids) {
        const auto item=items_.find(id); if (item==items_.end() || placeholders_.contains(id)) continue;
        const auto& value=item->second;
        // Only real items the agent owns with copy permission; links and folders are not copied this way.
        if (!parse_uuid(id) || value.type=="link" || value.type=="24" || value.type=="link_f" || value.type=="25" || !owned_folder_locked(value.parent) ||
            (!value.owner.empty() && value.owner!=agent_) || !(value.owner_mask & 0x8000u)) continue;
        plan.push_back(id);
    }
    return plan;
}
std::size_t Inventory::copyable(const std::set<std::string>& ids,std::string_view destination) const {
    std::lock_guard lock(mutex_); return copy_plan_locked(ids,destination).size();
}
std::size_t Inventory::copy(const std::set<std::string>& ids,std::string_view destination) {
    std::lock_guard lock(mutex_);
    auto plan=copy_plan_locked(ids,destination);
    if (plan.empty()) return 0;
    Op op; op.kind=Op::Kind::copy; op.destination=std::string(destination); op.callback=make_callback_locked(); op.expected=plan.size();
    op.failure=plan.size()==1?"Could not copy it":"Could not copy them";
    op.folders={op.destination}; op.uses={op.destination};
    // Each copy shows as its original under a new id until the region's own arrives.
    const auto now=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    for (const auto& id:plan) {
        auto item=items_.at(id); item.id=make_id(); item.parent=op.destination; item.owner=agent_; item.favorite=false; item.created_at=now;
        Change change; change.kind=Change::add_item; change.id=item.id; change.item=std::move(item);
        op.changes.push_back(std::move(change)); op.items.push_back(id);
    }
    const auto count=plan.size();
    return queue_op_locked(std::move(op)) ? count : 0;
}
std::optional<InventoryRequest> Inventory::take_request() {
    std::lock_guard lock(mutex_);
    if (!prepare_head_locked()) return {};
    auto& head=ops_.front();
    if ((head.kind!=Op::Kind::copy && head.kind!=Op::Kind::create_item) || head.phase!=Op::Phase::queued) return {};
    const auto folder=parse_uuid(head.destination); const auto agent=parse_uuid(agent_);
    if (!folder || !agent || placeholders_.contains(head.destination)) {fail_head_locked("");return {};}
    // The region names its answers with the callback (count_arrival_locked); they have up to 20 seconds to come.
    head.phase=Op::Phase::sent; head.deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    if (head.kind==Op::Kind::create_item)
        return InventoryCreate{*folder,head.callback,head.type,head.inventory_type,head.subtype,head.next_owner,head.name,{}};
    InventoryCopy copy; copy.folder=*folder; copy.callback=head.callback; copy.name=head.name; // a name only from copy_named_item
    const auto owner=parse_uuid(head.owner).value_or(*agent);
    for (const auto& id:head.items) if (const auto item=parse_uuid(id)) copy.items.push_back({owner,*item});
    return copy;
}
bool Inventory::can_rename(std::string_view id) const { std::lock_guard lock(mutex_); return editable_locked(id) && free_locked(id); }
std::optional<std::string> Inventory::name(std::string_view id) const {
    std::lock_guard lock(mutex_);
    if (auto item=items_.find(id);item!=items_.end()) return item->second.name;
    if (auto folder=folders_.find(id);folder!=folders_.end()) return folder->second.name;
    return {};
}
namespace {
// As the server is sent names and descriptions (ao_inventory.cpp): no control characters or |, no spaces at the ends.
std::string clean_text(std::string text) {
    for (auto& c:text) if (static_cast<unsigned char>(c)<32 || c=='|') c=' ';
    const auto first=text.find_first_not_of(' '),last=text.find_last_not_of(' ');
    return first==text.npos ? std::string{} : text.substr(first,last-first+1);
}
// A name for a new item: at most 63 bytes, cut where a character starts; `usual` when nothing is left of it.
std::string new_item_name(std::string name,std::string_view usual) {
    name=clean_text(std::move(name));
    if (name.empty()) name=usual;
    if (name.size()>63) {std::size_t end=63;while (end && (static_cast<unsigned char>(name[end])&0xc0)==0x80) --end;name.resize(end);}
    return name;
}
}
bool Inventory::create_item(std::string_view parent,NewItem kind) {
    std::lock_guard lock(mutex_); return queue_create_locked(parent,kind,{},0)!=0;
}
std::uint64_t Inventory::create_named_item(std::string_view parent,NewItem kind,std::string name,std::uint32_t next_owner_mask) {
    std::lock_guard lock(mutex_);
    constexpr std::int64_t system_folders[]{10,7,21,57,56,56,56}; // by NewItem
    const auto folder=parent.empty() ? system_folder_locked(system_folders[static_cast<unsigned>(kind)]) : std::string(parent);
    return name_ticket_locked(queue_create_locked(folder,kind,std::move(name),next_owner_mask));
}
std::uint64_t Inventory::copy_named_item(std::string_view id,std::string_view destination,std::string name) {
    std::lock_guard lock(mutex_);
    const auto item=items_.find(id); if (item==items_.end() || !parse_uuid(id) || placeholders_.contains(id)) return 0;
    const auto& source=item->second; const auto from=folders_.find(source.parent);
    if (from==folders_.end() || source.type=="link" || source.type=="24" || source.type=="link_f" || source.type=="25") return 0;
    // The agent's own needs copy permission; anything in the Library may be copied.
    const bool own=from->second.owner==agent_;
    if (own && ((!source.owner.empty() && source.owner!=agent_) || !(source.owner_mask & 0x8000u))) return 0;
    std::int64_t type=-1; const auto key=inventory_type_key(source);
    std::from_chars(key.data(),key.data()+key.size(),type);
    const auto folder=destination.empty() ? system_folder_locked(type) : std::string(destination);
    if (!parse_uuid(folder) || !can_create_locked(folder)) return 0;
    Op op; op.kind=Op::Kind::copy; op.destination=folder; op.name=new_item_name(std::move(name),source.name); op.items={source.id};
    if (!own) op.owner=parse_uuid(source.owner).value_or(Uuid{})!=Uuid{} ? source.owner : from->second.owner;
    op.callback=make_callback_locked(); op.expected=1; op.failure="Could not copy \""+source.name+"\"";
    op.folders={folder}; op.uses={folder};
    // Shown as its original under the new name until the region's own arrives.
    auto copy=source; copy.id=make_id(); copy.parent=folder; copy.owner=agent_; copy.name=op.name; copy.sort_key=folded(op.name); copy.favorite=false;
    copy.created_at=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    Change change; change.kind=Change::add_item; change.id=copy.id; change.item=std::move(copy); op.changes.push_back(std::move(change));
    return name_ticket_locked(queue_op_locked(std::move(op)));
}
// The ticket is one created_item() answers.
std::uint64_t Inventory::name_ticket_locked(std::uint64_t ticket) {
    if (ticket) {named_items_.insert(ticket);while (named_items_.size()>64) named_items_.erase(named_items_.begin());}
    return ticket;
}
std::optional<std::string> Inventory::created_item(std::uint64_t ticket) {
    std::lock_guard lock(mutex_);
    if (const auto found=created_items_.find(ticket);found!=created_items_.end()) {
        if (!items_.contains(found->second.id) && std::chrono::steady_clock::now()<found->second.until) return std::nullopt;
        auto id=std::move(found->second.id);created_items_.erase(found);return id;
    }
    // Gone from the queue with no item: it failed, or was undone with an edit before it.
    if (!named_items_.contains(ticket) || std::any_of(ops_.begin(),ops_.end(),[&](const Op& op){return op.ticket==ticket;})) return std::nullopt;
    named_items_.erase(ticket); return std::string{};
}
std::uint64_t Inventory::queue_create_locked(std::string_view parent,NewItem kind,std::string name,std::uint32_t next_owner) {
    if (!parse_uuid(parent) || !can_create_locked(parent)) return 0;
    // Asset and inventory type, CreateInventoryItem's WearableType byte (a settings item's kind: 0 sky, 1 water, 2 day),
    // the next owner's rights and the usual name. Next owners may move and transfer new content, the usual default;
    // settings as the old viewer makes them (its SettingsNextOwnerModify and ...Transfer on, copy always added).
    struct Kind { std::int8_t type,inventory_type; std::uint8_t subtype; std::uint32_t next_owner; const char* name; };
    constexpr Kind kinds[]{{10,10,0,0x82000u,"New Script"},{7,7,0,0x82000u,"New Note"},{21,20,0,0x82000u,"New Gesture"},{57,26,0,0x82000u,"New Material"},
                           {56,25,0,0x8e000u,"New Sky"},{56,25,1,0x8e000u,"New Water"},{56,25,2,0x8e000u,"New Day"}};
    const auto& value=kinds[static_cast<unsigned>(kind)];
    Op op; op.kind=Op::Kind::create_item; op.destination=std::string(parent); op.name=new_item_name(std::move(name),value.name); op.type=value.type; op.inventory_type=value.inventory_type;
    op.subtype=value.subtype; op.next_owner=next_owner ? next_owner : value.next_owner;
    op.callback=make_callback_locked(); op.expected=1; op.failure="Could not make "+op.name;
    // Shown until the region's own item arrives: its kind, name and the agent's full rights; it cannot be edited.
    InventoryItem item; item.id=make_id(); item.parent=op.destination; item.name=op.name; item.sort_key=folded(op.name);
    item.type=std::to_string(value.type); item.inventory_type=std::to_string(value.inventory_type); item.flags=value.subtype;
    item.creator=item.owner=agent_; item.base_mask=item.owner_mask=0x7fffffffu; item.next_owner_mask=op.next_owner;
    item.created_at=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    Change change; change.kind=Change::add_item; change.id=item.id; change.item=std::move(item);
    op.changes.push_back(std::move(change)); op.folders={op.destination}; op.uses={op.destination};
    return queue_op_locked(std::move(op));
}
bool Inventory::rename(std::string_view id,std::string name) {
    std::lock_guard lock(mutex_);
    name=clean_text(std::move(name));
    if (!editable_locked(id) || !free_locked(id) || name.empty() || name.size()>63) return false;
    ao::Edit edit; edit.kind=ao::Edit::inventory_rename; edit.name=name;
    Change change; change.kind=Change::name; change.id=std::string(id); change.after=name;
    std::string parent;
    if (auto folder=folders_.find(id);folder!=folders_.end()) {edit.set=folder->first;change.folder=true;change.before=folder->second.name;parent=folder->second.parent;}
    else {const auto& item=items_.find(id)->second;edit.item=item.id;change.before=item.name;parent=item.parent;}
    if (change.before==name) return true;
    Op op; op.kind=Op::Kind::edit; op.edit=std::move(edit); op.failure="Could not rename \""+change.before+"\"";
    op.folders={parent}; op.uses={change.id}; op.changes.push_back(std::move(change));
    return queue_op_locked(std::move(op))!=0;
}
std::optional<InventoryItem> Inventory::item_record(std::string_view id) const {
    std::lock_guard lock(mutex_);
    if (auto item=items_.find(id);item!=items_.end()) return item->second;
    return {};
}
std::optional<InventoryFolder> Inventory::folder_record(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto found=folders_.find(id); if (found==folders_.end()) return {};
    auto folder=found->second;
    if (folder.created_at<=0) folder.created_at=folder_dates_locked(folder.id).oldest;
    return folder;
}
std::pair<std::size_t,std::size_t> Inventory::folder_counts(std::string_view id) const {
    std::lock_guard lock(mutex_);
    const auto folders=child_folders_.find(id);const auto items=child_items_.find(id);
    return {folders==child_folders_.end()?0:folders->second.size(),items==child_items_.end()?0:items->second.size()};
}
bool Inventory::set_properties(std::string_view id,ItemProperties properties) {
    std::lock_guard lock(mutex_);
    const auto item=items_.find(id);
    properties.name=clean_text(std::move(properties.name)); properties.description=clean_text(std::move(properties.description));
    const auto& sale=properties.sale_type;
    if (item==items_.end() || !editable_locked(id) || !free_locked(id) || properties.name.empty() || properties.name.size()>63 || properties.description.size()>127 ||
        (sale!="not" && sale!="orig" && sale!="copy" && sale!="cntn")) return false;
    ao::Edit edit; edit.kind=ao::Edit::inventory_properties; edit.item=std::string(id);
    edit.name=properties.name; edit.description=properties.description; edit.sale_type=sale;
    edit.group_mask=properties.group_mask; edit.everyone_mask=properties.everyone_mask; edit.next_owner_mask=properties.next_owner_mask;
    edit.sale_price=std::clamp<std::int64_t>(properties.sale_price,0,999999);
    const auto& record=item->second;
    Op op; op.kind=Op::Kind::edit; op.failure="Could not save \""+record.name+"\""; op.folders={record.parent}; op.uses={record.id};
    const auto text=[&](Change::Kind kind,const std::string& before,const std::string& after) {
        if (before==after) return;
        Change change; change.kind=kind; change.id=record.id; change.before=before; change.after=after; op.changes.push_back(std::move(change));
    };
    text(Change::name,record.name,edit.name); text(Change::description,record.description,edit.description);
    Change terms; terms.kind=Change::terms; terms.id=record.id; terms.item=record; terms.terms_after=record;
    terms.terms_after.group_mask=edit.group_mask; terms.terms_after.everyone_mask=edit.everyone_mask; terms.terms_after.next_owner_mask=edit.next_owner_mask;
    terms.terms_after.sale_type=edit.sale_type; terms.terms_after.sale_price=edit.sale_price;
    op.changes.push_back(std::move(terms)); op.edit=std::move(edit);
    return queue_op_locked(std::move(op))!=0;
}
std::optional<std::uint64_t> Inventory::restrict_item(std::string_view id,std::uint32_t clear_mask) { std::lock_guard lock(mutex_); return queue_masks_locked(id,clear_mask,{}); }
bool Inventory::set_everyone_mask(std::string_view id,std::uint32_t mask) { std::lock_guard lock(mutex_); return queue_masks_locked(id,0,mask).has_value(); }
std::optional<bool> Inventory::rights_taken(std::uint64_t ticket) const {
    std::lock_guard lock(mutex_);
    if (taken_rights_.contains(ticket)) return true;
    // Gone from the queue without being taken: it failed.
    if (std::any_of(ops_.begin(),ops_.end(),[&](const Op& op){return op.ticket==ticket;})) return std::nullopt;
    return false;
}
// One item's masks with `clear` taken from its base and owner masks, or a new everyone mask, sent in a request of their
// own (run): set_properties' leaves the base and owner masks out. Nothing when refused, 0 when there is nothing to do,
// else the edit's ticket.
std::optional<std::uint64_t> Inventory::queue_masks_locked(std::string_view id,std::uint32_t clear,std::optional<std::uint32_t> everyone) {
    const auto found=items_.find(id);
    if (found==items_.end() || !editable_locked(id) || !free_locked(id)) return {};
    auto& record=found->second;
    if (record.type=="link" || record.type=="24" || record.type=="link_f" || record.type=="25") return {};
    constexpr std::uint32_t transfer=0x2000u,modify=0x4000u,copy=0x8000u;
    auto after=record;
    if (everyone) after.everyone_mask=*everyone;
    // What follows from them, as LLPermissions::fix keeps it: the owner and the next owner within the base, group and
    // everyone within the owner; everyone never modifies, and nobody but the owner copies what can't be transferred.
    if (clear) {
        after.base_mask&=~clear; after.owner_mask&=after.base_mask; after.next_owner_mask&=after.base_mask; after.group_mask&=after.owner_mask;
        if (!(after.base_mask & transfer)) after.group_mask&=~copy;
    }
    after.everyone_mask&=after.owner_mask & ~modify;
    if (!(after.base_mask & transfer)) after.everyone_mask&=~copy;
    const auto masks=[](const InventoryItem& i){return std::tie(i.base_mask,i.owner_mask,i.group_mask,i.everyone_mask,i.next_owner_mask);};
    if (masks(after)==masks(record) || (clear && !(record.owner_mask & clear))) {
        // Shown already, but the server may not have answered yet: an edit on its way that takes the same answers for it.
        if (clear) for (const auto& op:ops_) if (op.kind==Op::Kind::masks && op.phase!=Op::Phase::verifying && (op.clear & clear)==clear && op.uses.contains(record.id)) return op.ticket;
        return 0;
    }
    const auto base=after.base_mask,owner=after.owner_mask;
    Op op; op.kind=Op::Kind::masks; op.clear=clear; op.failure="Could not change the permissions of \""+record.name+"\""; op.folders={record.parent}; op.uses={record.id};
    Change terms; terms.kind=Change::terms; terms.id=record.id; terms.item=record; terms.terms_after=std::move(after);
    op.changes.push_back(std::move(terms));
    const auto ticket=queue_op_locked(std::move(op));
    if (!ticket) return {};
    // The step itself shows the other masks; undoing it puts these two back too.
    record.base_mask=base; record.owner_mask=owner;
    return ticket;
}
std::optional<ao::Edit> Inventory::link_plan_locked(const std::set<std::string>& ids,std::string_view destination) const {
    const auto target=folders_.find(destination);
    if (!owned_folder_locked(destination) || target->second.preferred_type==46 || target->second.preferred_type==14 || in_trash_locked(destination) || held_inside_locked(destination) || (fenced_ && shared_locked(destination)) || ids.empty() || ids.size()>256) return {};
    ao::Edit edit; edit.kind=ao::Edit::inventory_link; edit.set=std::string(destination);
    for (const auto& id:ids) {
        if (auto folder=folders_.find(id);folder!=folders_.end()) {
            if (!editable_locked(id) || id==destination) return {};
            edit.folders.push_back(id);
        } else if (auto item=items_.find(id);item!=items_.end() && !placeholders_.contains(id) && owned_folder_locked(item->second.parent)) edit.items.push_back(id);
        else return {};
    }
    return edit;
}
bool Inventory::can_link(const std::set<std::string>& ids,std::string_view destination) const {
    std::lock_guard lock(mutex_); return link_plan_locked(ids,destination).has_value();
}
bool Inventory::link(const std::set<std::string>& ids,std::string_view destination) {
    std::lock_guard lock(mutex_);
    auto edit=link_plan_locked(ids,destination);
    if (!edit) return false;
    Op op; op.kind=Op::Kind::edit; op.failure=ids.size()==1?"Could not make the link":"Could not make the links";
    op.folders={edit->set}; op.uses={edit->set};
    // The server links an item to what its own links lead to, named and described as that is.
    for (const auto& id:edit->items) {
        const InventoryItem* target=&items_.at(id);std::set<std::string> seen;
        while ((target->type=="link" || target->type=="24") && seen.insert(target->id).second && seen.size()<=16) {
            const auto next=items_.find(target->linked.empty()?target->asset:target->linked);if (next==items_.end()) break;target=&next->second;
        }
        op.changes.push_back(link_change_locked(edit->set,{target->id,target->inventory_type,target->name,target->description}));
        op.uses.insert(id);
    }
    for (const auto& id:edit->folders) {
        auto change=link_change_locked(edit->set,{id,"8",folders_.at(id).name,{}});change.item.type="link_f";
        op.changes.push_back(std::move(change)); op.uses.insert(id);
    }
    op.edit=std::move(*edit);
    return queue_op_locked(std::move(op))!=0;
}
bool Inventory::in_trash(std::string_view id) const { std::lock_guard lock(mutex_); return in_trash_locked(id); }
std::optional<std::string> Inventory::trash_folder() const {
    std::lock_guard lock(mutex_);
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==14) return id;
    return {};
}
// Permanent deletion is limited to things already in Trash. It goes ahead only if every edit it was made on top of
// reached the server: one that failed under it (moving something into or out of what it deletes, or moving one of
// its folders) drops it, so nothing is deleted that the user did not see in Trash.
bool Inventory::purge(const std::set<std::string>& ids) {
    std::lock_guard lock(mutex_);
    if (ids.empty() || ids.size()>256) return false;
    Op op; op.kind=Op::Kind::edit; op.destructive=true; op.edit.kind=ao::Edit::inventory_purge;
    op.failure=ids.size()==1?"Could not delete it permanently":"Could not delete them permanently";
    for (const auto& id:ids) if (!in_trash_locked(id) || placeholders_.contains(id) || !free_locked(id)) return false;
    for (const auto& id:ids) {
        if (!folders_.contains(id) && !items_.contains(id)) continue; // inside a folder deleted with it
        op.watch.insert(id); op.uses.insert(id);
        if (auto folder=folders_.find(id);folder!=folders_.end()) {
            op.edit.folders.push_back(id); op.folders.insert(folder->second.parent);
            for (const auto& key:trash_chain_locked(folder->second.parent)) op.watch.insert(key);
            for (const auto& key:descendants_locked(id)) op.watch.insert(key);
            remove_subtree_locked(op,id,true);
        } else {
            const auto& item=items_.at(id);
            op.edit.items.push_back(id); op.folders.insert(item.parent);
            for (const auto& key:trash_chain_locked(item.parent)) op.watch.insert(key);
            Change change; change.kind=Change::remove_item; change.id=id; change.item=item; op.changes.push_back(std::move(change));
            apply_change_locked(op.changes.back());
        }
    }
    return queue_op_locked(std::move(op))!=0;
}
bool Inventory::empty_trash() {
    std::lock_guard lock(mutex_);
    std::string trash;
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==14) {trash=id;break;}
    if (trash.empty() || !free_locked(trash)) return false; // held: a linked folder lies in it (set_held)
    Op op; op.kind=Op::Kind::edit; op.destructive=true; op.edit.kind=ao::Edit::inventory_empty_trash; op.edit.set=trash;
    op.failure="Could not empty Trash"; op.folders={trash}; op.uses={trash}; op.watch={trash};
    for (const auto& key:descendants_locked(trash)) op.watch.insert(key);
    remove_subtree_locked(op,trash,false);
    return queue_op_locked(std::move(op))!=0;
}
std::optional<Uuid> Inventory::folder_for_asset(std::int32_t type) const {
    std::lock_guard lock(mutex_);
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==type) return parse_uuid(id);
    return type==14?std::nullopt:parse_uuid(root_);
}
std::optional<std::string> Inventory::current_outfit() const {
    std::lock_guard lock(mutex_);
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==46) return id;
    return {};
}
Inventory::Queued Inventory::edit_outfit(ao::Edit edit) {
    std::lock_guard lock(mutex_);
    Op op; op.kind=Op::Kind::edit; op.outfit=true;
    Queued queued;
    queued.refusal=plan_outfit_locked(op,edit);
    if (queued.refusal.empty() && !changes_free_locked(op)) queued.refusal=gate_refusal;
    if (!queued.refusal.empty()) return queued;
    op.edit=std::move(edit); queued.created=op.created;
    queued.ticket=queue_op_locked(std::move(op));
    if (!queued.ticket) {queued.created.clear();queued.refusal="Too many changes are waiting; try again in a moment";}
    return queued;
}
std::optional<Inventory::OutfitResult> Inventory::poll_outfit_result() {
    std::lock_guard lock(mutex_);
    if (outfit_results_.empty()) return {};
    auto result=std::move(outfit_results_.front()); outfit_results_.pop_front(); return result;
}
bool Inventory::outfit_busy() const {
    std::lock_guard lock(mutex_);
    return std::any_of(ops_.begin(),ops_.end(),[](const Op& op){return op.edit.kind==ao::Edit::outfit_set_base || op.edit.kind==ao::Edit::collection_initialize;});
}
Inventory::Queued Inventory::edit_ao(ao::Edit edit) {
    std::lock_guard lock(mutex_); Queued queued;
    if (edit.kind==ao::Edit::initialize || edit.kind==ao::Edit::import_folder || edit.kind==ao::Edit::import_notecard || edit.kind==ao::Edit::export_notecard) {
        if (ao_busy_) {queued.refusal="Another import or export is still running";return queued;}
        ao_edit_=std::move(edit); ao_result_.reset(); ao_busy_=true; changed_.notify_all(); return queued;
    }
    Op op,trash; op.kind=Op::Kind::edit; trash.kind=Op::Kind::move; op.ao=trash.ao=true;
    queued.refusal=plan_ao_locked(op,trash,edit);
    if (!queued.refusal.empty()) return queued;
    const bool first=!op.changes.empty(),second=!trash.changes.empty();
    // The steps of `op` are shown already: refused now, they are taken back.
    const bool held=!changes_free_locked(op) || !changes_free_locked(trash);
    if (held || (first && second && ops_.size()+2>256)) {
        for (auto change=op.changes.rbegin();change!=op.changes.rend();++change) undo_change_locked(*change);
        rebuild_locked(); queued.refusal=held?gate_refusal:"Too many changes are waiting; try again in a moment"; return queued;
    }
    if (trash.failure.empty()) trash.failure=op.failure;
    trash.follows=first; op.edit=std::move(edit); queued.created=op.created;
    if (first) queued.ticket=queue_op_locked(std::move(op));
    if (second && (!first || queued.ticket)) queued.ticket=queue_op_locked(std::move(trash));
    if ((first || second) && !queued.ticket) {queued.created.clear();queued.refusal="Too many changes are waiting; try again in a moment";}
    return queued;
}
std::optional<ao::EditResult> Inventory::poll_ao_result(){std::lock_guard lock(mutex_);auto result=std::move(ao_result_);ao_result_.reset();return result;}
bool Inventory::ao_busy() const {std::lock_guard lock(mutex_);return ao_busy_;}
AnimationOverrideView Inventory::animation_overrides() const {
    std::lock_guard lock(mutex_); AnimationOverrideView view;view.revision=revision_;
    auto root=folders_.find(root_);if(root==folders_.end() || root->second.state!=InventoryLoad::complete)return view;
    auto children=[&](const std::string& parent)->const std::vector<std::string>& {static const std::vector<std::string> empty;auto it=child_folders_.find(parent);return it==child_folders_.end()?empty:it->second;};
    std::string prism;
    for(const auto& id:children(root_)) {const auto& f=folders_.at(id);if(f.name=="#Boxxy" && prism.empty())prism=id;if(f.name=="#Prism"){prism=id;break;}}
    if(prism.empty()){view.ready=true;return view;}
    if(folders_.at(prism).state!=InventoryLoad::complete)return view;
    for(const auto& id:children(prism))if(folders_.at(id).name=="#AO"){view.folder=id;break;}
    if(view.folder.empty()){view.ready=true;return view;}
    if(folders_.at(view.folder).state!=InventoryLoad::complete)return view;
    const auto parts=[](const std::string& name){std::vector<std::string> out;std::size_t first=0;do {auto end=name.find(':',first);out.push_back(name.substr(first,end-first));if(end==name.npos)break;first=end+1;} while(first<=name.size());return out;};
    const auto number=[](const std::string& text){try {std::size_t used=0;const int value=std::stoi(text,&used);if(used==text.size() && value>=0)return value;}catch(...) {}return -1;};
    const auto seconds=[](const std::string& text,float& out){try {const auto value=std::stof(text);if(value>=1 && value<=3600)out=value;}catch(...) {}};
    const auto before=[](const auto& a,const auto& b){if((a.order<0)!=(b.order<0))return b.order<0;return a.order!=b.order?a.order<b.order:a.name<b.name;};
    const auto links=[&](const std::string& folder) {
        std::vector<AnimationOverrideView::Animation> out;
        if(auto found=child_items_.find(folder);found!=child_items_.end())for(const auto& key:found->second) {
            const auto& link=items_.at(key);if((link.type!="link" && link.type!="24") || (link.inventory_type!="animation" && link.inventory_type!="19"))continue;
            AnimationOverrideView::Animation animation;animation.name=link.name;animation.link=key;animation.item=link.linked.empty()?link.asset:link.linked;animation.order=number(link.description);
            auto target=items_.find(animation.item);if(target!=items_.end() && (target->second.type=="animatn" || target->second.type=="20"))animation.asset=target->second.asset;
            out.push_back(std::move(animation));
        }
        std::stable_sort(out.begin(),out.end(),before);return out;
    };
    for(const auto& id:children(view.folder)) {
        const auto& folder=folders_.at(id);if(folder.state!=InventoryLoad::complete)return view;
        auto options=parts(folder.name);if(options.empty() || options[0].empty())continue;
        AnimationOverrideView::Set set;set.name=options[0];set.folder=id;set.override_sits=std::find(options.begin()+1,options.end(),"SO")!=options.end();
        for(const auto& state_id:children(id)) {
            const auto& f=folders_.at(state_id);if(f.state!=InventoryLoad::complete)return view;
            auto opts=parts(f.name);AnimationOverrideView::State state;state.name=opts[0];state.folder=state_id;
            for(std::size_t n=1;n<opts.size();++n) {const auto& o=opts[n];if(o=="CY")state.cycle=true;else if(o=="RN")state.randomize=true;else if(o=="NRS")state.randomize_on_start=false;else if(o.starts_with("CT"))seconds(o.substr(2),state.seconds);}
            for(auto& animation:links(state_id)) {AnimationOverrideView::Step step;step.name=animation.name;step.order=animation.order;step.members.push_back(std::move(animation));state.steps.push_back(std::move(step));}
            // Subfolders, named as Firestorm names them: a track is "name:TR:CT<seconds>:CY:RN", a group "name:OR<place in the list>".
            for(const auto& sub:children(state_id)) {
                const auto& g=folders_.at(sub);if(g.state!=InventoryLoad::complete)return view;
                const auto o=parts(g.name);auto animations=links(sub);if(animations.empty())continue;
                if(std::find(o.begin()+1,o.end(),"TR")!=o.end()) {
                    AnimationOverrideView::Track track;track.name=o[0];track.folder=sub;track.animations=std::move(animations);
                    for(std::size_t n=1;n<o.size();++n){if(o[n]=="CY")track.cycle=true;else if(o[n]=="RN")track.randomize=true;else if(o[n].starts_with("CT"))seconds(o[n].substr(2),track.seconds);}
                    state.tracks.push_back(std::move(track));
                } else {
                    AnimationOverrideView::Step step;step.name=o[0];step.folder=sub;step.members=std::move(animations);
                    for(std::size_t n=1;n<o.size();++n)if(o[n].starts_with("OR"))step.order=number(o[n].substr(2));
                    state.steps.push_back(std::move(step));
                }
            }
            std::stable_sort(state.steps.begin(),state.steps.end(),before);std::sort(state.tracks.begin(),state.tracks.end(),[](const auto& a,const auto& b){return a.name<b.name;});
            set.states.push_back(std::move(state));
        }
        view.sets.push_back(std::move(set));
    }
    view.ready=true;return view;
}
std::optional<std::vector<InventoryFolder>> Inventory::firestorm_ao_sets() const {
    std::lock_guard lock(mutex_);
    if(auto root=folders_.find(root_);root==folders_.end() || root->second.state!=InventoryLoad::complete)return std::nullopt;
    const auto child=[&](const std::string& parent,std::string_view name){if(auto it=child_folders_.find(parent);it!=child_folders_.end())for(const auto& id:it->second)if(folders_.at(id).name==name)return id;return std::string{};};
    std::vector<InventoryFolder> sets;
    const auto ao=child(child(root_,"#Firestorm"),"#AO");
    if(auto it=child_folders_.find(ao);!ao.empty() && it!=child_folders_.end())for(const auto& id:it->second)sets.push_back(folders_.at(id));
    std::sort(sets.begin(),sets.end(),[](const auto& a,const auto& b){return a.name<b.name;});
    return sets;
}
CollectionsView Inventory::collections(std::string_view category,std::string_view set) const {
    std::lock_guard lock(mutex_);CollectionsView view;view.revision=revision_;
    auto children=[&](std::string_view parent)->const std::vector<std::string>& {static const std::vector<std::string> empty;auto it=child_folders_.find(parent);return it==child_folders_.end()?empty:it->second;};
    std::string prism;for(const auto& id:children(root_))if(folders_.at(id).owner==agent_ && folders_.at(id).name=="#Prism"){prism=id;break;}
    for(const auto& id:children(prism))if(folders_.at(id).owner==agent_ && folders_.at(id).name=="Collections"){view.root=id;break;}
    if(view.root.empty())return view;
    for(const auto& id:children(view.root))if(folders_.at(id).owner==agent_)view.categories.push_back(folders_.at(id));
    auto found=std::find_if(view.categories.begin(),view.categories.end(),[&](const auto& f){return f.id==category;});
    if(found!=view.categories.end())for(const auto& id:children(category))if(folders_.at(id).owner==agent_)view.sets.push_back(folders_.at(id));
    if(std::any_of(view.sets.begin(),view.sets.end(),[&](const auto& f){return f.id==set;})) {
        view.selected_ready=folders_.at(std::string(set)).state==InventoryLoad::complete;
        if(auto child=child_items_.find(set);child!=child_items_.end())for(const auto& id:child->second)if(auto it=items_.find(id);it!=items_.end())view.items.push_back(it->second);
        for(const auto& item:view.items)if(item.type=="link" || item.type=="24")if(!items_.contains(item.linked.empty()?item.asset:item.linked))view.selected_ready=false;
        std::stable_sort(view.items.begin(),view.items.end(),[](const auto& a,const auto& b){return a.description<b.description;});
    }
    return view;
}
OutfitsView Inventory::outfits(std::string_view selected, bool wearing) const {
    std::lock_guard lock(mutex_); OutfitsView view; view.revision=revision_;
    // The outfits, the active one and the Current Outfit change only with the inventory: worked out once a revision, not
    // each time the Outfits window refreshes (four times a second, 13 ms a time on a large inventory, all under the lock).
    if (outfits_revision_!=revision_) {
        std::string root, cof;
        for (const auto& [id,folder]:folders_) if (folder.owner==agent_) {
            if (folder.preferred_type==48 && root.empty()) root=id;
            if (folder.preferred_type==46 && cof.empty()) cof=id;
        }
        for (const auto& [id,folder]:folders_) {
            if (folder.owner!=agent_ || folder.preferred_type!=47) continue;
            auto parent=folder.parent; std::set<std::string> seen;
            while (!parent.empty() && seen.insert(parent).second) {
                if (parent==root && !root.empty()) {view.outfits.push_back(folder);break;}
                auto it=folders_.find(parent); if (it==folders_.end()) break; parent=it->second.parent;
            }
        }
        const InventoryItem* active_link = nullptr;
        if (auto children=child_items_.find(cof); children!=child_items_.end()) for (const auto& id:children->second) {
            const auto found = items_.find(id);
            if (found==items_.end()) continue;
            const auto& item = found->second;
            if (item.type!="link_f" && item.type!="25") continue;
            const auto& target = item.linked.empty() ? item.asset : item.linked;
            if (std::none_of(view.outfits.begin(), view.outfits.end(), [&](const auto& folder) { return folder.id==target; })) continue;
            if (!active_link || std::tie(item.created_at,item.id)>std::tie(active_link->created_at,active_link->id)) {
                active_link = &item;
                view.active_outfit = target;
            }
        }
        for (auto& outfit:view.outfits) {
            if (outfit.created_at==0) {
                // Legacy outfits expose link dates, which only estimate the folder's creation.
                std::vector<std::string> pending{outfit.id};
                std::set<std::string> visited;
                while (!pending.empty()) {
                    auto folder = std::move(pending.back());
                    pending.pop_back();
                    if (!visited.insert(folder).second) continue;
                    if (auto children=child_folders_.find(folder); children!=child_folders_.end())
                        pending.insert(pending.end(), children->second.begin(), children->second.end());
                    if (auto children=child_items_.find(folder); children!=child_items_.end()) for (const auto& key:children->second) {
                        auto it = items_.find(key);
                        if (it==items_.end()) continue;
                        const auto& link = it->second;
                        if ((link.type=="link" || link.type=="24" || link.type=="link_f" || link.type=="25") &&
                            link.created_at>0 && (outfit.created_at==0 || link.created_at<outfit.created_at))
                            outfit.created_at=link.created_at;
                    }
                }
            }
            if (!outfit.thumbnail.empty()) continue;
            std::vector<std::string> pending{outfit.id}; std::set<std::string> visited; bool preferred=false;
            while (!pending.empty() && !preferred) {
                auto folder=std::move(pending.back());pending.pop_back();if (!visited.insert(folder).second) continue;
                if (auto children=child_folders_.find(folder);children!=child_folders_.end()) pending.insert(pending.end(),children->second.begin(),children->second.end());
                if (auto children=child_items_.find(folder);children!=child_items_.end()) for (const auto& key:children->second) {
                    auto it=items_.find(key);std::set<std::string> links;
                    if(it!=items_.end() && (it->second.type=="link_f" || it->second.type=="25")){auto target=it->second.linked.empty()?it->second.asset:it->second.linked;if(parse_uuid(target))pending.push_back(target);continue;}
                    while (it!=items_.end() && (it->second.type=="link" || it->second.type=="24")) {
                        if (!links.insert(it->first).second || links.size()>16) {it=items_.end();break;}
                        it=items_.find(it->second.linked.empty()?it->second.asset:it->second.linked);
                    }
                    if (it!=items_.end() && (it->second.type=="texture" || it->second.type=="0") && parse_uuid(it->second.asset)) {
                        outfit.thumbnail=it->second.asset;preferred=it->second.name=="OutfitPreview";if (preferred) break;
                    }
                }
            }
        }
        std::sort(view.outfits.begin(),view.outfits.end(),[](const auto& a,const auto& b){return a.sort_key!=b.sort_key?a.sort_key<b.sort_key:a.id<b.id;});
        outfits_cached_=view.outfits;outfits_active_=view.active_outfit;outfits_cof_=std::move(cof);outfits_revision_=revision_;
    } else {view.outfits=outfits_cached_;view.active_outfit=outfits_active_;}
    const auto& cof=outfits_cof_;
    if (wearing) {
        // Worn items carry their Current Outfit link's description as sort_key: "@TTNN" is wearable type TT, layer NN (0 innermost).
        std::map<std::string,std::string> layers;
        if (auto children=child_items_.find(cof); children!=child_items_.end()) for (const auto& id:children->second) {
            const auto found=items_.find(id);
            if (found==items_.end() || (found->second.type!="link" && found->second.type!="24")) continue;
            layers.insert_or_assign(found->second.linked.empty()?found->second.asset:found->second.linked,found->second.description);
        }
        for (const auto& id:equipped_) if (auto it=items_.find(id);it!=items_.end()) {
            view.items.push_back(it->second);const auto layer=layers.find(id);view.items.back().sort_key=layer==layers.end()?std::string{}:layer->second;
        }
    } else if (std::any_of(view.outfits.begin(),view.outfits.end(),[&](const auto& f){return f.id==selected;})) {
        std::vector<std::string> pending{std::string(selected)};std::set<std::string> visited;view.selected_ready=true;
        while(!pending.empty()) {
            auto id=std::move(pending.back());pending.pop_back();auto folder=folders_.find(id);
            if(folder==folders_.end() || folder->second.owner!=agent_ || folder->second.state!=InventoryLoad::complete){view.selected_ready=false;continue;}
            if(!visited.insert(id).second)continue;
            if(auto children=child_folders_.find(id);children!=child_folders_.end())pending.insert(pending.end(),children->second.begin(),children->second.end());
            if(auto children=child_items_.find(id);children!=child_items_.end())for(const auto& key:children->second)if(auto it=items_.find(key);it!=items_.end()) {
                view.items.push_back(it->second);std::set<std::string> links;auto target=it;
                if(target->second.type=="link_f" || target->second.type=="25"){pending.push_back(target->second.linked.empty()?target->second.asset:target->second.linked);continue;}
                while(target!=items_.end() && (target->second.type=="link" || target->second.type=="24")) {
                    if(!links.insert(target->first).second || links.size()>16){target=items_.end();break;}
                    target=items_.find(target->second.linked.empty()?target->second.asset:target->second.linked);
                }
                if(target==items_.end())view.selected_ready=false;
            }
        }
    }
    std::map<std::string,std::string> types;
    for(const auto& item:view.items)types.emplace(item.id,inventory_type_key(inventory_item_target(item,items_)));
    std::sort(view.items.begin(),view.items.end(),[&](const auto& a,const auto& b){
        return std::tie(types.at(a.id),a.sort_key,a.id)<std::tie(types.at(b.id),b.sort_key,b.id);
    });
    return view;
}
FavoritesView Inventory::favorites() const {
    std::lock_guard lock(mutex_); FavoritesView result; result.revision=revision_;
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==23) {result.folder=id;result.state=folder.state;break;}
    if (result.folder.empty()) return result;
    const auto children=child_items_.find(result.folder); if (children==child_items_.end()) return result;
    for (const auto& id:children->second) {
        const auto source=items_.find(id); if (source==items_.end()) continue;
        const auto& item=source->second;
        if (item.type!="landmark" && item.type!="3" && item.type!="link" && item.type!="24") continue;
        FavoritesView::Entry entry{item.id,item.name,{}}; const InventoryItem* target=&item; std::set<std::string> seen;
        for (unsigned depth=0;depth<16 && target && seen.insert(target->id).second;++depth) {
            if (target->type=="landmark" || target->type=="3") {entry.asset=target->asset;break;}
            if (target->type!="link" && target->type!="24") break;
            const auto& link=target->linked.empty()?target->asset:target->linked; auto found=items_.find(link);
            target=found==items_.end()?nullptr:&found->second;
        }
        if (item.type=="link" || item.type=="24") {if (target && target->type!="landmark" && target->type!="3") continue;}
        result.entries.push_back(std::move(entry));
    }
    return result;
}
std::vector<Inventory::FavoriteChange> Inventory::favorite_targets_locked(const std::set<std::string>& ids) const {
    std::vector<FavoriteChange> targets;
    std::set<std::string> seen;
    for (const auto& id:ids) {
        auto folder=folders_.find(id);
        if (auto found=items_.find(id);found!=items_.end()) {
            const auto& item=inventory_item_target(found->second,items_);
            if (item.type=="link_f" || item.type=="25") folder=folders_.find(item.linked.empty()?item.asset:item.linked);
            else {
                const auto parent=folders_.find(item.parent);
                if (item.type!="link" && item.type!="24" && parent!=folders_.end() && parent->second.owner==agent_ && !placeholders_.contains(item.id) &&
                    (item.owner.empty() || item.owner==agent_) && seen.insert(item.id).second)
                    targets.push_back({item.id,false,item.favorite});
                continue;
            }
        }
        if (folder!=folders_.end() && folder->second.owner==agent_ && folder->first!=root_ && seen.insert(folder->first).second)
            targets.push_back({folder->first,true,folder->second.favorite});
    }
    return targets;
}
std::optional<bool> Inventory::favorite_state(const std::set<std::string>& ids) const {
    std::lock_guard lock(mutex_);
    const auto targets=favorite_targets_locked(ids);
    if (targets.empty()) return {};
    return std::all_of(targets.begin(),targets.end(),[](const auto& target){return target.favorite;});
}
bool Inventory::toggle_favorites(const std::set<std::string>& ids) {
    std::lock_guard lock(mutex_);
    auto targets=favorite_targets_locked(ids);
    if (targets.empty()) return false;
    const bool add=std::any_of(targets.begin(),targets.end(),[](const auto& target){return !target.favorite;});
    std::erase_if(targets,[&](const auto& target){return target.favorite==add;});
    Op op; op.kind=Op::Kind::favorites; op.failure=add?"Could not add to favorites":"Could not remove from favorites";
    for (auto& target:targets) {
        target.favorite=add;
        Change change; change.kind=Change::favorite; change.id=target.id; change.folder=target.folder; change.was=!add; change.now=add;
        op.changes.push_back(std::move(change)); op.uses.insert(target.id);
        // A folder's star comes back with the folder itself and with the folder above it; an item's with its folder.
        if (target.folder) {op.folders.insert(target.id);op.folders.insert(folders_.at(target.id).parent);}
        else op.folders.insert(items_.at(target.id).parent);
    }
    op.favorites=std::move(targets);
    return queue_op_locked(std::move(op))!=0;
}
void Inventory::index_favorite_locked(const std::string& id,bool favorite) {
    if (favorite) favorite_ids_.insert(id); else favorite_ids_.erase(id);
}
void Inventory::refresh_item_parent(const Uuid& item) {
    std::string parent;
    {std::lock_guard lock(mutex_);if (auto it=items_.find(inventory_uuid(item));it!=items_.end()) parent=it->second.parent;else if (auto it=folders_.find(inventory_uuid(item));it!=folders_.end()) parent=it->second.parent;}
    if (!parent.empty()) refresh(parent);
    if (auto trash=folder_for_asset(14)) refresh(inventory_uuid(*trash));
}
void Inventory::item_left(std::string_view id) {
    std::lock_guard lock(mutex_);
    if (!items_.contains(id)) return;
    erase_item_locked(std::string(id)); rebuild_locked(); ++revision_;
}
bool Inventory::can_receive(std::string_view id,std::int64_t asset_type) const {
    std::lock_guard lock(mutex_);
    if (!can_create_locked(id)) return false;
    // Outfits, marketplace listings and their stock take nothing directly; Landmarks and Favorites take landmarks only.
    for (unsigned depth=0;depth<=128;++depth) {
        const auto folder=folders_.find(id); if (folder==folders_.end()) return false;
        const auto type=folder->second.preferred_type;
        if (type==46 || type==47 || type==48 || (type>=53 && type<=55)) return false;
        if (depth==0 && (type==3 || type==23) && asset_type!=3) return false;
        if (id==root_) return true;
        id=folder->second.parent;
    }
    return false;
}
void Inventory::refresh(std::string_view id) {
    std::lock_guard lock(mutex_); refresh_locked(id);
}
void Inventory::refresh_item_folder(std::string_view id) {
    std::lock_guard lock(mutex_);
    if (const auto item=items_.find(id);item!=items_.end()) refresh_locked(item->second.parent);
    else if (const auto found=created_parents_.find(id);found!=created_parents_.end()) refresh_locked(found->second);
}
void Inventory::refresh_locked(std::string_view id) {
    auto it=folders_.find(id);if(it==folders_.end() || placeholders_.contains(it->first))return;
    // A folder with edits waiting keeps what it shows; it is fetched once they are done (release_locked).
    if (held_locked(it->first)) {deferred_.insert(it->first);return;}
    if(it->second.state==InventoryLoad::loading) invalidated_.insert(it->first);
    else {it->second.state=InventoryLoad::unknown;queue_locked(it->first,true);}
    ++revision_;
}
void Inventory::observe_update(const InventoryUpdate& update) {
    std::lock_guard lock(mutex_);
    std::map<Uuid,Uuid> parents;
    for (const auto& folder:update.folders) parents.emplace(folder.id,folder.parent);
    std::set<std::string> refresh;
    const auto refresh_parent=[&](Uuid id) {
        for (unsigned depth=0;depth<=128 && id!=Uuid{};++depth) {
            auto key=inventory_uuid(id);
            if (auto folder=folders_.find(key);folder!=folders_.end() && folder->second.owner==agent_) {
                refresh.insert(std::move(key)); return;
            }
            auto parent=parents.find(id);
            if (parent==parents.end()) break;
            id=parent->second;
        }
        refresh.insert(root_);
    };
    // New entries put straight into Received Items (not made by this viewer) are deliveries. The Marketplace's arrive as one
    // BulkUpdateInventory: Received Items itself, the new folder in it, and that folder's items.
    const auto inbox=inbox_locked();
    for (const auto& folder:update.folders) {
        const auto key=inventory_uuid(folder.id);
        if (!inbox.empty() && !folders_.contains(key) && inventory_uuid(folder.parent)==inbox) note_delivery_locked(key,true,"update");
        if (!folders_.contains(key)) recent_folders_.insert(key);
        refresh_parent(folder.parent);
    }
    for (const auto& item:update.items) {
        const auto key=inventory_uuid(item.id),parent=inventory_uuid(item.parent);
        const auto old=items_.find(key);
        if (old==items_.end()) recent_items_.insert(key);
        if (!inbox.empty() && old==items_.end() && parent==inbox) {if (item.callback==0) note_delivery_locked(key,false,"update"); else delivered_.insert(key);}
        // The item a create_named_item or copy_named_item ticket waits for: in the folder it asked for, with its callback
        // or (when the answer carries none) new.
        if (!ops_.empty()) if (const auto& head=ops_.front();(head.kind==Op::Kind::create_item || head.kind==Op::Kind::copy) && head.phase==Op::Phase::sent &&
                head.destination==parent && (item.callback ? item.callback==head.callback : old==items_.end())) {
            if (named_items_.erase(head.ticket)) {
                created_items_[head.ticket]={key,std::chrono::steady_clock::now()+std::chrono::seconds(30)};
                while (created_items_.size()>64) created_items_.erase(created_items_.begin());
                if (created_parents_.size()>=64) created_parents_.clear();
                created_parents_[key]=parent;
            }
            if (head.kind==Op::Kind::create_item && head.type==56) {if (shared_items_.size()>=64) shared_items_.clear();shared_items_.insert(key);}
        }
        count_arrival_locked(key,parent,item.callback,old!=items_.end());
        // An item that moved: the folder it left changed too.
        if (old!=items_.end() && old->second.parent!=parent) refresh.insert(old->second.parent);
        refresh_parent(item.parent);
    }
    // A few are fetched by themselves first, to show at once. Many (a folder given whole) come with their folder.
    if (update.items.size()<=16) for (const auto& item:update.items)
        if (auto key=inventory_uuid(item.id);folders_.contains(inventory_uuid(item.parent)) && std::find(arrived_.begin(),arrived_.end(),key)==arrived_.end()) arrived_.push_back(std::move(key));
    for (const auto& folder:refresh) refresh_locked(folder);
    changed_.notify_all();
}
void Inventory::item_arrived(const Uuid& item,const Uuid& folder) {
    std::lock_guard lock(mutex_);
    if (item!=Uuid{}) {recent_items_.insert(inventory_uuid(item));arrived_.push_back(inventory_uuid(item));}
    refresh_locked(inventory_uuid(folder));
    changed_.notify_all();
}
// One item as the server has it, shown before the fetch of its folder brings the rest. Folders with edits waiting keep what
// they show, and a folder just given is left to its own fetch, which tells what in it is new.
void Inventory::show_arrived_locked(InventoryItem item) {
    const auto parent=folders_.find(item.parent);
    if (parent==folders_.end() || parent->second.owner!=agent_ || placeholders_.contains(item.parent) || held_locked(item.parent) ||
        (recent_folders_.contains(item.parent) && !child_items_.contains(item.parent))) return;
    if (const auto old=items_.find(item.id);old!=items_.end()) {
        if (held_locked(old->second.parent)) return;
        erase_item_locked(item.id);
    }
    auto& list=child_items_[item.parent];
    list.insert(std::upper_bound(list.begin(),list.end(),item.sort_key,[&](const std::string& key,const std::string& other) {
        const auto found=items_.find(other); return found!=items_.end() && key<found->second.sort_key;}),item.id);
    index_favorite_locked(item.id,item.favorite); invalidate_folder_date_locked(item.parent);
    items_.insert_or_assign(item.id,std::move(item)); rebuild_locked();
}
std::string Inventory::inbox_locked() const {
    for (const auto& [id,folder]:folders_) if (folder.owner==agent_ && folder.preferred_type==received_items_type) return id;
    return {};
}
void Inventory::note_delivery_locked(const std::string& id,bool folder,const char* how) {
    if (!delivered_.contains(id) && deliveries_.try_emplace(id,PendingDelivery{folder,false,std::chrono::steady_clock::now()}).second)
        log_error(std::string("delivery noticed: ")+(folder ? "folder" : "item")+", by "+how);
}
std::optional<InventoryGiveTree> Inventory::give_tree(std::string_view folder,std::size_t limit) {
    std::lock_guard lock(mutex_);
    if (!folders_.contains(folder)) return std::nullopt;
    InventoryGiveTree tree;std::vector<std::string> open{std::string(folder)};
    while (!open.empty() && tree.folders.size()+tree.items.size()<limit) {
        const auto id=std::move(open.back());open.pop_back();
        if (const auto it=folders_.find(id);it!=folders_.end() && it->second.state!=InventoryLoad::complete){tree.complete=false;refresh_locked(id);}
        if (const auto items=child_items_.find(id);items!=child_items_.end())
            for (const auto& child:items->second) if (const auto item=items_.find(child);item!=items_.end() && item->second.linked.empty()) tree.items.push_back(item->second);
        if (const auto folders=child_folders_.find(id);folders!=child_folders_.end())
            for (const auto& child:folders->second){tree.folders.push_back(child);open.push_back(child);}
    }
    return tree;
}
std::vector<InventoryDelivery> Inventory::take_deliveries() {
    std::lock_guard lock(mutex_);
    std::vector<InventoryDelivery> out;
    const auto now=std::chrono::steady_clock::now();
    const auto from=[&](const InventoryItem& item) {return item.last_owner.empty() || item.last_owner==inventory_uuid(Uuid{}) ? item.creator : item.last_owner;};
    for (auto it=deliveries_.begin();it!=deliveries_.end();) {
        auto& [id,pending]=*it;
        InventoryDelivery delivery;delivery.id=id;delivery.folder=pending.folder;
        bool ready=false;
        if (pending.folder) {
            if (const auto folder=folders_.find(id);folder!=folders_.end()) {
                delivery.name=folder->second.name;
                // Who it is from comes from what is in it, fetched once; after a few seconds it goes without.
                if (!pending.fetched) {
                    pending.fetched=true;pending.since=now;
                    if (folder->second.state!=InventoryLoad::complete && folder->second.state!=InventoryLoad::loading) refresh_locked(id);
                }
                if (const auto children=child_items_.find(id);children!=child_items_.end())
                    for (const auto& child:children->second) if (const auto item=items_.find(child);item!=items_.end()) {delivery.from=from(item->second);break;}
                ready=!delivery.from.empty() || folder->second.state==InventoryLoad::complete || now-pending.since>std::chrono::seconds(8);
            }
        } else if (const auto item=items_.find(id);item!=items_.end()) {delivery.name=item->second.name;delivery.from=from(item->second);ready=true;}
        // Never named (moved or gone before the fetch): dropped.
        if (ready) {
            log_error(std::string("delivery shown: ")+(delivery.folder ? "folder" : "item")+(delivery.from.empty() ? ", sender unknown" : ", sender known"));
            delivered_.insert(id);out.push_back(std::move(delivery));it=deliveries_.erase(it);
        }
        else if (now-pending.since>std::chrono::seconds(30)) {log_error("delivery dropped: never found in Received Items");it=deliveries_.erase(it);}
        else ++it;
    }
    return out;
}
std::uint64_t Inventory::revision() const { std::lock_guard lock(mutex_); return revision_; }
Inventory::TextureItems Inventory::texture_items(bool materials) const {
    return typed_items([materials](const InventoryItem& item){return materials ? item.type=="material" || item.type=="57" : item.type=="texture" || item.type=="0";});
}
Inventory::TextureItems Inventory::settings_items() const {
    return typed_items([](const InventoryItem& item){return item.type=="settings" || item.type=="56";});
}
Inventory::TextureItems Inventory::typed_items(const std::function<bool(const InventoryItem&)>& wanted) const {
    std::lock_guard lock(mutex_);
    TextureItems out;
    out.complete=std::all_of(folders_.begin(),folders_.end(),[](const auto& f){return f.second.state==InventoryLoad::complete;});
    // Each folder's path below its root, and which root it is under; worked out once per folder.
    struct Place { std::string path; bool library=false, trash=false; };
    std::map<std::string,Place,std::less<>> places;
    const auto place=[&](const std::string& folder)->const Place& {
        if (auto found=places.find(folder);found!=places.end()) return found->second;
        Place p; std::vector<std::string_view> names; std::string_view at=folder;
        for (unsigned depth=0;depth<=128 && !at.empty();++depth) {
            const auto it=folders_.find(at); if (it==folders_.end()) break;
            if (it->first==library_root_) { p.library=true; break; }
            if (it->first==root_) break;
            if (it->second.owner==agent_ && it->second.preferred_type==14) p.trash=true;
            names.push_back(it->second.name); at=it->second.parent;
        }
        for (auto name=names.rbegin();name!=names.rend();++name) { if (!p.path.empty()) p.path+=" \xE2\x80\xBA "; p.path+=*name; }
        return places.emplace(folder,std::move(p)).first->second;
    };
    for (const auto& [id,item]:items_) {
        if (!wanted(item) || !item.linked.empty()) continue;
        const auto& p=place(item.parent);
        out.items.push_back({item,p.path,p.library,p.trash});
    }
    return out;
}
InventoryView Inventory::view(std::size_t fo,std::size_t io,std::size_t count,InventoryTab tab,InventoryPrefix prefix) const {
    std::lock_guard lock(mutex_);
    const auto key=folded(std::string(prefix.text));
    prefix.text=key;
    if (tab!=InventoryTab::all) {
        auto view=filtered_view_locked(fo,io,count,tab,prefix);
        if (tab==InventoryTab::recent) pinned_folders_locked(view,tab);
        fill_worn_locked(view);fill_folder_dates_locked(view);
        return view;
    }
    InventoryView v; v.revision=revision_; v.selected=selected_; if (auto f=folders_.find(selected_);f!=folders_.end()) v.selected_name=f->second.name; v.status=operation_error_.empty()?status_:operation_error_; v.selected_folder_index=selected_folder_index_; v.folder_total=tree_.size(); v.loaded_items=items_.size();
    static const std::vector<std::string> empty;
    const auto found=child_items_.find(selected_);
    const auto& source=found==child_items_.end()?empty:found->second;
    if (sorted_revision_!=revision_) {
        std::vector<const InventoryItem*> items;
        items.reserve(source.size());
        for (const auto& id:source) {
            if (auto it=items_.find(id);it!=items_.end()) items.push_back(&it->second);
        }
        sort_items_locked(items,selected_);
        sorted_items_.clear(); sorted_items_.reserve(items.size());
        for (const auto* item:items) sorted_items_.push_back(item->id);
        const auto folder_it=child_folders_.find(selected_);
        sorted_content_folders_=folder_it!=child_folders_.end() ? folder_it->second : empty;
        sort_folders_locked(sorted_content_folders_);
        sorted_revision_=revision_;
    }
    // Searching, the contents are what matched: the items whose names match, and the folders that lead to matches. A folder
    // found by its own name shows everything in it.
    std::vector<std::string> matched_items,matched_folders;
    const auto selected_folder=folders_.find(selected_);
    // Filtering, the contents are the items that pass, and the folders that lead to them (every folder with Always show folders).
    const bool filter=filter_.restricts() ||
        (!query_.empty() && !(selected_folder!=folders_.end() && search_.matches(selected_folder->second.sort_key)));
    if (filter) {
        const bool prune=pruned_locked();
        for (const auto& id:sorted_items_) if (search_items_.contains(id)) matched_items.push_back(id);
        for (const auto& id:sorted_content_folders_) if (!prune || search_paths_.contains(id)) matched_folders.push_back(id);
    }
    const auto& shown=!filter ? sorted_items_ : matched_items;
    const auto& children=!filter ? sorted_content_folders_ : matched_folders;
    v.item_total=children.size()+shown.size();
    if (!key.empty()) {
        if (prefix.contents) {
            for (std::size_t i=0;i<children.size() && !v.match;++i) match_prefix(v,folders_.at(children[i]),i,key,true);
            for (std::size_t i=0;i<shown.size() && !v.match;++i) match_prefix(v,items_.at(shown[i]),children.size()+i,key,false);
        } else {
            for (std::size_t i=0;i<tree_.size() && !v.match;++i) match_prefix(v,tree_[i].folder,i,key,true);
        }
    }
    for (std::size_t i=std::min(fo,tree_.size()),end=std::min(tree_.size(),fo+count);i<end;++i) v.folders.push_back(tree_[i]);
    if (count) pinned_folders_locked(v,tab);
    const auto end=std::min(v.item_total,io+count);
    for (auto i=std::min(io,v.item_total);i<end;++i) {
        if (i<children.size()) { if (auto folder=folders_.find(children[i]);folder!=folders_.end()) v.contents.emplace_back(folder->second); }
        else if (auto item=items_.find(shown[i-children.size()]);item!=items_.end()) v.contents.emplace_back(item->second);
    }
    fill_worn_locked(v);fill_folder_dates_locked(v);
    return v;
}

void Inventory::pinned_folders_locked(InventoryView& view,InventoryTab tab) const {
    const auto& selected=tab==InventoryTab::all ? selected_ : filtered_tree_locked(tab).selected;
    const auto visible=[&](const std::string& id) {
        return tab!=InventoryTab::all || !pruned_locked() || search_paths_.contains(id);
    };
    const auto trashed=[&](std::string_view id) {
        for (unsigned depth=0;depth<=128 && !id.empty();++depth) {
            const auto folder=folders_.find(id);
            if (folder==folders_.end()) return false;
            if (folder->second.preferred_type==14) return true;
            id=folder->second.parent;
        }
        return false;
    };
    std::vector<std::string> pins;
    for (const auto& id:favorite_ids_) if (folders_.contains(id) && visible(id) && !trashed(id)) pins.push_back(id);
    sort_folders_locked(pins);
    for (const auto& root:pins) {
        std::unordered_set<std::string> seen;
        const auto walk=[&](auto&& self,const std::string& id,unsigned depth)->void {
            const auto folder=folders_.find(id);
            if (folder==folders_.end() || depth>128 || !seen.insert(id).second) return;
            const auto children=child_folders_.find(id);
            const bool has_children=children!=child_folders_.end() && std::any_of(children->second.begin(),children->second.end(),visible);
            const bool open=has_children && expanded_pins_.contains(id);
            view.pinned_folders.emplace_back(root,InventoryView::FolderRow{folder->second,depth,open,id==selected,has_children});
            if (id==selected && view.selected.empty()) {
                view.selected=id;
                view.selected_name=folder->second.name;
            }
            if (open) {
                auto ordered=children->second;
                std::erase_if(ordered,[&](const auto& child){return !visible(child);});
                sort_folders_locked(ordered);
                for (const auto& child:ordered) self(self,child,depth+1);
            }
        };
        walk(walk,root,0);
    }
}

InventoryView Inventory::filtered_view_locked(std::size_t fo,std::size_t io,std::size_t count,InventoryTab tab,InventoryPrefix prefix) const {
    const bool recent=tab==InventoryTab::recent;
    const bool favorites=tab==InventoryTab::favorites;
    const auto& tree=filtered_tree_locked(tab);
    InventoryView view;
    view.revision=revision_;
    view.status=operation_error_.empty()?status_:operation_error_;
    view.loaded_items=items_.size();

    std::unordered_set<std::string> paths,hits; // hits: the folders above recent items that match the search
    std::vector<std::string> shown_folders;
    std::vector<const InventoryItem*> shown;
    // Worn lists the entries under the folder selected in its tree (everything when none is). Recent lists the selected
    // folder as All does: its own entries, and the folders in it that hold recent ones (everything when none is selected).
    const bool nested=recent && !tree.selected.empty();
    const auto under_selected=[&](std::string_view folder) {
        if (nested) return folder==tree.selected;
        if (favorites || tree.selected.empty()) return true;
        for (unsigned depth=0;depth<=128 && !folder.empty();++depth) {
            if (folder==tree.selected) return true;
            const auto found=folders_.find(folder);if (found==folders_.end()) return false;
            folder=found->second.parent;
        }
        return false;
    };
    const auto now=std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto take=[&](const std::string& id) {
        const auto item=items_.find(id);
        auto folder=folders_.end();
        if (item!=items_.end()) {
            folder=folders_.find(item->second.parent);
            if (recent && (folder==folders_.end() || folder->second.owner!=agent_ || folder->second.preferred_type==46)) return;
            if (!filter_passes_locked(item->second,now)) return;
            if (search_.matches(item->second.sort_key)) {
                if (under_selected(item->second.parent)) shown.push_back(&item->second);
                if (nested) for (auto at=folder;at!=folders_.end() && hits.insert(at->first).second;at=folders_.find(at->second.parent)) {}
            }
        } else if (favorites) {
            folder=folders_.find(id);
            if (folder!=folders_.end() && search_.matches(folder->second.sort_key)) shown_folders.push_back(id);
        }
        for (;folder!=folders_.end() && paths.insert(folder->first).second;
             folder=folders_.find(folder->second.parent)) {}
    };
    if (recent) for (const auto& id:recent_ids_locked(now)) take(id);
    else for (const auto& id:favorites ? favorite_ids_ : equipped_) take(id);
    if (nested) if (const auto children=child_folders_.find(tree.selected);children!=child_folders_.end())
        for (const auto& child:children->second) if (hits.contains(child)) shown_folders.push_back(child);
    sort_folders_locked(shown_folders);
    // Recent puts priority-keyword matches first, whichever folder they are in; All does so folder by folder (sort_items_locked).
    const bool promote=recent && !priority_keywords_.empty();
    std::sort(shown.begin(),shown.end(),[&](auto* a,auto* b) {
        if (promote) {
            const bool first=inventory_keywords::matches(a->name,priority_keywords_),second=inventory_keywords::matches(b->name,priority_keywords_);
            if (first!=second) return first;
        }
        return item_before(*a,*b,recent ? InventorySort::date_descending : sort_);
    });
    view.item_total=shown_folders.size()+shown.size();
    if (prefix.contents && !prefix.text.empty()) {
        for (std::size_t i=0;i<shown_folders.size() && !view.match;++i) match_prefix(view,folders_.at(shown_folders[i]),i,prefix.text,true);
        for (std::size_t i=0;i<shown.size() && !view.match;++i) match_prefix(view,*shown[i],shown_folders.size()+i,prefix.text,false);
    }
    for (auto i=io;i<view.item_total && view.contents.size()<count;++i) {
        if (i<shown_folders.size()) view.contents.emplace_back(folders_.at(shown_folders[i]));
        else view.contents.emplace_back(*shown[i-shown_folders.size()]);
    }

    const auto walk=[&](auto&& self,const std::string& id,unsigned depth)->void {
        if (depth>128 || !paths.erase(id)) return;
        const auto children=child_folders_.find(id);
        const bool has_children=children!=child_folders_.end() &&
            std::any_of(children->second.begin(),children->second.end(),[&](const auto& child){return paths.contains(child);});
        const bool open=has_children && !tree.collapsed.contains(id);
        const bool selected=id==tree.selected;
        const auto index=view.folder_total++;
        const auto& folder=folders_.at(id);
        if (!prefix.contents) match_prefix(view,folder,index,prefix.text,true);
        if (selected) {
            view.selected=id;
            view.selected_name=folder.name;
            view.selected_folder_index=index;
        }
        if (index>=fo && view.folders.size()<count) view.folders.push_back({folder,depth,open,selected,has_children});
        if (open) {
            std::vector<std::string> ordered;
            for (const auto& child:children->second) if (paths.contains(child)) ordered.push_back(child);
            sort_folders_locked(ordered);
            for (const auto& child:ordered) self(self,child,depth+1);
        }
    };
    walk(walk,root_,0);
    if (!library_root_.empty()) walk(walk,library_root_,0);
    return view;
}

void Inventory::load_cache() {
    if (cache_.empty()) return;
    try {
        std::error_code ec; const auto size=std::filesystem::file_size(cache_,ec);
        if (ec || size>64u*1024u*1024u) return;
        std::ifstream in(cache_,std::ios::binary); auto json=nlohmann::json::parse(in,nullptr,false);
        if (json.is_discarded()) return;
        const auto format=json.value("format",0);
        if ((format!=1 && format!=2) || json.value("agent",std::string{})!=agent_ ||
            json.value("root",std::string{})!=root_ || !json.contains("folders") || !json["folders"].is_array() ||
            !json.contains("items") || !json["items"].is_array() || json["items"].size()>500000) return;
        std::map<std::string,std::size_t> valid;
        for (const auto& f:json["folders"]) {
            const auto key=f.value("id",std::string{}); const auto version=f.value("version",std::int64_t(-1));
            auto it=folders_.find(key);
            if (it!=folders_.end() && version>=0 && it->second.version==version && f.contains("item_count") && f["item_count"].is_number_unsigned()) {
                valid.emplace(key,f["item_count"].get<std::size_t>());
                const auto thumbnail=f.value("thumbnail",std::string{});if (parse_uuid(thumbnail)) it->second.thumbnail=thumbnail;
                if (const auto date=f.value("created_at",std::int64_t(0)); date>0) it->second.created_at=date;
                it->second.favorite=f.value("favorite",it->second.favorite);
            }
        }
        // A version change only means the contents moved on; the last known favorite stays until the server says otherwise.
        if (const auto pins=json.find("favorite_folders");pins!=json.end() && pins->is_array() && pins->size()<=100000)
            for (const auto& pin:*pins) if (pin.is_string()) if (auto it=folders_.find(pin.get<std::string>());it!=folders_.end() && it->second.owner==agent_) it->second.favorite=true;
        for (const auto& x:json["items"]) {
            InventoryItem i; i.id=x.value("id",std::string{}); i.parent=x.value("parent",std::string{});
            if (!parse_uuid(i.id) || !valid.contains(i.parent)) continue;
            i.name=x.value("name",std::string{}); i.description=x.value("description",std::string{});
            i.type=x.value("type",std::string{}); i.inventory_type=x.value("inventory_type",std::string{});
            i.asset=x.value("asset",std::string{}); i.linked=x.value("linked",std::string{}); i.thumbnail=x.value("thumbnail",std::string{});
            i.creator=x.value("creator",std::string{}); i.owner=x.value("owner",std::string{}); i.last_owner=x.value("last_owner",std::string{}); i.group=x.value("group",std::string{});
            i.runtime=x.value("runtime",std::string{}); i.base_mask=x.value("base_mask",0u); i.owner_mask=x.value("owner_mask",0u);
            i.group_mask=x.value("group_mask",0u); i.everyone_mask=x.value("everyone_mask",0u); i.next_owner_mask=x.value("next_owner_mask",0u);
            i.flags=x.value("flags",0u); i.sale_type=x.value("sale_type",std::string{}); i.sale_price=x.value("sale_price",std::int64_t(0));
            i.created_at=x.value("created_at",std::int64_t(0)); i.favorite=x.value("favorite",false);
            if (i.name.size()<=1024 && i.description.size()<=1024) { i.sort_key=folded(i.name); items_.insert_or_assign(i.id,std::move(i)); }
        }
        std::map<std::string,std::size_t> counts;
        for (const auto& [key,item]:items_) ++counts[item.parent];
        for (const auto& [key,expected]:valid) if (counts[key]==expected) {
            auto& folder=folders_.at(key);
            // Older caches were populated without the favorite flag on the folder's own record.
            folder.state=format==1 && folder.owner==agent_ ? InventoryLoad::stale : InventoryLoad::complete;
        }
        for (auto it=items_.begin();it!=items_.end();) {
            const auto f=folders_.find(it->second.parent);
            if (f==folders_.end() || (f->second.state!=InventoryLoad::complete && f->second.state!=InventoryLoad::stale)) it=items_.erase(it); else ++it;
        }
    } catch (...) { items_.clear(); for (auto& [id,f]:folders_) f.state=InventoryLoad::unknown; }
}
// The cache holds only what the server has: never while an edit is shown that it has not confirmed (a failed one would
// come back at the next login, its folders' versions unchanged), and never placeholders.
bool Inventory::save_cache() const {
    if (cache_.empty()) return true;
    try {
        nlohmann::json out={{"format",2},{"agent",agent_},{"root",root_},{"folders",nlohmann::json::array()},{"items",nlohmann::json::array()}};
        std::set<std::string> complete;
        std::uint64_t epoch=0; std::string last;
        {
            std::lock_guard lock(mutex_);
            if (!ops_.empty()) return false;
            epoch=op_epoch_;
            for (const auto& [key,f]:folders_) if (f.state==InventoryLoad::complete && f.version>=0 && !placeholders_.contains(key)) {
                const auto items=child_items_.find(key);
                out["folders"].push_back({{"id",key},{"version",f.version},{"item_count",items==child_items_.end()?0:items->second.size()},{"thumbnail",f.thumbnail},{"favorite",f.favorite},{"created_at",f.created_at}}); complete.insert(key);
            }
            // Favorites are folder metadata, not contents: keep them even when the folder's contents are not cacheable.
            auto& pins=out["favorite_folders"]=nlohmann::json::array();
            for (const auto& [key,f]:folders_) if (f.favorite && f.owner==agent_ && key!=root_) pins.push_back(key);
        }
        // Items in slices, so the model is not locked for long; an edit made meanwhile (only edits change records off
        // this thread) leaves the snapshot mixed, and the cache is written later instead.
        for (bool more=true;more;) {
            std::lock_guard lock(mutex_);
            if (op_epoch_!=epoch || !ops_.empty()) return false;
            auto it=last.empty()?items_.begin():items_.upper_bound(last);
            for (unsigned n=0;n<4096 && it!=items_.end();++n,++it) {
                const auto& i=it->second; last=it->first;
                if (!complete.contains(i.parent) || placeholders_.contains(i.id)) continue;
                out["items"].push_back({{"id",i.id},{"parent",i.parent},{"name",i.name},{"description",i.description},{"type",i.type},
                    {"inventory_type",i.inventory_type},{"asset",i.asset},{"linked",i.linked},{"thumbnail",i.thumbnail},{"creator",i.creator},
                    {"owner",i.owner},{"last_owner",i.last_owner},{"group",i.group},{"runtime",i.runtime},{"base_mask",i.base_mask},
                    {"owner_mask",i.owner_mask},{"group_mask",i.group_mask},{"everyone_mask",i.everyone_mask},{"next_owner_mask",i.next_owner_mask},
                    {"flags",i.flags},{"sale_type",i.sale_type},{"sale_price",i.sale_price},{"created_at",i.created_at},{"favorite",i.favorite}});
            }
            more=it!=items_.end();
        }
        std::error_code ec; std::filesystem::create_directories(cache_.parent_path(),ec); if (ec) return true;
        auto temp=cache_; temp+=L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
        { std::ofstream file(temp,std::ios::binary|std::ios::trunc); if (!file) return true; file << out.dump(); file.close(); if (!file) { std::filesystem::remove(temp,ec); return true; } }
        if (!MoveFileExW(temp.c_str(),cache_.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)) std::filesystem::remove(temp,ec);
    } catch (...) { }
    return true;
}

void Inventory::run(std::optional<HttpsUrl> personal,std::optional<HttpsUrl> library,std::stop_token stop,const HttpTransport& transport,
                    std::optional<HttpsUrl> personal_v3,std::optional<HttpsUrl> library_v3,
                    const std::function<HttpResult(const HttpsUrl&,std::stop_token,std::chrono::milliseconds)>& get,
                    std::optional<HttpsUrl> upload,std::optional<MeshEndpoint> assets,const HttpTransport& patch,
                    const std::function<HttpResult(const HttpsUrl&,std::stop_token,std::chrono::milliseconds)>& remove) {
    const HRESULT com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    struct Com { HRESULT result; ~Com() { if (SUCCEEDED(result)) CoUninitialize(); } } com_guard{com};
    // The session is over when this returns: the next one's Recent tab starts from here.
    struct Logout { std::filesystem::path path; ~Logout() {
        if (path.empty()) return;
        std::error_code ec; std::filesystem::create_directories(path.parent_path(),ec);
        if (std::ofstream out(path,std::ios::trunc);out) out<<std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    } } logout{cache_.empty() ? std::filesystem::path{} : logout_path()};
    std::map<std::string,unsigned> attempts;
    std::set<std::string> absent; // link targets the server did not send with their folder: links to what is gone
    bool dirty=false;
    // A new folder on the server: its id, or nothing when it was not made.
    const auto create_category=[&](const std::string& parent,const std::string& name)->std::optional<std::string> {
        std::string escaped; for (const char c:name) {if (c=='&') escaped+="&amp;"; else if (c=='<') escaped+="&lt;"; else if (c=='>') escaped+="&gt;"; else if (c>=0 && c<' ') escaped+=' '; else escaped+=c;}
        Uuid transaction{};
        if (!personal_v3 || !parse_uuid(parent) || BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0) return {};
        auto path=personal_v3->path(); auto at=path.find(L'?'); auto query=at==std::wstring::npos?std::wstring{}:path.substr(at+1);
        if (at!=std::wstring::npos) path.resize(at); if (!path.empty() && path.back()==L'/') path.pop_back();
        auto tid=inventory_uuid(transaction); auto wide_parent=std::wstring(parent.begin(),parent.end());
        auto url=parse_https_url(L"https://"+personal_v3->host()+L":"+std::to_wstring(personal_v3->port())+path+L"/category/"+wide_parent+L"?tid="+std::wstring(tid.begin(),tid.end())+(query.empty()?L"":L"&"+query));
        std::string body="<llsd><map><key>categories</key><array><map><key>category_id</key><uuid>00000000-0000-0000-0000-000000000000</uuid><key>parent_id</key><uuid>"+parent+"</uuid><key>type_default</key><integer>-1</integer><key>name</key><string>"+escaped+"</string></map></array></map></llsd>";
        if (!url) return {};
        const auto reply=transport(*url,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(15));
        if (reply.error!=HttpError::none) return {};
        // The new folder's id: the reply's _created_categories.
        const std::string_view text(reinterpret_cast<const char*>(reply.body.data()),reply.body.size());
        if (const auto at=text.find("_created_categories");at!=std::string_view::npos)
            if (const auto open=text.find("<uuid>",at);open!=std::string_view::npos && open+6+36<=text.size() && parse_uuid(text.substr(open+6,36)))
                return std::string(text.substr(open+6,36));
        return {};
    };
    // The edits this thread sends (AIS requests); the circuit sends moves, copies and new items.
    const auto head_runs_here=[&] {
        if (ops_.empty() || ops_.front().phase!=Op::Phase::queued) return false;
        const auto kind=ops_.front().kind; return kind==Op::Kind::edit || kind==Op::Kind::favorites || kind==Op::Kind::create_folder || kind==Op::Kind::masks;
    };
    while (!stop.stop_requested()) {
        InventoryFolder request;
        InventoryLoad previous=InventoryLoad::unknown; std::uint64_t seq=0;
        {
            std::unique_lock lock(mutex_);
            expire_ops_locked(std::chrono::steady_clock::now());
            // Everyone may copy a new settings item, as the old viewer makes them.
            for (auto it=shared_items_.begin();it!=shared_items_.end();) {
                if (!items_.contains(*it)) {++it;continue;}
                const auto id=*it; it=shared_items_.erase(it); queue_masks_locked(id,0,0x8000u);
            }
            if (prepare_head_locked() && head_runs_here()) {
                auto& head=ops_.front(); head.phase=Op::Phase::sent;
                const auto ticket=head.ticket; const auto kind=head.kind; const auto edit=head.edit; const auto favorites=head.favorites;
                const auto parent=head.destination, name=head.name;
                const auto terms=kind==Op::Kind::masks ? head.changes.front() : Change{};
                const auto clear=head.clear; const auto ao_folder=head.ao?ao_folder_locked():std::string{};
                lock.unlock();
                ao::EditResult result;
                if (kind==Op::Kind::favorites) {
                    result.success=personal_v3.has_value();
                    if (!result.success) result.message="favorites cannot be changed in this region";
                    for (const auto& change:favorites) {
                        if (!result.success || stop.stop_requested()) break;
                        const auto url=inventory_record_url(*personal_v3,change.id,change.folder);
                        const std::string_view body=change.favorite
                            ?"<llsd><map><key>favorite</key><map><key>toggled</key><boolean>true</boolean></map></map></llsd>"
                            :"<llsd><map><key>favorite</key><undef/></map></llsd>";
                        if (!url || patch(*url,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(15)).error!=HttpError::none)
                            {result.success=false;result.message="the server did not take it";}
                    }
                } else if (kind==Op::Kind::create_folder) {
                    if (auto created=create_category(parent,name)) {result.success=true;result.selected=*created;}
                    else result.message="the server did not take it";
                } else if (kind==Op::Kind::masks) {
                    const auto& after=terms.terms_after;
                    std::string body="<llsd><map><key>permissions</key><map>";
                    const auto mask_key=[&](const char* key,std::uint32_t value){body+="<key>"+std::string(key)+"</key><integer>"+std::to_string(std::int32_t(value))+"</integer>";};
                    if (clear) {mask_key("base_mask",after.base_mask);mask_key("owner_mask",after.owner_mask);}
                    mask_key("group_mask",after.group_mask);mask_key("everyone_mask",after.everyone_mask);mask_key("next_owner_mask",after.next_owner_mask);
                    body+="</map></map></llsd>";
                    const auto url=personal_v3 ? inventory_record_url(*personal_v3,terms.id,false) : std::nullopt;
                    if (!url) result.message="inventory cannot be changed in this region";
                    else {
                        const auto reply=patch(*url,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(20));
                        const std::string_view text(reinterpret_cast<const char*>(reply.body.data()),reply.body.size());
                        result.success=reply.error==HttpError::none;
                        if (!result.success) result.message="the server did not take it";
                        // The answer is the item as it is now, where the server sends it: what its owner may do is what counts.
                        else if (const auto answer=clear ? parse_inventory_llsd(text) : std::nullopt) if (const auto* item=object(&*answer)) if (const auto* now=object(field(*item,"permissions")))
                            if (const auto* owner=field(*now,"owner_mask");owner && (mask(owner) & clear)) {result.success=false;result.message="the server kept them";}
                        if (!result.success) log_failure(cache_,"permissions of "+terms.id+" failed: "+result.message+" ("+std::to_string(reply.status)+")\n    sent: "+body+"\n    got: "+std::string(text.substr(0,2048)));
                    }
                } else {
                    ao::InventoryTransport edits; edits.get=get; edits.post=transport; edits.patch=patch; edits.remove=remove; edits.ao=ao_folder;
                    if (personal_v3) result=ao::edit_inventory(*personal_v3,upload?&*upload:nullptr,assets?&*assets:nullptr,root_,agent_,edit,stop,edits);
                    else result.message="inventory cannot be changed in this region";
                    if (!result.success) {
                        std::string text="edit "+std::to_string(int(edit.kind))+" on "+edit.set+" failed: "+result.message;
                        for (const auto& line:result.trace) text+="\n  "+line;
                        log_failure(cache_,text);
                    }
                }
                if (stop.stop_requested()) break;
                lock.lock();
                if (ops_.empty() || ops_.front().ticket!=ticket) continue;
                if (!result.success) {fail_head_locked(result.message);rebuild_locked();continue;}
                auto& done=ops_.front();
                if (done.outfit) outfit_results_.push_back({ticket,edit.kind,true,result.message,result.selected});
                if (clear) {taken_rights_.insert(ticket);while (taken_rights_.size()>64) taken_rights_.erase(taken_rights_.begin());}
                std::set<std::string> check;
                for (const auto& id:result.refresh) if (folders_.contains(id)) check.insert(id);
                if (!done.created.empty() && parse_uuid(result.selected)) {rekey_locked(done.created,result.selected);check.insert(result.selected);}
                // The stars shown are what the server now has; anything else waits for a fetch of what changed.
                if (kind==Op::Kind::favorites) finish_head_locked();
                else if (done.changes.empty()) {finish_head_locked();for (const auto& id:check) refresh_locked(id);}
                else {check.insert(done.folders.begin(),done.folders.end());enter_verify_locked(done,std::move(check),std::chrono::seconds(30));}
                rebuild_locked();
                continue;
            }
            if (ao_edit_) {
                auto edit=std::move(*ao_edit_);ao_edit_.reset();const auto ao_folder=ao_folder_locked();lock.unlock();
                ao::EditResult result;
                ao::InventoryTransport edits;edits.get=get;edits.post=transport;edits.patch=patch;edits.remove=remove;edits.ao=ao_folder;
                edits.has_animation=[&](const std::string& id){std::lock_guard held(mutex_);const auto item=items_.find(id);return item!=items_.end() && (item->second.type=="animatn" || item->second.type=="20");};
                if(personal_v3) result=ao::edit_inventory(*personal_v3,upload?&*upload:nullptr,assets?&*assets:nullptr,root_,agent_,edit,stop,edits);
                else result.message="AO inventory editing is unavailable in this region";
                if(!result.success && !stop.stop_requested()) {
                    std::string text="AO edit "+std::to_string(int(edit.kind))+" on "+(edit.set.empty()?edit.item:edit.set)+" failed: "+result.message;
                    for(const auto& line:result.trace)text+="\n  "+line;
                    log_failure(cache_,text);
                }
                for(const auto& id:result.refresh)refresh(id);
                lock.lock();
                if(const auto trash=system_folder_locked(14);!result.discard.empty() && trash!=root_ && !ao_folder.empty()) {
                    Op op;op.kind=Op::Kind::move;op.ao=true;op.destination=trash;op.failure="A half-made set could not be moved to Trash";
                    Change change;change.id=result.discard;change.folder=true;change.before=ao_folder;change.after=trash;
                    op.folders={ao_folder,trash,result.discard};op.changes.push_back(std::move(change));queue_op_locked(std::move(op));
                }
                ao_result_=std::move(result);ao_busy_=false;++revision_;continue;
            }
            if (!create_folders_.empty()) {
                auto request=std::move(create_folders_.front()); create_folders_.pop_front(); lock.unlock();
                const auto created=create_category(request.parent,request.name);
                lock.lock(); if (request.ticket) created_folders_[request.ticket]=created.value_or(std::string{});
                operation_error_=created?"":"Could not create folder"; ++revision_;
                if (created) refresh_locked(request.parent);
                continue;
            }
            if (!arrived_.empty()) {
                const auto wanted=std::move(arrived_.front()); arrived_.pop_front();
                const auto url=personal_v3 ? inventory_record_url(*personal_v3,wanted,false) : std::nullopt;
                if (!url) continue;
                lock.unlock();
                const auto reply=get(*url,stop,std::chrono::seconds(10));
                std::optional<InventoryItem> item;
                if (reply.error==HttpError::none) if (const auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(reply.body.data()),reply.body.size()}))
                    if (const auto* record=object(&*parsed)) item=read_item(*record,id(field(*record,"parent_id")));
                lock.lock();
                if (item && item->id==wanted) {
                    if (item->type.empty() && !item->linked.empty()) item->type="link";
                    show_arrived_locked(std::move(*item));
                }
                continue;
            }
            if (queue_.empty()) {
                const bool failed=std::any_of(folders_.begin(),folders_.end(),[](const auto& pair){return pair.second.state==InventoryLoad::failed;});
                if (const std::string status=failed?"Some folders failed to load":"";status!=status_) {status_=status;++revision_;}
                // The cache is written when the session ends (below), as the reference viewer does at logout. Written here, after
                // every fetch, a large inventory held the model a third of a second at a time and the frame waited for it.
                const auto ready=[&]{return !queue_.empty() || !arrived_.empty() || !create_folders_.empty() || ao_edit_.has_value() || head_runs_here();};
                // With edits pending, wake now and then to give up on ones the server never answers.
                if (ops_.empty()) {if (!changed_.wait(lock,stop,ready)) break;}
                else {changed_.wait_for(lock,stop,std::chrono::milliseconds(250),ready); if (stop.stop_requested()) break;}
                continue;
            }
            const auto key=queue_.front(); queue_.pop_front(); queued_.erase(key);
            const bool forced=forced_.erase(key)>0;
            auto it=folders_.find(key);
            if (it==folders_.end() || placeholders_.contains(key) || (!forced && it->second.state==InventoryLoad::complete)) continue;
            // A folder with edits waiting is fetched once they are done, unless the fetch is to check one of them.
            if (!forced && held_locked(key)) {deferred_.insert(key);continue;}
            previous=it->second.state;
            if (!forced || previous!=InventoryLoad::complete) it->second.state=InventoryLoad::loading;
            request=it->second; seq=++fetch_started_; status_="Loading"; ++revision_;
        }
        auto* endpoint=request.owner==agent_ ? (personal?&*personal:nullptr) : (library?&*library:nullptr);
        auto* modern=request.owner==agent_ ? (personal_v3?&*personal_v3:nullptr) : (library_v3?&*library_v3:nullptr);
        std::string body="<llsd><map><key>folders</key><array><map><key>folder_id</key><uuid>"+request.id+
            "</uuid><key>owner_id</key><uuid>"+request.owner+"</uuid><key>sort_order</key><integer>0</integer>"
            "<key>fetch_folders</key><boolean>true</boolean><key>fetch_items</key><boolean>true</boolean></map></array></map></llsd>";
        std::optional<Batch> modern_batch; HttpResult modern_response; bool modern_parsed=false;
        if (modern) if (auto url=inventory_record_url(*modern,request.id,true,true)) {
            modern_response=get(*url,stop,std::chrono::seconds(15));
            if (modern_response.error==HttpError::none) if (auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(modern_response.body.data()),modern_response.body.size()}))
                {modern_parsed=true;modern_batch=read_v3(*parsed,request);}
        }
        HttpResult response;
        if (!modern_batch && endpoint && !stop.stop_requested()) response=transport(*endpoint,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::inventory,stop,std::chrono::seconds(15));
        if (stop.stop_requested()) {
            std::lock_guard lock(mutex_); if (auto it=folders_.find(request.id);it!=folders_.end()) { it->second.state=InventoryLoad::unknown; queue_locked(request.id,true); }
            break;
        }
        auto parsed=response.error==HttpError::none?parse_inventory_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()}):std::nullopt;
        const auto* top=parsed?object(&*parsed):nullptr; const auto* fs=top?array(field(*top,"folders")):nullptr;
        const auto* folder=fs && fs->size()==1?object(&fs->front()):nullptr;
        const auto* categories_value=folder?field(*folder,"categories"):nullptr; const auto* entries_value=folder?field(*folder,"items"):nullptr;
        const auto* categories=array(categories_value); const auto* entries=array(entries_value);
        auto version=folder?number(field(*folder,"version")):-1;
        auto created_at=folder?number(field(*folder,"created_at"),0):0;
        const auto expected=folder?number(field(*folder,"descendents")):-1;
        bool ok=folder && id(field(*folder,"folder_id"))==request.id && id(field(*folder,"owner_id"))==request.owner &&
            version>=0 && (!categories_value || categories) && (!entries_value || entries) &&
            (categories?categories->size():0)+(entries?entries->size():0)<=500000 && expected>=0;
        std::optional<bool> favorite=folder ? server_favorite(*folder) : std::nullopt;
        std::vector<FetchedFolder> children;
        std::vector<InventoryItem> records;
        if (modern_batch) {
            version=modern_batch->version; created_at=modern_batch->created_at; favorite=modern_batch->favorite;
            children=std::move(modern_batch->folders); records=std::move(modern_batch->items); ok=true;
        }
        else if (ok) {
            if (categories) for (const auto& v:*categories) { const auto* o=object(&v); if (!o) {ok=false;break;} auto f=read_folder(*o,request.owner);
                if (f.id.empty() || f.parent!=request.id || f.id==request.id) {ok=false;break;} children.push_back({std::move(f),server_favorite(*o)}); }
            if (entries) for (const auto& v:*entries) { const auto* o=object(&v); if (!o) {ok=false;break;} auto item=read_item(*o,request.id);
                if (item) records.push_back(std::move(*item)); }
            if (std::int64_t(children.size()+records.size())!=expected) ok=false;
        }
        if (ok) {
            std::set<std::string> ids;
            for (const auto& entry:children) if (!ids.insert(entry.folder.id).second) ok=false;
            ids.clear(); for (const auto& item:records) if (!ids.insert(item.id).second) ok=false;
            std::sort(records.begin(),records.end(),[](const auto& a,const auto& b){return a.sort_key<b.sort_key;});
        }
        bool retry_move=false,merged=false;
        {
            std::unique_lock lock(mutex_); auto it=folders_.find(request.id); if (it==folders_.end()) continue;
            if (ok && it->second.version>=0 && version<it->second.version) ok=false;
            // A folder with edits waiting keeps what it shows: this answer may predate them. It only confirms the edit
            // being checked, or comes in once nothing holds the folder (held_batch_locked).
            bool merge=true;
            if (held_locked(request.id)) {
                std::set<std::string> received;
                if (ok) {for (const auto& entry:children) received.insert(entry.folder.id);for (const auto& item:records) received.insert(item.id);}
                const auto held=held_batch_locked(request.id,seq,ok,received);
                it=folders_.find(request.id);
                if (it==folders_.end()) {rebuild_locked();continue;}
                if (held!=Held::merge) {
                    merge=false; retry_move=held==Held::retry; invalidated_.erase(request.id);
                    if (it->second.state==InventoryLoad::loading) it->second.state=previous==InventoryLoad::loading?InventoryLoad::unknown:previous;
                }
            }
            const auto epoch=op_epoch_;
            if (!merge) {}
            else if (!ok) {
                log_failure(cache_,"folder "+request.id+" \""+request.name+"\" failed to load (attempt "+std::to_string(attempts[request.id]+1)+"): ais "+
                    (modern?std::to_string(modern_response.status)+(modern_parsed?" parsed, rejected by read_v3":" unreadable"):"unavailable")+
                    "; fetch "+(modern_batch?"not tried":std::to_string(response.status)+(parsed?"":" unreadable"))+
                    "; version "+std::to_string(version)+" (shown "+std::to_string(it->second.version)+"), entries "+std::to_string(children.size()+records.size())+
                    " of "+std::to_string(expected),request.id,modern?&modern_response:nullptr,modern_batch?nullptr:&response);
                it->second.state=InventoryLoad::failed;
                if ((endpoint || modern) && ++attempts[request.id]<3) { it->second.state=InventoryLoad::unknown; queue_locked(request.id,false); }
            } else {
                std::set<std::string> received_folders; for (const auto& entry:children) received_folders.insert(entry.folder.id);
                std::vector<std::string> removed;
                if (auto old=child_folders_.find(request.id);old!=child_folders_.end())
                    for (const auto& key:old->second) if (!received_folders.contains(key)) removed.push_back(key);
                std::set<std::string> visited;
                while (!removed.empty()) {
                    auto key=std::move(removed.back()); removed.pop_back();
                    if (key==request.id || key==root_ || key==library_root_ || !visited.insert(key).second) continue;
                    if (auto nested=child_folders_.find(key);nested!=child_folders_.end()) {
                        removed.insert(removed.end(),nested->second.begin(),nested->second.end()); child_folders_.erase(nested);
                    }
                    if (auto old_items=child_items_.find(key);old_items!=child_items_.end()) {
                        for (const auto& id:old_items->second) {
                            items_.erase(id);
                            favorite_ids_.erase(id);
                            placeholders_.erase(id);
                        }
                        child_items_.erase(old_items);
                    }
                    // The id made here for a folder the server has now named: the selection and open state go with it.
                    if (const auto real=resolved_.find(key);real!=resolved_.end() && received_folders.contains(real->second)) {
                        if (selected_==key) selected_=real->second;
                        if (expanded_.contains(key)) expanded_.insert(real->second);
                    }
                    placeholders_.erase(key);
                    queued_.erase(key); std::erase(queue_,key); expanded_.erase(key);
                    if (selected_==key) selected_=root_;
                    for (auto& tree:filtered_trees_) {
                        tree.collapsed.erase(key);
                        if (tree.selected==key) tree.selected.clear();
                    }
                    folder_dates_.erase(key);
                    recent_folders_.erase(key);
                    // Keep the favorite index entry: a folder moved elsewhere may vanish here before its new parent is fetched.
                    folders_.erase(key);
                }
                auto& direct=child_folders_[request.id];
                std::erase_if(direct,[&](const auto& key){return !received_folders.contains(key);});
                if (request.owner==agent_ && request.preferred_type!=46) {
                    bool acquired_folder=false;
                    if (!recent_folders_.empty() && !child_items_.contains(request.id)) {
                        auto folder=it;
                        for (unsigned depth=0;depth<=128 && folder!=folders_.end() && folder->first!=root_;++depth) {
                            if (recent_folders_.contains(folder->first)) {acquired_folder=true;break;}
                            folder=folders_.find(folder->second.parent);
                        }
                    }
                    for (const auto& item:records)
                        if ((acquired_folder || item.created_at>=session_started_) && !items_.contains(item.id)) recent_items_.insert(item.id);
                }
                // Big folders let the model go now and then. An edit made meanwhile may delete this very folder (Delete
                // permanently, Empty Trash): then nothing more of it is written, and what was is taken out again.
                const auto pause=[&] {++revision_;lock.unlock();std::this_thread::yield();lock.lock();return folders_.contains(request.id);};
                auto old_items=std::move(child_items_[request.id]);
                child_items_[request.id].clear();
                // Received Items fetched: entries nowhere in the inventory before are deliveries, however the server told us.
                // A folder's record carries no date here, but the login named every folder there was; where what was directly in
                // it is not known, an item's date says whether it came since the last logout.
                if (request.owner==agent_ && it->second.preferred_type==received_items_type) {
                    for (const auto& item:records)
                        if (!items_.contains(item.id) && item.linked.empty() && (inbox_loaded_ || item.created_at>last_logout_)) note_delivery_locked(item.id,false,"fetch");
                    for (const auto& [child,child_favorite]:children)
                        if (!folders_.contains(child.id) && !child.name.empty() && (inbox_loaded_ || folders_listed_)) note_delivery_locked(child.id,true,"fetch");
                }
                // Delivered while logged out: all that is in it came after the last logout.
                if (away_.erase(request.id) && !records.empty() && std::all_of(records.begin(),records.end(),[&](const auto& item){return item.created_at>last_logout_;}))
                    note_delivery_locked(request.id,true,"date");
                // Links shown under ids made here, by what they point to: each becomes the new link the server has for it.
                std::map<std::string,std::string> shown;
                for (const auto& id:old_items) if (placeholders_.contains(id)) if (const auto old=items_.find(id);old!=items_.end() && !old->second.linked.empty()) shown.emplace(old->second.linked,id);
                if (!shown.empty()) for (const auto& item:records) if (const auto link=shown.find(item.linked);link!=shown.end() && !items_.contains(item.id)) resolved_[link->second]=item.id;
                bool gone=false;
                for (std::size_t n=0;n<old_items.size() && !gone;++n) {
                    if (auto old=items_.find(old_items[n]);old!=items_.end() && old->second.parent==request.id) {
                        favorite_ids_.erase(old->first);
                        placeholders_.erase(old->first); // the server's entries replace what was shown for an edit it took
                        items_.erase(old);
                    }
                    if ((n+1)%256==0) gone=!pause();
                }
                std::size_t added=0; std::vector<std::string> written;
                for (auto& item:records) {
                    if (gone) break;
                    if (auto old=items_.find(item.id);old!=items_.end() && old->second.parent!=request.id) {
                        invalidate_folder_date_locked(old->second.parent);
                        std::erase(child_items_[old->second.parent],item.id);
                    }
                    index_favorite_locked(item.id,item.favorite && request.owner==agent_);
                    child_items_[request.id].push_back(item.id); written.push_back(item.id); items_.insert_or_assign(item.id,std::move(item));
                    if (++added%256==0) gone=!pause();
                }
                if (gone) {
                    for (const auto& id:written) if (auto item=items_.find(id);item!=items_.end() && item->second.parent==request.id) {favorite_ids_.erase(id);items_.erase(item);}
                    child_items_.erase(request.id);
                    reapply_ops_locked(); rebuild_locked();
                    continue;
                }
                it=folders_.find(request.id);
                for (auto& [child,child_favorite]:children) {
                    auto found=folders_.find(child.id);
                    if (!child_favorite) child.favorite=found!=folders_.end()?found->second.favorite:favorite_ids_.contains(child.id);
                    index_favorite_locked(child.id,child.favorite && child.owner==agent_);
                    if (found==folders_.end()) { if (child.preferred_type==-2) child.preferred_type=-1; auto key=child.id; child_folders_[child.parent].push_back(key); folders_.emplace(key,std::move(child)); queue_locked(key,false); }
                    else {
                        if (found->second.parent!=child.parent) {
                            invalidate_folder_date_locked(found->second.parent);
                            std::erase(child_folders_[found->second.parent],child.id);
                            child_folders_[child.parent].push_back(child.id);
                        }
                        found->second.parent=child.parent; found->second.name=child.name; found->second.sort_key=child.sort_key;found->second.thumbnail=child.thumbnail;
                        found->second.favorite=child.favorite;
                        if (child.created_at>0) found->second.created_at=child.created_at;
                        if (child.preferred_type!=-2) found->second.preferred_type=child.preferred_type;
                        if (child.version>=0 && child.version>found->second.version) {
                            found->second.version=child.version; found->second.state=InventoryLoad::unknown; queue_locked(child.id,false);
                        }
                    }
                }
                auto& indexed_folders=child_folders_[request.id];
                std::sort(indexed_folders.begin(),indexed_folders.end(),[&](const auto& a,const auto& b){return folder_before(folders_.at(a),folders_.at(b));});
                invalidate_folder_date_locked(request.id);
                if (created_at>0) it->second.created_at=created_at;
                if (favorite) {
                    it->second.favorite=*favorite;
                    index_favorite_locked(request.id,*favorite && request.owner==agent_ && request.id!=root_);
                }
                if (it->second.owner==agent_ && it->second.preferred_type==received_items_type) inbox_loaded_=true;
                it->second.version=version; it->second.state=InventoryLoad::complete; attempts.erase(request.id); dirty=true; merged=true;
            }
            // An edit made while the lock was let go may have been written over: show every pending edit again, and
            // fetch the folder once more.
            if (merge && op_epoch_!=epoch) {reapply_ops_locked();invalidated_.insert(request.id);}
            if (merge && invalidated_.erase(request.id)) refresh_locked(request.id);
            rebuild_locked();
        }
        // What a folder's links point to comes with it, as the reference viewer fetches its Current Outfit folder
        // (AISAPI::FetchCOF): what is worn, and what an outfit holds, is known when the folder is, not when the folders
        // the items are kept in have loaded, which for a large inventory is minutes later.
        if (merged && modern && request.owner==agent_) {
            auto linked=modern_batch?std::move(modern_batch->linked):std::vector<InventoryItem>{};
            std::vector<std::string> missing;
            {
                std::lock_guard lock(mutex_); std::set<std::string_view> have; for (const auto& item:linked) have.insert(item.id);
                if (auto links=child_items_.find(request.id);links!=child_items_.end()) for (const auto& key:links->second) {
                    const auto link=items_.find(key); if (link==items_.end() || (link->second.type!="link" && link->second.type!="24")) continue;
                    const auto& target=link->second.linked.empty()?link->second.asset:link->second.linked;
                    if (!items_.contains(target) && !have.contains(target) && !absent.contains(target)) missing.push_back(target);
                }
            }
            if (!missing.empty() && !stop.stop_requested()) if (auto url=inventory_record_url(*modern,request.id,true,false,true)) {
                const auto reply=get(*url,stop,std::chrono::seconds(15)); const auto before=linked.size();
                if (reply.error==HttpError::none) if (auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(reply.body.data()),reply.body.size()})) {
                    const auto* top=object(&*parsed); const auto* embedded=top?object(field(*top,"_embedded")):nullptr;
                    read_linked(embedded?object(field(*embedded,"links")):nullptr,linked);
                    // A link to something deleted stays unanswered: it is not asked for again.
                    std::set<std::string_view> have; for (const auto& item:linked) have.insert(item.id);
                    for (const auto& target:missing) if (!have.contains(target)) absent.insert(target);
                }
                if (request.preferred_type==46) log_failure(cache_,"current outfit: "+std::to_string(missing.size())+" worn items not loaded yet, "+
                    std::to_string(linked.size()-before)+" came with the folder's links (status "+std::to_string(reply.status)+")");
            }
            if (!linked.empty()) {
                std::lock_guard lock(mutex_); bool any=false;
                for (auto& item:linked) {
                    // Only into a folder still to be fetched: its own fetch then replaces what was put here.
                    const auto parent=folders_.find(item.parent);
                    if (items_.contains(item.id) || parent==folders_.end() || parent->second.state==InventoryLoad::complete || parent->second.state==InventoryLoad::loading ||
                        held_locked(item.parent) || placeholders_.contains(item.parent)) continue;
                    auto& list=child_items_[item.parent];
                    list.insert(std::upper_bound(list.begin(),list.end(),item.sort_key,[&](const std::string& key,const std::string& other) {
                        const auto found=items_.find(other); return found!=items_.end() && key<found->second.sort_key;}),item.id);
                    items_.insert_or_assign(item.id,std::move(item)); any=true;
                }
                if (any) {++revision_; rebuild_locked();}
            }
        }
        if (retry_move || (!ok && (endpoint || modern))) { std::unique_lock lock(mutex_); changed_.wait_for(lock,stop,std::chrono::milliseconds(250),[]{return false;}); }
    }
    if (dirty) save_cache();
}
}
