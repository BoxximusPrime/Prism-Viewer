#include "ui_script_editor.h"
#include "ui_code_editor.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlSelect.h>
#include <RmlUi/Core/StringUtilities.h>
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>

namespace prism {
namespace {
constexpr const char* buttons[]={"script-save","script-undo","script-redo","script-find-toggle","script-vscode","script-reset","script-find-next","script-find-close"};
constexpr const char* changes[]={"script-running","script-target"};
void set_text(Rml::Element* element,const std::string& text) {if(element)element->SetInnerRML(Rml::StringUtilities::EncodeRml(text));}
void set_enabled(Rml::Element* element,bool on) {if(!element)return;if(on)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");}
void set_checked(Rml::Element* element,bool on) {if(!element)return;if(on)element->SetAttribute("checked","");else element->RemoveAttribute("checked");}
}

std::shared_ptr<const lsl::Keywords> ScriptEditor::load_keywords(const std::filesystem::path& path) {
    std::ifstream file(path,std::ios::binary);
    if(!file)return nullptr;
    const std::string text{std::istreambuf_iterator<char>{file},{}};
    auto words=std::make_shared<lsl::Keywords>();
    if(text.size()>8*1024*1024 || !words->parse(text))return nullptr;
    return words;
}

Rml::Element* ScriptEditor::element(const char* id) const {return document_ ? document_->GetElementById(id) : nullptr;}

bool ScriptEditor::bind(Rml::ElementDocument* document) {
    document_=nullptr;window_=nullptr;code_=nullptr;
    auto* window=document ? dynamic_cast<UiWindow*>(document->GetElementById("script-editor")) : nullptr;
    auto* code=document ? dynamic_cast<UiCodeEditor*>(document->GetElementById("script-code")) : nullptr;
    if(!window || !code)return false;
    for(const auto* id:buttons)if(!document->GetElementById(id))return false;
    for(const auto* id:changes)if(!document->GetElementById(id))return false;
    for(const auto* id:{"script-find","script-find-text","script-find-case","script-errors","script-message","script-position"})
        if(!document->GetElementById(id))return false;
    document_=document;window_=window;code_=code;
    window_->AddEventListener("windowclose",this);
    for(const auto* id:buttons)element(id)->AddEventListener("click",this);
    for(const auto* id:changes)element(id)->AddEventListener("change",this);
    element("script-errors")->AddEventListener("click",this);
    for(const char* type:{"change","caret","save","find"})code_->AddEventListener(type,this);
    code_->SetKeywords(words_);
    // A document reloaded with a script open shows it again, from the start (unsaved text is lost with the old one).
    if(open_) {
        drop_external();
        window_->SetAttribute("title","Script: "+document_info_.name);
        code_->SetReadOnly(true);code_->SetText(loaded_ ? "The script must be opened again after the interface reloads." : "Loading...");
        loaded_=false;
    }
    enable();show_position();status(message_,tone_);
    window_->SetOpen(open_,false);
    return true;
}

void ScriptEditor::set_keywords(std::shared_ptr<const lsl::Keywords> words) {
    words_=std::move(words);
    if(code_)code_->SetKeywords(words_);
}

void ScriptEditor::open(ScriptDocument info) {
    // The same script opened again keeps its copy in VS Code.
    if(!open_ || info.object!=document_info_.object || info.item!=document_info_.item)drop_external();
    document_info_=std::move(info);open_=true;loaded_=false;saving_=false;running_known_=false;errors_.clear();
    if(!window_)return;
    window_->SetAttribute("title","Script: "+document_info_.name);
    code_->SetMarkers({});code_->SetReadOnly(true);code_->SetText("Loading...");
    element("script-errors")->SetInnerRML("");element("script-errors")->SetClass("gone",true);
    show_find(false);status("");enable();show_position();
    window_->SetOpen(true);
}

void ScriptEditor::close() {
    if(!open_)return;
    drop_external();
    open_=false;loaded_=false;saving_=false;
    if(code_){code_->SetMarkers({});code_->SetText("");}
    if(window_ && window_->IsOpen())window_->SetOpen(false);
}

bool ScriptEditor::modified() const {return open_ && loaded_ && code_ && code_->Modified();}
std::string ScriptEditor::text() const {return open_ && loaded_ && code_ ? code_->Text() : std::string();}

void ScriptEditor::drop_external() {
    if(auto closed=std::exchange(external_,{}).closed)closed();
}

void ScriptEditor::replace_text(const std::string& text) {
    if(!open_ || !loaded_ || !code_)return;
    const auto caret=code_->Caret();
    code_->SetText(text);code_->GoTo(caret);
    show_position();
}

void ScriptEditor::loaded(std::string text) {
    if(!open_ || !code_)return;
    code_->SetReadOnly(!document_info_.editable);
    code_->SetText(text);loaded_=true;
    status(document_info_.editable ? "" : "You can see this script but not change it.");
    enable();show_position();
    code_->GoTo({0,0});
}

void ScriptEditor::load_failed(const std::string& message) {
    if(!open_ || !code_)return;
    loaded_=false;
    code_->SetReadOnly(true);code_->SetText(message);
    status(message,-1);enable();
}

void ScriptEditor::running_state(const session::ScriptRunning& state) {
    running_known_=true;running_=state.running;
    set_checked(element("script-running"),state.running);
    // As the reference viewer reads it: a region with the Luau compiler says Luau, and LuauLanguage for Luau source.
    target_=state.luau ? (state.luau_language ? "luau" : "lsl-luau") : state.mono ? "mono" : "lsl2";
    if(auto* select=dynamic_cast<Rml::ElementFormControlSelect*>(element("script-target")))select->SetValue(target_);
    enable();
}

void ScriptEditor::saved(const session::ScriptSave& result) {
    saving_=false;
    if(!open_){return;}
    if(external_.saved){const auto running=element("script-running");external_.saved(result,running && running->HasAttribute("checked"));}
    if(!result.saved){status(result.failure.empty() ? std::string("The script was not saved.") : result.failure,-1);enable();return;}
    errors_.clear();
    std::vector<UiCodeEditor::Marker> markers;
    std::string rows;
    for(const auto& line:result.errors) {
        const auto parsed=session::parse_script_error(line);
        const auto index=errors_.size();
        errors_.push_back(parsed.value_or(session::ScriptError{SIZE_MAX,0,line}));
        if(parsed)markers.push_back({parsed->line,parsed->column,parsed->message});
        rows+="<div class=\"script-error\" data-error=\""+std::to_string(index)+"\">"+Rml::StringUtilities::EncodeRml(line)+"</div>";
    }
    code_->SetMarkers(std::move(markers));
    auto* list=element("script-errors");
    list->SetInnerRML(rows);list->SetClass("gone",rows.empty());
    if(result.compiled)status(result.errors.empty() ? "Saved and compiled." : "Saved and compiled, with warnings.",1);
    else {
        status("Saved, but the script did not compile.",-1);
        // As in the reference viewer, the first error is shown.
        const auto first=std::find_if(errors_.begin(),errors_.end(),[](const session::ScriptError& e){return e.line!=SIZE_MAX;});
        if(first!=errors_.end())code_->GoTo({first->line,first->column});
    }
    enable();
}

void ScriptEditor::status(const std::string& text,int tone) {
    message_=text;tone_=tone;
    auto* message=element("script-message");if(!message)return;
    set_text(message,text);message->SetClass("script-good",tone>0);message->SetClass("script-bad",tone<0);
}

void ScriptEditor::enable() {
    if(!document_)return;
    const bool editable=open_ && loaded_ && document_info_.editable;
    set_enabled(element("script-save"),editable && !saving_ && bool(handlers_.save));
    set_enabled(element("script-undo"),editable);set_enabled(element("script-redo"),editable);
    const bool in_object=document_info_.in_object;
    set_enabled(element("script-running"),in_object && editable && running_known_ && !saving_ && bool(handlers_.set_running));
    set_enabled(element("script-target"),editable && !saving_);
    set_enabled(element("script-reset"),in_object && editable && bool(handlers_.reset));
    set_enabled(element("script-find-toggle"),open_ && loaded_);
    set_enabled(element("script-vscode"),editable && bool(external_handler_));
}

void ScriptEditor::show_position() {
    if(!code_)return;
    const auto caret=code_->Caret();
    std::string text=open_ && loaded_ ? "Line "+std::to_string(caret.line+1)+", column "+std::to_string(caret.column+1) : std::string();
    if(modified())text="Modified   "+text;
    set_text(element("script-position"),text);
}

void ScriptEditor::show_find(bool on) {
    auto* bar=element("script-find");if(!bar)return;
    bar->SetClass("gone",!on);
    if(on){if(auto* field=element("script-find-text"))field->Focus();}
    else if(code_ && open_)code_->Focus();
}

void ScriptEditor::find_next() {
    auto* field=dynamic_cast<Rml::ElementFormControlInput*>(element("script-find-text"));
    if(!field || !code_ || !loaded_)return;
    const auto needle=field->GetValue();
    if(needle.empty())return;
    const bool match_case=element("script-find-case")->HasAttribute("checked");
    if(code_->Find(needle,match_case))status("");else status("\""+needle+"\" was not found.",-1);
    show_position();
}

void ScriptEditor::save() {
    if(!open_ || !loaded_ || !document_info_.editable || saving_ || !handlers_.save)return;
    saving_=true;status("Saving...");enable();
    const auto revision=code_->Revision();
    auto text=code_->Text();
    if(external_.sending)external_.sending(text);
    handlers_.save(document_info_,text,element("script-running")->HasAttribute("checked"),target_);
    // What was sent is what a later "saved" describes; typing during the save leaves the text modified.
    code_->MarkSaved(revision);show_position();
}

void ScriptEditor::request_close() {
    if(!modified() || !confirm_){close();return;}
    // The window closed itself; it stays up until the question is answered.
    window_->SetOpen(true,false);
    confirm_("Close "+document_info_.name+" without saving your changes?",[this]{close();});
}

bool ScriptEditor::key(unsigned message,std::uintptr_t key) {
    if(!document_ || !open_ || (message!=WM_KEYDOWN && message!=WM_KEYUP))return false;
    auto* focus=document_->GetContext() ? document_->GetContext()->GetFocusElement() : nullptr;
    if(!focus)return false;
    if(focus==element("script-find-text") && (key==std::uintptr_t(VK_RETURN) || key==std::uintptr_t(VK_ESCAPE))) {
        if(message==WM_KEYDOWN){if(key==std::uintptr_t(VK_RETURN))find_next();else show_find(false);}
        return true;
    }
    // Escape in the code leaves it, as it leaves a text field.
    if(focus==code_ && key==std::uintptr_t(VK_ESCAPE)) {
        if(message==WM_KEYDOWN)document_->Focus();
        return true;
    }
    return false;
}

void ScriptEditor::ProcessEvent(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    if(current==window_){if(type=="windowclose")request_close();return;}
    if(current==code_) {
        if(type=="save")save();
        else if(type=="find")show_find(true);
        else show_position();
        return;
    }
    if(id=="script-errors" && type=="click") {
        for(auto* at=event.GetTargetElement();at && at!=current;at=at->GetParentNode()) {
            const auto index=at->GetAttribute<int>("data-error",-1);
            if(index<0 || std::size_t(index)>=errors_.size())continue;
            const auto& error=errors_[std::size_t(index)];
            if(error.line!=SIZE_MAX)code_->GoTo({error.line,error.column},true);
            break;
        }
        return;
    }
    if(type=="change") {
        if(id=="script-running") {
            const bool on=current->HasAttribute("checked");
            if(open_ && running_known_ && on!=running_ && handlers_.set_running){running_=on;handlers_.set_running(document_info_,on);}
        } else if(id=="script-target") {
            if(auto* select=dynamic_cast<Rml::ElementFormControlSelect*>(current)) {
                const auto value=select->GetValue();
                target_=value=="lsl2" || value=="lsl-luau" || value=="luau" ? value : std::string("mono");
            }
        }
        return;
    }
    if(type!="click" || current->HasAttribute("disabled"))return;
    if(id=="script-save")save();
    else if(id=="script-undo"){code_->Undo();code_->Focus();}
    else if(id=="script-redo"){code_->Redo();code_->Focus();}
    else if(id=="script-find-toggle")show_find(element("script-find")->IsClassSet("gone"));
    else if(id=="script-find-next")find_next();
    else if(id=="script-find-close")show_find(false);
    else if(id=="script-vscode" && external_handler_ && loaded_)external_handler_(document_info_,code_->Text(),target_=="luau");
    else if(id=="script-reset" && handlers_.reset){handlers_.reset(document_info_);status("Reset sent.");}
}

}
