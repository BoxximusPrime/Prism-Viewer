#include "ui_notecard_editor.h"
#include "notecard_text.h"
#include "ui_code_editor.h"
#include "ui_elements.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/StringUtilities.h>
#include <windows.h>

namespace prism {
namespace {
constexpr const char* buttons[]={"notecard-save","notecard-undo","notecard-redo","notecard-find-toggle","notecard-find-next","notecard-find-close"};
void set_text(Rml::Element* element,const std::string& text) {if(element)element->SetInnerRML(Rml::StringUtilities::EncodeRml(text));}
void set_enabled(Rml::Element* element,bool on) {if(!element)return;if(on)element->RemoveAttribute("disabled");else element->SetAttribute("disabled","");}
}

Rml::Element* NotecardEditor::element(const char* id) const {return document_ ? document_->GetElementById(id) : nullptr;}

bool NotecardEditor::bind(Rml::ElementDocument* document) {
    document_=nullptr;window_=nullptr;code_=nullptr;
    auto* window=document ? dynamic_cast<UiWindow*>(document->GetElementById("notecard-editor")) : nullptr;
    auto* code=document ? dynamic_cast<UiCodeEditor*>(document->GetElementById("notecard-code")) : nullptr;
    if(!window || !code)return false;
    for(const auto* id:buttons)if(!document->GetElementById(id))return false;
    for(const auto* id:{"notecard-find","notecard-find-text","notecard-find-case","notecard-message","notecard-position","notecard-items","notecard-wrap"})
        if(!document->GetElementById(id))return false;
    document_=document;window_=window;code_=code;
    window_->AddEventListener("windowclose",this);
    for(const auto* id:buttons)element(id)->AddEventListener("click",this);
    for(const char* type:{"change","caret","save","find"})code_->AddEventListener(type,this);
    element("notecard-wrap")->AddEventListener("change",this);
    if(wrap_)element("notecard-wrap")->SetAttribute("checked","");else element("notecard-wrap")->RemoveAttribute("checked");
    code_->SetWrap(wrap_);
    // A document reloaded with a notecard open shows it again, from the start (unsaved text is lost with the old one).
    if(open_) {
        window_->SetAttribute("title","Notecard: "+info_.name);
        code_->SetReadOnly(true);code_->SetText(loaded_ ? "The notecard must be opened again after the interface reloads." : "Loading...");
        loaded_=false;
    }
    enable();show_position();status(message_,tone_);
    window_->SetOpen(open_,false);
    return true;
}

void NotecardEditor::open(NotecardDocument info) {
    info_=std::move(info);open_=true;loaded_=false;saving_=false;items_=0;
    if(!window_)return;
    window_->SetAttribute("title","Notecard: "+info_.name);
    code_->SetReadOnly(true);code_->SetText("Loading...");
    show_find(false);status("");enable();show_position();
    window_->SetOpen(true);window_->Focus();
}

void NotecardEditor::close() {
    if(!open_)return;
    open_=false;loaded_=false;saving_=false;
    if(code_)code_->SetText("");
    if(window_ && window_->IsOpen())window_->SetOpen(false);
}

bool NotecardEditor::modified() const {return open_ && loaded_ && code_ && code_->Modified();}

void NotecardEditor::loaded(std::string text,unsigned items) {
    if(!open_ || !code_)return;
    items_=items;
    code_->SetReadOnly(!info_.editable);
    code_->SetText(text);loaded_=true;
    status(info_.editable ? "" : "You can see this notecard but not change it.");
    enable();show_position();
    code_->GoTo({0,0});
}

void NotecardEditor::load_failed(const std::string& message) {
    if(!open_ || !code_)return;
    loaded_=false;items_=0;
    code_->SetReadOnly(true);code_->SetText(message);
    status(message,-1);enable();
}

void NotecardEditor::saved(const session::ScriptSave& result) {
    saving_=false;
    if(!open_)return;
    if(!result.saved)status(result.failure.empty() ? std::string("The notecard was not saved.") : result.failure,-1);
    else status("Saved.",1);
    enable();
}

void NotecardEditor::status(const std::string& text,int tone) {
    message_=text;tone_=tone;
    auto* message=element("notecard-message");if(!message)return;
    set_text(message,text);message->SetClass("notecard-good",tone>0);message->SetClass("notecard-bad",tone<0);
}

void NotecardEditor::enable() {
    if(!document_)return;
    const bool editable=open_ && loaded_ && info_.editable;
    set_enabled(element("notecard-save"),editable && !saving_ && bool(handlers_.save));
    set_enabled(element("notecard-undo"),editable);set_enabled(element("notecard-redo"),editable);
    set_enabled(element("notecard-find-toggle"),open_ && loaded_);
    set_text(element("notecard-items"),items_ ? std::to_string(items_)+(items_==1 ? " embedded item is kept" : " embedded items are kept") : std::string());
}

void NotecardEditor::show_position() {
    if(!code_)return;
    const auto caret=code_->Caret();
    std::string text=open_ && loaded_ ? "Line "+std::to_string(caret.line+1)+", column "+std::to_string(caret.column+1) : std::string();
    if(modified())text="Modified   "+text;
    set_text(element("notecard-position"),text);
}

void NotecardEditor::show_find(bool on) {
    auto* bar=element("notecard-find");if(!bar)return;
    bar->SetClass("gone",!on);
    if(on){if(auto* field=element("notecard-find-text"))field->Focus();}
    else if(code_ && open_)code_->Focus();
}

void NotecardEditor::find_next() {
    auto* field=dynamic_cast<Rml::ElementFormControlInput*>(element("notecard-find-text"));
    if(!field || !code_ || !loaded_)return;
    const auto needle=field->GetValue();
    if(needle.empty())return;
    const bool match_case=element("notecard-find-case")->HasAttribute("checked");
    if(code_->Find(needle,match_case))status("");else status("\""+needle+"\" was not found.",-1);
    show_position();
}

void NotecardEditor::save() {
    if(!open_ || !loaded_ || !info_.editable || saving_ || !handlers_.save)return;
    const auto text=code_->Text();
    if(text.size()>notecard::max_text){status("A notecard holds at most "+std::to_string(notecard::max_text)+" bytes of text; this one has "+std::to_string(text.size())+".",-1);return;}
    saving_=true;status("Saving...");enable();
    const auto revision=code_->Revision();
    handlers_.save(info_,text);
    // What was sent is what a later "saved" describes; typing during the save leaves the text modified.
    code_->MarkSaved(revision);show_position();
}

void NotecardEditor::request_close() {
    if(!modified() || !confirm_){close();return;}
    // The window closed itself; it stays up until the question is answered.
    window_->SetOpen(true,false);
    confirm_("Close "+info_.name+" without saving your changes?",[this]{close();});
}

bool NotecardEditor::key(unsigned message,std::uintptr_t key) {
    if(!document_ || !open_ || (message!=WM_KEYDOWN && message!=WM_KEYUP))return false;
    auto* focus=document_->GetContext() ? document_->GetContext()->GetFocusElement() : nullptr;
    if(!focus)return false;
    if(focus==element("notecard-find-text") && (key==std::uintptr_t(VK_RETURN) || key==std::uintptr_t(VK_ESCAPE))) {
        if(message==WM_KEYDOWN){if(key==std::uintptr_t(VK_RETURN))find_next();else show_find(false);}
        return true;
    }
    // Escape in the text leaves it, as it leaves a text field.
    if(focus==code_ && key==std::uintptr_t(VK_ESCAPE)) {
        if(message==WM_KEYDOWN)document_->Focus();
        return true;
    }
    return false;
}

void NotecardEditor::ProcessEvent(Rml::Event& event) {
    auto* current=event.GetCurrentElement();const auto& id=current->GetId();const auto type=event.GetType();
    if(current==window_){if(type=="windowclose")request_close();return;}
    if(current==code_) {
        if(type=="save")save();
        else if(type=="find")show_find(true);
        else show_position();
        return;
    }
    if(id=="notecard-wrap"){if(type=="change"){wrap_=current->HasAttribute("checked");code_->SetWrap(wrap_);}return;}
    if(type!="click" || current->HasAttribute("disabled"))return;
    if(id=="notecard-save")save();
    else if(id=="notecard-undo"){code_->Undo();code_->Focus();}
    else if(id=="notecard-redo"){code_->Redo();code_->Focus();}
    else if(id=="notecard-find-toggle")show_find(element("notecard-find")->IsClassSet("gone"));
    else if(id=="notecard-find-next")find_next();
    else if(id=="notecard-find-close")show_find(false);
}

}
