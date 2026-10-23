/** Exact immutable observations of uploaded uniform arrays/matrices. */
#ifndef LL_LLUNIFORMSNAPSHOT_H
#define LL_LLUNIFORMSNAPSHOT_H
#include <map>
#include <memory>
#include <vector>
#include <cstdint>
#include <cstring>
struct LLUniformSnapshot
{
    struct Value
    {
        uint32_t type = 0;
        bool transpose = false;
        std::vector<uint32_t> words;
        bool operator==(const Value& b) const { return type == b.type && transpose == b.transpose && words == b.words; }
    };
    using Values = std::map<int, std::shared_ptr<const Value>>;
    Values values;
    void upload(int location, uint32_t type, bool transpose, size_t words, const void* data, bool observe)
    {
        if (location < 0) return;
        if (!observe || !data || !words || words > 65536 || (values.size() >= 1024 && !values.count(location))) { values.erase(location); return; }
        auto old = values.find(location);
        if (old != values.end() && old->second->type == type && old->second->transpose == transpose &&
            old->second->words.size() == words && !std::memcmp(old->second->words.data(), data, words * 4)) return;
        auto value = std::make_shared<Value>();value->type = type;value->transpose = transpose;
        value->words.resize(words);std::memcpy(value->words.data(), data, words * 4);values[location] = std::move(value);
    }
    static bool equal(const Values& a, const Values& b)
    {
        if (a.size() != b.size()) return false;
        auto j=b.begin();for (const auto& i:a) { if(i.first!=j->first || !(*i.second==*j->second)) return false; ++j; }return true;
    }
};
#endif
