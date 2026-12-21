#include "llsd_binary.h"
#include <charconv>
#include <cmath>
#include <string_view>

namespace prism::llsd {
namespace {
class Reader {
public:
    explicit Reader(std::string_view text) : text_(text) {}
    std::optional<Value> parse() {
        constexpr std::string_view prefix="<?llsd/notation?>",spaced="<? llsd/notation ?>";
        if (text_.starts_with(prefix)) at_=prefix.size();
        else if (text_.starts_with(spaced)) at_=spaced.size();
        auto result=node(0); space();
        return valid_ && at_==text_.size() ? std::optional<Value>(std::move(result)) : std::nullopt;
    }
private:
    void space() { while (at_<text_.size() && (text_[at_]==' ' || text_[at_]=='\t' || text_[at_]=='\r' || text_[at_]=='\n')) ++at_; }
    bool take(char c) { space(); if (at_>=text_.size() || text_[at_]!=c) { valid_=false; return false; } ++at_; return true; }
    static int hex(char c) {
        if (c>='0' && c<='9') return c-'0'; if (c>='a' && c<='f') return c-'a'+10;
        if (c>='A' && c<='F') return c-'A'+10; return -1;
    }
    std::string quoted() {
        std::string out; space();
        if (at_>=text_.size() || (text_[at_]!='\'' && text_[at_]!='"')) { valid_=false; return out; }
        const auto quote=text_[at_++];
        while (at_<text_.size()) {
            auto c=text_[at_++]; if (c==quote) return out;
            if (c=='\\') {
                if (at_==text_.size()) { valid_=false; return {}; }
                c=text_[at_++];
                if (c=='x') {
                    if (at_+2>text_.size() || hex(text_[at_])<0 || hex(text_[at_+1])<0) { valid_=false; return {}; }
                    c=char((hex(text_[at_])<<4)|hex(text_[at_+1])); at_+=2;
                } else if (c=='n') c='\n'; else if (c=='r') c='\r'; else if (c=='t') c='\t';
                else if (c=='a') c='\a'; else if (c=='b') c='\b'; else if (c=='f') c='\f'; else if (c=='v') c='\v';
                else if (c!='\\' && c!='\'' && c!='"') { valid_=false; return {}; }
            }
            if (out.size()>=4096) { valid_=false; return {}; } out.push_back(c);
        }
        valid_=false; return {};
    }
    Value::Binary base64() {
        Value::Binary out;
        if (text_.substr(at_,3)!="64\"") { valid_=false; return out; }
        at_+=3; std::uint32_t bits=0; int count=0,padding=0;
        while (at_<text_.size() && text_[at_]!='"') {
            const auto c=text_[at_++]; int n=-1;
            if (c>='A' && c<='Z') n=c-'A'; else if (c>='a' && c<='z') n=c-'a'+26; else if (c>='0' && c<='9') n=c-'0'+52;
            else if (c=='+') n=62; else if (c=='/') n=63; else if (c=='=') { ++padding; n=0; }
            if (n<0 || (padding && c!='=') || padding>2) { valid_=false; return {}; }
            bits=(bits<<6)|std::uint32_t(n);
            if (++count==4) {
                out.push_back(std::uint8_t(bits>>16)); if (padding<2) out.push_back(std::uint8_t(bits>>8)); if (!padding) out.push_back(std::uint8_t(bits));
                bits=0; count=0;
            }
        }
        if (at_>=text_.size() || count) { valid_=false; return {}; }
        ++at_; return out;
    }
    std::string token() {
        const auto start=at_;
        while (at_<text_.size() && text_[at_]!=',' && text_[at_]!=']' && text_[at_]!='}' &&
               text_[at_]!=' ' && text_[at_]!='\t' && text_[at_]!='\r' && text_[at_]!='\n') ++at_;
        return std::string(text_.substr(start,at_-start));
    }
    Value node(unsigned depth) {
        Value out; space();
        if (depth>32 || ++nodes_>32768 || at_>=text_.size()) { valid_=false; return out; }
        const auto type=text_[at_++];
        if (type=='!') return out;
        if (type=='\'' || type=='"') { --at_; out.data=quoted(); return out; }
        if (type=='i' || type=='r') {
            const auto value=token();
            if (type=='i') {
                std::int32_t parsed=0; const auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),parsed);
                if (error!=std::errc{} || end!=value.data()+value.size()) valid_=false; else out.data=parsed;
            } else {
                double parsed=0; const auto [end,error]=std::from_chars(value.data(),value.data()+value.size(),parsed);
                if (error!=std::errc{} || end!=value.data()+value.size() || !std::isfinite(parsed)) valid_=false; else out.data=parsed;
            }
            return out;
        }
        if (type=='u') {
            const auto value=token(); session::Uuid id{};
            if (value.size()!=36) { valid_=false; return out; }
            std::size_t j=0;
            for (std::size_t i=0;i<value.size();) {
                if (i==8 || i==13 || i==18 || i==23) { if (value[i++]!='-') valid_=false; continue; }
                if (i+1>=value.size() || j>=id.size() || hex(value[i])<0 || hex(value[i+1])<0) { valid_=false; return out; }
                id[j++]=std::uint8_t((hex(value[i])<<4)|hex(value[i+1])); i+=2;
            }
            if (j!=id.size()) valid_=false; else out.data=id; return out;
        }
        if (type=='b') { out.data=base64(); return out; } // b64"...", as format_notation writes binary
        if (type=='[') {
            Value::Array array; space();
            if (at_<text_.size() && text_[at_]==']') { ++at_; out.data=std::move(array); return out; }
            while (valid_) {
                if (array.size()>=4096) { valid_=false; break; }
                array.push_back(node(depth+1)); space();
                if (at_<text_.size() && text_[at_]==']') { ++at_; break; }
                if (!take(',')) break;
            }
            out.data=std::move(array); return out;
        }
        if (type=='{') {
            Value::Map map; space();
            if (at_<text_.size() && text_[at_]=='}') { ++at_; out.data=std::move(map); return out; }
            while (valid_) {
                if (map.size()>=4096) { valid_=false; break; }
                auto key=quoted(); if (key.size()>256 || !take(':')) { valid_=false; break; }
                auto value=node(depth+1); if (!map.emplace(std::move(key),std::move(value)).second) valid_=false;
                space(); if (at_<text_.size() && text_[at_]=='}') { ++at_; break; }
                if (!take(',')) break;
            }
            out.data=std::move(map); return out;
        }
        --at_; const auto value=token();
        if (value=="1" || value=="t" || value=="T" || value=="true" || value=="TRUE") out.data=true;
        else if (value=="0" || value=="f" || value=="F" || value=="false" || value=="FALSE") out.data=false;
        else valid_=false;
        return out;
    }
    std::string_view text_; std::size_t at_=0,nodes_=0; bool valid_=true;
};
}
std::optional<Value> parse_notation(std::string_view text,std::size_t limit) {
    if (text.empty() || text.size()>limit) return std::nullopt;
    try { return Reader(text).parse(); } catch (const std::exception&) { return std::nullopt; }
}
}
