#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#include "agent_control.h"
#include "io_counters.h"
#include <algorithm>
#include <iostream>

namespace prism {
namespace {
std::string utf8(const std::wstring& text) {
    if(text.empty())return {};
    const int size=WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);
    std::string out(std::size_t(std::max(size,0)),'\0');
    WideCharToMultiByte(CP_UTF8,0,text.data(),int(text.size()),out.data(),size,nullptr,nullptr);
    return out;
}
// Full access for the user running the viewer and nobody else (a pipe's default DACL lets Everyone read).
PSECURITY_DESCRIPTOR user_only() {
    HANDLE token=nullptr;
    if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return nullptr;
    DWORD size=0;GetTokenInformation(token,TokenUser,nullptr,0,&size);
    std::vector<std::byte> buffer(size);
    PSECURITY_DESCRIPTOR descriptor=nullptr;LPWSTR sid=nullptr;
    if(size && GetTokenInformation(token,TokenUser,buffer.data(),size,&size) &&
       ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid,&sid)) {
        const std::wstring sddl=L"D:P(A;;GA;;;"+std::wstring(sid)+L")";
        if(!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(),SDDL_REVISION_1,&descriptor,nullptr))descriptor=nullptr;
        LocalFree(sid);
    }
    CloseHandle(token);
    return descriptor;
}
}

std::wstring AgentControl::pipe_name() {return L"\\\\.\\pipe\\prism-agent-"+std::to_wstring(GetCurrentProcessId());}

AgentControl::~AgentControl() {set_enabled(false);}

void AgentControl::set_enabled(bool enabled) {
    if(enabled==enabled_)return;
    enabled_=enabled;
    if(enabled) {
        {std::lock_guard lock(mutex_);error_.clear();}
        stop_=CreateEventW(nullptr,TRUE,FALSE,nullptr);send_=CreateEventW(nullptr,FALSE,FALSE,nullptr);
        last_frame_={};intervals_.clear();
        thread_=std::thread([this]{run();});
        return;
    }
    SetEvent(stop_);
    if(thread_.joinable())thread_.join();
    CloseHandle(stop_);CloseHandle(send_);stop_=send_=nullptr;
    std::lock_guard lock(mutex_);
    inbox_.clear();outbox_.clear();pending_.clear();arrived_=false;connected_=false;++connection_;
}

void AgentControl::answer(std::uint64_t connection,const nlohmann::json& id,nlohmann::json body) {
    body["id"]=id;
    {std::lock_guard lock(mutex_);outbox_.push_back({connection,body.dump(-1,' ',false,nlohmann::json::error_handler_t::replace)+"\n"});}
    SetEvent(send_);
}

void AgentControl::serve() {
    if(!enabled_)return;
    using Clock=std::chrono::steady_clock;
    const auto now=Clock::now();
    ++frame_;
    if(last_frame_!=Clock::time_point{}) {
        intervals_.emplace_back(now,std::chrono::duration<float,std::milli>(now-last_frame_).count());
        while(intervals_.size()>8192 || now-intervals_.front().first>std::chrono::seconds(30))intervals_.pop_front();
    }
    last_frame_=now;
    if(!arrived_.load(std::memory_order_acquire) && pending_.empty())return;
    const auto current=connection_.load(std::memory_order_acquire);
    std::deque<Request> requests;
    if(arrived_.exchange(false,std::memory_order_acq_rel)) {std::lock_guard lock(mutex_);requests.swap(inbox_);}
    const auto error=[](const std::string& code,const std::string& message) {
        return nlohmann::json{{"error",{{"code",code},{"message",message}}}};
    };
    for(auto& request:requests) {
        if(request.connection!=current)continue;
        ++requests_;
        if(observe)observe(request.method);
        const auto handler=handlers_.find(request.method);
        if(handler==handlers_.end()) {answer(current,request.id,error("unknown_method","No method "+request.method));continue;}
        try {
            auto reply=handler->second(request.params);
            if(!reply.wait) {answer(current,request.id,{{"result",std::move(reply.result)}});continue;}
            if(reply.deadline==Clock::time_point{})reply.deadline=now+std::chrono::seconds(60);
            pending_.push_back({current,std::move(request.id),std::move(reply)});
        }
        catch(const AgentError& e) {answer(current,request.id,error(e.code,e.what()));}
        catch(const std::exception& e) {answer(current,request.id,error("failed",e.what()));}
    }
    for(auto it=pending_.begin();it!=pending_.end();) {
        if(it->connection!=current) {it=pending_.erase(it);continue;}
        std::optional<nlohmann::json> body;
        try {
            if(auto result=it->reply.wait())body=nlohmann::json{{"result",std::move(*result)}};
            else if(now>=it->reply.deadline) {
                body=error("timeout","Gave up waiting");
                if(it->reply.last)(*body)["error"]["last"]=it->reply.last();
            }
        }
        catch(const AgentError& e) {body=error(e.code,e.what());}
        catch(const std::exception& e) {body=error("failed",e.what());}
        if(!body) {++it;continue;}
        answer(it->connection,it->id,std::move(*body));
        it=pending_.erase(it);
    }
}

AgentControl::Frames AgentControl::frames(double seconds) const {
    Frames out;
    if(intervals_.empty())return out;
    seconds=std::clamp(seconds,.1,30.);
    const auto since=intervals_.back().first-std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
    std::vector<float> ms;double total=0;
    for(auto it=intervals_.rbegin();it!=intervals_.rend() && it->first>=since;++it) {ms.push_back(it->second);total+=it->second;}
    if(ms.empty())return out;
    std::sort(ms.begin(),ms.end());
    out.count=ms.size();out.seconds=total/1000.;out.fps=total>0 ? double(ms.size())*1000./total : 0;
    out.median_ms=ms[ms.size()/2];out.p99_ms=ms[std::min(ms.size()-1,ms.size()*99/100)];out.max_ms=ms.back();
    return out;
}

void AgentControl::run() {
    counters::name_thread("Agent control");
    const auto fail=[&](const std::string& message) {
        {std::lock_guard lock(mutex_);error_=message;}
        std::cerr << "Agent control: " << message << '\n';
    };
    const auto descriptor=user_only();
    if(!descriptor) {fail("could not make the pipe's security descriptor");return;}
    SECURITY_ATTRIBUTES security{sizeof(security),descriptor,FALSE};
    const HANDLE stop=stop_,send=send_;
    const HANDLE reading=CreateEventW(nullptr,TRUE,FALSE,nullptr),writing=CreateEventW(nullptr,TRUE,FALSE,nullptr);
    wchar_t executable[32768];const auto length=GetModuleFileNameW(nullptr,executable,32768);
    const auto hello=nlohmann::json{{"hello",{{"protocol",protocol},{"pid",GetCurrentProcessId()},
        {"exe",utf8(std::wstring(executable,length))}}}}.dump()+"\n";
    const auto stopped=[&]{return WaitForSingleObject(stop,0)==WAIT_OBJECT_0;};
    // Waits for an overlapped operation; false when it failed or the thread is to stop (the operation is then cancelled).
    const auto finish=[&](HANDLE pipe,OVERLAPPED& io,DWORD& bytes) {
        const HANDLE wait[2]{stop,io.hEvent};
        if(WaitForMultipleObjects(2,wait,FALSE,INFINITE)!=WAIT_OBJECT_0+1) {
            CancelIoEx(pipe,&io);GetOverlappedResult(pipe,&io,&bytes,TRUE);return false;
        }
        return GetOverlappedResult(pipe,&io,&bytes,FALSE)!=FALSE;
    };
    const auto write=[&](HANDLE pipe,const std::string& line) {
        OVERLAPPED io{};io.hEvent=writing;ResetEvent(writing);DWORD bytes=0;
        if(!WriteFile(pipe,line.data(),DWORD(line.size()),nullptr,&io) && GetLastError()!=ERROR_IO_PENDING)return false;
        return finish(pipe,io,bytes) && bytes==line.size();
    };
    const auto name=pipe_name();
    while(!stopped()) {
        const HANDLE pipe=CreateNamedPipeW(name.c_str(),PIPE_ACCESS_DUPLEX|FILE_FLAG_OVERLAPPED|FILE_FLAG_FIRST_PIPE_INSTANCE,
            PIPE_TYPE_BYTE|PIPE_READMODE_BYTE|PIPE_WAIT|PIPE_REJECT_REMOTE_CLIENTS,1,1<<16,1<<16,0,&security);
        if(pipe==INVALID_HANDLE_VALUE) {fail("could not open "+utf8(name)+" (error "+std::to_string(GetLastError())+")");break;}
        OVERLAPPED io{};io.hEvent=reading;ResetEvent(reading);DWORD bytes=0;
        bool attached=ConnectNamedPipe(pipe,&io)!=FALSE;
        if(!attached) {
            const auto code=GetLastError();
            attached=code==ERROR_PIPE_CONNECTED || (code==ERROR_IO_PENDING && finish(pipe,io,bytes));
        }
        if(attached) {
            const auto connection=connection_.fetch_add(1,std::memory_order_acq_rel)+1;
            connected_.store(true,std::memory_order_release);
            std::string incoming;std::vector<char> buffer(1<<16);bool live=write(pipe,hello),pending=false;
            OVERLAPPED read{};read.hEvent=reading;
            while(live) {
                if(!pending) {
                    ResetEvent(reading);
                    if(!ReadFile(pipe,buffer.data(),DWORD(buffer.size()),nullptr,&read) && GetLastError()!=ERROR_IO_PENDING)break;
                    pending=true;
                }
                const HANDLE wait[3]{stop,reading,send};
                const auto woke=WaitForMultipleObjects(3,wait,FALSE,INFINITE);
                if(woke==WAIT_OBJECT_0+1) {
                    pending=false;
                    if(!GetOverlappedResult(pipe,&read,&bytes,FALSE))break;
                    incoming.append(buffer.data(),bytes);
                    std::size_t start=0;
                    for(std::size_t end;(end=incoming.find('\n',start))!=std::string::npos;start=end+1) {
                        auto line=std::string_view(incoming).substr(start,end-start);
                        if(!line.empty() && line.back()=='\r')line.remove_suffix(1);
                        if(line.find_first_not_of(" \t")==std::string_view::npos)continue;
                        auto message=nlohmann::json::parse(line,nullptr,false);
                        if(message.is_discarded() || !message.is_object() || !message.contains("method") || !message["method"].is_string()) {
                            live=write(pipe,nlohmann::json{{"id",message.is_object() && message.contains("id") ? message["id"] : nlohmann::json()},
                                {"error",{{"code","invalid"},{"message","Expected {\"id\",\"method\",\"params\"} on one line"}}}}.dump()+"\n");
                            if(!live)break;
                            continue;
                        }
                        Request request{connection,message.value("id",nlohmann::json()),message["method"].get<std::string>(),
                                        message.value("params",nlohmann::json::object())};
                        {std::lock_guard lock(mutex_);inbox_.push_back(std::move(request));}
                        arrived_.store(true,std::memory_order_release);
                    }
                    incoming.erase(0,start);
                    if(incoming.size()>(1u<<20)) {
                        incoming.clear();
                        live=write(pipe,R"({"id":null,"error":{"code":"invalid","message":"Line longer than 1 MB"}})" "\n");
                    }
                }
                else if(woke==WAIT_OBJECT_0+2) {
                    std::deque<Outgoing> lines;
                    {std::lock_guard lock(mutex_);lines.swap(outbox_);}
                    for(const auto& line:lines)if(line.connection==connection && !(live=write(pipe,line.line)))break;
                }
                else break;
            }
            if(pending) {CancelIoEx(pipe,&read);GetOverlappedResult(pipe,&read,&bytes,TRUE);}
            connected_.store(false,std::memory_order_release);
            // Requests and waits of this connection are dropped by serve(): their connection is no longer current.
            connection_.fetch_add(1,std::memory_order_acq_rel);
            DisconnectNamedPipe(pipe);
        }
        CloseHandle(pipe);
    }
    CloseHandle(reading);CloseHandle(writing);LocalFree(descriptor);
}
}
