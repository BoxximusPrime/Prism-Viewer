#include "llsd_binary.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <string_view>

namespace prism::llsd {
namespace {
constexpr std::size_t byte_limit=4*1024*1024, node_limit=32768, container_limit=4096;
class Reader {
public:
    explicit Reader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}
    std::optional<Value> parse() {
        constexpr std::string_view prefix="<? LLSD/Binary ?>";
        if (bytes_.size()>=prefix.size() && std::equal(prefix.begin(),prefix.end(),bytes_.begin())) {
            at_=prefix.size(); if (at_<bytes_.size() && bytes_[at_]=='\r') ++at_;
            if (at_<bytes_.size() && bytes_[at_]=='\n') ++at_;
        }
        auto value=node(0);
        return valid_ && at_==bytes_.size() ? std::optional<Value>(std::move(value)) : std::nullopt;
    }
private:
    std::span<const std::uint8_t> take(std::size_t size) {
        if (!valid_ || size>bytes_.size()-at_) { valid_=false; return {}; }
        auto result=bytes_.subspan(at_,size); at_+=size; return result;
    }
    unsigned byte() { const auto data=take(1); return data.empty() ? 0 : data[0]; }
    std::uint32_t u32() {
        const auto data=take(4); if (data.size()!=4) return 0;
        return (std::uint32_t(data[0])<<24)|(std::uint32_t(data[1])<<16)|(std::uint32_t(data[2])<<8)|data[3];
    }
    std::string string(std::size_t limit) {
        const auto size=u32(); if (size>limit) { valid_=false; return {}; }
        const auto data=take(size); if (data.empty()) return {};
        return {reinterpret_cast<const char*>(data.data()),data.size()};
    }
    Value node(unsigned depth) {
        Value out;
        if (depth>32 || ++nodes_>node_limit) { valid_=false; return out; }
        switch (byte()) {
        case '!': break;
        case '0': out.data=false; break;
        case '1': out.data=true; break;
        case 'i': out.data=std::bit_cast<std::int32_t>(u32()); break;
        case 'r': case 'd': {
            const auto hi=u32(), lo=u32(); const auto value=std::bit_cast<double>((std::uint64_t(hi)<<32)|lo);
            if (!std::isfinite(value)) valid_=false; else out.data=value; break;
        }
        case 's': case 'l': out.data=string(1024*1024); break;
        case 'u': {
            const auto data=take(16); if (data.size()!=16) break;
            session::Uuid id{}; std::copy(data.begin(),data.end(),id.begin()); out.data=id; break;
        }
        case 'b': {
            const auto size=u32(); if (size>byte_limit) { valid_=false; break; }
            const auto data=take(size);
            out.data=data.empty() ? Value::Binary{} : Value::Binary(data.begin(),data.end()); break;
        }
        case '[': {
            const auto count=u32(); if (count>container_limit || count>bytes_.size()-at_) { valid_=false; break; }
            Value::Array array; array.reserve(count);
            for (std::uint32_t i=0;i<count && valid_;++i) array.push_back(node(depth+1));
            if (byte()!=']') valid_=false; out.data=std::move(array); break;
        }
        case '{': {
            const auto count=u32(); if (count>container_limit || count>(bytes_.size()-at_)/6) { valid_=false; break; }
            Value::Map map;
            for (std::uint32_t i=0;i<count && valid_;++i) {
                if (byte()!='k') { valid_=false; break; }
                auto name=string(256); auto value=node(depth+1);
                if (!map.emplace(std::move(name),std::move(value)).second) valid_=false;
            }
            if (byte()!='}') valid_=false; out.data=std::move(map); break;
        }
        default: valid_=false;
        }
        return out;
    }
    std::span<const std::uint8_t> bytes_;
    std::size_t at_=0,nodes_=0;
    bool valid_=true;
};
}
std::optional<Value> parse_binary(std::span<const std::uint8_t> bytes) {
    if (bytes.empty() || bytes.size()>byte_limit) return std::nullopt;
    try { return Reader(bytes).parse(); } catch (const std::exception&) { return std::nullopt; }
}
}
