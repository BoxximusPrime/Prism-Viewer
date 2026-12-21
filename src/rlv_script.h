#pragma once
// Runs a file of commands through the RLV engine without a login (doc/rlv.md, fixtures/rlv/): --rlv-script, and the agent
// pipe's rlv.command. It stands in for the grid: objects have short names, are about or not as the file says, and what the
// engine answers and changes is printed instead of sent. Main thread, and only in a viewer without a session.
//
// A line is "<object> @command,command" as an object would say it, or a directive. An object is a UUID or a short name,
// which stands for an id made from it; "{name}" inside a command is that id, and ids are printed back as names. "#" begins
// a comment line. Blanks at the end of a command are said as they stand.
//   wait <seconds>             lets time pass for the engine and the parts at once, in steps of a tenth of a second
//   frames <count>             draws that many frames before the next line (--rlv-script)
//   absent|present|worn <object>    whether it is about from now on, and as an attachment (present unless said)
//   forgotten <object>         "unknown": as if the scene could not tell
//   root <object> <root>       the linkset it is part of
//   block <object>             Engine::forget, as when the person blocks it
//   ready|paused on|off        Engine::set_ready, set_presence_paused
//   enabled on|off             the setting, as the person switches it: the parts let go too
//   reset                      a logout: the engine and the parts
//   ask [as <object>] <question> <behaviour> [<object or option>]    held, present, allowed, targeted, granted, lowest,
//                              highest or count; "as" asks while that object acts
//   announce <text>            Engine::announce
//   state                      every entry held
//   print <text>
#include "rlv.h"
#include <filesystem>
#include <utility>

namespace prism::rlv {
class ScriptRunner {
public:
    // What the viewer does to the engine and the parts together.
    struct Viewer {
        std::function<void(Clock::duration)> pass; // lets that much time go by for both
        std::function<void(bool on)> enable;
        std::function<void()> reset;
    };
    // Takes over what `engine` answers with and asks presence of; the rest of `host` stays.
    ScriptRunner(Engine& engine,Host host,Viewer viewer);
    ScriptRunner(const ScriptRunner&)=delete;
    ScriptRunner& operator=(const ScriptRunner&)=delete;
    bool load(const std::filesystem::path&);
    // Runs lines until one waits for frames or none is left; called once a frame. What came of them is added to output().
    // False when the file is done.
    bool step();
    void line(std::string_view text);
    std::string take_output() {return std::exchange(output_,{});}
    Uuid object(std::string_view name); // its id: a UUID as written, or one made from the name
private:
    void print(std::string text);
    std::string named(std::string text) const; // ids as names
    std::string expand(std::string_view text); // "{name}" as an id
    void ask(std::string_view text);
    Engine& engine_;
    Viewer viewer_;
    std::vector<std::string> lines_;
    std::size_t next_=0;
    unsigned frames_=0;
    std::map<Uuid,std::string> names_;
    std::map<Uuid,Presence> presence_;
    std::map<Uuid,Uuid> roots_;
    std::string output_;
};
}
