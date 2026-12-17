#include "build_general.h"
#include "inventory.h"
#include "world_protocol.h"
#include <algorithm>

namespace prism::build {
namespace {
using namespace session;
bool has(std::uint32_t mask,std::uint32_t bits) {return (mask&bits)==bits;}
}

std::string click_action_name(std::uint8_t code) {
    switch(code) {
    case click_sit: return "sit";
    case click_buy_object: return "buy";
    case click_pay_object: return "pay";
    case click_open: return "open";
    case click_zoom: return "zoom";
    case click_ignore: return "ignore";
    case click_none: return "none";
    default: return "touch";
    }
}
std::optional<std::uint8_t> click_action_code(std::string_view name) {
    static constexpr std::pair<std::string_view,std::uint8_t> names[]{{"touch",click_touch},{"sit",click_sit},{"buy",click_buy_object},
        {"pay",click_pay_object},{"open",click_open},{"zoom",click_zoom},{"ignore",click_ignore},{"none",click_none}};
    for(const auto& [text,code]:names)if(name==text)return code;
    return std::nullopt;
}
std::string sale_type_name(std::uint8_t code) {return code==sale_original ? "original" : code==sale_contents ? "contents" : "copy";}
std::optional<std::uint8_t> sale_type_code(std::string_view name) {
    if(name=="original")return sale_original;
    if(name=="copy")return sale_copy;
    if(name=="contents")return sale_contents;
    return std::nullopt;
}

bool allowed(const GeneralModel& m,const session::PropertyChange& c) {
    using Field=PropertyChange::Field;
    if(!m.present)return false;
    switch(c.field) {
    case Field::name: case Field::description: return m.text_enabled;
    case Field::permissions:
        if(c.mask_field==mask_group)return m.share_group.enabled;
        if(c.mask_field==mask_everyone)return c.mask==permission_move ? m.everyone_move.enabled : c.mask==permission_copy && m.everyone_copy.enabled;
        if(c.mask_field==mask_next_owner)
            return c.mask==permission_modify ? m.next_modify.enabled : c.mask==permission_copy ? m.next_copy.enabled : c.mask==permission_transfer && m.next_transfer.enabled;
        return false;
    case Field::sale: return m.price_enabled;
    case Field::click_action: return m.click_enabled;
    case Field::group: return m.set_group_enabled;
    case Field::deed: return m.deed_enabled && c.group==m.deed_group;
    case Field::search: return m.search.enabled;
    }
    return false;
}

GeneralModel describe_general(const GeneralInput& in) {
    GeneralModel m;
    if(!in.properties)return m;
    const auto& p=*in.properties;
    m.present=true;
    m.name=p.name;m.description=p.description;m.uuid=inventory_uuid(p.id);
    m.group_id=p.group;
    const auto lookup=[&](const std::function<std::string(const Uuid&)>& names,const Uuid& id) {
        if(id==Uuid{})return std::string("None");
        const auto text=names ? names(id) : std::string{};
        return text.empty() ? std::string("Loading...") : text;
    };
    m.creator=lookup(in.person,p.creator);m.creator_id=p.creator;
    const bool group_owned=(in.update_flags&world::object_group_owned_flag)!=0;
    m.group_owned=group_owned;m.owner_id=group_owned ? p.group : p.owner;
    m.owner=group_owned ? lookup(in.group_name,p.group)+" (group)" : lookup(in.person,p.owner);
    m.group=lookup(in.group_name,p.group);

    const auto* own_group=[&]()->const AgentGroup* {
        for(const auto& group:in.groups)if(group.id==p.group)return &group;
        return nullptr;
    }();
    const std::uint64_t powers=own_group ? own_group->powers : 0;
    const bool self_owned=!group_owned && p.owner==in.agent;
    const bool modify=(in.update_flags&world::object_modify_flag)!=0;
    // Changing permissions and sale terms needs ownership, or the group's power over what it owns.
    const bool change_perms=self_owned || (group_owned && (powers&group_power_manipulate));
    const bool change_sale=self_owned || (group_owned && (powers&group_power_set_sale));

    m.self_owned=self_owned;m.change_perms=change_perms;
    m.text_enabled=modify;
    m.click_enabled=modify;
    m.click_action=click_action_name(in.click_action);
    m.permission_status=modify ? "You can modify this object" : "You can't modify this object";

    const auto group_bits=permission_modify|permission_move|permission_copy;
    const bool group_all=has(p.group_mask,group_bits),group_any=(p.group_mask&group_bits)!=0;
    m.share_group={group_any,change_perms && p.group!=Uuid{}};
    m.everyone_move={(p.everyone_mask&permission_move)!=0,change_perms && (p.owner_mask&permission_move)};
    m.everyone_copy={(p.everyone_mask&permission_copy)!=0,change_perms && (p.owner_mask&permission_copy) && (p.owner_mask&permission_transfer)};
    const bool can_transfer=(p.owner_mask&permission_transfer)!=0;
    const bool sale_terms=change_sale && can_transfer;
    m.for_sale={p.sale_type!=sale_not,sale_terms};
    m.price=std::to_string(p.sale_price);m.price_enabled=sale_terms;
    m.sale_type=sale_type_name(p.sale_type);m.sale_type_enabled=sale_terms && p.sale_type!=sale_not;
    m.next_modify={(p.next_owner_mask&permission_modify)!=0,sale_terms && (p.base_mask&permission_modify)};
    m.next_copy={(p.next_owner_mask&permission_copy)!=0,sale_terms && (p.base_mask&permission_copy)};
    m.next_transfer={(p.next_owner_mask&permission_transfer)!=0,sale_terms && (p.next_owner_mask&permission_copy)};
    m.search={(in.update_flags&world::object_include_in_search_flag)!=0,change_sale};

    m.set_group_enabled=self_owned;
    // Deeding gives the object to its group: it must be shared with it, and the agent needs the power.
    m.deed_enabled=self_owned && p.group!=Uuid{} && (powers&group_power_deed) && can_transfer && (group_all || (group_any && (p.group_mask&permission_move)));
    if(m.deed_enabled)m.deed_group=p.group;
    if(m.set_group_enabled)m.choices=in.groups;
    return m;
}

}
