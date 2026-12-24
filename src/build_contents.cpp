#include "build_contents.h"
#include "world_protocol.h"
#include <algorithm>
#include <cctype>
#include <charconv>
#include <climits>

namespace prism::build {

std::uint32_t item_rights(const session::TaskItem& item,const session::Uuid& agent) {
    return item.owner==agent && agent!=session::Uuid{} ? item.owner_mask : item.everyone_mask;
}

const char* item_icon(const session::TaskItem& item) {
    switch(item.type) {
    case session::asset_texture: return "inventory-icons/prism/Inv_Texture.png";
    case session::asset_sound: return "inventory-icons/prism/Inv_Sound.png";
    case session::asset_callcard: return "inventory-icons/prism/Inv_CallingCard.png";
    case session::asset_landmark: return "inventory-icons/prism/Inv_Landmark.png";
    case session::asset_clothing: return "inventory-icons/prism/Inv_Clothing.png";
    case session::asset_object: return (item.flags&0x200000u) ? "inventory-icons/prism/Inv_Object_Multi.png" : "inventory-icons/prism/Inv_Object.png";
    case session::asset_notecard: return "inventory-icons/prism/Inv_Notecard.png";
    case session::asset_lsl_text: return (item.flags&0xffu)==1 ? "inventory-icons/prism/Inv_Script_Luau.png" : "inventory-icons/prism/Inv_Script.png";
    case session::asset_bodypart: return "inventory-icons/prism/Inv_BodyShape.png";
    case session::asset_animation: return "inventory-icons/prism/Inv_Animation.png";
    case session::asset_gesture: return "inventory-icons/prism/Inv_Gesture.png";
    case session::asset_mesh: return "inventory-icons/prism/Inv_Mesh.png";
    case session::asset_settings: return "inventory-icons/prism/Inv_Settings.png";
    case session::asset_material: return "inventory-icons/prism/Inv_Material.png";
    default: return "inventory-icons/prism/Inv_UnknownObject.png";
    }
}

const char* item_kind(const session::TaskItem& item) {
    switch(item.type) {
    case session::asset_texture: return "Texture";
    case session::asset_sound: return "Sound";
    case session::asset_callcard: return "Calling card";
    case session::asset_landmark: return "Landmark";
    case session::asset_clothing: return "Clothing";
    case session::asset_object: return "Object";
    case session::asset_notecard: return "Notecard";
    case session::asset_lsl_text: return "Script";
    case session::asset_bodypart: return "Body part";
    case session::asset_animation: return "Animation";
    case session::asset_gesture: return "Gesture";
    case session::asset_mesh: return "Mesh";
    case session::asset_settings: return "Settings";
    case session::asset_material: return "Material";
    default: return "Item";
    }
}

std::optional<session::TaskItem> task_item(const session::InventoryItem& in) {
    const auto type=[](const std::string& text,auto named)->std::optional<std::int8_t> {
        if(text.empty())return std::nullopt;
        int value=0;const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
        if(error==std::errc{} && end==text.data()+text.size())return value>=-1 && value<=127 ? std::optional<std::int8_t>(std::int8_t(value)) : std::nullopt;
        const auto found=named(text);return found<0 ? std::nullopt : std::optional<std::int8_t>(found);
    };
    const auto id=session::parse_uuid(in.id);
    const auto asset_type=type(in.type,session::asset_type_named);
    const auto inventory_type=type(in.inventory_type,session::inventory_type_named);
    if(!id || !asset_type || !inventory_type)return std::nullopt;
    session::TaskItem item;item.id=*id;item.type=*asset_type;item.inventory_type=*inventory_type;
    const auto uuid=[](const std::string& text){return text.empty() ? session::Uuid{} : session::parse_uuid(text).value_or(session::Uuid{});};
    item.asset=uuid(in.asset);item.creator=uuid(in.creator);item.owner=uuid(in.owner);item.last_owner=uuid(in.last_owner);item.group=uuid(in.group);
    item.base_mask=in.base_mask;item.owner_mask=in.owner_mask;item.group_mask=in.group_mask;item.everyone_mask=in.everyone_mask;
    item.next_owner_mask=in.next_owner_mask;item.flags=in.flags;
    const auto& sale=in.sale_type;
    item.sale_type=sale=="orig" || sale=="1" ? session::sale_original : sale=="copy" || sale=="2" ? session::sale_copy :
                   sale=="cntn" || sale=="3" ? session::sale_contents : session::sale_not;
    item.sale_price=std::int32_t(std::clamp<std::int64_t>(in.sale_price,0,INT32_MAX));
    item.name=in.name.substr(0,std::min<std::size_t>(in.name.size(),63));
    item.description=in.description.substr(0,std::min<std::size_t>(in.description.size(),127));
    item.created=in.created_at;item.parent=uuid(in.parent);item.thumbnail=uuid(in.thumbnail);
    return item;
}

std::string drop_refusal(const session::TaskItem& item,std::uint32_t flags,const session::Uuid& agent,bool attachment) {
    if(item.type==session::asset_category || item.type==24 || item.type==25)return "Folders and links can't go into an object.";
    if(item.type==session::asset_callcard)return "Calling cards can't go into an object.";
    const bool modify=(flags&world::object_modify_flag)!=0,allow_drop=(flags&world::object_allow_drop_flag)!=0;
    if(item.type==session::asset_lsl_text && !modify)return "Scripts can only go into objects you can modify.";
    if(!modify && !allow_drop)return "You can't put items into this object.";
    const bool owns_item=item.owner==agent || item.owner==session::Uuid{};
    const bool owns_object=(flags&world::object_you_owner_flag)!=0;
    if(!(owns_item && owns_object) && !(item.owner_mask&session::permission_transfer))return item.name+" is not transferable.";
    constexpr auto all=session::permission_copy|session::permission_modify|session::permission_transfer;
    if(attachment && (item.base_mask&all)!=all)return "Only items without restrictions can go into a worn object.";
    return {};
}

DropPlan plan_drop(session::Inventory& inventory,const std::vector<std::string>& entries,std::uint32_t flags,bool attachment,
                   const session::Uuid& agent,const std::function<std::string(const session::InventoryItem&)>& kept) {
    constexpr std::size_t most=1000;
    DropPlan plan;
    const auto refuse=[&](std::string why){plan.items.clear();plan.refused=std::move(why);return plan;};
    const bool owns_object=(flags&world::object_you_owner_flag)!=0;
    for(const auto& id:entries) {
        if(const auto folder=inventory.folder_record(id)) {
            if(attachment)return refuse("Folders can't go into a worn object.");
            const auto tree=inventory.give_tree(id,most);
            if(!tree)return refuse("That can't go into an object.");
            if(!tree->complete)return refuse("The folder "+folder->name+" is still loading.");
            if(tree->folders.size()+tree->items.size()>=most)return refuse("The folder "+folder->name+" holds too many items.");
            // What must stay behind does; anything else in it that can't go in stops the drop.
            for(const auto& found:tree->items) {
                const auto item=task_item(found);
                if(!item || !kept(found).empty() || (!owns_object && !(item->owner_mask&session::permission_transfer)))continue;
                if(auto why=drop_refusal(*item,flags,agent,attachment);!why.empty())return refuse(std::move(why));
                plan.items.push_back({found.id,*item});
            }
            continue;
        }
        const auto found=inventory.item_record(id);
        const auto item=found ? task_item(*found) : std::nullopt;
        if(!item)return refuse("That can't go into an object.");
        if(!found->linked.empty() || item->type==24 || item->type==25)return refuse("Links can't go into an object.");
        if(auto why=kept(*found);!why.empty())return refuse(std::move(why));
        if(auto why=drop_refusal(*item,flags,agent,attachment);!why.empty())return refuse(std::move(why));
        plan.items.push_back({found->id,*item});
    }
    if(plan.items.empty())return refuse("There is nothing there that can go into an object.");
    if(plan.items.size()>most)return refuse("That is too many items at once.");
    return plan;
}

session::TaskItem with_permissions(session::TaskItem item,const ContentsPermissions& set) {
    using namespace session;
    item.group_mask=set.group ? permission_copy|permission_move|permission_modify : 0u;
    item.everyone_mask=set.everyone_copy ? permission_copy : 0u;
    // Settings items always stay copyable.
    item.next_owner_mask=permission_move|(set.next_modify ? permission_modify : 0u)|(set.next_copy || item.type==asset_settings ? permission_copy : 0u)|
        (set.next_transfer || !set.next_copy ? permission_transfer : 0u);
    return item;
}

ContentsModel describe_contents(const ContentsInput& in) {
    ContentsModel model;model.state=in.state;
    using State=ContentsModel::State;
    model.update_flags=in.update_flags;model.attachment=in.attachment;model.agent=in.agent;
    if(in.state==State::none){model.message="Select an object to see its contents";return model;}
    if(!in.inventory) {
        model.message=in.state==State::failed ? "The contents could not be loaded." : "Loading contents...";
        return model;
    }
    const bool modify=(in.update_flags&world::object_modify_flag)!=0;
    model.can_add=modify;model.can_add_notecard=modify && in.can_make_notecards;model.accepts_drops=modify || (in.update_flags&world::object_allow_drop_flag);
    std::vector<std::pair<const session::TaskItem*,ContentsRow>> rows;
    for(const auto& item:in.inventory->items) {
        // Folders, and the old compiled-script type the reference viewer does not list either.
        if(item.type==session::asset_category || item.type==4)continue;
        ContentsRow row;
        row.item=item.id;row.name=item.name.empty() ? std::string("(no name)") : item.name;
        row.kind=item_kind(item);row.icon=item_icon(item);
        const auto rights=item_rights(item,in.agent);
        std::string note;
        const auto lack=[&](std::uint32_t bit,const char* text){if(!(rights&bit)){if(!note.empty())note+=", ";note+=text;}};
        lack(session::permission_copy,"no copy");lack(session::permission_modify,"no modify");lack(session::permission_transfer,"no transfer");
        row.note=std::move(note);
        row.script=item.type==session::asset_lsl_text;
        row.notecard=item.type==session::asset_notecard;
        row.type=item.type;
        row.can_delete=modify;
        row.can_rename=modify && (rights&session::permission_modify) && item.type!=session::asset_callcard;
        const bool copy=(rights&session::permission_copy)!=0;
        const bool to_agent=item.owner==in.agent || (item.base_mask&session::permission_transfer);
        row.can_take=(copy || !in.attachment) && ((copy && to_agent) || (in.update_flags&world::object_you_owner_flag));
        row.can_rez=item.type==session::asset_object && copy && (item.base_mask&session::permission_transfer);
        // Textures, sounds, animations and landmarks open by their asset, which the simulator may leave out.
        row.can_open=item.asset!=session::Uuid{} && (item.type==session::asset_texture || item.type==session::asset_sound ||
                                                     item.type==session::asset_animation || item.type==session::asset_landmark);
        if(row.notecard) {
            // Reading a notecard needs copy rights to it; changing it, modify rights (the controller decides).
            row.can_open=(rights&session::permission_copy)!=0;
            if(!row.can_open)row.open_hint="Opening a notecard needs copy rights to it.";
        }
        if(row.script) {
            const bool item_ok=(rights&session::permission_copy) && (rights&session::permission_modify);
            row.can_open=modify && item_ok;
            if(!modify)row.open_hint="You can't modify this object.";
            else if(!item_ok)row.open_hint="Opening a script needs copy and modify rights to it.";
        }
        rows.emplace_back(&item,std::move(row));
    }
    const auto lower=[](const std::string& text){std::string out=text;for(auto& c:out)c=char(std::tolower(static_cast<unsigned char>(c)));return out;};
    std::stable_sort(rows.begin(),rows.end(),[&](const auto& a,const auto& b) {
        const auto x=lower(a.second.name),y=lower(b.second.name);
        if(x!=y)return x<y;
        return a.first->created<b.first->created;
    });
    for(auto& [item,row]:rows)model.rows.push_back(std::move(row));
    if(model.rows.empty())model.message="No contents";
    return model;
}

}
