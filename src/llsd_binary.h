#pragma once

#include "session_messages.h"
#include <map>
#include <optional>
#include <span>
#include <string>
#include <variant>
#include <vector>

namespace prism::llsd {
struct Value {
    using Binary=std::vector<std::uint8_t>;
    using Array=std::vector<Value>;
    using Map=std::map<std::string,Value,std::less<>>;
    std::variant<std::monostate,bool,std::int32_t,double,std::string,session::Uuid,Binary,Array,Map> data;
};
// Consumes one complete binary LLSD value; all lengths, depth and node count
// are bounded before allocations and duplicate map keys are rejected.
std::optional<Value> parse_binary(std::span<const std::uint8_t> bytes);
// The bounded subset used by streaming material overrides and environment
// settings; unsupported notation value types are rejected rather than
// interpreted as something else. limit bounds the text size.
std::optional<Value> parse_notation(std::string_view text,std::size_t limit=65535);
}
