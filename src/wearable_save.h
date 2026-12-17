#pragma once
// Saving the shape or physics the agent wears, as the reference viewer does (LLAgentWearables::saveWearable,
// createWearable): the worn wearable's asset with the edited weights written in, uploaded under a new
// transaction (AssetUploadRequest), the worn item pointed at it through the inventory API (hash_id), then the
// outfit baked again (UpdateAvatarAppearance) so other viewers see it. Wearing no physics, a new "New Physics"
// item is created in Clothing from the upload (CreateInventoryItem) and worn.
#include "inventory.h"
#include "outfit_sync.h"
#include "wearable_asset.h"
#include <functional>

namespace prism::session {
struct WearableSave {
    unsigned wearable=0;              // 0 shape, 15 physics
    std::map<unsigned,float> weights; // the parameters the editor changed, and those they drive
    std::map<unsigned,float> defaults; // every parameter of a new wearable, for when none is worn
    std::string item;                   // the worn item to save over; empty: the first worn of the type
    std::map<unsigned,std::string> textures; // texture entries the editor changed -> image id
};
struct WearableSaveResult { unsigned wearable=0; bool saved=false; std::string message; };
// What a save needs from the session. Each call blocks until it is answered.
struct WearableSaveContext {
    Inventory* inventory=nullptr;
    const HttpsUrl* inventory_api=nullptr; // InventoryAPIv3
    const HttpsUrl* appearance=nullptr;    // UpdateAvatarAppearance
    Uuid agent{},secure_session{};
    std::function<HttpResult(const Uuid&,bool bodypart)> fetch;    // a wearable asset through ViewerAsset
    std::function<std::optional<Uuid>(AssetUpload)> upload;        // the stored asset's id, or nothing
    std::function<std::optional<Uuid>(InventoryCreate)> create;    // the new item's id, or nothing
    HttpTransport patch=https_patch;
    OutfitGet get=https_get_inventory,remove=https_delete;
    HttpTransport post=https_post;
    std::stop_token stop;
};
WearableSaveResult save_wearable(const WearableSave&,const WearableSaveContext&);
// A new wearable of any type in `folder` (the inventory's Add new and Create menus): `parameters` is every parameter
// of the type at its default, textures are the type's defaults. Uploaded and created as for saving; not worn.
struct WearableCreate { unsigned wearable=0; Uuid folder{}; std::map<unsigned,float> parameters; };
WearableSaveResult create_wearable(const WearableCreate&,const WearableSaveContext&);
// Whether the agent may save over a worn item: it owns it with modify permission.
bool wearable_savable(const InventoryItem&,std::string_view agent);
// The id an upload under `transaction` is stored as (LLTransactionID::makeAssetID: MD5 of the two ids).
Uuid upload_asset_id(const Uuid& transaction,const Uuid& secure_session);
}
