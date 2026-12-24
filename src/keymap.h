#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace prism {

// A key (a Windows virtual-key code, or the middle and side mouse buttons) and the modifiers held with it.
struct KeyChord {
    enum Mod : std::uint8_t {ctrl=1,shift=2,alt=4};
    std::uint16_t key=0; std::uint8_t mods=0;
    explicit operator bool() const {return key!=0;}
    bool operator==(const KeyChord&) const=default;
};
// "Ctrl+Shift+M", "F11", "Mouse 4"; the same text is saved in preferences. Empty for no key.
std::string key_text(KeyChord);
// The reverse of key_text; an empty string is no key, nullopt is text it cannot read.
std::optional<KeyChord> parse_key(std::string_view);
// Ctrl, Shift and Alt as held right now.
std::uint8_t held_modifiers();
// A key a focused text field would use itself: printable keys, editing and navigation keys, Ctrl+C and the like.
bool typing_key(KeyChord);

// Every key the viewer acts on, by action. Features add their actions with a default key; the window procedure hands
// each key message to message(), which runs the action bound to it in the scopes the caller says are live. The user's
// choices are kept in preferences under "keybindings" as {action id: key text}, only where they differ from the default.
class Keymap final {
public:
    // Where an action listens. When two live actions share a key the later scope wins.
    enum class Scope : std::uint8_t {
        global,     // always, even while typing; a typing key (see typing_key) bound here acts as world
        world,      // nothing in the interface has the keyboard
        build,      // world, in build mode
        mouselook,  // world, in mouselook
        inventory,  // the Inventory window is focused or under the mouse, and no field in it is being typed in
        contents,   // the Build window is focused with items selected in its Contents tab
    };
    using Scopes=std::uint8_t;
    static constexpr Scopes bit(Scope scope) {return Scopes(1u<<unsigned(scope));}
    enum class Trigger : std::uint8_t {
        press,   // once on the key going down; auto-repeat is swallowed
        repeat,  // on the key going down and every auto-repeat
        hold,    // on down and on up (see down() to poll it); also matches with extra Shift or Alt held
    };
    struct Action {
        std::string id,label,category;  // id is saved ("camera.mouselook"); label and category are shown in Settings
        KeyChord fallback;              // the default key
        Scope scope=Scope::world;
        Trigger trigger=Trigger::press;
        std::function<bool()> when;     // optional: while false the key passes on as if unbound
    };
    using Handle=std::size_t;
    static constexpr Handle none=~Handle{};

    // Adds an action, or replaces the one with the same id. owner lets forget() drop its handlers.
    Handle add(Action,std::function<void()> press,const void* owner=nullptr);
    Handle add(Action,std::function<void(bool down)> hold,const void* owner=nullptr);
    // Drops the handlers of everything owner added; the actions and their keys stay.
    void forget(const void* owner);

    // Reads the user's keys from preferences (call after UserPrefs::Load); actions added later pick theirs up too.
    void load();

    // A key or mouse-button message. True when it was taken: by an action, by its auto-repeat or release, or by listen().
    bool message(unsigned message,std::uintptr_t wparam,std::intptr_t lparam,Scopes live);
    // A hold action's key is down now. Ends a hold whose release was missed.
    bool down(Handle) const;
    // An action took this key's last press and it is not yet released. Keys polled each frame (movement) skip it.
    bool taken(std::uint16_t key) const;
    // An action would take this chord now: polled keys skip it before its message arrives.
    bool claims(KeyChord chord,Scopes live) const {return match(chord,live)!=none;}
    // Ends every hold (the window lost the keyboard).
    void release_all();

    // The next key pressed becomes the action's: Escape cancels (nullopt), Backspace clears it (an empty chord).
    // A click elsewhere or losing focus cancels too.
    void listen(Handle,std::function<void(std::optional<KeyChord>)> done);
    void stop_listening();
    bool listening() const {return listen_!=none;}
    Handle listening_to() const {return listen_;}

    // Binds the key, and saves it. Another action in an overlapping scope with the same key loses it: its handle is returned.
    Handle bind(Handle,KeyChord);
    Handle reset(Handle h) {return bind(h,actions_[h].action.fallback);}
    void reset_all();

    std::size_t size() const {return actions_.size();}
    const Action& action(Handle h) const {return actions_[h].action;}
    KeyChord chord(Handle h) const {return actions_[h].chord;}
    Handle find(std::string_view id) const;
    // Increments on every change of key, so views know to redraw.
    std::uint64_t revision() const {return revision_;}
private:
    struct Entry {
        Action action;KeyChord chord;
        std::function<void(bool)> run;const void* owner=nullptr;
        bool held=false;
    };
    Handle insert(Action,std::function<void(bool)>,const void* owner);
    Handle match(KeyChord,Scopes live) const;
    static bool overlap(Scope,Scope);
    void save();
    std::vector<Entry> actions_;
    std::map<std::string,std::string,std::less<>> saved_; // id -> key text, as in preferences
    bool loaded_=false;
    // Keys whose down an action took: their auto-repeats and release are taken too.
    std::vector<std::uint16_t> taken_;
    Handle listen_=none;std::function<void(std::optional<KeyChord>)> listen_done_;
    bool swallow_char_=false;
    std::uint64_t revision_=0;
};

}
