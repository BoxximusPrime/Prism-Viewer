#include "wearable_save.h"
#include <windows.h>
#include <bcrypt.h>

namespace prism::session {
namespace {
std::optional<HttpsUrl> item_url(const HttpsUrl& base,std::string_view id) {
    auto path=base.path();const auto at=path.find(L'?');
    const auto query=at==std::wstring::npos ? std::wstring{} : path.substr(at+1);
    if(at!=std::wstring::npos)path.resize(at);if(!path.empty() && path.back()==L'/')path.pop_back();
    path+=L"/item/"+std::wstring(id.begin(),id.end());if(!query.empty())path+=L"?"+query;
    return parse_https_url(L"https://"+base.host()+L":"+std::to_wstring(base.port())+path);
}
}
Uuid upload_asset_id(const Uuid& transaction,const Uuid& secure_session) {
    Uuid result{};std::array<std::uint8_t,32> input{};
    std::copy(transaction.begin(),transaction.end(),input.begin());std::copy(secure_session.begin(),secure_session.end(),input.begin()+16);
    BCRYPT_ALG_HANDLE algorithm=nullptr;
    if(BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_MD5_ALGORITHM,nullptr,0)<0)return {};
    const auto hashed=BCryptHash(algorithm,nullptr,0,input.data(),ULONG(input.size()),result.data(),ULONG(result.size()));
    BCryptCloseAlgorithmProvider(algorithm,0);
    return hashed<0 ? Uuid{} : result;
}
bool wearable_savable(const InventoryItem& item,std::string_view agent) {
    return (item.owner.empty() || item.owner==agent) && (item.owner_mask & 0x4000u);
}
WearableSaveResult create_wearable(const WearableCreate& request,const WearableSaveContext& c) {
    WearableSaveResult result;result.wearable=request.wearable;
    const auto fail=[&](std::string message){result.message=std::move(message);return result;};
    const auto* kind=wearable_kind(request.wearable);
    if(!kind || request.folder==Uuid{} || !c.inventory || !c.upload || !c.create)return fail("New wearables can't be made in this region.");
    WearableAsset asset;asset.name=std::string(kind->name);asset.type=int(kind->type);asset.parameters=request.parameters;
    asset.textures=default_wearable_textures(kind->type);
    asset.permissions=new_wearable_permissions(inventory_uuid(c.agent));asset.sale_info=std::string(new_wearable_sale_info);
    const auto text=write_wearable(asset);
    AssetUpload upload;
    if(BCryptGenRandom(nullptr,upload.transaction.data(),ULONG(upload.transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return fail("Could not make "+asset.name+".");
    upload.asset=upload_asset_id(upload.transaction,c.secure_session);upload.type=std::int8_t(kind->bodypart ? 13 : 5);
    upload.data.assign(text.begin(),text.end());
    const auto transaction=upload.transaction;
    if(!c.upload(std::move(upload)))return fail(c.stop.stop_requested() ? "Making "+asset.name+" was cancelled." : asset.name+" could not be uploaded. Try again.");
    InventoryCreate create;create.folder=request.folder;create.type=std::int8_t(kind->bodypart ? 13 : 5);create.inventory_type=18;
    create.wearable=std::uint8_t(kind->type);create.next_owner=0x82000u;create.name=asset.name;create.transaction=transaction;
    if(!c.create(create))return fail(asset.name+" was uploaded, but no inventory item came back for it.");
    c.inventory->refresh(inventory_uuid(request.folder));
    result.saved=true;result.message="Made "+asset.name+".";
    return result;
}
WearableSaveResult save_wearable(const WearableSave& save,const WearableSaveContext& c) {
    WearableSaveResult result;result.wearable=save.wearable;
    const auto* kind=wearable_kind(save.wearable);
    std::string noun=kind ? std::string(kind->key) : "wearable";
    if(save.wearable==13)noun="alpha";
    const auto fail=[&](std::string message){result.message=std::move(message);return result;};
    if(save.wearable>16 || (save.weights.empty() && save.textures.empty()) || !c.inventory || !c.inventory_api || !c.appearance || !c.fetch || !c.upload || !c.create)
        return fail("Saving is not available in this region.");
    const auto outfit=c.inventory->current_outfit();const auto worn=c.inventory->worn_wearables(save.wearable);
    if(!outfit || !worn)return fail("Your outfit has not finished loading. Try again in a moment.");
    const InventoryItem* item=worn->empty() ? nullptr : &worn->front();
    if(!save.item.empty()) {
        item=nullptr;for(const auto& candidate:*worn)if(candidate.id==save.item){item=&candidate;break;}
        if(!item)return fail("You are no longer wearing that "+noun+".");
    }
    // Only physics is made new when none is worn (the reference viewer's createWearable for it).
    if(!item && save.wearable!=15)return fail("You are not wearing a "+noun+".");
    if(item && !wearable_savable(*item,inventory_uuid(c.agent)))return fail("You can't modify this "+noun+", so it can't be saved.");
    const bool bodypart=save.wearable<4;
    WearableAsset asset;
    if(item) {
        const auto id=parse_uuid(item->asset);if(!id)return fail("The "+noun+" you are wearing has no asset to save over.");
        const auto response=c.fetch(*id,bodypart);
        if(c.stop.stop_requested())return fail("Saving was cancelled.");
        auto parsed=response.error==HttpError::none ? parse_wearable({reinterpret_cast<const char*>(response.body.data()),response.body.size()}) : std::nullopt;
        if(!parsed || parsed->type!=int(save.wearable))return fail("The "+noun+" you are wearing could not be read.");
        asset=std::move(*parsed);
    } else {
        asset.name="New Physics";asset.type=int(save.wearable);asset.parameters=save.defaults;
        asset.permissions=new_wearable_permissions(inventory_uuid(c.agent));asset.sale_info=std::string(new_wearable_sale_info);
    }
    // Written with today's parameter list (version 24 was an internal one the reference saves back as 22).
    asset.version=22;
    for(const auto& [id,weight]:save.weights)asset.parameters[id]=weight;
    for(const auto& [entry,image]:save.textures)asset.textures[entry]=image;
    const auto text=write_wearable(asset);
    AssetUpload upload;
    if(BCryptGenRandom(nullptr,upload.transaction.data(),ULONG(upload.transaction.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)return fail("Saving failed.");
    upload.asset=upload_asset_id(upload.transaction,c.secure_session);upload.type=std::int8_t(bodypart ? 13 : 5);
    upload.data.assign(text.begin(),text.end());
    const auto transaction=upload.transaction;
    if(!c.upload(std::move(upload)))return fail(c.stop.stop_requested() ? "Saving was cancelled." : "The "+noun+" could not be uploaded. Try again.");
    if(item) {
        const auto target=item_url(*c.inventory_api,item->id);
        const auto body="<llsd><map><key>hash_id</key><uuid>"+inventory_uuid(transaction)+"</uuid></map></llsd>";
        if(!target || c.patch(*target,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,c.stop,std::chrono::seconds(20)).error!=HttpError::none)
            return fail("The "+noun+" was uploaded, but your inventory item could not be updated. Try again.");
        c.inventory->refresh(item->parent);
        // The worn link is made again so the Current Outfit folder's version moves; the server bakes only a new version.
        const auto id=parse_uuid(item->id);
        const bool relinked=id && refresh_outfit_link(*c.inventory_api,*outfit,*id,c.stop,c.get,c.post,c.remove);
        const bool baked=relinked && update_outfit_appearance(*c.inventory_api,*c.appearance,*outfit,c.stop,c.get,c.post);
        c.inventory->refresh(*outfit);
        result.saved=true;
        result.message=baked ? "Saved." : "Saved to your inventory, but the server was not asked to bake it again; others see it after your next outfit change or relog.";
        return result;
    }
    // Nothing worn: a new item from the upload, in Clothing, then worn.
    const auto folder=c.inventory->folder_for_asset(5);
    const auto root=parse_uuid(c.inventory->root_id());
    InventoryCreate create;create.folder=folder ? *folder : root.value_or(Uuid{});create.type=5;create.inventory_type=18;
    create.wearable=std::uint8_t(save.wearable);create.next_owner=0x82000u;create.name=asset.name;create.transaction=transaction;
    if(create.folder==Uuid{})return fail("There is no Clothing folder to save new physics in.");
    const auto created=c.create(create);
    if(!created)return fail("The physics was uploaded, but no inventory item came back for it.");
    c.inventory->refresh(inventory_uuid(create.folder));
    AttachmentAction wear;wear.attach=true;wear.item.id=*created;wear.item.owner=c.agent;wear.item.flags=save.wearable;
    wear.item.next_owner_mask=0x82000u;wear.item.name=asset.name;wear.item.inventory_type=18;
    const bool worn_now=sync_outfit_clothing(*c.inventory_api,*c.appearance,*outfit,wear,c.stop,c.get,c.post);
    c.inventory->refresh(*outfit);
    result.saved=true;
    result.message=worn_now ? "Saved as New Physics in your Clothing folder, and wearing it." :
        "Saved as New Physics in your Clothing folder, but it could not be worn. Wear it from your inventory.";
    return result;
}
}
