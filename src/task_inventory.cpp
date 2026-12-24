#include "task_inventory.h"
#include "packet_reader.h"
#include "session_xml.h"
#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstring>
#include <span>

namespace prism::session {
namespace {
struct Writer {
    std::vector<std::uint8_t> bytes;
    void u8(std::uint8_t value) {bytes.push_back(value);}
    void u16(std::uint16_t value) {u8(std::uint8_t(value));u8(std::uint8_t(value>>8));}
    void u32(std::uint32_t value) {for(int i=0;i<4;++i)u8(std::uint8_t(value>>(i*8)));}
    void u64(std::uint64_t value) {u32(std::uint32_t(value));u32(std::uint32_t(value>>32));}
    void s32(std::int32_t value) {u32(std::uint32_t(value));}
    void f32(float value) {u32(std::bit_cast<std::uint32_t>(value));}
    void uuid(const Uuid& value) {bytes.insert(bytes.end(),value.begin(),value.end());}
    void identity(const CircuitIdentity& id) {uuid(id.agent);uuid(id.session);}
};
Packet make(MessageId id,bool reliable,Writer writer) {
    Packet result;result.message=id;result.reliable=reliable;result.payload=std::move(writer.bytes);return result;
}
constexpr MessageId request_task_inventory_id{Frequency::low,289},reply_task_inventory_id{Frequency::low,290},
    request_xfer_id{Frequency::low,156},send_xfer_packet_id{Frequency::high,18},confirm_xfer_packet_id{Frequency::high,19},
    abort_xfer_id{Frequency::low,157},transfer_request_id{Frequency::low,153},transfer_info_id{Frequency::low,154},
    transfer_packet_id{Frequency::high,17},transfer_abort_id{Frequency::low,155},get_script_running_id{Frequency::low,243},
    set_script_running_id{Frequency::low,245},script_reset_id{Frequency::low,246},remove_task_inventory_id{Frequency::low,287},
    update_task_inventory_id{Frequency::low,286},rez_script_id{Frequency::low,304},rez_object_id{Frequency::low,293};
constexpr std::int32_t channel_asset=2,source_sim_inventory_item=3,source_sim_estate=4,estate_covenant=0;
constexpr std::uint32_t xfer_last=0x80000000u;

std::string uuid_text(const Uuid& id) {
    constexpr char hex[]="0123456789abcdef";std::string s;s.reserve(36);
    for(unsigned i=0;i<16;++i){if(i==4 || i==6 || i==8 || i==10)s+='-';s+=hex[id[i]>>4];s+=hex[id[i]&15];}
    return s;
}
std::string_view trim(std::string_view s) {
    while(!s.empty() && (s.front()==' ' || s.front()=='\t' || s.front()=='\r'))s.remove_prefix(1);
    while(!s.empty() && (s.back()==' ' || s.back()=='\t' || s.back()=='\r'))s.remove_suffix(1);
    return s;
}
// A line's first word, and what follows the whitespace after it.
std::pair<std::string_view,std::string_view> key_value(std::string_view line) {
    line=trim(line);
    std::size_t end=0;while(end<line.size() && line[end]!=' ' && line[end]!='\t')++end;
    const auto key=line.substr(0,end);
    auto rest=line.substr(end);
    while(!rest.empty() && (rest.front()==' ' || rest.front()=='\t'))rest.remove_prefix(1);
    return {key,rest};
}
template<class T> bool number(std::string_view text,T& out,int base=10) {
    text=trim(text);
    const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),out,base);
    return error==std::errc{} && end!=text.data();
}
bool hex_mask(std::string_view text,std::uint32_t& out) {return number(text,out,16);}
// Names and descriptions run to a '|'; outside ASCII and control characters are shown as spaces.
std::string field_text(std::string_view value) {
    const auto bar=value.find('|');
    if(bar!=std::string_view::npos)value=value.substr(0,bar);
    std::string out(value);
    for(auto& c:out)if(static_cast<unsigned char>(c)<32 || static_cast<unsigned char>(c)>126)c=' ';
    return out;
}
std::string unescape(std::string_view text) {
    std::string out;out.reserve(text.size());
    for(std::size_t i=0;i<text.size();++i) {
        if(text[i]=='\\' && i+1<text.size()) {
            if(text[i+1]=='n'){out+='\n';++i;continue;}
            if(text[i+1]=='\\'){out+='\\';++i;continue;}
        }
        out+=text[i];
    }
    return out;
}
// The magic id the simulator XORs an asset id with when the item does not show it (shadow_id).
constexpr Uuid shadow_magic{0x3c,0x11,0x5e,0x51,0x04,0xf4,0x52,0x3c,0x9f,0xa6,0x98,0xaf,0xf1,0x03,0x47,0x30};

struct Lines {
    std::string_view text;
    bool next(std::string_view& line) {
        if(text.empty())return false;
        const auto end=text.find('\n');
        line=text.substr(0,end);
        text=end==std::string_view::npos ? std::string_view{} : text.substr(end+1);
        if(!line.empty() && line.back()=='\r')line.remove_suffix(1);
        return true;
    }
};
// Skips a block's lines up to its closing brace (the opening brace is already read).
void skip_block(Lines& lines) {
    std::string_view line;int depth=1;
    while(depth>0 && lines.next(line)) {
        const auto t=trim(line);
        if(t=="{")++depth;else if(t=="}")--depth;
    }
}
bool open_brace(Lines& lines) {
    std::string_view line;
    while(lines.next(line)) {const auto t=trim(line);if(t.empty())continue;return t=="{";}
    return false;
}
void read_permissions(Lines& lines,TaskItem& item) {
    if(!open_brace(lines))return;
    std::string_view line;
    while(lines.next(line)) {
        const auto [key,value]=key_value(line);
        if(key=="}")return;
        if(key=="{"){skip_block(lines);continue;}
        if(key=="base_mask")hex_mask(value,item.base_mask);
        else if(key=="owner_mask")hex_mask(value,item.owner_mask);
        else if(key=="group_mask")hex_mask(value,item.group_mask);
        else if(key=="everyone_mask")hex_mask(value,item.everyone_mask);
        else if(key=="next_owner_mask")hex_mask(value,item.next_owner_mask);
        else if(key=="creator_id"){if(auto id=parse_uuid(trim(value)))item.creator=*id;}
        else if(key=="owner_id"){if(auto id=parse_uuid(trim(value)))item.owner=*id;}
        else if(key=="last_owner_id"){if(auto id=parse_uuid(trim(value)))item.last_owner=*id;}
        else if(key=="group_id"){if(auto id=parse_uuid(trim(value)))item.group=*id;}
        else if(key=="group_owned"){int owned=0;if(number(value,owned))item.group_owned=owned!=0;}
    }
}
void read_sale(Lines& lines,TaskItem& item) {
    if(!open_brace(lines))return;
    std::string_view line;
    while(lines.next(line)) {
        const auto [key,value]=key_value(line);
        if(key=="}")return;
        if(key=="{"){skip_block(lines);continue;}
        if(key=="sale_type") {
            const auto v=trim(value);
            item.sale_type=v=="orig" ? sale_original : v=="copy" ? sale_copy : v=="cntn" ? sale_contents : sale_not;
        } else if(key=="sale_price"){std::int32_t price=0;if(number(value,price))item.sale_price=std::max(0,price);}
    }
}
}

std::int8_t asset_type_named(std::string_view name) {
    static constexpr std::pair<std::string_view,std::int8_t> names[]{
        {"texture",0},{"sound",1},{"callcard",2},{"landmark",3},{"script",4},{"clothing",5},{"object",6},{"notecard",7},
        {"category",8},{"lsltext",10},{"lslbyte",11},{"txtr_tga",12},{"bodypart",13},{"snd_wav",17},{"img_tga",18},
        {"jpeg",19},{"animatn",20},{"gesture",21},{"simstate",22},{"link",24},{"link_f",25},{"mesh",49},{"settings",56},
        {"material",57}};
    for(const auto& [text,value]:names)if(text==name)return value;
    return -1;
}
std::int8_t inventory_type_named(std::string_view name) {
    static constexpr std::pair<std::string_view,std::int8_t> names[]{
        {"texture",0},{"sound",1},{"callcard",2},{"landmark",3},{"object",6},{"notecard",7},{"category",8},{"root",9},
        {"script",10},{"snapshot",15},{"attach",17},{"wearable",18},{"animation",19},{"gesture",20},{"mesh",22},
        {"settings",25},{"material",26}};
    for(const auto& [text,value]:names)if(text==name)return value;
    return -1;
}

std::optional<TaskInventory> parse_task_inventory(std::string_view text) {
    TaskInventory inventory;bool root=false;
    Lines lines{text};std::string_view line;
    while(lines.next(line)) {
        const auto [keyword,rest]=key_value(line);
        if(keyword.empty())continue;
        if(keyword=="inv_object") {
            if(!open_brace(lines))break;
            Uuid id{};bool have=false;
            while(lines.next(line)) {
                const auto [key,value]=key_value(line);
                if(key=="}")break;
                if(key=="{"){skip_block(lines);continue;}
                if(key=="obj_id")if(auto parsed=parse_uuid(trim(value))){id=*parsed;have=true;}
            }
            // The first object block is the prim itself; any others (folders) are not listed.
            if(have && !root){inventory.root=id;root=true;}
            continue;
        }
        if(keyword!="inv_item") {
            // An unknown block is skipped whole.
            if(trim(rest).empty() || trim(rest)=="0") {
                std::string_view next;
                const auto saved=lines;
                if(lines.next(next) && trim(next)=="{")skip_block(lines);else lines=saved;
            }
            continue;
        }
        if(!open_brace(lines))break;
        TaskItem item;bool have_id=false,have_type=false;
        while(lines.next(line)) {
            const auto [key,value]=key_value(line);
            if(key=="}")break;
            if(key=="{"){skip_block(lines);continue;}
            if(key=="item_id"){if(auto id=parse_uuid(trim(value))){item.id=*id;have_id=true;}}
            else if(key=="parent_id"){if(auto id=parse_uuid(trim(value)))item.parent=*id;}
            else if(key=="permissions")read_permissions(lines,item);
            else if(key=="sale_info")read_sale(lines,item);
            else if(key=="asset_id"){if(auto id=parse_uuid(trim(value)))item.asset=*id;}
            else if(key=="shadow_id"){if(auto id=parse_uuid(trim(value)))for(std::size_t i=0;i<16;++i)item.asset[i]=std::uint8_t((*id)[i]^shadow_magic[i]);}
            else if(key=="type"){item.type=asset_type_named(trim(value));have_type=true;}
            else if(key=="inv_type")item.inventory_type=inventory_type_named(trim(value));
            else if(key=="flags")hex_mask(value,item.flags);
            else if(key=="name")item.name=field_text(value);
            else if(key=="desc") {
                // A description with no '|' carries on over the following lines.
                std::string description(value);
                while(description.find('|')==std::string::npos) {
                    std::string_view more;if(!lines.next(more))break;
                    description+='\n';description+=more;
                }
                description=unescape(description.substr(0,description.find('|')));
                for(auto& c:description)if(c!='\n' && (static_cast<unsigned char>(c)<32 || static_cast<unsigned char>(c)>126))c=' ';
                item.description=std::move(description);
            }
            else if(key=="creation_date"){std::int64_t date=0;if(number(value,date))item.created=date;}
        }
        if(have_id && have_type)inventory.items.push_back(std::move(item));
    }
    if(!root)return std::nullopt;
    return inventory;
}

Packet request_task_inventory(const CircuitIdentity& id,std::uint32_t local) {
    Writer w;w.identity(id);w.u32(local);return make(request_task_inventory_id,true,std::move(w));
}
std::optional<TaskInventoryReply> read_task_inventory_reply(const Packet& p) {
    if(p.message!=reply_task_inventory_id)return std::nullopt;
    PacketReader r(p.payload);
    TaskInventoryReply reply;reply.task=r.uuid();reply.serial=std::int16_t(r.u16());
    auto name=r.variable1();
    if(!r.ok())return std::nullopt;
    if(!name.empty() && name.back()==0)name=name.first(name.size()-1);
    reply.filename.assign(reinterpret_cast<const char*>(name.data()),name.size());
    // The name goes back to the simulator in RequestXfer; nothing that could be a path is accepted.
    if(std::any_of(reply.filename.begin(),reply.filename.end(),[](char c){return static_cast<unsigned char>(c)<32 || c=='/' || c=='\\' || c==':';}))
        return std::nullopt;
    return reply;
}
Packet request_xfer(std::uint64_t id,std::string_view filename) {
    Writer w;w.u64(id);
    const auto size=std::min<std::size_t>(filename.size(),254);
    w.u8(std::uint8_t(size+1));w.bytes.insert(w.bytes.end(),filename.begin(),filename.begin()+std::ptrdiff_t(size));w.u8(0);
    w.u8(4);      // FilePath: the cache directory
    w.u8(1);      // DeleteOnCompletion
    w.u8(0);      // UseBigPackets
    w.uuid({});   // VFileID
    w.u16(std::uint16_t(std::int16_t(-1))); // VFileType
    return make(request_xfer_id,true,std::move(w));
}
std::optional<XferPacket> read_xfer_packet(const Packet& p) {
    if(p.message!=send_xfer_packet_id)return std::nullopt;
    PacketReader r(p.payload);
    XferPacket packet;packet.id=r.u64();const auto number=r.u32();
    const auto data=r.variable2();
    if(!r.done())return std::nullopt;
    packet.number=number&0x0fffffffu;packet.last=(number&xfer_last)!=0;packet.data.assign(data.begin(),data.end());
    return packet;
}
Packet confirm_xfer_packet(std::uint64_t id,std::uint32_t number) {
    Writer w;w.u64(id);w.u32(number);return make(confirm_xfer_packet_id,false,std::move(w));
}
Packet abort_xfer(std::uint64_t id,std::int32_t result) {
    Writer w;w.u64(id);w.s32(result);return make(abort_xfer_id,false,std::move(w));
}
std::optional<std::pair<std::uint64_t,std::int32_t>> read_abort_xfer(const Packet& p) {
    if(p.message!=abort_xfer_id)return std::nullopt;
    PacketReader r(p.payload);const auto id=r.u64();const auto result=std::int32_t(r.u32());
    if(!r.done())return std::nullopt;
    return std::pair{id,result};
}

Packet transfer_request(const CircuitIdentity& id,const Uuid& transfer,const TaskAsset& asset) {
    Writer w;w.uuid(transfer);w.s32(channel_asset);w.s32(source_sim_inventory_item);w.f32(101.f);
    Writer params;params.identity(id);params.uuid(asset.owner);params.uuid(asset.object);params.uuid(asset.item);
    params.uuid(asset.asset);params.s32(asset.type);
    w.u16(std::uint16_t(params.bytes.size()));w.bytes.insert(w.bytes.end(),params.bytes.begin(),params.bytes.end());
    return make(transfer_request_id,true,std::move(w));
}
Packet transfer_estate_request(const CircuitIdentity& id,const Uuid& transfer) {
    Writer w;w.uuid(transfer);w.s32(channel_asset);w.s32(source_sim_estate);w.f32(101.f);
    Writer params;params.identity(id);params.s32(estate_covenant);
    w.u16(std::uint16_t(params.bytes.size()));w.bytes.insert(w.bytes.end(),params.bytes.begin(),params.bytes.end());
    return make(transfer_request_id,true,std::move(w));
}
std::optional<TransferInfo> read_transfer_info(const Packet& p) {
    if(p.message!=transfer_info_id)return std::nullopt;
    PacketReader r(p.payload);
    TransferInfo info;info.id=r.uuid();info.channel=std::int32_t(r.u32());info.target=std::int32_t(r.u32());
    info.status=std::int32_t(r.u32());info.size=std::int32_t(r.u32());r.variable2();
    if(!r.done())return std::nullopt;
    return info;
}
std::optional<TransferData> read_transfer_packet(const Packet& p) {
    if(p.message!=transfer_packet_id)return std::nullopt;
    PacketReader r(p.payload);
    TransferData data;data.id=r.uuid();data.channel=std::int32_t(r.u32());data.number=std::int32_t(r.u32());
    data.status=std::int32_t(r.u32());const auto bytes=r.variable2();
    if(!r.done() || bytes.size()>2048)return std::nullopt;
    data.data.assign(bytes.begin(),bytes.end());
    return data;
}
Packet transfer_abort(const Uuid& transfer) {
    Writer w;w.uuid(transfer);w.s32(channel_asset);return make(transfer_abort_id,false,std::move(w));
}
std::optional<Uuid> read_transfer_abort(const Packet& p) {
    if(p.message!=transfer_abort_id)return std::nullopt;
    PacketReader r(p.payload);const auto id=r.uuid();r.u32();
    if(!r.done())return std::nullopt;
    return id;
}

Packet get_script_running(const Uuid& object,const Uuid& item) {
    Writer w;w.uuid(object);w.uuid(item);return make(get_script_running_id,true,std::move(w));
}
Packet set_script_running(const CircuitIdentity& id,const Uuid& object,const Uuid& item,bool running) {
    Writer w;w.identity(id);w.uuid(object);w.uuid(item);w.u8(running ? 1 : 0);return make(set_script_running_id,true,std::move(w));
}
Packet script_reset(const CircuitIdentity& id,const Uuid& object,const Uuid& item) {
    Writer w;w.identity(id);w.uuid(object);w.uuid(item);return make(script_reset_id,true,std::move(w));
}
Packet remove_task_inventory(const CircuitIdentity& id,std::uint32_t local,const Uuid& item) {
    Writer w;w.identity(id);w.u32(local);w.uuid(item);return make(remove_task_inventory_id,true,std::move(w));
}
Packet move_task_inventory(const CircuitIdentity& id,const Uuid& folder,std::uint32_t local,const Uuid& item) {
    Writer w;w.identity(id);w.uuid(folder);w.u32(local);w.uuid(item);return make(MessageId{Frequency::low,288},true,std::move(w));
}

namespace {
std::uint32_t uuid_sum(const Uuid& id) {
    std::uint32_t sum=0;
    for(std::size_t i=0;i<16;i+=4)sum+=std::uint32_t(id[i])|(std::uint32_t(id[i+1])<<8)|(std::uint32_t(id[i+2])<<16)|(std::uint32_t(id[i+3])<<24);
    return sum;
}
// A one-byte-length string as the reference viewer writes it: with its NUL, or nothing at all when empty.
bool text1(Writer& w,const std::string& text) {
    if(text.size()>254 || text.find(char(0))!=std::string::npos)return false;
    if(text.empty()){w.u8(0);return true;}
    w.u8(std::uint8_t(text.size()+1));w.bytes.insert(w.bytes.end(),text.begin(),text.end());w.u8(0);
    return true;
}
bool item_block(Writer& w,const TaskItem& item) {
    w.uuid(item.id);w.uuid(item.parent);w.uuid(item.creator);w.uuid(item.owner);w.uuid(item.group);
    w.u32(item.base_mask);w.u32(item.owner_mask);w.u32(item.group_mask);w.u32(item.everyone_mask);w.u32(item.next_owner_mask);
    w.u8(item.group_owned ? 1 : 0);w.uuid({}); // TransactionID
    w.u8(std::uint8_t(item.type));w.u8(std::uint8_t(item.inventory_type));w.u32(item.flags);
    w.u8(item.sale_type);w.s32(item.sale_price);
    if(!text1(w,item.name) || !text1(w,item.description))return false;
    w.s32(std::int32_t(item.created));w.u32(inventory_crc(item));
    return true;
}
}

std::uint32_t inventory_crc(const TaskItem& item) {
    std::uint32_t crc=uuid_sum(item.id)+uuid_sum(item.parent);
    crc+=uuid_sum(item.creator)+uuid_sum(item.owner)+uuid_sum(item.last_owner)+uuid_sum(item.group);
    crc+=item.base_mask+item.owner_mask+item.everyone_mask+item.group_mask;
    crc+=uuid_sum(item.asset);
    crc+=std::uint32_t(std::int32_t(item.type))+std::uint32_t(std::int32_t(item.inventory_type))+item.flags;
    crc+=std::uint32_t(item.sale_price)+std::uint32_t(item.sale_type)*0x07073096u;
    crc+=std::uint32_t(item.created);
    return crc+uuid_sum(item.thumbnail);
}

std::optional<Packet> rez_script(const CircuitIdentity& id,std::uint32_t local,const TaskItem& item,bool enabled) {
    if(!local || item.type!=asset_lsl_text)return std::nullopt;
    Writer w;w.identity(id);w.uuid({}); // GroupID: no active group is known
    w.u32(local);w.u8(enabled ? 1 : 0);
    if(!item_block(w,item))return std::nullopt;
    // NewScriptInfo, a variable block some simulators know, is left off: a missing block at the end reads as none.
    return make(rez_script_id,true,std::move(w));
}
std::optional<Packet> rez_object(const CircuitIdentity& id,const RezRequest& rez) {
    const auto& item=rez.item;
    if(item.id==Uuid{} || item.type!=asset_object)return std::nullopt;
    for(const auto* point:{&rez.ray_start,&rez.ray_end})for(const float v:*point)if(!std::isfinite(v))return std::nullopt;
    Writer w;w.identity(id);w.uuid({}); // GroupID: no active group is known
    w.uuid(rez.from_task);              // FromTaskID
    w.u8(rez.bypass_raycast ? 1 : 0);
    for(const float v:rez.ray_start)w.f32(v);
    for(const float v:rez.ray_end)w.f32(v);
    w.uuid(rez.ray_target);w.u8(0); // RayEndIsIntersection
    w.u8(rez.rez_selected ? 1 : 0);w.u8(rez.remove_item ? 1 : 0);
    w.u32(item.flags);w.u32(item.group_mask);w.u32(item.everyone_mask);w.u32(item.next_owner_mask);
    if(!item_block(w,item))return std::nullopt;
    return make(rez_object_id,true,std::move(w));
}
std::optional<Packet> update_task_inventory(const CircuitIdentity& id,std::uint32_t local,const TaskItem& item) {
    if(!local || item.id==Uuid{} || item.type<0)return std::nullopt;
    Writer w;w.identity(id);w.u32(local);w.u8(0); // Key 0: the item is named by its id
    if(!item_block(w,item))return std::nullopt;
    return make(update_task_inventory_id,true,std::move(w));
}
TaskItem new_script_item(const Uuid& agent,const Uuid& object,std::int64_t now,std::string description) {
    TaskItem item;item.parent=object;item.creator=item.owner=agent;
    item.base_mask=item.owner_mask=0x7fffffffu;item.next_owner_mask=permission_move|permission_transfer;
    item.type=asset_lsl_text;item.inventory_type=10;item.sale_type=sale_not;item.sale_price=10;
    item.name="New Script";item.description=std::move(description);item.created=now;
    return item;
}

std::vector<ScriptRunning> read_script_running(const Value& body) {
    std::vector<ScriptRunning> result;
    const auto* object=std::get_if<Value::Object>(&body.data);if(!object)return result;
    const auto found=object->find("Script");if(found==object->end())return result;
    const auto* list=std::get_if<Value::Array>(&found->second.data);if(!list)return result;
    for(const auto& entry:*list) {
        const auto* map=std::get_if<Value::Object>(&entry.data);if(!map)continue;
        const auto uuid=[&](std::string_view key)->std::optional<Uuid> {
            const auto it=map->find(key);if(it==map->end())return std::nullopt;
            const auto* text=std::get_if<std::string>(&it->second.data);return text ? parse_uuid(*text) : std::nullopt;
        };
        const auto flag=[&](std::string_view key) {
            const auto it=map->find(key);if(it==map->end())return false;
            if(const auto* b=std::get_if<bool>(&it->second.data))return *b;
            if(const auto* i=std::get_if<std::int64_t>(&it->second.data))return *i!=0;
            return false;
        };
        const auto object_id=uuid("ObjectID"),item_id=uuid("ItemID");
        if(!object_id || !item_id)continue;
        result.push_back({*object_id,*item_id,flag("Running"),flag("Mono"),flag("Luau"),flag("LuauLanguage")});
        if(result.size()>=64)break;
    }
    return result;
}

bool task_zero_coded(MessageId message) {
    return message==request_xfer_id || message==transfer_request_id || message==transfer_abort_id || message==remove_task_inventory_id ||
           message==update_task_inventory_id || message==rez_script_id || message==rez_object_id;
}
bool task_message(MessageId message) {
    return message==reply_task_inventory_id || message==send_xfer_packet_id || message==abort_xfer_id ||
           message==transfer_info_id || message==transfer_packet_id || message==transfer_abort_id;
}

TaskReply refused(const TaskRequest& request) {
    TaskReply reply;reply.object=request.object.id;reply.item=request.asset.item;
    reply.kind=request.kind==TaskRequest::Kind::script_text ? TaskReply::Kind::script_text : TaskReply::Kind::contents;
    reply.status=transfer_error;
    return reply;
}

std::vector<Packet> TaskDownloads::request(const CircuitIdentity& id,const TaskRequest& request,const Uuid& transfer,Clock::time_point now) {
    std::vector<Packet> out;
    const auto& object=request.object;
    switch(request.kind) {
    case TaskRequest::Kind::contents: {
        auto& entry=contents_[object.id];
        if(entry.xfer)out.push_back(abort_xfer(*entry.xfer,-1));
        entry=Contents{};entry.heard=now;entry.asked=true;
        watched_[object.id]=now;
        if(watched_.size()>32)watched_.erase(std::min_element(watched_.begin(),watched_.end(),[](const auto& a,const auto& b){return a.second<b.second;}));
        out.push_back(request_task_inventory(id,object.local));
        break;
    }
    case TaskRequest::Kind::script_text: {
        if(scripts_.size()>=8)break;
        Script script;script.asset=request.asset;script.asset.object=object.id;script.heard=now;
        out.push_back(transfer_request(id,transfer,script.asset));
        scripts_.insert_or_assign(transfer,std::move(script));
        break;
    }
    case TaskRequest::Kind::covenant: {
        if(scripts_.size()>=8)break;
        Script script;script.kind=TaskReply::Kind::covenant;script.asset.item=script.asset.asset=request.asset.asset;script.heard=now;
        out.push_back(transfer_estate_request(id,transfer));
        scripts_.insert_or_assign(transfer,std::move(script));
        break;
    }
    case TaskRequest::Kind::running: out.push_back(get_script_running(object.id,request.asset.item));break;
    case TaskRequest::Kind::set_running: out.push_back(set_script_running(id,object.id,request.asset.item,request.running));break;
    case TaskRequest::Kind::reset: out.push_back(script_reset(id,object.id,request.asset.item));break;
    case TaskRequest::Kind::remove: out.push_back(remove_task_inventory(id,object.local,request.asset.item));break;
    case TaskRequest::Kind::move: out.push_back(move_task_inventory(id,request.folder,object.local,request.asset.item));break;
    case TaskRequest::Kind::create_script:
    case TaskRequest::Kind::add_item: {
        auto item=request.item;item.parent=object.id;
        auto packet=item.type==asset_lsl_text ? rez_script(id,object.local,item,request.running) : update_task_inventory(id,object.local,item);
        if(packet)out.push_back(std::move(*packet));
        break;
    }
    case TaskRequest::Kind::update_item: {
        auto item=request.item;item.parent=object.id;
        if(auto packet=update_task_inventory(id,object.local,item))out.push_back(std::move(*packet));
        break;
    }
    case TaskRequest::Kind::rez_object:
        if(auto packet=rez_object(id,request.rez))out.push_back(std::move(*packet));
        break;
    }
    return out;
}

void TaskDownloads::finish_contents(Uuid task,Contents& entry,std::vector<TaskReply>& replies) {
    TaskReply reply;reply.kind=TaskReply::Kind::contents;reply.object=task;reply.serial=entry.serial;
    const std::string_view text(reinterpret_cast<const char*>(entry.data.data()),entry.data.size());
    reply.inventory=parse_task_inventory(text);
    reply.ok=reply.inventory.has_value();
    replies.push_back(std::move(reply));
    contents_.erase(task);
}

TaskReply TaskDownloads::script_reply(const Script& script) {
    TaskReply reply;reply.kind=script.kind;reply.object=script.asset.object;reply.item=script.asset.item;return reply;
}
bool TaskDownloads::feed_script(const Uuid& transfer,Script& script,std::int32_t status,std::vector<std::uint8_t> data,std::vector<TaskReply>& replies) {
    auto reply=script_reply(script);
    if(status!=transfer_ok && status!=transfer_done) {
        reply.status=status;replies.push_back(std::move(reply));scripts_.erase(transfer);return true;
    }
    if(script.data.size()+data.size()>text_limit) {
        reply.status=transfer_error;replies.push_back(std::move(reply));scripts_.erase(transfer);return true;
    }
    script.data.insert(script.data.end(),data.begin(),data.end());
    ++script.next;
    if(status!=transfer_done)return false;
    // The text ends at its first NUL (uploaded scripts carry one).
    const auto end=std::find(script.data.begin(),script.data.end(),std::uint8_t(0));
    reply.text.assign(script.data.begin(),end);
    reply.ok=true;reply.status=transfer_done;
    replies.push_back(std::move(reply));scripts_.erase(transfer);
    return true;
}

std::vector<Packet> TaskDownloads::receive(const Packet& packet,std::uint64_t xfer,std::vector<TaskReply>& replies,Clock::time_point now) {
    std::vector<Packet> out;
    if(auto reply=read_task_inventory_reply(packet)) {
        // A prim asked about, or one asked about recently whose contents the simulator says have changed.
        auto found=contents_.find(reply->task);
        if(found==contents_.end()) {
            const auto watched=watched_.find(reply->task);
            if(watched==watched_.end() || now-watched->second>std::chrono::minutes(10))return out;
            found=contents_.emplace(reply->task,Contents{}).first;
        }
        auto& entry=found->second;
        if(entry.xfer)out.push_back(abort_xfer(*entry.xfer,-1));
        entry.xfer.reset();entry.data.clear();entry.next=0;entry.size=-1;entry.serial=reply->serial;entry.heard=now;
        if(reply->filename.empty()) {
            TaskReply empty;empty.kind=TaskReply::Kind::contents;empty.object=reply->task;empty.ok=true;empty.serial=reply->serial;
            empty.inventory=TaskInventory{reply->task,{}};
            replies.push_back(std::move(empty));contents_.erase(found);
            return out;
        }
        entry.xfer=xfer;
        out.push_back(request_xfer(xfer,reply->filename));
        return out;
    }
    if(auto data=read_xfer_packet(packet)) {
        const auto found=std::find_if(contents_.begin(),contents_.end(),[&](const auto& e){return e.second.xfer==data->id;});
        if(found==contents_.end())return out;
        auto& entry=found->second;
        // Only the packet expected next is taken; the one before it is confirmed again (our confirm was lost).
        if(data->number+1==entry.next){out.push_back(confirm_xfer_packet(data->id,data->number));return out;}
        if(data->number!=entry.next)return out;
        std::span<const std::uint8_t> bytes=data->data;
        if(data->number==0) {
            if(bytes.size()<4)return out;
            entry.size=std::int64_t(std::uint32_t(bytes[0])|(std::uint32_t(bytes[1])<<8)|(std::uint32_t(bytes[2])<<16)|(std::uint32_t(bytes[3])<<24));
            bytes=bytes.subspan(4);
        }
        out.push_back(confirm_xfer_packet(data->id,data->number));
        entry.heard=now;++entry.next;
        if(entry.data.size()+bytes.size()>file_limit || entry.size>std::int64_t(file_limit)) {
            out.push_back(abort_xfer(data->id,-1));
            TaskReply failed;failed.kind=TaskReply::Kind::contents;failed.object=found->first;
            replies.push_back(std::move(failed));contents_.erase(found);
            return out;
        }
        entry.data.insert(entry.data.end(),bytes.begin(),bytes.end());
        if(data->last)finish_contents(found->first,entry,replies);
        return out;
    }
    if(auto abort=read_abort_xfer(packet)) {
        const auto found=std::find_if(contents_.begin(),contents_.end(),[&](const auto& e){return e.second.xfer==abort->first;});
        if(found!=contents_.end()) {
            TaskReply failed;failed.kind=TaskReply::Kind::contents;failed.object=found->first;
            replies.push_back(std::move(failed));contents_.erase(found);
        }
        return out;
    }
    if(auto info=read_transfer_info(packet)) {
        const auto found=scripts_.find(info->id);
        if(found==scripts_.end())return out;
        auto& script=found->second;script.heard=now;
        if(info->status!=transfer_ok) {
            auto failed=script_reply(script);failed.status=info->status;replies.push_back(std::move(failed));scripts_.erase(found);
            return out;
        }
        if(info->size<0 || std::size_t(info->size)>text_limit) {
            out.push_back(transfer_abort(info->id));
            auto failed=script_reply(script);failed.status=transfer_error;replies.push_back(std::move(failed));scripts_.erase(found);
            return out;
        }
        script.info=true;
        // Packets that came before the reply are taken now, in order.
        while(true) {
            const auto early=script.early.find(script.next);
            if(early==script.early.end())break;
            auto [status,bytes]=std::move(early->second);script.early.erase(early);
            if(feed_script(info->id,script,status,std::move(bytes),replies))break;
        }
        return out;
    }
    if(auto data=read_transfer_packet(packet)) {
        const auto found=scripts_.find(data->id);
        if(found==scripts_.end())return out;
        auto& script=found->second;script.heard=now;
        if(!script.info || data->number!=script.next) {
            if(data->number>=script.next && script.early.size()<100)script.early.try_emplace(data->number,data->status,std::move(data->data));
            return out;
        }
        if(feed_script(data->id,script,data->status,std::move(data->data),replies))return out;
        while(true) {
            const auto it=scripts_.find(data->id);if(it==scripts_.end())break;
            const auto early=it->second.early.find(it->second.next);
            if(early==it->second.early.end())break;
            auto [status,bytes]=std::move(early->second);it->second.early.erase(early);
            if(feed_script(data->id,it->second,status,std::move(bytes),replies))break;
        }
        return out;
    }
    if(auto transfer=read_transfer_abort(packet)) {
        const auto found=scripts_.find(*transfer);
        if(found!=scripts_.end()) {
            auto failed=script_reply(found->second);failed.status=transfer_abort_status;
            replies.push_back(std::move(failed));scripts_.erase(found);
        }
    }
    return out;
}

std::vector<Packet> TaskDownloads::expire(Clock::time_point now,std::vector<TaskReply>& replies,std::chrono::seconds timeout) {
    std::vector<Packet> out;
    for(auto it=contents_.begin();it!=contents_.end();) {
        if(now-it->second.heard<timeout){++it;continue;}
        if(it->second.xfer)out.push_back(abort_xfer(*it->second.xfer,-1));
        TaskReply failed;failed.kind=TaskReply::Kind::contents;failed.object=it->first;
        replies.push_back(std::move(failed));it=contents_.erase(it);
    }
    for(auto it=scripts_.begin();it!=scripts_.end();) {
        if(now-it->second.heard<timeout){++it;continue;}
        out.push_back(transfer_abort(it->first));
        auto failed=script_reply(it->second);failed.status=transfer_error;
        replies.push_back(std::move(failed));it=scripts_.erase(it);
    }
    return out;
}

std::size_t TaskDownloads::active() const {return contents_.size()+scripts_.size();}

std::string update_script_task_body(const Uuid& object,const Uuid& item,bool running,std::string_view target) {
    std::string body="<?xml version=\"1.0\" ?><llsd><map><key>task_id</key><uuid>"+uuid_text(object)+"</uuid><key>item_id</key><uuid>"+
        uuid_text(item)+"</uuid><key>is_script_running</key><boolean>"+(running ? "1" : "0")+"</boolean><key>target</key><string>";
    for(const char c:target)if(std::isalnum(static_cast<unsigned char>(c)) || c=='-')body+=c;
    body+="</string></map></llsd>";
    return body;
}

std::string update_script_agent_body(const Uuid& item,std::string_view target) {
    std::string body="<?xml version=\"1.0\" ?><llsd><map><key>item_id</key><uuid>"+uuid_text(item)+"</uuid><key>target</key><string>";
    for(const char c:target)if(std::isalnum(static_cast<unsigned char>(c)) || c=='-')body+=c;
    body+="</string></map></llsd>";
    return body;
}

std::string update_notecard_body(const Uuid& object,const Uuid& item) {
    std::string body="<?xml version=\"1.0\" ?><llsd><map>";
    if(object!=Uuid{})body+="<key>task_id</key><uuid>"+uuid_text(object)+"</uuid>";
    return body+"<key>item_id</key><uuid>"+uuid_text(item)+"</uuid></map></llsd>";
}

namespace {
const Value* member(const Value::Object& map,std::string_view key) {const auto it=map.find(key);return it==map.end() ? nullptr : &it->second;}
std::string text_of(const Value* value) {
    if(!value)return {};
    if(const auto* s=std::get_if<std::string>(&value->data))return *s;
    return {};
}
// A failed capability says why as {error:{message}} or {message}.
std::string error_of(const Value::Object& map) {
    if(const auto* error=member(map,"error")) {
        if(const auto* inner=std::get_if<Value::Object>(&error->data)) {
            auto message=text_of(member(*inner,"message"));
            if(message.empty())message=text_of(member(*inner,"label"));
            return message.empty() ? std::string("The simulator refused the upload.") : message;
        }
        auto message=text_of(error);
        return message.empty() ? std::string("The simulator refused the upload.") : message;
    }
    return {};
}
}

std::string create_task_notecard_body(const Uuid& object,std::string_view name,std::string_view description) {
    const auto text=[](std::string_view in) {
        std::string out;
        for(const char c:in)switch(c) {
        case '&': out+="&amp;";break;
        case '<': out+="&lt;";break;
        case '>': out+="&gt;";break;
        default: if(static_cast<unsigned char>(c)>=32)out+=c;
        }
        return out;
    };
    const auto number=[](std::string_view key,std::uint32_t value){return "<key>"+std::string(key)+"</key><integer>"+std::to_string(value)+"</integer>";};
    return "<?xml version=\"1.0\" ?><llsd><map><key>object_id</key><uuid>"+uuid_text(object)+"</uuid>"+
        number("inventory_type",std::uint32_t(asset_notecard))+number("asset_type",std::uint32_t(asset_notecard))+number("sub_type",0)+
        "<key>name</key><string>"+text(name)+"</string><key>description</key><string>"+text(description)+"</string><key>permissions</key><map>"+
        number("base",0x7fffffffu)+number("owner",0x7fffffffu)+number("everyone",0)+number("group",0)+
        number("next_owner",permission_move|permission_transfer)+"</map><key>params</key><map/></map></llsd>";
}

std::string read_task_item_created(std::string_view llsd) {
    const auto value=parse_llsd(llsd);
    const auto* map=value ? std::get_if<Value::Object>(&value->data) : nullptr;
    if(!map)return "The simulator's reply could not be read.";
    if(const auto* success=member(*map,"success")) {
        if(const auto* b=std::get_if<bool>(&success->data);b && *b)return {};
        if(const auto* i=std::get_if<std::int64_t>(&success->data);i && *i)return {};
    }
    const auto message=text_of(member(*map,"message"));
    return message.empty() ? std::string("The simulator refused the new notecard.") : message;
}

UploadStart read_upload_start(std::string_view llsd) {
    UploadStart start;
    const auto value=parse_llsd(llsd);
    const auto* map=value ? std::get_if<Value::Object>(&value->data) : nullptr;
    if(!map){start.error="The simulator's reply could not be read.";return start;}
    start.error=error_of(*map);
    if(!start.error.empty())return start;
    start.uploader=text_of(member(*map,"uploader"));
    if(start.uploader.empty())start.error="The simulator did not accept the script.";
    return start;
}

ScriptSave read_script_save(std::string_view llsd) {
    ScriptSave save;
    const auto value=parse_llsd(llsd);
    const auto* map=value ? std::get_if<Value::Object>(&value->data) : nullptr;
    if(!map){save.failure="The simulator's reply could not be read.";return save;}
    save.failure=error_of(*map);
    if(!save.failure.empty())return save;
    if(text_of(member(*map,"state"))!="complete"){save.failure="The upload was not completed.";return save;}
    save.saved=true;
    if(const auto* compiled=member(*map,"compiled")) {
        if(const auto* b=std::get_if<bool>(&compiled->data))save.compiled=*b;
        else if(const auto* i=std::get_if<std::int64_t>(&compiled->data))save.compiled=*i!=0;
    }
    if(const auto* errors=member(*map,"errors"))if(const auto* list=std::get_if<Value::Array>(&errors->data))
        for(const auto& entry:*list) {
            auto line=text_of(&entry);
            std::erase_if(line,[](char c){return static_cast<unsigned char>(c)<32 && c!='\t';});
            if(!line.empty() && save.errors.size()<200)save.errors.push_back(std::move(line));
        }
    if(const auto* asset=member(*map,"new_asset"))if(auto id=parse_uuid(text_of(asset)))save.asset=*id;
    return save;
}

std::optional<ScriptError> parse_script_error(std::string_view text) {
    text=trim(text);
    if(text.empty() || text.front()!='(')return std::nullopt;
    const auto comma=text.find(','),close=text.find(')');
    if(comma==std::string_view::npos || close==std::string_view::npos || comma>close)return std::nullopt;
    ScriptError error;
    if(!number(text.substr(1,comma-1),error.line) || !number(text.substr(comma+1,close-comma-1),error.column))return std::nullopt;
    auto rest=trim(text.substr(close+1));
    if(!rest.empty() && rest.front()==':')rest=trim(rest.substr(1));
    error.message=std::string(rest);
    return error;
}

}
