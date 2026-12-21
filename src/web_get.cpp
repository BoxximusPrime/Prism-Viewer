#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "web_get.h"
#include "session_http.h"

#include <windows.h>
#include <winhttp.h>

namespace prism {

void WebGet::close()
{
    std::lock_guard lock(mutex_);
    closing_=true;
    if (request_) { WinHttpCloseHandle(static_cast<HINTERNET>(request_)); request_=nullptr; }
}

std::optional<std::string> WebGet::get(const wchar_t* host,const wchar_t* path,std::size_t limit)
{
    struct Handle { HINTERNET value=nullptr; ~Handle() { if (value) WinHttpCloseHandle(value); } };
    Handle session{WinHttpOpen(session::user_agent().c_str(),WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
    if (!session.value) return std::nullopt;
    WinHttpSetTimeouts(session.value,6000,6000,6000,8000);
    Handle connection{WinHttpConnect(session.value,host,INTERNET_DEFAULT_HTTPS_PORT,0)};
    if (!connection.value) return std::nullopt;
    const wchar_t* accept[]{L"application/json",L"text/plain",nullptr};
    HINTERNET request=WinHttpOpenRequest(connection.value,L"GET",path,nullptr,WINHTTP_NO_REFERER,accept,WINHTTP_FLAG_SECURE);
    if (!request) return std::nullopt;
    {
        std::lock_guard lock(mutex_);
        if (closing_) { WinHttpCloseHandle(request); return std::nullopt; }
        request_=request;
    }
    // close() may have closed the request meanwhile; every call on it then fails and this returns nothing.
    std::optional<std::string> body;
    DWORD disabled=WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION | WINHTTP_DISABLE_REDIRECTS;
    DWORD status=0,size=sizeof(status);
    if (WinHttpSetOption(request,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled)) &&
        WinHttpSendRequest(request,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0) && WinHttpReceiveResponse(request,nullptr) &&
        WinHttpQueryHeaders(request,WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&size,WINHTTP_NO_HEADER_INDEX) &&
        status==200) {
        std::string received; bool complete=false;
        for (;;) {
            char buffer[8192]; DWORD count=0;
            if (!WinHttpReadData(request,buffer,sizeof(buffer),&count)) break;
            if (!count) { complete=true; break; }
            if (count>limit-received.size()) break;
            received.append(buffer,count);
        }
        if (complete) body=std::move(received);
    }
    std::lock_guard lock(mutex_);
    if (request_) { WinHttpCloseHandle(request); request_=nullptr; }
    return body;
}

}
