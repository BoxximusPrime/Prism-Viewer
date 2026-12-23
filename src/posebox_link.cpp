#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include "posebox_link.h"
#include "pose_studio.h"
#include "ui.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <optional>
#include <vector>

namespace prism {
namespace {
constexpr std::uint16_t port=17635;
constexpr std::size_t max_line=32768,max_joints=160;

std::string_view word(std::string_view& text) {
    const auto first=text.find_first_not_of(" \r");if(first==text.npos){text={};return {};}
    text.remove_prefix(first);
    const auto out=text.substr(0,text.find_first_of(" \r"));text.remove_prefix(out.size());return out;
}
template<class T> bool number(std::string_view& text,T& out) {
    const auto w=word(text);const auto parsed=std::from_chars(w.data(),w.data()+w.size(),out);
    return !w.empty() && parsed.ec==std::errc{} && parsed.ptr==w.data()+w.size();
}
// "POSE <count>", then for each joint its name, its rotation in its parent (x y z w) and, in version 2, 0 or 1 and
// the position in its parent that goes with a 1. A joint without one keeps the avatar's own position.
std::optional<std::vector<pose::Studio::Linked>> read_pose(std::string_view text,int version,const pose::Studio& studio) {
    std::size_t count=0;
    if(word(text)!="POSE" || !number(text,count) || count==0 || count>max_joints)return std::nullopt;
    std::vector<pose::Studio::Linked> out;out.reserve(count);
    std::vector<bool> seen(studio.joints());
    for(std::size_t i=0;i<count;++i) {
        pose::Studio::Linked joint;joint.joint=studio.find(word(text));
        if(!studio.listed(joint.joint) || seen[joint.joint])return std::nullopt;
        seen[joint.joint]=true;
        float norm=0;
        for(auto& v:joint.rotation){if(!number(text,v) || !std::isfinite(v))return std::nullopt;norm+=v*v;}
        if(!(std::abs(norm-1)<=.001f))return std::nullopt;
        int positioned=0;
        if(version>=2 && (!number(text,positioned) || positioned<0 || positioned>1))return std::nullopt;
        if(positioned) {
            pose::Vec3 p;for(auto& v:p)if(!number(text,v) || !(std::abs(v)<=5))return std::nullopt;
            joint.position=p;
        }
        out.push_back(joint);
    }
    return word(text).empty() ? std::optional(std::move(out)) : std::nullopt;
}
bool would_block() {return WSAGetLastError()==WSAEWOULDBLOCK;}
}

PoseBoxLink::~PoseBoxLink() {
    drop();
    if(listener_!=no_socket)closesocket(SOCKET(listener_));
    if(winsock_)WSACleanup();
}

void PoseBoxLink::listen() {
    const auto now=Clock::now();
    if(now<next_listen_)return;
    next_listen_=now+std::chrono::seconds(5); // the port is another viewer's: ask again later
    if(!winsock_) {WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data)!=0)return;winsock_=true;}
    const SOCKET socket=::socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if(socket==INVALID_SOCKET)return;
    BOOL exclusive=TRUE;setsockopt(socket,SOL_SOCKET,SO_EXCLUSIVEADDRUSE,reinterpret_cast<const char*>(&exclusive),sizeof exclusive);
    sockaddr_in address{};address.sin_family=AF_INET;address.sin_port=htons(port);address.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    u_long nonblocking=1;
    if(bind(socket,reinterpret_cast<const sockaddr*>(&address),sizeof address)==SOCKET_ERROR || ::listen(socket,4)==SOCKET_ERROR ||
       ioctlsocket(socket,FIONBIO,&nonblocking)==SOCKET_ERROR){closesocket(socket);return;}
    listener_=std::uintptr_t(socket);
}
void PoseBoxLink::accept() {
    // Four times a second is soon enough to notice a click in another program.
    const auto now=Clock::now();
    if(now<next_accept_)return;
    next_accept_=now+std::chrono::milliseconds(250);
    const SOCKET socket=::accept(SOCKET(listener_),nullptr,nullptr);
    if(socket==INVALID_SOCKET)return;
    u_long nonblocking=1;ioctlsocket(socket,FIONBIO,&nonblocking);
    if(client_!=no_socket) {
        // Its greeting is read first: closing over unread input would reset the connection before the answer arrives.
        char greeting[256];recv(socket,greeting,sizeof greeting,0);
        ::send(socket,"BUSY\n",5,0);shutdown(socket,SD_SEND);closesocket(socket);return;
    }
    BOOL no_delay=TRUE;setsockopt(socket,IPPROTO_TCP,TCP_NODELAY,reinterpret_cast<const char*>(&no_delay),sizeof no_delay);
    client_=std::uintptr_t(socket);state_=State::greeting;heard_=now;
}
void PoseBoxLink::drop() {
    if(client_!=no_socket)closesocket(SOCKET(client_));
    client_=no_socket;state_=State::greeting;answer_=Answer::none;input_.clear();output_.clear();pose_.clear();code_.clear();
}
void PoseBoxLink::finish(const char* reply) {
    if(client_==no_socket || state_==State::closing)return;
    output_+=reply;state_=State::closing;heard_=Clock::now();
}
void PoseBoxLink::flush() {
    if(client_==no_socket)return;
    if(!output_.empty()) {
        const int sent=::send(SOCKET(client_),output_.data(),int(output_.size()),0);
        if(sent>0)output_.erase(0,std::size_t(sent));
        else if(!would_block()){drop();return;}
    }
    if(state_==State::closing && output_.empty()){shutdown(SOCKET(client_),SD_SEND);drop();}
}
void PoseBoxLink::line(std::string_view text,pose::Studio& studio) {
    if(state_==State::greeting) {
        // "POSER-LINK <version> <six digits>". A web page's request fails here.
        if(text.size()!=19 || !text.starts_with("POSER-LINK ") || (text[11]!='1' && text[11]!='2') || text[12]!=' ' ||
           !std::all_of(text.begin()+13,text.end(),[](char c){return c>='0' && c<='9';})){finish("ERROR\n");return;}
        if(studio.wants_skeleton()){finish("BUSY\n");return;}
        version_=text[11]-'0';code_=text.substr(13);state_=State::requested;output_+="WAIT\n";heard_=Clock::now();
        return;
    }
    if(state_!=State::live){finish("ERROR\n");return;}
    heard_=Clock::now();
    if(output_.empty())output_="OK\n";
    // The same pose again is poseBOX saying it is still there.
    if(text==pose_)return;
    const auto joints=read_pose(text,version_,studio);
    if(!joints){finish("ERROR\n");return;}
    pose_=text;studio.apply_link(*joints);
}
void PoseBoxLink::read(pose::Studio& studio) {
    for(int reads=0;client_!=no_socket && state_!=State::closing && reads<8;++reads) {
        char buffer[8192];
        const int size=recv(SOCKET(client_),buffer,sizeof buffer,0);
        if(size==0 || (size<0 && !would_block())){drop();return;}
        if(size<0)break;
        input_.append(buffer,std::size_t(size));
        std::size_t start=0;
        for(std::size_t end;state_!=State::closing && (end=input_.find('\n',start))!=std::string::npos;start=end+1) {
            if(end-start>max_line){finish("ERROR\n");break;}
            line(std::string_view(input_).substr(start,end-start),studio);
        }
        input_.erase(0,start);
        if(input_.size()>max_line){drop();return;}
    }
}

bool PoseBoxLink::accept_offline(Ui& ui) {
    if(!asked_)return false;
    ui.close_object_delete();answer_=Answer::accepted;return true;
}
void PoseBoxLink::update(pose::Studio& studio,Ui& ui,bool available) {
    if(available) {
        if(listener_==no_socket)listen();
        if(listener_!=no_socket)accept();
    } else if(listener_!=no_socket) {
        closesocket(SOCKET(listener_));listener_=no_socket;finish("STOP\n");
    }
    if(client_!=no_socket) {
        // Stopped in Pose studio or the menu, or the avatar changed skeleton or left.
        if(posing_ && !studio.linked()){posing_=false;finish(state_==State::live ? "STOP\n" : "BUSY\n");}
        read(studio);
        if(state_==State::requested && !ui.object_delete_open()) {
            answer_=Answer::none;
            if(ui.confirm_action("poseBOX","Let poseBOX pose your avatar? Its code should be "+code_+".","Accept",
                [this]{asked_=false;answer_=Answer::accepted;},[this]{asked_=false;answer_=Answer::declined;})){asked_=true;state_=State::asking;}
        } else if(state_==State::asking && answer_==Answer::declined)finish("REJECT\n");
        else if(state_==State::asking && answer_==Answer::accepted) {
            if(studio.wants_skeleton())finish("BUSY\n");
            else {studio.start(true);posing_=true;state_=State::starting;heard_=Clock::now();}
        }
        if(state_==State::starting && studio.active()){state_=State::live;output_+="READY\n";heard_=Clock::now();}
        const auto quiet=Clock::now()-heard_;
        const auto limit=std::chrono::seconds(state_==State::closing ? 1 : state_==State::greeting ? 3 : state_==State::live || state_==State::starting ? 10 : 120);
        if(client_!=no_socket && quiet>limit)drop();
        flush();
    }
    // The connection went: its question is withdrawn and the avatar is let go.
    if(asked_ && state_!=State::asking)ui.close_object_delete();
    if(posing_ && state_!=State::starting && state_!=State::live){posing_=false;if(studio.linked())studio.stop();}
}
}
