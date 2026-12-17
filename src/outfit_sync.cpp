#include "outfit_sync.h"
#include "inventory.h"
#include <algorithm>
#include <set>
#include <map>
#include <windows.h>
#include <bcrypt.h>

namespace prism::session {
namespace {
const Value* field(const Value::Object& o,std::string_view key) {auto i=o.find(key);return i==o.end()?nullptr:&i->second;}
std::string string(const Value* v) {if(v)if(auto* s=std::get_if<std::string>(&v->data))return *s;return {};}
std::optional<HttpsUrl> url(const HttpsUrl& base,const std::wstring& suffix,const std::wstring& extra={}) {
    auto path=base.path();const auto at=path.find(L'?');
    const auto query=at==std::wstring::npos?std::wstring{}:path.substr(at+1);
    if(at!=std::wstring::npos)path.resize(at);if(!path.empty() && path.back()==L'/')path.pop_back();
    path+=suffix;
    if(!extra.empty() || !query.empty())path+=L"?"+extra+(extra.empty() || query.empty()?L"":L"&")+query;
    return parse_https_url(L"https://"+base.host()+L":"+std::to_wstring(base.port())+path);
}
std::string escape(std::string_view value) {
    std::string out;for(char c:value) switch(c) {case '&':out+="&amp;";break;case '<':out+="&lt;";break;case '>':out+="&gt;";break;default:out+=c;}
    return out;
}
}
bool sync_outfit_attachment(const HttpsUrl& endpoint,std::string_view outfit,const AttachmentAction& action,std::stop_token stop,
                            const OutfitGet& get,const HttpTransport& post,const OutfitGet& remove) {
    if(!parse_uuid(outfit) || action.item.id==Uuid{} || action.item.owner==Uuid{} || stop.stop_requested())return false;
    const std::wstring folder(outfit.begin(),outfit.end());
    auto fetch=url(endpoint,L"/category/"+folder+L"/children",L"depth=0"); if(!fetch)return false;
    auto response=get(*fetch,stop,std::chrono::seconds(15));if(response.error!=HttpError::none)return false;
    auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
    auto* root=parsed?std::get_if<Value::Object>(&parsed->data):nullptr;
    auto* embedded_value=root?field(*root,"_embedded"):nullptr;
    auto* embedded=embedded_value?std::get_if<Value::Object>(&embedded_value->data):nullptr;
    auto* links_value=embedded?field(*embedded,"links"):nullptr;
    auto* links=links_value?std::get_if<Value::Object>(&links_value->data):nullptr;
    const auto root_id=root?parse_uuid(string(field(*root,"category_id"))):std::nullopt;
    const auto* version=root?field(*root,"version"):nullptr;
    const auto* revision=version?std::get_if<std::int64_t>(&version->data):nullptr;
    const auto* owner=root?field(*root,"agent_id"):nullptr;
    if(!root_id || *root_id!=*parse_uuid(outfit) || !links || !revision || *revision<0 ||
       (owner && parse_uuid(string(owner))!=std::optional<Uuid>{action.item.owner}))return false;
    std::vector<Uuid> matching; unsigned clothing_count=0, next_order=0;
    for(const auto& [key,value]:*links) {
        const auto* entry=std::get_if<Value::Object>(&value.data);auto link_id=parse_uuid(key);
        if(!entry || !link_id || parse_uuid(string(field(*entry,"item_id")))!=link_id || parse_uuid(string(field(*entry,"parent_id")))!=root_id)return false;
        auto target=parse_uuid(string(field(*entry,"linked_id")));if(!target)target=parse_uuid(string(field(*entry,"asset_id")));
        if(!target)return false;
        if(*target==action.item.id)matching.push_back(*link_id);
        if (action.item.inventory_type==18) {
            const auto desc=string(field(*entry,"desc"));
            if (!desc.empty() && desc[0]=='@') {
                // Second Life allows 60 clothing layers in total, of any mix of types (not 5 per type).
                try { auto value=std::stoul(desc.substr(1)); if (value/100>=4 && value/100<=16) ++clothing_count; if (value/100==(action.item.flags & 255)) next_order=(std::max)(next_order,unsigned(value%100)+1); } catch (...) { }
            }
        }
    }
    if(action.attach) {
        if(!matching.empty())return true;
        if (action.item.inventory_type==18 && (clothing_count>=60 || next_order>=100)) return false;
        Uuid transaction{};if(BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return false;
        const auto tid=inventory_uuid(transaction);const std::wstring wide_tid(tid.begin(),tid.end());
        auto target=url(endpoint,L"/category/"+folder,L"tid="+wide_tid);if(!target)return false;
        const auto body="<llsd><map><key>links</key><array><map><key>linked_id</key><uuid>"+inventory_uuid(action.item.id)+
            "</uuid><key>type</key><integer>24</integer><key>inv_type</key><integer>"+std::to_string(action.item.inventory_type)+"</integer><key>name</key><string>"+escape(action.item.name)+
            "</string><key>desc</key><string>"+(action.item.inventory_type==18 ? "@"+std::to_string((action.item.flags & 255)*100+next_order) : "")+"</string></map></array></map></llsd>";
        return post(*target,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(15)).error==HttpError::none;
    }
    for(const auto& link:matching) {
        const auto id=inventory_uuid(link);auto target=url(endpoint,L"/item/"+std::wstring(id.begin(),id.end()));
        if(!target || remove(*target,stop,std::chrono::seconds(15)).error!=HttpError::none)return false;
    }
    return true;
}
std::string apply_outfit_links(const HttpsUrl& endpoint,std::string_view outfit,const OutfitLinkEdit& edit,std::stop_token stop,bool* changed,
                               const OutfitGet& get,const HttpTransport& post,const OutfitGet& remove) {
    if(changed)*changed=false;
    if(!parse_uuid(outfit) || stop.stop_requested())return "the outfit is unavailable";
    const std::wstring folder(outfit.begin(),outfit.end());
    auto fetch=url(endpoint,L"/category/"+folder+L"/children",L"depth=0");if(!fetch)return "the outfit is unavailable";
    auto response=get(*fetch,stop,std::chrono::seconds(15));if(response.error!=HttpError::none)return "the outfit could not be read";
    auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
    auto* root=parsed?std::get_if<Value::Object>(&parsed->data):nullptr;
    auto* embedded_value=root?field(*root,"_embedded"):nullptr;auto* embedded=embedded_value?std::get_if<Value::Object>(&embedded_value->data):nullptr;
    auto* links_value=embedded?field(*embedded,"links"):nullptr;auto* links=links_value?std::get_if<Value::Object>(&links_value->data):nullptr;
    if(!root || parse_uuid(string(field(*root,"category_id")))!=parse_uuid(outfit))return "the outfit could not be read";
    // What the folder links to now: each item's links, the outfit folder links, and the top layer of each clothing type.
    std::map<Uuid,std::vector<Uuid>> linked;std::vector<std::pair<Uuid,Uuid>> outfit_links;std::map<unsigned,unsigned> next_order;unsigned clothing=0;
    if(links)for(const auto& [key,value]:*links) {
        const auto* entry=std::get_if<Value::Object>(&value.data);const auto link=parse_uuid(key);if(!entry || !link)continue;
        auto target=parse_uuid(string(field(*entry,"linked_id")));if(!target)target=parse_uuid(string(field(*entry,"asset_id")));if(!target)continue;
        std::int64_t type=-1;if(const auto* t=field(*entry,"type"))if(const auto* n=std::get_if<std::int64_t>(&t->data))type=*n;
        if(type==25 || string(field(*entry,"type"))=="link_f"){outfit_links.emplace_back(*link,*target);continue;}
        linked[*target].push_back(*link);
        if(const auto desc=string(field(*entry,"desc"));desc.size()>1 && desc[0]=='@')try {
            const auto value=std::stoul(desc.substr(1));const auto wearable=unsigned(value/100);
            if(wearable>=4 && wearable<=16){++clothing;next_order[wearable]=(std::max)(next_order[wearable],unsigned(value%100)+1);}
        } catch(...) {}
    }
    const std::set<Uuid> removing(edit.remove.begin(),edit.remove.end());
    std::string body;
    const auto link_map=[&](const Uuid& target,int type,int inventory_type,const std::string& name,const std::string& desc) {
        body+="<map><key>linked_id</key><uuid>"+inventory_uuid(target)+"</uuid><key>type</key><integer>"+std::to_string(type)+"</integer><key>inv_type</key><integer>"+
              std::to_string(inventory_type)+"</integer><key>name</key><string>"+escape(name)+"</string><key>desc</key><string>"+escape(desc)+"</string></map>";
    };
    for(const auto& item:edit.add) {
        if(item.item==Uuid{} || removing.contains(item.item) || linked.contains(item.item))continue;
        std::string desc;
        if(item.wearable<=16) {
            if(item.wearable>=4){if(++clothing>60)return "the outfit would have more than 60 clothing layers";}
            auto& order=next_order[item.wearable];if(order>=100)return "a clothing type has too many layers";
            desc="@"+std::to_string(item.wearable*100+order++);
        }
        link_map(item.item,24,item.inventory_type,item.name,desc);linked[item.item];
    }
    if(edit.outfit && std::none_of(outfit_links.begin(),outfit_links.end(),[&](const auto& link){return link.second==*edit.outfit;}))
        link_map(*edit.outfit,25,8,edit.outfit_name,"");
    if(!body.empty()) {
        if(changed)*changed=true;
        Uuid transaction{};if(BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return "the outfit could not be changed";
        const auto tid=inventory_uuid(transaction);
        auto target=url(endpoint,L"/category/"+folder,L"tid="+std::wstring(tid.begin(),tid.end()));if(!target)return "the outfit is unavailable";
        const auto request="<llsd><map><key>links</key><array>"+body+"</array></map></llsd>";
        if(post(*target,{reinterpret_cast<const std::uint8_t*>(request.data()),request.size()},HttpContent::llsd,stop,std::chrono::seconds(20)).error!=HttpError::none)
            return "the new links could not be added";
    }
    std::vector<Uuid> doomed;
    for(const auto& item:removing)if(const auto found=linked.find(item);found!=linked.end())doomed.insert(doomed.end(),found->second.begin(),found->second.end());
    if(edit.outfit)for(const auto& [link,target]:outfit_links)if(target!=*edit.outfit)doomed.push_back(link);
    if(changed && !doomed.empty())*changed=true;
    for(const auto& link:doomed) {
        const auto id=inventory_uuid(link);auto target=url(endpoint,L"/item/"+std::wstring(id.begin(),id.end()));
        if(!target || remove(*target,stop,std::chrono::seconds(15)).error!=HttpError::none)return "a link could not be removed";
    }
    return {};
}
bool update_outfit_appearance(const HttpsUrl& endpoint,const HttpsUrl& appearance,std::string_view outfit,std::stop_token stop,const OutfitGet& get,const HttpTransport& post,std::string* error) {
    const auto fail=[&](std::string why){if(error)*error=std::move(why);return false;};
    const std::wstring folder(outfit.begin(),outfit.end()); auto fetch=url(endpoint,L"/category/"+folder+L"/children",L"depth=0");
    if (!fetch) return false; auto response=get(*fetch,stop,std::chrono::seconds(15)); if (response.error!=HttpError::none) return fail("the outfit could not be read");
    auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
    auto* root=parsed?std::get_if<Value::Object>(&parsed->data):nullptr; auto* v=root?field(*root,"version"):nullptr;
    auto* version=v?std::get_if<std::int64_t>(&v->data):nullptr;
    if (!root || parse_uuid(string(field(*root,"category_id")))!=parse_uuid(outfit) || !version || *version<0) return false;
    const auto body="<llsd><map><key>cof_version</key><integer>"+std::to_string(*version)+"</integer></map></llsd>";
    auto updated=post(appearance,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(15));
    if (updated.error!=HttpError::none) return fail(updated.status ? "the appearance service answered "+std::to_string(updated.status) : std::string("the appearance service did not answer"));
    auto reply=parse_inventory_llsd({reinterpret_cast<const char*>(updated.body.data()),updated.body.size()});
    auto* map=reply?std::get_if<Value::Object>(&reply->data):nullptr; auto* success=map?field(*map,"success"):nullptr;
    auto* accepted=success?std::get_if<bool>(&success->data):nullptr;
    if (accepted && *accepted) return true;
    const auto why=map?string(field(*map,"error")):std::string{};
    return fail(why.empty() ? std::string("the appearance service refused the outfit") : why);
}
bool refresh_outfit_link(const HttpsUrl& endpoint,std::string_view outfit,const Uuid& item,std::stop_token stop,const OutfitGet& get,const HttpTransport& post,const OutfitGet& remove) {
    if(!parse_uuid(outfit) || item==Uuid{} || stop.stop_requested())return false;
    const std::wstring folder(outfit.begin(),outfit.end());
    auto fetch=url(endpoint,L"/category/"+folder+L"/children",L"depth=0");if(!fetch)return false;
    auto response=get(*fetch,stop,std::chrono::seconds(15));if(response.error!=HttpError::none)return false;
    auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
    auto* root=parsed?std::get_if<Value::Object>(&parsed->data):nullptr;
    auto* embedded_value=root?field(*root,"_embedded"):nullptr;auto* embedded=embedded_value?std::get_if<Value::Object>(&embedded_value->data):nullptr;
    auto* links_value=embedded?field(*embedded,"links"):nullptr;auto* links=links_value?std::get_if<Value::Object>(&links_value->data):nullptr;
    if(!root || parse_uuid(string(field(*root,"category_id")))!=parse_uuid(outfit) || !links)return false;
    struct Link {Uuid id{};std::string name,description,inventory_type;};std::vector<Link> found;
    for(const auto& [key,value]:*links) {
        const auto* entry=std::get_if<Value::Object>(&value.data);const auto link=parse_uuid(key);if(!entry || !link)continue;
        auto target=parse_uuid(string(field(*entry,"linked_id")));if(!target)target=parse_uuid(string(field(*entry,"asset_id")));
        if(target!=std::optional<Uuid>{item})continue;
        Link record{*link,string(field(*entry,"name")),string(field(*entry,"desc")),"18"};
        if(const auto* type=field(*entry,"inv_type")) {if(const auto* number=std::get_if<std::int64_t>(&type->data))record.inventory_type=std::to_string(*number);}
        found.push_back(std::move(record));
    }
    if(found.empty())return false;
    // A new link like the first, then every old one removed.
    const auto& first=found.front();
    Uuid transaction{};if(BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return false;
    const auto tid=inventory_uuid(transaction);
    auto target=url(endpoint,L"/category/"+folder,L"tid="+std::wstring(tid.begin(),tid.end()));if(!target)return false;
    const auto body="<llsd><map><key>links</key><array><map><key>linked_id</key><uuid>"+inventory_uuid(item)+"</uuid><key>type</key><integer>24</integer><key>inv_type</key><integer>"+
        first.inventory_type+"</integer><key>name</key><string>"+escape(first.name)+"</string><key>desc</key><string>"+escape(first.description)+"</string></map></array></map></llsd>";
    if(post(*target,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(15)).error!=HttpError::none)return false;
    for(const auto& link:found) {
        const auto id=inventory_uuid(link.id);auto old=url(endpoint,L"/item/"+std::wstring(id.begin(),id.end()));
        if(!old || remove(*old,stop,std::chrono::seconds(15)).error!=HttpError::none)return false;
    }
    return true;
}
bool sync_outfit_reorder(const HttpsUrl& endpoint,const HttpsUrl& appearance,std::string_view outfit,const std::vector<std::string>& outer_to_inner,const std::vector<std::string>& all_clothing,std::stop_token stop,
                         const OutfitGet& get,const HttpTransport& patch,const HttpTransport& post) {
    if(!parse_uuid(outfit) || outer_to_inner.size()>60 || all_clothing.size()>60 || stop.stop_requested())return false;
    std::set<std::string> selected;for(const auto& id:outer_to_inner)if(!parse_uuid(id) || !selected.insert(id).second)return false;
    std::set<std::string> expected;for(const auto& id:all_clothing)if(!parse_uuid(id) || !expected.insert(id).second)return false;
    if(selected.empty())return true;if(!std::includes(expected.begin(),expected.end(),selected.begin(),selected.end()))return false;
    const std::wstring folder(outfit.begin(),outfit.end());auto fetch=url(endpoint,L"/category/"+folder+L"/children",L"depth=0");if(!fetch)return false;
    auto response=get(*fetch,stop,std::chrono::seconds(15));if(response.error!=HttpError::none)return false;
    auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
    auto* root=parsed?std::get_if<Value::Object>(&parsed->data):nullptr;auto* version_value=root?field(*root,"version"):nullptr;auto* version=version_value?std::get_if<std::int64_t>(&version_value->data):nullptr;
    auto* embedded_value=root?field(*root,"_embedded"):nullptr;auto* embedded=embedded_value?std::get_if<Value::Object>(&embedded_value->data):nullptr;
    auto* links_value=embedded?field(*embedded,"links"):nullptr;auto* links=links_value?std::get_if<Value::Object>(&links_value->data):nullptr;
    if(!root || parse_uuid(string(field(*root,"category_id")))!=parse_uuid(outfit) || !version || *version<0 || !links)return false;
    struct Link {std::string id,target,description;unsigned order;};std::map<unsigned,std::vector<Link>> groups;std::set<std::string> found,found_clothing;
    for(const auto& [key,value]:*links) {
        auto* entry=std::get_if<Value::Object>(&value.data);if(!entry || !parse_uuid(key) || parse_uuid(string(field(*entry,"item_id")))!=parse_uuid(key) || parse_uuid(string(field(*entry,"parent_id")))!=parse_uuid(outfit))return false;
        auto target=string(field(*entry,"linked_id"));if(!parse_uuid(target))target=string(field(*entry,"asset_id"));if(!parse_uuid(target))return false;
        auto desc=string(field(*entry,"desc"));if(desc.empty() || desc[0]!='@'){if(selected.contains(target))return false;continue;}
        if(desc.size()<2 || desc.size()>5 || !std::all_of(desc.begin()+1,desc.end(),[](unsigned char c){return c>='0' && c<='9';}))return false;
        const auto number=unsigned(std::stoul(desc.substr(1)));
        unsigned type=number/100,order=number%100;if(type<4 || type>16){if(selected.contains(target))return false;continue;}
        groups[type].push_back({key,target,desc,order});if(!found_clothing.insert(target).second)return false;if(selected.contains(target) && !found.insert(target).second)return false;
    }
    if(found!=selected || found_clothing!=expected)return false;
    std::vector<std::pair<std::string,std::string>> updates;
    for(auto& [type,group]:groups) {
        if(group.size()>60)return false;
        std::sort(group.begin(),group.end(),[](const auto& a,const auto& b){return a.order!=b.order?a.order<b.order:a.id<b.id;});
        for(std::size_t i=1;i<group.size();++i)if(group[i-1].order==group[i].order)return false;
        std::vector<Link> desired;for(auto it=outer_to_inner.rbegin();it!=outer_to_inner.rend();++it)for(const auto& link:group)if(link.target==*it)desired.push_back(link);
        std::size_t index=0;for(auto& link:group)if(selected.contains(link.target))link=desired[index++];
        for(std::size_t i=0;i<group.size();++i){const auto desc="@"+std::to_string(type*100+i);if(group[i].description!=desc)updates.emplace_back(group[i].id,desc);}
    }
    if(updates.empty())return true;
    bool changed=false;
    for(const auto& [id,desc]:updates){auto destination=url(endpoint,L"/item/"+std::wstring(id.begin(),id.end()));
        const auto body="<llsd><map><key>desc</key><string>"+desc+"</string></map></llsd>";
        if(!destination || patch(*destination,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(15)).error!=HttpError::none) {
            if(changed && !stop.stop_requested())update_outfit_appearance(endpoint,appearance,outfit,stop,get,post);return false;
        }
        changed=true;
    }
    return update_outfit_appearance(endpoint,appearance,outfit,stop,get,post);
}
bool sync_outfit_clothing(const HttpsUrl& endpoint,const HttpsUrl& appearance,std::string_view outfit,const AttachmentAction& action,std::stop_token stop,
                          const OutfitGet& get,const HttpTransport& post,const OutfitGet& remove) {
    if (action.item.inventory_type!=18 || (action.item.flags & 255)<4 || (action.item.flags & 255)>16) return false;
    if (!sync_outfit_attachment(endpoint,outfit,action,stop,get,post,remove)) return false;
    return update_outfit_appearance(endpoint,appearance,outfit,stop,get,post);
}
bool sync_outfit_bodypart(const HttpsUrl& endpoint,const HttpsUrl& appearance,std::string_view outfit,const AttachmentAction& action,std::int64_t version,const std::vector<std::string>& replaced,std::stop_token stop,
                          const OutfitGet& get,const HttpTransport& post,const OutfitGet& remove) {
    if (!action.attach || action.item.inventory_type!=18 || (action.item.flags & 255)>3 || action.item.id==Uuid{} || action.item.owner==Uuid{} || !parse_uuid(outfit) || version<0) return false;
    const std::wstring folder(outfit.begin(),outfit.end()); auto fetch=url(endpoint,L"/category/"+folder+L"/children",L"depth=0");
    if (!fetch) return false; auto response=get(*fetch,stop,std::chrono::seconds(15)); if (response.error!=HttpError::none) return false;
    auto parsed=parse_inventory_llsd({reinterpret_cast<const char*>(response.body.data()),response.body.size()});
    auto* root=parsed?std::get_if<Value::Object>(&parsed->data):nullptr; auto* v=root?field(*root,"version"):nullptr;auto* revision=v?std::get_if<std::int64_t>(&v->data):nullptr;
    auto* embedded_value=root?field(*root,"_embedded"):nullptr;auto* embedded=embedded_value?std::get_if<Value::Object>(&embedded_value->data):nullptr;
    auto* links_value=embedded?field(*embedded,"links"):nullptr;auto* links=links_value?std::get_if<Value::Object>(&links_value->data):nullptr;
    if (!root || parse_uuid(string(field(*root,"category_id")))!=parse_uuid(outfit) || !revision || *revision!=version || !links) return false;
    const auto* owner=field(*root,"agent_id"); if (owner && parse_uuid(string(owner))!=std::optional<Uuid>{action.item.owner}) return false;
    std::set<Uuid> old; for (const auto& id:replaced) {auto value=parse_uuid(id);if (!value || *value==action.item.id) return false;old.insert(*value);}
    std::set<Uuid> found;std::vector<Uuid> remove_links;bool present=false;
    for (const auto& [key,value]:*links) {
        auto link=parse_uuid(key);auto* entry=std::get_if<Value::Object>(&value.data);
        if (!link || !entry || parse_uuid(string(field(*entry,"item_id")))!=link || parse_uuid(string(field(*entry,"parent_id")))!=parse_uuid(outfit)) return false;
        auto target=parse_uuid(string(field(*entry,"linked_id")));if(!target)target=parse_uuid(string(field(*entry,"asset_id")));if(!target)return false;
        if (*target==action.item.id) present=true;
        if (old.contains(*target)) {found.insert(*target);remove_links.push_back(*link);}
    }
    if (found!=old) return false;
    if (!present) {
        Uuid transaction{};if(BCryptGenRandom(nullptr,transaction.data(),ULONG(transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return false;
        const auto tid=inventory_uuid(transaction);auto destination=url(endpoint,L"/category/"+folder,L"tid="+std::wstring(tid.begin(),tid.end()));if(!destination)return false;
        const auto body="<llsd><map><key>links</key><array><map><key>linked_id</key><uuid>"+inventory_uuid(action.item.id)+"</uuid><key>type</key><integer>24</integer><key>inv_type</key><integer>18</integer><key>name</key><string>"+escape(action.item.name)+"</string><key>desc</key><string></string></map></array></map></llsd>";
        if (post(*destination,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(15)).error!=HttpError::none) return false;
    }
    for (const auto& link:remove_links) {auto id=inventory_uuid(link);auto destination=url(endpoint,L"/item/"+std::wstring(id.begin(),id.end()));if (!destination || remove(*destination,stop,std::chrono::seconds(15)).error!=HttpError::none) return false;}
    return update_outfit_appearance(endpoint,appearance,outfit,stop,get,post);
}


}
