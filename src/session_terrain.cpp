#include "session_capabilities.h"
#include "llsd_binary.h"
#include <limits>

namespace prism::session {
namespace {
std::optional<llsd::Value> typed(const Value& input) {
    llsd::Value result;
    if (const auto* value=std::get_if<Value::Object>(&input.data)) {
        llsd::Value::Map map;
        for (const auto& [key,item]:*value) {auto next=typed(item); if (!next) return {}; map.emplace(key,std::move(*next));}
        result.data=std::move(map);
    } else if (const auto* value=std::get_if<Value::Array>(&input.data)) {
        llsd::Value::Array array;
        for (const auto& item:*value) {auto next=typed(item); if (!next) return {}; array.push_back(std::move(*next));}
        result.data=std::move(array);
    } else if (const auto* value=std::get_if<std::int64_t>(&input.data)) {
        if (*value<INT32_MIN || *value>INT32_MAX) return {}; result.data=std::int32_t(*value);
    } else if (const auto* value=std::get_if<std::string>(&input.data)) {
        if (auto id=parse_uuid(*value)) result.data=*id; else result.data=*value;
    } else if (const auto* value=std::get_if<bool>(&input.data)) result.data=*value;
    else if (const auto* value=std::get_if<double>(&input.data)) result.data=*value;
    return result;
}
}
std::optional<material::TerrainOverrides> parse_terrain_overrides(std::string_view xml) {
    if (xml.size()>65536) return {};
    auto root=parse_llsd(xml);
    const auto* map=root ? std::get_if<Value::Object>(&root->data) : nullptr;
    if (!map) return {};
    const auto success=map->find("success"),overrides=map->find("overrides");
    if (success==map->end() || overrides==map->end()) return {};
    const auto* accepted=std::get_if<bool>(&success->second.data);
    const auto* array=std::get_if<Value::Array>(&overrides->second.data);
    if (!accepted || !*accepted || !array || array->size()!=4) return {};
    material::TerrainOverrides result;
    for (unsigned i=0;i<4;++i) {
        if (std::holds_alternative<std::monostate>((*array)[i].data)) continue;
        auto value=typed((*array)[i]); if (!value) return {};
        auto decoded=material::decode_override(*value); if (!decoded) return {};
        result.layers[i]=std::move(*decoded);
    }
    return result;
}
}
