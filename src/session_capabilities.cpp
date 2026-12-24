#include "session_capabilities.h"
#include "session_xml.h"
#include <windows.h>
#include <winhttp.h>
#include <algorithm>
#include <condition_variable>
#include <mutex>

namespace prism::session {
namespace {
using namespace std::chrono_literals;
struct Wipe {
    std::string& value;
    ~Wipe() { if (!value.empty()) SecureZeroMemory(value.data(),value.size()); }
};
std::span<const std::uint8_t> bytes(std::string_view text) { return {reinterpret_cast<const std::uint8_t*>(text.data()),text.size()}; }
std::string_view body(const HttpResult& result) { return {reinterpret_cast<const char*>(result.body.data()),result.body.size()}; }
const Value* field(const Value::Object& object, std::string_view key)
{
    const auto it = object.find(key); return it == object.end() ? nullptr : &it->second;
}
const Value* block_field(const Value& body,std::string_view block,std::string_view key)
{
    const auto* map=std::get_if<Value::Object>(&body.data);
    const auto* value=map ? field(*map,block) : nullptr;
    const auto* array=value ? std::get_if<Value::Array>(&value->data) : nullptr;
    const auto* item=array && array->size()==1 ? std::get_if<Value::Object>(&array->front().data) : nullptr;
    return item ? field(*item,key) : nullptr;
}
bool same_ack(const Value& a,const Value& b)
{
    if (const auto* number=std::get_if<std::int64_t>(&a.data)) {
        const auto* other=std::get_if<std::int64_t>(&b.data); return other && *number==*other;
    }
    const auto* text=std::get_if<std::string>(&a.data);
    const auto* other=std::get_if<std::string>(&b.data); return text && other && *text==*other;
}
bool wait(std::stop_token stop, std::chrono::milliseconds duration)
{
    std::mutex mutex; std::condition_variable_any changed; std::unique_lock lock(mutex);
    changed.wait_for(lock,stop,duration,[] { return false; });
    return !stop.stop_requested();
}
}
// A U32 in event queue LLSD is a big-endian binary; an integer is taken too.
static std::optional<std::uint32_t> llsd_u32(const Value* value)
{
    if (!value) return {};
    if (const auto* number=std::get_if<std::int64_t>(&value->data)) return std::uint32_t(*number);
    if (const auto* encoded=std::get_if<std::string>(&value->data))
        if (const auto bytes=decode_base64(*encoded,8);bytes && bytes->size()==4)
            return std::uint32_t((*bytes)[0])<<24|std::uint32_t((*bytes)[1])<<16|std::uint32_t((*bytes)[2])<<8|(*bytes)[3];
    return {};
}
static std::shared_ptr<const ParcelDetails> read_parcel_details(const Value& body,const ParcelMusicUpdate& update)
{
    auto parcel=std::make_shared<ParcelDetails>();
    auto& d=*parcel;
    const auto integer=[&](std::string_view block,std::string_view key,auto& out) {
        if (const auto* value=block_field(body,block,key)) if (const auto* n=std::get_if<std::int64_t>(&value->data)) out=std::remove_reference_t<decltype(out)>(*n);
    };
    const auto real=[&](std::string_view key,float& out) {
        if (const auto* value=block_field(body,"ParcelData",key)) {
            if (const auto* n=std::get_if<double>(&value->data)) out=float(*n);
            else if (const auto* i=std::get_if<std::int64_t>(&value->data)) out=float(*i);
        }
    };
    const auto boolean=[&](std::string_view block,std::string_view key,bool& out) {
        if (const auto* value=block_field(body,block,key)) {
            if (const auto* b=std::get_if<bool>(&value->data)) out=*b;
            else if (const auto* i=std::get_if<std::int64_t>(&value->data)) out=*i!=0;
        }
    };
    const auto text=[&](std::string_view block,std::string_view key,std::string& out) {
        if (const auto* value=block_field(body,block,key)) if (const auto* s=std::get_if<std::string>(&value->data)) out=*s;
    };
    const auto uuid=[&](std::string_view key,Uuid& out) {
        if (const auto* value=block_field(body,"ParcelData",key)) if (const auto* s=std::get_if<std::string>(&value->data)) if (auto id=parse_uuid(*s)) out=*id;
    };
    d.local_id=update.parcel_id; d.flags=update.flags.value_or(0); d.name=update.name; d.see_avatars=update.see_avatars;
    integer("ParcelData","ClaimDate",d.claim_date); integer("ParcelData","Area",d.area); integer("ParcelData","Status",d.status);
    integer("ParcelData","SimWideMaxPrims",d.sim_max); integer("ParcelData","SimWideTotalPrims",d.sim_total);
    integer("ParcelData","MaxPrims",d.max_prims); integer("ParcelData","TotalPrims",d.total_prims); integer("ParcelData","OwnerPrims",d.owner_prims);
    integer("ParcelData","GroupPrims",d.group_prims); integer("ParcelData","OtherPrims",d.other_prims); integer("ParcelData","SelectedPrims",d.selected_prims);
    integer("ParcelData","OtherCleanTime",d.clean_time); integer("ParcelData","SalePrice",d.sale_price); integer("ParcelData","PassPrice",d.pass_price);
    integer("ParcelData","Category",d.category); integer("ParcelData","LandingType",d.landing);
    integer("MediaData","MediaWidth",d.media_width); integer("MediaData","MediaHeight",d.media_height);
    integer("ParcelEnvironmentBlock","ParcelEnvironmentVersion",d.environment_version);
    real("ParcelPrimBonus",d.bonus); real("PassHours",d.pass_hours);
    boolean("ParcelData","IsGroupOwned",d.group_owned); boolean("ParcelData","AnyAVSounds",d.any_sounds); boolean("ParcelData","GroupAVSounds",d.group_sounds);
    boolean("ParcelData","RegionPushOverride",d.region_push); boolean("ParcelData","RegionDenyAnonymous",d.region_deny_anonymous);
    boolean("AgeVerificationBlock","RegionDenyAgeUnverified",d.region_deny_age); boolean("MediaData","MediaLoop",d.media_loop);
    boolean("ParcelEnvironmentBlock","RegionAllowEnvironmentOverride",d.region_environment_override);
    if (const auto* value=block_field(body,"ParcelData","MediaAutoScale")) {
        if (const auto* i=std::get_if<std::int64_t>(&value->data)) d.media_scale=*i!=0; else if (const auto* b=std::get_if<bool>(&value->data)) d.media_scale=*b;
    }
    if (const auto extended=llsd_u32(block_field(body,"ParcelExtendedFlags","Flags"))) d.obscure_moap=*extended!=0;
    uuid("OwnerID",d.owner); uuid("GroupID",d.group); uuid("AuthBuyerID",d.buyer); uuid("SnapshotID",d.snapshot); uuid("MediaID",d.media_texture);
    text("ParcelData","Desc",d.description); text("ParcelData","MusicURL",d.music); text("ParcelData","MediaURL",d.media_url);
    text("MediaData","MediaType",d.media_type); text("MediaData","MediaDesc",d.media_description);
    for (const auto& [key,out]:{std::pair{"UserLocation",&d.landing_point},std::pair{"UserLookAt",&d.landing_look}})
        if (const auto* value=block_field(body,"ParcelData",key))
            if (const auto* array=std::get_if<Value::Array>(&value->data); array && array->size()==3)
                for (std::size_t i=0;i<3;++i) if (const auto* n=std::get_if<double>(&(*array)[i].data)) (*out)[i]=float(*n);
    boolean("MediaData","ObscureMedia",d.obscure_media); boolean("MediaData","ObscureMusic",d.obscure_music);
    boolean("RegionAllowAccessBlock","RegionAllowAccessOverride",d.region_access_override);
    return parcel;
}
std::vector<std::uint8_t> area_bitmap(const LandArea& area)
{
    std::vector<std::uint8_t> bits(512,0);
    const auto cell=[](float metres){return std::clamp(int(metres/4.f+.5f),0,64);};
    for (int y=cell(area.south);y<cell(area.north);++y) for (int x=cell(area.west);x<cell(area.east);++x) bits[std::size_t(y*64+x)/8]|=std::uint8_t(1u<<(x%8));
    return bits;
}
LandArea bitmap_area(const std::vector<std::uint8_t>& bits)
{
    int west=64,south=64,east=0,north=0;
    for (int y=0;y<64;++y) for (int x=0;x<64;++x) {
        const auto bit=std::size_t(y*64+x);
        if (bit/8>=bits.size() || !(bits[bit/8]>>(bit%8)&1)) continue;
        west=(std::min)(west,x);south=(std::min)(south,y);east=(std::max)(east,x+1);north=(std::max)(north,y+1);
    }
    if (east<=west) return {};
    return {west*4.f,south*4.f,east*4.f,north*4.f};
}
std::optional<ParcelSelection> read_parcel_selection(const Value& body,std::int32_t wanted)
{
    const auto number=[&](std::string_view key)->std::optional<std::int64_t> {
        const auto* value=block_field(body,"ParcelData",key);const auto* n=value ? std::get_if<std::int64_t>(&value->data) : nullptr;
        return n ? std::optional(*n) : std::nullopt;
    };
    const auto sequence=number("SequenceID"),result=number("RequestResult"),local=number("LocalID");
    if (!sequence || *sequence!=wanted || !result || (*result!=0 && *result!=1) || !local || *local<0 || *local>INT32_MAX) return {};
    ParcelMusicUpdate update{std::int32_t(*local),0,{}};
    if (const auto* name=block_field(body,"ParcelData","Name")) if (const auto* text=std::get_if<std::string>(&name->data)) update.name=*text;
    if (const auto* see=block_field(body,"ParcelData","SeeAVs")) if (const auto* value=std::get_if<bool>(&see->data)) update.see_avatars=*value;
    update.flags=llsd_u32(block_field(body,"ParcelData","ParcelFlags"));
    ParcelSelection selection; selection.parcel=read_parcel_details(body,update);
    selection.multiple=*result==1;
    if (const auto* snap=block_field(body,"ParcelData","SnapSelection")) if (const auto* value=std::get_if<bool>(&snap->data)) selection.whole=*value;
    if (const auto* bitmap=block_field(body,"ParcelData","Bitmap"))
        if (const auto* encoded=std::get_if<std::string>(&bitmap->data))
            if (auto bytes=decode_base64(*encoded,2048)) selection.bitmap=std::move(*bytes);
    return selection;
}
std::optional<BanLines> read_ban_lines(const Value& body)
{
    const auto* value=block_field(body,"ParcelData","SequenceID");const auto* sequence=value ? std::get_if<std::int64_t>(&value->data) : nullptr;
    // COLLISION_NOT_IN_GROUP, COLLISION_BANNED and COLLISION_NOT_ON_LIST in the reference viewer's llparcel.h.
    if (!sequence || (*sequence!=-20000 && *sequence!=-30000 && *sequence!=-40000)) return {};
    BanLines lines; lines.banned=*sequence==-30000;
    lines.pass=!lines.banned && *sequence==-40000 && (llsd_u32(block_field(body,"ParcelData","ParcelFlags")).value_or(0) & parcel_pass_list);
    if (const auto* bitmap=block_field(body,"ParcelData","Bitmap"))
        if (const auto* encoded=std::get_if<std::string>(&bitmap->data))
            if (auto bytes=decode_base64(*encoded,2048)) lines.bitmap=std::move(*bytes);
    if (lines.bitmap.size()!=512) return {};
    lines.seen=std::chrono::steady_clock::now();
    return lines;
}
std::optional<std::vector<ParcelObjectOwner>> read_parcel_object_owners(const Value& body)
{
    const auto* map=std::get_if<Value::Object>(&body.data);
    const auto* data=map ? field(*map,"Data") : nullptr;
    const auto* rows=data ? std::get_if<Value::Array>(&data->data) : nullptr;
    if (!rows) return {};
    const auto* extended_value=field(*map,"DataExtended");
    const auto* extended=extended_value ? std::get_if<Value::Array>(&extended_value->data) : nullptr;
    std::vector<ParcelObjectOwner> owners;
    for (std::size_t i=0;i<rows->size() && owners.size()<4096;++i) {
        const auto* row=std::get_if<Value::Object>(&(*rows)[i].data); if (!row) continue;
        ParcelObjectOwner owner;
        if (const auto* id=field(*row,"OwnerID")) if (const auto* s=std::get_if<std::string>(&id->data)) if (auto parsed=parse_uuid(*s)) owner.owner=*parsed;
        if (owner.owner==Uuid{}) continue;
        if (const auto* v=field(*row,"IsGroupOwned")) if (const auto* b=std::get_if<bool>(&v->data)) owner.group=*b;
        if (const auto* v=field(*row,"OnlineStatus")) if (const auto* b=std::get_if<bool>(&v->data)) owner.online=*b;
        if (const auto* v=field(*row,"Count")) if (const auto* n=std::get_if<std::int64_t>(&v->data)) owner.count=std::int32_t(*n);
        if (extended && i<extended->size()) if (const auto* e=std::get_if<Value::Object>(&(*extended)[i].data))
            if (const auto time=llsd_u32(field(*e,"TimeStamp"))) owner.time=*time;
        owners.push_back(owner);
    }
    return owners;
}
std::optional<ParcelMusicUpdate> read_parcel_music(const Value& body)
{
    const auto number=[&](std::string_view key) {
        const auto* value=block_field(body,"ParcelData",key);
        return value ? std::get_if<std::int64_t>(&value->data) : nullptr;
    };
    const auto* result=number("RequestResult");
    const auto* sequence=number("SequenceID");
    const auto* parcel=number("LocalID");
    const auto* value=block_field(body,"ParcelData","MusicURL");
    const auto* url=value ? std::get_if<std::string>(&value->data) : nullptr;
    // Negative sequence IDs are replies for land selection, hover, or collision.
    if (!result || *result!=0 || !sequence || *sequence<0 || *sequence>INT32_MAX ||
        !parcel || *parcel<0 || *parcel>INT32_MAX || !url) return {};
    ParcelMusicUpdate update{std::int32_t(*parcel),std::int32_t(*sequence),{}};
    if (const auto* name=block_field(body,"ParcelData","Name"))
        if (const auto* text=std::get_if<std::string>(&name->data)) update.name=*text;
    if (const auto* see=block_field(body,"ParcelData","SeeAVs"))
        if (const auto* value=std::get_if<bool>(&see->data)) update.see_avatars=*value;
    // A 32-bit field in event queue LLSD is a big-endian binary; an integer is taken too.
    if (const auto* flags=block_field(body,"ParcelData","ParcelFlags")) {
        if (const auto* number=std::get_if<std::int64_t>(&flags->data)) update.flags=std::uint32_t(*number);
        else if (const auto* encoded=std::get_if<std::string>(&flags->data))
            if (const auto bytes=decode_base64(*encoded,8);bytes && bytes->size()==4)
                update.flags=std::uint32_t((*bytes)[0])<<24|std::uint32_t((*bytes)[1])<<16|std::uint32_t((*bytes)[2])<<8|(*bytes)[3];
    }
    update.details=read_parcel_details(body,update);
    const auto first=url->find_first_not_of(" \t\r\n");
    if (first==url->npos || url->size()>2048) return update;
    const auto stream=std::string_view(*url).substr(first,url->find_last_not_of(" \t\r\n")-first+1);
    if ((stream.starts_with("http://") || stream.starts_with("https://")) &&
        std::all_of(stream.begin(),stream.end(),[](unsigned char c) {return c>=33 && c<127;}))
        update.url=stream;
    return update;
}
bool event_queue_idle(const HttpResult& result, std::chrono::milliseconds elapsed)
{
    if (elapsed < 20s) return false;
    return result.error == HttpError::timeout ||
        (result.error == HttpError::status && (result.status == 499 || result.status == 500 ||
         result.status == 502 || result.status == 503 || result.status == 504)) ||
        (result.error == HttpError::network && (result.native_error == ERROR_WINHTTP_TIMEOUT ||
         result.native_error == ERROR_WINHTTP_CONNECTION_ERROR || result.native_error == ERROR_WINHTTP_INVALID_SERVER_RESPONSE));
}
bool run_capabilities(HttpsUrl seed, std::stop_token stop, CapabilityProgress& progress,
                      const std::function<void()>& on_ready, const HttpTransport& transport,
                      const std::function<void(MeshEndpoint)>& on_mesh,
                      const std::function<void(MeshEndpoint)>& on_texture,
                      const std::function<void(HttpsUrl)>& on_legacy_material,
                      const std::function<bool(material::OverrideUpdate)>& on_override,
                      const std::function<void(AppearanceCapabilities)>& on_appearance,
                      const std::function<void(const Value&)>& on_teleport,
                      const std::function<void(HttpsUrl)>& on_terrain,
                      const std::function<void(InventoryCapabilities)>& on_inventory,
                      const std::function<void(HttpsUrl)>& on_avatar_names,
                      const std::function<void(HttpsUrl)>& on_avatar_profile,
                      const std::function<void(NotificationCapabilities)>& on_notifications,
                      const std::function<void(std::string_view,const Value&)>& on_notification_event,
                      const std::function<void(EnvironmentCapabilities)>& on_environment,
                      const std::function<void(ScriptCapabilities)>& on_scripts,
                      const std::function<void(HttpsUrl)>& on_remote_parcel,
                      const std::function<void(VoiceCapabilities)>& on_voice)
{
    // Requesting this capability also advertises PBR support to the simulator.
    constexpr std::string_view seed_request = "<llsd><array><string>EventQueueGet</string><string>ViewerAsset</string><string>GetMesh2</string><string>GetMesh</string><string>RenderMaterials</string><string>ModifyMaterialParams</string><string>ModifyRegion</string><string>FetchInventoryDescendents2</string><string>FetchLibDescendents2</string><string>InventoryAPIv3</string><string>LibraryAPIv3</string><string>UpdateAvatarAppearance</string><string>ObjectAnimation</string><string>FetchInventory2</string><string>GetDisplayNames</string><string>AgentProfile</string><string>NewFileAgentInventory</string><string>AgentPreferences</string><string>AcceptGroupInvite</string><string>GroupMemberData</string><string>DeclineGroupInvite</string><string>AcceptFriendship</string><string>DeclineFriendship</string><string>ExperiencePreferences</string><string>ExtEnvironment</string><string>EnvironmentSettings</string><string>UpdateScriptTask</string><string>UpdateScriptAgent</string><string>UpdateNotecardTaskInventory</string><string>UpdateNotecardAgentInventory</string><string>UpdateSettingsTaskInventory</string><string>UpdateSettingsAgentInventory</string><string>RemoteParcelRequest</string><string>ProvisionVoiceAccountRequest</string><string>VoiceSignalingRequest</string><string>ObjectMedia</string><string>ParcelPropertiesUpdate</string><string>GetExperienceInfo</string><string>FindExperienceByName</string><string>LandResources</string><string>GetObjectCost</string><string>CreateTaskInventoryItem</string><string>SimulatorFeatures</string><string>ScriptDefinitions</string><string>ChatSessionRequest</string></array></llsd>";
    auto seed_result = transport(seed,bytes(seed_request),HttpContent::llsd,stop,15s);
    progress.http_error = unsigned(seed_result.error); progress.http_status = seed_result.status;
    progress.native_error = seed_result.native_error;
    if (seed_result.error != HttpError::none) return stop.stop_requested();
    auto response = parse_llsd(body(seed_result));
    auto* object = response ? std::get_if<Value::Object>(&response->data) : nullptr;
    const auto* entry = object ? field(*object,"EventQueueGet") : nullptr;
    const auto* url_text = entry ? std::get_if<std::string>(&entry->data) : nullptr;
    auto endpoint = url_text ? parse_https_url_utf8(*url_text) : std::nullopt;
    if (!endpoint) return false;
    if (object) {
        if (on_notifications) {
            const auto endpoint=[&](std::string_view key) { const auto* value=field(*object,key); const auto* text=value?std::get_if<std::string>(&value->data):nullptr; return text?parse_https_url_utf8(*text):std::nullopt; };
            on_notifications({endpoint("AcceptGroupInvite"),endpoint("DeclineGroupInvite"),endpoint("AcceptFriendship"),endpoint("DeclineFriendship"),endpoint("ExperiencePreferences"),endpoint("GroupMemberData"),endpoint("ChatSessionRequest")});
        }
        if (on_environment) {
            const auto endpoint=[&](std::string_view name) { const auto* value=field(*object,name); const auto* text=value?std::get_if<std::string>(&value->data):nullptr; return text?parse_https_url_utf8(*text):std::nullopt; };
            on_environment({endpoint("ExtEnvironment"),endpoint("EnvironmentSettings")});
        }
        if (on_scripts) {
            const auto endpoint=[&](std::string_view name) { const auto* value=field(*object,name); const auto* text=value?std::get_if<std::string>(&value->data):nullptr; return text?parse_https_url_utf8(*text):std::nullopt; };
            on_scripts({endpoint("UpdateScriptTask"),endpoint("UpdateScriptAgent"),endpoint("UpdateNotecardTaskInventory"),endpoint("UpdateNotecardAgentInventory"),
                        endpoint("ModifyMaterialParams"),endpoint("ObjectMedia"),endpoint("ParcelPropertiesUpdate"),endpoint("GetExperienceInfo"),endpoint("FindExperienceByName"),
                        endpoint("RemoteParcelRequest"),endpoint("LandResources"),endpoint("SimulatorFeatures"),endpoint("ScriptDefinitions"),
                        endpoint("UpdateSettingsTaskInventory"),endpoint("UpdateSettingsAgentInventory"),endpoint("GetObjectCost"),endpoint("CreateTaskInventoryItem")});
        }
        if (on_avatar_profile) {
            const auto* value=field(*object,"AgentProfile"); const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
            if (text) if (auto url=parse_https_url_utf8(*text)) on_avatar_profile(std::move(*url));
        }
        if (on_voice) {
            const auto endpoint=[&](std::string_view name) { const auto* value=field(*object,name); const auto* text=value?std::get_if<std::string>(&value->data):nullptr; return text?parse_https_url_utf8(*text):std::nullopt; };
            on_voice({endpoint("ProvisionVoiceAccountRequest"),endpoint("VoiceSignalingRequest")});
        }
        if (on_remote_parcel) {
            const auto* value=field(*object,"RemoteParcelRequest"); const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
            if (text) if (auto url=parse_https_url_utf8(*text)) on_remote_parcel(std::move(*url));
        }
        if (on_avatar_names) {
            const auto* value=field(*object,"GetDisplayNames"); const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
            if (text) if (auto url=parse_https_url_utf8(*text)) on_avatar_names(std::move(*url));
        }
        if (on_inventory) {
            const auto endpoint=[&](std::string_view name) {
                const auto* value=field(*object,name); const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
                return text?parse_https_url_utf8(*text):std::nullopt;
            };
            const auto* asset_value=field(*object,"ViewerAsset");const auto* asset_text=asset_value?std::get_if<std::string>(&asset_value->data):nullptr;
            on_inventory({endpoint("FetchInventoryDescendents2"),endpoint("FetchLibDescendents2"),endpoint("InventoryAPIv3"),endpoint("LibraryAPIv3"),endpoint("NewFileAgentInventory"),asset_text?parse_mesh_capability_utf8(*asset_text):std::nullopt});
        }
        if (on_appearance) {
            const auto endpoint=[&](std::string_view name) {
                const auto* value=field(*object,name);
                const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
                return text?parse_https_url_utf8(*text):std::nullopt;
            };
            on_appearance({endpoint("FetchInventoryDescendents2"),endpoint("UpdateAvatarAppearance"),endpoint("FetchInventory2"),endpoint("AgentPreferences")});
        }
        if (on_terrain) {
            const auto* value=field(*object,"ModifyRegion");
            const auto* text=value ? std::get_if<std::string>(&value->data) : nullptr;
            auto url=text ? parse_https_url_utf8(*text) : std::nullopt;
            if (url) on_terrain(std::move(*url));
        }
        const auto* legacy=field(*object,"RenderMaterials");
        const auto* legacy_text=legacy ? std::get_if<std::string>(&legacy->data) : nullptr;
        auto legacy_url=legacy_text ? parse_https_url_utf8(*legacy_text) : std::nullopt;
        progress.legacy_material_flags=4u | (legacy ? 1u : 0u) | (legacy_url ? 2u : 0u);
        if (legacy_url && on_legacy_material) on_legacy_material(std::move(*legacy_url));
        std::optional<MeshEndpoint> chosen;
        std::uint32_t flags = 1u << 9; unsigned index = 0;
        for (const auto* name : {"ViewerAsset","GetMesh2","GetMesh"}) {
            const auto* value=field(*object,name);
            const auto* text=value?std::get_if<std::string>(&value->data):nullptr;
            if (value) flags |= 1u << (index*3);
            if (text && text->starts_with("http://")) flags |= 1u << (index*3+1);
            auto mesh=text?parse_mesh_capability_utf8(*text):std::nullopt;
            if (index==0 && mesh && on_texture) {
                // ViewerAsset supports both asset classes. GetMesh fallbacks
                // are mesh-only and must never become texture endpoints.
                auto texture=parse_mesh_capability_utf8(*text);
                if (texture) on_texture(std::move(*texture));
            }
            if (mesh) { flags |= 1u << (index*3+2); if (!chosen) chosen.emplace(std::move(*mesh)); }
            ++index;
        }
        progress.mesh_flags = flags;
        if (on_mesh && chosen) on_mesh(std::move(*chosen));
    }
    progress.ready = true;
    if (on_ready) on_ready();
    std::optional<Value> acknowledgement;
    unsigned failures = 0;
    while (!stop.stop_requested()) {
        auto request = make_event_queue_request(acknowledgement ? &*acknowledgement : nullptr,false);
        if (!request) return false;
        Wipe clear{*request};
        const auto start = std::chrono::steady_clock::now();
        ++progress.polls_started;
        auto result = transport(*endpoint,bytes(*request),HttpContent::llsd,stop,70s);
        if (stop.stop_requested()) return true;
        const auto elapsed = std::chrono::steady_clock::now()-start;
        progress.http_error = unsigned(result.error); progress.http_status = result.status;
        progress.native_error = result.native_error;
        progress.poll_ms = std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count();
        ++progress.polls_completed;
        if (event_queue_idle(result,std::chrono::duration_cast<std::chrono::milliseconds>(elapsed))) { failures = 0; continue; }
        if (result.error != HttpError::none) {
            if (++failures > 4 || !wait(stop,std::chrono::seconds(1 << (failures-1)))) return stop.stop_requested();
            continue;
        }
        auto parsed = parse_llsd(body(result));
        auto* map = parsed ? std::get_if<Value::Object>(&parsed->data) : nullptr;
        if (!map) return false;
        auto id = map->find("id"); auto events = map->find("events");
        if (id == map->end() || events == map->end() ||
            (!std::holds_alternative<std::int64_t>(id->second.data) && !std::holds_alternative<std::string>(id->second.data))) return false;
        const auto* list = std::get_if<Value::Array>(&events->second.data);
        if (!list) return false;
        const bool duplicate=acknowledgement && same_ack(*acknowledgement,id->second);
        for (const auto& event : *list) {
            const auto* item = std::get_if<Value::Object>(&event.data);
            const auto* message = item ? field(*item,"message") : nullptr;
            const auto* name = message ? std::get_if<std::string>(&message->data) : nullptr;
            if (!name || name->empty() || name->size() > 256 || !field(*item,"body")) return false;
        }
        if (!duplicate) for (const auto& event : *list) {
            if (stop.stop_requested()) return true;
            const auto& item=std::get<Value::Object>(event.data);
            if(on_notification_event)on_notification_event(std::get<std::string>(field(item,"message")->data),*field(item,"body"));
            if (std::get<std::string>(field(item,"message")->data)=="TeleportFinish") {
                if (on_teleport) on_teleport(*field(item,"body"));
                continue;
            }
            if (std::get<std::string>(field(item,"message")->data)!="GenericStreamingMessage") continue;
            const auto& event_body=*field(item,"body");
            const auto* method_value=block_field(event_body,"MethodData","Method");
            const auto* method=method_value ? std::get_if<std::int64_t>(&method_value->data) : nullptr;
            if (!method) { ++progress.malformed_overrides; continue; }
            if (*method!=0x4175) continue;
            const auto* data=block_field(event_body,"DataBlock","Data");
            const auto* encoded=data ? std::get_if<std::string>(&data->data) : nullptr;
            auto decoded=encoded ? decode_base64(*encoded,65535) : std::nullopt;
            if (!decoded || decoded->empty()) { ++progress.malformed_overrides; continue; }
            std::string_view notation(reinterpret_cast<const char*>(decoded->data()),decoded->size());
            auto update=material::parse_override(notation);
            SecureZeroMemory(decoded->data(),decoded->size());
            if (!update) { ++progress.malformed_overrides; continue; }
            if (on_override && !on_override(std::move(*update))) return false;
            ++progress.material_overrides;
        }
        progress.events.fetch_add(list->size());
        const bool empty = list->empty() || duplicate;
        acknowledgement.emplace(std::move(id->second));
        failures = 0;
        if (empty && elapsed < 1s && !wait(stop,std::chrono::duration_cast<std::chrono::milliseconds>(1s-elapsed))) return true;
    }
    return true;
}

}
