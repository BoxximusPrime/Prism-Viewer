#include "keymap.h"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "user_prefs.h"
#include <nlohmann/json.hpp>
#include <windowsx.h>
#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace prism {
namespace {
struct Named {std::uint16_t key;const char* name;};
// Saved names: stable across layouts and never containing '+'. Symbol keys are named by their US-layout character.
constexpr Named named[]{
    {VK_ESCAPE,"Escape"},{VK_TAB,"Tab"},{VK_RETURN,"Enter"},{VK_SPACE,"Space"},{VK_BACK,"Backspace"},{VK_DELETE,"Delete"},
    {VK_INSERT,"Insert"},{VK_HOME,"Home"},{VK_END,"End"},{VK_PRIOR,"PageUp"},{VK_NEXT,"PageDown"},{VK_LEFT,"Left"},
    {VK_RIGHT,"Right"},{VK_UP,"Up"},{VK_DOWN,"Down"},{VK_PAUSE,"Pause"},{VK_SNAPSHOT,"PrintScreen"},{VK_SCROLL,"ScrollLock"},
    {VK_CAPITAL,"CapsLock"},{VK_NUMLOCK,"NumLock"},{VK_APPS,"Menu"},{VK_MULTIPLY,"NumMultiply"},{VK_ADD,"NumPlus"},
    {VK_SUBTRACT,"NumMinus"},{VK_DECIMAL,"NumDecimal"},{VK_DIVIDE,"NumDivide"},{VK_OEM_1,";"},{VK_OEM_PLUS,"="},
    {VK_OEM_COMMA,","},{VK_OEM_MINUS,"-"},{VK_OEM_PERIOD,"."},{VK_OEM_2,"/"},{VK_OEM_3,"`"},{VK_OEM_4,"["},{VK_OEM_5,"\\"},
    {VK_OEM_6,"]"},{VK_OEM_7,"'"},{VK_OEM_102,"<"},{VK_MBUTTON,"Middle mouse"},{VK_XBUTTON1,"Mouse 4"},{VK_XBUTTON2,"Mouse 5"},
};
std::string key_name(std::uint16_t key) {
    if((key>='A' && key<='Z') || (key>='0' && key<='9'))return std::string(1,char(key));
    if(key>=VK_F1 && key<=VK_F24)return "F"+std::to_string(key-VK_F1+1);
    if(key>=VK_NUMPAD0 && key<=VK_NUMPAD9)return "Num"+std::to_string(key-VK_NUMPAD0);
    for(const auto& [code,name]:named)if(code==key)return name;
    return {};
}
bool same(std::string_view a,std::string_view b) {
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](char x,char y){return std::tolower((unsigned char)x)==std::tolower((unsigned char)y);});
}
std::optional<std::uint16_t> key_code(std::string_view name) {
    if(name.size()==1) {
        const char c=char(std::toupper((unsigned char)name[0]));
        if((c>='A' && c<='Z') || (c>='0' && c<='9'))return std::uint16_t(c);
    }
    if(name.size()>=2 && (name[0]=='F' || name[0]=='f') && std::all_of(name.begin()+1,name.end(),[](char c){return c>='0' && c<='9';})) {
        const int n=std::stoi(std::string(name.substr(1)));if(n>=1 && n<=24)return std::uint16_t(VK_F1+n-1);
    }
    if(name.size()==4 && same(name.substr(0,3),"num") && name[3]>='0' && name[3]<='9')return std::uint16_t(VK_NUMPAD0+(name[3]-'0'));
    for(const auto& [code,known]:named)if(same(name,known))return code;
    return std::nullopt;
}
bool modifier_key(std::uint16_t key) {
    switch(key) {
    case VK_SHIFT: case VK_CONTROL: case VK_MENU: case VK_LSHIFT: case VK_RSHIFT: case VK_LCONTROL: case VK_RCONTROL:
    case VK_LMENU: case VK_RMENU: case VK_LWIN: case VK_RWIN: return true;
    default: return false;
    }
}
bool mouse_key(std::uint16_t key) {return key==VK_MBUTTON || key==VK_XBUTTON1 || key==VK_XBUTTON2;}
}

std::string key_text(KeyChord chord) {
    if(!chord)return {};
    const auto name=key_name(chord.key);if(name.empty())return {};
    std::string text;
    if(chord.mods&KeyChord::ctrl)text+="Ctrl+";
    if(chord.mods&KeyChord::alt)text+="Alt+";
    if(chord.mods&KeyChord::shift)text+="Shift+";
    return text+name;
}

std::optional<KeyChord> parse_key(std::string_view text) {
    const auto trim=[](std::string_view s){while(!s.empty() && s.front()==' ')s.remove_prefix(1);while(!s.empty() && s.back()==' ')s.remove_suffix(1);return s;};
    text=trim(text);
    if(text.empty())return KeyChord{};
    KeyChord chord;
    for(;;) {
        const auto plus=text.find('+');
        if(plus==text.npos || plus+1==text.size())break; // a lone "+" key is not a name we save
        const auto part=trim(text.substr(0,plus));
        if(same(part,"ctrl") || same(part,"control"))chord.mods|=KeyChord::ctrl;
        else if(same(part,"shift"))chord.mods|=KeyChord::shift;
        else if(same(part,"alt"))chord.mods|=KeyChord::alt;
        else return std::nullopt;
        text=trim(text.substr(plus+1));
    }
    const auto key=key_code(text);if(!key)return std::nullopt;
    chord.key=*key;return chord;
}

std::uint8_t held_modifiers() {
    return std::uint8_t((GetKeyState(VK_CONTROL)<0 ? KeyChord::ctrl : 0)|(GetKeyState(VK_SHIFT)<0 ? KeyChord::shift : 0)|
                        (GetKeyState(VK_MENU)<0 ? KeyChord::alt : 0));
}

bool typing_key(KeyChord chord) {
    const auto key=chord.key;
    if(!chord || mouse_key(key) || (key>=VK_F1 && key<=VK_F24))return false;
    const bool editing=key==VK_LEFT || key==VK_RIGHT || key==VK_UP || key==VK_DOWN || key==VK_HOME || key==VK_END ||
                       key==VK_BACK || key==VK_DELETE || key==VK_INSERT;
    if(chord.mods&KeyChord::alt)return false;
    if(chord.mods&KeyChord::ctrl)return editing || key=='A' || key=='C' || key=='V' || key=='X' || key=='Z' || key=='Y';
    if(editing || key==VK_RETURN || key==VK_TAB || key==VK_ESCAPE || key==VK_SPACE || key==VK_PRIOR || key==VK_NEXT)return true;
    if((key>='A' && key<='Z') || (key>='0' && key<='9') || (key>=VK_NUMPAD0 && key<=VK_DIVIDE))return true;
    return key>=VK_OEM_1 && key<=VK_OEM_102;
}

Keymap::Handle Keymap::add(Action action,std::function<void()> press,const void* owner) {
    return insert(std::move(action),press ? std::function<void(bool)>([press=std::move(press)](bool down){if(down)press();}) : nullptr,owner);
}
Keymap::Handle Keymap::add(Action action,std::function<void(bool)> hold,const void* owner) {return insert(std::move(action),std::move(hold),owner);}

Keymap::Handle Keymap::insert(Action action,std::function<void(bool)> run,const void* owner) {
    auto h=find(action.id);
    if(h==none) {h=actions_.size();actions_.push_back({});}
    auto& entry=actions_[h];
    entry.chord=action.fallback;
    if(const auto it=saved_.find(action.id);it!=saved_.end())
        if(const auto chord=parse_key(it->second))entry.chord=*chord;
    entry.action=std::move(action);entry.run=std::move(run);entry.owner=owner;entry.held=false;
    ++revision_;return h;
}

void Keymap::forget(const void* owner) {
    if(!owner)return;
    for(auto& entry:actions_)if(entry.owner==owner) {entry.run={};entry.action.when={};entry.owner=nullptr;entry.held=false;}
    // Only the interface listens, and it is going: drop the callback without calling it.
    listen_=none;listen_done_={};
}

void Keymap::load() {
    const auto saved=UserPrefs::Get<nlohmann::json>("keybindings",nlohmann::json::object());
    saved_.clear();loaded_=true;
    if(saved.is_object())for(const auto& [id,text]:saved.items())if(text.is_string())saved_[id]=text.get<std::string>();
    for(auto& entry:actions_) {
        entry.chord=entry.action.fallback;
        if(const auto it=saved_.find(entry.action.id);it!=saved_.end())
            if(const auto chord=parse_key(it->second))entry.chord=*chord;
    }
    ++revision_;
}

Keymap::Handle Keymap::find(std::string_view id) const {
    for(Handle h=0;h<actions_.size();++h)if(actions_[h].action.id==id)return h;
    return none;
}

namespace {
Keymap::Scope effective(Keymap::Scope scope,KeyChord chord) {
    return scope==Keymap::Scope::global && typing_key(chord) ? Keymap::Scope::world : scope;
}
}

bool Keymap::overlap(Scope a,Scope b) {return a==b || a==Scope::global || b==Scope::global;}

Keymap::Handle Keymap::match(KeyChord chord,Scopes live) const {
    // An exact match first; failing that, a hold whose key is down with Shift or Alt added (push-to-talk while holding Shift).
    for(const bool loose:{false,true}) {
        Handle best=none;int best_scope=-1;
        for(Handle h=0;h<actions_.size();++h) {
            const auto& entry=actions_[h];
            if(!entry.run || entry.chord.key!=chord.key)continue;
            if(loose ? entry.action.trigger!=Trigger::hold || (entry.chord.mods&~chord.mods) ||
                       ((chord.mods&~entry.chord.mods)&~(KeyChord::shift|KeyChord::alt))
                     : entry.chord.mods!=chord.mods)continue;
            const auto scope=effective(entry.action.scope,entry.chord);
            if(!(live&bit(scope)) || int(scope)<=best_scope)continue;
            if(entry.action.when && !entry.action.when())continue;
            best=h;best_scope=int(scope);
        }
        if(best!=none)return best;
    }
    return none;
}

bool Keymap::message(unsigned message,std::uintptr_t wparam,std::intptr_t lparam,Scopes live) {
    if(message==WM_KILLFOCUS || message==WM_CANCELMODE) {release_all();stop_listening();return false;}
    if(message==WM_CHAR || message==WM_SYSCHAR) return std::exchange(swallow_char_,false);
    const bool keyboard=message==WM_KEYDOWN || message==WM_SYSKEYDOWN || message==WM_KEYUP || message==WM_SYSKEYUP;
    std::uint16_t key=0;bool down=false;
    if(keyboard) {key=std::uint16_t(wparam);down=message==WM_KEYDOWN || message==WM_SYSKEYDOWN;swallow_char_=false;}
    else if(message==WM_MBUTTONDOWN || message==WM_MBUTTONUP) {key=VK_MBUTTON;down=message==WM_MBUTTONDOWN;}
    else if(message==WM_XBUTTONDOWN || message==WM_XBUTTONUP) {key=GET_XBUTTON_WPARAM(wparam)==XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2;down=message==WM_XBUTTONDOWN;}
    else if(listen_!=none && (message==WM_LBUTTONDOWN || message==WM_RBUTTONDOWN)) {stop_listening();return false;}
    if(!key)return false;
    const bool repeat=keyboard && down && (lparam&(LPARAM(1)<<30));

    if(listen_!=none) {
        if(!down || repeat || modifier_key(key))return true;
        const KeyChord chord{key,held_modifiers()};
        auto done=std::move(listen_done_);listen_=none;listen_done_={};
        if(!taken(key))taken_.push_back(key);
        if(keyboard)swallow_char_=true;
        if(done) {
            if(chord==KeyChord{VK_ESCAPE,0})done(std::nullopt);
            else if(chord==KeyChord{VK_BACK,0})done(KeyChord{});
            else done(chord);
        }
        return true;
    }

    if(!down) {
        bool took=false;
        for(auto& entry:actions_)
            if(entry.held && entry.chord.key==key) {entry.held=false;took=true;if(auto run=entry.run)run(false);}
        if(const auto it=std::find(taken_.begin(),taken_.end(),key);it!=taken_.end()) {taken_.erase(it);took=true;}
        return took;
    }
    if(repeat) {
        if(!taken(key))return false;
        swallow_char_=true;
        const auto h=match({key,held_modifiers()},live);
        if(h!=none && actions_[h].action.trigger==Trigger::repeat)if(auto run=actions_[h].run)run(true);
        return true;
    }
    const auto h=match({key,held_modifiers()},live);
    if(h==none)return false;
    if(!taken(key))taken_.push_back(key);
    if(keyboard)swallow_char_=true;
    if(actions_[h].action.trigger==Trigger::hold)actions_[h].held=true;
    if(auto run=actions_[h].run)run(true);
    return true;
}

bool Keymap::down(Handle h) const {
    if(h>=actions_.size() || !actions_[h].held)return false;
    return (GetAsyncKeyState(actions_[h].chord.key)&0x8000)!=0;
}

bool Keymap::taken(std::uint16_t key) const {return std::find(taken_.begin(),taken_.end(),key)!=taken_.end();}

void Keymap::release_all() {
    for(auto& entry:actions_)if(entry.held) {entry.held=false;if(auto run=entry.run)run(false);}
    taken_.clear();swallow_char_=false;
}

void Keymap::listen(Handle h,std::function<void(std::optional<KeyChord>)> done) {
    stop_listening();
    if(h>=actions_.size())return;
    listen_=h;listen_done_=std::move(done);
}

void Keymap::stop_listening() {
    if(listen_==none)return;
    auto done=std::move(listen_done_);listen_=none;listen_done_={};
    if(done)done(std::nullopt);
}

Keymap::Handle Keymap::bind(Handle h,KeyChord chord) {
    if(h>=actions_.size())return none;
    Handle stolen=none;
    const auto scope=effective(actions_[h].action.scope,chord);
    if(chord)
        for(Handle other=0;other<actions_.size();++other) {
            auto& entry=actions_[other];
            if(other==h || entry.chord!=chord || !overlap(scope,effective(entry.action.scope,chord)))continue;
            if(entry.held) {entry.held=false;if(auto run=entry.run)run(false);}
            entry.chord={};if(stolen==none)stolen=other;
        }
    auto& entry=actions_[h];
    if(entry.held) {entry.held=false;if(auto run=entry.run)run(false);}
    entry.chord=chord;
    save();++revision_;
    return stolen;
}

void Keymap::reset_all() {
    for(auto& entry:actions_) {
        if(entry.held) {entry.held=false;if(auto run=entry.run)run(false);}
        entry.chord=entry.action.fallback;
    }
    save();++revision_;
}

void Keymap::save() {
    for(const auto& entry:actions_) {
        if(entry.chord==entry.action.fallback)saved_.erase(entry.action.id);
        else saved_[entry.action.id]=key_text(entry.chord);
    }
    if(!loaded_)return;
    auto json=nlohmann::json::object();
    for(const auto& [id,text]:saved_)json[id]=text;
    UserPrefs::Save("keybindings",json);
}

}
