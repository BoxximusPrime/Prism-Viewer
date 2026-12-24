#include "ui_chat_selection.h"
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/FontEngineInterface.h>
#include <algorithm>
#include <cmath>

namespace prism {
namespace chat_selection {
namespace {
struct LineBox {
    Rml::ElementText* node=nullptr;
    std::size_t base=0;         // the node's offset in the bubble's text
    std::size_t begin=0,end=0;  // this line's bytes in the node's text
    Rml::Vector2f position;     // the baseline's start, as RmlUi keeps it
    float width=0;
    float ascent=0,descent=0;
};
bool continuation(char c) {return (static_cast<unsigned char>(c)&0xc0)==0x80;}

void collect(Rml::Element* element,std::vector<LineBox>& lines,std::size_t& base) {
    if(auto* node=dynamic_cast<Rml::ElementText*>(element)) {
        const Rml::String text=node->GetText();
        const auto& metrics=Rml::GetFontEngineInterface()->GetFontMetrics(node->GetFontFaceHandle());
        std::size_t cursor=0;
        for(const auto& line:node->GetLines()) {
            // Lines are pieces of the text in order; wrapping drops the break's own space or newline.
            auto at=text.find(line.text,cursor);
            if(at==Rml::String::npos)at=cursor;
            lines.push_back({node,base,at,at+line.text.size(),line.position,float(line.width),float(std::ceil(metrics.ascent)),float(std::ceil(metrics.descent))});
            cursor=at+line.text.size();
        }
        base+=text.size();
        return;
    }
    for(int i=0;i<element->GetNumChildren();++i)collect(element->GetChild(i),lines,base);
}
std::vector<LineBox> line_boxes(Rml::Element* bubble) {
    std::vector<LineBox> lines;std::size_t base=0;
    collect(bubble,lines,base);
    return lines;
}
float width_of(const LineBox& line,std::size_t to) {
    if(to<=line.begin)return 0.f;
    const Rml::String text=line.node->GetText();
    return float(Rml::ElementUtilities::GetStringWidth(line.node,Rml::StringView(text,line.begin,std::min(to,line.end)-line.begin)));
}
// The offset (in the node's text) nearest `x` within the line, on a character boundary.
std::size_t offset_at(const LineBox& line,float x) {
    if(x<=0)return line.begin;
    if(x>=line.width)return line.end;
    const Rml::String text=line.node->GetText();
    std::vector<std::size_t> bounds;
    for(auto i=line.begin;i<=line.end;++i)if(i==line.end || !continuation(text[i]))bounds.push_back(i);
    // The first boundary whose right edge is past x, then the nearer of it and the one before.
    std::size_t low=0,high=bounds.size()-1;
    while(low<high) {
        const auto mid=(low+high)/2;
        if(width_of(line,bounds[mid])<x)low=mid+1;else high=mid;
    }
    if(low>0 && x-width_of(line,bounds[low-1])<width_of(line,bounds[low])-x)--low;
    return bounds[low];
}
std::vector<Rml::Element*> bubbles(Rml::Element* history) {
    Rml::ElementList list;history->GetElementsByClassName(list,"dm-message");
    return {list.begin(),list.end()};
}
float distance(float value,float low,float high) {return value<low ? low-value : value>high ? value-high : 0.f;}
}

std::string plain_text(Rml::Element* bubble) {
    std::string out;
    const auto walk=[&](auto&& self,Rml::Element* element)->void {
        if(const auto* node=dynamic_cast<Rml::ElementText*>(element))out+=node->GetText();
        else for(int i=0;i<element->GetNumChildren();++i)self(self,element->GetChild(i));
    };
    walk(walk,bubble);
    return out;
}

std::optional<Point> hit(Rml::Element* history,float x,float y) {
    const Rml::Vector2f at{x,y};
    Rml::Element* best=nullptr;float best_distance=0;
    for(auto* bubble:bubbles(history)) {
        if(bubble->GetParentNode()->IsClassSet("dm-folded"))continue; // out of layout, far above the view
        const auto top=bubble->GetAbsoluteOffset(Rml::BoxArea::Border).y;
        const auto d=distance(at.y,top,top+bubble->GetBox().GetSize(Rml::BoxArea::Border).y);
        if(!best || d<best_distance){best=bubble;best_distance=d;}
    }
    if(!best)return {};
    Point point;point.message=best->GetAttribute<int>("data-msg",0);
    // Above the first bubble or below the last, the selection reaches that end.
    if(best_distance>0) {
        if(at.y<best->GetAbsoluteOffset(Rml::BoxArea::Border).y)return point;
        point.offset=plain_text(best).size();return point;
    }
    const auto lines=line_boxes(best);
    const LineBox* line=nullptr;float line_distance=0;
    for(const auto& candidate:lines) {
        const auto origin=candidate.node->GetAbsoluteOffset();
        const auto top=origin.y+candidate.position.y-candidate.ascent;
        const auto d=distance(at.y,top,top+candidate.ascent+candidate.descent);
        if(!line || d<line_distance){line=&candidate;line_distance=d;}
    }
    if(!line)return point;
    point.offset=line->base+offset_at(*line,at.x-(line->node->GetAbsoluteOffset().x+line->position.x));
    return point;
}

void paint(Rml::Element* history,const std::optional<Range>& range) {
    for(auto* bubble:bubbles(history)) {
        const int message=bubble->GetAttribute<int>("data-msg",0);
        std::size_t from=0,to=0;
        if(range && message>=range->first.message && message<=range->second.message) {
            from=message==range->first.message ? range->first.offset : 0;
            to=message==range->second.message ? range->second.offset : plain_text(bubble).size();
        }
        // What was drawn: the part and the bubble's width (a new width wraps the text differently).
        const auto key=std::to_string(from)+":"+std::to_string(to)+":"+std::to_string(int(bubble->GetBox().GetSize().x));
        if(bubble->GetAttribute<Rml::String>("data-sel","")==key)continue;
        bubble->SetAttribute("data-sel",key);
        for(int i=bubble->GetNumChildren()-1;i>=0;--i)
            if(bubble->GetChild(i)->IsClassSet("dm-selection"))bubble->RemoveChild(bubble->GetChild(i));
        if(to<=from)continue;
        const auto origin=bubble->GetAbsoluteOffset(Rml::BoxArea::Padding);
        for(const auto& line:line_boxes(bubble)) {
            const auto line_from=line.base+line.begin,line_to=line.base+line.end;
            if(to<=line_from || from>=line_to)continue;
            const auto a=std::max(from,line_from)-line.base,b=std::min(to,line_to)-line.base;
            const float x0=width_of(line,a),x1=width_of(line,b)+(to>line_to ? 4.f : 0.f); // a little past the end when it goes on
            const auto at=line.node->GetAbsoluteOffset();
            auto box=bubble->GetOwnerDocument()->CreateElement("div");
            box->SetClass("dm-selection",true);
            box->SetProperty("left",std::to_string(at.x+line.position.x+x0-origin.x)+"px");
            box->SetProperty("top",std::to_string(at.y+line.position.y-line.ascent-origin.y)+"px");
            box->SetProperty("width",std::to_string(std::max(1.f,x1-x0))+"px");
            box->SetProperty("height",std::to_string(line.ascent+line.descent)+"px");
            bubble->AppendChild(std::move(box));
        }
    }
}

std::string copy_text(Rml::Element* history,const Range& range,const std::string& incoming_name,const std::string& outgoing_name) {
    std::string out;
    const bool single=range.first.message==range.second.message;
    for(auto* bubble:bubbles(history)) {
        const int message=bubble->GetAttribute<int>("data-msg",0);
        if(message<range.first.message || message>range.second.message)continue;
        const auto text=plain_text(bubble);
        const auto from=std::min(message==range.first.message ? range.first.offset : 0,text.size());
        const auto to=std::min(message==range.second.message ? range.second.offset : text.size(),text.size());
        if(to<=from)continue;
        if(single){out=text.substr(from,to-from);break;}
        if(!out.empty())out+="\n";
        out+=bubble->GetAttribute<Rml::String>("data-name",bubble->IsClassSet("outgoing") ? outgoing_name : incoming_name)+": "+text.substr(from,to-from);
    }
    return out;
}

}

// ---- the DM windows' use of it

namespace {
std::optional<chat_selection::Range> ordered(const std::optional<chat_selection::Point>& anchor,const std::optional<chat_selection::Point>& caret) {
    if(!anchor || !caret || *anchor==*caret)return std::nullopt;
    return *anchor<*caret ? chat_selection::Range{*anchor,*caret} : chat_selection::Range{*caret,*anchor};
}
}

bool Ui::direct_selection_event(Rml::Event& event,ChatView& conversation,Rml::Element* history) {
    const auto type=event.GetType();
    const Rml::Vector2f at{event.GetParameter<float>("mouse_x",0),event.GetParameter<float>("mouse_y",0)};
    if(type=="mousedown") {
        if(event.GetParameter<int>("button",0)!=0)return true;
        // A press on the scrollbar is the scrollbar's.
        for(auto* target=event.GetTargetElement();target && target!=history;target=target->GetParentNode())
            if(target->GetTagName().starts_with("scrollbar") || target->GetTagName().starts_with("slider"))return true;
        // A selection in another conversation ends with this press.
        const auto drop=[&](ChatView& other) {if(&other!=&conversation && other.sel_anchor){other.sel_anchor=other.sel_caret=std::nullopt;paint_direct_selection(other);}};
        for(auto& [peer,other]:direct_messages_)drop(other);
        for(auto& [id,other]:group_chats_)drop(other);
        conversation.sel_anchor=conversation.sel_caret=chat_selection::hit(history,at.x,at.y);
        conversation.sel_dragging=true;conversation.sel_moved=false;
        paint_direct_selection(conversation);
        return true;
    }
    if(type=="dragstart" || type=="drag") {
        if(!conversation.sel_dragging)return true;
        conversation.sel_caret=chat_selection::hit(history,at.x,at.y);conversation.sel_moved=true;
        // Dragging past the top or bottom scrolls the history.
        const auto top=history->GetAbsoluteOffset(Rml::BoxArea::Border).y,bottom=top+history->GetBox().GetSize(Rml::BoxArea::Border).y;
        if(at.y<top)history->SetScrollTop(history->GetScrollTop()-std::min(24.f,(top-at.y)/2+2.f));
        else if(at.y>bottom)history->SetScrollTop(history->GetScrollTop()+std::min(24.f,(at.y-bottom)/2+2.f));
        paint_direct_selection(conversation);
        return true;
    }
    if(type=="dragend" || type=="mouseup") {conversation.sel_dragging=false;return true;}
    // A drag that ended over a link is not a click on it.
    if(type=="click" && conversation.sel_moved) {event.StopPropagation();conversation.sel_moved=false;return true;}
    return false;
}

void Ui::paint_direct_selection(ChatView& conversation) {
    if(!conversation.window)return;
    auto* history=conversation.window->GetElementById("dm-live-history"+conversation.window->GetId().substr(std::string_view("dm-live").size()));
    if(!history)return;
    chat_selection::paint(history,ordered(conversation.sel_anchor,conversation.sel_caret));
}

bool Ui::copy_direct_selection() {
    // Text selected in a field (the composer) is that field's to copy.
    if(auto* input=dynamic_cast<Rml::ElementFormControlInput*>(context_ ? context_->GetFocusElement() : nullptr)) {
        int start=0,end=0;input->GetSelection(&start,&end,nullptr);
        if(start!=end)return false;
    }
    for(auto& [peer,conversation]:direct_messages_) {
        const auto range=ordered(conversation.sel_anchor,conversation.sel_caret);
        if(!range || !conversation.window)continue;
        auto* history=conversation.window->GetElementById("dm-live-history"+conversation.window->GetId().substr(std::string_view("dm-live").size()));
        if(!history)continue;
        // Account names, as the grid knows them; the name on the conversation when it does not (yet).
        std::string theirs=conversation.name,mine="Me";
        if(session_) if(auto names=session_->avatar_names()) {
            if(const auto name=names->get(peer);name && !name->username.empty())theirs=name->username;
            if(const auto name=names->get(session_->hover_height().avatar);name && !name->username.empty())mine=name->username;
        }
        theirs=listed_name(peer,theirs);
        const auto text=chat_selection::copy_text(history,*range,theirs,mine);
        if(text.empty())continue;
        Rml::GetSystemInterface()->SetClipboardText(text);
        return true;
    }
    for(auto& [id,room]:group_chats_) {
        const auto range=ordered(room.sel_anchor,room.sel_caret);
        if(!range || !room.window)continue;
        const auto text=chat_selection::copy_text(room.history_element,*range,{},{}); // each bubble says who
        if(text.empty())continue;
        Rml::GetSystemInterface()->SetClipboardText(text);
        return true;
    }
    return false;
}

}
