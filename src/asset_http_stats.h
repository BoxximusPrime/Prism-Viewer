#pragma once
#include "session_http.h"
#include <array>
#include <algorithm>
namespace prism::streaming {
struct HttpStats {
    std::uint64_t requests=0,bytes=0,request_us=0,max_request_us=0;
    std::uint64_t cache_hits=0,cache_bytes=0,cache_us=0,retries=0,retry_wait_us=0;
};
inline constexpr std::array<const char*,5> http_asset_names{"mesh","texture","material","animation","legacy"};
using AssetHttpStats=std::array<HttpStats,http_asset_names.size()>;
template<class Stats> void record_http(Stats& stats,const session::HttpResult& result,
                                     std::uint64_t elapsed=0,std::uint64_t retry_wait=0,bool retry=false) {
    auto& http=stats.http;
    if(result.from_cache) {++http.cache_hits;http.cache_bytes+=result.body.size();http.cache_us+=elapsed;return;}
    if(result.error!=session::HttpError::not_ready && result.error!=session::HttpError::capability_unavailable) {
        ++http.requests;http.bytes+=result.body.size();http.request_us+=elapsed;
        http.max_request_us=std::max(http.max_request_us,elapsed);
    }
    http.retries+=retry;http.retry_wait_us+=retry_wait;
    stats.received_bytes+=result.body.size();
    if(result.error==session::HttpError::not_ready || result.error==session::HttpError::capability_unavailable) return;
    if constexpr(requires {stats.http_requests;}) ++stats.http_requests;
    if constexpr(requires {stats.last_http_status;}) {
        stats.last_http_status=result.status; stats.last_http_error=unsigned(result.error);
        stats.last_native_error=result.native_error; stats.last_range_error=result.range_error;
    } else {
        stats.last_status=result.status; stats.last_error=unsigned(result.error); stats.last_native_error=result.native_error;
    }
    if(result.error!=session::HttpError::none && result.error!=session::HttpError::cancelled) {
        if constexpr(requires {stats.last_failure_status;}) {
            stats.last_failure_status=result.status; stats.last_failure_error=unsigned(result.error); stats.last_failure_native_error=result.native_error;
            if constexpr(requires {stats.last_failure_range_error;}) stats.last_failure_range_error=result.range_error;
        }
    }
    switch(result.error) {
    case session::HttpError::none: ++stats.http_ok; break;
    case session::HttpError::status: ++stats.http_status; break;
    case session::HttpError::tls: ++stats.http_tls; break;
    case session::HttpError::network: ++stats.http_network; break;
    case session::HttpError::timeout:
        if constexpr(requires {stats.http_timeout;}) ++stats.http_timeout; else ++stats.http_other;
        break;
    case session::HttpError::redirect:
        if constexpr(requires {stats.http_redirect;}) ++stats.http_redirect; else ++stats.http_other;
        break;
    default: ++stats.http_other; break;
    }
}
}
