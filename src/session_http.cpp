#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "session_http.h"
#include <windows.h>
#include <winhttp.h>
#include "io_counters.h"
#include "version.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace prism::session {
std::wstring user_agent() {
    std::wstring agent=L"Prism/";for(const char* c=version_text();*c;++c)agent+=wchar_t(*c);
    return agent;
}
namespace {
constexpr std::size_t limit = 2 * 1024 * 1024;

void wipe(std::vector<std::uint8_t>& bytes) { if (!bytes.empty()) SecureZeroMemory(bytes.data(),bytes.size()); }

struct Internet {
    HINTERNET handle = nullptr;
    ~Internet() { if (handle) WinHttpCloseHandle(handle); }
};

struct State {
    std::mutex mutex;
    std::condition_variable changed;
    DWORD completion = 0, count = 0, error = 0;
    bool closing = false, secure_failure = false;
    std::vector<std::uint8_t> request, read, response;
    ~State() { wipe(request); wipe(read); wipe(response); }
};

struct CallbackContext { std::shared_ptr<State> state; };

void CALLBACK status_callback(HINTERNET, DWORD_PTR context, DWORD status, void* information, DWORD length)
{
    auto* holder = reinterpret_cast<CallbackContext*>(context);
    if (!holder) return;
    auto state = holder->state;
    {
        std::lock_guard lock(state->mutex);
        if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) state->closing = true;
        else if (status == WINHTTP_CALLBACK_STATUS_SECURE_FAILURE) state->secure_failure = true;
        else if (status == WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE || status == WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE ||
                 status == WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE || status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE ||
                 status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
            state->completion = status;
            state->count = status == WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE && information && length == sizeof(DWORD)
                         ? *static_cast<DWORD*>(information) : (status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE ? length : 0);
            if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR && information && length == sizeof(WINHTTP_ASYNC_RESULT))
                state->error = static_cast<WINHTTP_ASYNC_RESULT*>(information)->dwError;
        }
    }
    state->changed.notify_all();
    if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) delete holder;
}

struct Request {
    HINTERNET handle = nullptr;
    std::shared_ptr<State> state;
    bool callback_installed = false;
    CallbackContext* context = nullptr;
    ~Request() {
        if (!handle) return;
        WinHttpCloseHandle(handle);
        if (callback_installed) {
            std::unique_lock lock(state->mutex);
            state->changed.wait_for(lock,std::chrono::seconds(5),[&] { return state->closing; });
        } else delete context;
    }
};

HttpError wait_for(const std::shared_ptr<State>& state, DWORD expected, std::stop_token stop,
                   std::chrono::steady_clock::time_point deadline, std::uint32_t* native_error)
{
    std::stop_callback wake(stop,[state] {
        { std::lock_guard lock(state->mutex); }
        state->changed.notify_all();
    });
    std::unique_lock lock(state->mutex);
    if (!state->changed.wait_until(lock,deadline,[&] { return state->completion != 0 || stop.stop_requested(); })) return HttpError::timeout;
    if (stop.stop_requested()) return HttpError::cancelled;
    if (state->completion == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) {
        *native_error = state->error;
        return state->secure_failure ? HttpError::tls : HttpError::network;
    }
    return state->completion == expected ? HttpError::none : HttpError::network;
}

void prepare(const std::shared_ptr<State>& state)
{
    std::lock_guard lock(state->mutex);
    state->completion = 0; state->count = 0; state->error = 0;
}

bool started(BOOL result) { return result || GetLastError() == ERROR_IO_PENDING; }
}

HttpsUrl::~HttpsUrl() { if (!path_.empty()) SecureZeroMemory(path_.data(),path_.size()*sizeof(wchar_t)); }
HttpsUrl& HttpsUrl::operator=(HttpsUrl&& other) noexcept
{
    if (this != &other) {
        if (!path_.empty()) SecureZeroMemory(path_.data(),path_.size()*sizeof(wchar_t));
        host_ = std::move(other.host_); path_ = std::move(other.path_); port_ = other.port_;
    }
    return *this;
}
MeshEndpoint::~MeshEndpoint() { if (!path_.empty()) SecureZeroMemory(path_.data(),path_.size()*sizeof(wchar_t)); }
MeshEndpoint& MeshEndpoint::operator=(MeshEndpoint&& other) noexcept
{
    if (this != &other) {
        if (!path_.empty()) SecureZeroMemory(path_.data(),path_.size()*sizeof(wchar_t));
        host_=std::move(other.host_); path_=std::move(other.path_); port_=other.port_; secure_=other.secure_;
    }
    return *this;
}
HttpResult::~HttpResult() { wipe(body); }
HttpResult& HttpResult::operator=(HttpResult&& other) noexcept
{
    if (this != &other) { wipe(body); body = std::move(other.body); error = other.error; status = other.status; native_error = other.native_error; range_error = other.range_error; total_bytes = other.total_bytes; from_cache = other.from_cache; }
    return *this;
}

std::optional<HttpsUrl> parse_https_url(std::wstring_view url)
{
    if (url.empty() || url.size() > 8192 || std::any_of(url.begin(),url.end(),[](wchar_t c) { return c <= 32 || c == 127 || c == L'#'; }))
        return std::nullopt;
    URL_COMPONENTSW parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength = DWORD(-1);
    parts.dwUserNameLength = parts.dwPasswordLength = DWORD(-1);
    if (!WinHttpCrackUrl(url.data(),DWORD(url.size()),0,&parts) || parts.nScheme != INTERNET_SCHEME_HTTPS ||
        !parts.dwHostNameLength || parts.dwUserNameLength || parts.dwPasswordLength || !parts.nPort) return std::nullopt;
    HttpsUrl result;
    result.host_.assign(parts.lpszHostName,parts.dwHostNameLength);
    if (!std::all_of(result.host_.begin(),result.host_.end(),[](wchar_t c) {
        return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'.' || c == L'-';
    })) return std::nullopt;
    std::transform(result.host_.begin(),result.host_.end(),result.host_.begin(),[](wchar_t c) { return c >= L'A' && c <= L'Z' ? c + (L'a'-L'A') : c; });
    if (parts.dwUrlPathLength) result.path_.assign(parts.lpszUrlPath,parts.dwUrlPathLength);
    else result.path_ = L"/";
    if (parts.dwExtraInfoLength) result.path_.append(parts.lpszExtraInfo,parts.dwExtraInfoLength);
    if (result.path_.empty() || result.path_.front() != L'/') return std::nullopt;
    result.port_ = parts.nPort;
    return result;
}

bool same_authority(const HttpsUrl& first, const HttpsUrl& second)
{
    return first.port() == second.port() && first.host() == second.host();
}

std::optional<MeshEndpoint> mesh_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id)
{
    if (base.host_.empty() || base.path_.empty() || !std::any_of(id.begin(),id.end(),[](auto b) { return b!=0; })) return std::nullopt;
    MeshEndpoint result; result.host_=base.host_; result.path_=base.path_; result.port_=base.port_; result.secure_=base.secure_;
    if (result.path_.find(L'?') != std::wstring::npos) result.path_ += L"&mesh_id=";
    else { if (result.path_.back()!=L'/') result.path_ += L'/'; result.path_ += L"?mesh_id="; }
    constexpr wchar_t digits[]=L"0123456789abcdef";
    for (std::size_t i=0;i<id.size();++i) {
        if (i==4 || i==6 || i==8 || i==10) result.path_ += L'-';
        result.path_ += digits[id[i]>>4]; result.path_ += digits[id[i]&15];
    }
    if (result.path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> texture_url(const MeshEndpoint& base, const std::array<std::uint8_t,16>& id)
{
    auto result=mesh_url(base,id);
    if (!result) return std::nullopt;
    // mesh_url appended the fixed-size UUID and mesh_id field; preserve any
    // existing capability query without interpreting or logging it.
    result->path_.replace(result->path_.size()-36-8,8,L"texture_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> material_url(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id)
{
    auto result=mesh_url(base,id); if (!result) return std::nullopt;
    result->path_.replace(result->path_.size()-36-8,8,L"material_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> animation_url(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id)
{
    auto result=mesh_url(base,id); if (!result) return std::nullopt;
    result->path_.replace(result->path_.size()-36-8,8,L"animatn_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> gesture_url(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id)
{
    auto result=mesh_url(base,id); if (!result) return std::nullopt;
    result->path_.replace(result->path_.size()-36-8,8,L"gesture_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> sound_url(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id)
{
    auto result=mesh_url(base,id); if (!result) return std::nullopt;
    result->path_.replace(result->path_.size()-36-8,8,L"sound_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> landmark_url(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id)
{
    auto result=mesh_url(base,id); if (!result) return std::nullopt;
    result->path_.replace(result->path_.size()-36-8,8,L"landmark_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> wearable_url(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id,bool bodypart)
{
    auto result=mesh_url(base,id); if (!result) return std::nullopt;
    result->path_.replace(result->path_.size()-36-8,8,bodypart?L"bodypart_id=":L"clothing_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

std::optional<MeshEndpoint> settings_url(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id)
{
    auto result=mesh_url(base,id); if (!result) return std::nullopt;
    result->path_.replace(result->path_.size()-36-8,8,L"settings_id=");
    if (result->path_.size()>8192) return std::nullopt;
    return result;
}

bool content_range(std::wstring_view value, std::uint64_t offset, std::size_t length,
                   std::uint64_t& returned, std::uint64_t& total)
{
    if (!value.starts_with(L"bytes ") || !length || value.size()>128) return false;
    std::string ascii; ascii.reserve(value.size());
    for (auto c:value) { if (c>127) return false; ascii.push_back(char(c)); }
    const auto dash=ascii.find('-',6), slash=ascii.find('/',dash==std::string::npos?0:dash+1);
    if (dash==std::string::npos || slash==std::string::npos) return false;
    auto parse=[](std::string_view text,std::uint64_t& out) {
        if (text.empty()) return false;
        const auto r=std::from_chars(text.data(),text.data()+text.size(),out);
        return r.ec==std::errc{} && r.ptr==text.data()+text.size();
    };
    std::uint64_t first,last;
    if (!parse(std::string_view(ascii).substr(6,dash-6),first) ||
        !parse(std::string_view(ascii).substr(dash+1,slash-dash-1),last) ||
        !parse(std::string_view(ascii).substr(slash+1),total) || first!=offset || last<first || last>=total ||
        last-first>=length) return false;
    returned=last-first+1;
    return returned==length || last+1==total;
}

std::optional<HttpsUrl> parse_https_url_utf8(std::string_view url)
{
    if (url.empty() || url.size() > 8192 || !std::all_of(url.begin(),url.end(),[](unsigned char c) { return c >= 33 && c < 127; }))
        return std::nullopt;
    std::wstring wide(url.begin(),url.end());
    auto result = parse_https_url(wide);
    SecureZeroMemory(wide.data(),wide.size()*sizeof(wchar_t));
    return result;
}

std::optional<MeshEndpoint> parse_mesh_capability_utf8(std::string_view url)
{
    if (url.empty() || url.size() > 8192 || !std::all_of(url.begin(),url.end(),[](unsigned char c) { return c >= 33 && c < 127 && c != '#'; }))
        return std::nullopt;
    std::wstring wide(url.begin(),url.end());
    URL_COMPONENTSW parts{}; parts.dwStructSize=sizeof(parts);
    parts.dwSchemeLength=parts.dwHostNameLength=parts.dwUrlPathLength=parts.dwExtraInfoLength=DWORD(-1);
    parts.dwUserNameLength=parts.dwPasswordLength=DWORD(-1);
    const bool valid=WinHttpCrackUrl(wide.data(),DWORD(wide.size()),0,&parts) &&
        (parts.nScheme==INTERNET_SCHEME_HTTP || parts.nScheme==INTERNET_SCHEME_HTTPS) &&
        parts.dwHostNameLength && !parts.dwUserNameLength && !parts.dwPasswordLength && parts.nPort;
    std::optional<MeshEndpoint> result;
    if (valid) {
        MeshEndpoint endpoint; endpoint.host_.assign(parts.lpszHostName,parts.dwHostNameLength);
        if (std::all_of(endpoint.host_.begin(),endpoint.host_.end(),[](wchar_t c) {
            return (c>=L'a' && c<=L'z') || (c>=L'A' && c<=L'Z') || (c>=L'0' && c<=L'9') || c==L'.' || c==L'-';
        })) {
            std::transform(endpoint.host_.begin(),endpoint.host_.end(),endpoint.host_.begin(),[](wchar_t c) { return c>=L'A' && c<=L'Z' ? c+(L'a'-L'A') : c; });
            if (parts.dwUrlPathLength) endpoint.path_.assign(parts.lpszUrlPath,parts.dwUrlPathLength); else endpoint.path_=L"/";
            if (parts.dwExtraInfoLength) endpoint.path_.append(parts.lpszExtraInfo,parts.dwExtraInfoLength);
            endpoint.port_=parts.nPort; endpoint.secure_=parts.nScheme==INTERNET_SCHEME_HTTPS;
            if (!endpoint.path_.empty() && endpoint.path_.front()==L'/') result.emplace(std::move(endpoint));
        }
    }
    SecureZeroMemory(wide.data(),wide.size()*sizeof(wchar_t));
    return result;
}

static HttpResult request(const std::wstring& host, const std::wstring& path, std::uint16_t port, bool secure,
                          std::span<const std::uint8_t> body, HttpContent type,
                          std::stop_token stop, std::chrono::milliseconds timeout,
                          bool get, std::uint64_t offset, std::size_t length, bool texture = false, bool whole = false, bool remove = false, bool patch = false, bool put = false)
{
    HttpResult result;
    const std::size_t response_limit=get?length:((type==HttpContent::xmlrpc || type==HttpContent::inventory) ? 16*1024*1024 : limit);
    if (stop.stop_requested()) { result.error = HttpError::cancelled; return result; }
    if (host.empty() || path.empty() || !port || body.size() > limit || !response_limit || response_limit>16*1024*1024 ||
        (get && (offset>64*1024*1024 || length>64*1024*1024-offset)) || timeout <= std::chrono::milliseconds::zero() ||
        timeout > std::chrono::minutes(3)) { result.error = HttpError::invalid_url; return result; }
    auto state = std::make_shared<State>();
    state->request.assign(body.begin(),body.end());
    // TLS destructors run under the Windows loader lock; WinHTTP cleanup can wait on other threads.
    static Internet session{WinHttpOpen(user_agent().c_str(),WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,WINHTTP_FLAG_ASYNC)};
    if (!session.handle) { result.native_error=GetLastError(); return result; }
    Internet connection{WinHttpConnect(session.handle,host.c_str(),port,0)};
    if (!connection.handle) { result.native_error=GetLastError(); return result; }
    Request request;
    request.state = state;
    request.handle = WinHttpOpenRequest(connection.handle,put?L"PUT":patch?L"PATCH":remove?L"DELETE":get?L"GET":L"POST",path.c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,secure ? WINHTTP_FLAG_SECURE : 0);
    if (!request.handle) { result.native_error=GetLastError(); return result; }
    if (!WinHttpSetTimeouts(request.handle,5000,5000,5000,int(timeout.count()))) { result.native_error=GetLastError(); return result; }
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(request.handle,WINHTTP_OPTION_DISABLE_FEATURE,&disabled,sizeof(disabled))) { result.native_error=GetLastError(); return result; }
    request.context = new CallbackContext{state};
    DWORD_PTR context = reinterpret_cast<DWORD_PTR>(request.context);
    if (!WinHttpSetOption(request.handle,WINHTTP_OPTION_CONTEXT_VALUE,&context,sizeof(context))) { result.native_error=GetLastError(); return result; }
    const DWORD flags = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES | WINHTTP_CALLBACK_FLAG_SECURE_FAILURE;
    if (WinHttpSetStatusCallback(request.handle,status_callback,flags,0) == WINHTTP_INVALID_STATUS_CALLBACK) { result.native_error=GetLastError(); return result; }
    request.callback_installed = true;
    const auto deadline = std::chrono::steady_clock::now()+timeout;
    const std::wstring headers = get && whole && type==HttpContent::binary ? L"Accept: application/octet-stream\r\n" :
        get && whole ? L"Accept: application/llsd+xml\r\nContent-Type: application/llsd+xml\r\n" :
        get ? std::wstring(texture ? L"Accept: image/x-j2c\r\nRange: bytes=" : L"Accept: application/vnd.ll.mesh\r\nRange: bytes=")+std::to_wstring(offset)+L"-"+std::to_wstring(offset+length-1)+L"\r\n" :
        type == HttpContent::binary ? L"Content-Type: application/octet-stream\r\nAccept: application/llsd+xml\r\n" :
        type == HttpContent::xmlrpc ? L"Content-Type: text/xml\r\nAccept: text/xml\r\n" :
                                      L"Content-Type: application/llsd+xml\r\nAccept: application/llsd+xml\r\n";
    prepare(state);
    if (!started(WinHttpSendRequest(request.handle,headers.c_str(),DWORD(-1),state->request.empty() ? WINHTTP_NO_REQUEST_DATA : state->request.data(),
                                    DWORD(state->request.size()),DWORD(state->request.size()),context))) { result.native_error=GetLastError(); return result; }
    result.error = wait_for(state,WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE,stop,deadline,&result.native_error);
    if (result.error != HttpError::none) return result;
    counters::add(counters::io.http_requests,1);counters::add(counters::io.http_out,state->request.size()+headers.size()+path.size()+host.size()+16);
    prepare(state);
    if (!started(WinHttpReceiveResponse(request.handle,nullptr))) { result.error = HttpError::network; result.native_error=GetLastError(); return result; }
    result.error = wait_for(state,WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE,stop,deadline,&result.native_error);
    if (result.error != HttpError::none) return result;
    DWORD status = 0, status_size = sizeof(status);
    if (!WinHttpQueryHeaders(request.handle,WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX,&status,&status_size,WINHTTP_NO_HEADER_INDEX)) {
        result.error = HttpError::network; result.native_error=GetLastError(); return result;
    }
    result.status = status;
    if (status >= 300 && status < 400) { result.error = HttpError::redirect; return result; }
    if (status < 200 || status >= 300) { result.error = HttpError::status; return result; }
    std::uint64_t expected=0;
    if (get && whole && status!=200) { result.error=HttpError::status; return result; }
    if (get && !whole) {
        if (status==206) {
            wchar_t header[129]{}; DWORD size=sizeof(header);
            if (!WinHttpQueryHeaders(request.handle,WINHTTP_QUERY_CONTENT_RANGE,WINHTTP_HEADER_NAME_BY_INDEX,header,&size,WINHTTP_NO_HEADER_INDEX)) {
                result.error=HttpError::status; result.range_error=1; result.native_error=GetLastError(); return result;
            }
            if (!content_range(header,offset,length,expected,result.total_bytes)) { result.error=HttpError::status; result.range_error=2; return result; }
        } else if (status!=200 || offset!=0) { result.error=HttpError::status; result.range_error=4; return result; }
    }
    for (;;) {
        prepare(state);
        if (!started(WinHttpQueryDataAvailable(request.handle,nullptr))) { result.error = HttpError::network; result.native_error=GetLastError(); return result; }
        result.error = wait_for(state,WINHTTP_CALLBACK_STATUS_DATA_AVAILABLE,stop,deadline,&result.native_error);
        if (result.error != HttpError::none) return result;
        DWORD available;
        { std::lock_guard lock(state->mutex); available = state->count; }
        if (!available) break;
        if (available > response_limit-state->response.size()) { result.error = HttpError::too_large; return result; }
        wipe(state->read);
        state->read.resize(std::min<DWORD>(available,16384));
        prepare(state);
        if (!started(WinHttpReadData(request.handle,state->read.data(),DWORD(state->read.size()),nullptr))) { result.error = HttpError::network; result.native_error=GetLastError(); return result; }
        result.error = wait_for(state,WINHTTP_CALLBACK_STATUS_READ_COMPLETE,stop,deadline,&result.native_error);
        if (result.error != HttpError::none) return result;
        DWORD received;
        { std::lock_guard lock(state->mutex); received = state->count; }
        if (!received) break;
        if (received > state->read.size() || received > response_limit-state->response.size()) { result.error = HttpError::too_large; return result; }
        state->response.insert(state->response.end(),state->read.begin(),state->read.begin()+received);
        counters::add(counters::io.http_in,received);
    }
    if (get && !whole && status==206 && state->response.size()!=expected) { result.error=HttpError::status; result.range_error=3; return result; }
    if (get && status==200) result.total_bytes=state->response.size();
    result.body = std::move(state->response);
    result.error = HttpError::none;
    return result;
}

namespace {
std::mutex request_log_mutex; HANDLE request_log=INVALID_HANDLE_VALUE;
// Only inventory traffic: AIS paths, or a body sent as an inventory fetch. Nothing else is written.
template<class Send> HttpResult logged(const char* method,const HttpsUrl& url,bool inventory,Send send) {
    if (request_log==INVALID_HANDLE_VALUE) return send();
    const auto& path=url.path();
    if (!inventory && path.find(L"/category/")==std::wstring::npos && path.find(L"/item/")==std::wstring::npos) return send();
    const auto start=std::chrono::steady_clock::now(); auto result=send();
    const auto ms=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count();
    SYSTEMTIME t; GetSystemTime(&t);
    const auto cut=path.find(L'?'); std::string where;
    for (const auto c:std::wstring_view(path).substr(0,cut)) where+=c<128?char(c):'?';
    if (inventory && where.find("/category/")==std::string::npos) where="(descendent fetch)";
    char line[512]; const int n=std::snprintf(line,sizeof(line),"%02u:%02u:%02u.%03u %-6s %3u %6lldms %7zuB %s\r\n",t.wHour,t.wMinute,t.wSecond,t.wMilliseconds,
        method,result.status,static_cast<long long>(ms),result.body.size(),where.c_str());
    std::lock_guard lock(request_log_mutex);
    if (request_log!=INVALID_HANDLE_VALUE && n>0) {DWORD written=0;WriteFile(request_log,line,DWORD(std::min<int>(n,sizeof(line)-1)),&written,nullptr);}
    return result;
}
}
void log_inventory_requests(const std::wstring& file) {
    std::lock_guard lock(request_log_mutex);
    if (request_log!=INVALID_HANDLE_VALUE) {CloseHandle(request_log);request_log=INVALID_HANDLE_VALUE;}
    if (!file.empty()) request_log=CreateFileW(file.c_str(),GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_DELETE,nullptr,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,nullptr);
}
HttpResult https_post(const HttpsUrl& url, std::span<const std::uint8_t> body, HttpContent type,
                      std::stop_token stop, std::chrono::milliseconds timeout)
{
    return logged("POST",url,type==HttpContent::inventory,[&]{return request(url.host(),url.path(),url.port(),true,body,type,stop,timeout,false,0,0);});
}
HttpResult https_put(const HttpsUrl& url,std::span<const std::uint8_t> body,HttpContent type,std::stop_token stop,std::chrono::milliseconds timeout) {
    return logged("PUT",url,false,[&]{return request(url.host(),url.path(),url.port(),true,body,type,stop,timeout,false,0,0,false,false,false,false,true);});
}
HttpResult https_patch(const HttpsUrl& url,std::span<const std::uint8_t> body,HttpContent type,std::stop_token stop,std::chrono::milliseconds timeout) {
    return logged("PATCH",url,false,[&]{return request(url.host(),url.path(),url.port(),true,body,type,stop,timeout,false,0,0,false,false,false,true);});
}
HttpResult notecard_get(const MeshEndpoint& base,const std::array<std::uint8_t,16>& id,std::stop_token stop) {
    auto url=mesh_url(base,id);if(!url){HttpResult result;result.error=HttpError::invalid_url;return result;}
    auto path=url->path();path.replace(path.size()-36-8,8,L"notecard_id=");
    return request(url->host(),path,url->port(),url->secure(),{},HttpContent::binary,stop,std::chrono::seconds(20),true,0,1024*1024,false,true);
}
HttpResult https_get(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout) {
    return logged("GET",url,false,[&]{return request(url.host(),url.path(),url.port(),true,{},HttpContent::llsd,stop,timeout,true,0,65536,false,true);});
}
HttpResult https_get_large(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout) {
    return request(url.host(),url.path(),url.port(),true,{},HttpContent::llsd,stop,timeout,true,0,4*1024*1024,false,true);
}
HttpResult https_get_llsd(const HttpsUrl& url,std::size_t limit,std::stop_token stop,std::chrono::milliseconds timeout) {
    return logged("GET",url,false,[&]{return request(url.host(),url.path(),url.port(),true,{},HttpContent::llsd,stop,timeout,true,0,limit,false,true);});
}
HttpResult https_get_inventory(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout) {
    return logged("GET",url,false,[&]{return request(url.host(),url.path(),url.port(),true,{},HttpContent::inventory,stop,timeout,true,0,16*1024*1024,false,true);});
}
HttpResult https_delete(const HttpsUrl& url,std::stop_token stop,std::chrono::milliseconds timeout) {
    return logged("DELETE",url,false,[&]{return request(url.host(),url.path(),url.port(),true,{},HttpContent::llsd,stop,timeout,false,0,0,false,false,true);});
}
HttpResult https_get_range(const HttpsUrl& url, std::uint64_t offset, std::size_t length,
                           std::stop_token stop, std::chrono::milliseconds timeout)
{
    return request(url.host(),url.path(),url.port(),true,{},HttpContent::llsd,stop,timeout,true,offset,length);
}
HttpResult mesh_get_range(const MeshEndpoint& url, std::uint64_t offset, std::size_t length,
                          std::stop_token stop, std::chrono::milliseconds timeout)
{
    return request(url.host(),url.path(),url.port(),url.secure(),{},HttpContent::llsd,stop,timeout,true,offset,length);
}
HttpResult texture_get_range(const MeshEndpoint& url, std::uint64_t offset, std::size_t length,
                             std::stop_token stop, std::chrono::milliseconds timeout)
{
    return request(url.host(),url.path(),url.port(),url.secure(),{},HttpContent::llsd,stop,timeout,true,offset,length,true);
}
HttpResult material_get(const MeshEndpoint& url,std::size_t limit,std::stop_token stop,std::chrono::milliseconds timeout)
{
    return request(url.host(),url.path(),url.port(),url.secure(),{},HttpContent::llsd,stop,timeout,true,0,limit,false,true);
}

HttpResult animation_get(const MeshEndpoint& url,std::stop_token stop,std::chrono::milliseconds timeout)
{
    return request(url.host(),url.path(),url.port(),url.secure(),{},HttpContent::binary,stop,timeout,true,0,8*1024*1024,false,true);
}

}
