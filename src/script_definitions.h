#pragma once
// The region's script definitions, for the VS Code link (script_link.h). Linden Lab's ScriptDefinitions capability gives
// the LSL and Luau keyword lists and the files Luau tooling reads (secondlife.d.luau, secondlife.docs.json,
// secondlife_selene.yml), under the id SimulatorFeatures calls LSLSyntaxId. As the reference viewer keeps them, each id's
// files are fetched once into %LOCALAPPDATA%\Prism\cache\syntax_<id>; a region whose id is already there costs only its
// SimulatorFeatures. Unlike the reference viewer, nothing is fetched until the VS Code link is in use.
#include "session_messages.h"
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace prism {
namespace session { class Session; class HttpsUrl; }

class ScriptDefinitions {
public:
    ScriptDefinitions()=default;
    ~ScriptDefinitions();
    ScriptDefinitions(const ScriptDefinitions&)=delete;
    ScriptDefinitions& operator=(const ScriptDefinitions&)=delete;
    // Once a frame: notices the agent's region changing and looks at its definitions on a thread. True when the id
    // changed (its files are then in the cache, if the region offered any).
    bool update(session::Session*);
    const session::Uuid& id() const {return id_;} // null until a region names one
    std::vector<std::string> files() const;       // the file names in the cache for id()
    std::optional<std::string> read(std::string_view name) const; // one of files(), whole
private:
    std::shared_ptr<const session::HttpsUrl> features_,definitions_;
    std::jthread thread_;
    std::mutex mutex_;
    std::optional<session::Uuid> found_; // the thread's answer, under mutex_
    session::Uuid id_{};
};

// The files in a ScriptDefinitions reply ({"files":{name:value}}), each with the bytes to keep: a binary as itself, a
// string as its text, and LLSD (the keyword lists) as LLSD XML. Names that are not plain file names are left out; empty
// when the reply is not one.
std::vector<std::pair<std::string,std::string>> read_script_definitions(std::string_view llsd_xml);
// LSLSyntaxId from a SimulatorFeatures reply.
std::optional<session::Uuid> read_syntax_id(std::string_view llsd_xml);

}
