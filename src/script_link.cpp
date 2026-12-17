#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <shlobj.h>
#include "script_link.h"
#include "session.h"
#include "ui.h"
#include "user_prefs.h"
#include "version.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <iterator>
#include <regex>
#include <stdexcept>

namespace prism {
namespace {
using json=nlohmann::json;
using namespace std::chrono_literals;
constexpr int default_port=9020;
constexpr std::chrono::milliseconds watch_interval=250ms,handshake_limit=30s,burst_gap=1s;
// The methods offered, as system.listMethods names them.
const std::vector<std::string> methods{"language.syntax","language.syntax.cache","language.syntax.get","language.syntax.id","object.list",
    "script.list","script.subscribe","script.unsubscribe","system.getVersion","system.listMethods","system.ping","system.status"};

struct RpcError : std::runtime_error {int code;RpcError(int code,const std::string& message):std::runtime_error(message),code(code) {}};
RpcError invalid_params(const std::string& detail) {return {-32602,"Invalid params: "+detail};}
RpcError internal_error(const std::string& detail) {return {-32603,"Internal error: "+detail};}

std::string uuid_text(const session::Uuid& id) {
    char text[37];
    std::snprintf(text,sizeof text,"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        id[0],id[1],id[2],id[3],id[4],id[5],id[6],id[7],id[8],id[9],id[10],id[11],id[12],id[13],id[14],id[15]);
    return text;
}
std::filesystem::path utf8_path(std::string_view text) {return std::filesystem::path(std::u8string(text.begin(),text.end()));}
std::string path_text(const std::filesystem::path& path) {const auto text=path.u8string();return std::string(text.begin(),text.end());}
std::filesystem::path temp_directory() {
    wchar_t buffer[MAX_PATH+1];
    const auto length=GetTempPathW(MAX_PATH+1,buffer);
    if(!length || length>MAX_PATH)return {};
    return std::filesystem::path(std::wstring(buffer,length))/L"Prism"/L"scripts";
}
// The file's write time and size, folded together; 0 when it cannot be read.
std::uint64_t file_stamp(const std::filesystem::path& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if(!GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&data))return 0;
    const auto time=std::uint64_t(data.ftLastWriteTime.dwHighDateTime)<<32|data.ftLastWriteTime.dwLowDateTime;
    const auto size=std::uint64_t(data.nFileSizeHigh)<<32|data.nFileSizeLow;
    return (time*1000003ull^size)|1;
}
bool write_file(const std::filesystem::path& path,std::string_view text) {
    std::ofstream out(path,std::ios::binary|std::ios::trunc);
    out.write(text.data(),std::streamsize(text.size()));
    return bool(out);
}
std::optional<std::string> read_file(const std::filesystem::path& path) {
    std::ifstream in(path,std::ios::binary);
    if(!in)return std::nullopt;
    std::string text{std::istreambuf_iterator<char>(in),{}};
    if(in.bad())return std::nullopt;
    return text;
}
// As the editor holds text: no byte order mark, and lines ending in \n alone.
std::string normalized(std::string text) {
    if(text.starts_with("\xEF\xBB\xBF"))text.erase(0,3);
    std::string out;out.reserve(text.size());
    for(std::size_t i=0;i<text.size();++i)if(text[i]!='\r' || i+1>=text.size() || text[i+1]!='\n')out+=text[i];
    return out;
}
// The script's name in its file name: without the characters the reference viewer drops, nor control characters
// (Windows refuses them). The extension needs some name before the id.
std::string file_name_part(std::string_view name) {
    std::string out;
    for(const char c:name)if(std::string_view("<>:\"\\/|?*").find(c)==std::string_view::npos && static_cast<unsigned char>(c)>=32)out+=c;
    while(!out.empty() && (out.back()=='.' || out.back()==' '))out.pop_back();
    return out.empty() ? std::string("script") : out;
}
std::string trimmed(std::string_view text) {
    while(!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))text.remove_prefix(1);
    while(!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))text.remove_suffix(1);
    return std::string(text);
}
std::optional<int> number(const std::string& text) {
    int value=0;const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    return error==std::errc{} && end==text.data()+text.size() ? std::optional(value) : std::nullopt;
}
// VS Code's own program: `code` on the PATH is ...\Microsoft VS Code\bin\code.cmd beside ...\Microsoft VS Code\Code.exe;
// otherwise where its installers put it.
std::optional<std::filesystem::path> find_vscode() {
    std::error_code error;
    wchar_t found[4096];
    if(const auto length=SearchPathW(nullptr,L"code.cmd",nullptr,DWORD(std::size(found)),found,nullptr);length && length<std::size(found)) {
        const auto exe=std::filesystem::path(found).parent_path().parent_path()/L"Code.exe";
        if(std::filesystem::is_regular_file(exe,error))return exe;
    }
    for(const auto& folder:{FOLDERID_UserProgramFiles,FOLDERID_ProgramFiles}) {
        PWSTR path=nullptr;
        if(FAILED(SHGetKnownFolderPath(folder,KF_FLAG_DONT_VERIFY,nullptr,&path)))continue;
        const auto exe=std::filesystem::path(path)/L"Microsoft VS Code"/L"Code.exe";
        CoTaskMemFree(path);
        if(std::filesystem::is_regular_file(exe,error))return exe;
    }
    return std::nullopt;
}
bool launch(const std::filesystem::path& exe,const std::filesystem::path& file) {
    std::wstring command=L"\""+exe.wstring()+L"\" \""+file.wstring()+L"\"";
    STARTUPINFOW startup{};startup.cb=sizeof startup;
    PROCESS_INFORMATION process{};
    AllowSetForegroundWindow(ASFW_ANY);
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,nullptr,&startup,&process))return false;
    CloseHandle(process.hThread);CloseHandle(process.hProcess);
    return true;
}
// The compiler's lines as the extension's diagnostics, read as the reference viewer reads them: LSL's "(line, column) :
// LEVEL : message" counts from 0, Luau's "name:line: message" from 1 and has no column.
json diagnostics(const std::vector<std::string>& errors,bool luau) {
    static const std::regex lsl(R"(\((\d+), (\d+)\) : ([^:]+) : (.+))"),lua(R"(^([^:]*):([0-9]+):\s*(.*)$)");
    json out=json::array();
    for(const auto& raw:errors) {
        const auto line=trimmed(raw);
        std::smatch match;
        json entry{{"row",0},{"column",0},{"level","ERROR"},{"message",line}};
        if(luau) {
            if(std::regex_match(line,match,lua))if(const auto row=number(match[2].str())){entry["row"]=*row;entry["message"]=match[3].str();}
        } else {
            entry["format"]="lsl";
            if(std::regex_match(line,match,lsl)) {
                const auto row=number(match[1].str()),column=number(match[2].str());
                if(row && column)entry={{"row",*row+1},{"column",*column+1},{"level",trimmed(match[3].str())},{"message",match[4].str()},{"format","lsl"}};
            }
        }
        out.push_back(std::move(entry));
    }
    return out;
}
std::int64_t now_ms() {
    FILETIME time;GetSystemTimeAsFileTime(&time);
    const auto ticks=std::uint64_t(time.dwHighDateTime)<<32|time.dwLowDateTime;
    return std::int64_t((ticks-116444736000000000ull)/10000);
}
std::string lowercase(std::string text) {for(auto& c:text)if(c>='A' && c<='Z')c=char(c-'A'+'a');return text;}
const json& field(const json& object,const char* name) {
    static const json none;
    return object.is_object() && object.contains(name) ? object[name] : none;
}
std::string string_field(const json& object,const char* name) {
    const auto& value=field(object,name);
    return value.is_string() ? value.get<std::string>() : std::string();
}
}

std::string ScriptLink::script_id(const session::Uuid& object,const session::Uuid& item) {
    const auto text=uuid_text(object)+"_"+uuid_text(item);
    std::array<std::uint8_t,16> digest{};
    if(!BCRYPT_SUCCESS(BCryptHash(BCRYPT_MD5_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),ULONG(text.size()),digest.data(),ULONG(digest.size()))))return {};
    std::string hex;
    for(const auto byte:digest){char pair[3];std::snprintf(pair,sizeof pair,"%02x",byte);hex+=pair;}
    return hex;
}

ScriptLink::~ScriptLink() {
    unlink(true);
    if(ui_){ui_->script_editor().set_external_handler({});ui_->set_chat_observer({});}
    for(auto& [id,connection]:connections_) {
        std::error_code error;
        if(!connection.challenge_file.empty())std::filesystem::remove(connection.challenge_file,error);
        if(connection.ready)notify(id,"session.disconnect",{{"reason",0},{"message","The viewer is closing"}});
        server_.close(id,1001);
    }
    server_.stop();
}

bool ScriptLink::start() {
    if(server_.running())return true;
    const auto port=std::clamp(UserPrefs::Get("scripting.vscode_port",default_port),1024,65535);
    if(!server_.start(std::uint16_t(port))){std::cerr << "VS Code link: " << server_.error() << "\n";return false;}
    std::cerr << "VS Code link: listening on 127.0.0.1:" << port << "\n";
    return true;
}

bool ScriptLink::listen() {return start();}

void ScriptLink::update(session::Session* session,Ui& ui) {
    session_=session;ui_=&ui;
    if(!bound_) {
        bound_=true;
        ui.script_editor().set_external_handler([this](const ScriptDocument& document,const std::string& text,bool luau) {
            if(ui_)open(*ui_,document,text,luau);
        });
        ui.set_chat_observer([this](const session::LocalChat& line){chat(line);});
    }
    if(!server_.running())return;
    if(definitions_.update(session))notify_all("language.syntax.change",{{"id",uuid_text(definitions_.id())}});
    for(auto& event:server_.take()) {
        using Kind=LocalWebSocketServer::Event::Kind;
        if(event.kind==Kind::opened)opened(event.connection);
        else if(event.kind==Kind::message)handle(event.connection,event.text);
        else closed(event.connection);
    }
    const auto now=Clock::now();
    for(auto& [id,connection]:connections_)if(!connection.ready && connection.handshake && now-connection.opened>handshake_limit) {
        connection.handshake=0;
        notify(id,"session.disconnect",{{"reason",3},{"message","The handshake was not answered"}});
        server_.close(id);
    }
    watch(ui);
    if(burst_ && now-burst_->last>=burst_gap)flush_burst();
}

void ScriptLink::open(Ui& ui,const ScriptDocument& document,const std::string& text,bool luau) {
    auto& editor=ui.script_editor();
    if(!start()){editor.status(server_.error()+" Another viewer may have its VS Code link on.",-1);return;}
    const auto id=script_id(document.object,document.item);
    if(linked_ && (linked_->id!=id || linked_->luau!=luau))unlink(true);
    const auto directory=temp_directory();
    std::error_code error;
    std::filesystem::create_directories(directory,error);
    if(!linked_) {
        Linked link;link.document=document;link.id=id;link.luau=luau;
        link.file=directory/utf8_path("sl_script_"+file_name_part(document.name)+"_"+id+(luau ? ".luau" : ".lsl"));
        linked_=std::move(link);
        editor.set_external_copy({
            [this](const std::string& sent) { // a save from either side: VS Code's file follows the editor's
                if(!linked_ || sent==linked_->written)return;
                linked_->written=sent;
                write_file(linked_->file,sent.empty() ? std::string_view(" ") : std::string_view(sent));
                linked_->stamp=file_stamp(linked_->file);linked_->seen=0;
            },
            [this](const session::ScriptSave& result,bool running) {
                if(!linked_ || !linked_->connection)return;
                json params{{"script_id",linked_->id},{"success",result.saved && result.compiled},{"running",running}};
                if(!result.errors.empty())params["diagnostics"]=diagnostics(result.errors,linked_->luau);
                else if(!result.saved)params["diagnostics"]=json::array({json{{"row",0},{"column",0},{"level","ERROR"},
                    {"message",result.failure.empty() ? std::string("The script was not saved.") : result.failure}}});
                notify(linked_->connection,"script.compiled",params);
            },
            [this]{unlink(true);}});
    }
    // Clicked again: VS Code is given what the editor shows now, as the reference viewer writes it at each click.
    if(!linked_->stamp || text!=linked_->written) {
        if(!write_file(linked_->file,text.empty() ? std::string_view(" ") : std::string_view(text))) {
            editor.status("The script could not be written to "+path_text(directory)+".",-1);unlink(false);return;
        }
        linked_->written=text;linked_->stamp=file_stamp(linked_->file);linked_->seen=0;
    }
    if(const auto exe=find_vscode();exe && launch(*exe,linked_->file)){editor.status("Opened in VS Code.");return;}
    // No program found: the extension's own link opens it (it finds the file through script.list).
    const auto uri=L"vscode://lindenlab.sl-vscode-plugin/connect?port="+std::to_wstring(server_.port())+L"&script="+std::wstring(id.begin(),id.end());
    if(reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",uri.c_str(),nullptr,nullptr,SW_SHOWNORMAL))>32){editor.status("Opened in VS Code.");return;}
    editor.status("VS Code was not found. The script is at "+path_text(linked_->file),-1);
}

void ScriptLink::unlink(bool tell) {
    if(!linked_)return;
    auto link=std::move(*linked_);linked_.reset();
    if(ui_)ui_->script_editor().set_external_copy({});
    if(tell && link.connection)notify(link.connection,"script.unsubscribe",{{"script_id",link.id}});
    std::error_code error;
    std::filesystem::remove(link.file,error);
}

void ScriptLink::watch(Ui& ui) {
    if(!linked_)return;
    auto& editor=ui.script_editor();
    if(!editor.showing(linked_->document.object,linked_->document.item)){unlink(true);return;}
    if(linked_->save_waiting && editor.loaded() && !editor.saving()){linked_->save_waiting=false;editor.save();}
    const auto now=Clock::now();
    if(now-linked_->checked<watch_interval)return;
    linked_->checked=now;
    const auto stamp=file_stamp(linked_->file);
    if(!stamp || stamp==linked_->stamp){linked_->seen=0;return;}
    // Read once it has stayed the same for a check, so a save still being written is not taken half done.
    if(stamp!=linked_->seen){linked_->seen=stamp;return;}
    linked_->stamp=stamp;linked_->seen=0;
    auto read=read_file(linked_->file);
    if(!read)return;
    auto text=normalized(std::move(*read));
    if(text==linked_->written || !editor.loaded())return;
    linked_->written=text;
    // As the reference viewer does with a change from the external editor: shown, then saved and compiled.
    editor.replace_text(text);
    linked_->save_waiting=true; // saved at the next frame, outside whatever the editor is doing now
}

void ScriptLink::chat(const session::LocalChat& line) {
    // Script errors come on DEBUG_CHANNEL from the prim, headed "<object> [script:<name>] Script run-time error"; the
    // lines after it, from the same prim within a second, are its location and stack.
    if(line.source_type!=2 || line.type!=6)return;
    if(burst_ && burst_->source!=line.source)flush_burst();
    if(!linked_ || linked_->document.object==session::Uuid{} || line.source!=linked_->document.object)return;
    static const std::regex header(R"(^(.+?)\s+\[script:([^\]]+)\]\s+Script run-time error)");
    const auto first=trimmed(std::string_view(line.message).substr(0,line.message.find('\n')));
    std::smatch match;
    if(std::regex_match(first,match,header)) {
        flush_burst();
        if(match[2].str()==linked_->document.name)burst_=Burst{line.source,match[1].str(),line.message,Clock::now()};
        return;
    }
    if(burst_){burst_->text+="\n"+line.message;burst_->last=Clock::now();}
}

void ScriptLink::flush_burst() {
    if(!burst_)return;
    const auto burst=std::move(*burst_);burst_.reset();
    if(!linked_)return;
    std::vector<std::string> lines;
    for(std::size_t start=0;start<=burst.text.size();) {
        auto end=burst.text.find('\n',start);if(end==std::string::npos)end=burst.text.size();
        auto text=trimmed(std::string_view(burst.text).substr(start,end-start));
        if(!text.empty())lines.push_back(std::move(text));
        start=end+1;
    }
    // Where it happened, as the reference viewer reads it: LSL's "(line, column) : LEVEL : message" from 0, Luau's
    // "name:line: message"; otherwise the first line that says what went wrong.
    static const std::regex lsl(R"(\((\d+), (\d+)\) : ([^:]+) : (.+))"),lua(R"(^([^:]*):([0-9]+):\s*(.*)$)");
    std::string error;int row=0,column=0;bool located=false;
    for(const auto& text:lines) {
        std::smatch match;
        if(linked_->luau && std::regex_match(text,match,lua)) {
            if(const auto at=number(match[2].str())){row=*at;error=match[3].str();located=true;break;}
        } else if(!linked_->luau && std::regex_match(text,match,lsl)) {
            const auto at=number(match[1].str()),across=number(match[2].str());
            if(at && across){row=*at+1;column=*across+1;error=match[4].str();located=true;break;}
        }
    }
    if(!located && !linked_->luau)for(const auto& text:lines)if(text.find("Script run-time error")==std::string::npos){error=text;break;}
    const auto object=uuid_text(linked_->document.object),item=uuid_text(linked_->document.item);
    json stack=json::array();
    for(std::size_t i=1;i<lines.size();++i)stack.push_back(lines[i]);
    const json reference{{"root_id",object},{"prim_id",object},{"item_id",item},{"name",linked_->document.name},{"language",linked_->luau ? "luau" : "lsl"}};
    notify_all("runtime.error",{{"script_id",linked_->id},{"object_id",object},{"prim_id",object},{"item_id",item},{"object_name",burst.object_name},
        {"message",burst.text},{"error",error},{"line",row},{"column",column},{"stack",stack},{"channel","debug"},{"item",reference}});
}

void ScriptLink::opened(std::uint64_t id) {
    Connection connection;connection.opened=Clock::now();connection.handshake=++next_call_;
    // The challenge: a file only a program running as this user can read, holding a UUID it must send back.
    session::Uuid random{};
    BCryptGenRandom(nullptr,random.data(),ULONG(random.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG);
    random[6]=std::uint8_t((random[6]&0x0F)|0x40);random[8]=std::uint8_t((random[8]&0x3F)|0x80);
    connection.challenge=uuid_text(random);
    const auto directory=temp_directory();
    std::error_code error;
    std::filesystem::create_directories(directory,error);
    connection.challenge_file=directory/("sl_script_challenge_"+connection.challenge+".tmp");
    // Unlike the reference viewer, no challenge means no session: it is all that keeps other local users out.
    if(!write_file(connection.challenge_file,connection.challenge)) {
        std::cerr << "VS Code link: could not write the challenge file\n";
        server_.close(id,1011);return;
    }
    const auto agent=session_ ? session_->agent_id() : session::Uuid{};
    const json params{{"server_version","1.0.0"},{"protocol_version","1.0"},{"viewer_name","Prism"},{"viewer_version",version_text()},
        {"agent_id",uuid_text(agent)},{"agent_name",session_ ? session_->agent_name() : std::string()},
        {"challenge",path_text(connection.challenge_file)},{"languages",json::array({"lsl","luau"})},{"syntax_id",uuid_text(definitions_.id())},
        {"features",{{"live_sync",true},{"compilation",true},{"syntax_cache",true},{"commands",false},{"unified_diagnostics",true}}}};
    const auto call=connection.handshake;
    connections_[id]=std::move(connection);
    send(id,{{"jsonrpc","2.0"},{"id",call},{"method","session.handshake"},{"params",params}});
}

void ScriptLink::closed(std::uint64_t id) {
    const auto found=connections_.find(id);
    if(found==connections_.end())return;
    std::error_code error;
    if(!found->second.challenge_file.empty())std::filesystem::remove(found->second.challenge_file,error);
    connections_.erase(found);
    if(linked_ && linked_->connection==id)linked_->connection=0;
}

void ScriptLink::handle(std::uint64_t id,const std::string& text) {
    const auto found=connections_.find(id);
    if(found==connections_.end())return;
    auto& connection=found->second;
    const auto message=json::parse(text,nullptr,false);
    const auto fail=[&](const json& call,int code,const std::string& why) {
        send(id,{{"jsonrpc","2.0"},{"id",call},{"error",{{"code",code},{"message",why}}}});
    };
    if(message.is_discarded()){fail(nullptr,-32700,"Parse error");return;}
    if(message.is_array()){fail(nullptr,-32600,"Invalid Request: batches are not supported");return;}
    if(!message.is_object() || field(message,"jsonrpc")!="2.0"){fail(field(message,"id"),-32600,"Invalid Request");return;}
    const bool has_id=message.contains("id");
    if(!message.contains("method")) { // an answer to a call of ours: only the handshake is one
        if(!has_id || connection.ready || !connection.handshake || message["id"]!=connection.handshake)return;
        std::error_code error;
        if(!connection.challenge_file.empty())std::filesystem::remove(connection.challenge_file,error);
        connection.challenge_file.clear();connection.handshake=0;
        const auto& result=field(message,"result");
        if(!result.is_object() || lowercase(trimmed(string_field(result,"challenge_response")))!=connection.challenge) {
            std::cerr << "VS Code link: a client failed the challenge\n";
            notify(id,"session.disconnect",{{"reason",2},{"message",result.is_object() ? "Invalid challenge response" : "Handshake failed"}});
            server_.close(id);return;
        }
        connection.ready=true;
        notify(id,"session.ok");
        std::cerr << "VS Code link: " << string_field(result,"client_name") << " " << string_field(result,"client_version") << " connected\n";
        return;
    }
    if(!message["method"].is_string()){fail(field(message,"id"),-32600,"Invalid Request");return;}
    const auto method=message["method"].get<std::string>();
    const auto& params=field(message,"params");
    if(!has_id) { // a notification
        if(method=="session.disconnect")server_.close(id);
        return;
    }
    json reply{{"jsonrpc","2.0"},{"id",message["id"]}};
    try {reply["result"]=request(id,connection,method,params);}
    catch(const RpcError& error){reply["error"]={{"code",error.code},{"message",error.what()}};}
    catch(const std::exception& error){reply["error"]={{"code",-32603},{"message",std::string("Internal error: ")+error.what()}};}
    send(id,reply);
}

json ScriptLink::request(std::uint64_t id,Connection& connection,const std::string& method,const json& params) {
    if(method=="system.ping") {
        json result{{"pong","pong"},{"server_time",now_ms()}};
        if(params.is_object() && params.contains("timestamp"))result["timestamp"]=params["timestamp"];
        return result;
    }
    if(method=="system.getVersion")return {{"client_name","Prism"},{"client_version",version_text()}};
    if(method=="system.status")return {{"status","OK"}};
    if(method=="system.listMethods")return methods;
    if(std::find(methods.begin(),methods.end(),method)==methods.end())throw RpcError(-32601,"Method not found: "+method);
    if(!connection.ready)throw RpcError(-32002,"Authentication required");
    if(method=="language.syntax.id")return {{"id",uuid_text(definitions_.id())}};
    if(method=="language.syntax") {
        const auto kind=string_field(params,"kind");
        if(kind.empty())throw invalid_params("No syntax category specified");
        if(kind!="defs.lsl" && kind!="defs.lua")throw invalid_params("Unknown syntax category requested");
        throw internal_error("Syntax definitions are unavailable"); // the extension reads the files instead
    }
    if(method=="language.syntax.cache")return {{"files",definitions_.files()},{"success",true}};
    if(method=="language.syntax.get") {
        const auto name=string_field(params,"filename");
        if(name.empty())throw invalid_params("No filename specified");
        const auto names=definitions_.files();
        if(std::find(names.begin(),names.end(),name)==names.end())throw invalid_params("Requested syntax cache file not found");
        const bool as_json=field(params,"as_json").is_boolean() && field(params,"as_json").get<bool>();
        const auto content=definitions_.read(name);
        if(!content)throw internal_error(as_json ? "Failed to load and format syntax cache file." : "Failed to load syntax cache file");
        if(!as_json)return {{"content",*content},{"success",true}};
        auto parsed=json::parse(*content,nullptr,false); // JSON files only: the LLSD ones are not turned into JSON here
        if(parsed.is_discarded())throw internal_error("Failed to load and format syntax cache file.");
        return {{"content",std::move(parsed)},{"success",true}};
    }
    if(method=="script.subscribe") {
        const auto script=string_field(params,"script_id");
        int status=0;
        if(!linked_ || linked_->id!=script)status=2;
        else if(!ui_ || !ui_->script_editor().showing(linked_->document.object,linked_->document.item)){unlink(false);status=1;}
        else if(linked_->connection && linked_->connection!=id && connections_.contains(linked_->connection))status=3;
        static constexpr const char* messages[]{"OK","Invalid editor handle","No subscription found for script","Script already subscribed","Internal server error"};
        json result{{"script_id",script},{"success",status==0},{"status",status},{"message",messages[status]}};
        if(status==0) {
            linked_->connection=id;
            // The Contents tab opens the root prim's scripts, so the prim is the root; a script in the agent's inventory has none.
            result["object_id"]=uuid_text(linked_->document.object);result["root_id"]=uuid_text(linked_->document.object);
            result["item_id"]=uuid_text(linked_->document.item);
        }
        return result;
    }
    if(method=="script.unsubscribe") {
        if(linked_ && linked_->id==string_field(params,"script_id") && linked_->connection==id)linked_->connection=0;
        return nullptr;
    }
    if(method=="script.list") {
        json ids=json::array();
        if(linked_)ids.push_back(linked_->id);
        return {{"temp_dir",path_text(temp_directory())},{"script_ids",ids},{"success",true}};
    }
    if(method=="object.list")return {{"objects",json::array()}}; // the object explorer is not offered
    throw RpcError(-32601,"Method not found: "+method);
}

void ScriptLink::send(std::uint64_t connection,const json& message) {
    server_.send(connection,message.dump(-1,' ',false,json::error_handler_t::replace));
}

void ScriptLink::notify(std::uint64_t connection,const std::string& method,json params) {
    json message{{"jsonrpc","2.0"},{"method",method}};
    if(!params.is_null())message["params"]=std::move(params);
    send(connection,message);
}

void ScriptLink::notify_all(const std::string& method,const json& params) {
    for(const auto& [id,connection]:connections_)if(connection.ready)notify(id,method,params);
}

}
