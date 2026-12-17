#pragma once
// The Build window's General tab: what it shows about the selected linkset, and which of it the agent may
// change, decided from what the simulator said (ObjectProperties and the object's update flags). Pure, so
// the rules are testable; the window only displays the result.
#include "session_messages.h"
#include <functional>
#include <string>
#include <vector>

namespace prism::build {

struct GeneralInput {
    const session::ObjectProperties* properties=nullptr; // null until the simulator has described the root
    std::uint32_t update_flags=0;                        // the simulator's UpdateFlags for the root, for this agent
    std::uint8_t click_action=0;
    session::Uuid agent{};
    std::vector<session::AgentGroup> groups;             // the agent's own groups, with their powers
    // Display names; empty while still being looked up.
    std::function<std::string(const session::Uuid&)> person,group_name;
};

struct GeneralModel {
    struct Check {bool checked=false,enabled=false;bool operator==(const Check&) const = default;};
    bool present=false;
    std::string name,description,uuid;
    bool text_enabled=false;
    std::string creator,owner,group;
    session::Uuid creator_id{},owner_id{}; // owner_id is the group when group_owned
    bool group_owned=false;
    bool self_owned=false,change_perms=false; // the agent owns it; the agent may change its permissions
    bool set_group_enabled=false,deed_enabled=false;
    Check share_group,everyone_move,everyone_copy,next_modify,next_copy,next_transfer;
    std::string permission_status;
    std::string click_action="touch";
    bool click_enabled=false;
    Check for_sale;
    std::string price="0",sale_type="copy";
    bool price_enabled=false,sale_type_enabled=false;
    Check search;
    // The groups the agent may set on the object, for the group list.
    std::vector<session::AgentGroup> choices;
    session::Uuid group_id{},deed_group{};
    bool operator==(const GeneralModel&) const = default;
};

GeneralModel describe_general(const GeneralInput&);
// Whether the model lets the agent make this change: the window enables a control only when it does, and
// a change is checked again before it is sent.
bool allowed(const GeneralModel&,const session::PropertyChange&);
// The click-action codes and the words the window uses for them.
std::string click_action_name(std::uint8_t code);
std::optional<std::uint8_t> click_action_code(std::string_view name);
std::string sale_type_name(std::uint8_t code);
std::optional<std::uint8_t> sale_type_code(std::string_view name);

}
