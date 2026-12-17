#include "session_packet.h"
#include <algorithm>

namespace prism::session {
namespace {
constexpr std::size_t header_size = 6, max_packet = 65535;

std::uint32_t big32(std::span<const std::uint8_t> data)
{
    return (std::uint32_t(data[0]) << 24) | (std::uint32_t(data[1]) << 16) |
           (std::uint32_t(data[2]) << 8) | data[3];
}

void append_big32(std::vector<std::uint8_t>& output, std::uint32_t value)
{
    output.push_back(std::uint8_t(value >> 24)); output.push_back(std::uint8_t(value >> 16));
    output.push_back(std::uint8_t(value >> 8)); output.push_back(std::uint8_t(value));
}
}

std::optional<Packet> decode_packet(std::span<const std::uint8_t> wire)
{
    if (wire.size() < header_size+1 || wire.size() > max_packet) return std::nullopt;
    Packet packet;
    packet.sequence = big32(wire.subspan(1,4));
    packet.reliable = (wire[0] & 0x40) != 0;
    packet.resent = (wire[0] & 0x20) != 0;
    std::size_t end = wire.size();
    if (wire[0] & 0x10) {
        const std::size_t count = wire.back();
        if (count*4+1 > end-(header_size+1)) return std::nullopt;
        end -= count*4+1;
        for (std::size_t i = 0; i < count; ++i) packet.acknowledgements.push_back(big32(wire.subspan(end+i*4,4)));
    }
    std::vector<std::uint8_t> bytes;
    bytes.reserve(end-header_size);
    if (wire[0] & 0x80) {
        for (std::size_t i = header_size; i < end;) {
            const auto byte = wire[i++];
            if (byte) { if (bytes.size() >= max_packet-header_size) return std::nullopt; bytes.push_back(byte); continue; }
            std::size_t count = 0;
            while (i < end && wire[i] == 0) {
                if (count > max_packet-256) return std::nullopt;
                count += 256; ++i;
            }
            if (i == end) return std::nullopt;
            count += wire[i++];
            if (count > max_packet-header_size-bytes.size()) return std::nullopt;
            bytes.insert(bytes.end(),count,0);
        }
    } else bytes.assign(wire.begin()+header_size,wire.begin()+end);
    if (bytes.empty()) return std::nullopt;
    std::size_t position = 1;
    if (bytes[0] != 0xff) packet.message = {Frequency::high,bytes[0]};
    else {
        if (bytes.size() < 2) return std::nullopt;
        if (bytes[1] != 0xff) { packet.message = {Frequency::medium,bytes[1]}; position = 2; }
        else {
            if (bytes.size() < 4) return std::nullopt;
            packet.message = {Frequency::low,std::uint16_t((unsigned(bytes[2]) << 8) | bytes[3])}; position = 4;
        }
    }
    if (wire[5] > bytes.size()-position) return std::nullopt;
    position += wire[5];
    packet.payload.assign(bytes.begin()+position,bytes.end());
    return packet;
}

std::optional<std::vector<std::uint8_t>> encode_packet(const Packet& packet, bool zero_coded)
{
    if (packet.acknowledgements.size() > 255 || packet.payload.size() > max_packet-header_size-4) return std::nullopt;
    std::vector<std::uint8_t> content;
    switch (packet.message.frequency) {
        case Frequency::high:
            if (packet.message.number >= 0xff) return std::nullopt;
            content.push_back(std::uint8_t(packet.message.number)); break;
        case Frequency::medium:
            if (packet.message.number >= 0xff) return std::nullopt;
            content.push_back(0xff); content.push_back(std::uint8_t(packet.message.number)); break;
        case Frequency::low:
            content.push_back(0xff); content.push_back(0xff);
            content.push_back(std::uint8_t(packet.message.number >> 8)); content.push_back(std::uint8_t(packet.message.number)); break;
    }
    content.insert(content.end(),packet.payload.begin(),packet.payload.end());
    std::vector<std::uint8_t> wire;
    wire.reserve(header_size+content.size()+packet.acknowledgements.size()*4+1);
    wire.push_back(std::uint8_t((zero_coded ? 0x80 : 0) | (packet.reliable ? 0x40 : 0) | (packet.resent ? 0x20 : 0) |
                                (!packet.acknowledgements.empty() ? 0x10 : 0)));
    append_big32(wire,packet.sequence);
    wire.push_back(0);
    for (std::size_t i = 0; i < content.size();) {
        if (!zero_coded || content[i]) wire.push_back(content[i++]);
        else {
            std::size_t count = 0;
            while (i < content.size() && content[i] == 0 && count < 255) { ++i; ++count; }
            wire.push_back(0); wire.push_back(std::uint8_t(count));
        }
        if (wire.size() > max_packet) return std::nullopt;
    }
    for (auto ack : packet.acknowledgements) append_big32(wire,ack);
    if (!packet.acknowledgements.empty()) wire.push_back(std::uint8_t(packet.acknowledgements.size()));
    if (wire.size() > max_packet) return std::nullopt;
    return wire;
}

bool ReliableWindow::track(std::uint32_t sequence, std::vector<std::uint8_t> wire, Clock::time_point now)
{
    if (failed_ || pending_.size() >= 128 || wire.size() < header_size+1 || wire.size() > max_packet || !(wire[0] & 0x40) ||
        big32(std::span(wire).subspan(1,4)) != sequence) return false;
    return pending_.emplace(sequence,Entry{std::move(wire),now+std::chrono::seconds(1),0}).second;
}

void ReliableWindow::acknowledge(std::uint32_t sequence) { pending_.erase(sequence); }
std::uint32_t ReliableWindow::oldest(std::uint32_t last_sent) const {
    auto result=last_sent;
    for(const auto& [sequence,entry]:pending_) if(last_sent-sequence>last_sent-result)result=sequence;
    return result;
}

bool ReliableWindow::first_receipt(std::uint32_t sequence)
{
    if (!received_.insert(sequence).second) return false;
    order_.push_back(sequence);
    if (order_.size() > 2048) { received_.erase(order_.front()); order_.pop_front(); }
    return true;
}

std::vector<std::vector<std::uint8_t>> ReliableWindow::due(Clock::time_point now)
{
    std::vector<std::vector<std::uint8_t>> result;
    for (auto& [sequence,entry] : pending_) {
        (void)sequence;
        if (now < entry.retry) continue;
        if (entry.attempts >= 4) { failed_ = true; continue; }
        ++entry.attempts;
        entry.retry = now+std::chrono::seconds(1 << entry.attempts);
        auto resent = entry.wire;
        resent[0] |= 0x20;
        result.push_back(std::move(resent));
    }
    return result;
}

}
