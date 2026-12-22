#pragma once
// Runs a file of commands through the RLV engine without a login (doc/rlv.md, fixtures/rlv/): --rlv-script, and the agent
// pipe's rlv.command. It stands in for the grid: objects have short names, are about or not as the file says, and what the
// engine answers and changes is printed instead of sent. Main thread, and only in a viewer without a session.
//
// A line is "<object> @command,command" as an object would say it, or a directive. An object is a UUID or a short name,
// which stands for an id made from it; "{name}" inside a command is that id, and ids are printed back as names. "#" begins
// a comment line. Blanks at the end of a command, or of what is said or heard, stand.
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
//   vision                     what is drawn over the picture, with its values now (rlv_vision.h)
//   avatar [<x/y/z>]           where the middle of the person's avatar is, for the camera (rlv_view.h); none without a place
//   print <text>
// Talking, for rlv_chat.h. The agent is "me".
//   say|shout|whisper <text>   the lines that leave the viewer for one typed in local chat, "/5 " and all
//   typing <text>              whether others see that this is being typed
//   hear person|object[,<owner>] <who> <text>    whether a line of local chat reaches the person
//   away <person> <metres>     how far off they are from now on; without a number, out of sight (as at first)
//   im <person>                whether they may be written to, heard from, and whether a conversation may be started
//   offer|request <person>     what becomes of their teleport offer or request
//   permission <what>[,<what>...] [own]    of a script's request: debit, controls, animate, attach, teleport; "own" is an
//                              object of the agent's that is not worn
// The world, for rlv_world.h, which lists them: me, arrived, thing, groups, idle, and try <action>, the person's own.
// Names and places, for rlv_names.h. The agent is "me".
//   near <person> <display name>[|<username>]    they are around, or have spoken
//   region|parcel <name>       the agent is there
//   mapped <count> <name>      the map has read that many regions: "<name> 1", "<name> 2"...
//   called <person>            the name shown for them where they are around, and in a list of people from anywhere
//   read <text>                a text of an object or the system, as it is shown
//   hover [hud] <prim> <text>  a text over a prim, as it is shown
//   tag <person> <metres>      whether their tag is drawn, that far away
// A #RLV and what is worn, for rlv_shared.h. A path is below #RLV, or beside it in the inventory with a "/" in front; the
// folders on the way are made. "\" in it is a "/" inside a name. An item is known by its name, which must be its own: two
// items, or an item and an object, of one name are one.
//   folder [<path>]            without a path, an empty #RLV
//   item <kind>[,nomod] <path> object, gesture, or the layer of a piece of clothing or a body part
//   link <path> = <item>       a link to an item, in that folder
//   folderlink <path> = <path> a folder's link, of the name the first path ends with, to the second
//   wear <item> [= <point>]    it is worn from now on; an object needs the point
//   remove <item>
//   from <object> <item>       the object is that item, attached
//   shared <object> <command>  what the tree says to it without the engine: a query ("getinv:a"), the picks of a forced
//                              action ("attachall:a"), or whether a folder lock may be given ("detachthis:a=n")
//   locks                      the items and folders held by the folder locks the engine has
// "wear" and "remove" are what the region or another script does: rlv_wardrobe.h answers to them as in the world, and what
// it puts on or takes off itself is printed and done ("wears", "takes off", "gesture"). It also knows
//   may wear <object or layer> <item> [= <point>]    whether the person may
//   may remove <item>
//   offered yes|no <name>      the answer to an offer of inventory
#include "rlv.h"
#include "rlv_shared.h"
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
        // What a part prints for a directive of its own; none for one it does not know. Lines end with a newline.
        std::function<std::optional<std::string>(std::string_view directive,std::string_view rest)> part;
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
    // The #RLV and the outfit the script has made; none while it has made no folder.
    std::shared_ptr<const SharedTree> shared_tree();
    const Outfit& outfit() const {return outfit_;}
    // What the wardrobe does to it.
    void change(std::string_view item,bool on,std::uint8_t place);
    void gesture(std::string_view item,bool on) {print("  gesture "+named(std::string(item))+(on ? " on" : " off"));}
private:
    void print(std::string text);
    std::string named(std::string text) const; // ids as names
    std::string expand(std::string_view text); // "{name}" as an id
    void ask(std::string_view text);
    bool shared_line(std::string_view directive,std::string_view rest); // false when it is none of the tree's
    void ask_shared(std::string_view text);
    bool chat_line(std::string_view directive,std::string_view rest); // false when it is none of rlv_chat.h's
    void show_locks();
    std::string folder_id(std::string_view path); // makes what is missing of it
    void dress();                                 // outfit_ from worn_
    bool put_on(const std::string& item,std::uint8_t place);
    Engine& engine_;
    Viewer viewer_;
    std::vector<std::string> lines_;
    std::size_t next_=0;
    unsigned frames_=0;
    std::map<Uuid,std::string> names_;
    std::map<Uuid,Presence> presence_;
    std::map<Uuid,Uuid> roots_;
    std::map<Uuid,double> away_;
    SharedSource source_;
    std::shared_ptr<const SharedTree> tree_;
    std::vector<Worn> worn_;
    Outfit outfit_;
    std::map<Uuid,std::string> worn_from_;
    std::string output_;
};
}
