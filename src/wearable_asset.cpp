#include "wearable_asset.h"
#include <charconv>
#include <cstdio>
#include <vector>

namespace prism::session {
namespace {
std::string_view trim(std::string_view text) {
    while(!text.empty() && (text.front()==' ' || text.front()=='\t'))text.remove_prefix(1);
    while(!text.empty() && (text.back()==' ' || text.back()=='\t'))text.remove_suffix(1);
    return text;
}
// "key value" with any spaces or tabs between: the value, when the line starts with `key`.
std::optional<std::string_view> after(std::string_view line,std::string_view key) {
    line=trim(line);
    if(!line.starts_with(key) || line.size()==key.size() || (line[key.size()]!=' ' && line[key.size()]!='\t'))return std::nullopt;
    return trim(line.substr(key.size()));
}
template<class T> std::optional<T> number(std::string_view text) {
    T value{};const auto parsed=std::from_chars(text.data(),text.data()+text.size(),value);
    if(text.empty() || parsed.ec!=std::errc{} || parsed.ptr!=text.data()+text.size())return std::nullopt;
    return value;
}
struct Lines {
    std::vector<std::string_view> lines;std::size_t next=0;
    explicit Lines(std::string_view text) {
        while(!text.empty()) {
            auto end=text.find('\n');auto line=text.substr(0,end);
            if(!line.empty() && line.back()=='\r')line.remove_suffix(1);
            lines.push_back(line);text=end==text.npos ? std::string_view{} : text.substr(end+1);
        }
    }
    std::optional<std::string_view> raw() {if(next>=lines.size())return std::nullopt;return lines[next++];}
    // getNextPopulatedLine: blank lines are skipped.
    std::optional<std::string_view> populated() {
        while(next<lines.size()) {const auto line=lines[next++];if(!trim(line).empty())return line;}
        return std::nullopt;
    }
    // A "permissions 0" or "sale_info 0" block through its closing brace.
    std::optional<std::string> block(std::string_view key) {
        const auto head=populated();if(!head || after(*head,key)!=std::optional<std::string_view>{"0"})return std::nullopt;
        std::string text=std::string(*head)+"\n";
        while(const auto line=raw()) {
            text+=std::string(*line)+"\n";
            if(trim(*line)=="}")return text;
        }
        return std::nullopt;
    }
};
std::string one_line(std::string_view text) {
    std::string out;for(const char c:text)if(c!='\n' && c!='\r')out+=c;
    return out;
}
}
std::optional<WearableAsset> parse_wearable(std::string_view text) {
    Lines lines(text);WearableAsset asset;
    const auto header=lines.populated();if(!header)return std::nullopt;
    const auto version=after(*header,"LLWearable version");
    const auto number_version=version ? number<int>(*version) : std::nullopt;
    if(!number_version || (*number_version>22 && *number_version!=24))return std::nullopt;
    asset.version=*number_version;
    const auto name=lines.raw(),description=lines.raw();if(!name || !description)return std::nullopt;
    asset.name=*name;asset.description=*description;
    auto permissions=lines.block("permissions");if(!permissions)return std::nullopt;
    auto sale=lines.block("sale_info");if(!sale)return std::nullopt;
    asset.permissions=std::move(*permissions);asset.sale_info=std::move(*sale);
    const auto type_line=lines.populated();const auto type=type_line ? after(*type_line,"type") : std::nullopt;
    const auto type_number=type ? number<int>(*type) : std::nullopt;
    if(!type_number || *type_number<0 || *type_number>=32)return std::nullopt;
    asset.type=*type_number;
    const auto count_line=lines.populated();const auto count_text=count_line ? after(*count_line,"parameters") : std::nullopt;
    const auto count=count_text ? number<unsigned>(*count_text) : std::nullopt;
    if(!count || *count>1000)return std::nullopt;
    for(unsigned i=0;i<*count;++i) {
        const auto line=lines.populated();if(!line)return std::nullopt;
        const auto entry=trim(*line);const auto space=entry.find_first_of(" \t");if(space==entry.npos)return std::nullopt;
        const auto id=number<unsigned>(entry.substr(0,space));const auto weight=number<float>(trim(entry.substr(space)));
        if(!id || !weight)return std::nullopt;
        asset.parameters[*id]=*weight;
    }
    const auto textures_line=lines.populated();const auto textures_text=textures_line ? after(*textures_line,"textures") : std::nullopt;
    const auto textures=textures_text ? number<unsigned>(*textures_text) : std::nullopt;
    if(!textures || *textures>100)return std::nullopt;
    for(unsigned i=0;i<*textures;++i) {
        const auto line=lines.populated();if(!line)return std::nullopt;
        const auto entry=trim(*line);const auto space=entry.find_first_of(" \t");if(space==entry.npos)return std::nullopt;
        const auto te=number<unsigned>(entry.substr(0,space));const auto image=trim(entry.substr(space));
        if(!te || image.size()!=36)return std::nullopt;
        asset.textures[*te]=std::string(image);
    }
    return asset;
}
std::string wearable_weight_text(float weight) {
    char buffer[64];std::snprintf(buffer,sizeof buffer,"%.2f",double(weight));
    std::string r=buffer;
    while(!r.empty() && r.back()=='0')r.pop_back();
    if(!r.empty() && r.back()=='.')r.pop_back();
    else if(r.size()>1 && r[0]=='-' && r[1]=='0')r.erase(1,1);
    else if(!r.empty() && r[0]=='0')r.erase(0,1);
    return r;
}
std::string write_wearable(const WearableAsset& asset) {
    std::string text="LLWearable version "+std::to_string(asset.version)+"\n"+one_line(asset.name)+"\n"+one_line(asset.description)+"\n";
    text+=asset.permissions;text+=asset.sale_info;
    text+="type "+std::to_string(asset.type)+"\n";
    text+="parameters "+std::to_string(asset.parameters.size())+"\n";
    for(const auto& [id,weight]:asset.parameters)text+=std::to_string(id)+" "+wearable_weight_text(weight)+"\n";
    text+="textures "+std::to_string(asset.textures.size())+"\n";
    for(const auto& [te,image]:asset.textures)text+=std::to_string(te)+" "+image+"\n";
    return text;
}
const WearableKind* wearable_kind(std::string_view key) {
    for(const auto& kind:wearable_kinds)if(kind.key==key)return &kind;
    return nullptr;
}
const WearableKind* wearable_kind(unsigned type) {
    for(const auto& kind:wearable_kinds)if(kind.type==type)return &kind;
    return nullptr;
}
std::map<unsigned,std::string> default_wearable_textures(unsigned type) {
    // Texture entry numbers are LLAvatarAppearanceDefines' ETextureIndex; images are app_settings' UIImgDefault*UUID,
    // and IMG_DEFAULT_AVATAR where an entry names none.
    constexpr std::string_view avatar="c228d1cf-4b5d-4ba8-84f4-899a0796aa97",cloth="5748decc-f629-461c-9a36-a35a221fe21f",
        eyes="6522e74d-1660-4e7f-b601-6f48c1659a77",hair="7ca39b4c-bd19-4699-aff7-f93fd03d3e7b";
    struct Entry {unsigned te,type;std::string_view image;};
    constexpr Entry entries[]{
        {0,1,avatar},{1,4,cloth},{2,5,cloth},{3,3,eyes},{4,2,hair},{5,1,avatar},{6,1,avatar},{7,6,cloth},{12,7,cloth},{13,8,cloth},{14,8,cloth},
        {15,9,cloth},{16,10,cloth},{17,11,cloth},{18,12,cloth},{21,13,cloth},{22,13,cloth},{23,13,cloth},{24,13,cloth},{25,13,cloth},
        {26,14,avatar},{27,14,avatar},{28,14,avatar},{29,16,avatar},{30,16,avatar},{31,16,avatar},{32,16,avatar},{33,16,avatar},{34,16,avatar},
        {35,16,avatar},{36,16,avatar},{37,16,avatar},{38,16,avatar},{39,16,avatar}};
    std::map<unsigned,std::string> textures;
    for(const auto& entry:entries)if(entry.type==type)textures[entry.te]=std::string(entry.image);
    return textures;
}
std::string new_wearable_permissions(std::string_view agent) {
    const std::string id(agent),none="00000000-0000-0000-0000-000000000000";
    return "\tpermissions 0\n\t{\n\t\tbase_mask\t7fffffff\n\t\towner_mask\t7fffffff\n\t\tgroup_mask\t00000000\n\t\teveryone_mask\t00000000\n"
           "\t\tnext_owner_mask\t00082000\n\t\tcreator_id\t"+id+"\n\t\towner_id\t"+id+"\n\t\tlast_owner_id\t"+none+"\n\t\tgroup_id\t"+none+"\n\t}\n";
}
}
