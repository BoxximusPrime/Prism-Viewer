// Agent control's view of the interface (doc/mcp-server.md): the windows on screen and their elements, clicks and typing
// by element id or text, and local chat. An agent drives the person's own account, so whatever would act on the grid as
// them (pay, buy, give, delete, send, wear, edit what is in the world or in their inventory, answer offers) is refused
// here and left to the person.
#include "ui.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>

namespace prism {
namespace {
using json=nlohmann::json;
// Windows where every control acts on the grid or on what the person owns.
constexpr std::string_view refused_windows[]{
    "object-commerce","object-delete","friend-request-dialog","script-dialog","texture-upload","animation-upload","dm-live","dm-room","dm-preview","build",
    "object-contents","item-properties","notecard-editor","script-editor","wearable-editor","shape-editor","physics-editor","outfits",
    "collections-editor","profile-edit","landmark-create","worn-attachments","poses","ao","hover-height","notifications","login","restrictions"};
// Words in a control's id or text that act on the grid as the person, wherever the control is.
constexpr std::string_view refused_words[]{
    "pay","buy","purchase","delete","trash","remove","send","submit","accept","decline","give","offer","upload","wear","detach",
    "attach","take","rez","create","save","apply","friend","group","logout","mfa","terms","touch","sit","stand","empty","rename",
    "paste","cut","mute","block","unblock","report","eject","ban","return","deed","sell","invite","request","grant","replace"};
constexpr std::string_view rlv_refusal="refused: whether scripts may restrict them is the person's to say";
// One of those windows, or one of its numbered copies (dm-live-<id>).
bool refused_window(std::string_view id) {
    return std::ranges::any_of(refused_windows,[&](std::string_view window){return id.starts_with(window) && (id.size()==window.size() || id[window.size()]=='-');});
}
std::string lower(std::string text) {
    std::transform(text.begin(),text.end(),text.begin(),[](unsigned char c){return char(std::tolower(c));});
    return text;
}
// A word of `words` as a whole word of `text` (letters and digits make words; ids split on - and _).
bool has_word(const std::string& text,std::string_view word) {
    for(std::size_t at=text.find(word);at!=std::string::npos;at=text.find(word,at+1)) {
        const bool before=at==0 || !std::isalnum(static_cast<unsigned char>(text[at-1]));
        const bool after=at+word.size()==text.size() || !std::isalnum(static_cast<unsigned char>(text[at+word.size()]));
        if(before && after)return true;
    }
    return false;
}
// The setting that lets scripts restrict the person (rlv-enabled): theirs to say (doc/rlv.md). By id alone: a folder may read "#RLV".
bool rlv_control(const Rml::Element* target) {return has_word(lower(target->GetId()),"rlv");}
std::string element_text(const Rml::Element* element,std::size_t limit=80) {
    std::string out;
    const auto walk=[&](const auto& self,const Rml::Element* e) -> void {
        if(out.size()>=limit)return;
        if(const auto* text=rmlui_dynamic_cast<const Rml::ElementText*>(e)) {
            auto piece=Rml::StringUtilities::StripWhitespace(text->GetText());
            if(!piece.empty()) {if(!out.empty())out+=' ';out+=piece;}
            return;
        }
        for(int i=0;i<e->GetNumChildren();++i)self(self,e->GetChild(i));
    };
    walk(walk,element);
    if(out.size()>limit)out=out.substr(0,limit)+"...";
    return out;
}
bool interactive(const Rml::Element* e) {
    const auto& tag=e->GetTagName();
    return tag=="button" || tag=="input" || tag=="select" || tag=="textarea";
}
json rect(Rml::Element* e) { // RmlUi computes these lazily, so they are not const
    const auto at=e->GetAbsoluteOffset(Rml::BoxArea::Border);const auto size=e->GetBox().GetSize(Rml::BoxArea::Border);
    return json::array({int(at.x),int(at.y),int(size.x),int(size.y)});
}
// Why an agent may not use this control, or empty.
std::string refusal(const Rml::Element* target) {
    for(const auto* e=target;e;e=e->GetParentNode())
        if(refused_window(e->GetId()))
            return "refused: controls in "+e->GetId()+" act on the grid or on what the person owns; the person can use them";
    const auto id=lower(target->GetId()),text=lower(element_text(target));
    for(const auto word:refused_words)
        if(has_word(id,word) || has_word(text,word))
            return "refused: \""+std::string(word)+"\" acts on the grid as the person; the person can do it";
    if(rlv_control(target))return std::string(rlv_refusal);
    return {};
}
}

Rml::Element* Ui::agent_find(const std::string& id) const {
    for(int i=0;context_ && i<context_->GetNumDocuments();++i)
        if(auto* found=context_->GetDocument(i)->GetElementById(id))return found;
    return nullptr;
}

nlohmann::json Ui::agent_windows() const {
    json windows=json::array();
    for(int i=0;context_ && i<context_->GetNumDocuments();++i) {
        auto* document=context_->GetDocument(i);
        if(!document->IsVisible())continue;
        Rml::ElementList found;document->QuerySelectorAll(found,"prism-window");
        for(auto* window:found) {
            if(window->IsClassSet("hidden") || !window->IsVisible(true) || window->GetId().empty())continue;
            json entry{{"id",window->GetId()},{"rect",rect(window)}};
            if(const auto title=window->GetAttribute<Rml::String>("title","");!title.empty())entry["title"]=title;
            windows.push_back(std::move(entry));
        }
        for(const char* area:{"top-bar","window-tray","viewer-dock","location-bar","menu-self-popup","menu-me-popup","menu-world-popup","menu-build-popup","menu-dev-popup","menu-help-popup"})
            if(auto* element=document->GetElementById(area);element && element->IsVisible(true) && !element->IsClassSet("gone"))
                windows.push_back({{"id",area},{"rect",rect(element)}});
    }
    return windows;
}

nlohmann::json Ui::agent_elements(const std::string& window,std::size_t limit) const {
    auto* root=agent_find(window);
    if(!root)return nullptr;
    json elements=json::array();std::size_t skipped=0;
    const auto walk=[&](const auto& self,Rml::Element* e) -> void {
        if(!e->IsVisible(true) || e->IsClassSet("gone") || e->IsClassSet("hidden"))return;
        const bool control=interactive(e);
        const bool named=!e->GetId().empty() && e!=root;
        if(control || (named && !element_text(e,1).empty())) {
            if(elements.size()>=limit) {++skipped;}
            else {
                json entry{{"tag",e->GetTagName()},{"rect",rect(e)}};
                if(!e->GetId().empty())entry["id"]=e->GetId();
                if(auto text=element_text(e);!text.empty())entry["text"]=std::move(text);
                const auto type=e->GetAttribute<Rml::String>("type","");
                if(e->GetTagName()=="input" || e->GetTagName()=="select" || e->GetTagName()=="textarea") {
                    if(!type.empty())entry["type"]=type;
                    if(type=="checkbox" || type=="radio")entry["checked"]=e->HasAttribute("checked");
                    else if(type!="password")
                        if(const auto* form=rmlui_dynamic_cast<const Rml::ElementFormControl*>(e))entry["value"]=form->GetValue();
                }
                if(e->HasAttribute("disabled"))entry["disabled"]=true;
                if(e->IsClassSet("selected") || e->IsClassSet("open"))entry["selected"]=true;
                if(control && !refusal(e).empty())entry["refused"]=true;
                elements.push_back(std::move(entry));
            }
            if(control)return; // a button's own spans are its text
        }
        for(int i=0;i<e->GetNumChildren();++i)self(self,e->GetChild(i));
    };
    walk(walk,root);
    json out{{"window",window},{"elements",std::move(elements)}};
    if(skipped)out["more"]=skipped;
    return out;
}

std::string Ui::agent_click(const std::string& window,const std::string& id,const std::string& text) {
    Rml::Element* target=nullptr;
    if(!id.empty()) {
        target=agent_find(id);
        if(!target)return "No element "+id;
    } else {
        // The first visible control whose text is `text`, in `window` or in any window on screen.
        const auto wanted=lower(text);
        const auto search=[&](const auto& self,Rml::Element* e) -> Rml::Element* {
            if(!e->IsVisible(true) || e->IsClassSet("gone") || e->IsClassSet("hidden"))return nullptr;
            // Menu items carry their shortcut after their label ("World Map Ctrl+M"), so a label at the start matches too.
            if(interactive(e)) {const auto shown=lower(element_text(e,200));if(shown==wanted || shown.starts_with(wanted+" "))return e;}
            for(int i=0;i<e->GetNumChildren();++i)if(auto* found=self(self,e->GetChild(i)))return found;
            return nullptr;
        };
        if(!window.empty()) {if(auto* root=agent_find(window))target=search(search,root);}
        else for(int i=0;!target && context_ && i<context_->GetNumDocuments();++i)
            if(context_->GetDocument(i)->IsVisible())target=search(search,context_->GetDocument(i));
        if(!target)return "No visible control reads \""+text+"\""+(window.empty() ? std::string() : " in "+window);
    }
    if(auto why=refusal(target);!why.empty())return why;
    if(!target->IsVisible(true))return target->GetId()+" is not visible";
    if(target->HasAttribute("disabled"))return target->GetId()+" is disabled";
    target->Click();
    return {};
}

std::string Ui::agent_type(const std::string& id,const std::string& text,bool submit) {
    auto* target=agent_find(id);
    if(!target)return "No element "+id;
    auto* form=rmlui_dynamic_cast<Rml::ElementFormControl*>(target);
    if(!form)return id+" is not a field";
    if(target->GetAttribute<Rml::String>("type","")=="password")return "refused: passwords are the person's to type";
    for(const auto* e=target;e;e=e->GetParentNode())
        if(refused_window(e->GetId()))
            return "refused: fields in "+e->GetId()+" act on the grid or on what the person owns";
    if(rlv_control(target))return std::string(rlv_refusal);
    // What is typed into chat or a direct message goes out when submitted.
    if(submit && (id=="chat-input" || id.starts_with("dm-")))return "refused: submitting "+id+" sends it as the person";
    form->SetValue(text);
    if(submit) {
        target->Focus();
        Rml::Dictionary parameters;parameters["key_identifier"]=int(Rml::Input::KI_RETURN);
        target->DispatchEvent("keydown",parameters);
    }
    return {};
}

nlohmann::json Ui::agent_chat(std::uint64_t since,std::size_t limit) const {
    json lines=json::array();
    const auto now=std::chrono::steady_clock::now();
    std::size_t count=0;
    for(auto it=chat_history_.rbegin();it!=chat_history_.rend() && count<limit;++it,++count) {
        if(it->serial<=since)break;
        const auto& c=it->chat;
        json line{{"serial",it->serial},{"name",c.source_type==1 ? person_name(c.source,c.name) : readable(c.name)},{"message",c.source_type==1 ? c.message : readable(c.message)},
            {"seconds_ago",std::chrono::duration<double>(now-it->received).count()}};
        if(c.channel)line["channel"]=c.channel;
        if(c.source_type==0)line["source"]="system";else if(c.source_type==2)line["source"]="object";
        if(!it->translation.empty())line["translation"]=it->translation;
        lines.push_back(std::move(line));
    }
    std::reverse(lines.begin(),lines.end());
    return json{{"lines",std::move(lines)},{"last_serial",chat_serial_}};
}
}
