#pragma once
// <prism-code-editor>: a text editor for code, drawn as styled spans so LSL can be coloured from RCSS (classes from
// lsl::kind_class, e.g. .lsl-function). It keeps the text as lines, lays out only the lines in view, and does its own
// caret, selection, typing, clipboard and undo. It assumes a monospaced font (tabs advance to the next multiple of four
// columns). SetWrap breaks long lines at the view's width (at spaces where it can) instead of scrolling sideways; meant for
// plain text, as only the first row of a wrapped line carries the colouring state. Events it raises on itself: "change" when the text changes, "caret" when the caret moves, "save" on Ctrl+S
// and "find" on Ctrl+F.
#include "lsl_syntax.h"
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/EventListener.h>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace prism {

class UiCodeEditor final : public Rml::Element, public Rml::EventListener {
public:
    explicit UiCodeEditor(const Rml::String& tag);
    ~UiCodeEditor() override;
    struct Position {
        std::size_t line=0,column=0; // column: byte offset in the line
        auto operator<=>(const Position&) const = default;
    };
    // A compile error or warning: its line and column (0-based; the column a byte offset) and text.
    struct Marker {std::size_t line=0,column=0;std::string message;};
    static constexpr std::size_t text_limit=262144; // bytes; the reference viewer's limit for a script's source

    void SetText(std::string_view text);  // also clears undo and the selection, and marks the text saved
    std::string Text() const;
    void SetKeywords(std::shared_ptr<const lsl::Keywords> words);
    void SetReadOnly(bool read_only);
    void SetWrap(bool wrap);
    bool Wrap() const {return wrap_;}
    bool ReadOnly() const {return read_only_;}
    void SetMarkers(std::vector<Marker> markers);
    // Puts the caret at `position` (clamped to the text), selecting the word there if asked, and shows it.
    void GoTo(Position position,bool select_word=false);
    Position Caret() const {return caret_;}
    std::size_t LineCount() const {return lines_.size();}
    bool Modified() const {return revision_!=saved_revision_;}
    void MarkSaved() {saved_revision_=revision_;}
    // Each change to the text makes a new revision; a save marks the revision it sent.
    std::uint64_t Revision() const {return revision_;}
    void MarkSaved(std::uint64_t revision) {saved_revision_=revision;}
    bool Undo();
    bool Redo();
    // Finds `needle` after the caret (wrapping round), selects it and returns true.
    bool Find(std::string_view needle,bool match_case=false);

    void ProcessEvent(Rml::Event& event) override;
protected:
    void ProcessDefaultAction(Rml::Event& event) override;
    void OnUpdate() override;
    void OnResize() override;
private:
    struct Snapshot {std::vector<std::string> lines;Position caret,anchor;};
    bool Selecting() const {return anchor_!=caret_;}
    std::pair<Position,Position> Selection() const {return anchor_<caret_ ? std::pair{anchor_,caret_} : std::pair{caret_,anchor_};}
    std::string Selected() const;
    // Replaces the selection with `text` (which may hold newlines). `group` merges with the previous edit for undo.
    bool Insert(std::string_view text,bool group=false);
    bool Erase(Position from,Position to);
    void Remember(bool group);
    void Changed(std::size_t first_line);
    void MoveCaret(Position to,bool extend);
    Position Clamp(Position) const;
    Position Left(Position,bool word) const;
    Position Right(Position,bool word) const;
    std::size_t Column(const std::string& line,std::size_t byte) const;  // display column of a byte offset
    std::size_t ByteAt(const std::string& line,std::size_t column) const; // byte offset nearest a display column
    Position Hit(float x,float y) const;
    // Display rows: a line is one row, or with wrapping a few. Positions are in lines and bytes; rows are what is drawn.
    void EnsureLayout() const;
    std::size_t TotalRows() const;
    std::size_t RowOf(Position) const;
    std::pair<std::size_t,std::size_t> RowAt(std::size_t row) const;               // line, segment
    std::pair<std::size_t,std::size_t> Segment(std::size_t line,std::size_t seg) const; // byte range of a segment
    std::size_t SegCol(Position) const;  // display column within its row
    std::size_t CaretColumn() const {return SegCol(caret_);}
    void KeepCaretVisible();
    void Indent(bool outdent);
    void Refresh();
    void Measure();
    void RecomputeStates(std::size_t first_line);

    Rml::Element *gutter_=nullptr,*gutter_rows_=nullptr,*view_=nullptr,*sizer_=nullptr,*selection_layer_=nullptr,*lines_layer_=nullptr,*caret_element_=nullptr;
    std::vector<std::string> lines_{std::string()};
    std::vector<lsl::LineState> states_{lsl::LineState{}}; // state at the start of each line
    std::shared_ptr<const lsl::Keywords> words_;
    std::vector<Marker> markers_;
    Position caret_,anchor_;
    std::size_t wanted_column_=0; // kept across up and down moves through shorter lines
    std::vector<Snapshot> undo_,redo_;
    std::chrono::steady_clock::time_point last_edit_{};
    std::uint64_t revision_=0,saved_revision_=0;
    bool read_only_=false,dragging_=false,dirty_=true,focused_=false,wrap_=false;
    mutable bool layout_dirty_=true;
    mutable std::size_t wrap_cols_=SIZE_MAX;
    mutable std::vector<std::vector<std::size_t>> breaks_; // wrapping: where each of a line's rows starts (bytes)
    mutable std::vector<std::size_t> first_row_;           // wrapping: each line's first row, then the total
    float line_height_=16,char_width_=8;
    std::size_t widest_=0; // in display columns
    struct Row {Rml::Element* element=nullptr;std::size_t line=SIZE_MAX,seg=0;std::string text;lsl::LineState state;bool marked=false;};
    std::vector<Row> rows_;
    std::vector<Rml::Element*> gutter_pool_,selection_pool_;
    std::chrono::steady_clock::time_point blink_{};
};

}
