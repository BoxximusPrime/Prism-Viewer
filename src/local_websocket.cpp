#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include "local_websocket.h"
#include "io_counters.h"
#include <algorithm>
#include <array>
#include <iostream>
#include <map>
#include <string_view>

namespace prism {
namespace {
constexpr std::size_t max_header=16*1024,max_message=8*1024*1024,max_connections=16;

std::string base64(const std::uint8_t* data,std::size_t size) {
    static constexpr char digits[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;out.reserve((size+2)/3*4);
    for(std::size_t i=0;i<size;i+=3) {
        const std::uint32_t chunk=std::uint32_t(data[i])<<16 | (i+1<size ? std::uint32_t(data[i+1])<<8 : 0u) | (i+2<size ? std::uint32_t(data[i+2]) : 0u);
        out+=digits[chunk>>18&63];out+=digits[chunk>>12&63];
        out+=i+1<size ? digits[chunk>>6&63] : '=';out+=i+2<size ? digits[chunk&63] : '=';
    }
    return out;
}
// Sec-WebSocket-Accept: the key and the protocol's GUID, SHA-1, base64.
std::string accept_key(std::string_view key) {
    std::string text(key);text+="258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    std::array<std::uint8_t,20> digest{};
    if(!BCRYPT_SUCCESS(BCryptHash(BCRYPT_SHA1_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(text.data()),ULONG(text.size()),digest.data(),ULONG(digest.size()))))return {};
    return base64(digest.data(),digest.size());
}
std::string_view trim(std::string_view text) {
    while(!text.empty() && (text.front()==' ' || text.front()=='\t'))text.remove_prefix(1);
    while(!text.empty() && (text.back()==' ' || text.back()=='\t'))text.remove_suffix(1);
    return text;
}
std::string lower(std::string_view text) {std::string out(text);for(auto& c:out)if(c>='A' && c<='Z')c=char(c-'A'+'a');return out;}
// The upgrade request's verdict: 101 with the key, 403 for a web page, 400 for anything else.
struct Upgrade {int status=400;std::string key;};
Upgrade read_upgrade(std::string_view head) {
    const auto line_end=head.find("\r\n");
    const auto line=head.substr(0,line_end);
    if(!line.starts_with("GET ") || !line.ends_with(" HTTP/1.1"))return {};
    bool upgrade=false,connection=false,version=false,origin=false;std::string key;
    for(std::size_t at=line_end==std::string_view::npos ? head.size() : line_end+2;at<head.size();) {
        auto end=head.find("\r\n",at);if(end==std::string_view::npos)end=head.size();
        const auto field=head.substr(at,end-at);at=end+2;
        const auto colon=field.find(':');if(colon==std::string_view::npos)continue;
        const auto name=lower(trim(field.substr(0,colon)));const auto value=trim(field.substr(colon+1));
        if(name=="upgrade")upgrade=lower(value).find("websocket")!=std::string::npos;
        else if(name=="connection")connection=lower(value).find("upgrade")!=std::string::npos;
        else if(name=="sec-websocket-version")version=value=="13";
        else if(name=="sec-websocket-key")key=std::string(value);
        else if(name=="origin")origin=true;
    }
    if(origin)return {403,{}};
    if(!upgrade || !connection || !version || key.size()!=24)return {};
    return {101,std::move(key)};
}
std::string frame(std::uint8_t opcode,std::string_view payload) {
    std::string out;out.reserve(payload.size()+10);
    out+=char(0x80|opcode);
    if(payload.size()<126)out+=char(payload.size());
    else if(payload.size()<65536){out+=char(126);out+=char(payload.size()>>8);out+=char(payload.size()&0xff);}
    else{out+=char(127);for(int shift=56;shift>=0;shift-=8)out+=char(std::uint64_t(payload.size())>>shift&0xff);}
    out+=payload;
    return out;
}
std::string close_frame(std::uint16_t code) {const char body[2]{char(code>>8),char(code&0xff)};return frame(0x8,std::string_view(body,2));}
std::uintptr_t listen_on(int family,std::uint16_t port,int& error) {
    const SOCKET socket=::socket(family,SOCK_STREAM,IPPROTO_TCP);
    if(socket==INVALID_SOCKET){error=WSAGetLastError();return std::uintptr_t(INVALID_SOCKET);}
    // Exclusive: no other program can bind the port beside it while it is ours.
    BOOL exclusive=TRUE;setsockopt(socket,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof exclusive);
    int bound=SOCKET_ERROR;
    if(family==AF_INET) {
        sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(port);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
        bound=bind(socket,reinterpret_cast<const sockaddr*>(&address),sizeof address);
    } else {
        DWORD only=TRUE;setsockopt(socket,IPPROTO_IPV6,IPV6_V6ONLY,reinterpret_cast<const char*>(&only),sizeof only);
        sockaddr_in6 address{};address.sin6_family=AF_INET6;address.sin6_port=htons(port);address.sin6_addr=in6addr_loopback;
        bound=bind(socket,reinterpret_cast<const sockaddr*>(&address),sizeof address);
    }
    if(bound==SOCKET_ERROR || listen(socket,8)==SOCKET_ERROR){error=WSAGetLastError();closesocket(socket);return std::uintptr_t(INVALID_SOCKET);}
    return std::uintptr_t(socket);
}
}

LocalWebSocketServer::~LocalWebSocketServer() {stop();}

bool LocalWebSocketServer::start(std::uint16_t port) {
    if(running())return true;
    error_.clear();
    WSADATA data{};
    if(WSAStartup(MAKEWORD(2,2),&data)!=0){error_="Windows sockets are unavailable.";return false;}
    int error=0;
    const auto ipv4=listen_on(AF_INET,port,error);
    if(SOCKET(ipv4)==INVALID_SOCKET) {
        error_=error==WSAEADDRINUSE || error==WSAEACCES ? "Port "+std::to_string(port)+" is in use." : "Port "+std::to_string(port)+" could not be opened (error "+std::to_string(error)+").";
        WSACleanup();return false;
    }
    // "localhost" may resolve to ::1 first; a machine without IPv6 just has the one.
    const auto ipv6=listen_on(AF_INET6,port,error);
    wake_=WSACreateEvent();
    {std::lock_guard lock(mutex_);stopping_=false;inbox_.clear();outbox_.clear();}
    port_=port;
    thread_=std::thread([this,ipv4,ipv6]{run(ipv4,ipv6);});
    return true;
}

void LocalWebSocketServer::stop() {
    if(!running())return;
    {std::lock_guard lock(mutex_);stopping_=true;}
    WSASetEvent(wake_);
    thread_.join();
    WSACloseEvent(wake_);wake_=nullptr;
    WSACleanup();
    std::lock_guard lock(mutex_);inbox_.clear();outbox_.clear();
}

std::vector<LocalWebSocketServer::Event> LocalWebSocketServer::take() {
    std::lock_guard lock(mutex_);
    return std::exchange(inbox_,{});
}

void LocalWebSocketServer::send(std::uint64_t connection,std::string text) {
    if(!running())return;
    {std::lock_guard lock(mutex_);outbox_.push_back({connection,std::move(text)});}
    WSASetEvent(wake_);
}

void LocalWebSocketServer::close(std::uint64_t connection,std::uint16_t code) {
    if(!running())return;
    {std::lock_guard lock(mutex_);outbox_.push_back({connection,{},true,code});}
    WSASetEvent(wake_);
}

void LocalWebSocketServer::run(std::uintptr_t ipv4,std::uintptr_t ipv6) {
    counters::name_thread("VS Code link");
    struct Listener {SOCKET socket=INVALID_SOCKET;WSAEVENT event=WSA_INVALID_EVENT;};
    std::vector<Listener> listeners;
    for(const auto handle:{ipv4,ipv6})if(SOCKET(handle)!=INVALID_SOCKET) {
        Listener listener{SOCKET(handle),WSACreateEvent()};
        WSAEventSelect(listener.socket,listener.event,FD_ACCEPT);
        listeners.push_back(listener);
    }
    struct Connection {
        SOCKET socket=INVALID_SOCKET;WSAEVENT event=WSA_INVALID_EVENT;
        std::string in,out,message;
        bool open=false;       // upgraded
        bool closing=false;    // closes once `out` has gone
        bool in_message=false; // a fragmented text message has more to come
    };
    std::map<std::uint64_t,Connection> connections;
    std::uint64_t next=0;
    std::vector<Event> events;
    const auto fail=[](Connection& c,std::uint16_t code){c.out+=close_frame(code);c.closing=true;c.in.clear();};
    // Reads whatever arrived and acts on it; false when the peer has gone.
    const auto read=[](Connection& c) {
        char buffer[65536];
        for(;;) {
            const int got=recv(c.socket,buffer,int(sizeof buffer),0);
            if(got==0)return false;
            if(got<0)return WSAGetLastError()==WSAEWOULDBLOCK;
            if(!c.closing)c.in.append(buffer,std::size_t(got));
            if(!c.open && c.in.size()>max_header)return false;
        }
    };
    const auto process=[&](std::uint64_t id,Connection& c) {
        if(!c.open && !c.closing) {
            const auto end=c.in.find("\r\n\r\n");
            if(end==std::string::npos)return;
            const auto upgrade=read_upgrade(std::string_view(c.in).substr(0,end+2));
            c.in.erase(0,end+4);
            if(upgrade.status!=101) {
                c.out+=upgrade.status==403 ? "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n"
                                           : "HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
                c.closing=true;c.in.clear();return;
            }
            c.out+="HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: "+accept_key(upgrade.key)+"\r\n\r\n";
            c.open=true;events.push_back({Event::Kind::opened,id,{}});
        }
        while(c.open && !c.closing && c.in.size()>=2) {
            const auto* b=reinterpret_cast<const std::uint8_t*>(c.in.data());
            const bool fin=b[0]&0x80,masked=b[1]&0x80;const int opcode=b[0]&0x0f;
            // Frames from a client are masked, and no extension was agreed.
            if((b[0]&0x70) || !masked){fail(c,1002);return;}
            std::uint64_t length=b[1]&0x7f;std::size_t at=2;
            if(length==126){if(c.in.size()<4)return;length=std::uint64_t(b[2])<<8|b[3];at=4;}
            else if(length==127){if(c.in.size()<10)return;length=0;for(int i=0;i<8;++i)length=length<<8|b[2+i];at=10;}
            if(length>max_message){fail(c,1009);return;}
            if(c.in.size()<at+4+length)return;
            const std::uint8_t mask[4]{b[at],b[at+1],b[at+2],b[at+3]};at+=4;
            std::string payload(c.in.data()+at,std::size_t(length));
            for(std::size_t i=0;i<payload.size();++i)payload[i]=char(payload[i]^mask[i&3]);
            c.in.erase(0,at+std::size_t(length));
            if(opcode>=8) {
                if(!fin || length>125){fail(c,1002);return;}
                if(opcode==8) { // answered with the same code, then closed
                    const std::uint16_t code=payload.size()>=2 ? std::uint16_t(std::uint8_t(payload[0])<<8|std::uint8_t(payload[1])) : std::uint16_t(1000);
                    c.out+=close_frame(code==1005 || code==1006 || code==1015 ? 1000 : code);c.closing=true;c.in.clear();return;
                }
                if(opcode==9){c.out+=frame(0xA,payload);continue;}
                if(opcode==10)continue;
                fail(c,1002);return;
            }
            if(opcode==1) {
                if(c.in_message){fail(c,1002);return;}
                c.message=std::move(payload);
            } else if(opcode==0) {
                if(!c.in_message){fail(c,1002);return;}
                if(c.message.size()+payload.size()>max_message){fail(c,1009);return;}
                c.message+=payload;
            } else {fail(c,1003);return;} // binary: text only
            c.in_message=!fin;
            if(!c.in_message)events.push_back({Event::Kind::message,id,std::exchange(c.message,{})});
        }
    };
    // Sends what it can; false when the connection failed.
    const auto flush=[](Connection& c) {
        while(!c.out.empty()) {
            const int sent=::send(c.socket,c.out.data(),int(std::min<std::size_t>(c.out.size(),1<<20)),0);
            if(sent==SOCKET_ERROR)return WSAGetLastError()==WSAEWOULDBLOCK;
            c.out.erase(0,std::size_t(sent));
        }
        return true;
    };
    const auto drop=[&](std::map<std::uint64_t,Connection>::iterator it) {
        auto& c=it->second;
        closesocket(c.socket);WSACloseEvent(c.event);
        if(c.open)events.push_back({Event::Kind::closed,it->first,{}});
        return connections.erase(it);
    };
    for(;;) {
        std::vector<WSAEVENT> waits{WSAEVENT(wake_)};
        for(const auto& listener:listeners)waits.push_back(listener.event);
        for(const auto& [id,c]:connections)waits.push_back(c.event);
        if(WSAWaitForMultipleEvents(DWORD(waits.size()),waits.data(),FALSE,WSA_INFINITE,FALSE)==WSA_WAIT_FAILED)break;
        WSAResetEvent(WSAEVENT(wake_));
        std::deque<Outgoing> outgoing;bool stop=false;
        {std::lock_guard lock(mutex_);outgoing.swap(outbox_);stop=stopping_;}
        if(stop)break;
        for(auto& message:outgoing) {
            const auto it=connections.find(message.connection);
            if(it==connections.end() || !it->second.open || it->second.closing)continue;
            if(message.close){it->second.out+=close_frame(message.code);it->second.closing=true;it->second.in.clear();}
            else it->second.out+=frame(0x1,message.text);
        }
        for(const auto& listener:listeners) {
            WSANETWORKEVENTS happened{};
            if(WSAEnumNetworkEvents(listener.socket,listener.event,&happened)!=0 || !(happened.lNetworkEvents&FD_ACCEPT))continue;
            for(;;) {
                const SOCKET socket=accept(listener.socket,nullptr,nullptr);
                if(socket==INVALID_SOCKET)break;
                if(connections.size()>=max_connections){closesocket(socket);continue;}
                Connection c;c.socket=socket;c.event=WSACreateEvent();
                WSAEventSelect(socket,c.event,FD_READ|FD_WRITE|FD_CLOSE);
                BOOL nodelay=TRUE;setsockopt(socket,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&nodelay),sizeof nodelay);
                connections.emplace(++next,std::move(c));
            }
        }
        for(auto it=connections.begin();it!=connections.end();) {
            auto& c=it->second;
            WSANETWORKEVENTS happened{};
            bool live=WSAEnumNetworkEvents(c.socket,c.event,&happened)==0;
            if(live && (happened.lNetworkEvents&(FD_READ|FD_CLOSE)))live=read(c);
            if(live)process(it->first,c);
            if(live)live=flush(c);
            if(!live || (c.closing && c.out.empty())){if(live)shutdown(c.socket,SD_SEND);it=drop(it);continue;}
            ++it;
        }
        if(!events.empty()) {
            std::lock_guard lock(mutex_);
            for(auto& event:events)inbox_.push_back(std::move(event));
            events.clear();
        }
    }
    // Going: each open connection is told so, if its socket takes it at once.
    for(auto& [id,c]:connections) {
        if(c.open){const auto bye=close_frame(1001);::send(c.socket,bye.data(),int(bye.size()),0);}
        closesocket(c.socket);WSACloseEvent(c.event);
    }
    for(const auto& listener:listeners){closesocket(listener.socket);WSACloseEvent(listener.event);}
}

}
