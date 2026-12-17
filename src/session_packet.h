#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace prism::session {

enum class Frequency { high, medium, low };
struct MessageId {
    Frequency frequency;
    std::uint16_t number;
    bool operator==(const MessageId&) const = default;
};

struct Packet {
    std::uint32_t sequence = 0;
    bool reliable = false, resent = false;
    MessageId message{Frequency::high,0};
    std::vector<std::uint32_t> acknowledgements;
    std::vector<std::uint8_t> payload;
};

std::optional<Packet> decode_packet(std::span<const std::uint8_t> wire);
std::optional<std::vector<std::uint8_t>> encode_packet(const Packet& packet, bool zero_coded);

class ReliableWindow {
public:
    using Clock = std::chrono::steady_clock;
    bool track(std::uint32_t sequence, std::vector<std::uint8_t> wire, Clock::time_point now);
    void acknowledge(std::uint32_t sequence);
    bool first_receipt(std::uint32_t sequence);
    std::vector<std::vector<std::uint8_t>> due(Clock::time_point now);
    bool failed() const { return failed_; }
    std::size_t pending() const { return pending_.size(); }
    std::uint32_t oldest(std::uint32_t last_sent) const;
private:
    struct Entry { std::vector<std::uint8_t> wire; Clock::time_point retry; unsigned attempts = 0; };
    std::unordered_map<std::uint32_t,Entry> pending_;
    std::unordered_set<std::uint32_t> received_;
    std::deque<std::uint32_t> order_;
    bool failed_ = false;
};

}
