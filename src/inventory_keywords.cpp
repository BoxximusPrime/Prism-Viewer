#include "inventory_keywords.h"
#include <algorithm>
#include <cctype>

namespace prism::inventory_keywords {
namespace {
std::string lower(std::string_view text) {
    std::string out(text);
    for(auto& c:out)c=char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
}

std::vector<std::string> parse(std::string_view setting) {
    std::vector<std::string> keywords;
    std::size_t start=0;
    while(start<=setting.size() && keywords.size()<64) {
        const auto comma=setting.find(',',start);
        auto word=setting.substr(start,comma==std::string_view::npos ? comma : comma-start);
        while(!word.empty() && std::isspace(static_cast<unsigned char>(word.front())))word.remove_prefix(1);
        while(!word.empty() && std::isspace(static_cast<unsigned char>(word.back())))word.remove_suffix(1);
        if(!word.empty() && word.size()<=64)keywords.push_back(lower(word));
        if(comma==std::string_view::npos)break;
        start=comma+1;
    }
    return keywords;
}

bool matches(std::string_view name,const std::vector<std::string>& keywords) {
    if(keywords.empty())return false;
    const auto folded=lower(name);
    return std::any_of(keywords.begin(),keywords.end(),[&](const std::string& word){return folded.find(word)!=std::string::npos;});
}

std::vector<std::pair<std::size_t,std::size_t>> ranges(std::string_view name,const std::vector<std::string>& keywords) {
    std::vector<std::pair<std::size_t,std::size_t>> out;
    if(keywords.empty())return out;
    const auto folded=lower(name);
    std::vector<bool> marked(folded.size(),false);
    for(const auto& word:keywords)
        for(auto at=folded.find(word);at!=std::string::npos;at=folded.find(word,at+word.size()))
            std::fill(marked.begin()+std::ptrdiff_t(at),marked.begin()+std::ptrdiff_t(at+word.size()),true);
    for(std::size_t at=0;at<marked.size();) {
        if(!marked[at]){++at;continue;}
        const auto begin=at;
        while(at<marked.size() && marked[at])++at;
        out.emplace_back(begin,at-begin);
    }
    return out;
}

bool parse_color(std::string_view text,unsigned char (&rgb)[3]) {
    if(text.size()!=7 || text[0]!='#')return false;
    unsigned char parsed[3]{};
    for(int i=0;i<3;++i) {
        int value=0;
        for(int d=0;d<2;++d) {
            const char c=text[std::size_t(1+i*2+d)];
            const int digit=c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : c>='A' && c<='F' ? c-'A'+10 : -1;
            if(digit<0)return false;
            value=value*16+digit;
        }
        parsed[i]=static_cast<unsigned char>(value);
    }
    std::copy(std::begin(parsed),std::end(parsed),std::begin(rgb));
    return true;
}

const char* contrasting_text(const unsigned char (&rgb)[3]) {
    const float brightness=(.299f*rgb[0]+.587f*rgb[1]+.114f*rgb[2])/255.f;
    return brightness>.5f ? "#000000" : "#ffffff";
}

}
