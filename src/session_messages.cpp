#include "session_messages.h"
#include "view_distance.h"
#include "packet_reader.h"
#include "session_xml.h"
#include "io_counters.h"
#include <algorithm>
#include <bit>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstring>
#include <format>
#include <random>

namespace prism::session {
namespace {
// What an alert's extra parameters (LLSD as XML, notation or binary) hold under `key`: a whole number, or a string.
std::string_view alert_text(std::span<const std::uint8_t> bytes) {return {reinterpret_cast<const char*>(bytes.data()),bytes.size()};}
std::optional<std::size_t> alert_value(std::string_view text,std::string_view key) {
    auto at=text.find(key);if(at==text.npos)return {};
    at+=key.size();
    const auto skip=[&](std::string_view chars){while(at<text.size() && chars.find(text[at])!=chars.npos)++at;};
    // Notation closes the key's quote, then a colon; the value's own quote is for the caller.
    if(at<text.size() && (text[at]=='\'' || text[at]=='"'))++at;
    skip(" :\t\r\n");
    if(text.substr(at).starts_with("</key>")){at+=6;skip(" \t\r\n");}
    return at;
}
std::optional<std::int64_t> alert_number(std::span<const std::uint8_t> bytes,std::string_view key) {
    const auto text=alert_text(bytes);
    auto found=alert_value(text,key);if(!found)return {};
    auto at=*found;
    if(at<text.size() && text[at]=='<') {const auto close=text.find('>',at);if(close==text.npos)return {};at=close+1;}
    else if(at<text.size() && (text[at]=='i' || text[at]=='r')) {
        const bool decimal=at+1<text.size() && (std::isdigit(static_cast<unsigned char>(text[at+1])) || text[at+1]=='-');
        if(!decimal) {
            if(text[at]!='i' || at+5>text.size())return {};
            std::uint32_t value=0;for(int i=1;i<=4;++i)value=(value<<8)|static_cast<unsigned char>(text[at+i]);
            return std::int32_t(value);
        }
        ++at;
    }
    const bool negative=at<text.size() && text[at]=='-';if(negative)++at;
    std::int64_t value=0;unsigned digits=0;
    while(at<text.size() && std::isdigit(static_cast<unsigned char>(text[at]))) {value=value*10+(text[at]-'0');++at;if(++digits>9)return {};}
    if(!digits)return {};
    return negative ? -value : value;
}
std::optional<std::string> alert_string(std::span<const std::uint8_t> bytes,std::string_view key) {
    const auto text=alert_text(bytes);
    auto found=alert_value(text,key);if(!found)return {};
    auto at=*found;
    std::string_view value;
    if(text.substr(at).starts_with("<string>")) {
        at+=8;const auto end=text.find("</string>",at);if(end==text.npos)return {};value=text.substr(at,end-at);
    } else if(at<text.size() && (text[at]=='\'' || text[at]=='"')) {
        const auto end=text.find(text[at],at+1);if(end==text.npos)return {};value=text.substr(at+1,end-at-1);
    } else if(at+5<=text.size() && text[at]=='s') {
        std::uint32_t length=0;for(int i=1;i<=4;++i)length=(length<<8)|static_cast<unsigned char>(text[at+i]);
        if(length>text.size()-at-5)return {};value=text.substr(at+5,length);
    } else return {};
    if(value.size()>128 || value.find('\0')!=value.npos)return {};
    return std::string(value);
}
struct Writer {
    std::vector<std::uint8_t> bytes;
    void u8(std::uint8_t value) { bytes.push_back(value); }
    void u16(std::uint16_t value) { u8(std::uint8_t(value)); u8(std::uint8_t(value >> 8)); }
    void u32(std::uint32_t value) { for (int i = 0; i < 4; ++i) u8(std::uint8_t(value >> (i*8))); }
    void f32(float value) { u32(std::bit_cast<std::uint32_t>(value)); }
    void uuid(const Uuid& value) { bytes.insert(bytes.end(),value.begin(),value.end()); }
    void vec(const Vec3& value) { for (float component : value) f32(component); }
};
struct Reader {
    std::span<const std::uint8_t> bytes;
    std::size_t offset = 0;
    bool skip(std::size_t n) { if (n > bytes.size()-offset) return false; offset += n; return true; }
    bool u8(std::uint8_t& value) { if (!skip(1)) return false; value = bytes[offset-1]; return true; }
    bool u16(std::uint16_t& value) {
        if (!skip(2)) return false;
        value = std::uint16_t(bytes[offset-2]) | (std::uint16_t(bytes[offset-1]) << 8); return true;
    }
    bool u32(std::uint32_t& value) {
        if (!skip(4)) return false;
        value = 0; for (int i = 0; i < 4; ++i) value |= std::uint32_t(bytes[offset-4+i]) << (i*8); return true;
    }
    bool u64(std::uint64_t& value) {
        if (!skip(8)) return false;
        value = 0; for (int i = 0; i < 8; ++i) value |= std::uint64_t(bytes[offset-8+i]) << (i*8); return true;
    }
    bool f32(float& value) { std::uint32_t raw; if (!u32(raw)) return false; value = std::bit_cast<float>(raw); return std::isfinite(value); }
    bool uuid(Uuid& value) { if (!skip(16)) return false; std::copy_n(bytes.begin()+offset-16,16,value.begin()); return true; }
    bool vec(Vec3& value) { for (auto& v : value) if (!f32(v)) return false; return true; }
    bool variable8(std::string* out = nullptr) {
        std::uint8_t size;
        if (!u8(size) || !skip(size)) return false;
        if (out) {
            auto text = bytes.subspan(offset-size,size);
            if (!text.empty() && text.back() == 0) text = text.first(text.size()-1);
            if (std::any_of(text.begin(),text.end(),[](auto c) { return c < 32 || c == 127; })) return false;
            out->assign(reinterpret_cast<const char*>(text.data()),text.size());
        }
        return true;
    }
    // A one-byte-length string as the simulator sends names and descriptions: a trailing NUL is dropped
    // and stray control characters are shown as spaces.
    bool text8(std::string& out) {
        std::uint8_t size;
        if (!u8(size) || !skip(size)) return false;
        auto text = bytes.subspan(offset-size,size);
        if (!text.empty() && text.back() == 0) text = text.first(text.size()-1);
        out.assign(reinterpret_cast<const char*>(text.data()),text.size());
        for (auto& c : out) if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
        return true;
    }
    bool end() const { return offset == bytes.size(); }
};
Packet packet(MessageId id, bool reliable, Writer writer)
{
    Packet result; result.message = id; result.reliable = reliable; result.payload = std::move(writer.bytes); return result;
}
void identity(Writer& writer, const CircuitIdentity& id) { writer.uuid(id.agent); writer.uuid(id.session); }
bool identity(Reader& reader, const CircuitIdentity& id) {
    Uuid agent{}, session{};
    return reader.uuid(agent) && reader.uuid(session) && agent == id.agent && session == id.session;
}
}

std::optional<Packet> object_commerce(const CircuitIdentity& id,const CommerceCommand& command)
{
    const auto& target=command.object;
    const bool avatar=command.kind==CommerceKind::pay_avatar; // a person has no prim in the region to name
    if(id.agent==Uuid{} || id.session==Uuid{} || (!avatar && (!target.region || !target.local)) || target.id==Uuid{})return {};
    Writer w;
    switch(command.kind) {
    case CommerceKind::properties:
        identity(w,id);w.u32(0);w.uuid(target.id);
        return packet({Frequency::medium,5},true,std::move(w));
    case CommerceKind::prices:
        w.uuid(target.id);
        return packet({Frequency::low,161},true,std::move(w));
    case CommerceKind::pay:
        if(command.amount<=0 || command.name.size()>254 || command.name.find('\0')!=std::string::npos)return {};
        identity(w,id);w.uuid(id.agent);w.uuid(target.id);
        w.u8(0);w.u32(std::uint32_t(command.amount));w.u8(0);w.u8(0);w.u32(5008); // TRANS_PAY_OBJECT
        w.u8(std::uint8_t(command.name.size()+1));
        w.bytes.insert(w.bytes.end(),command.name.begin(),command.name.end());w.u8(0);
        return packet({Frequency::low,311},true,std::move(w));
    case CommerceKind::pay_avatar:
        if(command.amount<=0 || target.id==id.agent || command.name.size()>254 || command.name.find('\0')!=std::string::npos)return {};
        identity(w,id);w.uuid(id.agent);w.uuid(target.id);
        w.u8(0);w.u32(std::uint32_t(command.amount));w.u8(0);w.u8(0);w.u32(5001); // TRANS_GIFT
        w.u8(std::uint8_t(command.name.size()+1));
        w.bytes.insert(w.bytes.end(),command.name.begin(),command.name.end());w.u8(0);
        return packet({Frequency::low,311},true,std::move(w));
    case CommerceKind::buy:
        if(command.amount<0 || command.sale_type<1 || command.sale_type>3 || command.folder==Uuid{})return {};
        identity(w,id);w.uuid({});w.uuid(command.folder);
        w.u8(1);w.u32(target.local);w.u8(command.sale_type);w.u32(std::uint32_t(command.amount));
        return packet({Frequency::low,102},true,std::move(w));
    }
    return {};
}

bool valid(const ObjectEdit& edit)
{
    const auto& o=edit.object;
    const auto finite=[](float v,float bound){return std::isfinite(v) && std::abs(v)<=bound;};
    if(edit.kind==ObjectEdit::Kind::create) {
        const auto& c=edit.create;
        if(!o.region)return false;
        for(const float v:c.ray_start)if(!finite(v,65536))return false;
        for(const float v:c.ray_end)if(!finite(v,65536))return false;
        for(const float v:c.scale)if(!finite(v,64) || v<.01f)return false;
        float n=0;for(const float v:c.rotation){if(!std::isfinite(v))return false;n+=v*v;}
        return std::abs(n-1)<=.01f;
    }
    if(!o.region || !o.local || o.id==Uuid{} || unsigned(edit.kind)>unsigned(ObjectEdit::Kind::duplicate_ray))return false;
    if(edit.kind==ObjectEdit::Kind::duplicate_ray) {
        const auto& c=edit.create;
        for(const float v:c.ray_start)if(!finite(v,65536))return false;
        for(const float v:c.ray_end)if(!finite(v,65536))return false;
        return !edit.locals.empty() && edit.locals.size()<=254 && edit.locals.front()==o.local &&
               std::none_of(edit.locals.begin(),edit.locals.end(),[](std::uint32_t local){return local==0;});
    }
    if(edit.kind==ObjectEdit::Kind::duplicate)
        return !edit.locals.empty() && edit.locals.size()<=254 && edit.locals.front()==o.local && !(edit.flags&~create_selected_flag) &&
               std::all_of(edit.position.begin(),edit.position.end(),[&](float v){return finite(v,256);}) &&
               std::none_of(edit.locals.begin(),edit.locals.end(),[](std::uint32_t local){return local==0;});
    if(edit.kind==ObjectEdit::Kind::link || edit.kind==ObjectEdit::Kind::delink)
        return !edit.locals.empty() && edit.locals.size()<=256 && edit.locals.front()==o.local &&
               (edit.kind==ObjectEdit::Kind::delink || edit.locals.size()>=2) &&
               std::none_of(edit.locals.begin(),edit.locals.end(),[](std::uint32_t local){return local==0;});
    if(edit.kind==ObjectEdit::Kind::remove)return edit.folder!=Uuid{};
    if(edit.kind==ObjectEdit::Kind::property) {
        const auto& p=edit.property;
        const auto plain=[](const std::string& text,std::size_t limit){
            return text.size()<=limit && std::none_of(text.begin(),text.end(),[](char c){return static_cast<unsigned char>(c)<32 || c==127;});
        };
        switch(p.field) {
        case PropertyChange::Field::name: return plain(p.text,63);
        case PropertyChange::Field::description: return plain(p.text,127);
        case PropertyChange::Field::permissions:
            // The owner's own mask changes only to lock or unlock (the move and modify bits).
            if(p.mask_field==mask_owner)return p.mask==(permission_move|permission_modify);
            return (p.mask_field==mask_group || p.mask_field==mask_everyone || p.mask_field==mask_next_owner) && p.mask &&
                   !(p.mask&~(permission_transfer|permission_modify|permission_copy|permission_move));
        case PropertyChange::Field::shape: return p.shape.path_end<=50000 && p.shape.profile_end<=50000 && p.shape.hollow<=50000 && p.shape.path_begin<=50000 && p.shape.profile_begin<=50000;
        case PropertyChange::Field::extra_param:
            return (p.param_type==param_flexible || p.param_type==param_light || p.param_type==param_sculpt || p.param_type==param_projector ||
                    p.param_type==param_animated_mesh || p.param_type==param_probe) && p.param_data.size()<=255;
        case PropertyChange::Field::flags:
            if(!p.physics)return true;
            return p.physics->shape_type<=2 && std::isfinite(p.physics->density) && std::isfinite(p.physics->friction) &&
                   std::isfinite(p.physics->restitution) && std::isfinite(p.physics->gravity);
        case PropertyChange::Field::material: return (p.material&0x0f)<=7;
        case PropertyChange::Field::texture_entry: return !p.texture_entry.empty() && p.texture_entry.size()<=4096;
        case PropertyChange::Field::sale: return p.sale_type<=sale_contents && p.price>=0 && p.price<=999999999;
        case PropertyChange::Field::click_action: return p.click_action<=click_ignore;
        case PropertyChange::Field::group: return true;
        case PropertyChange::Field::deed: return p.group!=Uuid{};
        case PropertyChange::Field::search: return true;
        }
        return false;
    }
    if(edit.kind!=ObjectEdit::Kind::transform)return true;
    if(!(edit.type&(update_position|update_rotation|update_scale)) || (edit.type&~0x1fu))return false;
    if(edit.type&update_position)for(const float v:edit.position)if(!finite(v,65536))return false;
    if(edit.type&update_scale)for(const float v:edit.scale)if(!finite(v,256) || v<.001f)return false;
    if(edit.type&update_rotation) {
        float n=0;for(const float v:edit.rotation){if(!std::isfinite(v))return false;n+=v*v;}
        if(std::abs(n-1)>.01f)return false;
    }
    return true;
}

std::optional<Packet> object_transform(const CircuitIdentity& id,const ObjectEdit& edit)
{
    if(id.agent==Uuid{} || id.session==Uuid{} || edit.kind!=ObjectEdit::Kind::transform || !valid(edit))return {};
    Writer w;identity(w,id);w.u8(1);w.u32(edit.object.local);w.u8(edit.type);
    // Position, rotation and scale, each present only with its bit, in that order. Rotation is the
    // vector part of the unit quaternion with non-negative w.
    std::uint8_t size=0;Writer data;
    if(edit.type&update_position){data.vec(edit.position);size+=12;}
    if(edit.type&update_rotation) {
        auto q=edit.rotation;float n=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);
        if(q[3]<0)n=-n;
        data.vec({q[0]/n,q[1]/n,q[2]/n});size+=12;
    }
    if(edit.type&update_scale){data.vec(edit.scale);size+=12;}
    w.u8(size);w.bytes.insert(w.bytes.end(),data.bytes.begin(),data.bytes.end());
    return packet({Frequency::medium,2},true,std::move(w));
}

std::optional<Packet> object_selection(const CircuitIdentity& id,std::span<const std::uint32_t> locals,bool select)
{
    if(id.agent==Uuid{} || id.session==Uuid{} || locals.empty() || locals.size()>254)return {};
    Writer w;identity(w,id);w.u8(std::uint8_t(locals.size()));
    for(const auto local:locals){if(!local)return {};w.u32(local);}
    return packet({Frequency::low,std::uint16_t(select ? 110 : 111)},true,std::move(w));
}

std::optional<Packet> object_add(const CircuitIdentity& id,const ObjectCreate& c)
{
    ObjectEdit edit;edit.kind=ObjectEdit::Kind::create;edit.object.region=1;edit.create=c;
    if(id.agent==Uuid{} || id.session==Uuid{} || !valid(edit))return {};
    Writer w;identity(w,id);w.uuid({});
    w.u8(c.pcode);w.u8(c.material);w.u32(c.flags);
    w.u8(c.path_curve);w.u8(c.profile_curve);w.u16(c.path_begin);w.u16(c.path_end);
    w.u8(c.path_scale_x);w.u8(c.path_scale_y);w.u8(c.path_shear_x);w.u8(c.path_shear_y);
    for(const auto v:{c.path_twist,c.path_twist_begin,c.path_radius_offset,c.path_taper_x,c.path_taper_y})w.u8(std::uint8_t(v));
    w.u8(c.path_revolutions);w.u8(std::uint8_t(c.path_skew));
    w.u16(c.profile_begin);w.u16(c.profile_end);w.u16(c.profile_hollow);
    w.u8(c.bypass_raycast);w.vec(c.ray_start);w.vec(c.ray_end);w.uuid(c.ray_target);w.u8(0); // RayEndIsIntersection
    w.vec(c.scale);
    // A quaternion goes as its vector part with non-negative w.
    auto q=c.rotation;float n=std::sqrt(q[0]*q[0]+q[1]*q[1]+q[2]*q[2]+q[3]*q[3]);if(q[3]<0)n=-n;
    w.vec({q[0]/n,q[1]/n,q[2]/n});
    w.u8(c.state);
    return packet({Frequency::medium,1},true,std::move(w));
}

std::optional<Packet> object_property(const CircuitIdentity& id,const ObjectEdit& edit,std::span<const std::uint32_t> locals)
{
    if(id.agent==Uuid{} || id.session==Uuid{} || edit.kind!=ObjectEdit::Kind::property || !valid(edit) || locals.empty() || locals.size()>254)return {};
    for(const auto local:locals)if(!local)return {};
    const auto& p=edit.property;
    Writer w;identity(w,id);
    const auto each=[&](auto&& body){w.u8(std::uint8_t(locals.size()));for(const auto local:locals){w.u32(local);body();}};
    using Field=PropertyChange::Field;
    switch(p.field) {
    case Field::shape: {
        const auto& s=p.shape;
        each([&]{
            w.u8(s.path_curve);w.u8(s.profile_curve);w.u16(s.path_begin);w.u16(s.path_end);
            w.u8(s.path_scale_x);w.u8(s.path_scale_y);w.u8(s.path_shear_x);w.u8(s.path_shear_y);
            for(const auto v:{s.twist,s.twist_begin,s.radius_offset,s.taper_x,s.taper_y})w.u8(std::uint8_t(v));
            w.u8(s.revolutions);w.u8(std::uint8_t(s.skew));w.u16(s.profile_begin);w.u16(s.profile_end);w.u16(s.hollow);
        });
        return packet({Frequency::low,98},true,std::move(w));
    }
    case Field::extra_param:
        each([&]{
            w.u8(std::uint8_t(p.param_type&0xff));w.u8(std::uint8_t(p.param_type>>8)); // U16, little-endian
            w.u8(p.in_use);w.u32(std::uint32_t(p.param_data.size()));
            w.u8(std::uint8_t(p.param_data.size()));w.bytes.insert(w.bytes.end(),p.param_data.begin(),p.param_data.end());
        });
        return packet({Frequency::low,99},true,std::move(w));
    case Field::material:
        each([&]{w.u8(p.material);});
        return packet({Frequency::low,97},true,std::move(w));
    case Field::texture_entry:
        // ObjectImage: each prim has its own entry, so one prim per message. No legacy media URL is sent.
        if(locals.size()!=1)return {};
        each([&]{w.u8(0);w.u16(std::uint16_t(p.texture_entry.size()));w.bytes.insert(w.bytes.end(),p.texture_entry.begin(),p.texture_entry.end());});
        return packet({Frequency::low,96},true,std::move(w));
    case Field::flags: {
        // One prim per message: its local id sits in the agent block, and physics values follow only when changed.
        if(locals.size()!=1)return {};
        w.u32(locals[0]);w.u8(p.physical);w.u8(p.temporary);w.u8(p.phantom);w.u8(0); // casts shadows: unused
        w.u8(p.physics ? 1 : 0);
        if(p.physics){w.u8(p.physics->shape_type);w.f32(p.physics->density);w.f32(p.physics->friction);w.f32(p.physics->restitution);w.f32(p.physics->gravity);}
        return packet({Frequency::low,94},true,std::move(w));
    }
    case Field::name: case Field::description:
        each([&]{w.u8(std::uint8_t(p.text.size()+1));w.bytes.insert(w.bytes.end(),p.text.begin(),p.text.end());w.u8(0);});
        return packet({Frequency::low,std::uint16_t(p.field==Field::name ? 107 : 108)},true,std::move(w));
    case Field::permissions:
        w.u8(0); // Override: the god bit
        each([&]{w.u8(p.mask_field);w.u8(p.set);w.u32(p.mask);});
        return packet({Frequency::low,105},true,std::move(w));
    case Field::sale:
        each([&]{w.u8(p.sale_type);w.u32(std::uint32_t(p.price));});
        return packet({Frequency::low,106},true,std::move(w));
    case Field::click_action:
        each([&]{w.u8(p.click_action);});
        return packet({Frequency::low,95},true,std::move(w));
    case Field::group:
        w.uuid(p.group);
        each([]{});
        return packet({Frequency::low,101},true,std::move(w));
    case Field::deed:
        // The simulator takes the owner from the group when the owner is null.
        w.u8(0);w.uuid({});w.uuid(p.group);
        each([]{});
        return packet({Frequency::low,100},true,std::move(w));
    case Field::search:
        each([&]{w.u8(p.include);});
        return packet({Frequency::low,424},true,std::move(w));
    }
    return {};
}

std::vector<ObjectProperties> read_object_properties(const Packet& p)
{
    std::vector<ObjectProperties> result;
    if(p.message!=MessageId{Frequency::medium,9})return result;
    Reader r{p.payload};std::uint8_t count=0;
    if(!r.u8(count))return result;
    for(unsigned i=0;i<count;++i) {
        ObjectProperties o;Uuid skipped_uuid{};std::uint8_t aggregate=0;std::uint16_t serial=0;std::uint32_t category=0;std::string touch,sit,texture;
        std::uint32_t price=0,cost=0;
        const bool ok=r.uuid(o.id) && r.uuid(o.creator) && r.uuid(o.owner) && r.uuid(o.group) && r.u64(o.created) &&
            r.u32(o.base_mask) && r.u32(o.owner_mask) && r.u32(o.group_mask) && r.u32(o.everyone_mask) && r.u32(o.next_owner_mask) &&
            r.u32(cost) && r.u8(o.sale_type) && r.u32(price) && r.u8(aggregate) && r.u8(aggregate) && r.u8(aggregate) &&
            r.u32(category) && r.u16(serial) && r.uuid(skipped_uuid) && r.uuid(skipped_uuid) && r.uuid(skipped_uuid) && r.uuid(o.last_owner) &&
            r.text8(o.name) && r.text8(o.description) && r.text8(touch) && r.text8(sit) && r.text8(texture);
        if(!ok || o.id==Uuid{} || o.sale_type>sale_contents)return {};
        o.ownership_cost=std::bit_cast<std::int32_t>(cost);o.sale_price=std::bit_cast<std::int32_t>(price);
        result.push_back(std::move(o));
    }
    if(!r.end())return {};
    return result;
}

Packet avatar_name_request(std::span<const Uuid> people)
{
    Writer w;const auto count=std::min<std::size_t>(people.size(),255);
    w.u8(std::uint8_t(count));for(std::size_t i=0;i<count;++i)w.uuid(people[i]);
    return packet({Frequency::low,235},false,std::move(w));
}

std::vector<LegacyName> read_avatar_names(const Packet& p)
{
    std::vector<LegacyName> result;
    if(p.message!=MessageId{Frequency::low,236})return result;
    Reader r{p.payload};std::uint8_t count=0;
    if(!r.u8(count))return result;
    for(unsigned i=0;i<count;++i) {
        LegacyName name;
        if(!r.uuid(name.id) || !r.text8(name.first) || !r.text8(name.last))return {};
        result.push_back(std::move(name));
    }
    return r.end() ? result : std::vector<LegacyName>{};
}

Packet group_name_request(std::span<const Uuid> groups)
{
    Writer w;const auto count=std::min<std::size_t>(groups.size(),255);
    w.u8(std::uint8_t(count));for(std::size_t i=0;i<count;++i)w.uuid(groups[i]);
    return packet({Frequency::low,237},false,std::move(w));
}

std::vector<std::pair<Uuid,std::string>> read_group_names(const Packet& p)
{
    std::vector<std::pair<Uuid,std::string>> result;
    if(p.message!=MessageId{Frequency::low,238})return result;
    Reader r{p.payload};std::uint8_t count=0;
    if(!r.u8(count))return result;
    for(unsigned i=0;i<count;++i) {
        Uuid group{};std::string name;
        if(!r.uuid(group) || !r.text8(name))return {};
        result.emplace_back(group,std::move(name));
    }
    return r.end() ? result : std::vector<std::pair<Uuid,std::string>>{};
}

Packet agent_data_request(const CircuitIdentity& id)
{
    Writer w;identity(w,id);return packet({Frequency::low,386},true,std::move(w));
}

std::optional<AgentData> read_agent_data(const Packet& p,const CircuitIdentity& id)
{
    if(p.message!=MessageId{Frequency::low,387})return std::nullopt;
    Reader r{p.payload};Uuid agent{};std::string first,last;AgentData data;
    if(!r.uuid(agent) || agent!=id.agent || !r.text8(first) || !r.text8(last) || !r.text8(data.title) || !r.uuid(data.active_group) || !r.u64(data.powers) || !r.text8(data.group_name) || !r.end())return std::nullopt;
    return data;
}

std::optional<std::vector<AgentGroup>> read_agent_groups(const Value& body)
{
    const auto* object=std::get_if<Value::Object>(&body.data);if(!object)return std::nullopt;
    const auto found=object->find("GroupData");
    if(found==object->end())return std::nullopt;
    const auto* list=std::get_if<Value::Array>(&found->second.data);if(!list || list->size()>1024)return std::nullopt;
    // NewGroupData runs beside GroupData, one entry per group.
    const Value::Array* extra=nullptr;
    if(const auto more=object->find("NewGroupData");more!=object->end())extra=std::get_if<Value::Array>(&more->second.data);
    std::vector<AgentGroup> groups;
    for(const auto& entry:*list) {
        const auto* map=std::get_if<Value::Object>(&entry.data);if(!map)return std::nullopt;
        const auto text=[&](std::string_view key)->const std::string* {
            const auto it=map->find(key);return it==map->end() ? nullptr : std::get_if<std::string>(&it->second.data);
        };
        const auto* id=text("GroupID");const auto* name=text("GroupName");const auto* powers=text("GroupPowers");
        const auto uuid=id ? parse_uuid(*id) : std::nullopt;
        if(!uuid || !name || name->size()>255)return std::nullopt;
        AgentGroup group;group.id=*uuid;group.name=*name;
        if(const auto* insignia=text("GroupInsigniaID"))group.insignia=parse_uuid(*insignia).value_or(Uuid{});
        if(const auto it=map->find("AcceptNotices");it!=map->end())if(const auto* on=std::get_if<bool>(&it->second.data))group.accept_notices=*on;
        if(const auto it=map->find("Contribution");it!=map->end())if(const auto* value=std::get_if<std::int64_t>(&it->second.data))group.contribution=*value;
        if(extra && groups.size()<extra->size())if(const auto* more=std::get_if<Value::Object>(&(*extra)[groups.size()].data))
            if(const auto it=more->find("ListInProfile");it!=more->end())if(const auto* on=std::get_if<bool>(&it->second.data))group.list_in_profile=*on;
        // Powers are a big-endian 64-bit binary.
        if(powers) if(const auto bytes=decode_base64(*powers,16);bytes && bytes->size()==8)
            for(const auto byte:*bytes)group.powers=group.powers<<8|byte;
        groups.push_back(std::move(group));
    }
    return groups;
}

std::vector<PhysicsProperties> read_physics_properties(const Value& body)
{
    std::vector<PhysicsProperties> result;
    const auto* object=std::get_if<Value::Object>(&body.data);if(!object)return result;
    const auto found=object->find("ObjectData");
    if(found==object->end())return result;
    const auto* list=std::get_if<Value::Array>(&found->second.data);if(!list || list->size()>512)return result;
    for(const auto& entry:*list) {
        const auto* map=std::get_if<Value::Object>(&entry.data);if(!map)return {};
        const auto number=[&](std::string_view key)->std::optional<double> {
            const auto it=map->find(key);if(it==map->end())return std::nullopt;
            if(const auto* real=std::get_if<double>(&it->second.data))return *real;
            if(const auto* integer=std::get_if<std::int64_t>(&it->second.data))return double(*integer);
            return std::nullopt;
        };
        const auto local=number("LocalID"),type=number("PhysicsShapeType"),density=number("Density"),friction=number("Friction"),
                   restitution=number("Restitution"),gravity=number("GravityMultiplier");
        if(!local || !type || !density || !friction || !restitution || !gravity || *local<1 || *local>4294967295.0 || *type<0 || *type>2)continue;
        PhysicsProperties item;item.local=std::uint32_t(*local);
        item.params={std::uint8_t(*type),float(*density),float(*friction),float(*restitution),float(*gravity)};
        result.push_back(item);
    }
    return result;
}

std::optional<Packet> object_link(const CircuitIdentity& id,std::span<const std::uint32_t> locals,bool link)
{
    if(locals.empty() || locals.size()>256 || (link && locals.size()<2))return {};
    Writer w;identity(w,id);w.u8(std::uint8_t(locals.size()));
    for(const auto local:locals){if(!local)return {};w.u32(local);}
    return packet({Frequency::low,std::uint16_t(link ? 115 : 116)},true,std::move(w));
}
std::optional<Packet> object_duplicate(const CircuitIdentity& id,const Uuid& group,const Vec3& offset,std::uint32_t flags,std::span<const std::uint32_t> locals)
{
    if(id.agent==Uuid{} || id.session==Uuid{} || locals.empty() || locals.size()>254)return {};
    Writer w;identity(w,id);w.uuid(group);w.vec(offset);w.u32(flags);w.u8(std::uint8_t(locals.size()));
    for(const auto local:locals){if(!local)return {};w.u32(local);}
    return packet({Frequency::low,90},true,std::move(w));
}
std::optional<Packet> object_duplicate_on_ray(const CircuitIdentity& id,const ObjectEdit& edit)
{
    if(id.agent==Uuid{} || id.session==Uuid{} || edit.kind!=ObjectEdit::Kind::duplicate_ray || !valid(edit))return {};
    const auto& c=edit.create;
    Writer w;identity(w,id);w.uuid(edit.group);w.vec(c.ray_start);w.vec(c.ray_end);
    w.u8(c.bypass_raycast);w.u8(0);w.u8(edit.copy_centers);w.u8(edit.copy_rotates); // RayEndIsIntersection: no
    w.uuid(c.ray_target);w.u32(0); // DuplicateFlags: the copies are not selected
    w.u8(std::uint8_t(edit.locals.size()));
    for(const auto local:edit.locals)w.u32(local);
    return packet({Frequency::low,91},true,std::move(w));
}
std::optional<Packet> object_trash(const CircuitIdentity& id,std::span<const std::uint32_t> roots,const Uuid& trash,const Uuid& transaction)
{
    return object_derez(id,roots,derez_trash,trash,transaction);
}
std::optional<Packet> object_derez(const CircuitIdentity& id,std::span<const std::uint32_t> roots,std::uint8_t destination,const Uuid& folder,const Uuid& transaction)
{
    if(id.agent==Uuid{} || id.session==Uuid{} || roots.empty() || roots.size()>254 || folder==Uuid{})return {};
    if(destination!=derez_take_copy && destination!=derez_take && destination!=derez_trash)return {};
    Writer w;identity(w,id);w.uuid({});w.u8(destination);w.uuid(folder);w.uuid(transaction);w.u8(1);w.u8(1);
    w.u8(std::uint8_t(roots.size()));
    for(const auto root:roots){if(!root)return {};w.u32(root);}
    return packet({Frequency::low,291},true,std::move(w));
}

std::optional<CommerceQuote> read_commerce_quote(const Packet& p,std::uint64_t region)
{
    Reader r{p.payload};CommerceQuote quote;quote.region=region;
    std::uint32_t amount=0;
    if(p.message==MessageId{Frequency::medium,10}) {
        if(!r.skip(4) || !r.uuid(quote.id) || !r.uuid(quote.owner) || !r.uuid(quote.group) ||
           !r.skip(4) || !r.u32(quote.owner_permissions) || !r.skip(8) || !r.u32(quote.next_permissions) ||
           !r.skip(4) || !r.u8(quote.sale_type) || !r.u32(amount) || !r.skip(20) ||
           !r.variable8(&quote.name) || !r.variable8() || quote.sale_type>3)return {};
        quote.amount=std::bit_cast<std::int32_t>(amount);
        if(quote.amount<0)return {};
    } else if(p.message==MessageId{Frequency::low,162}) {
        quote.kind=CommerceKind::prices;quote.buttons.fill(-1);
        std::uint8_t count=0;
        if(!r.uuid(quote.id) || !r.u32(amount) || !r.u8(count) || count>quote.buttons.size())return {};
        quote.amount=std::bit_cast<std::int32_t>(amount);
        if(quote.amount<-2)return {};
        for(unsigned i=0;i<count;++i) {
            if(!r.u32(amount))return {};
            quote.buttons[i]=std::bit_cast<std::int32_t>(amount);
            if(quote.buttons[i]<-2)return {};
        }
    } else return {};
    if(quote.id==Uuid{} || !r.end())return {};
    return quote;
}

std::optional<Uuid> parse_uuid(std::string_view text)
{
    if (text.size() != 36) return std::nullopt;
    Uuid result{}; std::size_t byte = 0;
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c-'0';
        if (c >= 'a' && c <= 'f') return c-'a'+10;
        if (c >= 'A' && c <= 'F') return c-'A'+10;
        return -1;
    };
    for (std::size_t i = 0; i < text.size();) {
        if (i == 8 || i == 13 || i == 18 || i == 23) { if (text[i++] != '-') return std::nullopt; continue; }
        const int high = nibble(text[i++]), low = nibble(text[i++]);
        if (high < 0 || low < 0 || byte >= result.size()) return std::nullopt;
        result[byte++] = std::uint8_t((high << 4) | low);
    }
    return byte == result.size() ? std::optional<Uuid>(result) : std::nullopt;
}

Packet use_circuit(const CircuitIdentity& id)
{
    Writer w; w.u32(id.circuit); w.uuid(id.session); w.uuid(id.agent);
    return packet({Frequency::low,3},true,std::move(w));
}
Packet request_sit(const CircuitIdentity& id,const Uuid& target)
{
    Writer w; identity(w,id); w.uuid(target); w.vec({});
    return packet({Frequency::high,6},true,std::move(w));
}
Packet confirm_sit(const CircuitIdentity& id)
{
    Writer w; identity(w,id);
    return packet({Frequency::high,7},true,std::move(w));
}
std::optional<SitResponse> read_sit_response(const Packet& p)
{
    if (p.message!=MessageId{Frequency::high,21}) return {};
    Reader r{p.payload}; SitResponse result;
    std::uint8_t autopilot,mouselook; Vec3 position,rotation;
    if (!r.uuid(result.object) || result.object==Uuid{} || !r.u8(autopilot) || !r.vec(position) ||
        !r.vec(rotation) || !r.vec(result.eye) || !r.vec(result.at) || !r.u8(mouselook) || !r.end()) return {};
    result.mouselook=mouselook!=0; return result;
}
std::optional<std::vector<ScriptControlChange>> read_script_control_change(const Packet& p)
{
    if (p.message!=MessageId{Frequency::low,189}) return {};
    Reader r{p.payload}; std::uint8_t count;
    if (!r.u8(count)) return {};
    std::vector<ScriptControlChange> result(count);
    for (auto& change:result) {
        std::uint8_t take,pass;
        if (!r.u8(take) || !r.u32(change.controls) || !r.u8(pass)) return {};
        change.take=take!=0; change.pass=pass!=0;
    }
    if (!r.end()) return {};
    return result;
}
Packet release_script_controls(const CircuitIdentity& id)
{
    Writer w; identity(w,id); return packet({Frequency::low,192},true,std::move(w));
}
std::optional<FollowCamChange> read_follow_cam(const Packet& p)
{
    const bool clear=p.message==MessageId{Frequency::low,160};
    if (!clear && p.message!=MessageId{Frequency::low,159}) return {};
    Reader r{p.payload}; FollowCamChange result; result.clear=clear;
    if (!r.uuid(result.source)) return {};
    if (!clear) {
        std::uint8_t count; if (!r.u8(count)) return {};
        for (unsigned i=0;i<count;++i) {
            std::uint32_t type; float value;
            if (!r.u32(type) || !r.f32(value)) return {};
            result.properties.emplace_back(std::bit_cast<std::int32_t>(type),value);
        }
    }
    if (!r.end()) return {};
    return result;
}
Packet complete_movement(const CircuitIdentity& id)
{
    Writer w; identity(w,id); w.u32(id.circuit); return packet({Frequency::low,249},true,std::move(w));
}
Packet region_reply(const CircuitIdentity& id,std::uint32_t flags)
{
    Writer w; identity(w,id); w.u32(flags); return packet({Frequency::low,149},true,std::move(w));
}
Packet logout_request(const CircuitIdentity& id)
{
    Writer w; identity(w,id); return packet({Frequency::low,252},true,std::move(w));
}
Packet set_always_run(const CircuitIdentity& id,bool running)
{
    Writer w;identity(w,id);w.u8(running ? 1 : 0);
    return packet({Frequency::low,88},true,std::move(w));
}
Packet start_animation(const CircuitIdentity& id,const Uuid& animation)
{
    Writer w;identity(w,id);w.u8(1);w.uuid(animation);w.u8(1);w.u8(1);w.u8(0);
    return packet({Frequency::high,5},true,std::move(w));
}
Packet activate_gestures(const CircuitIdentity& id,std::span<const std::pair<Uuid,Uuid>> items)
{
    Writer w;identity(w,id);w.u32(0);w.u8(std::uint8_t(std::min<std::size_t>(items.size(),255)));
    for(std::size_t i=0;i<items.size() && i<255;++i){w.uuid(items[i].first);w.uuid(items[i].second);w.u32(0);}
    return packet({Frequency::low,316},true,std::move(w));
}
Packet deactivate_gestures(const CircuitIdentity& id,std::span<const Uuid> items)
{
    Writer w;identity(w,id);w.u32(0);w.u8(std::uint8_t(std::min<std::size_t>(items.size(),255)));
    for(std::size_t i=0;i<items.size() && i<255;++i){w.uuid(items[i]);w.u32(0);}
    return packet({Frequency::low,317},true,std::move(w));
}
Packet sound_trigger(std::uint64_t region,const Uuid& sound,const Vec3& position)
{
    Writer w;w.uuid(sound);w.uuid({});w.uuid({});w.uuid({});w.u32(std::uint32_t(region));w.u32(std::uint32_t(region>>32));w.vec(position);w.f32(1);
    return packet({Frequency::high,29},false,std::move(w));
}
Packet stop_animation(const CircuitIdentity& id,const Uuid& animation)
{
    Writer w;identity(w,id);w.u8(1);w.uuid(animation);w.u8(0);w.u8(1);w.u8(0);
    return packet({Frequency::high,5},true,std::move(w));
}
Packet revoke_permissions(const CircuitIdentity& id,const Uuid& object,std::uint32_t permissions)
{
    Writer w;identity(w,id);w.uuid(object);w.u32(permissions);
    return packet({Frequency::low,193},true,std::move(w));
}
bool animation_finishes_movement(const Uuid& animation,std::uint32_t controls,bool prejump_active)
{
    static const auto standup=*parse_uuid("3da1d753-028a-5446-24f3-9c9b856d9422");
    static const auto prejump=*parse_uuid("7a4e87fe-de39-6fcb-6223-024b00893244");
    static const auto land=*parse_uuid("7a17b059-12b2-41b1-570a-186368b6aa6f");
    static const auto medium_land=*parse_uuid("f4f00d6e-b9fe-9292-f4cb-0ae06ea58d57");
    // Suppress only a landing superseded by a new pre-jump, not a quick landing after the previous jump.
    return animation==standup || (!(controls&control_up) &&
        (animation==prejump || (!prejump_active && (animation==land || animation==medium_land))));
}
std::pair<std::int32_t,std::string_view> chat_channel(std::string_view text)
{
    if (text.size()<2 || text[0]!='/') return {0,text};
    std::size_t at=1; const bool negative=text[at]=='-'; if (negative) ++at;
    const auto digits=at; std::int64_t value=0;
    while (at<text.size() && text[at]>='0' && text[at]<='9' && at-digits<10) value=value*10+(text[at++]-'0');
    if (at==digits || (at<text.size() && text[at]>='0' && text[at]<='9')) return {0,text};
    if (negative) value=-value;
    if (value<-2147483648LL || value>2147483647LL) return {0,text};
    if (at<text.size() && text[at]==' ') ++at; // the space after the number, as Second Life's viewer reads it
    return {std::int32_t(value),text.substr(at)};
}
std::optional<Packet> chat_from_viewer(const CircuitIdentity& id, const OutgoingChat& chat)
{
    std::string_view message=chat.text; const auto channel=chat.channel;
    if (message.size()>1023 || message.find('\0')!=message.npos) return {};
    Writer w; identity(w,id);
    if (channel<0) {
        // As Second Life's viewer does: a reply to no dialog, on the channel, from the agent itself.
        if (message.size()>254) {
            std::size_t end=254; while (end && (static_cast<unsigned char>(message[end])&0xc0)==0x80) --end; // no character split
            message=message.substr(0,end);
        }
        w.uuid(id.agent); w.u32(std::uint32_t(channel)); w.u32(0);
        w.u8(std::uint8_t(message.size()+1)); w.bytes.insert(w.bytes.end(),message.begin(),message.end()); w.u8(0);
        return packet({Frequency::low,191},true,std::move(w));
    }
    const auto length=std::uint16_t(message.size()+1);
    w.u8(std::uint8_t(length)); w.u8(std::uint8_t(length>>8));
    w.bytes.insert(w.bytes.end(),message.begin(),message.end()); w.u8(0);
    w.u8(std::uint8_t(chat.volume)); w.u32(std::uint32_t(channel));
    return packet({Frequency::low,80},true,std::move(w));
}
Packet typing_from_viewer(const CircuitIdentity& id, bool typing)
{
    Writer w; identity(w,id);
    w.u8(1); w.u8(0); w.u8(0);
    w.u8(typing ? 4 : 5); w.u32(0);
    return packet({Frequency::low,80},true,std::move(w));
}
std::optional<LocalChat> read_chat_from_simulator(const Packet& p)
{
    if (p.message!=MessageId{Frequency::low,139}) return {};
    PacketReader r(p.payload); LocalChat chat;
    auto name=r.variable1(); chat.source=r.uuid(); chat.owner=r.uuid();
    chat.source_type=r.u8(); chat.type=r.u8(); chat.audible=r.u8(); chat.position=r.vec3();
    auto message=r.variable2();
    if (!r.done() || name.empty() || message.empty() || message.size()>4096 || name.back()!=0 || message.back()!=0 ||
        std::find(name.begin(),name.end()-1,0)!=name.end()-1 || std::find(message.begin(),message.end()-1,0)!=message.end()-1 ||
        !std::all_of(chat.position.begin(),chat.position.end(),[](float x){return std::isfinite(x);})) return {};
    chat.name.assign(reinterpret_cast<const char*>(name.data()),name.size()-1);
    chat.message.assign(reinterpret_cast<const char*>(message.data()),message.size()-1);
    return chat;
}
std::optional<Packet> direct_message(const CircuitIdentity& id,const DirectMessage& message)
{
    const bool friendship=message.kind==DirectMessage::Kind::friendship_offer;
    if (message.peer==Uuid{} || message.name.size()>254 || message.name.find('\0')!=std::string::npos ||
        (message.message.empty() && !friendship) || message.message.size()>1023 || message.message.find('\0')!=std::string::npos ||
        (friendship && message.invitation==Uuid{})) return {};
    if(message.kind==DirectMessage::Kind::teleport_offer) {
        if(message.message.size()>254)return {};
        Writer w;identity(w,id);w.u8(0);w.u8(std::uint8_t(message.message.size()+1));
        w.bytes.insert(w.bytes.end(),message.message.begin(),message.message.end());w.u8(0);w.u8(1);w.uuid(message.peer);
        return packet({Frequency::low,70},true,std::move(w));
    }
    const bool typing=message.kind==DirectMessage::Kind::typing_start || message.kind==DirectMessage::Kind::typing_stop;
    const bool offer=message.kind==DirectMessage::Kind::inventory_offered;
    // An offer's bucket is a type byte and an id per entry: one for an item; a folder, then all it holds, for a folder.
    if(offer && (message.bucket.empty() || message.bucket.size()%17 || message.bucket.size()>42*17 || message.invitation==Uuid{}))return {};
    if(!typing && !friendship && !offer && message.kind!=DirectMessage::Kind::message && message.kind!=DirectMessage::Kind::teleport_request && message.kind!=DirectMessage::Kind::teleport_declined)return {};
    Writer w; identity(w,id); w.u8(0); w.uuid(message.peer); w.u32(0); w.uuid({}); w.vec({});
    w.u8(0); w.u8(message.automatic && message.kind==DirectMessage::Kind::message ? 20 : std::uint8_t(message.kind));
    Uuid conversation{}; for (std::size_t i=0;i<conversation.size();++i) conversation[i]=id.agent[i]^message.peer[i];
    if (conversation==Uuid{}) conversation=id.agent;
    w.uuid((typing || message.kind==DirectMessage::Kind::message)?conversation:message.invitation); w.u32(0); w.u8(std::uint8_t(message.name.size()+1)); w.bytes.insert(w.bytes.end(),message.name.begin(),message.name.end()); w.u8(0);
    auto length=std::uint16_t(message.message.size()+1); w.u8(std::uint8_t(length)); w.u8(std::uint8_t(length>>8));
    w.bytes.insert(w.bytes.end(),message.message.begin(),message.message.end()); w.u8(0);
    if(offer) {const auto size=std::uint16_t(message.bucket.size());w.u8(std::uint8_t(size));w.u8(std::uint8_t(size>>8));w.bytes.insert(w.bytes.end(),message.bucket.begin(),message.bucket.end());}
    else {w.u8(1); w.u8(0); w.u8(0);}
    w.u32(0); w.u8(0);
    return packet({Frequency::low,254},true,std::move(w));
}
std::optional<DirectMessage> read_direct_message(const Packet& p,const CircuitIdentity& id)
{
    if (p.message!=MessageId{Frequency::low,254}) return {};
    PacketReader r(p.payload); DirectMessage result; result.peer=r.uuid(); r.uuid();
    const auto group=r.u8(); const auto target=r.uuid(); r.u32(); r.uuid(); r.vec3(); result.offline=r.u8()!=0; const auto dialog=r.u8(); result.invitation=r.uuid(); r.u32();
    const auto name=r.variable1(),message=r.variable2(); r.variable2();
    if (r.remaining()) { r.u32(); const auto count=r.u8(); for (unsigned i=0;i<count && r.ok();++i) r.variable2(); }
    const auto valid=[](auto s) { return !s.empty() && s.back()==0 && std::find(s.begin(),s.end()-1,0)==s.end()-1; };
    if (!r.done() || group || (dialog!=0 && dialog!=20 && dialog!=22 && dialog!=24 && dialog!=25 && dialog!=26 && dialog!=41 && dialog!=42) || ((dialog==22 || dialog==25) && result.invitation==Uuid{}) || result.peer==Uuid{} || target!=id.agent || !valid(name) || (!valid(message) && !((dialog==41 || dialog==42) && message.empty())) || message.size()>4096) return {};
    result.kind=DirectMessage::Kind(dialog==20?0:dialog==25?22:dialog); result.automatic=dialog==20;
    result.name.assign(reinterpret_cast<const char*>(name.data()),name.size()-1);
    if (!message.empty()) result.message.assign(reinterpret_cast<const char*>(message.data()),message.size()-1);
    return result;
}
Packet money_balance_request(const CircuitIdentity& id)
{
    Writer w; identity(w,id); w.uuid({});
    return packet({Frequency::low,313},true,std::move(w));
}
std::optional<ParcelOverlayChunk> read_parcel_overlay(const Packet& p)
{
    if (p.message!=MessageId{Frequency::low,196}) return {};
    PacketReader r(p.payload);
    ParcelOverlayChunk chunk; chunk.sequence=std::bit_cast<std::int32_t>(r.u32());
    const auto data=r.variable2();
    if (!r.done() || chunk.sequence<0 || chunk.sequence>3 || data.empty()) return {};
    chunk.data.assign(data.begin(),data.end());
    return chunk;
}
std::optional<MoneyBalanceReply> read_money_balance(const Packet& p,const CircuitIdentity& id)
{
    if (p.message!=MessageId{Frequency::low,314}) return {};
    PacketReader r(p.payload);
    if (r.uuid()!=id.agent) return {};
    Notification transaction;
    transaction.category=Notification::Category::transactions;
    transaction.transaction=r.uuid();
    const auto success=r.u8();
    const auto balance=std::bit_cast<std::int32_t>(r.u32());
    r.u32(); r.u32();
    const auto description=r.variable1();
    const auto valid=[](auto s) {
        return s.empty() || (s.back()==0 && std::find(s.begin(),s.end()-1,0)==s.end()-1);
    };
    if (success>1 || !valid(description)) return {};
    std::optional<MoneyTransaction> money;
    if (r.remaining()) {
        const auto type=r.u32();const auto source=r.uuid();const auto source_group=r.u8();const auto destination=r.uuid();const auto destination_group=r.u8();
        const auto amount=std::bit_cast<std::int32_t>(r.u32());const auto item=r.variable1();
        if (!valid(item)) return {};
        // Giving an item comes back as a transaction of L$0: no money moved, so it is no notification.
        if (type && amount>0 && (source==id.agent || destination==id.agent)) {
            transaction.sender=source==id.agent?destination:source;
            transaction.message=success?(source==id.agent?"Paid L$":"Received L$"):"Transaction failed: L$";
            transaction.message+=std::to_string(amount);
            if (item.size()>1) transaction.message+=" - "+std::string(reinterpret_cast<const char*>(item.data()),item.size()-1);
            if (success) {
                const bool paid=source==id.agent;
                money=MoneyTransaction{transaction.transaction,transaction.sender,(paid?destination_group:source_group)!=0,paid,type,amount,balance,{}};
                if (item.size()>1) money->item.assign(reinterpret_cast<const char*>(item.data()),item.size()-1);
            }
        }
    }
    if (!r.done()) return {};
    if (description.size()>1) transaction.message.assign(reinterpret_cast<const char*>(description.data()),description.size()-1);
    MoneyBalanceReply result{balance,{},std::move(money)};
    if (transaction.transaction!=Uuid{} && !transaction.message.empty()) result.transaction=std::move(transaction);
    return result;
}
std::optional<Notification> read_notification(const Packet& p,const CircuitIdentity& id)
{
    if (p.message==MessageId{Frequency::low,314}) {
        auto balance=read_money_balance(p,id);
        return balance?std::move(balance->transaction):std::nullopt;
    }
    PacketReader r(p.payload);
    std::span<const std::uint8_t> message;
    Notification result;
    const auto string=[](std::span<const std::uint8_t> text) -> std::optional<std::string> {
        if (text.empty() || text.back()!=0 || std::find(text.begin(),text.end()-1,0)!=text.end()-1) return {};
        return std::string(reinterpret_cast<const char*>(text.data()),text.size()-1);
    };
    if (p.message==MessageId{Frequency::low,344} || p.message==MessageId{Frequency::low,346} || p.message==MessageId{Frequency::low,348}) {
        if(r.uuid()!=id.agent)return {};
        result.group=r.uuid();const auto success=r.u8();
        if(!r.done() || result.group==Uuid{} || success>1)return {};
        result.category=Notification::Category::group;
        result.membership_changed=success && p.message.number!=346;
        if(p.message.number==344)result.message=success?"Joined group.":"Could not join group.";
        if(p.message.number==346)result.message=success?"Group member removed.":"Could not remove group member.";
        if(p.message.number==348)result.message=success?"Left group.":"Could not leave group.";
        return result;
    }
    if (p.message==MessageId{Frequency::low,300}) {
        if(r.uuid()!=id.agent)return {};r.uuid();result.sender=r.uuid();
        if(!r.done() || result.sender==Uuid{})return {};
        result.kind=Notification::Kind::friendship_ended;result.message="Friendship ended.";return result;
    }
    if (p.message==MessageId{Frequency::low,195}) {
        const auto name=string(r.variable1()),region=string(r.variable1());const auto position=r.vec3();r.vec3();
        if(r.remaining()){const auto count=r.u8();for(unsigned i=0;i<count && r.ok();++i)r.u32();}
        if(!r.done() || !name || !region || region->empty() || region->find_first_of("/\\")!=region->npos)return {};
        for(unsigned i=0;i<3;++i)if(!std::isfinite(position[i]) || position[i]<0 || position[i]>(i==2?65536.f:256.f))return {};
        result.dialog=195;result.name=*name;result.message="Destination offered";result.attachment="secondlife://";
        static constexpr char hex[]="0123456789ABCDEF";for(unsigned char c:*region){result.attachment+='%';result.attachment+=hex[c>>4];result.attachment+=hex[c&15];}
        for(float value:position)result.attachment+="/"+std::to_string(value);return result;
    }
    if (p.message==MessageId{Frequency::low,301}) {
        result.sender=r.uuid(); r.uuid(); const auto target=r.uuid(); result.transaction=r.uuid();
        if (!r.done() || target!=id.agent || result.sender==Uuid{} || result.transaction==Uuid{}) return {};
        result.kind=Notification::Kind::calling_card; result.category=Notification::Category::invitations;
        result.message="Calling card offered"; return result;
    }
    if (p.message==MessageId{Frequency::low,302} || p.message==MessageId{Frequency::low,303}) {
        result.sender=r.uuid(); r.uuid(); result.transaction=r.uuid();
        if (p.message.number==302) {const auto count=r.u8(); for(unsigned i=0;i<count && r.ok();++i) r.uuid();}
        if (!r.done() || result.transaction==Uuid{}) return {};
        result.message=p.message.number==302?"Your calling card was accepted.":"Your calling card was declined."; return result;
    }
    if (p.message==MessageId{Frequency::low,194}) {
        const auto name=string(r.variable1());result.sender=r.uuid();r.uuid();r.u8();const auto body=string(r.variable1()),url=string(r.variable1());
        if (!r.done() || !name || !body || !url || result.sender==Uuid{}) return {};
        result.dialog=194;result.name=*name;result.message=*body;result.attachment=*url;return result;
    }
    if (p.message==MessageId{Frequency::low,190}) {
        result.kind=Notification::Kind::script_dialog; result.sender=r.uuid();
        const auto first=string(r.variable1()),last=string(r.variable1()),name=string(r.variable1()),body=string(r.variable2());
        result.channel=std::bit_cast<std::int32_t>(r.u32()); r.uuid();
        const auto count=r.u8();
        for (unsigned i=0;i<count && r.ok();++i) { auto button=string(r.variable1()); if (!button) return {}; if (i<12) result.buttons.push_back(std::move(*button)); }
        if (r.remaining()) {const auto owners=r.u8(); for (unsigned i=0;i<owners && r.ok();++i) r.uuid();}
        if (!r.done() || result.sender==Uuid{} || !first || !last || !name || !body || body->size()>4096 || result.buttons.empty()) return {};
        result.name=*name; result.message=*body; result.subject=*first+(last->empty() || *last=="Resident" ? std::string() : " "+*last); return result;
    }
    if (p.message==MessageId{Frequency::low,188}) {
        result.kind=Notification::Kind::script_question; result.sender=r.uuid(); result.item=r.uuid();
        const auto name=string(r.variable1()),owner=string(r.variable1()); result.questions=r.u32();
        if (r.remaining()) result.experience=r.uuid();
        if (!r.done() || result.sender==Uuid{} || result.item==Uuid{} || !name || !owner || result.questions==0) return {};
        result.name=*name; result.subject=*owner; result.message="Requests permission:";
        return result;
    }
    if (p.message==MessageId{Frequency::low,254}) {
        result.sender=r.uuid(); r.uuid(); const bool from_group=r.u8()!=0; const auto target=r.uuid();
        r.u32(); r.uuid(); r.vec3(); result.offline=r.u8()!=0; const auto dialog=r.u8(); result.dialog=dialog; result.transaction=r.uuid(); result.timestamp=r.u32();
        const auto name=r.variable1(); message=r.variable2(); const auto bucket=r.variable2();
        if (r.remaining()) { r.u32(); const auto count=r.u8(); for (unsigned i=0;i<count && r.ok();++i) r.variable2(); }
        const auto valid=[](auto text) { return !text.empty() && text.back()==0 && std::find(text.begin(),text.end()-1,0)==text.end()-1; };
        const bool friendship=dialog==38 || dialog==39 || dialog==40;
        if (!r.done() || target!=id.agent || (result.sender==Uuid{} && dialog!=0 && dialog!=1) ||
            !valid(name) || (!valid(message) && !(friendship && message.empty())) || message.size()>4096 ||
            (friendship && (from_group || result.sender==id.agent))) return {};
        result.name.assign(reinterpret_cast<const char*>(name.data()),name.size()-1);
        if (!message.empty()) result.message.assign(reinterpret_cast<const char*>(message.data()),message.size()-1);
        if (dialog==3) {
            if (!from_group || bucket.size()!=20) return {};
            result.kind=Notification::Kind::group_invitation; result.category=Notification::Category::invitations; result.group=result.sender;
            const std::uint32_t fee=(std::uint32_t(bucket[0])<<24)|(std::uint32_t(bucket[1])<<16)|(std::uint32_t(bucket[2])<<8)|bucket[3];
            if (fee>INT32_MAX) return {}; result.fee=std::int32_t(fee);
        } else if (dialog==32 || dialog==37) {
            if (bucket.size()<19 || bucket.back()!=0) return {};
            result.kind=Notification::Kind::group_notice; result.category=Notification::Category::group;
            result.has_attachment=bucket[0]!=0; result.asset_type=bucket[1]; std::copy_n(bucket.begin()+2,16,result.group.begin());
            if (result.group==Uuid{}) return {};
            auto attachment=bucket.subspan(18); if (std::find(attachment.begin(),attachment.end()-1,0)!=attachment.end()-1) return {};
            result.attachment.assign(reinterpret_cast<const char*>(attachment.data()),attachment.size()-1);
            const auto split=result.message.find('|'); if (split==std::string::npos) return {};
            result.subject=result.message.substr(0,split); result.message.erase(0,split+1);
        } else if (dialog==4 || dialog==9) {
            if ((dialog==4 && bucket.size()!=17) || (dialog==9 && bucket.size()!=1)) return {};
            result.kind=Notification::Kind::inventory_offer; result.asset_type=bucket[0]; result.has_attachment=true; result.attachment=result.message;
            if (dialog==4) {std::copy_n(bucket.begin()+1,16,result.item.begin()); if (result.item==Uuid{}) return {};}
        } else if (dialog==38) {
            if (result.transaction==Uuid{} && !result.offline) return {};
            result.kind=Notification::Kind::friendship; result.category=Notification::Category::invitations;
        } else if (dialog==28) {
            auto url=string(bucket); if (!url) return {}; result.attachment=*url;
        } else if ((dialog==0 && result.sender==Uuid{}) || dialog==1 || dialog==5 || dialog==6 || dialog==19 || dialog==31 || dialog==21 || dialog==39 || dialog==40 || dialog==10 || dialog==11 || dialog==7 || dialog==27) {
            // An object's message: the sender is its owner, the session its id, and the bucket where it is ("Region/x/y/z").
            if (dialog==19) {result.from_group=from_group; if (auto location=string(bucket);location && location->size()<=255) result.attachment=*location;}
            if (dialog==5 || dialog==10) result.message=result.name+" accepted your inventory offer.";
            if (dialog==6 || dialog==11) result.message=result.name+" declined your inventory offer.";
            if (dialog==39) result.message=result.name+" accepted your friendship offer.";
            if (dialog==40) result.message=result.name+" declined your friendship offer.";
            if (dialog==7 || dialog==27) result.category=Notification::Category::group;
        } else return {};
        return result;
    }
    if (p.message==MessageId{Frequency::low,134}) {
        message=r.variable1();
        const auto count=r.u8(); for (unsigned i=0;i<count && r.ok();++i) {
            const auto key=string(r.variable1());const auto parameters=r.variable1();if(!key)return {};
            if(*key=="RegionRestartMinutes" || *key=="RegionRestartSeconds") {
                // The simulator's warning that the region restarts: shown as a countdown, not as text.
                const bool minutes=*key=="RegionRestartMinutes";
                const auto amount=alert_number(parameters,minutes ? "MINUTES" : "SECONDS");
                if(!amount || *amount<0 || *amount>(minutes ? 1440 : 86400))return {};
                result.kind=Notification::Kind::region_restart;result.seconds=std::int32_t(minutes ? *amount*60 : *amount);
                result.name=alert_string(parameters,"NAME").value_or(std::string{});
            } else if(!string(parameters))return {};
            if(result.message.empty() && !key->empty())result.message=*key;
        }
        const auto agents=r.u8(); for (unsigned i=0;i<agents && r.ok();++i) r.uuid();
    } else if (p.message==MessageId{Frequency::low,135}) {
        if (r.uuid()!=id.agent) return {};
        r.u8(); message=r.variable1();
    } else return {};
    if (!r.done() || (result.kind!=Notification::Kind::region_restart && (message.empty() || message.back()!=0 || std::find(message.begin(),message.end()-1,0)!=message.end()-1))) return {};
    if(message.size()>1)result.message.assign(reinterpret_cast<const char*>(message.data()),message.size()-1);
    if(result.message.empty())return {};
    return result;
}
std::optional<Notification> read_notification_event(std::string_view name,const Value& body,const CircuitIdentity& id)
{
    const auto* object=std::get_if<Value::Object>(&body.data);if(!object)return {};
    const auto block=[&](std::string_view key)->const Value::Array* {
        const auto it=object->find(key);return it==object->end()?nullptr:std::get_if<Value::Array>(&it->second.data);
    };
    bool valid=true;
    const auto field=[&](std::string_view group,std::string_view key)->const Value* {
        const auto* array=block(group);if(!array || array->size()!=1){valid=false;return nullptr;}
        const auto* map=std::get_if<Value::Object>(&array->front().data);if(!map){valid=false;return nullptr;}
        const auto it=map->find(key);if(it==map->end()){valid=false;return nullptr;}return &it->second;
    };
    Writer w;
    const auto uuid=[&](std::string_view group,std::string_view key){const auto* value=field(group,key);const auto* text=value?std::get_if<std::string>(&value->data):nullptr;auto parsed=text?parse_uuid(*text):std::nullopt;if(!parsed)valid=false;w.uuid(parsed.value_or(Uuid{}));};
    const auto string=[&](std::string_view group,std::string_view key,bool wide=false){const auto* value=field(group,key);const auto* text=value?std::get_if<std::string>(&value->data):nullptr;if(!text || text->size()>(wide?4096u:254u) || text->find('\0')!=text->npos){valid=false;return;}const auto size=text->size()+1;w.u8(std::uint8_t(size));if(wide)w.u8(std::uint8_t(size>>8));w.bytes.insert(w.bytes.end(),text->begin(),text->end());w.u8(0);};
    const auto integer=[&](std::string_view group,std::string_view key){const auto* value=field(group,key);const auto* number=value?std::get_if<std::int64_t>(&value->data):nullptr;if(!number || *number<INT32_MIN || *number>UINT32_MAX){valid=false;return;}w.u32(std::uint32_t(*number));};
    std::uint16_t number=0;
    if(name=="ScriptQuestion") {
        number=188;uuid("Data","TaskID");uuid("Data","ItemID");string("Data","ObjectName");string("Data","ObjectOwner");integer("Data","Questions");
        if(block("Experience"))uuid("Experience","ExperienceID");
    } else if(name=="ScriptDialog") {
        number=190;uuid("Data","ObjectID");string("Data","FirstName");string("Data","LastName");string("Data","ObjectName");string("Data","Message",true);integer("Data","ChatChannel");uuid("Data","ImageID");
        const auto* buttons=block("Buttons");if(!buttons || buttons->empty() || buttons->size()>12)return {};
        w.u8(std::uint8_t(buttons->size()));for(const auto& button:*buttons){const auto* map=std::get_if<Value::Object>(&button.data);if(!map)return {};auto it=map->find("ButtonLabel");if(it==map->end())return {};const auto* text=std::get_if<std::string>(&it->second.data);if(!text || text->size()>254 || text->find('\0')!=text->npos)return {};w.u8(std::uint8_t(text->size()+1));w.bytes.insert(w.bytes.end(),text->begin(),text->end());w.u8(0);}
    } else if(name=="AlertMessage") {
        number=134;string("AlertData","Message");w.u8(0);w.u8(0);
    } else if(name=="AgentAlertMessage") {
        number=135;uuid("AgentData","AgentID");w.u8(0);string("AlertData","Message");
    } else if(name=="JoinGroupReply" || name=="LeaveGroupReply" || name=="EjectGroupMemberReply") {
        number=name=="JoinGroupReply"?344:name=="LeaveGroupReply"?348:346;uuid("AgentData","AgentID");uuid("GroupData","GroupID");
        const auto* value=field(number==346?"EjectData":"GroupData","Success");const auto* success=value?std::get_if<bool>(&value->data):nullptr;if(!success)return {};w.u8(*success);
    } else return {};
    if(!valid)return {};
    return read_notification(packet({Frequency::low,number},false,std::move(w)),id);
}
std::optional<Packet> notification_response(const CircuitIdentity& id,const NotificationResponse& response,std::string_view name)
{
    const auto& notification=response.notification;
    if (notification.kind==Notification::Kind::script_dialog) {
        if (notification.sender==Uuid{} || response.choice<0 || std::size_t(response.choice)>=notification.buttons.size()) return {};
        const auto& selected=notification.buttons[response.choice];
        const auto& label=selected=="!!llTextBox!!"?response.text:selected;
        if (label.size()>254 || label.find('\0')!=label.npos) return {};
        Writer w; identity(w,id); w.uuid(notification.sender); w.u32(std::bit_cast<std::uint32_t>(notification.channel)); w.u32(std::uint32_t(response.choice));
        w.u8(std::uint8_t(label.size()+1)); w.bytes.insert(w.bytes.end(),label.begin(),label.end()); w.u8(0);
        return packet({Frequency::low,191},true,std::move(w));
    }
    if (notification.kind==Notification::Kind::script_question) {
        if (notification.sender==Uuid{} || notification.item==Uuid{}) return {};
        Writer w; identity(w,id); w.uuid(notification.sender); w.uuid(notification.item); w.u32((response.accept && !response.block_experience)?(notification.questions & 0xffffe):0);
        return packet({Frequency::low,132},true,std::move(w));
    }
    if (notification.kind==Notification::Kind::friendship || notification.kind==Notification::Kind::calling_card) {
        if (notification.transaction==Uuid{} || (response.accept && response.folder==Uuid{})) return {};
        Writer w; identity(w,id); w.uuid(notification.transaction); if (response.accept) {w.u8(1);w.uuid(response.folder);}
        return packet({Frequency::low,std::uint16_t(notification.kind==Notification::Kind::calling_card?(response.accept?302:303):(response.accept?297:298))},true,std::move(w));
    }
    if (notification.kind==Notification::Kind::inventory_offer && notification.dialog==4 && !response.accept) {
        if (notification.item==Uuid{} || response.folder==Uuid{}) return {};
        InventoryMove move;move.destination=response.folder;
        (notification.asset_type==8 ? move.folders : move.items).push_back(notification.item);
        return std::move(inventory_move_packets(id,move).front());
    }
    if (notification.sender==Uuid{} || notification.transaction==Uuid{} || name.size()>254 || name.find('\0')!=name.npos) return {};
    std::uint8_t dialog=0; Uuid target=notification.sender;
    if (notification.kind==Notification::Kind::group_invitation) { if (notification.group==Uuid{} || (notification.offline && notification.transaction==Uuid{})) return {}; target=notification.group; dialog=response.accept?35:36; }
    else if (notification.kind==Notification::Kind::group_notice && notification.has_attachment) dialog=response.accept?33:34;
    else if (notification.kind==Notification::Kind::inventory_offer && notification.dialog==9) dialog=response.accept?10:11;
    else return {};
    if (response.accept && notification.kind!=Notification::Kind::group_invitation && response.folder==Uuid{}) return {};
    Writer w; identity(w,id); w.u8(0); w.uuid(target); w.u32(0); w.uuid({}); w.vec({}); w.u8(0); w.u8(dialog); w.uuid(notification.transaction); w.u32(0);
    w.u8(std::uint8_t(name.size()+1)); w.bytes.insert(w.bytes.end(),name.begin(),name.end()); w.u8(0); w.u8(1); w.u8(0); w.u8(0);
    if (response.accept && notification.kind!=Notification::Kind::group_invitation) { w.u8(16); w.u8(0); w.uuid(response.folder); }
    else { w.u8(1); w.u8(0); w.u8(0); }
    w.u32(0); w.u8(0);
    return packet({Frequency::low,254},true,std::move(w));
}
Packet retrieve_direct_messages(const CircuitIdentity& id) { Writer w; identity(w,id); return packet({Frequency::low,255},true,std::move(w)); }
Packet group_setting(const CircuitIdentity& id,const GroupSetting& setting)
{
    Writer w;identity(w,id);w.uuid(setting.group);
    if(setting.kind==GroupSetting::Kind::activate)return packet({Frequency::low,368},true,std::move(w));
    if(setting.kind==GroupSetting::Kind::join)return packet({Frequency::low,343},true,std::move(w));
    if(setting.kind==GroupSetting::Kind::leave)return packet({Frequency::low,347},true,std::move(w));
    w.u8(setting.accept_notices ? 1 : 0);w.u8(setting.list_in_profile ? 1 : 0);
    return packet({Frequency::low,370},true,std::move(w));
}
Packet group_profile_request(const CircuitIdentity& id,const Uuid& group) { Writer w; identity(w,id); w.uuid(group); return packet({Frequency::low,351},true,std::move(w)); }
std::optional<GroupProfileImage> read_group_profile(const Packet& p,const CircuitIdentity& id)
{
    if(p.message!=MessageId{Frequency::low,352})return {};
    PacketReader r(p.payload);const auto agent=r.uuid();GroupProfileImage result;result.group=r.uuid();
    const auto string=[](auto bytes,bool lines){if(!bytes.empty() && bytes.back()==0)bytes=bytes.first(bytes.size()-1);std::string out(bytes.begin(),bytes.end());
        for(auto& c:out)if((static_cast<unsigned char>(c)<32 && !(lines && c=='\n')) || c==127)c=' ';return out;};
    result.name=string(r.variable1(),false);result.charter=string(r.variable2(),true);result.listed=r.u8();result.title=string(r.variable1(),false);result.powers=r.u64();result.image=r.uuid();
    result.founder=r.uuid();result.fee=std::int32_t(r.u32());result.open=r.u8();r.u32();result.members=std::int32_t(r.u32());result.roles=std::int32_t(r.u32());r.u8();result.mature=r.u8();r.uuid();
    if(!r.done() || agent!=id.agent || result.group==Uuid{})return {};return result;
}
static std::string group_text(std::span<const std::uint8_t> bytes,bool lines)
{
    if(!bytes.empty() && bytes.back()==0)bytes=bytes.first(bytes.size()-1);
    std::string out(bytes.begin(),bytes.end());
    for(auto& c:out)if((static_cast<unsigned char>(c)<32 && !(lines && c=='\n')) || c==127)c=' ';
    return out;
}
std::optional<Packet> group_request(const CircuitIdentity& id,const GroupRequest& request)
{
    using Kind=GroupRequest::Kind;
    Writer w;identity(w,id);
    switch(request.kind) {
    case Kind::roles: case Kind::role_members: case Kind::titles:
        w.uuid(request.group);w.uuid(request.request);
        return packet({Frequency::low,std::uint16_t(request.kind==Kind::roles ? 371 : request.kind==Kind::role_members ? 373 : 375)},true,std::move(w));
    case Kind::notices: w.uuid(request.group);return packet({Frequency::low,58},true,std::move(w));
    case Kind::notice: w.uuid(request.id);return packet({Frequency::low,60},true,std::move(w));
    case Kind::set_title: w.uuid(request.group);w.uuid(request.id);return packet({Frequency::low,377},true,std::move(w));
    case Kind::eject: if(request.id==Uuid{})return {};w.uuid(request.group);w.u8(1);w.uuid(request.id);return packet({Frequency::low,345},true,std::move(w));
    case Kind::send_notice: {
        // The subject and text travel as one message, "subject|text", as the reference viewer sends them.
        const auto body=request.subject+"|"+request.message;
        if(request.subject.empty() || body.size()>1023 || body.find('\0')!=body.npos || request.name.size()>254 || request.name.find('\0')!=request.name.npos)return {};
        w.u8(0);w.uuid(request.group);w.u32(0);w.uuid({});w.vec({});w.u8(0);w.u8(32);w.uuid({});w.u32(0);
        w.u8(std::uint8_t(request.name.size()+1));w.bytes.insert(w.bytes.end(),request.name.begin(),request.name.end());w.u8(0);
        const auto length=std::uint16_t(body.size()+1);w.u8(std::uint8_t(length));w.u8(std::uint8_t(length>>8));
        w.bytes.insert(w.bytes.end(),body.begin(),body.end());w.u8(0);
        w.u8(1);w.u8(0);w.u8(0);w.u32(0);w.u8(0);
        return packet({Frequency::low,254},true,std::move(w));
    }
    }
    return {};
}
std::optional<GroupReply> read_group_reply(const Packet& p,const CircuitIdentity& id)
{
    PacketReader r(p.payload);GroupReply result;Uuid agent{};
    if(p.message==MessageId{Frequency::low,372}) {
        result.kind=GroupReply::Kind::roles;agent=r.uuid();result.group=r.uuid();result.request=r.uuid();result.total=r.u32();
        const auto count=r.u8();
        for(unsigned i=0;i<count && r.ok();++i) {
            GroupRole role;role.id=r.uuid();role.name=group_text(r.variable1(),false);role.title=group_text(r.variable1(),false);
            role.description=group_text(r.variable1(),true);role.powers=r.u64();role.members=r.u32();result.roles.push_back(std::move(role));
        }
    } else if(p.message==MessageId{Frequency::low,374}) {
        result.kind=GroupReply::Kind::role_members;agent=r.uuid();result.group=r.uuid();result.request=r.uuid();result.total=r.u32();
        const auto count=r.u8();
        for(unsigned i=0;i<count && r.ok();++i){const auto role=r.uuid();const auto member=r.uuid();result.role_members.emplace_back(role,member);}
    } else if(p.message==MessageId{Frequency::low,376}) {
        result.kind=GroupReply::Kind::titles;agent=r.uuid();result.group=r.uuid();result.request=r.uuid();
        const auto count=r.u8();
        for(unsigned i=0;i<count && r.ok();++i){GroupTitle title;title.title=group_text(r.variable1(),false);title.role=r.uuid();title.selected=r.u8()!=0;result.titles.push_back(std::move(title));}
    } else if(p.message==MessageId{Frequency::low,59}) {
        result.kind=GroupReply::Kind::notices;agent=r.uuid();result.group=r.uuid();
        const auto count=r.u8();
        for(unsigned i=0;i<count && r.ok();++i) {
            GroupNoticeEntry notice;notice.id=r.uuid();notice.timestamp=r.u32();notice.from=group_text(r.variable2(),false);notice.subject=group_text(r.variable2(),false);
            notice.attachment=r.u8()!=0;notice.asset_type=r.u8();
            // An empty list is one entry with no id.
            if(notice.id!=Uuid{})result.notices.push_back(std::move(notice));
        }
    } else return {};
    if(!r.done() || agent!=id.agent || result.group==Uuid{})return {};
    return result;
}
std::optional<std::vector<GroupMember>> read_group_members(std::string_view llsd)
{
    const auto parsed=parse_inventory_llsd(llsd);
    const auto* root=parsed ? std::get_if<Value::Object>(&parsed->data) : nullptr;if(!root)return {};
    const auto find=[](const Value::Object& map,std::string_view key)->const Value* {const auto it=map.find(key);return it==map.end() ? nullptr : &it->second;};
    const auto* members=find(*root,"members");const auto* list=members ? std::get_if<Value::Object>(&members->data) : nullptr;if(!list)return {};
    // Powers come as hexadecimal text; a member's title as an index into titles, the first being the default.
    const auto hex=[](const Value* value)->std::optional<std::uint64_t> {
        if(!value)return {};
        if(const auto* number=std::get_if<std::int64_t>(&value->data))return std::uint64_t(*number);
        const auto* text=std::get_if<std::string>(&value->data);if(!text)return {};
        std::string_view digits=*text;if(digits.starts_with("0x") || digits.starts_with("0X"))digits.remove_prefix(2);
        std::uint64_t out=0;const auto [end,error]=std::from_chars(digits.data(),digits.data()+digits.size(),out,16);
        if(error!=std::errc{} || end!=digits.data()+digits.size())return {};
        return out;
    };
    std::vector<std::string> titles;
    if(const auto* value=find(*root,"titles"))if(const auto* array=std::get_if<Value::Array>(&value->data))
        for(const auto& entry:*array){const auto* text=std::get_if<std::string>(&entry.data);titles.push_back(text ? *text : std::string());}
    std::uint64_t default_powers=0;
    if(const auto* value=find(*root,"defaults"))if(const auto* map=std::get_if<Value::Object>(&value->data))default_powers=hex(find(*map,"default_powers")).value_or(0);
    std::vector<GroupMember> result;result.reserve(list->size());
    for(const auto& [key,value]:*list) {
        const auto member=parse_uuid(key);if(!member)continue;
        GroupMember entry;entry.id=*member;entry.powers=default_powers;if(!titles.empty())entry.title=titles.front();
        if(const auto* info=std::get_if<Value::Object>(&value.data)) {
            if(const auto* login=find(*info,"last_login"))if(const auto* text=std::get_if<std::string>(&login->data))entry.last_login=*text;
            if(const auto* title=find(*info,"title"))if(const auto* index=std::get_if<std::int64_t>(&title->data);index && *index>=0 && std::size_t(*index)<titles.size())entry.title=titles[std::size_t(*index)];
            if(const auto powers=hex(find(*info,"powers")))entry.powers=*powers;
            entry.owner=find(*info,"owner")!=nullptr;
        }
        entry.online=entry.last_login=="Online";
        result.push_back(std::move(entry));
    }
    return result;
}
Packet avatar_profile_request(const CircuitIdentity& id,const Uuid& avatar) { Writer w; identity(w,id); w.uuid(avatar); return packet({Frequency::low,169},true,std::move(w)); }
std::optional<AvatarProfileImage> read_avatar_profile(const Packet& p,const CircuitIdentity& id)
{
    if (p.message!=MessageId{Frequency::low,171}) return {};
    PacketReader r(p.payload); const auto agent=r.uuid(); AvatarProfileImage result; result.avatar=r.uuid(); result.image=r.uuid();
    const auto string=[](auto bytes) {if(!bytes.empty() && bytes.back()==0)bytes=bytes.first(bytes.size()-1);return std::string(bytes.begin(),bytes.end());};
    result.first_life_image=r.uuid();result.partner=r.uuid();result.about=string(r.variable2());result.first_life=string(r.variable1());
    result.member_since=string(r.variable1());r.variable1();r.variable1();result.online=(r.u32()&0x10u)!=0;
    if (!r.done() || agent!=id.agent || result.avatar==Uuid{}) return {}; return result;
}
Packet parcel_info_request(const CircuitIdentity& id,const Uuid& parcel) { Writer w; identity(w,id); w.uuid(parcel); return packet({Frequency::low,54},true,std::move(w)); }
std::optional<ParcelInfo> read_parcel_info(const Packet& p,const CircuitIdentity& id)
{
    if (p.message!=MessageId{Frequency::low,55}) return {};
    Reader r{p.payload}; Uuid agent{}; ParcelInfo result; std::uint32_t area=0,billable=0,sale=0,auction=0; float dwell=0;
    // The description keeps its line breaks; other control characters become spaces.
    const auto description=[&](std::string& out) {
        std::uint8_t size; if (!r.u8(size) || !r.skip(size)) return false;
        auto text=r.bytes.subspan(r.offset-size,size); if (!text.empty() && text.back()==0) text=text.first(text.size()-1);
        out.assign(reinterpret_cast<const char*>(text.data()),text.size());
        for (auto& c:out) if ((static_cast<unsigned char>(c)<32 && c!='\n') || c==127) c=' ';
        return true;
    };
    if (!r.uuid(agent) || !r.uuid(result.parcel) || !r.uuid(result.owner) || !r.text8(result.name) || !description(result.description) || !r.u32(area) || !r.u32(billable) || !r.u8(result.flags) ||
        !r.vec(result.global) || !r.text8(result.sim) || !r.uuid(result.snapshot) || !r.f32(dwell) || !r.u32(sale) || !r.u32(auction) || !r.end() || agent!=id.agent || result.parcel==Uuid{}) return {};
    result.area=std::int32_t(area); return result;
}
Packet parcel_request(const CircuitIdentity& id,const ParcelRequest& request)
{
    Writer w; identity(w,id);
    switch (request.kind) {
    case ParcelRequest::Kind::dwell: w.u32(std::uint32_t(request.local_id)); w.uuid({}); return packet({Frequency::low,218},true,std::move(w));
    case ParcelRequest::Kind::covenant: return packet({Frequency::low,203},true,std::move(w));
    case ParcelRequest::Kind::access: w.u32(0); w.u32(request.flags); w.u32(std::uint32_t(request.local_id)); return packet({Frequency::low,215},true,std::move(w));
    case ParcelRequest::Kind::select_area:
        w.u32(std::uint32_t(selected_parcel_sequence)); w.f32(request.area.west); w.f32(request.area.south); w.f32(request.area.east); w.f32(request.area.north); w.u8(request.snap);
        return packet({Frequency::medium,11},true,std::move(w));
    case ParcelRequest::Kind::select: case ParcelRequest::Kind::hover: {
        // A 4 m square around the point, on the parcel grid; the simulator answers for the parcel there.
        const auto snap=[](float v){return std::round(v/4.f)*4.f;};
        const float west=std::clamp(snap(request.point[0]-2.f),0.f,252.f),south=std::clamp(snap(request.point[1]-2.f),0.f,252.f);
        w.u32(std::uint32_t(request.kind==ParcelRequest::Kind::hover ? hovered_parcel_sequence : selected_parcel_sequence)); w.f32(west); w.f32(south); w.f32(west+4.f); w.f32(south+4.f); w.u8(1);
        return packet({Frequency::medium,11},true,std::move(w));
    }
    case ParcelRequest::Kind::owners: case ParcelRequest::Kind::go_here: break;
    }
    w.u32(std::uint32_t(request.local_id)); return packet({Frequency::low,56},true,std::move(w));
}
Packet autopilot_request(const CircuitIdentity& id,double x,double y,double z)
{
    Writer w; identity(w,id); w.uuid({});
    const auto text=[&](std::string_view value){w.u8(std::uint8_t(value.size()+1));w.bytes.insert(w.bytes.end(),value.begin(),value.end());w.u8(0);};
    text("autopilot"); w.uuid({});
    w.u8(3);
    for (const double v:{x,y,z}) text(std::format("{:.3f}",v));
    return packet({Frequency::low,261},true,std::move(w));
}
std::optional<ParcelReply> read_parcel_reply(const Packet& p,const CircuitIdentity& id)
{
    if (p.message.frequency!=Frequency::low) return {};
    Reader r{p.payload}; Uuid agent{};
    if (p.message.number==219) {
        ParcelDwell dwell; std::uint32_t local=0; Uuid parcel{};
        if (!r.uuid(agent) || agent!=id.agent || !r.u32(local) || !r.uuid(parcel) || !r.f32(dwell.dwell) || !r.end()) return {};
        dwell.local_id=std::int32_t(local); return dwell;
    }
    if (p.message.number==204) {
        EstateCovenant covenant;
        if (!r.uuid(covenant.covenant) || !r.u32(covenant.timestamp) || !r.text8(covenant.estate) || !r.uuid(covenant.owner) || !r.end()) return {};
        return covenant;
    }
    if (p.message.number==216) {
        ParcelAccessList list; std::uint32_t sequence=0,local=0; std::uint8_t count=0;
        if (!r.uuid(agent) || agent!=id.agent || !r.u32(sequence) || !r.u32(list.flags) || !r.u32(local) || !r.u8(count)) return {};
        list.local_id=std::int32_t(local); list.entries.reserve(count);
        for (unsigned i=0;i<count;++i) {
            ParcelAccessEntry entry; std::uint32_t time=0;
            if (!r.uuid(entry.id) || !r.u32(time) || !r.u32(entry.flags)) return {};
            entry.time=std::int32_t(time);
            if (entry.id!=Uuid{}) list.entries.push_back(entry);
        }
        if (!r.end()) return {};
        return list;
    }
    if (p.message.number==205) {
        ParcelHighlight highlight; std::uint8_t reset=0,count=0;
        if (!r.u8(reset) || !r.u8(count)) return {};
        highlight.reset=reset!=0; highlight.objects.resize(count);
        for (auto& object:highlight.objects) if (!r.u32(object)) return {};
        if (!r.end()) return {};
        return highlight;
    }
    return {};
}
std::vector<Packet> parcel_action(const CircuitIdentity& id,const ParcelAction& action)
{
    using Kind=ParcelAction::Kind;
    std::vector<Packet> packets;
    const auto local=std::uint32_t(action.local_id);
    Writer w; identity(w,id);
    switch (action.kind) {
    case Kind::clean_time: w.u32(local); w.u32(std::uint32_t(action.value)); packets.push_back(packet({Frequency::low,200},true,std::move(w))); break;
    case Kind::select_objects: case Kind::return_objects: {
        // No owners: one null block, as the reference viewer sends. Return also sends one null task.
        const bool select=action.kind==Kind::select_objects;
        w.u32(local); w.u32(action.type);
        if (!select) {w.u8(1); w.uuid({});}
        const auto count=std::min<std::size_t>(action.ids.size(),255);
        w.u8(std::uint8_t(std::max<std::size_t>(count,1))); if (!count) w.uuid({});
        for (std::size_t i=0;i<count;++i) w.uuid(action.ids[i]);
        packets.push_back(packet({Frequency::low,select ? std::uint16_t(202) : std::uint16_t(199)},true,std::move(w))); break;
    }
    case Kind::deed: w.uuid(action.group); w.u32(local); packets.push_back(packet({Frequency::low,207},true,std::move(w))); break;
    case Kind::release: w.u32(local); packets.push_back(packet({Frequency::low,212},true,std::move(w))); break;
    case Kind::reclaim: w.u32(local); packets.push_back(packet({Frequency::low,208},true,std::move(w))); break;
    case Kind::buy:
        w.uuid(action.group); w.u8(action.group_owned); w.u8(action.remove_contribution); w.u32(local); w.u8(1);
        w.u32(std::uint32_t(action.value)); w.u32(std::uint32_t(action.area));
        packets.push_back(packet({Frequency::low,213},true,std::move(w))); break;
    case Kind::modify_land:
        // The byte is the old fixed brush sizes' index, the largest of 1, 2 and 4 m below the size, which older regions read.
        w.u8(action.change); w.u8(action.brush>4.f ? 2 : action.brush>2.f ? 1 : 0); w.f32(action.seconds); w.f32(action.height);
        w.u8(1); w.u32(local); w.f32(action.area_m.west); w.f32(action.area_m.south); w.f32(action.area_m.east); w.f32(action.area_m.north);
        w.u8(1); w.f32(action.brush);
        packets.push_back(packet({Frequency::low,124},!action.stroke,std::move(w))); break;
    case Kind::undo_land: packets.push_back(packet({Frequency::low,77},true,std::move(w))); break;
    case Kind::divide: case Kind::join:
        w.f32(action.area_m.west); w.f32(action.area_m.south); w.f32(action.area_m.east); w.f32(action.area_m.north);
        packets.push_back(packet({Frequency::low,action.kind==Kind::divide ? std::uint16_t(211) : std::uint16_t(210)},true,std::move(w))); break;
    case Kind::buy_pass: w.u32(local); packets.push_back(packet({Frequency::low,206},true,std::move(w))); break;
    case Kind::access_list: {
        // One transaction; an empty list is one packet of no sections with one null entry.
        Uuid transaction{}; std::random_device random; for (auto& byte:transaction) byte=std::uint8_t(random());
        constexpr std::size_t per_packet=48;
        const auto sections=(action.entries.size()+per_packet-1)/per_packet;
        for (std::size_t section=0;section<std::max<std::size_t>(sections,1);++section) {
            Writer part; identity(part,id);
            part.u32(action.type); part.u32(local); part.uuid(transaction); part.u32(std::uint32_t(section+1)); part.u32(std::uint32_t(sections));
            const auto first=section*per_packet,last=std::min(action.entries.size(),first+per_packet);
            if (first>=last) {part.u8(1); part.uuid({}); part.u32(0); part.u32(0);}
            else {part.u8(std::uint8_t(last-first)); for (auto i=first;i<last;++i) {part.uuid(action.entries[i].id); part.u32(std::uint32_t(action.entries[i].time)); part.u32(action.entries[i].flags);}}
            packets.push_back(packet({Frequency::low,217},true,std::move(part)));
        }
        break;
    }
    }
    return packets;
}
std::optional<FriendPresence> read_friend_presence(const Packet& p)
{
    if (p.message!=MessageId{Frequency::low,322} && p.message!=MessageId{Frequency::low,323}) return {};
    PacketReader r(p.payload); FriendPresence result; result.online=p.message.number==322;
    const auto count=r.u8(); result.avatars.reserve(count);
    for (unsigned i=0;i<count;++i) { const auto id=r.uuid(); if (id==Uuid{}) return {}; result.avatars.push_back(id); }
    if (!r.done()) return {}; return result;
}
namespace {
std::optional<Packet> create_item(const CircuitIdentity& id,const InventoryCreate& request)
{
    if (request.folder==Uuid{} || !request.callback || request.name.empty() || request.name.size()>254 || request.description.size()>254 ||
        request.name.find('\0')!=std::string::npos || request.description.find('\0')!=std::string::npos) return {};
    Writer w; identity(w,id); w.u32(request.callback); w.uuid(request.folder); w.uuid(request.transaction); w.u32(request.next_owner);
    w.u8(std::uint8_t(request.type)); w.u8(std::uint8_t(request.inventory_type)); w.u8(request.wearable);
    for (const auto* text:{&request.name,&request.description}) {w.u8(std::uint8_t(text->size()+1));w.bytes.insert(w.bytes.end(),text->begin(),text->end());w.u8(0);}
    return packet({Frequency::low,305},true,std::move(w));
}
}
std::optional<Packet> create_landmark(const CircuitIdentity& id,const LandmarkRequest& request)
{
    return create_item(id,InventoryCreate{request.folder,request.callback,3,3,0,0x7fffffff,request.name,request.description});
}
std::vector<Packet> inventory_request_packets(const CircuitIdentity& id,const InventoryRequest& request)
{
    std::vector<Packet> packets;
    if (const auto* create=std::get_if<InventoryCreate>(&request)) {if (auto packet=create_item(id,*create)) packets.push_back(std::move(*packet)); return packets;}
    const auto& copy=std::get<InventoryCopy>(request);
    if (copy.folder==Uuid{} || copy.items.empty() || copy.items.size()>256 || copy.name.size()>254 || copy.name.find('\0')!=std::string::npos) return packets;
    // CopyInventoryItem: an empty new name keeps each item's own name.
    for (std::size_t start=0;start<copy.items.size();start+=24) {
        const auto count=std::min<std::size_t>(24,copy.items.size()-start);
        Writer w; identity(w,id); w.u8(std::uint8_t(count));
        for (std::size_t n=start;n<start+count;++n) {
            if (copy.items[n].item==Uuid{} || copy.items[n].owner==Uuid{}) return {};
            w.u32(copy.callback); w.uuid(copy.items[n].owner); w.uuid(copy.items[n].item); w.uuid(copy.folder);
            w.u8(std::uint8_t(copy.name.empty() ? 0 : copy.name.size()+1));
            if (!copy.name.empty()) { w.bytes.insert(w.bytes.end(),copy.name.begin(),copy.name.end()); w.u8(0); }
        }
        packets.push_back(packet({Frequency::low,269},true,std::move(w)));
    }
    return packets;
}
bool asset_upload_inline(const AssetUpload& upload) { return upload.data.size()+100<1200; }
Packet asset_upload_request(const AssetUpload& upload)
{
    Writer w; w.uuid(upload.transaction); w.u8(std::uint8_t(upload.type)); w.u8(0); w.u8(0);
    const auto inline_data=asset_upload_inline(upload);
    w.u16(inline_data?std::uint16_t(upload.data.size()):0);
    if (inline_data) w.bytes.insert(w.bytes.end(),upload.data.begin(),upload.data.end());
    return packet({Frequency::low,333},true,std::move(w));
}
std::optional<AssetUploadComplete> read_asset_upload_complete(const Packet& p)
{
    if (p.message!=MessageId{Frequency::low,334}) return {};
    PacketReader r(p.payload); AssetUploadComplete result; result.asset=r.uuid(); result.type=std::int8_t(r.u8()); result.success=r.u8()!=0;
    if (!r.done()) return {};
    return result;
}
std::optional<XferRequest> read_xfer_request(const Packet& p)
{
    if (p.message!=MessageId{Frequency::low,156}) return {};
    PacketReader r(p.payload); XferRequest result; result.id=r.u64(); r.variable1(); r.u8(); r.u8(); result.big=r.u8()!=0;
    result.file=r.uuid(); result.type=std::int16_t(r.u16());
    if (!r.done()) return {};
    return result;
}
std::optional<Packet> xfer_upload_packet(std::uint64_t id,std::span<const std::uint8_t> data,std::uint32_t number,std::size_t chunk)
{
    const auto start=std::size_t(number)*chunk;
    if (chunk==0 || data.empty() || start>=data.size() || number>=0x80000000u) return {};
    const auto size=std::min(chunk,data.size()-start); const bool last=start+size>=data.size();
    Writer w; w.u32(std::uint32_t(id)); w.u32(std::uint32_t(id>>32)); w.u32(number|(last?0x80000000u:0u));
    w.u16(std::uint16_t(size+(number==0?4:0)));
    if (number==0) w.u32(std::uint32_t(data.size()));
    w.bytes.insert(w.bytes.end(),data.begin()+std::ptrdiff_t(start),data.begin()+std::ptrdiff_t(start+size));
    return packet({Frequency::high,18},true,std::move(w));
}
std::optional<std::pair<std::uint64_t,std::uint32_t>> read_confirm_xfer(const Packet& p)
{
    if (p.message!=MessageId{Frequency::high,19}) return {};
    PacketReader r(p.payload); const auto id=r.u64(); const auto number=r.u32();
    if (!r.done()) return {};
    return std::pair{id,number};
}
std::vector<Packet> inventory_move_packets(const CircuitIdentity& id,const InventoryMove& move)
{
    if (move.destination==Uuid{} || move.items.size()+move.folders.size()>256) return {};
    std::vector<Packet> packets;
    const auto append=[&](std::span<const Uuid> entries,bool folders) {
        for (std::size_t start=0;start<entries.size();start+=24) {
            const auto block=entries.subspan(start,std::min<std::size_t>(24,entries.size()-start));
            Writer w; identity(w,id); w.u8(0); w.u8(std::uint8_t(block.size()));
            for (const auto& entry:block) {
                w.uuid(entry); w.uuid(move.destination);
                if (!folders) {w.u8(1);w.u8(0);}
            }
            packets.push_back(packet({Frequency::low,std::uint16_t(folders?275:268)},true,std::move(w)));
        }
    };
    append(move.folders,true);append(move.items,false);
    return packets;
}

std::optional<InventoryUpdate> read_inventory_update(const Packet& p,const CircuitIdentity& id)
{
    const bool bulk=p.message==MessageId{Frequency::low,281};
    if (!bulk && p.message!=MessageId{Frequency::low,267}) return {};
    PacketReader r(p.payload);
    if (r.uuid()!=id.agent) return {};
    const bool approved=bulk || r.u8()!=0;
    r.uuid();
    InventoryUpdate result;
    if (bulk) for (unsigned i=0,count=r.u8();i<count && r.ok();++i) {
        InventoryUpdate::Folder folder{r.uuid(),r.uuid()};
        r.u8(); r.variable1();
        if (folder.id!=Uuid{} && folder.parent!=Uuid{}) result.folders.push_back(folder);
    }
    for (unsigned i=0,count=r.u8();i<count && r.ok();++i) {
        InventoryUpdate::Item item;
        item.id=r.uuid();
        if (bulk) {item.callback=r.u32(); item.parent=r.uuid();}
        else {item.parent=r.uuid(); item.callback=r.u32();}
        r.uuid();r.uuid();r.uuid(); for (int j=0;j<5;++j) r.u32(); r.u8(); item.asset=r.uuid();
        item.type=r.u8(); item.inventory_type=r.u8(); r.u32();r.u8();r.u32();r.variable1();r.variable1();r.u32();r.u32();
        if (approved && item.id!=Uuid{} && item.parent!=Uuid{}) result.items.push_back(item);
    }
    if (!r.done()) return {};
    return result;
}
std::optional<InventoryUpdate> read_inventory_update_event(std::string_view name,const Value& body,const CircuitIdentity& id)
{
    if (name!="BulkUpdateInventory" && name!="UpdateCreateInventoryItem") return {};
    const auto field=[](const Value& value,std::string_view key)->const Value* {
        const auto* map=std::get_if<Value::Object>(&value.data);
        if (!map) return nullptr;
        const auto it=map->find(key);
        return it==map->end()?nullptr:&it->second;
    };
    const auto array=[&](std::string_view key)->const Value::Array* {
        const auto* value=field(body,key);
        return value?std::get_if<Value::Array>(&value->data):nullptr;
    };
    const auto uuid=[&](const Value& value,std::string_view key)->std::optional<Uuid> {
        const auto* entry=field(value,key);
        const auto* text=entry?std::get_if<std::string>(&entry->data):nullptr;
        // The event queue writes a null UUID as an empty one (the BulkUpdateInventory a copy is answered with carries an
        // empty FolderData entry of them); reading it as invalid dropped the whole update, and with it the copied item.
        if (text && text->empty()) return Uuid{};
        return text?parse_uuid(*text):std::nullopt;
    };
    // CallbackID is a U32, which the event queue sends as four base64 bytes, most significant first ("AAAAAQ==" is 1).
    const auto callback=[&](const Value& value)->std::uint32_t {
        const auto* entry=field(value,"CallbackID");
        if (!entry) return 0;
        if (const auto* number=std::get_if<std::int64_t>(&entry->data)) return std::uint32_t(*number);
        const auto* text=std::get_if<std::string>(&entry->data);
        if (!text || text->size()!=8 || text->substr(6)!="==") return 0;
        constexpr std::string_view digits="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::uint64_t bits=0;
        for (std::size_t i=0;i<6;++i) {const auto at=digits.find((*text)[i]);if (at==digits.npos) return 0;bits=bits<<6|at;}
        return std::uint32_t(bits>>4); // 36 bits read; the last 4 are padding
    };
    const auto* agent=array("AgentData");
    if (!agent || agent->size()!=1 || uuid(agent->front(),"AgentID")!=id.agent) return {};
    InventoryUpdate result;
    const bool bulk=name=="BulkUpdateInventory";
    if (!bulk) {
        const auto* approved=field(agent->front(),"SimApproved");
        const auto* flag=approved?std::get_if<bool>(&approved->data):nullptr;
        if (!flag || !*flag) return {};
    }
    if (bulk) if (const auto* folders=array("FolderData")) for (const auto& folder:*folders) {
        const auto key=uuid(folder,"FolderID"),parent=uuid(folder,"ParentID");
        if (!key || !parent) return {};
        if (*key!=Uuid{} && *parent!=Uuid{}) result.folders.push_back({*key,*parent});
    }
    if (const auto* items=array(bulk?"ItemData":"InventoryData")) for (const auto& item:*items) {
        const auto key=uuid(item,"ItemID"),parent=uuid(item,"FolderID");
        if (!key || !parent) return {};
        if (*key!=Uuid{} && *parent!=Uuid{}) result.items.push_back({*key,*parent,{},callback(item)});
    }
    return result;
}
std::optional<Packet> restore_attachments(const CircuitIdentity& id,std::span<const AttachmentItem> items,const Uuid& transaction,std::uint8_t total)
{
    const auto nonzero=[](const Uuid& value){return std::any_of(value.begin(),value.end(),[](auto b){return b!=0;});};
    if (items.empty() || items.size()>4 || total<items.size() || !nonzero(transaction)) return {};
    Writer w;identity(w,id);w.uuid(transaction);w.u8(total);w.u8(0);w.u8(std::uint8_t(items.size()));
    for (const auto& item:items) {
        if (!nonzero(item.id) || item.owner!=id.agent || item.name.size()>254 || item.description.size()>254 ||
            item.name.find('\0')!=item.name.npos || item.description.find('\0')!=item.description.npos) return {};
        w.uuid(item.id);w.uuid(item.owner);w.u8(std::uint8_t(0x80|(item.point&0x7f))); // Added at its point (0: the saved one); never replacing or detaching.
        w.u32(item.flags);w.u32(item.group_mask);w.u32(item.everyone_mask);w.u32(item.next_owner_mask);
        for (const auto* text:{&item.name,&item.description}) {
            w.u8(std::uint8_t(text->size()+1));w.bytes.insert(w.bytes.end(),text->begin(),text->end());w.u8(0);
        }
    }
    return packet({Frequency::low,396},true,std::move(w));
}
std::optional<Packet> restore_attachment(const CircuitIdentity& id,const AttachmentItem& item,const Uuid& transaction)
{
    const auto nonzero=[](const Uuid& value){return std::any_of(value.begin(),value.end(),[](auto b){return b!=0;});};
    if (!nonzero(item.id) || item.owner!=id.agent || !nonzero(transaction) || item.name.size()>254 || item.description.size()>254 ||
        item.name.find('\0')!=item.name.npos || item.description.find('\0')!=item.description.npos) return {};
    Writer w;identity(w,id);w.uuid(transaction);w.u8(1);w.u8(0);w.u8(1);
    w.uuid(item.id);w.uuid(item.owner);w.u8(std::uint8_t(0x80|(item.point&0x7f))); // Added at its point (0: the saved one); never replacing or detaching.
    w.u32(item.flags);w.u32(item.group_mask);w.u32(item.everyone_mask);w.u32(item.next_owner_mask);
    for (const auto* text:{&item.name,&item.description}) {
        w.u8(std::uint8_t(text->size()+1));w.bytes.insert(w.bytes.end(),text->begin(),text->end());w.u8(0);
    }
    return packet({Frequency::low,396},true,std::move(w));
}
std::optional<Packet> detach_attachment(const CircuitIdentity& id,const Uuid& item)
{
    if (id.agent==Uuid{} || item==Uuid{}) return {};
    Writer w;w.uuid(id.agent);w.uuid(item);
    return packet({Frequency::low,397},true,std::move(w));
}
std::optional<Packet> detach_object(const CircuitIdentity& id,std::uint32_t local_id)
{
    if (id.agent==Uuid{} || !local_id) return {};
    Writer w;identity(w,id);w.u8(1);w.u32(local_id);
    return packet({Frequency::low,113},true,std::move(w));
}
Packet agent_update(const CircuitIdentity& id, const Vec3& camera, bool hide_title)
{
    AgentInput input; input.camera.position = camera; input.hide_title=hide_title; return agent_update_input(id,input);
}
Packet agent_update_view(const CircuitIdentity& id, const CameraView& camera)
{
    AgentInput input;input.camera=camera;return agent_update_input(id,input);
}
Packet agent_update_input(const CircuitIdentity& id,const AgentInput& input)
{
    const auto& camera=input.camera;
    Writer w; identity(w,id);
    const auto& q=input.body_rotation;const float sign=q[3]<0 ? -1.f : 1.f;
    const auto component=[&](unsigned i){return q[i]==0 ? 0.f : q[i]*sign;};
    const Vec3 packed{component(0),component(1),component(2)};
    w.vec(packed); w.vec(packed); w.u8(0);
    w.vec(camera.position); w.vec(camera.at); w.vec(camera.left); w.vec(camera.up);
    w.f32(bounded_draw_distance(camera.draw_distance)); w.u32(input.controls); w.u8(input.hide_title ? 1 : 0); // Flags: AU_FLAGS_HIDETITLE
    return packet({Frequency::high,4},false,std::move(w));
}
Packet agent_throttle(const CircuitIdentity& id)
{
    Writer w; identity(w,id); w.u32(id.circuit); w.u32(0); w.u8(28);
    // The reference viewer's 3000 kbps profile (resend, land, wind, cloud, task, texture, asset; kbps x 1024),
    // at the 1.5 times it starts at: 4500 kbps. Task carries object updates.
    for (float kbps : {300.f,220.f,44.f,44.f,1006.f,1006.f,380.f}) w.f32(kbps*1.5f*1024.f);
    return packet({Frequency::low,81},true,std::move(w));
}
Packet packet_ack(std::span<const std::uint32_t> sequences)
{
    Writer w; const auto count = std::min<std::size_t>(sequences.size(),255); w.u8(std::uint8_t(count));
    for (std::size_t i = 0; i < count; ++i) w.u32(sequences[i]);
    return packet({Frequency::low,0xfffb},false,std::move(w));
}
Packet complete_ping(std::uint8_t id)
{
    Writer w; w.u8(id); return packet({Frequency::high,2},false,std::move(w));
}
Packet start_ping(std::uint8_t id,std::uint32_t oldest_unacked)
{
    Writer w;w.u8(id);w.u32(oldest_unacked);return packet({Frequency::high,1},false,std::move(w));
}
std::optional<std::vector<std::uint32_t>> read_packet_ack(const Packet& p)
{
    if (p.message != MessageId{Frequency::low,0xfffb}) return std::nullopt;
    Reader r{p.payload}; std::uint8_t count;
    if (!r.u8(count)) return std::nullopt;
    std::vector<std::uint32_t> result(count);
    for (auto& value : result) if (!r.u32(value)) return std::nullopt;
    return r.end() ? std::optional(std::move(result)) : std::nullopt;
}
std::optional<Movement> read_movement(const Packet& p, const CircuitIdentity& id)
{
    if (p.message != MessageId{Frequency::low,250}) return std::nullopt;
    Reader r{p.payload}; Movement result; result.agent=id.agent; std::uint32_t timestamp; std::uint16_t version;
    if (!identity(r,id) || !r.vec(result.position) || !r.vec(result.look_at) || !r.u64(result.region_handle) ||
        !r.u32(timestamp) || !r.u16(version) || !r.skip(version) || !r.end()) return std::nullopt;
    if (std::any_of(result.position.begin(),result.position.end(),[](float x) { return std::abs(x) > 65536.f; }) ||
        std::any_of(result.look_at.begin(),result.look_at.end(),[](float x) { return std::abs(x) > 2.f; })) return std::nullopt;
    return result;
}
bool valid_terrain(const TerrainSettings& value)
{
    return std::all_of(value.start_height.begin(),value.start_height.end(),[](float x){return std::isfinite(x) && std::abs(x)<=65536.f;}) &&
           std::all_of(value.height_range.begin(),value.height_range.end(),[](float x){return std::isfinite(x) && x>=0 && x<=65536.f;});
}
std::optional<Region> read_region(const Packet& p, std::size_t* rejected_at)
{
    if (rejected_at) *rejected_at=0;
    if (p.message != MessageId{Frequency::low,148}) return std::nullopt;
    Reader r{p.payload};
    const auto parse=[&]() -> std::optional<Region> {
    Region result; std::uint32_t flags; std::uint8_t access, manager, extended;
    float number;
    if (!r.u32(flags) || !r.u8(access) || !r.variable8(&result.name) || !r.uuid(result.owner) || !r.u8(manager) || manager > 1 ||
        !r.f32(result.water_height) || !r.f32(number) || !r.skip(16+4*16)) return std::nullopt;
    if (!std::isfinite(result.water_height) || std::abs(result.water_height)>65536.f) return std::nullopt;
    for (auto& id:result.terrain.textures) if (!r.uuid(id)) return std::nullopt;
    const auto terrain_value=[&](float& out,bool range) {
        std::uint32_t bits;
        if (!r.u32(bits)) return false;
        const float value=std::bit_cast<float>(bits);
        // Cosmetic terrain values must not prevent entry into an otherwise valid region.
        if (std::isfinite(value) && std::abs(value)<=65536.f && (!range || value>=0)) out=value;
        return true;
    };
    for (auto& height:result.terrain.start_height) if (!terrain_value(height,false)) return std::nullopt;
    for (auto& range:result.terrain.height_range) if (!terrain_value(range,true)) return std::nullopt;
    if (!r.uuid(result.id) || !r.skip(8) || !r.variable8() || !r.variable8() || !r.text8(result.product) ||
        !r.u8(extended) || !r.skip(std::size_t(extended)*16) || !r.end()) return std::nullopt;
    result.flags=flags; result.access=access; result.estate_manager=manager!=0;
    return result;
    };
    auto result=parse();
    if (!result && rejected_at) *rejected_at=r.offset;
    return result;
}
bool read_logout(const Packet& p, const CircuitIdentity& id)
{
    if (p.message != MessageId{Frequency::low,253}) return false;
    Reader r{p.payload}; std::uint8_t count;
    return identity(r,id) && r.u8(count) && r.skip(std::size_t(count)*16) && r.end();
}
std::optional<std::string> read_kick(const Packet& p, const CircuitIdentity& id)
{
    if (p.message != MessageId{Frequency::low,163}) return std::nullopt;
    Reader r{p.payload}; std::uint16_t size;
    if (!r.skip(6) || !identity(r,id) || !r.u16(size) || !r.skip(size) || !r.end()) return std::nullopt;
    auto text = r.bytes.subspan(r.offset-size,size);
    while (!text.empty() && text.back() == 0) text = text.first(text.size()-1);
    std::string reason(reinterpret_cast<const char*>(text.data()),text.size());
    for (auto& c : reason) if (static_cast<unsigned char>(c) < 32 || c == 127) c = ' ';
    // Shown in a dialog: keep it short, and do not end inside a UTF-8 sequence.
    if (reason.size() > 1000) {
        reason.resize(1000);
        while (!reason.empty() && (static_cast<unsigned char>(reason.back()) & 0xc0) == 0x80) reason.pop_back();
        if (!reason.empty() && static_cast<unsigned char>(reason.back()) >= 0xc0) reason.pop_back();
    }
    return reason;
}
std::optional<std::uint8_t> read_complete_ping(const Packet& p)
{
    if (p.message != MessageId{Frequency::high,2}) return std::nullopt;
    Reader r{p.payload}; std::uint8_t id;
    if (!r.u8(id) || !r.end()) return std::nullopt;
    return id;
}
// SimStats: the region block (x, y, flags, object capacity), then (stat id, value) pairs. Later blocks are ignored.
bool read_sim_stats(const Packet& p)
{
    if (p.message != MessageId{Frequency::low,140}) return false;
    Reader r{p.payload}; std::uint32_t x,y,flags,capacity; std::uint8_t count;
    if (!r.u32(x) || !r.u32(y) || !r.u32(flags) || !r.u32(capacity) || !r.u8(count)) return false;
    counters::Region region; region.object_capacity=capacity;
    for (unsigned i=0;i<count;++i) {
        std::uint32_t id,bits; if (!r.u32(id) || !r.u32(bits)) return false;
        if (id>=counters::Region::stat_count) continue;
        region.stats[id]=std::bit_cast<float>(bits);
        if (id<32) region.present|=1u<<id; else region.present_high|=1u<<(id-32);
    }
    std::lock_guard lock(counters::region_mutex);
    region.serial=counters::region.serial+1;counters::region=region;
    return true;
}
std::optional<std::uint8_t> read_ping(const Packet& p)
{
    if (p.message != MessageId{Frequency::high,1}) return std::nullopt;
    Reader r{p.payload}; std::uint8_t id; std::uint32_t oldest;
    if (!r.u8(id) || !r.u32(oldest) || !r.end()) return std::nullopt;
    return id;
}

}
