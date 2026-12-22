// Copyright (c) 2026 Boxxy Viewer contributors. LGPL-2.1-or-later.
// Inventory format and transfer behavior adapted from Prism's llboxxyao/llboxxyaotransfer (LGPL-2.1-or-later).
#include "ao_inventory.h"
#include "ao_notecard.h"
#include "inventory.h"
#include "user_prefs.h"
#include <nlohmann/json.hpp>
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cmath>
#include <cctype>
#include <sstream>
#include <iomanip>
#include <fstream>
#include <stdexcept>
#include <thread>

namespace prism::ao {
namespace {
using Json=nlohmann::json;
using namespace session;
std::string escape(std::string_view text){std::string out;for(char c:text){if(c=='&')out+="&amp;";else if(c=='<')out+="&lt;";else if(c=='>')out+="&gt;";else out+=c;}return out;}
Json json(const Value& value){return std::visit([](const auto& v)->Json {using T=std::decay_t<decltype(v)>;
    if constexpr(std::is_same_v<T,Value::Object>){auto o=Json::object();for(const auto& [k,x]:v)o[k]=json(x);return o;}
    else if constexpr(std::is_same_v<T,Value::Array>){auto a=Json::array();for(const auto& x:v)a.push_back(json(x));return a;}
    else if constexpr(std::is_same_v<T,std::monostate>)return nullptr;else return v;},value.data);}
std::string xml(const Json& value){
    if(value.is_object()){std::string out="<map>";for(auto it=value.begin();it!=value.end();++it)out+="<key>"+escape(it.key())+"</key>"+xml(it.value());return out+"</map>";}
    if(value.is_array()){std::string out="<array>";for(const auto& v:value)out+=xml(v);return out+"</array>";}
    if(value.is_string()){const auto s=value.get<std::string>();return parse_uuid(s)?"<uuid>"+s+"</uuid>":"<string>"+escape(s)+"</string>";}
    if(value.is_boolean())return value.get<bool>()?"<boolean>true</boolean>":"<boolean>false</boolean>";
    if(value.is_number_integer())return "<integer>"+value.dump()+"</integer>";
    if(value.is_number())return "<real>"+value.dump()+"</real>";return "<undef/>";
}
std::uint32_t mask(const Json& value){
    if(value.is_number_integer())return std::uint32_t(value.get<std::int64_t>());
    if(value.is_string())if(auto bytes=decode_base64(value.get<std::string>(),4);bytes && bytes->size()==4)
        return (std::uint32_t((*bytes)[0])<<24)|(std::uint32_t((*bytes)[1])<<16)|(std::uint32_t((*bytes)[2])<<8)|(*bytes)[3];
    return 0;
}
std::string uuid(){Uuid id{};if(BCryptGenRandom(nullptr,id.data(),ULONG(id.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)<0)throw std::runtime_error("Could not create inventory ID");return inventory_uuid(id);}
bool type(const Json& j,const char* key,const char* name,int value){auto i=j.find(key);return i!=j.end() && ((*i==name) || (*i==value) || (*i==std::to_string(value)));}
std::vector<std::string> parts(const std::string& name){std::vector<std::string> out;std::istringstream in(name);std::string part;while(std::getline(in,part,':'))out.push_back(part);return out;}
std::string valid_name(std::string name){auto first=name.find_first_not_of(" \t\r\n"),last=name.find_last_not_of(" \t\r\n");if(first==name.npos)throw std::runtime_error("Enter a set name");name=name.substr(first,last-first+1);if(name.size()>63 || name.find_first_of(":\r\n")!=name.npos || name.find('\0')!=name.npos)throw std::runtime_error("Set names must be at most 63 characters and cannot contain colons");return name;}
// A place in a list, as links and group folders carry it; INT_MAX, after all others, for none.
int place(const std::string& text){try{std::size_t used=0;const int n=std::stoi(text,&used);return used==text.size() && n>=0?n:INT_MAX;}catch(const std::exception&){return INT_MAX;}}
std::string target_of(const Json& link){return type(link,"type","link",24)?link.value("linked_id",link.value("asset_id",std::string{})):link.value("item_id",std::string{});}
Json link_to(const std::string& id,const std::string& name,std::size_t order){return {{"linked_id",id},{"type",24},{"inv_type",19},{"name",name},{"desc",std::to_string(order)}};}
struct Entry {std::string id,name;int order=INT_MAX;bool group=false;Json json;};
struct Backend {
    const HttpsUrl& endpoint;const InventoryTransport& transport;std::stop_token stop;EditResult& result;std::string owner;
    HttpsUrl url(std::string path,std::string query={}) const {
        auto base=endpoint.path();auto at=base.find(L'?');auto extra=at==base.npos?std::wstring{}:base.substr(at+1);if(at!=base.npos)base.resize(at);if(!base.empty() && base.back()==L'/')base.pop_back();
        const auto path_query=path.find('?');if(path_query!=path.npos){auto q=path.substr(path_query+1);path.resize(path_query);query=q+(query.empty()?"":"&"+query);}
        base+=std::wstring(path.begin(),path.end());if(!query.empty() || !extra.empty())base+=L"?"+std::wstring(query.begin(),query.end())+(!query.empty() && !extra.empty()?L"&":L"")+extra;
        auto u=parse_https_url(L"https://"+endpoint.host()+L":"+std::to_wstring(endpoint.port())+base);if(!u)throw std::runtime_error("Invalid inventory endpoint");return std::move(*u);
    }
    Json response(HttpResult r){if(stop.stop_requested())throw std::runtime_error("AO operation cancelled");if(r.error!=HttpError::none)throw std::runtime_error(r.error==HttpError::timeout?"Inventory server took too long to answer":r.error==HttpError::too_large?"Inventory reply was too large":r.status/100==2?"Inventory reply was cut off":"Inventory request failed ("+std::to_string(r.status)+")");if(r.body.empty())return Json::object();auto value=parse_inventory_llsd({reinterpret_cast<const char*>(r.body.data()),r.body.size()});if(!value)throw std::runtime_error("Invalid inventory response");return json(*value);}
    HttpResult traced(const char* method,const std::string& path,HttpResult r,const std::string& body={}){
        auto line=std::string(method)+" "+path+" "+std::to_string(r.status);
        if(r.error!=HttpError::none){line+=" error "+std::to_string(int(r.error))+"/"+std::to_string(r.native_error);if(!body.empty())line+="\n    sent: "+body;if(!r.body.empty())line+="\n    got: "+std::string(reinterpret_cast<const char*>(r.body.data()),std::min<std::size_t>(r.body.size(),2048));}
        result.trace.push_back(std::move(line));return r;
    }
    Json get(const std::string& path,bool allow_missing=false){if(stop.stop_requested())throw std::runtime_error("AO operation cancelled");auto u=url(path);auto reply=traced("GET",path,transport.get(u,stop,std::chrono::seconds(20)));
        // A read is safe to repeat: a dropped or cut-off reply, or a busy server, gets two more tries.
        for(unsigned n=1;n<3 && !stop.stop_requested() && (reply.error==HttpError::network || reply.error==HttpError::timeout || (reply.error==HttpError::status && reply.status>=500));++n){std::this_thread::sleep_for(std::chrono::milliseconds(400*n));reply=traced("GET",path,transport.get(u,stop,std::chrono::seconds(20)));}
        if(allow_missing && (reply.status==404 || reply.status==410))return nullptr;return response(std::move(reply));}
    Json write(const std::string& path,const Json& data,bool patch=false){if(stop.stop_requested())throw std::runtime_error("AO operation cancelled");auto u=url(path,patch?"":"tid="+uuid());const auto body="<llsd>"+xml(data)+"</llsd>";return response(traced(patch?"PATCH":"POST",path,(patch?transport.patch:transport.post)(u,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(20)),body));}
    void remove(const std::string& path){if(stop.stop_requested())throw std::runtime_error("AO operation cancelled");auto u=url(path);response(traced("DELETE",path,transport.remove(u,stop,std::chrono::seconds(20))));}
    Json folder(const std::string& id,bool allow_missing=false){if(!parse_uuid(id))throw std::runtime_error("Invalid folder");auto j=get("/category/"+id+"/children?depth=0",allow_missing);if(allow_missing && j.is_null())return j;if(j.value("category_id",std::string{})!=id || !j.contains("_embedded") || !j["_embedded"].is_object())throw std::runtime_error("Folder is unavailable");if(j.contains("agent_id") && j["agent_id"]!=owner)throw std::runtime_error("Choose a folder from your own inventory");return j;}
    Json item(std::string id,bool allow_missing=false){std::set<std::string> seen;for(unsigned n=0;n<16;++n){if(!parse_uuid(id) || !seen.insert(id).second)break;auto j=get("/item/"+id,allow_missing);if(j.is_null())return j;if(j.value("item_id",std::string{})!=id)break;if(type(j,"type","link",24)){id=j.value("linked_id",j.value("asset_id",std::string{}));continue;}return j;}throw std::runtime_error("Inventory item is unavailable");}
    std::vector<Json> tree(const std::string& id,bool follow_links=false) {
        std::vector<Json> folders{folder(id)};std::set<std::string> visited{id};
        for(std::size_t n=0;n<folders.size();++n) {
            if(folders.size()>1024)throw std::runtime_error("Outfit has too many folders");
            auto current=folders[n];
            for(const auto& child:current["_embedded"].value("categories",Json::object())) {
                auto key=child.value("category_id",std::string{});if(!visited.insert(key).second)continue;
                auto nested=folder(key);if(nested.value("parent_id",std::string{})!=current.at("category_id").get<std::string>())throw std::runtime_error("Outfit folder was moved");folders.push_back(std::move(nested));
            }
            if(follow_links)for(const auto* kind:{"items","links"})for(const auto& link:current["_embedded"].value(kind,Json::object()))if(type(link,"type","link_f",25)) {
                auto key=link.value("linked_id",link.value("asset_id",std::string{}));if(visited.insert(key).second)folders.push_back(folder(key));
            }
        }
        return folders;
    }
    Json outfit(const std::string& id,const std::string& outfits) {
        auto f=folder(id);if(!type(f,"type_default","outfit",47))throw std::runtime_error("Select an outfit");
        auto parent=f.value("parent_id",std::string{});std::set<std::string> seen;
        while(parent!=outfits && parse_uuid(parent) && seen.insert(parent).second && seen.size()<128)parent=folder(parent).value("parent_id",std::string{});
        if(parent!=outfits)throw std::runtime_error("Select an outfit under My Outfits");return f;
    }
    std::string child(const Json& parent,const std::string& name){auto cats=parent["_embedded"].value("categories",Json::object());for(auto it=cats.begin();it!=cats.end();++it)if(it.value().value("name",std::string{})==name)return it.key();return {};}
    std::string create(const std::string& parent,const std::string& name,int folder_type=-1){result.refresh.insert(parent);auto reply=write("/category/"+parent,{{"categories",Json::array({{{"category_id","00000000-0000-0000-0000-000000000000"},{"parent_id",parent},{"type_default",folder_type},{"name",name}}})}});result.refresh.insert(parent);
        auto ids=reply.value("_created_categories",Json::array());if(ids.size()!=1 || !ids[0].is_string() || !parse_uuid(ids[0].get<std::string>()))throw std::runtime_error("Folder creation was not confirmed; check inventory before retrying");return ids[0].get<std::string>();}
    std::string ensure(const std::string& parent,const std::string& name){auto found=child(folder(parent),name);return found.empty()?create(parent,name):found;}
    std::string unique(const std::string& parent,const std::string& base){auto f=folder(parent);std::set<std::string> names;for(const auto& cat:f["_embedded"].value("categories",Json::object())){auto p=parts(cat.value("name",std::string{}));if(!p.empty())names.insert(p[0]);}if(!names.contains(base))return base;for(unsigned i=2;i<10000;++i){auto n=base+" ("+std::to_string(i)+")";if(!names.contains(n))return n;}throw std::runtime_error("Too many sets with this name");}
    void link(const std::string& parent,const std::string& id,const std::string& name,int order){result.refresh.insert(parent);write("/category/"+parent,{{"links",Json::array({{{"linked_id",id},{"type",24},{"inv_type",19},{"name",name},{"desc",order<0?"":std::to_string(order)}}})}});result.refresh.insert(parent);}
    // Many links in few requests. After a failure, what the server did take is read back and only the rest is sent again.
    void link_all(const std::string& parent,const Json& links){
        result.refresh.insert(parent);
        for(std::size_t first=0;first<links.size();first+=100){
            Json batch=Json::array();for(auto i=first;i<links.size() && i<first+100;++i)batch.push_back(links[i]);
            for(unsigned n=0;!batch.empty();++n)try{write("/category/"+parent,{{"links",batch}});break;}catch(const std::exception&){
                if(n==2)throw;
                std::set<std::string> made;const auto current=folder(parent);for(const auto& link:current["_embedded"].value("links",Json::object()))made.insert(link.value("linked_id",link.value("asset_id",std::string{}))+link.value("desc",std::string{}));
                Json rest=Json::array();for(const auto& link:batch)if(!made.contains(link.at("linked_id").get<std::string>()+link.at("desc").get<std::string>()))rest.push_back(link);batch=std::move(rest);
            }
        }
    }
    std::vector<Json> animations(const Json& f){std::vector<Json> out;for(const auto* kind:{"items","links"})for(const auto& j:f["_embedded"].value(kind,Json::object()))if(type(j,"inv_type","animation",19) || type(j,"type","animatn",20))out.push_back(j);
        std::stable_sort(out.begin(),out.end(),[&](const auto& a,const auto& b){auto x=place(a.value("desc",std::string{})),y=place(b.value("desc",std::string{}));return x!=y?x<y:a.value("name",std::string{})<b.value("name",std::string{});});return out;
    }
    // A state's list in playing order: animation links, and group folders ("name:OR<place>"; ":TR" marks a track, which is not in the list).
    std::vector<Entry> entries(const Json& f){
        std::vector<Entry> out;for(auto& link:animations(f))out.push_back({link.value("item_id",std::string{}),link.value("name",std::string{}),place(link.value("desc",std::string{})),false,link});
        const auto subfolders=f["_embedded"].value("categories",Json::object());
        for(auto it=subfolders.begin();it!=subfolders.end();++it){const auto p=parts(it.value().value("name",std::string{}));if(p.empty() || std::find(p.begin(),p.end(),"TR")!=p.end())continue;
            Entry e{it.key(),p[0],INT_MAX,true,it.value()};for(std::size_t i=1;i<p.size();++i)if(p[i].starts_with("OR"))e.order=place(p[i].substr(2));out.push_back(std::move(e));}
        std::stable_sort(out.begin(),out.end(),[](const auto& a,const auto& b){return a.order!=b.order?a.order<b.order:a.name<b.name;});return out;
    }
    // Writes each entry's place in the list, where it has changed; `first` is the place of the first.
    void arrange(const std::vector<Entry>& list,int first=0){
        for(const auto& e:list){if(e.order!=first){if(e.group)write("/category/"+e.id,{{"name",e.name+":OR"+std::to_string(first)}},true);else write("/item/"+e.id,{{"desc",std::to_string(first)}},true);}++first;}
    }
};
struct TransferStep {std::string group;std::vector<Json> items;}; // one animation, or a named group that plays together
struct TransferTrack {std::string name;std::vector<Json> items;}; // `name` with its options
struct TransferState {std::string name;bool cycle=false,random=false,entry=true;float seconds=30;std::vector<TransferStep> steps;std::vector<TransferTrack> tracks;};
struct Transfer {std::string name;bool sits=false;std::vector<TransferState> states;std::vector<std::string> skipped;unsigned missing=0;};
std::string timing(bool cycle,bool random,float seconds){std::ostringstream n;if(cycle)n<<":CY";if(random)n<<":RN";n<<":CT"<<std::fixed<<std::setprecision(2)<<seconds;return n.str();}
std::string state_name(const TransferState& s){return s.name+(s.entry?"":":NRS")+timing(s.cycle,s.random,s.seconds);}
void read_timing(const std::vector<std::string>& options,bool& cycle,bool& random,float& seconds){
    for(std::size_t i=1;i<options.size();++i){const auto& o=options[i];if(o=="CY")cycle=true;else if(o=="RN")random=true;else if(o.starts_with("CT"))try{const auto value=std::stof(o.substr(2));if(value>=1 && value<=3600)seconds=value;}catch(const std::exception&){}}
}
// Reads a set as Firestorm does: folders and options it does not know are passed over, not refused. `links_only` takes
// the link targets as they are (an import needs no more); otherwise each animation's own record is fetched.
Transfer read_set(Backend& b,const std::string& id,bool links_only=false){
    auto folder=b.folder(id);auto options=parts(folder.value("name",std::string{}));if(options.empty() || options[0].empty())throw std::runtime_error("Invalid set name");
    Transfer set;set.name=options[0];set.sits=std::find(options.begin()+1,options.end(),"SO")!=options.end(); // SM (smart sit) and DM (no stands in mouselook) have no equivalent here; ** marks Firestorm's default set
    const auto original=[&](const Json& link)->Json {
        const auto target=target_of(link);
        if(links_only && b.transport.has_animation && b.transport.has_animation(target))return {{"item_id",target},{"name",link.value("name",std::string{})}};
        auto item=parse_uuid(target)?b.item(target,links_only):Json();
        if(!item.is_null() && type(item,"type","animatn",20))return item;
        if(!links_only)throw std::runtime_error("An AO animation is unavailable");
        ++set.missing;return nullptr;
    };
    const auto originals=[&](const std::string& folder_id){std::vector<Json> out;for(const auto& link:b.animations(b.folder(folder_id)))if(auto item=original(link);!item.is_null())out.push_back(std::move(item));return out;};
    bool recognized=false;std::size_t count=0;
    for(const auto& cat:folder["_embedded"].value("categories",Json::object())){
        const auto opts=parts(cat.value("name",std::string{}));const int index=opts.empty()?-1:notecard::stateIndex(opts[0]);
        if(index<0){if(!opts.empty())set.skipped.push_back(opts[0]);continue;}
        recognized=true;const auto f=b.folder(cat.at("category_id").get<std::string>());
        auto found=std::find_if(set.states.begin(),set.states.end(),[&](const auto& s){return s.name==notecard::STATE_NAMES[index];});
        if(found==set.states.end()){
            TransferState state;state.name=notecard::STATE_NAMES[index];state.entry=std::find(opts.begin(),opts.end(),"NRS")==opts.end();read_timing(opts,state.cycle,state.random,state.seconds);
            set.states.push_back(std::move(state));found=std::prev(set.states.end());
        }
        for(const auto& entry:b.entries(f)){
            TransferStep step;if(entry.group){step.group=entry.name;step.items=originals(entry.id);}else if(auto item=original(entry.json);!item.is_null())step.items.push_back(std::move(item));
            count+=step.items.size();if(!step.items.empty())found->steps.push_back(std::move(step));
        }
        const auto subfolders=f["_embedded"].value("categories",Json::object());
        for(auto it=subfolders.begin();it!=subfolders.end();++it){
            const auto p=parts(it.value().value("name",std::string{}));if(std::find(p.begin(),p.end(),"TR")==p.end())continue;
            bool cycle=false,random=false;float seconds=30;read_timing(p,cycle,random,seconds);
            TransferTrack track{p[0]+":TR"+timing(cycle,random,seconds),originals(it.key())};count+=track.items.size();if(!track.items.empty())found->tracks.push_back(std::move(track));
        }
        if(count>4096)throw std::runtime_error("AO set exceeds 4096 animations");
    }
    if(!recognized)throw std::runtime_error("Choose one AO set folder, not its parent");return set;
}
std::string populate(Backend& b,const std::string& parent,const Transfer& set){
    const auto id=b.create(parent,b.unique(parent,set.name)+(set.sits?":SO":""));
    const auto links=[](const std::vector<Json>& items){Json out=Json::array();for(const auto& item:items)out.push_back(link_to(item.at("item_id"),item.value("name",std::string{}),out.size()));return out;};
    try{
        for(const auto& state:set.states){
            if(state.steps.empty() && state.tracks.empty())continue;
            const auto folder=b.create(id,state_name(state));Json singles=Json::array();
            for(std::size_t i=0;i<state.steps.size();++i){
                const auto& step=state.steps[i];
                if(step.group.empty())singles.push_back(link_to(step.items[0].at("item_id"),step.items[0].value("name",std::string{}),i));
                else b.link_all(b.create(folder,step.group+":OR"+std::to_string(i)),links(step.items));
            }
            b.link_all(folder,singles);
            for(const auto& track:state.tracks)b.link_all(b.create(folder,track.name),links(track.items));
        }
    }catch(const std::exception&){
        b.result.discard=id;throw; // a half-made set would look imported
    }
    return id;
}
}
std::string options_name(const std::string& name,bool track,const Edit& e){return track?name+":TR"+timing(e.cycle,e.random,e.seconds):name+(e.random_on_start?"":":NRS")+timing(e.cycle,e.random,e.seconds);}
bool import_legacy_collections(const std::filesystem::path& prism_directory,std::string_view first,std::string_view last,std::string_view account) {
    try {
        if(!parse_uuid(account) || !UserPrefs::GetForAccount(std::string(account),"PrismCollectionsState",Json()).is_null())return false;
        const auto valid=[](std::string_view name){return !name.empty() && name.size()<=64 && std::all_of(name.begin(),name.end(),[](unsigned char c){return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9');});};
        if(!valid(first) || !valid(last))return false;
        std::string user=std::string(first)+"_"+std::string(last);for(auto& c:user)c=char(std::tolower(static_cast<unsigned char>(c)));
        const auto path=prism_directory/user/"settings_per_account.xml";std::error_code error;auto size=std::filesystem::file_size(path,error);
        if(error || size>1024*1024)return false;
        std::ifstream input(path,std::ios::binary);std::string contents(std::size_t(size),'\0');if(!input.read(contents.data(),std::streamsize(contents.size())))return false;
        auto parsed=parse_inventory_llsd(contents);if(!parsed)return false;auto settings=json(*parsed);
        auto state=settings.at("PrismCollectionsState").at("Value");
        if(!state.is_object())return false;auto categories=state.value("categories",Json::object()),managed=state.value("managed",Json::array());
        const auto valid_id=[](const Json& value){if(!value.is_string())return false;auto id=parse_uuid(value.get<std::string>());return id && *id!=Uuid{};};
        const auto valid_items=[&](const Json& items,std::size_t limit){return items.is_array() && items.size()<=limit && std::all_of(items.begin(),items.end(),valid_id);};
        if(!categories.is_object() || categories.size()>256 || !valid_items(managed,4096))return false;
        for(const auto& [id,selection]:categories.items())if(!valid_id(id) || !selection.is_object() || !valid_id(selection.at("set")) || !valid_items(selection.at("items"),256))return false;
        return UserPrefs::SaveForAccount(std::string(account),"PrismCollectionsState",{{"categories",categories},{"managed",managed}});
    }catch(const std::exception&){return false;}
}
EditResult edit_inventory(const session::HttpsUrl& endpoint,const session::HttpsUrl* upload,const session::MeshEndpoint* assets,std::string_view root,std::string_view owner,const Edit& edit,std::stop_token stop,const InventoryTransport& transport){
    EditResult result;Backend b{endpoint,transport,stop,result,std::string(owner)};
    try{
        if(!parse_uuid(root) || !parse_uuid(owner))throw std::runtime_error("Inventory unavailable");
        // Edits that name what they act on need nothing from My Inventory, whose listing is slow to fetch in a large one.
        const bool ao_edit=edit.kind<=Edit::export_notecard || edit.kind==Edit::group_animations || edit.kind==Edit::ungroup_animations;
        const bool direct=edit.kind==Edit::inventory_rename || edit.kind==Edit::inventory_properties || edit.kind==Edit::inventory_link || (ao_edit && parse_uuid(transport.ao));
        Json r;if(!direct)r=b.folder(std::string(root));
        // Inventory names and descriptions: no control characters or |, no spaces at the ends.
        const auto clean=[](std::string text) {
            for(auto& c:text)if(static_cast<unsigned char>(c)<32 || c=='|')c=' ';
            const auto first=text.find_first_not_of(' '),last=text.find_last_not_of(' ');
            return first==text.npos ? std::string{} : text.substr(first,last-first+1);
        };
        if (edit.kind==Edit::inventory_rename || edit.kind==Edit::inventory_properties) {
            const auto name=clean(edit.name);
            if(name.empty())throw std::runtime_error("Enter a name");
            if(name.size()>63)throw std::runtime_error("Names must be at most 63 characters");
            if (edit.kind==Edit::inventory_properties) {
                const auto description=clean(edit.description);
                if(description.size()>127)throw std::runtime_error("Descriptions must be at most 127 characters");
                if(!parse_uuid(edit.item))throw std::runtime_error("Select an item");
                const auto& sale=edit.sale_type;
                if(sale!="not" && sale!="orig" && sale!="copy" && sale!="cntn")throw std::runtime_error("Unknown sale type");
                b.write("/item/"+edit.item,{{"name",name},{"desc",description},
                    {"permissions",{{"group_mask",edit.group_mask},{"everyone_mask",edit.everyone_mask},{"next_owner_mask",edit.next_owner_mask}}},
                    {"sale_info",{{"sale_type",sale},{"sale_price",std::clamp<std::int64_t>(edit.sale_price,0,999999)}}}},true);
                result.success=true;result.message="Saved";return result;
            }
            if(!edit.set.empty()){b.folder(edit.set);result.refresh.insert(edit.set);b.write("/category/"+edit.set,{{"name",name}},true);}
            else {if(!parse_uuid(edit.item))throw std::runtime_error("Select an item");b.write("/item/"+edit.item,{{"name",name}},true);}
            result.success=true;result.message="Renamed";return result;
        }
        if (edit.kind==Edit::inventory_link) {
            b.folder(edit.set);Json entries=Json::array();
            for(const auto& id:edit.items){auto item=b.item(id);entries.push_back({{"linked_id",item.at("item_id")},{"type",24},{"inv_type",item.value("inv_type",Json(0))},{"name",item.value("name",std::string{})},{"desc",item.value("desc",std::string{})}});}
            for(const auto& id:edit.folders){auto folder=b.folder(id);entries.push_back({{"linked_id",id},{"type",25},{"inv_type",8},{"name",folder.value("name",std::string{})},{"desc",""}});}
            if(entries.empty())throw std::runtime_error("Nothing to link");
            result.refresh.insert(edit.set);b.write("/category/"+edit.set,{{"links",entries}});
            result.success=true;result.message=entries.size()==1?"Link created":"Links created";return result;
        }
        if (edit.kind==Edit::inventory_purge || edit.kind==Edit::inventory_empty_trash) {
            // Permanent deletion: only ever below the account's Trash folder, which the caller confirmed with the user.
            std::string trash;for(auto it=r["_embedded"]["categories"].begin();it!=r["_embedded"]["categories"].end();++it)if(type(it.value(),"type_default","trash",14)){trash=it.key();break;}
            if(trash.empty())throw std::runtime_error("Trash folder is unavailable");
            result.refresh.insert(trash);
            if(edit.kind==Edit::inventory_empty_trash){b.remove("/category/"+trash+"/children");result.success=true;result.message="Trash emptied";return result;}
            for(const auto& id:edit.items){if(!parse_uuid(id))throw std::runtime_error("Invalid item");b.remove("/item/"+id);}
            for(const auto& id:edit.folders){if(!parse_uuid(id) || id==trash)throw std::runtime_error("Invalid folder");b.remove("/category/"+id);}
            result.success=true;result.message="Deleted permanently";return result;
        }
        if (edit.kind==Edit::outfit_photo) {
            auto outfit=b.folder(edit.set);
            if (!type(outfit,"type_default","outfit",47)) {
                auto category=b.folder(outfit.value("parent_id",std::string{}));auto collections=b.folder(category.value("parent_id",std::string{}));auto prism=b.folder(collections.value("parent_id",std::string{}));
                if(collections.value("name",std::string{})!="Collections" || prism.value("name",std::string{})!="#Prism" || prism.value("parent_id",std::string{})!=root)throw std::runtime_error("Select an outfit or collection set");
            }
            std::string asset="00000000-0000-0000-0000-000000000000";
            if(!edit.asset.empty()) {if(!parse_uuid(edit.asset))throw std::runtime_error("Texture asset unavailable");asset=edit.asset;}
            else if(!edit.item.empty()) {auto texture=b.item(edit.item);
                if (!type(texture,"type","texture",0)) throw std::runtime_error("Select a texture in Inventory");
                asset=texture.value("asset_id",std::string{});if (!parse_uuid(asset)) throw std::runtime_error("Texture asset unavailable");}
            result.refresh.insert(edit.set);
            result.refresh.insert(outfit.value("parent_id",std::string{}));
            b.write("/category/"+edit.set,{{"thumbnail",{{"asset_id",asset}}}},true);
            result.success=true;result.message="Outfit photo updated";return result;
        }
        if (edit.kind==Edit::outfit_save_as || edit.kind==Edit::outfit_save_changes || edit.kind==Edit::outfit_edit || edit.kind==Edit::outfit_create || edit.kind==Edit::outfit_rename || edit.kind==Edit::outfit_duplicate || edit.kind==Edit::outfit_set_base) {
            std::string my_outfits,cof;
            for (const auto& category:r["_embedded"].value("categories",Json::object())) {
                if (type(category,"type_default","my_outfits",48)) my_outfits=category.value("category_id",std::string{});
                if (type(category,"type_default","current_outfit",46)) cof=category.value("category_id",std::string{});
            }
            if (my_outfits.empty()) throw std::runtime_error("Outfit folders are unavailable");
            if (edit.kind==Edit::outfit_set_base) {
                const auto outfit = b.outfit(edit.set, my_outfits);
                const auto read_links = [&] {
                    auto links = b.folder(cof)["_embedded"].at("links");
                    if (!links.is_object()) throw std::runtime_error("Current outfit links are unavailable");
                    return links;
                };
                auto links = read_links();
                const auto folder_link = [](const Json& link) { return type(link, "type", "link_f", 25); };
                const auto target = [](const Json& link) { return link.value("linked_id", link.value("asset_id", std::string{})); };
                const auto points_to_outfit = [&](const Json& link) { return folder_link(link) && target(link)==edit.set; };
                result.refresh.insert(cof);
                if (std::none_of(links.begin(), links.end(), points_to_outfit)) {
                    b.write("/category/"+cof, {{"links", Json::array({{
                        {"linked_id", edit.set}, {"type", 25}, {"inv_type", 8},
                        {"name", outfit.value("name", std::string{})}, {"desc", ""}
                    }})}});
                    links = read_links();
                }
                const auto keep = std::find_if(links.begin(), links.end(), points_to_outfit);
                if (keep==links.end()) throw std::runtime_error("Current outfit link was not confirmed");
                for (auto link=links.begin(); link!=links.end(); ++link) {
                    if (link==keep || !folder_link(*link)) continue;
                    const auto destination = target(*link);
                    if (destination!=edit.set && (!parse_uuid(destination) || !type(b.folder(destination, true), "type_default", "outfit", 47))) continue;
                    if (!parse_uuid(link.key()) || link->value("item_id", std::string{})!=link.key() ||
                        link->value("parent_id", std::string{})!=cof)
                        throw std::runtime_error("Invalid current outfit link");
                    b.remove("/item/"+link.key());
                }
                result.success = true;
                result.message = "Outfit applied";
                return result;
            }
            auto name=edit.name;
            if(edit.kind==Edit::outfit_save_as || edit.kind==Edit::outfit_create || edit.kind==Edit::outfit_rename || edit.kind==Edit::outfit_duplicate) {auto first=name.find_first_not_of(" \t\r\n"),last=name.find_last_not_of(" \t\r\n");
                if (first==name.npos || name.size()>254 || name.find_first_of("\r\n")!=name.npos || name.find('\0')!=name.npos) throw std::runtime_error("Enter an outfit name");name=name.substr(first,last-first+1);}
            if(edit.kind==Edit::outfit_create) {result.selected=b.create(my_outfits,name,47);result.refresh.insert(result.selected);result.success=true;result.message="Outfit created";return result;}
            if(edit.kind==Edit::outfit_rename) {
                auto f=b.outfit(edit.set,my_outfits);result.refresh.insert(f.value("parent_id",std::string{}));result.refresh.insert(edit.set);
                b.write("/category/"+edit.set,{{"name",name}},true);result.message="Outfit renamed";
                result.success=true;return result;
            }

            Json entries=Json::array();std::set<std::string> seen;
            if(edit.kind==Edit::outfit_edit) {
                if(edit.items.size()>256)throw std::runtime_error("Too many outfit items");
                std::map<unsigned,unsigned> layers;std::set<unsigned> bodyparts;unsigned total_layers=0;
                for(const auto& key:edit.items) {
                    auto item=b.item(key);auto id=item.value("item_id",std::string{});if(!parse_uuid(id) || !seen.insert(id).second)throw std::runtime_error("An outfit item is unavailable or duplicated");
                    const bool object=type(item,"type","object",6),clothing=type(item,"type","clothing",5),bodypart=type(item,"type","bodypart",13);
                    if(!object && !clothing && !bodypart)throw std::runtime_error("Choose clothing, body parts or attachments");
                    auto inv=item.value("inv_type",Json{});if(inv.is_null())throw std::runtime_error("Item metadata unavailable");
                    if((clothing || bodypart) && !item.contains("flags"))throw std::runtime_error("Wearable type is unavailable");
                    auto wearable=mask(item.value("flags",Json{}))&255;std::string desc;
                    if(bodypart){if(wearable>3 || !bodyparts.insert(wearable).second)throw std::runtime_error("Choose only one body part of each type");desc="@"+std::to_string(wearable*100);}
                    if(clothing){if(wearable<4 || wearable>16 || ++total_layers>60)throw std::runtime_error("Too many clothing layers");desc="@"+std::to_string(wearable*100+layers[wearable]++);}
                    entries.push_back({{"linked_id",id},{"type",24},{"inv_type",inv},{"name",item.value("name",std::string{})},{"desc",desc}});
                }
            } else {
                if(edit.kind==Edit::outfit_duplicate)b.outfit(edit.set,my_outfits);
                else if(cof.empty())throw std::runtime_error("Current outfit is unavailable");
                auto sources=b.tree(edit.kind==Edit::outfit_duplicate?edit.set:cof,edit.kind==Edit::outfit_duplicate);
                for(const auto& source:sources)for(const auto* kind:{"items","links"})for(const auto& link:source["_embedded"].value(kind,Json::object())) {
                    if(type(link,"type","link_f",25))continue;
                    auto target=type(link,"type","link",24)?link.value("linked_id",link.value("asset_id",std::string{})):link.value("item_id",std::string{});
                    if (!parse_uuid(target)) throw std::runtime_error("Outfit item is unavailable");
                    auto item=b.item(target);
                    if (!type(item,"type","object",6) && !type(item,"type","clothing",5) && !type(item,"type","bodypart",13)) continue;
                    if (!seen.insert(target).second) continue;
                    auto inv=link.value("inv_type",Json{});if (inv.is_null()) throw std::runtime_error("Worn item metadata is unavailable");
                    entries.push_back({{"linked_id",target},{"type",24},{"inv_type",inv},{"name",item.value("name",std::string{})},{"desc",link.value("desc",std::string{})}});
                }
            }
            if (entries.empty() && edit.kind!=Edit::outfit_edit && edit.kind!=Edit::outfit_duplicate) throw std::runtime_error("Current outfit is empty or still loading");
            b.folder(my_outfits);
            if(edit.kind==Edit::outfit_save_as || edit.kind==Edit::outfit_duplicate) {
                auto folder=b.create(my_outfits,name,47);result.selected=folder;result.refresh.insert(folder);
                if(!entries.empty())b.write("/category/"+folder,{{"links",entries}});
                if(edit.kind==Edit::outfit_duplicate) {auto source=b.folder(edit.set);if(source.contains("thumbnail"))b.write("/category/"+folder,{{"thumbnail",source["thumbnail"]}},true);}
                auto created=b.folder(folder)["_embedded"].value("links",Json::object());std::set<std::string> confirmed;
                for(const auto& link:created){auto target=link.value("linked_id",link.value("asset_id",std::string{}));if(seen.contains(target))confirmed.insert(target);}
                if(confirmed.size()!=seen.size())throw std::runtime_error("Outfit links were not confirmed");
            } else {
                auto destination=b.outfit(edit.set,my_outfits);auto folders=b.tree(edit.set);
                result.refresh.insert(edit.set);result.refresh.insert(destination.value("parent_id",std::string{}));
                std::map<std::string,Json> desired;for(const auto& entry:entries)desired[entry.at("linked_id").get<std::string>()]=entry;
                std::map<std::string,std::string> existing;std::vector<std::string> obsolete;std::vector<Json> originals;
                for(const auto& folder:folders) {
                    result.refresh.insert(folder.value("category_id",std::string{}));
                    auto links=folder["_embedded"].value("links",Json::object());links.update(folder["_embedded"].value("items",Json::object()));
                    for(auto it=links.begin();it!=links.end();++it) {
                        const auto& link=it.value();auto target=link.value("linked_id",link.value("asset_id",std::string{}));
                        if(type(link,"type","link_f",25)){if(!parse_uuid(it.key()))throw std::runtime_error("Invalid folder link");obsolete.push_back(it.key());continue;}
                        if(type(link,"type","object",6) || type(link,"type","clothing",5) || type(link,"type","bodypart",13)){originals.push_back(link);continue;}
                        if(!parse_uuid(it.key()) || !parse_uuid(target) || !type(link,"type","link",24))continue;
                        auto item=b.item(target);if(!type(item,"type","object",6) && !type(item,"type","clothing",5) && !type(item,"type","bodypart",13))continue;
                        result.refresh.insert(folder.value("category_id",std::string{}));
                        if(desired.contains(target) && !existing.contains(target))existing[target]=it.key();else obsolete.push_back(it.key());
                    }
                }
                Json missing=Json::array();for(const auto& [target,entry]:desired)if(!existing.contains(target))missing.push_back(entry);
                if(!missing.empty())b.write("/category/"+edit.set,{{"links",missing}});
                std::set<std::string> present;
                for(const auto& folder:folders)for(const auto& link:b.folder(folder.value("category_id",std::string{}))["_embedded"].value("links",Json::object())){auto target=link.value("linked_id",link.value("asset_id",std::string{}));if(desired.contains(target))present.insert(target);}
                if(present.size()!=desired.size())throw std::runtime_error("Outfit links were not confirmed; previous links were kept");
                for(const auto& [target,id]:existing)b.write("/item/"+id,{{"desc",desired.at(target).at("desc")}},true);
                // Preserve original assets outside the outfit before removing its old links.
                for(const auto& item:originals) {std::string parent(root);for(const auto& cat:r["_embedded"].value("categories",Json::object()))if((type(item,"type","object",6) && type(cat,"type_default","object",6)) || (type(item,"type","clothing",5) && type(cat,"type_default","clothing",5)) || (type(item,"type","bodypart",13) && type(cat,"type_default","bodypart",13)))parent=cat.value("category_id",parent);
                    result.refresh.insert(parent);b.write("/item/"+item.at("item_id").get<std::string>(),{{"parent_id",parent}},true);}
                for(const auto& id:obsolete)b.remove("/item/"+id);
            }
            result.success=true;result.message="Outfit saved";return result;
        }
        if(edit.kind>=Edit::collection_initialize && edit.kind<=Edit::collection_delete_set) {
            auto prism=b.child(r,"#Prism");if(prism.empty())prism=b.create(std::string(root),"#Prism");auto collections=b.ensure(prism,"Collections");
            if(edit.kind==Edit::collection_initialize){result.success=true;result.message="Collections ready";return result;}
            auto root_folder=b.folder(collections);
            auto category_id=edit.item;Json category;
            if(edit.kind!=Edit::collection_create_category)category=b.folder(category_id);
            if(edit.kind!=Edit::collection_create_category && category.value("parent_id",std::string{})!=collections)throw std::runtime_error("Select a collection category");
            const auto name=[&] {auto value=edit.name;auto first=value.find_first_not_of(" \t\r\n"),last=value.find_last_not_of(" \t\r\n");if(first==value.npos || value.size()>63 || value.find_first_of("/\r\n")!=value.npos || value.find('\0')!=value.npos)throw std::runtime_error("Enter a short name without slashes");return value.substr(first,last-first+1);};
            const auto unique=[&](const Json& parent,const std::string& candidate,const std::string& except) {auto fold=[](std::string value){for(auto& c:value)c=char(std::tolower(static_cast<unsigned char>(c)));return value;};auto cats=parent["_embedded"].value("categories",Json::object());for(auto it=cats.begin();it!=cats.end();++it)if(it.key()!=except && fold(it.value().value("name",std::string{}))==fold(candidate))throw std::runtime_error("A folder with this name already exists");};
            if(edit.kind==Edit::collection_create_category) {auto value=name();unique(root_folder,value,{});result.selected=b.create(collections,value);}
            else if(edit.kind==Edit::collection_rename_category) {auto value=name();unique(root_folder,value,category_id);result.refresh.insert(collections);b.write("/category/"+category_id,{{"name",value}},true);}
            else if(edit.kind==Edit::collection_save_set) {
                auto value=name();unique(category,value,edit.set);if(edit.items.empty() || edit.items.size()>256)throw std::runtime_error("Choose one or more items");
                Json desired=Json::array();std::set<std::string> ids;std::set<unsigned> bodyparts;unsigned layer_count=0;
                for(std::size_t index=0;index<edit.items.size();++index) {
                    auto item=b.item(edit.items[index]);auto id=item.value("item_id",std::string{});if(!parse_uuid(id) || !ids.insert(id).second)throw std::runtime_error("A set item is unavailable or duplicated");
                    if(!type(item,"type","object",6) && !type(item,"type","clothing",5) && !type(item,"type","bodypart",13))throw std::runtime_error("Sets support clothing, body parts and attachments");
                    if((type(item,"type","bodypart",13) || type(item,"type","clothing",5)) && !item.contains("flags"))throw std::runtime_error("Wearable type is unavailable");
                    const auto wearable=mask(item.value("flags",Json{}))&255;
                    if(type(item,"type","bodypart",13) && (wearable>3 || !bodyparts.insert(wearable).second))throw std::runtime_error("A set cannot contain two body parts of the same type");
                    if(type(item,"type","clothing",5) && (wearable<4 || wearable>16 || ++layer_count>60))throw std::runtime_error("A set has too many clothing layers");
                    auto inv=item.value("inv_type",Json{});if(inv.is_null())throw std::runtime_error("Item metadata unavailable");
                    auto order=std::to_string(index);order=std::string(4-order.size(),'0')+order;
                    desired.push_back({{"linked_id",id},{"type",24},{"inv_type",inv},{"name",item.value("name",std::string{})},{"desc",order}});
                }
                auto set_id=edit.set;Json set;
                if(set_id.empty()){set_id=b.create(category_id,value);result.selected=set_id;set=b.folder(set_id);}else {set=b.folder(set_id);if(set.value("parent_id",std::string{})!=category_id)throw std::runtime_error("Set was moved");}
                result.refresh.insert(category_id);result.refresh.insert(set_id);
                if(!set["_embedded"].value("categories",Json::object()).empty() || !set["_embedded"].value("items",Json::object()).empty())throw std::runtime_error("Set contains items or subfolders that cannot be edited");
                auto existing=set["_embedded"].value("links",Json::object());std::map<std::string,std::string> links;std::vector<std::string> obsolete;
                for(auto it=existing.begin();it!=existing.end();++it){auto target=it.value().value("linked_id",it.value().value("asset_id",std::string{}));if(!parse_uuid(it.key()) || !parse_uuid(target) || !type(it.value(),"type","link",24))throw std::runtime_error("Set has an invalid link");if(ids.contains(target) && !links.contains(target))links[target]=it.key();else obsolete.push_back(it.key());}
                Json missing=Json::array();for(const auto& entry:desired)if(!links.contains(entry.at("linked_id").get<std::string>()))missing.push_back(entry);
                if(!missing.empty())b.write("/category/"+set_id,{{"links",missing}});
                auto confirmed=b.folder(set_id)["_embedded"].value("links",Json::object());
                for(auto it=confirmed.begin();it!=confirmed.end();++it){auto target=it.value().value("linked_id",it.value().value("asset_id",std::string{}));if(ids.contains(target) && !links.contains(target))links[target]=it.key();}
                if(links.size()!=ids.size())throw std::runtime_error("Some set links were not confirmed; previous links were kept");
                for(const auto& entry:desired)b.write("/item/"+links.at(entry.at("linked_id").get<std::string>()),{{"desc",entry.at("desc")}},true);
                for(const auto& id:obsolete)b.remove("/item/"+id);b.write("/category/"+set_id,{{"name",value}},true);
            }
            result.success=true;result.message="Collections updated";return result;
        }
        auto ao=transport.ao;
        if(!parse_uuid(ao)){auto prism=b.child(r,"#Prism");if(prism.empty())prism=b.child(r,"#Boxxy");if(prism.empty())prism=b.create(std::string(root),"#Prism");ao=b.ensure(prism,"#AO");}
        if(edit.kind==Edit::initialize){result.success=true;return result;}
        if(edit.kind==Edit::create_set){auto name=valid_name(edit.name);if(b.unique(ao,name)!=name)throw std::runtime_error("A set with this name already exists");result.selected=b.create(ao,name);}
        else if(edit.kind==Edit::import_folder){
            const auto set=read_set(b,edit.item,true);result.selected=populate(b,ao,set);
            std::string left;for(const auto& name:set.skipped)left+=(left.empty()?"":", ")+name;
            if(set.missing)left+=(left.empty()?"":", ")+std::to_string(set.missing)+" missing animation"+(set.missing==1?"":"s");
            if(!left.empty())result.message="Imported without: "+left;
        }
        else if(edit.kind==Edit::import_notecard){
            auto card=b.item(edit.item);if(!type(card,"type","notecard",7) || !assets)throw std::runtime_error("Notecard download unavailable");
            auto permissions=card.value("permissions",Json::object());if(!(mask(permissions.value("owner_mask",Json{}))&0x8000))throw std::runtime_error("The notecard must allow copying");
            auto asset=parse_uuid(card.value("asset_id",std::string{}));if(!asset)throw std::runtime_error("Save the notecard before importing");auto response=notecard_get(*assets,*asset,stop);if(response.error!=HttpError::none)throw std::runtime_error("Notecard download failed");std::string text(response.body.begin(),response.body.end());
            const auto at=text.find("Text length ");if(at==text.npos || !text.starts_with("Linden text version 2"))throw std::runtime_error("Invalid notecard");auto line=text.find('\n',at);if(line==text.npos)throw std::runtime_error("Invalid notecard");auto length=std::stoul(text.substr(at+12,line-at-12));if(length>65536 || length>text.size()-line-1)throw std::runtime_error("Invalid notecard length");text=text.substr(line+1,length);
            notecard::Animations parsed;std::string error;if(!notecard::parse(text,parsed,error))throw std::runtime_error(error);std::map<std::string,Json> available;for(auto item:b.animations(b.folder(card.at("parent_id").get<std::string>()))){item=b.item(item.at("item_id").get<std::string>());auto name=item.value("name",std::string{});if(available.contains(name) && available[name]["asset_id"]!=item["asset_id"])throw std::runtime_error("Different animations share the name: "+name);available[name]=item;}
            Transfer set;set.name=card.value("name",std::string{"Imported AO"});for(unsigned i=0;i<notecard::STATE_COUNT;++i){TransferState state;state.name=notecard::STATE_NAMES[i];unsigned groups=0;for(const auto& names:parsed[i]){TransferStep step;if(names.size()>1)step.group="Group "+std::to_string(++groups);for(const auto& name:names){if(!available.contains(name))throw std::runtime_error("Animation not found beside the notecard: "+name);step.items.push_back(available[name]);}state.steps.push_back(std::move(step));}set.states.push_back(std::move(state));}result.selected=populate(b,ao,set);
        } else {
            auto set=b.folder(edit.set);if(set.value("parent_id",std::string{})!=ao)throw std::runtime_error("Select a Prism AO set");
            if(edit.kind==Edit::set_options){auto p=parts(set.value("name",std::string{}));b.write("/category/"+edit.set,{{"name",p.at(0)+(edit.sits?":SO":"")}},true);result.refresh.insert(ao);}
            else if(edit.kind==Edit::export_notecard){
                if(!upload)throw std::runtime_error("Notecard upload unavailable in this region");auto data=read_set(b,edit.set);notecard::Animations names;std::map<std::string,Json> items;bool tracks=false;for(const auto& state:data.states){tracks|=!state.tracks.empty();for(const auto& step:state.steps){std::vector<std::string> together;for(const auto& item:step.items){auto name=item.value("name",std::string{});if(items.contains(name) && items[name]["asset_id"]!=item["asset_id"])throw std::runtime_error("Different animations share a name: "+name);items[name]=item;together.push_back(name);}names[notecard::stateIndex(state.name)].push_back(std::move(together));}}std::string text,error;if(!notecard::serialize(names,text,error))throw std::runtime_error(error);
                auto dest=b.create(std::string(root),b.unique(std::string(root),data.name+" (AO transfer)"));for(const auto& [name,item]:items)b.link(dest,item.at("item_id").get<std::string>(),name,-1);
                const auto body="<llsd>"+xml({{"folder_id",dest},{"asset_type","notecard"},{"inventory_type","notecard"},{"name",data.name},{"description","ZHAO-II AO configuration"},{"everyone_mask",0},{"group_mask",0},{"next_owner_mask",581632},{"expected_upload_cost",0}})+"</llsd>";
                auto reply=b.response(transport.post(*upload,{reinterpret_cast<const std::uint8_t*>(body.data()),body.size()},HttpContent::llsd,stop,std::chrono::seconds(20)));auto uploader=parse_https_url_utf8(reply.value("uploader",std::string{}));if(reply.value("state",std::string{})!="upload" || !uploader || reply.value("upload_price",0)!=0)throw std::runtime_error("Notecard upload was not authorized as a free upload");
                auto encoded="Linden text version 2\n{\nLLEmbeddedItems version 1\n{\ncount 0\n}\nText length "+std::to_string(text.size())+"\n"+text+"}\n";
                auto complete=b.response(transport.post(*uploader,{reinterpret_cast<const std::uint8_t*>(encoded.data()),encoded.size()},HttpContent::binary,stop,std::chrono::seconds(30)));if(complete.value("state",std::string{})!="complete")throw std::runtime_error("Notecard upload was not confirmed");result.refresh.insert(dest);result.message=tracks?"Exported to Inventory without tracks, which a notecard cannot hold":"Exported notecard and animation links to Inventory";
            } else {
                int state_index=notecard::stateIndex(edit.state);if(state_index<0)throw std::runtime_error("Select an animation state");const auto& name=notecard::STATE_NAMES[state_index];std::string state_id;
                for(auto it=set["_embedded"]["categories"].begin();it!=set["_embedded"]["categories"].end();++it){auto p=parts(it.value().value("name",std::string{}));if(!p.empty() && p[0]==name){state_id=it.key();break;}}
                if(state_id.empty())state_id=b.create(edit.set,name+":CT30.00");
                result.selected=state_id;
                auto f=b.folder(state_id);if(f.value("parent_id",std::string{})!=edit.set)throw std::runtime_error("State moved during operation");
                // The folder the edit is in: the state's own, or a group or track inside it.
                const auto holder=edit.group.empty()?state_id:edit.group;if(holder!=state_id){f=b.folder(holder);if(f.value("parent_id",std::string{})!=state_id)throw std::runtime_error("Group moved during operation");}
                const auto options=parts(f.value("name",std::string{}));const bool track=holder!=state_id && std::find(options.begin(),options.end(),"TR")!=options.end();
                result.refresh.insert(state_id);result.refresh.insert(holder);
                // An entry by its id, or by the animation it plays when the server has named it since it was shown.
                const auto locate=[&](std::vector<Entry>& list,const std::string& id){
                    auto found=std::find_if(list.begin(),list.end(),[&](const auto& entry){return entry.id==id;});if(found!=list.end())return found;
                    const auto known=std::find_if(edit.links.begin(),edit.links.end(),[&](const auto& link){return link.id==id;});if(known==edit.links.end())return list.end();
                    return std::find_if(list.begin(),list.end(),[&](const auto& entry){return !entry.group && target_of(entry.json)==known->target;});
                };
                if(edit.kind==Edit::state_options){
                    if(!std::isfinite(edit.seconds) || edit.seconds<1 || edit.seconds>3600)throw std::runtime_error("Cycle time must be 1-3600 seconds");
                    if(holder!=state_id && !track)throw std::runtime_error("A group has no cycle of its own");
                    b.write("/category/"+holder,{{"name",options_name(track?options[0]:name,track,edit)}},true);result.refresh.insert(edit.set);
                }
                else if(edit.kind==Edit::add_animation){
                    std::set<std::string> held;std::size_t next=0;for(const auto& entry:b.entries(f)){if(!entry.group)held.insert(target_of(entry.json));next=entry.order==INT_MAX?next+1:std::size_t(entry.order)+1;}
                    Json links=Json::array();for(const auto& add:edit.links)if(held.insert(add.target).second)links.push_back(link_to(add.target,add.name,next++));
                    b.link_all(holder,links);
                }
                // The folders a group or ungroup leaves behind go to Trash by a move of their own (Inventory::edit_ao): this
                // service refuses to move one.
                else if(edit.kind==Edit::group_animations){
                    // The first group among them takes the rest; with none, a new one takes the place of the first animation.
                    auto all=b.entries(f);std::set<std::string> ids;for(const auto& id:edit.items)if(const auto found=locate(all,id);found!=all.end())ids.insert(found->id);
                    std::vector<Entry> chosen;for(const auto& entry:all)if(ids.contains(entry.id))chosen.push_back(entry);
                    if(holder!=state_id || chosen.size()<2)throw std::runtime_error("Select two or more animations");
                    for(const auto& entry:chosen)if(!entry.group && !type(entry.json,"type","link",24))throw std::runtime_error("Select AO animation links");
                    const auto existing=std::find_if(chosen.begin(),chosen.end(),[](const auto& entry){return entry.group;});std::string group;
                    std::set<std::string> held;Json links=Json::array();std::size_t next=0;
                    if(existing!=chosen.end()){group=existing->id;for(const auto& link:b.animations(b.folder(group))){held.insert(target_of(link));const int at=place(link.value("desc",std::string{}));next=at==INT_MAX?next+1:std::size_t(at)+1;}}
                    else {
                        std::set<std::string> names;const auto subfolders=f["_embedded"].value("categories",Json::object());for(const auto& cat:subfolders){const auto p=parts(cat.value("name",std::string{}));if(!p.empty())names.insert(p[0]);}
                        unsigned n=1;while(names.contains("Group "+std::to_string(n)))++n;
                        b.arrange(all);const auto at=std::find_if(all.begin(),all.end(),[&](const auto& entry){return entry.id==chosen[0].id;})-all.begin();
                        group=b.create(state_id,"Group "+std::to_string(n)+":OR"+std::to_string(at));
                    }
                    result.selected=group;result.refresh.insert(group);
                    for(const auto& entry:chosen){if(entry.id==group)continue;
                        for(const auto& link:entry.group?b.animations(b.folder(entry.id)):std::vector<Json>{entry.json})if(held.insert(target_of(link)).second)links.push_back(link_to(target_of(link),link.value("name",std::string{}),next++));}
                    // The new links first, so a failure leaves an animation twice rather than nowhere.
                    b.link_all(group,links);
                    for(const auto& entry:chosen)if(!entry.group)b.remove("/item/"+entry.id);
                }
                else if(edit.kind==Edit::ungroup_animations){
                    // Its animations (those in `items`, when given) take its place in the list, but for any already there.
                    auto list=b.entries(f);const auto found=std::find_if(list.begin(),list.end(),[&](const auto& entry){return entry.group && entry.id==edit.item;});if(holder!=state_id || found==list.end())throw std::runtime_error("Select a group");
                    auto members=b.entries(b.folder(edit.item));std::set<std::string> wanted,held;
                    for(const auto& id:edit.items)if(const auto member=locate(members,id);member!=members.end())wanted.insert(member->id);
                    for(const auto& entry:list)if(!entry.group)held.insert(target_of(entry.json));
                    const auto at=std::size_t(found-list.begin());Json links=Json::array();
                    for(const auto& member:members)if(!member.group && (edit.items.empty() || wanted.contains(member.id)) && held.insert(target_of(member.json)).second)links.push_back(link_to(target_of(member.json),member.name,at+links.size()));
                    b.arrange({list.begin()+std::ptrdiff_t(at)+1,list.end()},int(at+links.size()));b.arrange({list.begin(),found});
                    b.link_all(state_id,links);
                }
                else if(edit.kind==Edit::remove_animation || edit.kind==Edit::move_animation){
                    auto list=b.entries(f);const auto found=locate(list,edit.item);if(found==list.end())throw std::runtime_error("The animation is no longer in this list");
                    if(edit.kind==Edit::move_animation){
                        const auto index=found-list.begin(),next=index+(edit.direction<0?-1:1);if(next<0 || next>=std::ptrdiff_t(list.size()))throw std::runtime_error("Animation is already at the end");
                        std::swap(list[std::size_t(index)],list[std::size_t(next)]);b.arrange(list);
                    }
                    else if(found->group || !type(found->json,"type","link",24))throw std::runtime_error("Select an AO animation link");
                    else b.remove("/item/"+found->id);
                }
                else throw std::runtime_error("Unknown AO operation");
            }
        }
        result.success=true;
    }catch(const std::exception& e){result.message=e.what();if(edit.kind==Edit::outfit_set_base)result.message="Outfit worn, but the active outfit could not be updated: "+result.message;if(((edit.kind==Edit::outfit_save_as || edit.kind==Edit::outfit_duplicate) && !result.selected.empty()) || ((edit.kind==Edit::outfit_save_changes || edit.kind==Edit::outfit_edit) && !result.refresh.empty()))result.message+="; check the outfit in Inventory before retrying";}
    return result;
}
}
