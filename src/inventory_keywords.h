#pragma once
// Inventory keywords: words a user lists (comma separated) so that item names holding them are drawn in a colour and, for the
// item list, put first in their folder; and folder names holding them are drawn on a coloured box. Matching ignores case.
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace prism::inventory_keywords {

// "Legacy, demo ,," -> {"legacy","demo"}: trimmed, lower case, no empties, each at most 64 bytes, at most 64 of them.
std::vector<std::string> parse(std::string_view setting);
// Whether `name` holds any of the keywords.
bool matches(std::string_view name,const std::vector<std::string>& keywords);
// The parts of `name` that hold a keyword, as (byte offset, byte length), in order, overlapping ones merged.
std::vector<std::pair<std::size_t,std::size_t>> ranges(std::string_view name,const std::vector<std::string>& keywords);
// "#rrggbb" to its three bytes; false for anything else.
bool parse_color(std::string_view text,unsigned char (&rgb)[3]);
// Black or white, whichever reads on that colour.
const char* contrasting_text(const unsigned char (&rgb)[3]);
// Folders whose contents are not promoted (the system Objects and Clothing folders, by preferred type).
inline bool promotes_in_folder(std::int64_t preferred_type) {return preferred_type!=6 && preferred_type!=5;}

}
