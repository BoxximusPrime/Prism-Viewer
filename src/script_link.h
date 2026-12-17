#pragma once
// The VS Code link (doc/vscode-link.md): the script editor's VS Code button, speaking Linden Lab's external editor
// protocol as their viewer does (doc/external-editor-json-rpc.md in the reference viewer), so their VS Code extension
// (lindenlab.sl-vscode-plugin) works unchanged. JSON-RPC 2.0 over a WebSocket on 127.0.0.1:9020, opened at the first
// click. The script goes to VS Code as %TEMP%\Prism\scripts\sl_script_<name>_<md5 of prim_item>.lsl (or .luau); the
// extension writes its saves (after its own #include and #define) back into that file, and the viewer saves and
// compiles them and answers with the compiler's errors (script.compiled). A runtime error from the script follows it
// (runtime.error). The region's script definitions (script_definitions.h) go to the extension's Luau tooling.
// Only the live-sync half of the protocol: the object explorer (object.*) is not offered.
#include "local_websocket.h"
#include "script_definitions.h"
#include "session_messages.h"
#include "ui_script_editor.h"
#include <nlohmann/json.hpp>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace prism {
class Ui;
namespace session { class Session; }

class ScriptLink {
public:
    ScriptLink()=default;
    ~ScriptLink();
    ScriptLink(const ScriptLink&)=delete;
    ScriptLink& operator=(const ScriptLink&)=delete;
    // Once a frame, on the application thread. The first call binds the script editor's VS Code button.
    void update(session::Session*,Ui&);
    // Listens without a script (Dev, for checking the protocol offline). False, with error(), when the port is taken.
    bool listen();
    const std::string& error() const {return server_.error();}
    // The script ids (md5 of "<prim>_<item>") as the protocol and the file names spell them.
    static std::string script_id(const session::Uuid& object,const session::Uuid& item);
private:
    using Clock=std::chrono::steady_clock;
    struct Connection {
        bool ready=false;                 // the handshake answered and session.ok sent
        std::int64_t handshake=0;         // the id of the session.handshake call
        std::string challenge;            // the UUID in the challenge file
        std::filesystem::path challenge_file;
        Clock::time_point opened{};
    };
    // The script open in VS Code: the editor's, while it shows it.
    struct Linked {
        ScriptDocument document;
        std::string id;
        std::filesystem::path file;
        bool luau=false;
        std::uint64_t connection=0;       // subscribed with script.subscribe; 0 when none is
        std::string written;              // what the file held when last written or read
        std::uint64_t stamp=0,seen=0;     // the file's write time and size, hashed; seen: changed and not yet read
        Clock::time_point checked{};
        bool save_waiting=false;          // VS Code's text is in the editor, to be saved when its save is done
    };
    // A runtime error from the linked script, gathered from the chat lines that carry it.
    struct Burst {session::Uuid source{};std::string object_name,text;Clock::time_point last{};};
    bool start();
    void open(Ui&,const ScriptDocument&,const std::string& text,bool luau);
    void unlink(bool tell);
    void watch(Ui&);
    void chat(const session::LocalChat&);
    void flush_burst();
    void handle(std::uint64_t connection,const std::string& text);
    nlohmann::json request(std::uint64_t connection,Connection&,const std::string& method,const nlohmann::json& params);
    void opened(std::uint64_t connection);
    void closed(std::uint64_t connection);
    void send(std::uint64_t connection,const nlohmann::json&);
    void notify(std::uint64_t connection,const std::string& method,nlohmann::json params=nullptr);
    void notify_all(const std::string& method,const nlohmann::json& params);
    LocalWebSocketServer server_;
    ScriptDefinitions definitions_;
    std::map<std::uint64_t,Connection> connections_;
    std::optional<Linked> linked_;
    std::optional<Burst> burst_;
    std::int64_t next_call_=0;
    session::Session* session_=nullptr;
    Ui* ui_=nullptr;
    bool bound_=false;
};

}
