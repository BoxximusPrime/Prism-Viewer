#pragma once
// A WebSocket server for programs on this machine (RFC 6455): it listens on the loopback addresses only, carries text
// messages only, and refuses an upgrade that has an Origin header with 403, as the reference viewer does: browsers always
// send one, so a web page cannot reach it. One thread accepts, reads, frames and writes for every connection; the
// application thread takes what came in with take() and answers with send().
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace prism {

class LocalWebSocketServer {
public:
    struct Event {
        enum class Kind : std::uint8_t {opened,message,closed} kind=Kind::message;
        std::uint64_t connection=0;
        std::string text; // message: the whole text message
    };
    LocalWebSocketServer()=default;
    ~LocalWebSocketServer();
    LocalWebSocketServer(const LocalWebSocketServer&)=delete;
    LocalWebSocketServer& operator=(const LocalWebSocketServer&)=delete;
    // Listens on 127.0.0.1 and, where it can, [::1]. False, with error(), when 127.0.0.1:port cannot be had.
    bool start(std::uint16_t port);
    void stop();
    bool running() const {return thread_.joinable();}
    std::uint16_t port() const {return port_;}
    const std::string& error() const {return error_;}
    // What happened since the last call, in order.
    std::vector<Event> take();
    void send(std::uint64_t connection,std::string text);
    // Sends a close frame and closes the connection once it has gone.
    void close(std::uint64_t connection,std::uint16_t code=1000);
private:
    struct Outgoing {std::uint64_t connection=0;std::string text;bool close=false;std::uint16_t code=1000;};
    void run(std::uintptr_t ipv4,std::uintptr_t ipv6);
    std::thread thread_;
    std::uint16_t port_=0;
    std::string error_;
    std::mutex mutex_; // inbox_, outbox_, stopping_
    std::vector<Event> inbox_;
    std::deque<Outgoing> outbox_;
    bool stopping_=false;
    void* wake_=nullptr; // WSAEVENT: outbox_ has something, or the thread is to stop
};

}
