#pragma once
// The block list: what the reference viewer calls the mute list. The simulator only stores it for the account; every
// effect of a block (dropped chat, messages, offers and calls) is the viewer's to apply.
//
// MuteListRequest (Low 262) asks for it with the CRC of the copy the viewer holds. The simulator answers UseCachedMuteList
// (Low 319) when that CRC matches, else MuteListUpdate (Low 318) naming a file the viewer fetches by Xfer. Prism holds no
// copy and sends CRC 0, the CRC of an empty list: UseCachedMuteList then means the list is empty. An entry is added or
// changed with UpdateMuteListEntry (Low 263) and removed with RemoveMuteListEntry (Low 264).
#include "session_messages.h"
#include "task_inventory.h"
#include <chrono>
#include <string_view>

namespace prism::session {

// type: 0 by name (a null id), 1 a person, 2 an object, 3 a group. flags are exceptions: a set bit leaves that part
// unblocked (1 text chat, 2 voice, 4 particles); 8 blocks object sounds as well. A person blocked from the viewer has 0.
struct BlockEntry { Uuid id{}; std::string name; std::int32_t type=1; std::uint32_t flags=0; };
inline constexpr std::int32_t block_by_name=0,block_agent=1,block_object=2,block_group=3;
inline constexpr std::uint32_t block_allow_text=1,block_allow_voice=2;
// The same entry: by id, or by name for an entry blocked by name.
inline bool same_block(const BlockEntry& a,const BlockEntry& b) { return a.id==b.id && (a.id!=Uuid{} || a.name==b.name); }
struct BlockEdit { enum class Kind { request, add, remove } kind=Kind::request; BlockEntry entry; };

std::optional<Packet> block_edit_packet(const CircuitIdentity&,const BlockEdit&);
// MuteListUpdate's file name, when it is for this agent.
std::optional<std::string> read_block_list_update(const Packet&,const CircuitIdentity&);
bool read_block_list_cached(const Packet&,const CircuitIdentity&);
// The list file: one "type id name|flags" line per entry.
std::vector<BlockEntry> parse_block_list(std::string_view);

// The Xfer that brings the list file.
class BlockListDownload {
public:
    using Clock=std::chrono::steady_clock;
    Packet start(std::uint64_t id,std::string_view filename,Clock::time_point now);
    // Whether this is a SendXferPacket or AbortXfer of this download.
    bool owns(const Packet&) const;
    // Such a packet: the packets to send back. `done` is set once the download ends, holding the list, or nothing when the
    // transfer failed.
    std::vector<Packet> receive(const Packet&,std::optional<std::optional<std::vector<BlockEntry>>>& done);
    // True once, when a started download has heard nothing for a minute.
    bool expired(Clock::time_point now);
private:
    std::optional<std::uint64_t> id_;
    std::uint32_t next_=0;
    std::int64_t size_=-1;
    std::vector<std::uint8_t> data_;
    Clock::time_point heard_{};
};

}
