#include "radar.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace prism::radar {
namespace {
std::vector<std::string> name_forms(std::string_view display,std::string_view username) {
    std::vector<std::string> forms{normalize(display),normalize(username),normalize(std::string(display)+" "+std::string(username))};
    std::string token;
    const auto flush=[&] {if(!token.empty())forms.push_back(normalize(token));token.clear();};
    for(const char c:display) {
        if(std::string_view(" \t._-()[]{}").find(c)!=std::string_view::npos)flush();else token+=c;
    }
    flush();
    return forms;
}
// Restricted Damerau-Levenshtein distance; only used on short names and small thresholds.
int distance(const std::string& a,const std::string& b) {
    const std::size_t n=a.size(),m=b.size();
    std::vector<int> before(m+1),previous(m+1),current(m+1);
    for(std::size_t j=0;j<=m;++j)previous[j]=int(j);
    for(std::size_t i=1;i<=n;++i) {
        current[0]=int(i);
        for(std::size_t j=1;j<=m;++j) {
            current[j]=std::min({current[j-1]+1,previous[j]+1,previous[j-1]+(a[i-1]==b[j-1]?0:1)});
            if(i>1 && j>1 && a[i-1]==b[j-2] && a[i-2]==b[j-1])current[j]=std::min(current[j],before[j-2]+1);
        }
        before.swap(previous);previous.swap(current);
    }
    return previous[m];
}
bool fuzzy(const std::string& term,const std::vector<std::string>& forms,bool substrings) {
    if(term.empty())return false;
    for(const auto& form:forms) {
        if(form.empty())continue;
        if(form==term || (substrings && form.find(term)!=std::string::npos))return true;
        if(term.size()<4)continue;
        const int allowed=term.size()>=10?3:term.size()>=6?2:1;
        if(std::abs(int(form.size())-int(term.size()))<=allowed && distance(form,term)<=allowed)return true;
    }
    return false;
}
}

std::string normalize(std::string_view value) {
    std::string out;out.reserve(value.size());
    for(const unsigned char c:value)if(c>=0x80)out+=char(c);else if(std::isalnum(c))out+=char(std::tolower(c));
    return out;
}
bool matches_vip(std::string_view display,std::string_view username,const std::vector<std::string>& terms) {
    const auto forms=name_forms(display,username);
    return std::any_of(terms.begin(),terms.end(),[&](const std::string& t){return fuzzy(normalize(t),forms,false);});
}
bool matches_search(std::string_view display,std::string_view username,std::string_view query) {
    return fuzzy(normalize(query),name_forms(display,username),true);
}
bool add_term(std::vector<std::string>& terms,std::string term) {
    const auto first=term.find_first_not_of(" \t\r\n"),last=term.find_last_not_of(" \t\r\n");
    if(first==std::string::npos)return false;
    term=term.substr(first,last-first+1);
    const auto key=normalize(term);
    if(key.empty() || std::any_of(terms.begin(),terms.end(),[&](const std::string& t){return normalize(t)==key;}))return false;
    terms.push_back(std::move(term));
    return true;
}
Category categorize(bool vip,bool friend_,double meters) {
    return vip?Category::vip:friend_?Category::friends:meters<=near_meters?Category::nearby:Category::distant;
}
}
