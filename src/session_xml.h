#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace prism::session {

struct Value {
    using Array = std::vector<Value>;
    using Object = std::map<std::string,Value,std::less<>>;
    using Data = std::variant<std::string,std::int64_t,bool,double,Array,Object,std::monostate>;
    Data data;

    Value() = default;
    explicit Value(Data value) : data(std::move(value)) {}
    Value(Value&&) noexcept = default;
    Value& operator=(Value&&) noexcept = default;
    Value(const Value&) = delete;
    Value& operator=(const Value&) = delete;
    ~Value();
};

struct XmlResponse {
    bool fault = false;
    Value value;
};

std::optional<XmlResponse> parse_xmlrpc_response(std::string_view xml);
std::optional<std::string> make_xmlrpc_call(std::string_view method, const Value::Object& parameters);
std::optional<Value> parse_llsd(std::string_view xml);
std::optional<Value> parse_inventory_llsd(std::string_view xml);
std::optional<std::vector<std::uint8_t>> decode_base64(std::string_view text,std::size_t limit);
std::optional<std::string> make_event_queue_request(const Value* acknowledgement, bool done);

}
