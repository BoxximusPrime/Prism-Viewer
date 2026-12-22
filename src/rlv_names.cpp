#include "rlv_names.h"
#include "session_teleport.h"
#include "string_utils.h"
#include <algorithm>
#include <cwctype>

namespace prism::rlv {
namespace {
using B=Behaviour;
// Scripts and crowds can bring any number: past these the first ones known stay.
constexpr std::size_t max_people=2048,max_places=1024;
constexpr std::string_view stand_ins[]{
    "A stranger","Someone","Somebody","A passer-by","A visitor","An onlooker","A newcomer","A bystander","A quiet figure","A familiar face",
    "An unknown person","A guest","A silhouette","A wanderer","A traveller","A mysterious person","A blurry figure","A shadowy figure",
    "A local","A nameless face","A figure","A curious soul","A roamer","An unfamiliar face","A distant figure","A drifter","A veiled person",
    "A neighbour","An observer","A companion","A rambler","A person of note"};

constexpr std::string_view offline_directives[]{"near","region","parcel","read","called","tag","hover"};

// Lower case, byte for byte as long as the text was, so that a place in it is a place in the text. Letters whose lower
// case takes another number of bytes stay as they are.
std::string fold(std::string_view text) {
    std::string out(text);
    for(std::size_t i=0;i<out.size();++i) {
        const auto c=static_cast<unsigned char>(out[i]);
        if(c>='A' && c<='Z'){out[i]=char(c+32);continue;}
        if(c>=0xc3 && c<0xe0 && i+1<out.size()) {
            const auto next=static_cast<unsigned char>(out[i+1]);
            if((next&0xc0)!=0x80)continue;
            const auto low=unsigned(std::towlower(wint_t((c&31)<<6|(next&63))));
            if(low>=0x80 && low<0x800){out[i]=char(0xc0|low>>6);out[i+1]=char(0x80|(low&63));}
            ++i;
        }
    }
    return out;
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
            if(!wants_places())places_.clear();
            changed(true);break;
        default: break;
        }
    });
}
void Names::update(Clock::time_point) {}
void Names::reset() {
    if(people_.empty() && places_.empty())return;
    people_.clear();places_.clear();changed(true);
}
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
        if(people_.size()>=max_people)return;
        people_.emplace(person,Person{display,username});changed(false);return;
    }
    // A name that has not come yet leaves the one known.
    Person now{display.empty() ? found->second.display : display,username.empty() ? found->second.username : username};
    if(now!=found->second){found->second=std::move(now);changed(false);}
}
void Names::visit(Place kind,const std::string& name) {
    if(!wants_places() || name.size()<2 || places_.size()>=max_places)return;
    // A parcel may be named as its region is: the region's name then stands.
    const auto [at,added]=places_.try_emplace(fold(name),kind);
    if(added)changed(false);
    else if(kind==Place::region && at->second!=kind){at->second=kind;changed(false);}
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
    if(text.size()<2)return; // "I" is a word before it is a name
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
        // An app link holds ids, and what it shows is named where it is drawn.
        if(folded[at]=='s' && std::string_view(folded).substr(at).starts_with("secondlife:///app/")) {
            while(at<folded.size() && !std::isspace(static_cast<unsigned char>(folded[at])) && folded[at]!=']')++at;
            continue;
        }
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
    if(place_hidden())for(const auto& [name,kind]:places_)made->add(name,kind==Place::region ? hidden_region : hidden_parcel,true);
    made->sort();
    return *made;
}
// "secondlife://Region/128/128/22", its web forms and "secondlife:///app/teleport/Region/...": the whole link goes, since
// it holds the position too. A link to somewhere the person has not been is no secret and stays.
std::string Names::without_links(std::string text) const {
    if(!place_hidden() || text.find("://")==text.npos)return text;
    std::string out;std::size_t kept=0;
    for(std::size_t at=0;at<text.size();) {
        const auto rest=std::string_view(text).substr(at);
        if(!begins(rest,"secondlife://") && !begins(rest,"http://") && !begins(rest,"https://")){++at;continue;}
        auto end=at;while(end<text.size() && !std::isspace(static_cast<unsigned char>(text[end])) && text[end]!=']' && text[end]!='"' && text[end]!='<' && text[end]!='>')++end;
        auto url=rest.substr(0,end-at);
        while(!url.empty() && std::string_view(".,;!?)'").contains(url.back()))url.remove_suffix(1);
        auto place=session::parse_slurl(url);
        if(!place)if(const auto app=strings::parse_app_link(url);app && app->kind==strings::AppLink::Kind::location)place=session::parse_slurl(app->location);
        if(place && places_.contains(fold(place->region))) {
            out.append(text,kept,at-kept);out+=hidden_region;kept=at+url.size();
        }
        at=std::max(end,at+1);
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
