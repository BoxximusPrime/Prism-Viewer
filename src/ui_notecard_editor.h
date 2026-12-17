#pragma once
// The notecard window (ui/notecard-editor.rml): one notecard at a time, from the agent's inventory or a prim, in a
// <prism-code-editor> without LSL colouring. It shows what it is given and passes on what the user asks for (save);
// the controller (build_contents.h) talks to the simulator and keeps the notecard's embedded items.
#include "task_inventory.h"
#include <RmlUi/Core/EventListener.h>
#include <cstdint>
#include <functional>
#include <string>

namespace Rml { class Element; class ElementDocument; }

namespace prism {
class UiWindow;
class UiCodeEditor;

struct NotecardDocument {
    session::Uuid object{},item{}; // object is null for a notecard in the agent's inventory
    std::string name;
    bool editable=false;           // the agent may change it and save it
};

class NotecardEditor final : public Rml::EventListener {
public:
    struct Handlers {std::function<void(const NotecardDocument&,const std::string& text)> save;};
    // False when the document lacks the window or one of its controls; the editor then stays closed.
    bool bind(Rml::ElementDocument*);
    void set_handlers(Handlers handlers) {handlers_=std::move(handlers);}
    // Asks before unsaved changes are thrown away: shows `message` and runs the function on OK.
    void set_confirm(std::function<void(const std::string& message,std::function<void()>)> confirm) {confirm_=std::move(confirm);}

    // Shows the window for a notecard whose text is on its way.
    void open(NotecardDocument);
    void close();
    bool is_open() const {return open_;}
    bool showing(const session::Uuid& object,const session::Uuid& item) const {return open_ && info_.object==object && info_.item==item;}
    const NotecardDocument& document() const {return info_;}
    bool modified() const;
    // What came back for the open notecard; `items` is how many embedded items it holds (kept, not shown).
    void loaded(std::string text,unsigned items=0);
    void load_failed(const std::string& message);
    void saved(const session::ScriptSave&);
    void status(const std::string& text,int tone=0); // tone: 0 plain, 1 good, -1 bad
    // Enter and Escape in the find field. True when the key was the editor's.
    bool key(unsigned message,std::uintptr_t key);
    void ProcessEvent(Rml::Event&) override;
private:
    Rml::Element* element(const char* id) const;
    void request_close();
    void save();
    void find_next();
    void show_find(bool on);
    void show_position();
    void enable();
    Rml::ElementDocument* document_=nullptr;
    UiWindow* window_=nullptr;
    UiCodeEditor* code_=nullptr;
    Handlers handlers_;
    std::function<void(const std::string&,std::function<void()>)> confirm_;
    NotecardDocument info_;
    bool open_=false,loaded_=false,saving_=false,wrap_=true;
    unsigned items_=0;
    std::string message_;int tone_=0;
};

}
