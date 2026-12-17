#pragma once
// LSL for the script editor: the language's words (from ui/lsl-keywords.txt, made by tools/lsl_keywords.py) and a
// line-by-line tokenizer that says which part of a line is a comment, string, number, keyword, type, constant, event or
// built-in function. Pure, so it can be tested; the editor turns the spans into styled text.
#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace prism::lsl {

enum class Kind : std::uint8_t { plain, comment, string, number, control, type, constant, event, function };
struct Word {
    Kind kind=Kind::plain;
    std::string detail; // function: "return(arguments)"; event: "(arguments)"; constant: "type = value"
    bool deprecated=false,god_mode=false;
};

class Keywords {
public:
    // The lsl-keywords.txt format: kind, name, flags, detail, tab separated; '#' starts a comment line.
    // Returns the number of words read.
    std::size_t parse(std::string_view text);
    const Word* find(std::string_view name) const;
    // Words starting with `prefix`, in name order, at most `limit`.
    std::vector<std::pair<std::string_view,const Word*>> complete(std::string_view prefix,std::size_t limit) const;
    std::size_t size() const {return words_.size();}
private:
    std::map<std::string,Word,std::less<>> words_;
};

// What carries from one line to the next: a block comment or a string left open.
struct LineState {
    bool comment=false,string=false;
    bool operator==(const LineState&) const = default;
};
struct Span {
    std::uint32_t begin=0,end=0; // byte offsets in the line
    Kind kind=Kind::plain;
    bool deprecated=false;
    bool operator==(const Span&) const = default;
};
// Spans covering the whole line, in order; `state` is updated to the state at the end of the line.
std::vector<Span> highlight(std::string_view line,LineState& state,const Keywords* words);
// The RCSS class for a kind, e.g. "lsl-function"; empty for plain text.
const char* kind_class(Kind);

}
