#pragma once
// The script editor window (ui/script-editor.rml): one script from a prim at a time, in a <prism-code-editor> with LSL
// colouring. It shows what it is given and passes on what the user asks for (save, running, reset, VS Code); the
// Contents tab's controller (build_contents.h) talks to the simulator, and the VS Code link (script_link.h) to VS Code.
#include "lsl_syntax.h"
#include "task_inventory.h"
#include <RmlUi/Core/EventListener.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>

namespace Rml { class Element; class ElementDocument; }

namespace prism {
class UiWindow;
class UiCodeEditor;

struct ScriptDocument {
    session::Uuid object{},item{};
    std::string name;     // the item's
    bool editable=false;  // the agent may change it and save it
    bool in_object=true;  // in a prim (Running and Reset apply), or in the agent's inventory
};

class ScriptEditor final : public Rml::EventListener {
public:
    struct Handlers {
        std::function<void(const ScriptDocument&,const std::string& text,bool running,const std::string& target)> save;
        std::function<void(const ScriptDocument&,bool running)> set_running;
        std::function<void(const ScriptDocument&)> reset;
    };
    // The open script's copy in VS Code (script_link.h): told of each save as it goes with its text, of its result with
    // whether the script was set running, and of the script closing (or the interface reloading, which loses the text).
    struct ExternalCopy {
        std::function<void(const std::string& text)> sending;
        std::function<void(const session::ScriptSave&,bool running)> saved;
        std::function<void()> closed;
    };
    // The LSL words, from ui/lsl-keywords.txt; null when the file cannot be read (the editor then colours only
    // comments, strings and numbers).
    static std::shared_ptr<const lsl::Keywords> load_keywords(const std::filesystem::path&);
    // False when the document lacks the window or one of its controls; the editor then stays closed.
    bool bind(Rml::ElementDocument*);
    void set_keywords(std::shared_ptr<const lsl::Keywords> words);
    void set_handlers(Handlers handlers) {handlers_=std::move(handlers);}
    // Asks before unsaved changes are thrown away: shows `message` and runs the function on OK.
    void set_confirm(std::function<void(const std::string& message,std::function<void()>)> confirm) {confirm_=std::move(confirm);}
    // The VS Code button (script_link.h), kept apart from the handlers, which the Contents tab sets whole.
    void set_external_handler(std::function<void(const ScriptDocument&,const std::string& text,bool luau)> handler) {external_handler_=std::move(handler);}
    // Replaces the copy told of before, without telling it.
    void set_external_copy(ExternalCopy copy) {external_=std::move(copy);}

    // Shows the window for a script whose text is on its way.
    void open(ScriptDocument);
    void close();
    bool is_open() const {return open_;}
    bool showing(const session::Uuid& object,const session::Uuid& item) const {return open_ && document_info_.object==object && document_info_.item==item;}
    const ScriptDocument& document() const {return document_info_;}
    bool modified() const;
    // What came back for the open script.
    void loaded(std::string text);
    void load_failed(const std::string& message);
    // What the simulator says of the script: running, and what it was compiled for.
    void running_state(const session::ScriptRunning&);
    void saved(const session::ScriptSave&);
    void status(const std::string& text,int tone=0); // tone: 0 plain, 1 good, -1 bad
    // What VS Code saved: shown in place of the text (undo starts over), to be saved with save().
    void replace_text(const std::string& text);
    // Saves and compiles what is shown, as the Save button does; nothing while a save is on its way.
    void save();
    bool saving() const {return saving_;}
    bool loaded() const {return open_ && loaded_;}
    std::string text() const;
    // Enter and Escape in the find field. True when the key was the editor's.
    bool key(unsigned message,std::uintptr_t key);
    void ProcessEvent(Rml::Event&) override;
private:
    Rml::Element* element(const char* id) const;
    void request_close();
    void drop_external();
    void find_next();
    void show_find(bool on);
    void show_position();
    void enable();
    Rml::ElementDocument* document_=nullptr;
    UiWindow* window_=nullptr;
    UiCodeEditor* code_=nullptr;
    std::shared_ptr<const lsl::Keywords> words_;
    Handlers handlers_;
    std::function<void(const std::string&,std::function<void()>)> confirm_;
    std::function<void(const ScriptDocument&,const std::string&,bool)> external_handler_;
    ExternalCopy external_;
    ScriptDocument document_info_;
    std::vector<session::ScriptError> errors_;
    bool open_=false,loaded_=false,saving_=false,running_known_=false,running_=false;
    std::string target_="mono";
    std::string message_;int tone_=0;
};

}
