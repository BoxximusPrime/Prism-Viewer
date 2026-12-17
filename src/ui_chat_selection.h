#pragma once
// Text selection across the chat bubbles of a DM history (RmlUi selects text only in input boxes). A selection runs from one
// point to another, each a message and a byte offset into that bubble's text; it is drawn as translucent boxes inside the
// bubbles, and copied as the bubbles' text, a "Name: text" line to a message when it spans more than one.
// Bubbles are the .dm-message elements of the history, each with a data-msg index.
#include <optional>
#include <string>
#include <utility>

namespace Rml { class Element; }

namespace prism::chat_selection {

struct Point {
    int message=-1;
    std::size_t offset=0;
    auto operator<=>(const Point&) const = default;
};
using Range=std::pair<Point,Point>; // ordered: first <= second

// What a bubble shows, as one string.
std::string plain_text(Rml::Element* bubble);
// The point under (or nearest to) a mouse position in window pixels; none when the history has no bubbles.
std::optional<Point> hit(Rml::Element* history,float x,float y);
// Draws the selection over the history's bubbles (none clears it). Cheap to repeat: a bubble is redrawn only when its part changed.
void paint(Rml::Element* history,const std::optional<Range>&);
// The clipboard text for a range: just the text inside one bubble, else a "Name: text" line per message.
std::string copy_text(Rml::Element* history,const Range&,const std::string& incoming_name,const std::string& outgoing_name);

}
