#include "ui.h"
#include "ui_elements.h"
#include "user_prefs.h"
#include "ui_color_picker.h"
#include "color_model.h"
#include <RmlUi/Core.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
// Inventory keywords (inventory_keywords.h): per avatar, loaded from the user preferences when the inventory's owner is known,
// edited live in a small window (opened by the inventory's "..." button) and saved when a field is left or the window closed.
namespace prism {
namespace {
constexpr const char* priority_key="inventory.priority_keywords",*folder_key="inventory.folder_keywords",*priority_color_key="inventory.priority_color",*folder_color_key="inventory.folder_color";
constexpr const char* default_priority_color="#8596F1",*default_folder_color="#643D31"; // the previous viewer's
Rml::ElementFormControlInput* field(Rml::ElementDocument* document,const char* id) {return document ? dynamic_cast<Rml::ElementFormControlInput*>(document->GetElementById(id)) : nullptr;}
}

void Ui::bind_inventory_keywords(Rml::ElementDocument* document) {
    document->GetElementById("inventory-more")->AddEventListener("click",this);
    document->GetElementById("inventory-keywords")->AddEventListener("windowclose",this);
    document->GetElementById("ik-reset")->AddEventListener("click",this);
    for(const char* id:{"ik-priority","ik-folder"}) {
        document->GetElementById(id)->AddEventListener("change",this);
        document->GetElementById(id)->AddEventListener("blur",this);
    }
    // The colours are swatches that open the colour picker.
    for(const char* id:{"ik-priority-color","ik-folder-color"})document->GetElementById(id)->AddEventListener("click",this);
}

// Chooses one of the two colours in the colour picker: the lists follow as it changes, OK keeps it, Cancel puts it back.
void Ui::pick_inventory_keyword_color(bool priority) {
    if(color_picker().is_open())color_picker().cancel();
    const auto& k=inventory_keywords_;
    const auto start=color::parse_hex(priority ? k.priority_color : k.folder_color).value_or(color::Rgb{1,1,1});
    const auto set=[this,priority](const color::Rgb& rgb) {
        (priority ? inventory_keywords_.priority_color : inventory_keywords_.folder_color)=color::format_hex(rgb);
        if(document_)show_inventory_keywords();
        apply_inventory_keywords();
    };
    ColorPickerRequest request;
    request.title=priority ? "Item keyword colour" : "Folder keyword box colour";
    request.initial=start;
    request.changed=set;
    request.accepted=[this,set](const color::Rgb& rgb){set(rgb);save_inventory_keywords();};
    // The picker has already shown the starting colour again by the time this runs.
    request.cancelled=[]{};
    color_picker().open(std::move(request));
}

// Reads this avatar's keywords once the inventory and its owner are known, and again for another avatar or inventory.
void Ui::sync_inventory_keywords() {
    if(!session_ || !inventory_model_)return;
    const auto agent=session_->hover_height().avatar;
    if(agent==session::Uuid{})return;
    const auto account=session::inventory_uuid(agent);
    if(account==keywords_account_ && keywords_model_==inventory_model_.get())return;
    keywords_account_=account;keywords_model_=inventory_model_.get();
    auto& k=inventory_keywords_;
    k.priority=UserPrefs::GetForAccount<std::string>(account,priority_key,"");
    k.folder=UserPrefs::GetForAccount<std::string>(account,folder_key,"demo");
    k.priority_color=UserPrefs::GetForAccount<std::string>(account,priority_color_key,default_priority_color);
    k.folder_color=UserPrefs::GetForAccount<std::string>(account,folder_color_key,default_folder_color);
    unsigned char rgb[3];
    if(!inventory_keywords::parse_color(k.priority_color,rgb))k.priority_color=default_priority_color;
    if(!inventory_keywords::parse_color(k.folder_color,rgb))k.folder_color=default_folder_color;
    apply_inventory_keywords();
}

// Puts the keywords to use: the model sorts by them, and the lists are drawn again.
void Ui::apply_inventory_keywords() {
    auto& k=inventory_keywords_;
    k.priority_words=inventory_keywords::parse(k.priority);k.folder_words=inventory_keywords::parse(k.folder);
    if(inventory_model_)inventory_model_->set_priority_keywords(k.priority_words);
    inventory_revision_=UINT64_MAX;inventory_refresh_={};
}

void Ui::save_inventory_keywords() {
    if(keywords_account_.empty())return;
    const auto& k=inventory_keywords_;
    UserPrefs::SaveForAccount(keywords_account_,priority_key,k.priority);
    UserPrefs::SaveForAccount(keywords_account_,folder_key,k.folder);
    UserPrefs::SaveForAccount(keywords_account_,priority_color_key,k.priority_color);
    UserPrefs::SaveForAccount(keywords_account_,folder_color_key,k.folder_color);
}

void Ui::show_inventory_keywords() {
    const auto& k=inventory_keywords_;
    const auto set=[&](const char* id,const std::string& value){if(auto* input=field(document_,id);input && input->GetValue()!=value)input->SetValue(value);};
    set("ik-priority",k.priority);set("ik-folder",k.folder);
    kept_element("ik-priority-swatch")->SetProperty("background-color",k.priority_color);
    kept_element("ik-folder-swatch")->SetProperty("background-color",k.folder_color);
    text("ik-priority-hex",k.priority_color);text("ik-folder-hex",k.folder_color);
}

bool Ui::inventory_keywords_event(Rml::Event& event) {
    auto* element=event.GetCurrentElement();const auto& id=element->GetId();const auto type=event.GetType();
    if(id=="inventory-more") {
        kept_element("inventory-display-menu")->SetClass("gone",true);
        sync_inventory_keywords();show_inventory_keywords();
        auto* window=static_cast<UiWindow*>(kept_element("inventory-keywords"));
        window->SetOpen(true);
        window->Focus();
        return true;
    }
    if(id=="inventory-keywords") {if(type=="windowclose")save_inventory_keywords();return true;}
    if(id=="ik-reset") {
        // A colour still being chosen is dropped first, so it cannot put its starting colour back over the defaults.
        if(color_picker().is_open())color_picker().cancel();
        auto& k=inventory_keywords_;
        k.priority.clear();k.folder="demo";k.priority_color=default_priority_color;k.folder_color=default_folder_color;
        apply_inventory_keywords();show_inventory_keywords();save_inventory_keywords();
        return true;
    }
    if(id=="ik-priority-color" || id=="ik-folder-color") {
        if(type=="click")pick_inventory_keyword_color(id=="ik-priority-color");
        return true;
    }
    if(id!="ik-priority" && id!="ik-folder")return false;
    if(type=="blur"){save_inventory_keywords();return true;}
    auto* input=dynamic_cast<Rml::ElementFormControlInput*>(element);if(!input)return true;
    (id=="ik-priority" ? inventory_keywords_.priority : inventory_keywords_.folder)=input->GetValue();
    apply_inventory_keywords();
    return true;
}

}
