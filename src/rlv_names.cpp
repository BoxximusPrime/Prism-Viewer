#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "rlv_names.h"
#include "session_teleport.h"
#include "string_utils.h"
#include <algorithm>
#include <windows.h>

namespace prism::rlv {
namespace {
using B=Behaviour;
// Crowds, long journeys and the map can bring any number. Past these whoever was around, or wherever the agent was, longest
// ago is forgotten; of the names the map has read, which have as much room of their own, the first ones known stay.
constexpr std::size_t max_people=2048,max_places=1024;
constexpr std::string_view stand_ins[]{
    "A stranger","Someone","Somebody","A passer-by","A visitor","An onlooker","A newcomer","A bystander","A quiet figure","A familiar face",
    "An unknown person","A guest","A silhouette","A wanderer","A traveller","A mysterious person","A blurry figure","A shadowy figure",
    "A local","A nameless face","A figure","A curious soul","A roamer","An unfamiliar face","A distant figure","A drifter","A veiled person",
    "A neighbour","An observer","A companion","A rambler","A person of note"};

constexpr std::string_view offline_directives[]{"near","region","parcel","mapped","read","called","tag","hover"};

// The character that begins at a byte, and how many bytes it takes; 0 for bytes that make none, taken one at a time.
struct Character { char32_t code=0; unsigned bytes=1; };
Character character(std::string_view text,std::size_t at) {
    const auto c=static_cast<unsigned char>(text[at]);
    if(c<0x80)return {c,1};
    const unsigned bytes=c>=0xc2 && c<0xe0 ? 2 : c>=0xe0 && c<0xf0 ? 3 : c>=0xf0 && c<0xf5 ? 4 : 0;
    if(!bytes || at+bytes>text.size())return {};
    char32_t code=c&(0x7fu>>bytes);
    for(unsigned i=1;i<bytes;++i) {
        const auto next=static_cast<unsigned char>(text[at+i]);
        if((next&0xc0)!=0x80)return {};
        code=code<<6|(next&63);
    }
    return {code,bytes};
}
// Every UTF-16 unit's lower case, whatever the machine's language. The C library's knows only ASCII: Prism sets no locale.
const std::vector<wchar_t>& lower_case() {
    static const auto made=[] {
        std::vector<wchar_t> all(0x10000),low;
        for(std::size_t i=0;i<all.size();++i)all[i]=wchar_t(i);
        low=all;
        if(LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_LOWERCASE,all.data(),int(all.size()),low.data(),int(low.size()),nullptr,nullptr,0)!=int(all.size()))low=all;
        low[0x3c2]=0x3c3; // the sigma that ends a word, which capitals don't tell apart
        return low;
    }();
    return made;
}
// Lower case, byte for byte as long as the text was, so that a place in it is a place in the text. Letters whose lower
// case takes another number of bytes stay as they are.
std::string fold(std::string_view text) {
    std::string out(text);
    for(std::size_t i=0;i<out.size();) {
        const auto [code,bytes]=character(text,i);
        if(code>='A' && code<='Z')out[i]=char(code+32);
        else if(bytes==2 || bytes==3) {
            const unsigned low=lower_case()[code];
            if(bytes==2 && low>=0x80 && low<0x800){out[i]=char(0xc0|low>>6);out[i+1]=char(0x80|(low&63));}
            else if(bytes==3 && low>=0x800){out[i]=char(0xe0|low>>12);out[i+1]=char(0x80|(low>>6&63));out[i+2]=char(0x80|(low&63));}
        }
        i+=bytes;
    }
    return out;
}
// Whether text can be looked for as a name: two characters or more, and a letter or digit among them. "I" is a word before
// it is a name, and a heart or three dots are in every other sign.
bool nameable(std::string_view text) {
    unsigned count=0;bool letter=false;
    for(std::size_t i=0;i<text.size();) {
        const auto [code,bytes]=character(text,i);i+=bytes;
        // Accents, joiners and the like belong to the character before.
        if((code>=0x300 && code<0x370) || (code>=0x200b && code<0x2010) || (code>=0xfe00 && code<0xfe10))continue;
        ++count;
        WORD type=0;const auto unit=wchar_t(code);
        if(code>=0x10000)letter|=code<0x1f000 || (code>=0x1f100 && code<0x1f200) || code>=0x20000; // letters in fancy styles; the rest are pictures
        else if((code>=0x2460 && code<0x2500) || (GetStringTypeW(CT_CTYPE1,&unit,1,&type) && (type&(C1_ALPHA|C1_DIGIT))))letter=true;
    }
    return count>1 && letter;
}
// Whether the character that begins, or ends, at a byte belongs to a word. Only letters of scripts that put spaces between
// words count: marks and symbols round a name ("*John*", also the fancy ones) end it, and a name in Chinese, Japanese or
// Korean may have more letters right beside it.
bool word_start(std::string_view text,std::size_t at) {
    const auto c=static_cast<unsigned char>(text[at]);
    if(c<0x80)return std::isalnum(c) || c=='_';
    return c>=0xc3 && c<=0xe1;
}
bool word_end(std::string_view text,std::size_t at) {
    while(at>0 && (static_cast<unsigned char>(text[at])&0xc0)==0x80)--at;
    return word_start(text,at);
}
bool begins(std::string_view text,std::string_view what) {
    return text.size()>=what.size() && std::ranges::equal(text.substr(0,what.size()),what,{},[](char c) {return c>='A' && c<='Z' ? char(c+32) : c;});
}
// Where an address that begins at a byte ends, as strings::linkify_slurls has it; that byte when none does.
std::size_t address_end(std::string_view text,std::size_t at) {
    const auto rest=text.substr(at);
    if(!begins(rest,"secondlife://") && !begins(rest,"http://") && !begins(rest,"https://"))return at;
    while(at<text.size() && !std::isspace(static_cast<unsigned char>(text[at])) && !std::string_view("<>\"'").contains(text[at]))++at;
    return at;
}
// How far a position said after a region's name goes: "/128/128/22", " (128, 128, 22)", " <128.0, 128.0, 22.0>".
std::size_t coordinates(std::string_view text,std::size_t at) {
    const auto start=at;
    const auto blanks=[&] {while(at<text.size() && text[at]==' ')++at;};
    const auto number=[&] {
        const auto from=at;if(at<text.size() && text[at]=='-')++at;
        while(at<text.size() && ((text[at]>='0' && text[at]<='9') || text[at]=='.'))++at;
        return at>from;
    };
    if(at<text.size() && text[at]=='/') {
        unsigned count=0;while(at<text.size() && text[at]=='/') {const auto before=at++;if(!number()){at=before;break;}++count;}
        return count>1 ? at : start;
    }
    blanks();if(at<text.size() && text[at]==','){++at;blanks();}
    if(at==text.size() || (text[at]!='(' && text[at]!='<'))return start;
    const char close=text[at++]=='(' ? ')' : '>';
    for(unsigned count=1;;++count) {
        blanks();if(!number())return start;
        blanks();if(at==text.size())return start;
        if(text[at]==close)return count>1 ? at+1 : start;
        if(text[at++]!=',')return start;
    }
}
}

Names::Names(Engine& engine,Access access):engine_(engine),access_(std::move(access)) {
    engine_.on_change([this](const Change& change) {
        switch(change.entry.behaviour) {
        case B::shownames: case B::shownametags: case B::shownearby: case B::showloc: case B::permissive:
        case B::showhovertext: case B::showhovertextall: case B::showhovertexthud: case B::showhovertextworld:
            // Nobody and nowhere stays known once nothing needs it.
            if(!wants_people())people_.clear();
            if(!wants_places())forget_places();
            changed(true);break;
        default: break;
        }
    });
}
void Names::update(Clock::time_point) {}
void Names::reset() {
    if(people_.empty() && places_.empty())return;
    people_.clear();forget_places();changed(true);
}
void Names::forget_places() {places_.clear();mapped_=0;}
void Names::changed(bool rules) {
    ++revision_;if(rules)++rules_;
    for(auto& terms:terms_)terms.reset();
}

Uuid Names::agent() const {return offline_agent_ ? *offline_agent_ : access_.agent ? access_.agent() : Uuid{};}
std::optional<std::string> Names::offline(std::string_view directive,std::string_view rest,const std::function<Uuid(std::string_view)>& object) {
    if(std::ranges::find(offline_directives,directive)==std::end(offline_directives))return {};
    offline_agent_=object("me");
    const auto space=rest.find(' ');
    const auto first=rest.substr(0,space),after=space==rest.npos ? std::string_view() : rest.substr(space+1);
    const auto yes=[](bool answer) {return std::string(answer ? "yes" : "no");};
    if(directive=="near") {
        const auto bar=after.find('|');
        meet(object(first),std::string(after.substr(0,bar)),bar==after.npos ? std::string() : std::string(after.substr(bar+1)));return "";
    }
    if(directive=="region" || directive=="parcel"){visit(directive=="region" ? Place::region : Place::parcel,std::string(rest));return "";}
    if(directive=="mapped") {
        const auto count=std::clamp(number(first).value_or(0),0.,4096.);
        for(unsigned i=1;i<=unsigned(count);++i)visit(Place::region,std::string(after)+' '+std::to_string(i),false);
        return "";
    }
    if(directive=="read")return '"'+filter(std::string(rest))+'"';
    if(directive=="called")return "around "+shown(object(first),"by name")+", in a list "+shown_elsewhere(object(first),"by name");
    if(directive=="tag")return yes(tag_shown(object(first),number(after).value_or(0)));
    const bool hud=first=="hud";const auto prim=hud ? after.substr(0,after.find(' ')) : first;
    if(!hover_shown(object(prim),hud))return "hidden";
    return '"'+filter_hover(std::string(hud ? after.substr(std::min(after.size(),prim.size()+1)) : after))+'"';
}

void Names::meet(const Uuid& person,const std::string& display,const std::string& username) {
    if(person==Uuid{} || (display.empty() && username.empty()) || !wants_people())return;
    const auto found=people_.find(person);
    if(found==people_.end()) {
        if(people_.size()>=max_people)people_.erase(std::ranges::min_element(people_,{},[](const auto& known) {return known.second.seen;}));
        people_.emplace(person,Person{display,username,++seen_});changed(false);return;
    }
    auto& known=found->second;known.seen=++seen_;
    // A name that has not come yet leaves the one known.
    if((display.empty() || display==known.display) && (username.empty() || username==known.username))return;
    if(!display.empty())known.display=display;
    if(!username.empty())known.username=username;
    changed(false);
}
void Names::visit(Place kind,const std::string& name,bool been) {
    if(!wants_places() || name.size()<2)return;
    auto key=fold(name);
    auto at=places_.find(key);
    if(at==places_.end()) {
        if(!been && mapped_>=max_places)return;
        at=places_.emplace(std::move(key),Known{kind}).first;++mapped_;changed(false);
    // A parcel may be named as its region is: the region's name then stands.
    } else if(kind==Place::region && at->second.kind!=kind){at->second.kind=kind;changed(false);}
    if(!been)return;
    at->second.seen=++seen_;
    if(at->second.been)return;
    at->second.been=true;--mapped_;
    if(places_.size()-mapped_>max_places)
        places_.erase(std::ranges::min_element(places_,{},[](const auto& known) {return known.second.been ? known.second.seen : ~std::uint64_t{};}));
}

bool Names::hidden(const Uuid& person) const {
    if(!engine_.held(B::shownames) || person==Uuid{} || engine_.allowed(B::shownames,person))return false;
    return agent()!=person;
}
std::string_view Names::stand_in(const Uuid& person) {
    std::uint32_t hash=2166136261u;for(const auto byte:person)hash=(hash^byte)*16777619u;
    return stand_ins[(hash>>8)%std::size(stand_ins)];
}
bool Names::tag_shown(const Uuid& person,double metres) const {
    if(!engine_.held(B::shownametags) || agent()==person)return true;
    const auto within=engine_.lowest(B::shownametags);
    if(!within || metres<*within)return true;
    // An exception frees the person from the plain form and from every distance.
    const auto entries=engine_.of(B::shownametags);
    return person!=Uuid{} && engine_.allowed(B::shownametags,person) &&
        std::ranges::any_of(entries,[&](const Entry* e) {return e->role==Role::exception && e->target==person;});
}
bool Names::hover_shown(const Uuid& prim,bool hud) const {
    return !engine_.held(B::showhovertextall) && !engine_.held(hud ? B::showhovertexthud : B::showhovertextworld) && !engine_.targeted(B::showhovertext,prim);
}

void Names::Terms::add(std::string_view text,std::string_view with,bool place) {
    while(text.starts_with(' '))text.remove_prefix(1);
    while(text.ends_with(' '))text.remove_suffix(1);
    if(!nameable(text))return;
    auto folded=fold(text);
    if(std::ranges::none_of(first[static_cast<unsigned char>(folded.front())],[&](std::uint32_t i) {return list[i].text==folded;})) {
        first[static_cast<unsigned char>(folded.front())].push_back(std::uint32_t(list.size()));
        list.push_back({std::move(folded),std::string(with),place});
    }
}
void Names::Terms::sort() {
    for(auto& bucket:first)std::ranges::sort(bucket,[&](std::uint32_t a,std::uint32_t b) {return list[a].text.size()>list[b].text.size();});
}
std::string Names::Terms::replace(std::string text) const {
    if(list.empty() || text.empty())return text;
    const auto folded=fold(text);
    std::string out;std::size_t kept=0;
    for(std::size_t at=0;at<folded.size();) {
        // An address must go on opening what it opened: a name in it stays. An app link holds ids, and what it shows is
        // named where it is drawn; a link to a hidden place is gone already (without_links).
        if(folded[at]=='s' || folded[at]=='h')if(const auto end=address_end(folded,at);end>at){at=end;continue;}
        const Term* found=nullptr;
        const auto& bucket=first[static_cast<unsigned char>(folded[at])];
        if(!bucket.empty()) {
            const bool inside=at>0 && word_start(folded,at) && word_end(folded,at-1);
            if(!inside)for(const auto i:bucket) {
                const auto& term=list[i];const auto end=at+term.text.size();
                if(folded.compare(at,term.text.size(),term.text))continue;
                if(end<folded.size() && word_end(folded,end-1) && word_start(folded,end))continue;
                found=&term;break;
            }
        }
        if(!found){++at;continue;}
        out.append(text,kept,at-kept);out+=found->with;
        at+=found->text.size();
        if(found->place)at=coordinates(folded,at);
        kept=at;
    }
    if(!kept)return text;
    return out.append(text,kept);
}
const Names::Terms& Names::terms(bool hover) const {
    auto& made=terms_[hover];
    if(made)return *made;
    made=std::make_unique<Terms>();
    const auto self=agent();
    // Every way a name is written: the display name, "john.doe", "John Doe", and without a last name "john", "John Resident".
    const auto forms=[](const Person& person) {
        std::vector<std::string> out{person.display,person.username};
        if(auto name=person.username;!name.empty()) {
            const auto split=name.find_first_of(". ");
            if(split==name.npos || fold(name).substr(split+1)=="resident") {const auto first=name.substr(0,split);out.push_back(first);out.push_back(first+" Resident");}
            else {name[split]=name[split]=='.' ? ' ' : '.';out.push_back(std::move(name));}
        }
        return out;
    };
    std::vector<std::string> own;
    if(const auto me=people_.find(self);me!=people_.end())for(const auto& form:forms(me->second))own.push_back(fold(form));
    const bool nearby=hover && nearby_hidden();
    for(const auto& [id,person]:people_) {
        if(id==self || (!nearby && !hidden(id)))continue;
        for(const auto& form:forms(person))if(std::ranges::find(own,fold(form))==own.end())made->add(form,nearby ? std::string_view{} : stand_in(id),false);
    }
    if(place_hidden())for(const auto& [name,known]:places_)made->add(name,known.kind==Place::region ? hidden_region : hidden_parcel,true);
    made->sort();
    return *made;
}
// "secondlife://Region/128/128/22", its web forms and "secondlife:///app/teleport/Region/...": the whole link goes, since
// it holds the position too, also one that is not quite right: Terms::replace leaves names in addresses alone. A link to
// somewhere the person has not been is no secret and stays.
std::string Names::without_links(std::string text) const {
    if(!place_hidden() || text.find("://")==text.npos)return text;
    std::string out;std::size_t kept=0;
    for(std::size_t at=0;at<text.size();) {
        auto end=address_end(text,at);
        if(end==at){++at;continue;}
        end=std::min(end,text.find(']',at));
        auto url=std::string_view(text).substr(at,end-at);
        while(!url.empty() && std::string_view(".,;!?)").contains(url.back()))url.remove_suffix(1);
        const auto place_of=[](std::string_view link) {
            auto place=session::parse_slurl(link);
            if(!place)if(const auto app=strings::parse_app_link(link);app && app->kind==strings::AppLink::Kind::location)place=session::parse_slurl(app->location);
            return place;
        };
        auto place=place_of(url);
        // With a position that can't be read: by the region alone.
        for(auto part=url;!place && part.contains('/');){part=part.substr(0,part.rfind('/'));place=place_of(part);}
        auto cut=at;
        if(place) {
            if(places_.contains(fold(place->region)))cut=at+url.size();
            // Scripts often leave the blanks of a region's name as they are, and the address ends in the middle of it.
            const auto name=text.rfind('/',end-1)+1;const auto said=fold(std::string_view(text).substr(name,256));
            for(const auto& [known,what]:places_)
                if(name+known.size()>std::max(end,cut) && known.contains(' ') && said.starts_with(known) &&
                   (said.size()==known.size() || !word_end(said,known.size()-1) || !word_start(said,known.size())))
                    cut=coordinates(text,name+known.size());
        }
        if(cut>at){out.append(text,kept,at-kept);out+=hidden_region;kept=cut;}
        at=std::max(end,cut);
    }
    if(!kept)return text;
    return out.append(text,kept);
}
std::string Names::filter(std::string text) const {
    if(!filters())return text;
    return terms(false).replace(without_links(std::move(text)));
}
std::string Names::filter_hover(std::string text) const {
    if(!nearby_hidden())return filter(std::move(text));
    return terms(true).replace(without_links(std::move(text)));
}
}
