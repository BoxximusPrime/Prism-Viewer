#include "string_utils.h"
#include "session_teleport.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <string>
#include <vector>

namespace prism::strings {
std::string account_age(std::string_view born,std::chrono::sys_days today) {
    int year=0,month=0,day=0;
    const std::string text(born.substr(0,10));
    if(std::sscanf(text.c_str(),"%d-%d-%d",&year,&month,&day)!=3 && std::sscanf(text.c_str(),"%d/%d/%d",&month,&day,&year)!=3)return {};
    const std::chrono::year_month_day date{std::chrono::year(year),std::chrono::month(unsigned(month)),std::chrono::day(unsigned(day))};
    if(!date.ok() || std::chrono::sys_days(date)>today)return {};
    const std::chrono::year_month_day now{today};
    int months=(int(now.year())-year)*12+int(unsigned(now.month()))-month;
    if(unsigned(now.day())<unsigned(day))--months; // the month is not complete until its day comes round again
    const auto plural=[](int count,const char* unit){return std::to_string(count)+" "+unit+(count==1 ? "" : "s");};
    if(months>=12)return plural(months/12,"year")+(months%12 ? ", "+plural(months%12,"month") : std::string());
    if(months>0)return plural(months,"month");
    const int days=(today-std::chrono::sys_days(date)).count();
    return days>0 ? plural(days,"day") : std::string("Today");
}
namespace {
void escape(std::string& out,std::string_view text) {
    for(char c:text) switch(c) {
        case '&':out+="&amp;";break;
        case '<':out+="&lt;";break;
        case '>':out+="&gt;";break;
        case '{':out+="&#123;";break;
        case '}':out+="&#125;";break;
        case '\"':out+="&quot;";break;
        case '\'':out+="&#39;";break;
        default:out+=c;
    }
}
bool starts(std::string_view value,std::string_view prefix) {
    return value.size()>=prefix.size() && session::same_region_name(value.substr(0,prefix.size()),prefix);
}
bool delimiter(char c) {return std::isspace(static_cast<unsigned char>(c)) || std::string_view("<>\"'").find(c)!=std::string_view::npos;}
}
std::string format_integer_with_commas(std::int64_t value)
{
    auto digits=std::to_string(value);
    const std::size_t sign_length=value<0 ? 1 : 0;
    for (auto pos=digits.size(); pos>sign_length+3;) {
        pos-=3;
        digits.insert(pos,1,',');
    }
    return digits;
}

std::optional<session::Uuid> slurl_avatar(std::string_view url) {
    constexpr std::string_view prefix="secondlife:///app/agent/";
    if(!starts(url,prefix))return {};
    url.remove_prefix(prefix.size());
    if(url.size()!=42 || url.substr(36)!="/about")return {};
    auto id=session::parse_uuid(url.substr(0,36));return id && *id!=session::Uuid{}?id:std::nullopt;
}
namespace {
std::string lower_ascii(std::string_view value) {
    std::string out(value);for(auto& c:out)c=char(std::tolower(static_cast<unsigned char>(c)));return out;
}
std::optional<std::string> percent_decode(std::string_view value) {
    std::string out;
    for(std::size_t i=0;i<value.size();++i) {
        auto c=static_cast<unsigned char>(value[i]);
        if(c=='%') {
            if(i+2>=value.size() || !std::isxdigit(static_cast<unsigned char>(value[i+1])) || !std::isxdigit(static_cast<unsigned char>(value[i+2])))return {};
            c=static_cast<unsigned char>(std::stoi(std::string(value.substr(i+1,2)),nullptr,16));i+=2;
        }
        if(c<32 || c==127)return {};
        out+=char(c);
    }
    return out;
}
std::optional<std::string> location_slurl(std::string_view path) {
    if(path.empty())return {};
    std::string location="secondlife://";location+=path;
    if(!session::parse_slurl(location))return {};
    return location;
}
}
std::optional<AppLink> parse_app_link(std::string_view url) {
    constexpr std::string_view prefix="secondlife:///app/";
    if(url.size()>2048 || !starts(url,prefix))return {};
    url.remove_prefix(prefix.size());
    const auto query_at=url.find_first_of("?#");
    const auto path=url.substr(0,query_at);
    auto query=query_at==std::string_view::npos || url[query_at]=='#' ? std::string_view{} : url.substr(query_at+1);
    query=query.substr(0,query.find('#'));
    std::vector<std::string_view> parts;
    for(std::size_t at=0;at<=path.size();) {
        const auto slash=std::min(path.find('/',at),path.size());
        parts.push_back(path.substr(at,slash-at));at=slash+1;
    }
    while(!parts.empty() && parts.back().empty())parts.pop_back();
    if(parts.empty())return {};
    const auto command=lower_ascii(parts[0]);
    const auto id=[&](std::size_t i){auto value=i<parts.size()?session::parse_uuid(parts[i]):std::nullopt;return value && *value!=session::Uuid{}?value:std::nullopt;};
    AppLink link;
    if(command=="agent") {
        static constexpr std::string_view actions[]{"about","completename","displayname","im","inspect","legacyname","mention","offerteleport","pay","requestfriend","mute","unmute","username"};
        const auto agent=id(1);if(!agent || parts.size()!=3)return {};
        const auto action=lower_ascii(parts[2]);
        if(std::find(std::begin(actions),std::end(actions),action)==std::end(actions))return {};
        link.id=*agent;link.action=action;return link;
    }
    if(command=="group") {
        const auto group=id(1);if(!group || parts.size()!=3)return {};
        const auto action=lower_ascii(parts[2]);if(action!="about" && action!="inspect")return {};
        link.kind=AppLink::Kind::group;link.id=*group;link.action=action;return link;
    }
    if(command=="maptrackavatar" || command=="sharewithavatar" || command=="voicecallavatar") {
        const auto agent=id(1);if(!agent || parts.size()!=2)return {};
        link.id=*agent;link.action=command=="maptrackavatar"?"map":command=="sharewithavatar"?"share":"voice";return link;
    }
    if(command=="worldmap") {
        if(parts.size()<2)return {};
        auto location=location_slurl(path.substr(parts[1].data()-path.data()));if(!location)return {};
        link.kind=AppLink::Kind::location;link.location=std::move(*location);return link;
    }
    if(command=="objectim") {
        const auto object=id(1);if(!object || parts.size()!=2)return {};
        link.kind=AppLink::Kind::object;link.id=*object;
        for(std::size_t at=0;at<query.size();) {
            const auto amp=std::min(query.find('&',at),query.size());
            const auto pair=query.substr(at,amp-at);at=amp+1;
            const auto equals=pair.find('=');if(equals==std::string_view::npos)continue;
            const auto key=lower_ascii(pair.substr(0,equals));auto value=percent_decode(pair.substr(equals+1));
            if(!value)continue;
            if(key=="name" && value->size()<=255)link.name=std::move(*value);
            else if(key=="slurl")if(auto location=location_slurl(*value))link.location=std::move(*location);
        }
        return link;
    }
    link.kind=AppLink::Kind::window;
    if(command=="inventory" && ((parts.size()==2 && lower_ascii(parts[1])=="show") || (parts.size()==3 && id(1) && (lower_ascii(parts[2])=="select" || lower_ascii(parts[2])=="show"))))
        {link.action="inventory";if(parts.size()==3)link.id=*id(1);return link;}
    if(command=="appearance" && parts.size()==2 && lower_ascii(parts[1])=="show"){link.action="outfits";return link;}
    if(command=="openfloater" && parts.size()==2) {
        const auto floater=lower_ascii(parts[1]);
        if(floater=="inventory"){link.action="inventory";return link;}
        if(floater=="preferences"){link.action="settings";return link;}
        if(floater=="people"){link.action="people";return link;}
    }
    return {};
}
bool web_url(std::string_view url) {
    std::string_view rest;
    if(starts(url,"https://"))rest=url.substr(8);else if(starts(url,"http://"))rest=url.substr(7);else return false;
    if(url.size()>2048)return false;
    for(char c:url) {
        const auto u=static_cast<unsigned char>(c);
        if(u<=0x20 || u==0x7f || std::string_view("\"'<>\\`").find(c)!=std::string_view::npos)return false;
    }
    const auto host=rest.substr(0,rest.find_first_of("/?#"));
    // "https://secondlife.com@other.example/" reads as the first name and opens the second, so an address with sign-in
    // details before the host is not a link at all. The reference viewer links it.
    if(host.find('@')!=std::string_view::npos)return false;
    return std::any_of(host.begin(),host.end(),[](char c){return std::isalnum(static_cast<unsigned char>(c))!=0;});
}
namespace {
// Characters that read as a dot, colon, slash or h, and ones that take no room, as the plain character: the reference
// viewer's list (SL-15243) and the other zero-width characters.
struct Lookalike {std::string_view from,to;};
constexpr Lookalike lookalikes[]{
    {"\xE2\x80\x8B",""},{"\xE2\x80\x8C",""},{"\xE2\x80\x8D",""},{"\xE2\x81\xA0",""},{"\xEF\xBB\xBF",""},{"\xC2\xAD",""},
    {"\xE2\x80\xA4","."},{"\xEF\xB9\x92","."},{"\xEF\xBC\x8E","."},{"\xD7\x85","."},
    {"\xCB\x90",":"},{"\xEF\xBC\x9A",":"},{"\xE2\x88\xB6",":"},{"\xEF\xB9\x95",":"},
    {"\xEF\xBC\x8F","/"},{"\xD2\xBA","h"},{"\xD2\xBB","h"}};
std::string plain_label(std::string_view label) {
    std::string out;out.reserve(label.size());
    for(std::size_t at=0;at<label.size();) {
        const auto* found=std::find_if(std::begin(lookalikes),std::end(lookalikes),[&](const Lookalike& l){return label.substr(at,l.from.size())==l.from;});
        if(found!=std::end(lookalikes)) {out+=found->to;at+=found->from.size();}
        else out+=char(std::tolower(static_cast<unsigned char>(label[at++])));
    }
    return out;
}
// Shaped like a host name: parts joined by dots, the last one letters only ("secondlife.com", not "v1.2").
bool host_shaped(std::string_view word) {
    const auto dot=word.rfind('.');
    if(dot==std::string_view::npos || dot==0 || word.find("..")!=std::string_view::npos)return false;
    const auto last=word.substr(dot+1);
    return last.size()>=2 && (last.starts_with("xn--") ||
        std::all_of(last.begin(),last.end(),[](char c){const auto u=static_cast<unsigned char>(c);return u>=0x80 || std::isalpha(u)!=0;}));
}
// Whether a labelled link's label reads as an address other than the one the link opens, as in
// "[https://other.example https://secondlife.com]". The reference viewer drops such a label when it holds a URL, "www."
// or one of a few endings. For a web link this takes any host-shaped word, because a lookalike site can end in
// anything, and lets through a label naming the link's own host. Links that open inside the viewer (places, people)
// keep the reference viewer's test: their labels are names, and account names have dots in them.
bool label_imitates_link(std::string_view label,std::string_view url,bool web) {
    const auto text=plain_label(label);
    std::string real;
    if(web) {
        auto host=url.substr(url.find("://")+3);host=host.substr(0,host.find_first_of("/?#:"));
        real=plain_label(host);if(real.starts_with("www."))real.erase(0,4);
        while(!real.empty() && real.back()=='.')real.pop_back();
    }
    const auto host_char=[](char c){const auto u=static_cast<unsigned char>(c);return u>=0x80 || std::isalnum(u) || c=='-' || c=='.';};
    for(std::size_t at=0;at<text.size();) {
        if(!host_char(text[at])){++at;continue;}
        auto end=at;while(end<text.size() && host_char(text[end]))++end;
        auto word=std::string_view(text).substr(at,end-at);
        const bool scheme=at>=3 && std::string_view(text).substr(at-3,3)=="://";
        at=end;
        while(!word.empty() && (word.front()=='.' || word.front()=='-'))word.remove_prefix(1);
        while(!word.empty() && (word.back()=='.' || word.back()=='-'))word.remove_suffix(1);
        const bool www=word.starts_with("www.");if(www)word.remove_prefix(4);
        if(web ? (scheme || www || host_shaped(word)) && word!=real :
                 scheme || www || word.ends_with(".com") || word.ends_with(".net") || word.ends_with(".org") || word.ends_with(".edu"))return true;
    }
    return false;
}
}
std::string linkify_slurls(std::string_view text,const LinkNameLookup& names,bool* pending,const LandmarkNameLookup& landmarks) {
    std::string result;result.reserve(text.size());std::size_t plain=0;
    // SLURLs show their region (or the URL for avatars); other web URLs show the URL itself.
    const auto emit=[&](std::size_t from,std::string_view url,std::optional<std::string_view> label,std::size_t resume) {
        if(url.size()>2048)return false;
        const auto location=session::parse_slurl(url);
        const auto app=location?std::nullopt:parse_app_link(url);
        if(!location && !app && !web_url(url))return false;
        // A label posing as another address is not used: the address then gets linked as itself, as any bare one is.
        if(label && label_imitates_link(*label,url,!location && !app))return false;
        std::string shown;
        if(label)shown=*label;
        else if(location)shown=location->region;
        else if(app && app->kind==AppLink::Kind::agent && names) {
            if(const auto name=names(app->id)) {
                const auto& display=name->display.empty()?name->username:name->display;
                const auto complete=name->display.empty() || name->username.empty()?display:name->display+" ("+name->username+")";
                // The legacy name is the username as "First Last", with Resident for one-word names.
                const auto legacy=[&] {
                    if(name->username.empty())return display;
                    std::string out=name->username;const auto dot=out.find('.');
                    if(dot==std::string::npos)out+=" resident";else out[dot]=' ';
                    for(std::size_t i=0;i<out.size();++i)if(i==0 || out[i-1]==' ')out[i]=char(std::toupper(static_cast<unsigned char>(out[i])));
                    return out;
                };
                shown=app->action=="displayname"?display:app->action=="username"?(name->username.empty()?display:name->username):
                      app->action=="legacyname"?legacy():app->action=="mention"?"@"+display:complete;
            } else {shown="Loading...";if(pending)*pending=true;}
        }
        else if(app && app->kind==AppLink::Kind::window && app->action=="inventory" && app->id!=session::Uuid{} && landmarks && landmarks(app->id))shown=*landmarks(app->id);
        else if(app && app->kind==AppLink::Kind::object && !app->name.empty())shown=app->name;
        else if(app && app->kind==AppLink::Kind::location)shown=session::parse_slurl(app->location)->region;
        else shown=url;
        escape(result,text.substr(plain,from-plain));result+="<a class=\"slurl-link\" href=\"";escape(result,url);result+="\">";
        escape(result,shown);result+="</a>";plain=resume;return true;
    };
    for(std::size_t at=0;at<text.size();) {
        // Labelled links, as in the SL viewer: [https://example.com Some label] or [secondlife://Region/1/2/3 Label].
        if(text[at]=='[' && (starts(text.substr(at+1),"secondlife://") || starts(text.substr(at+1),"https://") || starts(text.substr(at+1),"http://"))) {
            auto url_end=at+1;while(url_end<text.size() && !std::isspace(static_cast<unsigned char>(text[url_end])) && text[url_end]!=']')++url_end;
            const auto close=text.find(']',url_end);
            if(url_end<text.size() && (text[url_end]==' ' || text[url_end]=='\t') && close!=std::string_view::npos) {
                auto label=text.substr(url_end,close-url_end);
                while(!label.empty() && std::isspace(static_cast<unsigned char>(label.front())))label.remove_prefix(1);
                while(!label.empty() && std::isspace(static_cast<unsigned char>(label.back())))label.remove_suffix(1);
                if(!label.empty() && label.size()<=512 && label.find_first_of("\r\n[")==std::string_view::npos &&
                   emit(at,text.substr(at+1,url_end-at-1),label,close+1)) {at=close+1;continue;}
            }
        }
        const bool boundary=at==0 || delimiter(text[at-1]) || std::string_view("([{").find(text[at-1])!=std::string_view::npos;
        const auto tail=text.substr(at);
        if(!boundary || !(starts(tail,"secondlife://") || starts(tail,"https://") || starts(tail,"http://"))){++at;continue;}
        auto end=at;while(end<text.size() && !delimiter(text[end]))++end;
        if(end-at>2048){at=end;continue;}
        auto trimmed=end;
        while(trimmed>at) {
            const char last=text[trimmed-1];const auto candidate=text.substr(at,trimmed-at);
            const bool punctuation=std::string_view(".,;!?").find(last)!=std::string_view::npos;
            const auto closing=std::string_view(")]}").find(last);
            const bool unmatched=closing!=std::string_view::npos && std::count(candidate.begin(),candidate.end(),last)>std::count(candidate.begin(),candidate.end(),std::string_view("([{")[closing]);
            if(!punctuation && !unmatched)break;--trimmed;
        }
        emit(at,text.substr(at,trimmed-at),std::nullopt,trimmed);
        at=end;
    }
    escape(result,text.substr(plain));return result;
}
}
