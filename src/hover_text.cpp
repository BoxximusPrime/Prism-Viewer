#include "hover_text.h"
#include <utility>

namespace prism::world {
namespace {
void append(std::string& out,char32_t c) {
    if (c<0x80) out.push_back(char(c));
    else if (c<0x800) {out.push_back(char(0xc0|(c>>6)));out.push_back(char(0x80|(c&0x3f)));}
    else if (c<0x10000) {out.push_back(char(0xe0|(c>>12)));out.push_back(char(0x80|((c>>6)&0x3f)));out.push_back(char(0x80|(c&0x3f)));}
    else {out.push_back(char(0xf0|(c>>18)));out.push_back(char(0x80|((c>>12)&0x3f)));out.push_back(char(0x80|((c>>6)&0x3f)));out.push_back(char(0x80|(c&0x3f)));}
}
// Decodes one code point at `at`, advancing past it; malformed, overlong and surrogate sequences
// decode as U+FFFD and consume one byte.
char32_t next(std::string_view text,std::size_t& at) {
    const auto byte=[&](std::size_t i){return static_cast<unsigned char>(text[i]);};
    const unsigned char lead=byte(at);
    if (lead<0x80) {++at;return lead;}
    const unsigned length=lead>=0xc2 && lead<0xe0 ? 2 : lead>=0xe0 && lead<0xf0 ? 3 : lead>=0xf0 && lead<0xf5 ? 4 : 0;
    if (!length || at+length>text.size()) {++at;return 0xfffd;}
    char32_t c=lead&(0x7f>>length);
    for (unsigned i=1;i<length;++i) {
        if ((byte(at+i)&0xc0)!=0x80) {++at;return 0xfffd;}
        c=(c<<6)|(byte(at+i)&0x3f);
    }
    if ((length==3 && c<0x800) || (length==4 && (c<0x10000 || c>0x10ffff)) || (c>=0xd800 && c<=0xdfff)) {++at;return 0xfffd;}
    at+=length;return c;
}
}

std::vector<std::string> hover_text_lines(std::string_view text) {
    std::vector<std::string> lines;std::string line;
    const auto finish=[&]{if (!line.empty()) lines.push_back(std::exchange(line,{}));};
    for (std::size_t at=0;at<text.size();) {
        const auto c=next(text,at);
        if (c=='\r' || c=='\n') finish();
        else if (c=='\t') line.push_back(' ');
        else if (c<0x20 || (c>=0x7f && c<0xa0)) continue;
        else append(line,c);
    }
    finish();return lines;
}

}
