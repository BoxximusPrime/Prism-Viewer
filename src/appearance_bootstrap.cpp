#include "appearance_bootstrap.h"
#include "session_xml.h"
#include <algorithm>
#include <limits>
#include <set>

namespace prism::session {
namespace {
using Object=Value::Object;
const Value* field(const Object& object,std::string_view name) {
    const auto it=object.find(name); return it==object.end()?nullptr:&it->second;
}
const Object* object(const Value* value) { return value?std::get_if<Object>(&value->data):nullptr; }
const Value::Array* array(const Value* value) { return value?std::get_if<Value::Array>(&value->data):nullptr; }
std::optional<Uuid> uuid(const Value* value) {
    const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
    return text?parse_uuid(*text):std::nullopt;
}
std::optional<std::int64_t> integer(const Value* value) {
    if (value) if (const auto* number=std::get_if<std::int64_t>(&value->data)) return *number;
    return {};
}
std::string text(const Uuid& id) {
    constexpr char hex[]="0123456789abcdef"; std::string value; value.reserve(36);
    for (unsigned i=0;i<16;++i) {
        if (i==4 || i==6 || i==8 || i==10) value+='-';
        value+=hex[id[i]>>4]; value+=hex[id[i]&15];
    }
    return value;
}
bool nonzero(const Uuid& id) { return std::any_of(id.begin(),id.end(),[](auto x){return x!=0;}); }
std::string request(const Uuid& agent,const Uuid& folder,bool categories,bool items=false) {
    return "<llsd><map><key>folders</key><array><map><key>folder_id</key><uuid>"+text(folder)+
        "</uuid><key>owner_id</key><uuid>"+text(agent)+
        "</uuid><key>sort_order</key><integer>0</integer><key>fetch_folders</key><boolean>"+
        (categories?"true":"false")+"</boolean><key>fetch_items</key><boolean>"+(items?"true":"false")+"</boolean></map></array></map></llsd>";
}
const Object* folder(const Value& value,const Uuid& agent,const Uuid& id) {
    const auto* root=object(&value); if (!root) return nullptr;
    const auto* folders=array(field(*root,"folders")); if (!folders || folders->size()!=1) return nullptr;
    const auto* result=object(&folders->front());
    if (!result || uuid(field(*result,"folder_id"))!=id || uuid(field(*result,"owner_id"))!=agent) return nullptr;
    if (const auto* bad=array(field(*root,"bad_folders")); bad && !bad->empty()) return nullptr;
    return result;
}
bool type(const Value* value,std::string_view name,std::int64_t number) {
    const auto* s=value ? std::get_if<std::string>(&value->data) : nullptr;
    return (s && *s==name) || integer(value)==number;
}
// What the outfit's links point at (clothing, body parts and gestures as well as objects). A link with no target is a
// broken one and is left out.
std::optional<std::set<Uuid>> attachment_links(const Object& outfit,const Uuid& cof) {
    const auto* items=array(field(outfit,"items"));if (!items || items->size()>8192) return {};
    std::set<Uuid> result;
    for (const auto& value:*items) {
        const auto* item=object(&value);if (!item) continue;
        // Descendents2 includes link targets from other folders in the same array.
        if (uuid(field(*item,"parent_id"))!=cof || !type(field(*item,"type"),"link",24)) continue;
        auto target=uuid(field(*item,"linked_id"));if (!target) target=uuid(field(*item,"asset_id"));
        if (target && nonzero(*target)) result.insert(*target);
    }
    return result;
}
std::optional<std::uint32_t> mask(const Value* value) {
    if (const auto n=integer(value)) {
        if (*n<INT32_MIN || *n>UINT32_MAX) return {};
        return std::uint32_t(*n);
    }
    const auto* s=value ? std::get_if<std::string>(&value->data) : nullptr;
    const auto bytes=s ? decode_base64(*s,4) : std::nullopt;
    if (!bytes || bytes->size()!=4) return {};
    std::uint32_t n=0;for (const auto b:*bytes) n=(n<<8)|b;return n;
}
std::optional<AttachmentItem> attachment(const Value& value,const Uuid& agent) {
    const auto* item=object(&value);if (!item || !type(field(*item,"type"),"object",6)) return {};
    const auto id=uuid(field(*item,"item_id"));const auto* permissions=object(field(*item,"permissions"));
    if (!id || !nonzero(*id) || !permissions || uuid(field(*permissions,"owner_id"))!=agent) return {};
    const auto flags=mask(field(*item,"flags")),group=mask(field(*permissions,"group_mask")),everyone=mask(field(*permissions,"everyone_mask")),next=mask(field(*permissions,"next_owner_mask"));
    if (!flags || !group || !everyone || !next) return {};
    AttachmentItem out{*id,agent,*flags,*group,*everyone,*next};
    // Older inventory can label an object as a texture or omit inv_type.
    // The validated asset type is authoritative; preserve the attachment subtype.
    out.inventory_type=type(field(*item,"inv_type"),"attach",17)?17:6;
    for (const auto [key,dest]:{std::pair{"name",&out.name},std::pair{"desc",&out.description}}) {
        const auto* f=field(*item,key);const auto* s=f ? std::get_if<std::string>(&f->data) : nullptr;
        if (!s || s->size()>254 || s->find('\0')!=s->npos) return {};
        *dest=*s;
    }
    return out;
}
}
AppearanceBootstrapResult bootstrap_appearance(const Uuid& agent,const Uuid& root,
    const AppearanceCapabilities& capabilities,std::stop_token stop,const HttpTransport& transport,
    const std::function<void(std::vector<AttachmentItem>)>& attachments) {
    AppearanceBootstrapResult result;
    if (!capabilities.inventory || !capabilities.update || !nonzero(agent) || !nonzero(root)) return result;
    // `listing` marks the attachment list's own requests: they leave the bake's outcome (error, status, failure) as it is.
    const auto post=[&](const HttpsUrl& url,const std::string& body,HttpContent content=HttpContent::inventory,bool listing=false)->std::optional<Value> {
        if (stop.stop_requested()) { result.stage=AppearanceStage::cancelled; result.error=HttpError::cancelled; return {}; }
        auto response=transport(url,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},content,stop,std::chrono::seconds(15));
        if (listing) { result.attachment_error=response.error; result.attachment_http=response.status; }
        else {
            result.error=response.error; result.status=response.status;
            result.failure=response.error==HttpError::none?AppearanceFailure::response:AppearanceFailure::transport;
        }
        if (stop.stop_requested()) { result.stage=AppearanceStage::cancelled; result.error=HttpError::cancelled; return {}; }
        if (response.error!=HttpError::none) return {};
        const std::string_view xml{reinterpret_cast<const char*>(response.body.data()),response.body.size()};
        // Root folders can exceed ordinary capability-message limits even with no items requested.
        return content==HttpContent::inventory ? parse_inventory_llsd(xml) : parse_llsd(xml);
    };
    result.stage=AppearanceStage::root;
    auto root_response=post(*capabilities.inventory,request(agent,root,true)); if (!root_response) return result;
    const auto* root_folder=folder(*root_response,agent,root);
    const auto* categories=root_folder?array(field(*root_folder,"categories")):nullptr;
    std::optional<Uuid> cof;
    if (categories && categories->size()<=4096) for (const auto& value:*categories) {
        const auto* entry=object(&value); if (!entry) return result;
        auto type=integer(field(*entry,"type_default")); if (!type) type=integer(field(*entry,"type"));
        if (type!=46) continue;
        const auto id=uuid(field(*entry,"category_id")); const auto parent=uuid(field(*entry,"parent_id"));
        if (!id || !nonzero(*id) || parent!=root || cof) return result;
        cof=id;
    }
    if (!cof) return result;
    result.stage=AppearanceStage::outfit;
    const bool restore=bool(attachments);
    auto cof_response=post(*capabilities.inventory,request(agent,*cof,!restore,restore)); if (!cof_response) return result;
    const auto* outfit=folder(*cof_response,agent,*cof);
    const auto version=outfit?integer(field(*outfit,"version")):std::nullopt;
    if (!version || *version<0 || *version>std::numeric_limits<std::int32_t>::max()) return result;
    // The bake first, as the reference viewer asks (LLAppearanceMgr::updateAppearanceFromCOF): the avatar's look does not
    // wait for the attachment list, and the list does not wait for the bake's answer.
    result.stage=AppearanceStage::bake;
    if (auto bake_response=post(*capabilities.update,"<llsd><map><key>cof_version</key><integer>"+std::to_string(*version)+"</integer></map></llsd>",HttpContent::llsd)) {
        const auto* bake=object(&*bake_response); const auto* success=bake?field(*bake,"success"):nullptr;
        const auto* accepted=success?std::get_if<bool>(&success->data):nullptr;
        if (accepted && *accepted) { result.stage=AppearanceStage::accepted; result.failure=AppearanceFailure::none; }
    }
    if (!restore || stop.stop_requested()) return result;
    result.attachment_status=2;
    std::vector<AttachmentItem> items;
    const auto collect=[&]() {
        const auto fail=[&](int line) {result.attachment_site=unsigned(line);return false;};
        const auto links=attachment_links(*outfit,*cof);if (!links) return fail(__LINE__);
        std::vector<Uuid> ids;std::set<Uuid> seen;std::map<Uuid,AttachmentItem> resolved;
        // One link the list cannot use (duplicated, an object that is not the agent's, past the 64 kept) is left out
        // and counted; the others are still restored. Before, any one of them emptied the whole list.
        const auto resolve=[&](const Value& value) {
            const auto* record=object(&value);const auto id=record ? uuid(field(*record,"item_id")) : std::nullopt;
            if (!id || !links->contains(*id) || !seen.insert(*id).second) return;
            if (!type(field(*record,"type"),"object",6)) return; // clothing, body parts, gestures, a link to a link
            auto item=attachment(value,agent);
            if (!item || resolved.size()>=64) {++result.attachment_skipped;return;}
            if(!type(field(*record,"inv_type"),"object",6) && !type(field(*record,"inv_type"),"attach",17))
                ++result.attachment_normalized_types;
            resolved.emplace(*id,std::move(*item));
        };
        for (const auto& value:*array(field(*outfit,"items"))) resolve(value);
        for (const auto& id:*links) if (!seen.contains(id)) ids.push_back(id);
        // Targets the folder's listing left out are asked for by id; one the service does not return (a broken link,
        // another owner's item) is left out.
        if (capabilities.items) for (std::size_t offset=0;offset<ids.size();offset+=16) {
            const auto end=std::min(ids.size(),offset+16);
            std::string body="<llsd><map><key>agent_id</key><uuid>"+text(agent)+"</uuid><key>items</key><array>";
            for (auto i=offset;i<end;++i) body+="<map><key>owner_id</key><uuid>"+text(agent)+"</uuid><key>item_id</key><uuid>"+text(ids[i])+"</uuid></map>";
            auto response=post(*capabilities.items,body+"</array></map></llsd>",HttpContent::inventory,true);const auto* map=response ? object(&*response) : nullptr;
            const auto* values=map ? array(field(*map,"items")) : nullptr;
            if (!values) return fail(__LINE__);
            for (const auto& value:*values) resolve(value);
        }
        // A changed outfit must never publish a stale restore list. Only the folder's version is read again: any change
        // moves it, and the short reply is not the second whole listing that a busy simulator can stall on.
        auto current=post(*capabilities.inventory,request(agent,*cof,true,false),HttpContent::inventory,true);
        const auto* checked=current ? folder(*current,agent,*cof) : nullptr;
        if (!checked) return fail(__LINE__);
        if (integer(field(*checked,"version"))!=version) return fail(__LINE__);
        for (auto& [id,item]:resolved) items.push_back(std::move(item));
        return true;
    };
    if (collect() && !stop.stop_requested()) {
        result.attachment_status=1;result.attachment_count=unsigned(items.size());
        attachments(std::move(items));
    }
    return result;
}
}
