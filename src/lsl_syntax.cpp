#include "lsl_syntax.h"
#include <cctype>

namespace prism::lsl {
namespace {
bool word_start(char c) {return std::isalpha(static_cast<unsigned char>(c)) || c=='_';}
bool word_char(char c) {return std::isalnum(static_cast<unsigned char>(c)) || c=='_';}
bool digit(char c) {return std::isdigit(static_cast<unsigned char>(c))!=0;}
bool hex_digit(char c) {return std::isxdigit(static_cast<unsigned char>(c))!=0;}
std::string_view field(std::string_view& line) {
    const auto tab=line.find('\t');
    const auto value=line.substr(0,tab);
    line=tab==std::string_view::npos ? std::string_view{} : line.substr(tab+1);
    return value;
}
// Words the language has but the keywords file does not list as controls.
constexpr std::string_view built_in_controls[]{"default","state","jump","return","if","else","for","do","while"};
}

std::size_t Keywords::parse(std::string_view text) {
    std::size_t count=0;
    while(!text.empty()) {
        const auto end=text.find('\n');
        auto line=text.substr(0,end);
        text=end==std::string_view::npos ? std::string_view{} : text.substr(end+1);
        if(!line.empty() && line.back()=='\r')line.remove_suffix(1);
        if(line.empty() || line.front()=='#')continue;
        const auto kind=field(line),name=field(line),flags=field(line),detail=line;
        if(name.empty())continue;
        Word word;
        if(kind=="control")word.kind=Kind::control;
        else if(kind=="type")word.kind=Kind::type;
        else if(kind=="constant")word.kind=Kind::constant;
        else if(kind=="event")word.kind=Kind::event;
        else if(kind=="function")word.kind=Kind::function;
        else continue;
        word.deprecated=flags.find('d')!=std::string_view::npos;
        word.god_mode=flags.find('g')!=std::string_view::npos;
        word.detail=std::string(detail);
        words_.insert_or_assign(std::string(name),std::move(word));
        ++count;
    }
    for(const auto control:built_in_controls)
        if(!words_.contains(control))words_.emplace(std::string(control),Word{Kind::control,{},false,false});
    return count;
}

const Word* Keywords::find(std::string_view name) const {
    const auto found=words_.find(name);
    return found==words_.end() ? nullptr : &found->second;
}

std::vector<std::pair<std::string_view,const Word*>> Keywords::complete(std::string_view prefix,std::size_t limit) const {
    std::vector<std::pair<std::string_view,const Word*>> out;
    if(prefix.empty())return out;
    for(auto it=words_.lower_bound(prefix);it!=words_.end() && out.size()<limit;++it) {
        if(it->first.compare(0,prefix.size(),prefix)!=0)break;
        out.emplace_back(it->first,&it->second);
    }
    return out;
}

const char* kind_class(Kind kind) {
    switch(kind) {
    case Kind::comment: return "lsl-comment";
    case Kind::string: return "lsl-string";
    case Kind::number: return "lsl-number";
    case Kind::control: return "lsl-control";
    case Kind::type: return "lsl-type";
    case Kind::constant: return "lsl-constant";
    case Kind::event: return "lsl-event";
    case Kind::function: return "lsl-function";
    default: return "";
    }
}

std::vector<Span> highlight(std::string_view line,LineState& state,const Keywords* words) {
    std::vector<Span> spans;
    const auto size=line.size();
    std::size_t at=0,plain_start=0;
    const auto add=[&](std::size_t begin,std::size_t end,Kind kind,bool deprecated=false) {
        if(begin>plain_start)spans.push_back({std::uint32_t(plain_start),std::uint32_t(begin),Kind::plain,false});
        if(end>begin)spans.push_back({std::uint32_t(begin),std::uint32_t(end),kind,deprecated});
        plain_start=end;
    };
    // The rest of a string from `from`, honouring backslash escapes; true when it closed on this line.
    const auto finish_string=[&](std::size_t from,std::size_t& end) {
        for(std::size_t i=from;i<size;++i) {
            if(line[i]=='\\'){++i;continue;}
            if(line[i]=='"'){end=i+1;return true;}
        }
        end=size;return false;
    };
    if(state.comment) {
        const auto close=line.find("*/");
        const auto end=close==std::string_view::npos ? size : close+2;
        add(0,end,Kind::comment);at=end;state.comment=close==std::string_view::npos;
    } else if(state.string) {
        std::size_t end=0;state.string=!finish_string(0,end);
        add(0,end,Kind::string);at=end;
    }
    while(at<size) {
        const char c=line[at];
        if(c=='/' && at+1<size && line[at+1]=='/') {add(at,size,Kind::comment);at=size;break;}
        if(c=='/' && at+1<size && line[at+1]=='*') {
            const auto close=line.find("*/",at+2);
            const auto end=close==std::string_view::npos ? size : close+2;
            add(at,end,Kind::comment);at=end;
            if(close==std::string_view::npos)state.comment=true;
            continue;
        }
        if(c=='"') {
            std::size_t end=0;
            if(!finish_string(at+1,end))state.string=true;
            add(at,end,Kind::string);at=end;
            continue;
        }
        const bool after_word=at>0 && word_char(line[at-1]);
        if(!after_word && (digit(c) || (c=='.' && at+1<size && digit(line[at+1])))) {
            std::size_t end=at;
            if(c=='0' && at+1<size && (line[at+1]=='x' || line[at+1]=='X')) {
                end=at+2;while(end<size && hex_digit(line[end]))++end;
            } else {
                while(end<size && digit(line[end]))++end;
                if(end<size && line[end]=='.'){++end;while(end<size && digit(line[end]))++end;}
                if(end<size && (line[end]=='e' || line[end]=='E')) {
                    auto exponent=end+1;
                    if(exponent<size && (line[exponent]=='+' || line[exponent]=='-'))++exponent;
                    if(exponent<size && digit(line[exponent])){end=exponent;while(end<size && digit(line[end]))++end;}
                }
            }
            add(at,end,Kind::number);at=end;
            continue;
        }
        if(word_start(c) && !after_word) {
            std::size_t end=at;while(end<size && word_char(line[end]))++end;
            if(const auto* word=words ? words->find(line.substr(at,end-at)) : nullptr)add(at,end,word->kind,word->deprecated);
            at=end;
            continue;
        }
        ++at;
    }
    if(plain_start<size)spans.push_back({std::uint32_t(plain_start),std::uint32_t(size),Kind::plain,false});
    return spans;
}

}
