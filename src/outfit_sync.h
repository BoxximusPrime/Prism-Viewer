#pragma once
#include "session_capabilities.h"
#include "session_messages.h"

namespace prism::session {
using OutfitGet = std::function<HttpResult(const HttpsUrl&,std::stop_token,std::chrono::milliseconds)>;
bool sync_outfit_bodypart(const HttpsUrl&,const HttpsUrl&,std::string_view outfit,const AttachmentAction&,std::int64_t version,const std::vector<std::string>& replaced,std::stop_token,
                          const OutfitGet& get=https_get_inventory,const HttpTransport& post=https_post,const OutfitGet& remove=https_delete);
bool sync_outfit_clothing(const HttpsUrl&,const HttpsUrl&,std::string_view outfit,const AttachmentAction&,std::stop_token,
                          const OutfitGet& get=https_get_inventory,const HttpTransport& post=https_post,const OutfitGet& remove=https_delete);
bool sync_outfit_reorder(const HttpsUrl&,const HttpsUrl&,std::string_view outfit,const std::vector<std::string>& outer_to_inner,const std::vector<std::string>& all_clothing,std::stop_token,
                         const OutfitGet& get=https_get_inventory,const HttpTransport& patch=https_patch,const HttpTransport& post=https_post);
// Asks for the outfit to be baked again at the Current Outfit folder's present version (UpdateAvatarAppearance).
// `error`, when given, says why not: the service's own error text, or that it did not answer.
bool update_outfit_appearance(const HttpsUrl&,const HttpsUrl&,std::string_view outfit,std::stop_token,const OutfitGet& get=https_get_inventory,const HttpTransport& post=https_post,
                              std::string* error=nullptr);
// Replaces the outfit's links to `item` with a new one like them (name, description, layer), which moves the
// folder's version: the baking service only bakes again for a new version (LLPanelEditWearable::saveChanges).
bool refresh_outfit_link(const HttpsUrl&,std::string_view outfit,const Uuid& item,std::stop_token,const OutfitGet& get=https_get_inventory,
                         const HttpTransport& post=https_post,const OutfitGet& remove=https_delete);
// One change to the Current Outfit folder, as the reference viewer makes them (LLAppearanceMgr::updateCOF and
// removeItemsFromAvatar): links to `add` in one request (each clothing layer on top of its type, its order in the
// description as "@TTNN"; an item already linked is left as it is), every link to an item in `remove` deleted, and,
// with `outfit`, the folder link of the outfit worn replaced by one to it. Empty on success, otherwise why not.
struct OutfitLink { Uuid item{}; std::string name; std::uint8_t inventory_type=18; unsigned wearable=255; }; // wearable: 0-16, 255 none
// `changed`, when given, says whether the folder was asked to change at all.
struct OutfitLinkEdit { std::vector<OutfitLink> add; std::vector<Uuid> remove; std::optional<Uuid> outfit; std::string outfit_name; std::uint64_t ticket=0; unsigned attempt=0; };
std::string apply_outfit_links(const HttpsUrl&,std::string_view outfit,const OutfitLinkEdit&,std::stop_token,bool* changed=nullptr,
                               const OutfitGet& get=https_get_inventory,const HttpTransport& post=https_post,const OutfitGet& remove=https_delete);
bool sync_outfit_attachment(const HttpsUrl&,std::string_view outfit,const AttachmentAction&,std::stop_token,
                            const OutfitGet& get=https_get_inventory,const HttpTransport& post=https_post,
                            const OutfitGet& remove=https_delete);
}
