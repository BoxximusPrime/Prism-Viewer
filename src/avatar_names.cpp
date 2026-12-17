#include "avatar_names.h"
#include "inventory.h"
#include <algorithm>
#include <cctype>
#include <objbase.h>
#include <set>

namespace prism::session {
namespace {
const Value* field(const Value::Object& object,std::string_view key) {
    const auto it=object.find(key); return it==object.end()?nullptr:&it->second;
}
std::string name(const Value* value) {
    const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
    if (!text || text->size()>256 || std::any_of(text->begin(),text->end(),[](unsigned char c){return c<32 || c==127;})) return {};
    return *text;
}
}
std::map<Uuid,AvatarName> parse_avatar_names(std::string_view xml,std::span<const Uuid> requested,std::vector<Uuid>* bad) {
    std::map<Uuid,AvatarName> result; const std::set<Uuid> allowed(requested.begin(),requested.end());
    const auto parsed=parse_llsd(xml); const auto* top=parsed?std::get_if<Value::Object>(&parsed->data):nullptr;
    if (const auto* ids=top && bad?field(*top,"bad_ids"):nullptr) if (const auto* list=std::get_if<Value::Array>(&ids->data))
        for (const auto& value:*list) if (auto id=parse_uuid(name(&value)); id && allowed.contains(*id)) bad->push_back(*id);
    const auto* agents=top?field(*top,"agents"):nullptr; const auto* array=agents?std::get_if<Value::Array>(&agents->data):nullptr;
    if (!array || array->size()>requested.size()) return result;
    for (const auto& value:*array) {
        const auto* object=std::get_if<Value::Object>(&value.data); if (!object) continue;
        auto id=parse_uuid(name(field(*object,"id"))); if (!id || !allowed.contains(*id)) continue;
        AvatarName entry; entry.display=name(field(*object,"display_name")); entry.username=name(field(*object,"username"));
        if (entry.username.empty()) entry.username=name(field(*object,"sl_id"));
        if (const auto* value=field(*object,"is_display_name_default")) if (const auto* flag=std::get_if<bool>(&value->data)) entry.display_is_default=*flag;
        if (!entry.display.empty() || !entry.username.empty()) result.insert_or_assign(*id,std::move(entry));
    }
    return result;
}
std::optional<AvatarName> AvatarNames::get(const Uuid& id) {
    if (std::all_of(id.begin(),id.end(),[](auto byte){return byte==0;})) return {};
    std::lock_guard lock(mutex_); auto it=entries_.find(id);
    if (it==entries_.end()) {
        if (entries_.size()>=4096) {
            auto oldest=entries_.end();
            for (auto current=entries_.begin();current!=entries_.end();++current)
                if (!current->second.queued && (oldest==entries_.end() || current->second.last_seen<oldest->second.last_seen)) oldest=current;
            if (oldest==entries_.end()) return {}; entries_.erase(oldest);
        }
        it=entries_.emplace(id,Entry{}).first;
    }
    auto& entry=it->second; const auto now=std::chrono::steady_clock::now();
    entry.last_seen=now;
    if (!entry.queued && now>=entry.retry && queue_.size()<1024) {
        entry.queued=true; queue_.push_back(id); changed_.notify_all();
    }
    if (entry.value.display.empty() && entry.value.username.empty()) return {};
    return entry.value;
}
bool AvatarNames::unresolved(const Uuid& id) {
    std::lock_guard lock(mutex_); const auto it=entries_.find(id);
    if (it==entries_.end() || !it->second.legacy || !it->second.value.display.empty() || !it->second.value.username.empty()) return false;
    return std::chrono::steady_clock::now()-it->second.legacy_since>std::chrono::seconds(20);
}
std::vector<Uuid> AvatarNames::take_legacy(std::size_t most) {
    std::lock_guard lock(mutex_); std::vector<Uuid> ids;
    while (!legacy_queue_.empty() && ids.size()<most) {ids.push_back(legacy_queue_.front());legacy_queue_.pop_front();}
    return ids;
}
// Legacy names are "First Last", shown as "First" for the Resident surname; the username is the same, lowercase, dot-joined.
void AvatarNames::set_legacy(const Uuid& id,const std::string& first,const std::string& last) {
    const auto bad=[](const std::string& text){return text.size()>64 || std::any_of(text.begin(),text.end(),[](unsigned char c){return c<32 || c==127;});};
    if (first.empty() || bad(first) || bad(last)) return;
    std::lock_guard lock(mutex_); const auto it=entries_.find(id);
    if (it==entries_.end() || !it->second.legacy || !it->second.value.display.empty() || !it->second.value.username.empty()) return;
    const bool resident=last.empty() || last=="Resident";
    auto username=resident?first:first+"."+last; for (auto& c:username) c=char(std::tolower(static_cast<unsigned char>(c)));
    it->second.value={resident?first:first+" "+last,std::move(username),true};
}
void AvatarNames::run(const HttpsUrl& endpoint,std::stop_token stop) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    struct Guard { HRESULT result; ~Guard(){if(SUCCEEDED(result)) CoUninitialize();} } guard{com};
    while (!stop.stop_requested()) {
        std::vector<Uuid> batch;
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock,stop,[&]{return !queue_.empty();})) break;
            while (!queue_.empty() && batch.size()<32) {batch.push_back(queue_.front());queue_.pop_front();}
        }
        auto path=endpoint.path(); path+=path.find(L'?')==std::wstring::npos?L"?ids=":L"&ids=";
        for (std::size_t i=0;i<batch.size();++i) {
            if (i) path+=L"&ids="; const auto id=inventory_uuid(batch[i]);path.append(id.begin(),id.end());
        }
        auto url=parse_https_url(L"https://"+endpoint.host()+L":"+std::to_wstring(endpoint.port())+path);
        auto response=url?https_get(*url,stop,std::chrono::seconds(15)):HttpResult{};
        std::map<Uuid,AvatarName> parsed; std::vector<Uuid> bad;
        if (response.error==HttpError::none)
            parsed=parse_avatar_names({reinterpret_cast<const char*>(response.body.data()),response.body.size()},batch,&bad);
        std::lock_guard lock(mutex_); const auto now=std::chrono::steady_clock::now();
        for (const auto& id:batch) if (auto it=entries_.find(id);it!=entries_.end()) {
            auto& entry=it->second; entry.queued=false;
            if (auto result=parsed.find(id);result!=parsed.end()) {entry.value=std::move(result->second);entry.failures=0;entry.retry=now+std::chrono::minutes(5);continue;}
            if (stop.stop_requested()) {entry.retry=now;continue;}
            // Not an agent to this service, or failing again and again: the legacy name is asked for instead.
            const bool unknown=std::find(bad.begin(),bad.end(),id)!=bad.end() || ++entry.failures>=3;
            entry.retry=now+std::chrono::seconds(unknown?300:10);
            if (unknown && !entry.legacy && entry.value.display.empty() && entry.value.username.empty()) {entry.legacy=true;entry.legacy_since=now;legacy_queue_.push_back(id);}
        }
    }
}
}
