#pragma once
#include "session_http.h"
#include "session_messages.h"
#include <atomic>
#include <cstdio>
#include <iostream>
#include <string>
#include <string_view>

namespace prism::streaming {
enum class Phase { pending, preview, ready, failed, cancelled };
enum class Failure { none, unavailable, invalid, unsupported, too_large, capacity, not_found,
    access_denied, network, timeout, tls, rate_limited, server, context_reset, service_stopped, no_interest, internal };
struct Status {
    Phase phase=Phase::pending;
    Failure failure=Failure::none;
    bool retryable=false;
    bool usable() const {return phase==Phase::preview || phase==Phase::ready;}
    bool final() const {return phase==Phase::ready;}
    bool needs_poll() const {return phase==Phase::pending || phase==Phase::preview || (phase==Phase::failed && retryable);}
};
template<class Asset> Status asset_status(const Asset& asset) {
    using State=decltype(asset.state);
    if(asset.failure==Failure::context_reset || asset.failure==Failure::service_stopped || asset.failure==Failure::no_interest)
        return {Phase::cancelled,asset.failure};
    if(asset.state==State::pending) return {};
    if(asset.state==State::ready) {
        if constexpr(requires{asset.preview;}) if(asset.preview) return {Phase::preview};
        return {Phase::ready};
    }
    auto failure=asset.failure;
    if(failure==Failure::none) {
        failure=Failure::unavailable;
        if(asset.state==State::invalid) failure=Failure::invalid;
        if(asset.state==State::overflow) failure=Failure::capacity;
        if constexpr(requires{State::too_large;}) if(asset.state==State::too_large) failure=Failure::too_large;
        if constexpr(requires{State::unsupported;}) if(asset.state==State::unsupported) failure=Failure::unsupported;
        if constexpr(requires{State::rigged;}) if(asset.state==State::rigged) failure=Failure::unsupported;
    }
    return {Phase::failed,failure,asset.retryable || asset.state==State::overflow};
}
// A line of the log for an asset that failed. The Asset streaming window only counts failures, and a surface drawn
// black or plain has no other record of which asset it was or why. Capped, so broken content cannot fill the log.
inline void log_failure(const char* kind,const session::Uuid& id,const Status& status,std::string_view detail={}) {
    static std::atomic<unsigned> lines{0};
    if(status.phase!=Phase::failed || status.failure==Failure::capacity || lines.fetch_add(1)>=500) return;
    static constexpr const char* names[]{"none","unavailable","invalid","unsupported","too large","capacity","not found","access denied",
        "network","timeout","TLS","rate limited","server error","context reset","service stopped","no interest","internal"};
    char text[37];
    std::snprintf(text,sizeof text,"%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",id[0],id[1],id[2],id[3],id[4],id[5],
        id[6],id[7],id[8],id[9],id[10],id[11],id[12],id[13],id[14],id[15]);
    std::string line="Asset failed: ";line+=kind;line+=' ';line+=text;line+=": ";line+=names[unsigned(status.failure)];
    if(status.retryable) line+=" (will retry)";
    if(!detail.empty()) {
        line+=", ";
        for(char c:detail.substr(0,200)) line+=static_cast<unsigned char>(c)<0x20 ? ' ' : c; // a codec's message can run over lines
    }
    line+='\n';std::cout << line << std::flush;
}
template<class Asset> Asset unavailable(Failure failure) {
    Asset asset{decltype(Asset{}.state)::unavailable};asset.failure=failure;return asset;
}
inline Failure http_failure(const session::HttpResult& response) {
    using Error=session::HttpError;
    if(response.range_error) return Failure::invalid;
    switch(response.error) {
    case Error::none: return Failure::none;
    case Error::network: return Failure::network;
    case Error::timeout: return Failure::timeout;
    case Error::tls: return Failure::tls;
    case Error::too_large: return Failure::too_large;
    case Error::status:
        if(response.status==404) return Failure::not_found;
        if(response.status==401 || response.status==403) return Failure::access_denied;
        if(response.status==429) return Failure::rate_limited;
        if(response.status==408) return Failure::timeout;
        return Failure::server;
    default: return Failure::unavailable;
    }
}
}
