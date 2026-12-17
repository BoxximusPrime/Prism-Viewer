#include "ui_code_editor.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/StringUtilities.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cmath>

namespace prism {
namespace {
constexpr std::size_t tab_size=4;
constexpr auto blink_period=std::chrono::milliseconds(1060);
constexpr std::size_t undo_limit=300;

Rml::Element* child(Rml::Element* parent,const char* tag,const char* classes) {
    return parent->AppendChild(Rml::Factory::InstanceElement(parent,tag,tag,{{"class",Rml::Variant(classes)}}));
}
std::string pixels(float value) {return std::to_string(int(std::lround(value)))+"px";}
bool word_char(char c) {return std::isalnum(static_cast<unsigned char>(c)) || c=='_';}
bool continuation(char c) {return (static_cast<unsigned char>(c)&0xc0)==0x80;}
// A no-break space: RmlUi drops text nodes that are only whitespace (white-space: pre or not), so an indent followed by a
// coloured word would vanish and the row would no longer match the caret's columns. Spaces and tabs are drawn as this
// instead; in a monospaced font it is as wide as a space.
constexpr std::string_view shown_space="\xC2\xA0";
// One display row's RML: the line's spans with tabs laid out to their columns.
std::string row_rml(const std::string& line,lsl::LineState& state,const lsl::Keywords* words) {
    std::string rml;std::size_t column=0;
    for(const auto& span:lsl::highlight(line,state,words)) {
        std::string text;
        for(std::size_t i=span.begin;i<span.end;++i) {
            const char c=line[i];
            if(c=='\t'){const auto next=(column/tab_size+1)*tab_size;for(auto n=column;n<next;++n)text+=shown_space;column=next;continue;}
            if(c==' '){text+=shown_space;++column;continue;}
            text.push_back(c);
            if(!continuation(c))++column;
        }
        const char* kind=lsl::kind_class(span.kind);
        const auto encoded=Rml::StringUtilities::EncodeRml(text);
        if(*kind || span.deprecated) {
            rml+="<span class=\"";rml+=kind;
            if(span.deprecated)rml+=" lsl-deprecated";
            rml+="\">"+encoded+"</span>";
        } else rml+=encoded;
    }
    return rml.empty() ? std::string(" ") : rml;
}
// Where a line's display rows start when it is wrapped to `cols` columns: after the last space that fits, else at the character
// that does not.
std::vector<std::size_t> wrap_line(const std::string& line,std::size_t cols) {
    std::vector<std::size_t> starts{0};
    if(cols==SIZE_MAX)return starts;
    std::size_t start=0;
    for(bool broke=true;broke;) {
        broke=false;
        std::size_t column=0,i=start,after_space=SIZE_MAX;
        while(i<line.size()) {
            std::size_t next=i+1;while(next<line.size() && continuation(line[next]))++next;
            const std::size_t width=line[i]=='\t' ? (column/tab_size+1)*tab_size-column : 1;
            if(column+width>cols && i>start) {
                start=after_space!=SIZE_MAX ? after_space : i;
                starts.push_back(start);broke=true;break;
            }
            column+=width;
            if(line[i]==' ')after_space=next;
            i=next;
        }
    }
    return starts;
}
}

UiCodeEditor::UiCodeEditor(const Rml::String& tag) : Element(tag) {
    gutter_=child(this,"div","code-gutter");
    gutter_rows_=child(gutter_,"div","code-gutter-rows");
    view_=child(this,"div","code-view");
    sizer_=child(view_,"div","code-sizer");
    lines_layer_=child(view_,"div","code-lines");
    selection_layer_=child(lines_layer_,"div","code-selection-layer");
    caret_element_=child(lines_layer_,"div","code-caret");
    view_->AddEventListener(Rml::EventId::Scroll,this);
}

UiCodeEditor::~UiCodeEditor() {
    if(view_)view_->RemoveEventListener(Rml::EventId::Scroll,this);
}

void UiCodeEditor::SetText(std::string_view text) {
    lines_.clear();
    std::string line;
    for(const char c:text) {
        if(c=='\r')continue;
        if(c=='\n'){lines_.push_back(std::move(line));line.clear();continue;}
        line.push_back(c);
    }
    lines_.push_back(std::move(line));
    caret_=anchor_={};wanted_column_=0;undo_.clear();redo_.clear();markers_.clear();
    RecomputeStates(0);
    widest_=0;for(const auto& l:lines_)widest_=std::max(widest_,Column(l,l.size()));
    ++revision_;saved_revision_=revision_;dirty_=true;layout_dirty_=true;
    if(view_){view_->SetScrollTop(0);view_->SetScrollLeft(0);}
}

std::string UiCodeEditor::Text() const {
    std::string out;
    for(std::size_t i=0;i<lines_.size();++i){if(i)out.push_back('\n');out+=lines_[i];}
    return out;
}

void UiCodeEditor::SetKeywords(std::shared_ptr<const lsl::Keywords> words) {
    words_=std::move(words);
    for(auto& row:rows_)row.line=SIZE_MAX;
    dirty_=true;
}
void UiCodeEditor::SetWrap(bool wrap) {
    if(wrap_==wrap)return;
    wrap_=wrap;layout_dirty_=true;dirty_=true;
    SetClass("code-wrap",wrap);
    if(view_){view_->SetScrollLeft(0);}
    KeepCaretVisible();
}
void UiCodeEditor::EnsureLayout() const {
    if(!wrap_)return;
    // The columns that fit the view; before it has a size, no wrapping.
    const float width=view_ ? view_->GetClientWidth()-6.f : 0.f;
    const std::size_t cols=width>char_width_*8 ? std::size_t(width/std::max(1.f,char_width_)) : SIZE_MAX;
    if(!layout_dirty_ && cols==wrap_cols_ && first_row_.size()==lines_.size()+1)return;
    wrap_cols_=cols;layout_dirty_=false;
    breaks_.resize(lines_.size());first_row_.assign(lines_.size()+1,0);
    for(std::size_t i=0;i<lines_.size();++i) {
        breaks_[i]=wrap_line(lines_[i],cols);
        first_row_[i+1]=first_row_[i]+breaks_[i].size();
    }
}
std::size_t UiCodeEditor::TotalRows() const {EnsureLayout();return wrap_ ? first_row_.back() : lines_.size();}
std::size_t UiCodeEditor::RowOf(Position p) const {
    EnsureLayout();
    if(!wrap_)return p.line;
    const auto& starts=breaks_[p.line];
    return first_row_[p.line]+std::size_t(std::upper_bound(starts.begin(),starts.end(),p.column)-starts.begin())-1;
}
std::pair<std::size_t,std::size_t> UiCodeEditor::RowAt(std::size_t row) const {
    EnsureLayout();
    if(!wrap_)return {std::min(row,lines_.size()-1),0};
    const auto line=std::size_t(std::upper_bound(first_row_.begin(),first_row_.end()-1,row)-first_row_.begin())-1;
    return {line,std::min(row-first_row_[line],breaks_[line].size()-1)};
}
std::pair<std::size_t,std::size_t> UiCodeEditor::Segment(std::size_t line,std::size_t seg) const {
    EnsureLayout();
    if(!wrap_)return {0,lines_[line].size()};
    const auto& starts=breaks_[line];
    return {starts[seg],seg+1<starts.size() ? starts[seg+1] : lines_[line].size()};
}
std::size_t UiCodeEditor::SegCol(Position p) const {
    EnsureLayout();
    if(!wrap_)return Column(lines_[p.line],p.column);
    const auto& starts=breaks_[p.line];
    const auto begin=starts[RowOf(p)-first_row_[p.line]];
    return Column(lines_[p.line].substr(begin),p.column-begin);
}

void UiCodeEditor::SetReadOnly(bool read_only) {read_only_=read_only;SetClass("code-read-only",read_only);dirty_=true;}
void UiCodeEditor::SetMarkers(std::vector<Marker> markers) {
    markers_=std::move(markers);
    for(auto& row:rows_)row.line=SIZE_MAX;
    dirty_=true;
}

void UiCodeEditor::GoTo(Position position,bool select_word) {
    position.line=std::min(position.line,lines_.size()-1);
    const auto& line=lines_[position.line];
    MoveCaret(Clamp(position),false);
    if(select_word) {
        auto begin=caret_.column,end=caret_.column;
        while(begin>0 && word_char(line[begin-1]))--begin;
        while(end<line.size() && word_char(line[end]))++end;
        anchor_={caret_.line,begin};caret_={caret_.line,end};
    }
    wanted_column_=CaretColumn();
    Focus();KeepCaretVisible();dirty_=true;
}

UiCodeEditor::Position UiCodeEditor::Clamp(Position p) const {
    p.line=std::min(p.line,lines_.size()-1);
    const auto& line=lines_[p.line];
    p.column=std::min(p.column,line.size());
    while(p.column>0 && p.column<line.size() && continuation(line[p.column]))--p.column;
    return p;
}

std::size_t UiCodeEditor::Column(const std::string& line,std::size_t byte) const {
    std::size_t column=0;
    for(std::size_t i=0;i<byte && i<line.size();++i) {
        if(line[i]=='\t')column=(column/tab_size+1)*tab_size;
        else if(!continuation(line[i]))++column;
    }
    return column;
}

std::size_t UiCodeEditor::ByteAt(const std::string& line,std::size_t column) const {
    std::size_t at=0,current=0;
    while(at<line.size()) {
        std::size_t next=current;
        if(line[at]=='\t')next=(current/tab_size+1)*tab_size;else next=current+1;
        // Nearer the left or the right edge of this character.
        if(column<next) return column-current<=(next-current)/2 ? at : [&]{auto end=at+1;while(end<line.size() && continuation(line[end]))++end;return end;}();
        current=next;++at;
        while(at<line.size() && continuation(line[at]))++at;
    }
    return line.size();
}

std::string UiCodeEditor::Selected() const {
    const auto [from,to]=Selection();
    if(from.line==to.line)return lines_[from.line].substr(from.column,to.column-from.column);
    std::string out=lines_[from.line].substr(from.column);
    for(auto line=from.line+1;line<to.line;++line){out.push_back('\n');out+=lines_[line];}
    out.push_back('\n');out+=lines_[to.line].substr(0,to.column);
    return out;
}

void UiCodeEditor::Remember(bool group) {
    const auto now=std::chrono::steady_clock::now();
    if(!(group && !undo_.empty() && now-last_edit_<std::chrono::seconds(1)))undo_.push_back({lines_,caret_,anchor_});
    if(undo_.size()>undo_limit)undo_.erase(undo_.begin());
    redo_.clear();last_edit_=now;
}

void UiCodeEditor::Changed(std::size_t first_line) {
    ++revision_;
    RecomputeStates(first_line);
    widest_=0;for(const auto& line:lines_)widest_=std::max(widest_,Column(line,line.size()));
    // Markers belong to the text that was compiled; they stay until the next compile.
    dirty_=true;layout_dirty_=true;
    DispatchEvent("change",Rml::Dictionary());
}

void UiCodeEditor::RecomputeStates(std::size_t first_line) {
    states_.resize(lines_.size());
    if(states_.empty())return;
    if(first_line==0)states_[0]={};
    for(auto i=std::min(first_line,lines_.size()-1);i+1<lines_.size();++i) {
        auto state=states_[i];
        lsl::highlight(lines_[i],state,nullptr);
        states_[i+1]=state;
    }
}

bool UiCodeEditor::Erase(Position from,Position to) {
    from=Clamp(from);to=Clamp(to);
    if(to<from)std::swap(from,to);
    if(from==to)return false;
    auto& first=lines_[from.line];
    const std::string tail=lines_[to.line].substr(to.column);
    first.erase(from.column);first+=tail;
    lines_.erase(lines_.begin()+std::ptrdiff_t(from.line+1),lines_.begin()+std::ptrdiff_t(to.line+1));
    caret_=anchor_=from;
    return true;
}

bool UiCodeEditor::Insert(std::string_view text,bool group) {
    if(read_only_)return false;
    std::string clean;clean.reserve(text.size());
    for(const char c:text)if(c!='\r')clean.push_back(c);
    std::size_t size=lines_.size()-1;for(const auto& line:lines_)size+=line.size();
    const auto selected=Selecting() ? Selected().size() : 0;
    if(size-selected+clean.size()>text_limit)return false;
    if(clean.empty() && !Selecting())return false;
    Remember(group && !Selecting());
    const auto first_line=Selection().first.line;
    if(Selecting()){const auto [from,to]=Selection();Erase(from,to);}
    auto& line=lines_[caret_.line];
    const std::string tail=line.substr(caret_.column);
    line.erase(caret_.column);
    std::size_t at=0;auto position=caret_;
    while(true) {
        const auto newline=clean.find('\n',at);
        lines_[position.line]+=clean.substr(at,newline==std::string::npos ? std::string::npos : newline-at);
        if(newline==std::string::npos)break;
        lines_.insert(lines_.begin()+std::ptrdiff_t(position.line+1),std::string());
        ++position.line;at=newline+1;
    }
    position.column=lines_[position.line].size();
    lines_[position.line]+=tail;
    caret_=anchor_=position;
    wanted_column_=CaretColumn();
    Changed(first_line);
    KeepCaretVisible();
    return true;
}

bool UiCodeEditor::Undo() {
    if(undo_.empty())return false;
    redo_.push_back({lines_,caret_,anchor_});
    auto snapshot=std::move(undo_.back());undo_.pop_back();
    lines_=std::move(snapshot.lines);caret_=snapshot.caret;anchor_=snapshot.anchor;
    last_edit_={};Changed(0);KeepCaretVisible();
    return true;
}
bool UiCodeEditor::Redo() {
    if(redo_.empty())return false;
    undo_.push_back({lines_,caret_,anchor_});
    auto snapshot=std::move(redo_.back());redo_.pop_back();
    lines_=std::move(snapshot.lines);caret_=snapshot.caret;anchor_=snapshot.anchor;
    last_edit_={};Changed(0);KeepCaretVisible();
    return true;
}

bool UiCodeEditor::Find(std::string_view needle,bool match_case) {
    if(needle.empty() || needle.find('\n')!=std::string_view::npos)return false;
    const auto lower=[&](std::string text){if(!match_case)for(auto& c:text)c=char(std::tolower(static_cast<unsigned char>(c)));return text;};
    const auto wanted=lower(std::string(needle));
    const auto start=Selection().second;
    for(std::size_t step=0;step<=lines_.size();++step) {
        const auto index=(start.line+step)%lines_.size();
        const auto text=lower(lines_[index]);
        const auto from=step==0 ? start.column : 0;
        auto found=text.find(wanted,from);
        // The wrap returns to the start line, but only before the caret.
        if(step==lines_.size() && found!=std::string::npos && found>=start.column)found=std::string::npos;
        if(found!=std::string::npos) {
            anchor_={index,found};caret_={index,found+wanted.size()};
            wanted_column_=CaretColumn();
            KeepCaretVisible();dirty_=true;DispatchEvent("caret",Rml::Dictionary());
            return true;
        }
    }
    return false;
}

void UiCodeEditor::MoveCaret(Position to,bool extend) {
    caret_=Clamp(to);
    if(!extend)anchor_=caret_;
    blink_=std::chrono::steady_clock::now();
    KeepCaretVisible();dirty_=true;
    DispatchEvent("caret",Rml::Dictionary());
}

UiCodeEditor::Position UiCodeEditor::Left(Position p,bool word) const {
    if(p.column==0)return p.line ? Position{p.line-1,lines_[p.line-1].size()} : p;
    const auto& line=lines_[p.line];
    if(!word){--p.column;while(p.column>0 && continuation(line[p.column]))--p.column;return p;}
    while(p.column>0 && std::isspace(static_cast<unsigned char>(line[p.column-1])))--p.column;
    if(p.column>0 && word_char(line[p.column-1]))while(p.column>0 && word_char(line[p.column-1]))--p.column;
    else if(p.column>0)--p.column;
    return p;
}
UiCodeEditor::Position UiCodeEditor::Right(Position p,bool word) const {
    const auto& line=lines_[p.line];
    if(p.column>=line.size())return p.line+1<lines_.size() ? Position{p.line+1,0} : p;
    if(!word){++p.column;while(p.column<line.size() && continuation(line[p.column]))++p.column;return p;}
    if(word_char(line[p.column]))while(p.column<line.size() && word_char(line[p.column]))++p.column;
    else ++p.column;
    while(p.column<line.size() && std::isspace(static_cast<unsigned char>(line[p.column])))++p.column;
    return p;
}

UiCodeEditor::Position UiCodeEditor::Hit(float x,float y) const {
    const auto origin=lines_layer_->GetAbsoluteOffset(Rml::BoxArea::Content);
    const float row=std::floor((y-origin.y)/std::max(1.f,line_height_));
    const auto at_row=RowAt(row<0 ? 0 : std::min(TotalRows()-1,std::size_t(row)));
    const auto range=Segment(at_row.first,at_row.second);
    const auto& line=lines_[at_row.first];
    const float column=std::max(0.f,(x-origin.x)/std::max(1.f,char_width_));
    // ByteAt rounds to the nearer side of a character.
    auto at=range.first+ByteAt(line.substr(range.first,range.second-range.first),std::size_t(column)+((column-std::floor(column))>=.5f ? 1 : 0));
    // Past the end of a row that goes on, the caret stays on it.
    if(range.second<line.size() && at>=range.second){at=range.second;do --at;while(at>range.first && continuation(line[at]));}
    return {at_row.first,at};
}

void UiCodeEditor::KeepCaretVisible() {
    if(!view_)return;
    const float top=float(RowOf(caret_))*line_height_,bottom=top+line_height_;
    const float scroll=view_->GetScrollTop(),height=view_->GetClientHeight();
    if(height>0) {
        if(top<scroll)view_->SetScrollTop(top);
        else if(bottom>scroll+height)view_->SetScrollTop(bottom-height);
    }
    if(wrap_) {
        if(view_->GetScrollLeft()!=0)view_->SetScrollLeft(0);
    } else {
        const float x=float(Column(lines_[caret_.line],caret_.column))*char_width_;
        const float left=view_->GetScrollLeft(),width=view_->GetClientWidth();
        if(width>0) {
            if(x<left+char_width_)view_->SetScrollLeft(std::max(0.f,x-4*char_width_));
            else if(x>left+width-4*char_width_)view_->SetScrollLeft(x-width+8*char_width_);
        }
    }
    dirty_=true;
}

void UiCodeEditor::Indent(bool outdent) {
    if(read_only_)return;
    auto [from,to]=Selection();
    auto last=to.line;
    if(to.column==0 && to.line>from.line)--last;
    Remember(false);
    for(auto line=from.line;line<=last;++line) {
        auto& text=lines_[line];
        std::size_t delta=0;
        if(outdent) {
            if(!text.empty() && text[0]=='\t')delta=1;
            else while(delta<tab_size && delta<text.size() && text[delta]==' ')++delta;
            text.erase(0,delta);
        } else {text.insert(0,std::string(tab_size,' '));delta=tab_size;}
        const auto shift=[&](Position& p){
            if(p.line!=line)return;
            p.column=outdent ? (p.column>=delta ? p.column-delta : 0) : p.column+delta;
        };
        shift(caret_);shift(anchor_);
    }
    Changed(from.line);
}

void UiCodeEditor::ProcessEvent(Rml::Event& event) {
    if(event==Rml::EventId::Scroll)dirty_=true;
}

void UiCodeEditor::ProcessDefaultAction(Rml::Event& event) {
    Element::ProcessDefaultAction(event);
    if(event==Rml::EventId::Focus){focused_=true;blink_=std::chrono::steady_clock::now();dirty_=true;return;}
    if(event==Rml::EventId::Blur){focused_=false;dragging_=false;dirty_=true;return;}
    if(event==Rml::EventId::Mousedown) {
        if(event.GetParameter<int>("button",0)!=0)return;
        // A press on the view's scrollbars is theirs.
        for(auto* at=event.GetTargetElement();at && at!=this;at=at->GetParentNode())
            if(at->GetTagName().starts_with("scrollbar") || at->GetTagName().starts_with("slider"))return;
        Focus();
        const auto p=Hit(event.GetParameter<float>("mouse_x",0),event.GetParameter<float>("mouse_y",0));
        MoveCaret(p,event.GetParameter<int>("shift_key",0)!=0);
        wanted_column_=CaretColumn();
        dragging_=true;
        return;
    }
    if(event==Rml::EventId::Drag || event==Rml::EventId::Dragstart) {
        if(!dragging_)return;
        MoveCaret(Hit(event.GetParameter<float>("mouse_x",0),event.GetParameter<float>("mouse_y",0)),true);
        wanted_column_=CaretColumn();
        return;
    }
    if(event==Rml::EventId::Dragend || event==Rml::EventId::Mouseup){dragging_=false;return;}
    if(event==Rml::EventId::Dblclick) {
        GoTo(caret_,true);return;
    }
    if(event==Rml::EventId::Textinput) {
        const auto text=event.GetParameter<Rml::String>("text","");
        if(text.empty() || std::any_of(text.begin(),text.end(),[](char c){return static_cast<unsigned char>(c)<32 || c==127;}))return;
        // A closing brace on an otherwise blank line steps back one indent.
        if(text=="}" && !Selecting()) {
            auto& line=lines_[caret_.line];
            const bool blank=std::all_of(line.begin(),line.begin()+std::ptrdiff_t(caret_.column),[](char c){return c==' ';});
            if(blank && caret_.column>=tab_size) {
                Remember(false);line.erase(caret_.column-tab_size,tab_size);caret_.column-=tab_size;anchor_=caret_;
            }
        }
        Insert(text,text!=" ");
        event.StopPropagation();
        return;
    }
    if(event!=Rml::EventId::Keydown)return;
    const int key=event.GetParameter<int>("key_identifier",0);
    const bool ctrl=event.GetParameter<int>("ctrl_key",0)!=0,shift=event.GetParameter<int>("shift_key",0)!=0;
    const auto page=std::size_t(std::max(1.f,std::floor(view_->GetClientHeight()/std::max(1.f,line_height_))-1.f));
    const auto vertical=[&](std::ptrdiff_t rows) {
        const auto target=std::clamp<std::ptrdiff_t>(std::ptrdiff_t(RowOf(caret_))+rows,0,std::ptrdiff_t(TotalRows())-1);
        const auto at_row=RowAt(std::size_t(target));
        const auto range=Segment(at_row.first,at_row.second);
        const auto& line=lines_[at_row.first];
        const auto keep=wanted_column_;
        auto at=range.first+ByteAt(line.substr(range.first,range.second-range.first),keep);
        if(range.second<line.size() && at>=range.second){at=range.second;do --at;while(at>range.first && continuation(line[at]));}
        MoveCaret({at_row.first,at},shift);
        wanted_column_=keep;
    };
    const auto horizontal=[&](Position p){MoveCaret(p,shift);wanted_column_=CaretColumn();};
    bool handled=true;
    switch(key) {
    case Rml::Input::KI_LEFT:
        if(Selecting() && !shift)horizontal(Selection().first);else horizontal(Left(caret_,ctrl));
        break;
    case Rml::Input::KI_RIGHT:
        if(Selecting() && !shift)horizontal(Selection().second);else horizontal(Right(caret_,ctrl));
        break;
    case Rml::Input::KI_UP: vertical(-1);break;
    case Rml::Input::KI_DOWN: vertical(1);break;
    case Rml::Input::KI_PRIOR: vertical(-std::ptrdiff_t(page));break;
    case Rml::Input::KI_NEXT: vertical(std::ptrdiff_t(page));break;
    case Rml::Input::KI_HOME: {
        if(ctrl){horizontal({0,0});break;}
        // Home goes to the first non-blank character, then to the very start.
        const auto& line=lines_[caret_.line];
        std::size_t first=0;while(first<line.size() && (line[first]==' ' || line[first]=='\t'))++first;
        horizontal({caret_.line,caret_.column==first ? 0 : first});
        break;
    }
    case Rml::Input::KI_END:
        if(ctrl)horizontal({lines_.size()-1,lines_.back().size()});else horizontal({caret_.line,lines_[caret_.line].size()});
        break;
    case Rml::Input::KI_BACK:
        if(read_only_)break;
        if(Selecting())Insert("");
        else if(caret_!=Position{}) {
            const auto from=Left(caret_,ctrl);
            Remember(!ctrl);const auto first=from.line;Erase(from,caret_);
            wanted_column_=CaretColumn();Changed(first);
        }
        break;
    case Rml::Input::KI_DELETE:
        if(read_only_)break;
        if(Selecting())Insert("");
        else {
            const auto to=Right(caret_,ctrl);
            if(to!=caret_){Remember(!ctrl);const auto first=caret_.line;Erase(caret_,to);Changed(first);}
        }
        break;
    case Rml::Input::KI_RETURN: {
        if(read_only_)break;
        // The new line keeps this one's indent, one more after an opening brace.
        const auto& line=lines_[Selection().first.line];
        std::size_t indent=0;while(indent<line.size() && (line[indent]==' ' || line[indent]=='\t'))++indent;
        std::string text="\n"+line.substr(0,indent);
        std::size_t before=Selection().first.column;
        while(before>0 && line[before-1]==' ')--before;
        const bool opened=before>0 && line[before-1]=='{';
        if(opened)text+=std::string(tab_size,' ');
        const bool closing=!Selecting() && caret_.column<line.size() && line[caret_.column]=='}';
        if(opened && closing) {
            const auto closer="\n"+line.substr(0,indent);
            Insert(text+closer);
            MoveCaret({caret_.line-1,lines_[caret_.line-1].size()},false);
            wanted_column_=CaretColumn();
        } else Insert(text);
        break;
    }
    case Rml::Input::KI_TAB:
        if(read_only_)break;
        if(shift || (Selecting() && Selection().first.line!=Selection().second.line))Indent(shift);
        else Insert(std::string(tab_size-Column(lines_[caret_.line],caret_.column)%tab_size,' '));
        break;
    case Rml::Input::KI_A: if(ctrl){anchor_={0,0};caret_={lines_.size()-1,lines_.back().size()};dirty_=true;}else handled=false;break;
    case Rml::Input::KI_C: if(ctrl){if(Selecting())Rml::GetSystemInterface()->SetClipboardText(Selected());}else handled=false;break;
    case Rml::Input::KI_X:
        if(ctrl){if(Selecting() && !read_only_){Rml::GetSystemInterface()->SetClipboardText(Selected());Insert("");}}else handled=false;
        break;
    case Rml::Input::KI_V:
        if(ctrl) {Rml::String text;Rml::GetSystemInterface()->GetClipboardText(text);if(!text.empty())Insert(text);}
        else handled=false;
        break;
    case Rml::Input::KI_Z: if(ctrl){if(shift)Redo();else Undo();}else handled=false;break;
    case Rml::Input::KI_Y: if(ctrl)Redo();else handled=false;break;
    case Rml::Input::KI_S: if(ctrl)DispatchEvent("save",Rml::Dictionary());else handled=false;break;
    case Rml::Input::KI_F: if(ctrl)DispatchEvent("find",Rml::Dictionary());else handled=false;break;
    default: handled=false;
    }
    // Keys the editor uses go no further (Tab would move focus, arrows would move it between controls).
    if(handled)event.StopPropagation();
}

void UiCodeEditor::OnResize() {
    Element::OnResize();
    dirty_=true;
}

void UiCodeEditor::OnUpdate() {
    Element::OnUpdate();
    const bool visible=focused_ && ((std::chrono::steady_clock::now()-blink_)%blink_period)<blink_period/2;
    if(caret_element_ && caret_element_->IsClassSet("code-caret-on")!=visible)caret_element_->SetClass("code-caret-on",visible);
    if(dirty_)Refresh();
}

void UiCodeEditor::Measure() {
    const float height=lines_layer_->GetLineHeight();
    if(height>0)line_height_=height;
    const int width=Rml::ElementUtilities::GetStringWidth(lines_layer_,"0000000000");
    if(width>0)char_width_=float(width)/10.f;
}

void UiCodeEditor::Refresh() {
    dirty_=false;
    if(!view_)return;
    Measure();
    const std::size_t total=TotalRows();
    const float scroll=view_->GetScrollTop(),height=std::max(view_->GetClientHeight(),line_height_);
    const auto first=std::size_t(std::max(0.f,std::floor(scroll/line_height_)-2));
    const auto last=std::min(total,first+std::size_t(std::ceil(height/line_height_))+5);
    sizer_->SetProperty("height",pixels(float(total)*line_height_+line_height_));
    sizer_->SetProperty("width",wrap_ ? std::string("1px") : pixels(float(widest_+4)*char_width_));
    const auto marked=[&](std::size_t line){return std::any_of(markers_.begin(),markers_.end(),[&](const Marker& m){return m.line==line;});};
    // Rows: one element per display row in view, reused as the view scrolls.
    const auto count=last>first ? last-first : 0;
    while(rows_.size()<count) {
        auto element=Rml::Factory::InstanceElement(lines_layer_,"div","div",{{"class",Rml::Variant("code-line")}});
        rows_.push_back({lines_layer_->InsertBefore(std::move(element),caret_element_)});
    }
    for(std::size_t k=0;k<rows_.size();++k) {
        auto& row=rows_[k];
        if(k>=count){row.element->SetProperty("display","none");row.line=SIZE_MAX;continue;}
        const auto vrow=first+k;
        const auto at_row=RowAt(vrow);
        const auto line=at_row.first,seg=at_row.second;
        const auto range=Segment(line,seg);
        row.element->SetProperty("display","block");
        row.element->SetProperty("top",pixels(float(vrow)*line_height_));
        const bool error=marked(line);
        const auto text=lines_[line].substr(range.first,range.second-range.first);
        if(row.line!=line || row.seg!=seg || row.text!=text || row.state!=states_[line] || row.marked!=error) {
            auto state=seg==0 ? states_[line] : lsl::LineState{};
            row.element->SetInnerRML(row_rml(text,state,words_.get()));
            row.element->SetClass("code-error",error);
            row.line=line;row.seg=seg;row.text=text;row.state=states_[line];row.marked=error;
        }
    }
    // Line numbers, beside the view and scrolled with it; a wrapped line's later rows have none.
    gutter_rows_->SetProperty("top",pixels(-scroll));
    while(gutter_pool_.size()<count)gutter_pool_.push_back(child(gutter_rows_,"div","code-number"));
    for(std::size_t k=0;k<gutter_pool_.size();++k) {
        auto* number=gutter_pool_[k];
        if(k>=count){number->SetProperty("display","none");continue;}
        const auto vrow=first+k;
        const auto at_row=RowAt(vrow);
        const auto line=at_row.first;
        if(at_row.second>0){number->SetProperty("display","none");continue;}
        number->SetProperty("display","block");
        number->SetProperty("top",pixels(float(vrow)*line_height_));
        number->SetInnerRML(std::to_string(line+1));
        const auto marker=std::find_if(markers_.begin(),markers_.end(),[&](const Marker& m){return m.line==line;});
        number->SetClass("code-marker",marker!=markers_.end());
        if(marker!=markers_.end())number->SetAttribute("title",marker->message);else number->RemoveAttribute("title");
        number->SetClass("code-current",line==caret_.line);
    }
    // Selection, and the caret's row when nothing is selected.
    std::vector<std::array<float,4>> rects;
    if(Selecting()) {
        const auto [from,to]=Selection();
        for(auto vrow=first;vrow<last;++vrow) {
            const auto at_row=RowAt(vrow);
            const auto line=at_row.first;
            if(line<from.line || line>to.line)continue;
            const auto range=Segment(line,at_row.second);
            const auto text=lines_[line].substr(range.first,range.second-range.first);
            const Position lo=std::max(from,Position{line,range.first}),hi=std::min(to,Position{line,range.second});
            // The line break after the row's last character, when the selection goes on past it.
            const bool newline=range.second==lines_[line].size() && to.line>line;
            if(!(lo<hi) && !newline)continue;
            const float left=float(Column(text,lo.column>range.first ? lo.column-range.first : 0))*char_width_;
            const float right=float(Column(text,hi.column>range.first ? hi.column-range.first : 0)+(newline ? 1 : 0))*char_width_;
            if(right>left)rects.push_back({left,float(vrow)*line_height_,right-left,line_height_});
        }
    }
    const auto caret_row=RowOf(caret_);
    while(selection_pool_.size()<std::max<std::size_t>(rects.size(),1))selection_pool_.push_back(child(selection_layer_,"div","code-selection"));
    for(std::size_t k=0;k<selection_pool_.size();++k) {
        auto* rect=selection_pool_[k];
        if(rects.empty() && k==0) {
            // The caret's row, lightly marked.
            rect->SetClass("code-selection",false);rect->SetClass("code-current-line",true);
            rect->SetProperty("display","block");rect->SetProperty("left","0px");rect->SetProperty("top",pixels(float(caret_row)*line_height_));
            rect->SetProperty("width",wrap_ ? pixels(view_->GetClientWidth()) : pixels(float(widest_+4)*char_width_));rect->SetProperty("height",pixels(line_height_));
            continue;
        }
        if(k>=rects.size()){rect->SetProperty("display","none");continue;}
        rect->SetClass("code-selection",true);rect->SetClass("code-current-line",false);
        rect->SetProperty("display","block");
        rect->SetProperty("left",pixels(rects[k][0]));rect->SetProperty("top",pixels(rects[k][1]));
        rect->SetProperty("width",pixels(rects[k][2]));rect->SetProperty("height",pixels(rects[k][3]));
    }
    caret_element_->SetProperty("left",pixels(float(SegCol(caret_))*char_width_));
    caret_element_->SetProperty("top",pixels(float(caret_row)*line_height_));
    caret_element_->SetProperty("height",pixels(line_height_));
}

}
