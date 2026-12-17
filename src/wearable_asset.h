#pragma once
// A wearable asset's text form, as the reference viewer writes and reads it (LLWearable::exportStream and
// importStream): "LLWearable version 22", the name and description lines, the permissions and sale_info
// blocks, the wearable type, every visual parameter of that type by id with its weight, and the texture
// entries. Shapes, skins, physics and clothing all use it.
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace prism::session {
struct WearableAsset {
    int version=22;
    std::string name,description;
    // The blocks as stored, each from its "permissions 0" or "sale_info 0" line through its closing brace with
    // every line ending in "\n", so a saved copy keeps them as they were.
    std::string permissions,sale_info;
    int type=0;
    std::map<unsigned,float> parameters;
    std::map<unsigned,std::string> textures; // texture entry -> image id
};
// Null when the text is not a wearable the reference viewer would load (version above 22 other than 24,
// more than 1000 parameters or 100 textures, a missing block).
std::optional<WearableAsset> parse_wearable(std::string_view);
std::string write_wearable(const WearableAsset&);
// A weight as the reference viewer writes it (terse_F32_to_string): two decimals, then trailing zeros, a
// trailing point and a leading zero dropped ("0.50" is ".5", "-0.25" is "-.25", "2.00" is "2").
std::string wearable_weight_text(float);
// A new wearable's permissions: created and owned by `agent`, everything for the owner, nothing for group
// and everyone, next owners may move and transfer (LLWearableList::createNewWearable).
std::string new_wearable_permissions(std::string_view agent);
inline constexpr std::string_view new_wearable_sale_info="\tsale_info\t0\n\t{\n\t\tsale_type\tnot\n\t\tsale_price\t10\n\t}\n";
// The wearable types (LLWearableType): number, the name avatar_lad.xml and the inventory menus use, and a new
// one's name. Shape, skin, hair and eyes are body parts; the rest are clothing.
struct WearableKind { unsigned type; std::string_view key,name; bool bodypart; };
inline constexpr WearableKind wearable_kinds[]{
    {0,"shape","New Shape",true},{1,"skin","New Skin",true},{2,"hair","New Hair",true},{3,"eyes","New Eyes",true},
    {4,"shirt","New Shirt",false},{5,"pants","New Pants",false},{6,"shoes","New Shoes",false},{7,"socks","New Socks",false},
    {8,"jacket","New Jacket",false},{9,"gloves","New Gloves",false},{10,"undershirt","New Undershirt",false},{11,"underpants","New Underpants",false},
    {12,"skirt","New Skirt",false},{13,"alpha","New Alpha",false},{14,"tattoo","New Tattoo",false},{15,"physics","New Physics",false},
    {16,"universal","New Universal",false}};
const WearableKind* wearable_kind(std::string_view key);
const WearableKind* wearable_kind(unsigned type);
// A new wearable's texture entries and their images (LLWearable::setTexturesToDefaults: each entry of the
// type, at the reference viewer's default image for it).
std::map<unsigned,std::string> default_wearable_textures(unsigned type);
}
