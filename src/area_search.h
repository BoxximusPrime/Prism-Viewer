// Area Search (World menu, ui_area_search.cpp): the world's linkset roots near the agent, and the query its search box
// takes. A query is words, "quoted phrases", AND / OR / NOT and parentheses (AND is implied between neighbours); each
// word or phrase matches anywhere in an object's name or description. Fuzzy matching also lets a word of four or more
// letters match a word within one edit (two from eight letters; a swap of neighbours counts as one). Phrases stay exact.
// Bounded so no query can cost much: 1024 characters, 128 tokens, 64 terms, 16 levels of parentheses.
#pragma once
#include "scene.h"
#include "session_messages.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace prism::area_search {
// A linkset root in the world (not worn, not an avatar), as the scene has it.
struct Object {
    SelectionKey key;
    session::CommerceObject root;
    float metres=0;           // from the agent
    std::uint32_t flags=0;    // the simulator's UpdateFlags for the root
};

// UTF-8 to lower-case code points, what queries and fields are compared as. Bytes that are not UTF-8 count as themselves.
inline std::u32string fold(std::string_view text) {
    std::u32string out;out.reserve(text.size());
    for(std::size_t i=0;i<text.size();) {
        const auto c=static_cast<unsigned char>(text[i]);
        char32_t code=c;std::size_t length=1;
        if(c>=0xf0 && c<0xf8){code=c&7;length=4;}else if(c>=0xe0){code=c&15;length=3;}else if(c>=0xc0){code=c&31;length=2;}
        if(length>1) {
            if(i+length>text.size()){code=c;length=1;}
            else for(std::size_t k=1;k<length;++k){
                const auto next=static_cast<unsigned char>(text[i+k]);
                if((next&0xc0)!=0x80){code=c;length=1;break;}
                code=(code<<6)|(next&0x3f);
            }
        }
        i+=length;
        out.push_back(code<0x10000 ? char32_t(std::towlower(wint_t(code))) : code);
    }
    return out;
}

class Query {
public:
    // The query and the fields matched must both be fold()ed.
    bool parse(const std::u32string& query) {
        valid_=false;empty_=false;root_=-1;tokens_.clear();nodes_.clear();position_=0;nesting_=0;
        if(!lex(query))return false;
        if(tokens_.empty()){empty_=true;valid_=true;return true;}
        root_=parse_or();
        if(root_<0 || position_!=tokens_.size()){nodes_.clear();return false;}
        valid_=true;return true;
    }
    bool matches(const std::u32string& name,const std::u32string& description,bool fuzzy) const {
        return valid_ && (empty_ || evaluate(root_,name,description,fuzzy));
    }
    bool valid() const {return valid_;}
    bool empty() const {return empty_;}
private:
    enum class TokenKind {term,phrase,and_,or_,not_,left,right};
    enum class NodeKind {term,phrase,not_,and_,or_};
    struct Token {TokenKind kind;std::u32string value;};
    struct Node {NodeKind kind;std::u32string value;int left=-1,right=-1;};
    static constexpr std::size_t max_chars=1024,max_tokens=128,max_terms=64,max_nesting=16;
    static constexpr int max_nodes=256;
    bool valid_=false,empty_=false;int root_=-1;std::size_t position_=0,nesting_=0;
    std::vector<Token> tokens_;std::vector<Node> nodes_;

    static bool space(char32_t c) {return c==U' ' || c==U'\t' || c==U'\n' || c==U'\r' || c==U'\f' || c==U'\v';}
    bool add_token(TokenKind kind,std::u32string value={}) {
        if(tokens_.size()>=max_tokens)return false;
        tokens_.push_back({kind,std::move(value)});return true;
    }
    bool lex(const std::u32string& q) {
        if(q.size()>max_chars)return false;
        std::size_t terms=0;
        for(std::size_t i=0;i<q.size();) {
            const char32_t c=q[i];
            if(space(c)){++i;continue;}
            if(c==U'(' || c==U')'){if(!add_token(c==U'(' ? TokenKind::left : TokenKind::right))return false;++i;continue;}
            if(c==U'"') {
                ++i;std::u32string phrase;bool closed=false;
                while(i<q.size()) {
                    if(q[i]==U'\\' && i+1<q.size() && (q[i+1]==U'"' || q[i+1]==U'\\')){phrase.push_back(q[i+1]);i+=2;}
                    else if(q[i]==U'"'){++i;closed=true;break;}
                    else phrase.push_back(q[i++]);
                }
                if(!closed || phrase.empty() || (i<q.size() && !space(q[i]) && q[i]!=U'(' && q[i]!=U')'))return false;
                if(++terms>max_terms || !add_token(TokenKind::phrase,std::move(phrase)))return false;
                continue;
            }
            std::u32string word;
            while(i<q.size() && !space(q[i]) && q[i]!=U'(' && q[i]!=U')' && q[i]!=U'"')word.push_back(q[i++]);
            if(word.empty() || (i<q.size() && q[i]==U'"'))return false;
            TokenKind kind=TokenKind::term;
            if(word==U"and")kind=TokenKind::and_;else if(word==U"or")kind=TokenKind::or_;else if(word==U"not")kind=TokenKind::not_;
            else if(++terms>max_terms)return false;
            if(!add_token(kind,kind==TokenKind::term ? std::move(word) : std::u32string{}))return false;
        }
        return true;
    }
    bool starts_unary() const {
        if(position_>=tokens_.size())return false;
        const auto k=tokens_[position_].kind;
        return k==TokenKind::term || k==TokenKind::phrase || k==TokenKind::not_ || k==TokenKind::left;
    }
    int add_node(NodeKind kind,const std::u32string& value={},int left=-1,int right=-1) {
        if(nodes_.size()>=std::size_t(max_nodes))return -1;
        nodes_.push_back({kind,value,left,right});return int(nodes_.size()-1);
    }
    int parse_or() {
        int left=parse_and();if(left<0)return -1;
        while(position_<tokens_.size() && tokens_[position_].kind==TokenKind::or_) {
            ++position_;const int right=parse_and();
            if(right<0 || (left=add_node(NodeKind::or_,{},left,right))<0)return -1;
        }
        return left;
    }
    int parse_and() {
        int left=parse_unary();if(left<0)return -1;
        while(position_<tokens_.size()) {
            if(tokens_[position_].kind==TokenKind::and_)++position_;
            else if(!starts_unary())break;
            const int right=parse_unary();
            if(right<0 || (left=add_node(NodeKind::and_,{},left,right))<0)return -1;
        }
        return left;
    }
    int parse_unary() {
        if(position_<tokens_.size() && tokens_[position_].kind==TokenKind::not_) {
            ++position_;const int child=parse_unary();
            return child<0 ? -1 : add_node(NodeKind::not_,{},child);
        }
        if(position_>=tokens_.size())return -1;
        const Token& token=tokens_[position_++];
        if(token.kind==TokenKind::term)return add_node(NodeKind::term,token.value);
        if(token.kind==TokenKind::phrase)return add_node(NodeKind::phrase,token.value);
        if(token.kind!=TokenKind::left || ++nesting_>max_nesting)return -1;
        const int child=parse_or();--nesting_;
        if(child<0 || position_>=tokens_.size() || tokens_[position_].kind!=TokenKind::right)return -1;
        ++position_;return child;
    }
    bool evaluate(int index,const std::u32string& name,const std::u32string& description,bool fuzzy) const {
        const Node& node=nodes_[std::size_t(index)];
        switch(node.kind) {
        case NodeKind::term:return term_matches(node.value,name,fuzzy) || term_matches(node.value,description,fuzzy);
        case NodeKind::phrase:return name.find(node.value)!=std::u32string::npos || description.find(node.value)!=std::u32string::npos;
        case NodeKind::not_:return !evaluate(node.left,name,description,fuzzy);
        case NodeKind::and_:return evaluate(node.left,name,description,fuzzy) && evaluate(node.right,name,description,fuzzy);
        case NodeKind::or_:return evaluate(node.left,name,description,fuzzy) || evaluate(node.right,name,description,fuzzy);
        }
        return false;
    }
    static bool word_char(char32_t c) {return (c>=U'a' && c<=U'z') || (c>=U'A' && c<=U'Z') || (c>=U'0' && c<=U'9') || c>=U'\u0080';}
    // Optimal string alignment distance, banded: whether it is `limit` or less.
    static bool within(const std::u32string& a,const std::u32string& b,std::size_t limit) {
        const std::size_t n=a.size(),m=b.size();
        if(n>m+limit || m>n+limit)return false;
        const int inf=int(limit+1);
        std::vector<int> previous(m+1,inf),current(m+1,inf),before(m+1,inf);
        for(std::size_t c=0;c<=m && c<=limit;++c)previous[c]=int(c);
        for(std::size_t r=1;r<=n;++r) {
            std::fill(current.begin(),current.end(),inf);
            if(r<=limit)current[0]=int(r);
            const std::size_t first=r>limit ? r-limit : 1,last=std::min(m,r+limit);
            for(std::size_t c=first;c<=last;++c) {
                const int substitution=a[r-1]==b[c-1] ? 0 : 1;
                current[c]=std::min(std::min(current[c-1]+1,previous[c]+1),previous[c-1]+substitution);
                if(r>1 && c>1 && a[r-1]==b[c-2] && a[r-2]==b[c-1])current[c]=std::min(current[c],before[c-2]+1);
            }
            before.swap(previous);previous.swap(current);
        }
        return previous[m]<=int(limit);
    }
    static bool fuzzy_word(const std::u32string& term,const std::u32string& field) {
        const std::size_t limit=term.size()>=8 ? 2 : 1;
        for(std::size_t start=0;start<field.size();) {
            while(start<field.size() && !word_char(field[start]))++start;
            std::size_t end=start;while(end<field.size() && word_char(field[end]))++end;
            if(end>start && within(term,field.substr(start,end-start),limit))return true;
            start=end;
        }
        return false;
    }
    static bool term_matches(const std::u32string& term,const std::u32string& field,bool fuzzy) {
        if(field.find(term)!=std::u32string::npos)return true;
        return fuzzy && term.size()>=4 && fuzzy_word(term,field);
    }
};
}
