#pragma once
// Agent control (doc/mcp-server.md): a named pipe, \\.\pipe\prism-agent-<pid>, through which the MCP bridge
// (tools/prism_mcp.py) drives the viewer. Off unless the Dev menu or --agent-control turns it on. A request is one line
// of JSON, {"id","method","params"}; each reply is one line, {"id","result"} or {"id","error":{"code","message"}}, in any
// order. On connecting the viewer first sends {"hello":{...}}. The pipe thread only reads, parses and writes: requests
// are served on the application thread by serve(), once a frame, so handlers may touch anything the frame loop does.
#include <nlohmann/json.hpp>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace prism {
// Thrown by a handler, or by its wait, to answer with an error. Codes: invalid, unknown_method, offline, busy, timeout,
// not_found, refused, failed.
struct AgentError : std::runtime_error {
    std::string code;
    AgentError(std::string code,const std::string& message):std::runtime_error(message),code(std::move(code)) {}
};
// A handler's answer: a result now, or a wait polled once a frame until it gives one. A wait still unanswered at its
// deadline (60 s when not set) answers "timeout", with what `last` reports, when set.
struct AgentReply {
    nlohmann::json result;
    std::function<std::optional<nlohmann::json>()> wait;
    std::chrono::steady_clock::time_point deadline{};
    std::function<nlohmann::json()> last;
};
using AgentHandler=std::function<AgentReply(const nlohmann::json& params)>;

class AgentControl {
public:
    static constexpr int protocol=1;
    AgentControl()=default;
    ~AgentControl();
    AgentControl(const AgentControl&)=delete;
    AgentControl& operator=(const AgentControl&)=delete;
    // Application thread.
    void handle(std::string method,AgentHandler handler) {handlers_[std::move(method)]=std::move(handler);}
    // Told of each request as serve() takes it, before its handler runs.
    std::function<void(std::string_view method)> observe;
    void set_enabled(bool enabled);
    bool enabled() const {return enabled_;}
    bool connected() const {return connected_.load(std::memory_order_acquire);}
    // Why the pipe could not be opened (its name taken, say); empty while it works.
    std::string error() const {std::lock_guard lock(mutex_);return error_;}
    // Once a frame: serves the requests that came in and polls the waits. Disabled, it returns at once.
    void serve();
    // The frame intervals serve() saw over the last `seconds` (up to 30), in milliseconds.
    struct Frames {std::size_t count=0;double seconds=0,fps=0,median_ms=0,p99_ms=0,max_ms=0;};
    Frames frames(double seconds) const;
    // Requests served since the viewer started, and frames served since it was enabled.
    std::uint64_t requests() const {return requests_;}
    std::uint64_t frame() const {return frame_;}
    static std::wstring pipe_name();
private:
    struct Request {std::uint64_t connection=0;nlohmann::json id;std::string method;nlohmann::json params;};
    struct Pending {std::uint64_t connection=0;nlohmann::json id;AgentReply reply;};
    struct Outgoing {std::uint64_t connection=0;std::string line;};
    void run();
    void answer(std::uint64_t connection,const nlohmann::json& id,nlohmann::json body);
    std::map<std::string,AgentHandler,std::less<>> handlers_;
    bool enabled_=false;
    std::atomic_bool connected_=false,arrived_=false;
    std::atomic<std::uint64_t> connection_=0;
    mutable std::mutex mutex_; // inbox_, outbox_, error_
    std::deque<Request> inbox_;
    std::deque<Outgoing> outbox_;
    std::string error_;
    std::vector<Pending> pending_;
    void* stop_=nullptr; // events (HANDLE): the pipe thread is to end; replies are waiting in outbox_
    void* send_=nullptr;
    std::thread thread_;
    std::deque<std::pair<std::chrono::steady_clock::time_point,float>> intervals_;
    std::chrono::steady_clock::time_point last_frame_{};
    std::uint64_t requests_=0,frame_=0;
};
}
