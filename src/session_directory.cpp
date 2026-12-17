#include "session_directory.h"
#include "packet_reader.h"
#include "session_xml.h"
#include <bit>
#include <cmath>

namespace prism::session {
namespace {
struct Out {
    Packet packet;
    explicit Out(std::uint16_t number) {packet.message={Frequency::low,number};packet.reliable=true;}
    void u8(std::uint8_t v) {packet.payload.push_back(v);}
    void u32(std::uint32_t v) {for(int i=0;i<4;++i)u8(std::uint8_t(v>>(8*i)));}
    void uuid(const Uuid& id) {packet.payload.insert(packet.payload.end(),id.begin(),id.end());}
    // A Variable 1 string: the text and its NUL, at most 255 bytes in all.
    void text(std::string_view s) {s=s.substr(0,254);u8(std::uint8_t(s.size()+1));packet.payload.insert(packet.payload.end(),s.begin(),s.end());u8(0);}
    void identity(const CircuitIdentity& id) {uuid(id.agent);uuid(id.session);}
};
std::string text_of(std::span<const std::uint8_t> bytes,bool lines=false) {
    if(!bytes.empty() && bytes.back()==0)bytes=bytes.first(bytes.size()-1);
    std::string out(bytes.begin(),bytes.end());
    for(auto& c:out)if((static_cast<unsigned char>(c)<32 && !(lines && c=='\n')) || c==127)c=' ';
    return out;
}
float finite(float v) {return std::isfinite(v) ? v : 0.f;}
// Variable blocks the template ends a message with may be missing from an old simulator's packet.
std::uint8_t count_of(PacketReader& r) {return r.remaining() ? r.u8() : 0;}
std::uint32_t status_of(PacketReader& r) {std::uint32_t status=0;for(unsigned i=0,n=count_of(r);i<n;++i)status|=r.u32();return status;}
std::array<double,3> global_of(PacketReader& r) {
    std::array<double,3> g{};for(auto& v:g){v=std::bit_cast<double>(r.u64());if(!std::isfinite(v))v=0;}return g;
}

const Value* field(const Value& v,std::string_view key) {
    const auto* o=std::get_if<Value::Object>(&v.data);if(!o)return nullptr;
    const auto it=o->find(key);return it==o->end() ? nullptr : &it->second;
}
const Value::Array* rows(const Value& body,std::string_view key) {const auto* f=field(body,key);return f ? std::get_if<Value::Array>(&f->data) : nullptr;}
const Value* first_row(const Value& body,std::string_view key) {const auto* r=rows(body,key);return r && !r->empty() ? &r->front() : nullptr;}
std::string llsd_string(const Value* v) {const auto* s=v ? std::get_if<std::string>(&v->data) : nullptr;return s ? *s : std::string{};}
Uuid llsd_uuid(const Value* v) {return parse_uuid(llsd_string(v)).value_or(Uuid{});}
std::int64_t llsd_number(const Value* v) {
    if(!v)return 0;
    if(const auto* n=std::get_if<std::int64_t>(&v->data))return *n;
    if(const auto* d=std::get_if<double>(&v->data))return std::isfinite(*d) ? std::int64_t(*d) : 0;
    if(const auto* b=std::get_if<bool>(&v->data))return *b;
    return 0;
}
double llsd_real(const Value* v) {
    if(!v)return 0;
    if(const auto* d=std::get_if<double>(&v->data))return std::isfinite(*d) ? *d : 0;
    return double(llsd_number(v));
}
bool llsd_bool(const Value* v) {return llsd_number(v)!=0;}
}

std::uint32_t classified_query_flags(bool pg,bool mature,bool adult) {
    std::uint32_t flags=0;
    if(pg)flags|=1u<<2;
    if(mature)flags|=1u<<3;
    if(pg && !mature)flags|=1u<<1; // the reference viewer sets the old "mature" bit for PG-only searches
    if(adult)flags|=1u<<6;
    return flags;
}

std::optional<Packet> directory_query(const CircuitIdentity& identity,const DirectoryQuery& q) {
    if(identity.agent==Uuid{} || q.id==Uuid{} || q.text.find('\0')!=std::string::npos)return {};
    switch(q.kind) {
    case DirectoryKind::people: case DirectoryKind::groups: case DirectoryKind::events: {
        Out o(31);o.identity(identity);o.uuid(q.id);o.text(q.text);o.u32(q.flags);o.u32(std::uint32_t(q.start));return std::move(o.packet);
    }
    case DirectoryKind::places: {
        Out o(33);o.identity(identity);o.uuid(q.id);o.text(q.text);o.u32(q.flags);o.u8(std::uint8_t(std::int8_t(q.category)));o.text("");o.u32(std::uint32_t(q.start));
        return std::move(o.packet);
    }
    case DirectoryKind::land: {
        Out o(48);o.identity(identity);o.uuid(q.id);o.u32(q.flags);o.u32(q.land_type);o.u32(std::uint32_t(q.price));o.u32(std::uint32_t(q.area));o.u32(std::uint32_t(q.start));
        return std::move(o.packet);
    }
    case DirectoryKind::classifieds: {
        Out o(39);o.identity(identity);o.uuid(q.id);o.text(q.text);o.u32(q.flags);o.u32(std::uint32_t(q.category));o.u32(std::uint32_t(q.start));return std::move(o.packet);
    }
    }
    return {};
}

std::optional<DirectoryReply> read_directory_reply(const Packet& p,const CircuitIdentity& identity) {
    if(p.message.frequency!=Frequency::low)return {};
    PacketReader r(p.payload);DirectoryReply reply;
    const auto agent=r.uuid();
    switch(p.message.number) {
    case 35: { // DirPlacesReply: its QueryData is a variable block
        reply.kind=DirectoryKind::places;
        for(unsigned i=0,n=r.u8();i<n;++i){const auto id=r.uuid();if(i==0)reply.query=id;}
        for(unsigned i=0,n=r.u8();i<n;++i) {
            DirectoryResult row;row.id=r.uuid();row.name=text_of(r.variable1());row.for_sale=r.u8();row.auction=r.u8();row.score=finite(r.f32());
            if(row.id!=Uuid{})reply.results.push_back(std::move(row));
        }
        reply.status=status_of(r);break;
    }
    case 36: { // DirPeopleReply
        reply.kind=DirectoryKind::people;reply.query=r.uuid();
        for(unsigned i=0,n=r.u8();i<n;++i) {
            DirectoryResult row;row.id=r.uuid();auto first=text_of(r.variable1());const auto last=text_of(r.variable1());r.variable1();r.u8();r.u32();
            if(!last.empty() && last!="Resident")first+=' '+last;
            row.name=std::move(first);
            if(row.id!=Uuid{})reply.results.push_back(std::move(row));
        }
        break;
    }
    case 37: { // DirEventsReply
        reply.kind=DirectoryKind::events;reply.query=r.uuid();
        for(unsigned i=0,n=r.u8();i<n;++i) {
            DirectoryResult row;const auto owner=r.uuid();row.name=text_of(r.variable1());row.event=r.u32();row.date=text_of(r.variable1());row.time=r.u32();row.flags=r.u32();
            if(owner!=Uuid{})reply.results.push_back(std::move(row));
        }
        reply.status=status_of(r);break;
    }
    case 38: { // DirGroupsReply
        reply.kind=DirectoryKind::groups;reply.query=r.uuid();
        for(unsigned i=0,n=r.u8();i<n;++i) {
            DirectoryResult row;row.id=r.uuid();row.name=text_of(r.variable1());row.members=std::int32_t(r.u32());row.score=finite(r.f32());
            if(row.id!=Uuid{})reply.results.push_back(std::move(row));
        }
        break;
    }
    case 41: { // DirClassifiedReply
        reply.kind=DirectoryKind::classifieds;reply.query=r.uuid();
        for(unsigned i=0,n=r.u8();i<n;++i) {
            DirectoryResult row;row.id=r.uuid();row.name=text_of(r.variable1());row.flags=r.u8();row.time=r.u32();r.u32();row.price=std::int32_t(r.u32());
            if(row.id!=Uuid{})reply.results.push_back(std::move(row));
        }
        reply.status=status_of(r);break;
    }
    case 50: { // DirLandReply
        reply.kind=DirectoryKind::land;reply.query=r.uuid();
        for(unsigned i=0,n=r.u8();i<n;++i) {
            DirectoryResult row;row.id=r.uuid();row.name=text_of(r.variable1());row.auction=r.u8();row.for_sale=r.u8();row.price=std::int32_t(r.u32());row.area=std::int32_t(r.u32());
            if(row.id!=Uuid{})reply.results.push_back(std::move(row));
        }
        break;
    }
    default: return {};
    }
    if(!r.done() || agent!=identity.agent || reply.query==Uuid{})return {};
    return reply;
}

std::optional<DirectoryReply> read_directory_reply_event(std::string_view name,const Value& body,const CircuitIdentity& identity) {
    DirectoryReply reply;
    if(name=="DirLandReply")reply.kind=DirectoryKind::land;
    else if(name=="DirPlacesReply")reply.kind=DirectoryKind::places;
    else if(name=="DirPeopleReply")reply.kind=DirectoryKind::people;
    else if(name=="DirGroupsReply")reply.kind=DirectoryKind::groups;
    else if(name=="DirEventsReply")reply.kind=DirectoryKind::events;
    else if(name=="DirClassifiedReply")reply.kind=DirectoryKind::classifieds;
    else return {};
    const auto* agent=first_row(body,"AgentData");const auto* query=first_row(body,"QueryData");
    if(!agent || !query || llsd_uuid(field(*agent,"AgentID"))!=identity.agent)return {};
    reply.query=llsd_uuid(field(*query,"QueryID"));if(reply.query==Uuid{})return {};
    if(const auto* list=rows(body,"QueryReplies"))for(const auto& item:*list) {
        if(reply.results.size()>=1024)break;
        DirectoryResult row;const auto get=[&](std::string_view key){return field(item,key);};
        switch(reply.kind) {
        case DirectoryKind::land:
            row.id=llsd_uuid(get("ParcelID"));row.name=llsd_string(get("Name"));row.auction=llsd_bool(get("Auction"));row.for_sale=llsd_bool(get("ForSale"));
            row.price=std::int32_t(llsd_number(get("SalePrice")));row.area=std::int32_t(llsd_number(get("ActualArea")));row.sku=llsd_string(get("ProductSKU"));break;
        case DirectoryKind::places:
            row.id=llsd_uuid(get("ParcelID"));row.name=llsd_string(get("Name"));row.for_sale=llsd_bool(get("ForSale"));row.auction=llsd_bool(get("Auction"));
            row.score=float(llsd_real(get("Dwell")));break;
        case DirectoryKind::people: {
            row.id=llsd_uuid(get("AgentID"));row.name=llsd_string(get("FirstName"));const auto last=llsd_string(get("LastName"));
            if(!last.empty() && last!="Resident")row.name+=' '+last;break;
        }
        case DirectoryKind::groups:
            row.id=llsd_uuid(get("GroupID"));row.name=llsd_string(get("GroupName"));row.members=std::int32_t(llsd_number(get("Members")));
            row.score=float(llsd_real(get("SearchOrder")));break;
        case DirectoryKind::events:
            if(llsd_uuid(get("OwnerID"))==Uuid{})continue;
            row.name=llsd_string(get("Name"));row.event=std::uint32_t(llsd_number(get("EventID")));row.date=llsd_string(get("Date"));
            row.time=std::uint32_t(llsd_number(get("UnixTime")));row.flags=std::uint32_t(llsd_number(get("EventFlags")));break;
        case DirectoryKind::classifieds:
            row.id=llsd_uuid(get("ClassifiedID"));row.name=llsd_string(get("Name"));row.flags=std::uint32_t(llsd_number(get("ClassifiedFlags")));
            row.time=std::uint32_t(llsd_number(get("CreationDate")));row.price=std::int32_t(llsd_number(get("PriceForListing")));break;
        }
        if(reply.kind!=DirectoryKind::events && row.id==Uuid{})continue;
        for(auto& c:row.name)if(static_cast<unsigned char>(c)<32 || c==127)c=' ';
        reply.results.push_back(std::move(row));
    }
    if(const auto* list=rows(body,"StatusData"))for(const auto& item:*list)reply.status|=std::uint32_t(llsd_number(field(item,"Status")));
    return reply;
}

Packet directory_detail_request(const CircuitIdentity& identity,const DirectoryDetailRequest& request) {
    switch(request.kind) {
    case DirectoryDetailRequest::Kind::event: {Out o(179);o.identity(identity);o.u32(request.event);return std::move(o.packet);}
    case DirectoryDetailRequest::Kind::classified: {Out o(43);o.identity(identity);o.uuid(request.id);return std::move(o.packet);}
    case DirectoryDetailRequest::Kind::parcel: break;
    }
    return parcel_info_request(identity,request.id);
}

std::optional<EventInfo> read_event_info(const Packet& p,const CircuitIdentity& identity) {
    if(p.message!=MessageId{Frequency::low,180})return {};
    PacketReader r(p.payload);const auto agent=r.uuid();EventInfo e;
    e.id=r.u32();e.creator=parse_uuid(text_of(r.variable1())).value_or(Uuid{});e.name=text_of(r.variable1());e.category=text_of(r.variable1());
    e.description=text_of(r.variable2(),true);e.date=text_of(r.variable1());e.date_utc=r.u32();e.duration=r.u32();e.cover=r.u32();e.amount=r.u32();
    e.sim=text_of(r.variable1());e.global=global_of(r);e.flags=r.u32();
    if(!r.done() || agent!=identity.agent || e.id==0)return {};
    return e;
}

std::optional<ClassifiedInfo> read_classified_info(const Packet& p,const CircuitIdentity& identity) {
    if(p.message!=MessageId{Frequency::low,44})return {};
    PacketReader r(p.payload);const auto agent=r.uuid();ClassifiedInfo c;
    c.id=r.uuid();c.creator=r.uuid();c.created=r.u32();c.expires=r.u32();c.category=r.u32();c.name=text_of(r.variable1());c.description=text_of(r.variable2(),true);
    c.parcel=r.uuid();c.estate=r.u32();c.snapshot=r.uuid();c.sim=text_of(r.variable1());c.global=global_of(r);c.parcel_name=text_of(r.variable1());
    c.flags=r.u8();c.price=std::int32_t(r.u32());
    if(!r.done() || agent!=identity.agent || c.id==Uuid{})return {};
    return c;
}

}
