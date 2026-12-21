#include "llsd_binary.h"
#include <array>
#include <charconv>
#include <cmath>
#include <string>
#include <string_view>
#include <type_traits>

namespace prism::llsd {
namespace {
constexpr char hex_digits[]="0123456789abcdef";

// The shortest text that reads back the same value. Environment values are floats held in doubles; one that a float
// holds exactly is written as the float's shortest text (0.2, not 0.20000000298023224). Second Life's parser reads
// these with an istream, Prism's with from_chars; neither takes nan or inf, so those are written as 0.
void real(std::string& out,double value) {
    if (!std::isfinite(value)) value=0;
    std::array<char,32> text{};
    const auto f=float(value);
    const auto [end,error]=double(f)==value ? std::to_chars(text.data(),text.data()+text.size(),f) : std::to_chars(text.data(),text.data()+text.size(),value);
    if (error!=std::errc{}) {out+='0'; return;}
    out.append(text.data(),end);
}
void uuid(std::string& out,const session::Uuid& id) {
    for (std::size_t i=0;i<id.size();++i) {
        if (i==4 || i==6 || i==8 || i==10) out+='-';
        out+=hex_digits[id[i]>>4]; out+=hex_digits[id[i]&15];
    }
}
void base64(std::string& out,const Value::Binary& bytes) {
    constexpr char table[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    for (std::size_t i=0;i<bytes.size();i+=3) {
        const std::uint32_t n=(std::uint32_t(bytes[i])<<16)|(i+1<bytes.size() ? std::uint32_t(bytes[i+1])<<8 : 0)|(i+2<bytes.size() ? bytes[i+2] : 0);
        out+=table[(n>>18)&63]; out+=table[(n>>12)&63];
        out+=i+1<bytes.size() ? table[(n>>6)&63] : '='; out+=i+2<bytes.size() ? table[n&63] : '=';
    }
}
// Escaped as Second Life's notation writer does: printable ASCII as it is, the usual C escapes, every other byte
// (UTF-8 included) as \xNN.
void quoted(std::string& out,std::string_view text) {
    out+='\'';
    for (const unsigned char c:text) {
        if (c=='\\' || c=='\'') {out+='\\'; out+=char(c);}
        else if (c>=32 && c<127) out+=char(c);
        else if (c=='\a') out+="\\a"; else if (c=='\b') out+="\\b"; else if (c=='\t') out+="\\t"; else if (c=='\n') out+="\\n";
        else if (c=='\v') out+="\\v"; else if (c=='\f') out+="\\f"; else if (c=='\r') out+="\\r";
        else {out+="\\x"; out+=hex_digits[c>>4]; out+=hex_digits[c&15];}
    }
    out+='\'';
}
void notation(std::string& out,const Value& value) {
    std::visit([&](const auto& v) {
        using T=std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T,std::monostate>) out+='!';
        else if constexpr (std::is_same_v<T,bool>) out+=v ? '1' : '0';
        else if constexpr (std::is_same_v<T,std::int32_t>) {out+='i'; out+=std::to_string(v);}
        else if constexpr (std::is_same_v<T,double>) {out+='r'; real(out,v);}
        else if constexpr (std::is_same_v<T,std::string>) quoted(out,v);
        else if constexpr (std::is_same_v<T,session::Uuid>) {out+='u'; uuid(out,v);}
        else if constexpr (std::is_same_v<T,Value::Binary>) {out+="b64\""; base64(out,v); out+='"';}
        else if constexpr (std::is_same_v<T,Value::Array>) {
            out+='['; for (std::size_t i=0;i<v.size();++i) {if (i) out+=','; notation(out,v[i]);} out+=']';
        } else {
            out+='{'; bool first=true;
            for (const auto& [key,item]:v) {if (!first) out+=','; first=false; quoted(out,key); out+=':'; notation(out,item);}
            out+='}';
        }
    },value.data);
}
// XML text. Control characters XML 1.0 cannot hold are left out; a carriage return is kept as a reference so a
// reader's line-end handling does not turn it into a line feed.
void text(std::string& out,std::string_view value) {
    for (const unsigned char c:value) {
        if (c=='&') out+="&amp;"; else if (c=='<') out+="&lt;"; else if (c=='>') out+="&gt;";
        else if (c=='\'') out+="&apos;"; else if (c=='"') out+="&quot;"; else if (c=='\r') out+="&#13;";
        else if (c>=32 || c=='\t' || c=='\n') out+=char(c);
    }
}
void xml(std::string& out,const Value& value) {
    std::visit([&](const auto& v) {
        using T=std::decay_t<decltype(v)>;
        if constexpr (std::is_same_v<T,std::monostate>) out+="<undef />";
        else if constexpr (std::is_same_v<T,bool>) out+=v ? "<boolean>true</boolean>" : "<boolean>false</boolean>";
        else if constexpr (std::is_same_v<T,std::int32_t>) {out+="<integer>"; out+=std::to_string(v); out+="</integer>";}
        else if constexpr (std::is_same_v<T,double>) {out+="<real>"; real(out,v); out+="</real>";}
        else if constexpr (std::is_same_v<T,std::string>) {out+="<string>"; text(out,v); out+="</string>";}
        else if constexpr (std::is_same_v<T,session::Uuid>) {out+="<uuid>"; uuid(out,v); out+="</uuid>";}
        else if constexpr (std::is_same_v<T,Value::Binary>) {out+="<binary encoding=\"base64\">"; base64(out,v); out+="</binary>";}
        else if constexpr (std::is_same_v<T,Value::Array>) {out+="<array>"; for (const auto& item:v) xml(out,item); out+="</array>";}
        else {
            out+="<map>";
            for (const auto& [key,item]:v) {out+="<key>"; text(out,key); out+="</key>"; xml(out,item);}
            out+="</map>";
        }
    },value.data);
}
}

std::string format_notation(const Value& value) {
    std::string out; notation(out,value); return out;
}
std::string format_xml(const Value& value) {
    std::string out="<llsd>"; xml(out,value); out+="</llsd>"; return out;
}
}
