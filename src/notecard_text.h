#pragma once
// The notecard asset format ("Linden text version 2"): a block of embedded inventory items, then the text. The window
// edits the text only; the embedded items' block is kept as it came and written back unchanged, so saving a notecard
// that holds items does not lose them (the text keeps the characters that stand for them).
#include <optional>
#include <string>
#include <string_view>

namespace prism::notecard {

inline constexpr std::size_t max_text=65536; // bytes of text a notecard may hold

struct Notecard {
    std::string text;
    std::string embedded; // the "LLEmbeddedItems" block as stored; empty when the notecard had none
    unsigned items=0;     // how many items the block lists
};

// Reads an asset: "Linden text version 1" or "2", or plain text (the oldest notecards). None when the header is right
// but the rest cannot be read.
std::optional<Notecard> parse(std::string_view asset);
// The asset for a notecard: version 2, with the embedded block it was read with (an empty one when there is none).
std::string serialize(const Notecard&);

}
