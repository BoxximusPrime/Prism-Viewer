#include "block_list.h"
#include "packet_reader.h"
#include <algorithm>
#include <charconv>

namespace prism::session {
namespace {
struct Writer {
    std::vector<std::uint8_t> bytes;
    void u8(std::uint8_t value) {bytes.push_back(value);}
    void u32(std::uint32_t value) {for(int i=0;i<4;++i)u8(std::uint8_t(value>>(i*8)));}
    void uuid(const Uuid& value) {bytes.insert(bytes.end(),value.begin(),value.end());}
    void identity(const CircuitIdentity& id) {uuid(id.agent);uuid(id.session);}
    bool text(std::string_view value) {
        if(value.size()>254 || value.find('\0')!=std::string_view::npos)return false;
        u8(std::uint8_t(value.size()+1));bytes.insert(bytes.end(),value.begin(),value.end());u8(0);return true;
    }
};
Packet make(MessageId id,Writer writer) {Packet result;result.message=id;result.reliable=true;result.payload=std::move(writer.bytes);return result;}
constexpr MessageId request_id{Frequency::low,262},update_entry_id{Frequency::low,263},remove_entry_id{Frequency::low,264},
    list_update_id{Frequency::low,318},use_cached_id{Frequency::low,319},send_xfer_packet_id{Frequency::high,18},abort_xfer_id{Frequency::low,157};
constexpr std::size_t file_limit=1u<<20;
}

std::optional<Packet> block_edit_packet(const CircuitIdentity& id,const BlockEdit& edit) {
    Writer w;w.identity(id);
    if(edit.kind==BlockEdit::Kind::request) {w.u32(0);return make(request_id,std::move(w));}
    w.uuid(edit.entry.id);if(!w.text(edit.entry.name))return std::nullopt;
    if(edit.kind==BlockEdit::Kind::remove)return make(remove_entry_id,std::move(w));
    w.u32(std::uint32_t(edit.entry.type));w.u32(edit.entry.flags);
    return make(update_entry_id,std::move(w));
}
std::optional<std::string> read_block_list_update(const Packet& p,const CircuitIdentity& id) {
    if(p.message!=list_update_id)return std::nullopt;
    PacketReader r(p.payload);const auto agent=r.uuid();const auto name=r.variable1();
    if(!r.done() || agent!=id.agent || name.empty() || name.back()!=0)return std::nullopt;
    std::string filename(reinterpret_cast<const char*>(name.data()),name.size()-1);
    // A bare file name in the simulator's cache directory.
    if(filename.empty() || filename.find_first_of("/\\:")!=std::string::npos || filename.find('\0')!=std::string::npos)return std::nullopt;
    return filename;
}
bool read_block_list_cached(const Packet& p,const CircuitIdentity& id) {
    if(p.message!=use_cached_id)return false;
    PacketReader r(p.payload);return r.uuid()==id.agent && r.done();
}
std::vector<BlockEntry> parse_block_list(std::string_view text) {
    std::vector<BlockEntry> result;
    while(!text.empty()) {
        const auto end=text.find('\n');auto line=text.substr(0,end);text=end==std::string_view::npos?std::string_view{}:text.substr(end+1);
        while(!line.empty() && (line.back()=='\r' || line.back()==' '))line.remove_suffix(1);
        BlockEntry entry;
        auto [after_type,type_error]=std::from_chars(line.data(),line.data()+line.size(),entry.type);
        if(type_error!=std::errc{} || after_type==line.data()+line.size() || *after_type!=' ')continue;
        line.remove_prefix(std::size_t(after_type-line.data())+1);
        const auto space=line.find(' ');if(space==std::string_view::npos)continue;
        const auto id=parse_uuid(line.substr(0,space));if(!id)continue;
        line.remove_prefix(space+1);
        const auto bar=line.rfind('|');if(bar==std::string_view::npos)continue;
        entry.id=*id;entry.name=std::string(line.substr(0,bar));
        const auto flags=line.substr(bar+1);
        if(!flags.empty())std::from_chars(flags.data(),flags.data()+flags.size(),entry.flags);
        if(entry.type<block_by_name || entry.type>block_group || (entry.type!=block_by_name && entry.id==Uuid{}) || (entry.type==block_by_name && entry.name.empty()))continue;
        result.push_back(std::move(entry));
    }
    return result;
}

Packet BlockListDownload::start(std::uint64_t id,std::string_view filename,Clock::time_point now) {
    id_=id;next_=0;size_=-1;data_.clear();heard_=now;
    return request_xfer(id,filename);
}
bool BlockListDownload::owns(const Packet& p) const {
    if(!id_ || (p.message!=send_xfer_packet_id && p.message!=abort_xfer_id) || p.payload.size()<8)return false;
    std::uint64_t id=0;for(int i=7;i>=0;--i)id=(id<<8)|p.payload[std::size_t(i)];
    return id==*id_;
}
std::vector<Packet> BlockListDownload::receive(const Packet& p,std::optional<std::optional<std::vector<BlockEntry>>>& done) {
    std::vector<Packet> out;
    if(!owns(p))return out;
    if(read_abort_xfer(p)) {id_.reset();done=std::optional<std::vector<BlockEntry>>{};return out;}
    const auto data=read_xfer_packet(p);if(!data)return out;
    heard_=Clock::now();
    // Only the packet expected next is taken; the one before it is confirmed again (our confirm was lost).
    if(data->number+1==next_){out.push_back(confirm_xfer_packet(data->id,data->number));return out;}
    if(data->number!=next_)return out;
    std::span<const std::uint8_t> bytes=data->data;
    if(data->number==0) {
        if(bytes.size()<4)return out;
        size_=std::int64_t(std::uint32_t(bytes[0])|(std::uint32_t(bytes[1])<<8)|(std::uint32_t(bytes[2])<<16)|(std::uint32_t(bytes[3])<<24));
        bytes=bytes.subspan(4);
    }
    out.push_back(confirm_xfer_packet(data->id,data->number));++next_;
    if(data_.size()+bytes.size()>file_limit || size_>std::int64_t(file_limit)) {
        out.push_back(abort_xfer(data->id,-1));id_.reset();done=std::optional<std::vector<BlockEntry>>{};return out;
    }
    data_.insert(data_.end(),bytes.begin(),bytes.end());
    if(data->last) {
        id_.reset();
        done=parse_block_list(std::string_view(reinterpret_cast<const char*>(data_.data()),data_.size()));
        data_.clear();
    }
    return out;
}
bool BlockListDownload::expired(Clock::time_point now) {
    if(!id_ || now-heard_<std::chrono::minutes(1))return false;
    id_.reset();return true;
}

}
