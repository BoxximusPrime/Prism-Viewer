#pragma once
#include "session_capabilities.h"
#include <set>
#include <filesystem>

namespace prism::ao {
bool import_legacy_collections(const std::filesystem::path& prism_directory,std::string_view first,std::string_view last,std::string_view account);
struct Edit {
    enum Kind { initialize,create_set,remove_set,set_options,state_options,add_animation,remove_animation,move_animation,import_folder,import_notecard,export_notecard,outfit_save_as,outfit_save_changes,outfit_photo,outfit_edit,outfit_create,outfit_rename,outfit_delete,outfit_duplicate,collection_initialize,collection_create_category,collection_rename_category,collection_delete_category,collection_save_set,collection_delete_set,outfit_set_base,inventory_rename,inventory_link,inventory_purge,inventory_empty_trash,inventory_properties } kind=initialize;
    std::string set,state,item,name;
    std::string asset; // outfit_photo: a texture asset to use as is, from the texture picker (instead of `item`)
    std::vector<std::string> items,folders;
    // inventory_properties: an item's description, permission masks and sale terms (sale_type "not", "orig", "copy" or "cntn"), with `name`.
    std::string description,sale_type;
    std::uint32_t group_mask=0,everyone_mask=0,next_owner_mask=0;
    std::int64_t sale_price=0;
    bool sits=false,cycle=false,random=false,random_on_start=true;
    float seconds=30;
    int direction=1;
};
// trace: every request made, in order ("PATCH /item/<id> 200"), so a failure shows how far it got on the server.
struct EditResult { bool success=false;std::string message,selected;std::set<std::string> refresh;std::vector<std::string> trace; };
using Get=std::function<session::HttpResult(const session::HttpsUrl&,std::stop_token,std::chrono::milliseconds)>;
struct InventoryTransport {
    Get get=session::https_get_inventory,remove=session::https_delete;
    session::HttpTransport post=session::https_post,patch=session::https_patch;
};
EditResult edit_inventory(const session::HttpsUrl& endpoint,const session::HttpsUrl* upload,const session::MeshEndpoint* assets,
                          std::string_view root,std::string_view owner,const Edit&,std::stop_token,const InventoryTransport& = {});
}
