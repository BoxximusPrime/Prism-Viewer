#include "texture_picker.h"
#include <algorithm>
#include <cctype>

namespace prism::picker {
namespace {
std::string lower(std::string_view text) {
    std::string out(text);
    for(auto& c:out)c=char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
std::string_view trim(std::string_view text) {
    while(!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))text.remove_prefix(1);
    while(!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))text.remove_suffix(1);
    return text;
}
bool is_texture(const session::InventoryItem& item) {
    return (item.type=="texture" || item.type=="0") && item.linked.empty();
}
struct Builtin {const char* id;const char* name;};
constexpr Builtin builtins[]{{default_texture,"Default"},{blank_texture,"Blank"},{transparent_texture,"Transparent"},{default_sculpt_texture,"Default sculpt"},
    {"3a367d1c-bef1-6d43-7595-e88c1e3aadb3","Invisible"},{"c228d1cf-4b5d-4ba8-84f4-899a0796aa97","Default avatar"},
    {"6522e74d-1660-4e7f-b601-6f48c1659a77","Default eyes"},{"7ca39b4c-bd19-4699-aff7-f93fd03d3e7b","Default hair"},{blank_material,"Blank material"}};
std::string plural(std::size_t count,const char* one,const char* many) {return std::to_string(count)+" "+(count==1 ? one : many);}
}

std::string builtin_name(const Uuid& id) {
    for(const auto& b:builtins)if(const auto parsed=session::parse_uuid(b.id);parsed && *parsed==id)return b.name;
    return {};
}

std::optional<Held> held_item(const session::InventoryItem& item,std::string folder,bool library,bool trash,const Uuid& agent,bool material) {
    if(material ? (item.type!="material" && item.type!="57") || !item.linked.empty() : !is_texture(item))return std::nullopt;
    const auto asset=session::parse_uuid(item.asset);
    if(!asset || *asset==Uuid{})return std::nullopt;
    Held held;held.asset=*asset;held.item=item.id;held.name=item.name;held.folder=std::move(folder);held.library=library;held.trash=trash;held.created=item.created_at;
    if(library) {held.copy=held.full=true;return held;}
    // Only the agent's own items count: an item is theirs when they own it.
    const auto owner=session::parse_uuid(item.owner);
    if(!owner || *owner!=agent || agent==Uuid{})return std::nullopt;
    held.copy=(item.owner_mask&session::permission_copy)!=0;
    held.full=held.copy && (item.owner_mask&session::permission_modify) && (item.owner_mask&session::permission_transfer);
    return held;
}

Holdings::Holdings(std::vector<Held> items) : items_(std::move(items)) {
    const auto score=[](const Held& h){return (h.library || h.copy ? 4 : 0)+(h.library || h.full ? 2 : 0)+(h.trash ? 0 : 1);};
    for(std::size_t i=0;i<items_.size();++i) {
        auto [it,added]=best_.try_emplace(items_[i].asset,i);
        if(!added && score(items_[i])>score(items_[it->second]))it->second=i;
    }
}

Access Holdings::access(const Uuid& id) const {
    if(id==Uuid{})return Access::none;
    if(!builtin_name(id).empty())return Access::builtin;
    const auto* held=find(id);
    if(!held)return Access::none;
    if(held->library)return Access::library;
    return held->copy ? Access::owned : Access::owned_no_copy;
}

const Held* Holdings::find(const Uuid& id) const {
    const auto found=best_.find(id);
    return found==best_.end() ? nullptr : &items_[found->second];
}

std::vector<Entry> inventory_entries(const Holdings& holdings,bool library) {
    std::vector<Entry> out;
    for(const auto& held:holdings.items()) {
        if(held.library!=library || held.trash)continue;
        Entry e;e.source=library ? Source::library : Source::inventory;e.asset=held.asset;e.key=held.item;e.name=held.name;e.detail=held.folder;
        e.usable=held.library || held.copy;e.full=held.full;
        out.push_back(std::move(e));
    }
    std::stable_sort(out.begin(),out.end(),[](const Entry& a,const Entry& b){
        const auto x=lower(a.name),y=lower(b.name);return x!=y ? x<y : a.detail<b.detail;
    });
    return out;
}

std::optional<Entry> held_entry(const Holdings& holdings,const Uuid& id,Source source) {
    const auto access=holdings.access(id);
    if(!usable(access))return std::nullopt;
    Entry e;e.source=source;e.asset=id;e.key=session::inventory_uuid(id);
    if(access==Access::builtin){e.name=builtin_name(id);e.detail="Built in";e.full=true;return e;}
    const auto* held=holdings.find(id);
    e.name=held->name;e.detail=held->library ? "Library" : held->folder;e.full=held->full;
    return e;
}

SceneTextures scene_entries(const Holdings& holdings,std::span<const SceneFace> faces) {
    struct Group {Uuid texture;bool selected=false;std::size_t selected_faces=0,faces=0;};
    std::vector<Group> groups;std::map<Uuid,std::size_t> index;
    // The selected object's textures come first, then the rest in the order they were seen.
    for(const bool selected:{true,false})for(const auto& face:faces) {
        if(face.selected!=selected || face.texture==Uuid{})continue;
        auto [it,added]=index.try_emplace(face.texture,groups.size());
        if(added)groups.push_back({face.texture,selected});
        auto& group=groups[it->second];++group.faces;if(selected)++group.selected_faces;
    }
    SceneTextures out;
    for(const auto& group:groups) {
        auto entry=held_entry(holdings,group.texture,Source::scene);
        if(!entry){out.hidden+=group.faces;continue;}
        entry->detail=group.selected ? "Selected object, "+plural(group.selected_faces,"face","faces") : "Nearby, "+plural(group.faces,"face","faces");
        out.entries.push_back(std::move(*entry));
    }
    return out;
}

void remember(std::vector<Entry>& recent,const Entry& entry,std::size_t limit) {
    std::erase_if(recent,[&](const Entry& e){return e.source==Source::local || entry.source==Source::local ? e.key==entry.key : e.asset==entry.asset;});
    recent.insert(recent.begin(),entry);
    if(recent.size()>limit)recent.resize(limit);
}

std::vector<Entry> recent_entries(const Holdings& holdings,std::span<const Entry> recent,std::span<const Entry> local) {
    std::vector<Entry> out;
    for(const auto& entry:recent) {
        if(entry.source==Source::local) {
            const auto found=std::find_if(local.begin(),local.end(),[&](const Entry& e){return e.key==entry.key;});
            // A file stays a file: it is applied as one, wherever it is listed.
            if(found!=local.end())out.push_back(*found);
            continue;
        }
        // Still held now, or it is left out.
        if(auto e=held_entry(holdings,entry.asset,Source::recent))out.push_back(std::move(*e));
    }
    return out;
}

std::optional<Uuid> query_uuid(std::string_view query) {
    const auto text=trim(query);
    if(text.size()!=36)return std::nullopt;
    return session::parse_uuid(text);
}

bool matches(const Entry& entry,std::string_view query) {
    if(const auto id=query_uuid(query))return entry.asset==*id;
    const auto haystack=lower(entry.name)+"\n"+lower(entry.detail);
    std::string word;
    const auto text=lower(trim(query));
    for(std::size_t i=0;i<=text.size();++i) {
        if(i==text.size() || std::isspace(static_cast<unsigned char>(text[i]))) {
            if(!word.empty() && haystack.find(word)==std::string::npos)return false;
            word.clear();
        } else word.push_back(text[i]);
    }
    return true;
}

std::string texture_label(const Holdings& holdings,const Uuid& id) {
    if(id==Uuid{})return "None";
    if(auto name=builtin_name(id);!name.empty())return name;
    if(const auto* held=holdings.find(id))return held->name;
    return "In use";
}

std::vector<QuickPick> quick_picks(Target target) {
    switch(target) {
    case Target::diffuse: return {{"Default",default_texture},{"Blank",blank_texture},{"Transparent",transparent_texture}};
    case Target::sculpt: return {{"Default",default_sculpt_texture}};
    case Target::projector: return {{"None",""},{"Blank",blank_texture}};
    case Target::profile: case Target::parcel_snapshot: case Target::parcel_media: case Target::environment: return {{"None",""}};
    case Target::outfit_photo: return {{"None",""}};
    case Target::wearable: return {{"Default",""},{"Blank",blank_texture}};
    case Target::wearable_alpha: return {{"Default",""},{"Invisible","3a367d1c-bef1-6d43-7595-e88c1e3aadb3"}};
    case Target::normal: case Target::specular: return {{"None",""},{"Blank",blank_texture}};
    case Target::material: return {{"None",""},{"Blank",blank_material}};
    }
    return {};
}

bool allows_local(Target target) {return target==Target::diffuse;}
}
