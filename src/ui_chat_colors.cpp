#include "ui.h"
#include "ui_elements.h"
#include "ui_color_picker.h"
#include "color_model.h"
#include "user_prefs.h"
#include <RmlUi/Core.h>
// The colours of avatars' names and words in nearby chat (Settings > General > Chat). Objects, the system and other
// channels keep their own (hud.rcss). Each is a swatch that opens the colour picker: chat follows as it changes, OK
// saves it and Cancel puts it back.
namespace prism {
namespace {
enum Color : std::size_t {friend_name,own_name,other_name,own_text,other_text};
struct Choice {const char* id;const char* key;const char* title;const char* fallback;};
// Friends' names start in the green of their nameplates.
constexpr std::array<Choice,5> choices{{
    {"chat-color-friend-name","chat.color.friend_name","Friends' names","#99DE38"},
    {"chat-color-own-name","chat.color.own_name","My name","#C62F52"},
    {"chat-color-other-name","chat.color.other_name","Everyone else's names","#C62F52"},
    {"chat-color-own-text","chat.color.own_text","My text","#C2D3C0"},
    {"chat-color-other-text","chat.color.other_text","Everyone else's text","#E0E0E0"},
}};
}

void Ui::bind_chat_colors(Rml::ElementDocument* document) {
    for(std::size_t i=0;i<choices.size();++i) {
        const auto rgb=color::parse_hex(UserPrefs::Get(choices[i].key,std::string(choices[i].fallback)));
        chat_colors_[i]=rgb ? color::format_hex(*rgb) : choices[i].fallback;
        if(auto* button=document->GetElementById(choices[i].id))button->AddEventListener("click",this);
    }
    document->GetElementById("chat-color-reset")->AddEventListener("click",this);
    show_chat_colors(document);
}

void Ui::show_chat_colors(Rml::ElementDocument* document) {
    for(std::size_t i=0;i<choices.size();++i) {
        const std::string id=choices[i].id;
        if(auto* swatch=document->GetElementById(id+"-swatch"))swatch->SetProperty("background-color",chat_colors_[i]);
        if(auto* hex=document->GetElementById(id+"-hex"))text(hex,chat_colors_[i]);
    }
}

// Colours one line of render_chat's by its classes.
void Ui::color_chat_row(Rml::Element* row) const {
    const bool own=row->IsClassSet("chat-self");
    if(!own && !row->IsClassSet("chat-agent"))return;
    const auto& name=chat_colors_[own ? own_name : row->IsClassSet("chat-friend") ? friend_name : other_name];
    const auto& words=chat_colors_[own ? own_text : other_text];
    for(int i=0;i<row->GetNumChildren();++i) {
        auto* part=row->GetChild(i);
        if(part->IsClassSet("chat-name"))part->SetProperty("color",name);
        else if(part->IsClassSet("chat-message"))part->SetProperty("color",words);
    }
}

// Shows a colour everywhere at once, on the lines already there too; saving is the caller's.
void Ui::set_chat_color(std::size_t index,const std::string& hex) {
    chat_colors_[index]=hex;
    if(!document_)return;
    show_chat_colors(document_);
    for(auto* pane:{kept_element("chat-history"),static_cast<UiWindow*>(kept_element("chat-history-window"))->Content()})
        for(int i=0;i<pane->GetNumChildren();++i)color_chat_row(pane->GetChild(i));
}

bool Ui::chat_colors_event(Rml::Event& event) {
    const auto& id=event.GetCurrentElement()->GetId();
    if(!id.starts_with("chat-color-"))return false;
    // A colour still being chosen is dropped first, so it cannot put its starting colour back afterwards.
    if(color_picker().is_open())color_picker().cancel();
    if(id=="chat-color-reset") {
        for(std::size_t i=0;i<choices.size();++i){set_chat_color(i,choices[i].fallback);UserPrefs::Save(choices[i].key,chat_colors_[i]);}
        return true;
    }
    for(std::size_t i=0;i<choices.size();++i)if(id==choices[i].id) {
        ColorPickerRequest request;
        request.title=choices[i].title;
        request.initial=color::parse_hex(chat_colors_[i]).value_or(color::Rgb{1,1,1});
        request.changed=[this,i](const color::Rgb& rgb){set_chat_color(i,color::format_hex(rgb));};
        request.accepted=[this,i](const color::Rgb& rgb){set_chat_color(i,color::format_hex(rgb));UserPrefs::Save(choices[i].key,chat_colors_[i]);};
        color_picker().open(std::move(request));
        break;
    }
    return true;
}
}
