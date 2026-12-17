#pragma once
// The SDP offer as Second Life's voice server wants it (doc/voice-protocol.md 4.7): Opus at 48 kHz, stereo down
// from the server, with in-band forward error correction. Header-only, so the unit tests use the same code as
// prism_voice.dll.
#include <string>
#include <string_view>
#include <vector>

namespace prism::voice {
inline std::string sl_offer_sdp(std::string_view sdp) {
    std::vector<std::string_view> lines;
    while (!sdp.empty()) {
        const auto end=sdp.find('\n');
        auto line=sdp.substr(0,end);
        if (!line.empty() && line.back()=='\r') line.remove_suffix(1);
        lines.push_back(line);
        if (end==sdp.npos) break;
        sdp.remove_prefix(end+1);
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    // The Opus payload type, from its rtpmap line.
    std::string payload;
    for (auto line:lines) {
        constexpr std::string_view prefix="a=rtpmap:";
        if (!line.starts_with(prefix)) continue;
        const auto space=line.find(' ');
        if (space==line.npos || line.substr(space+1,5)!="opus/") continue;
        payload=std::string(line.substr(prefix.size(),space-prefix.size()));break;
    }
    std::string out;
    if (payload.empty()) {
        for (auto line:lines) {out+=line;out+="\r\n";}
        return out;
    }
    const std::string rtpmap="a=rtpmap:"+payload+" ", fmtp="a=fmtp:"+payload+" ";
    const std::string parameters=fmtp+"minptime=10;useinbandfec=1;stereo=1;sprop-stereo=1;maxplaybackrate=48000;sprop-maxplaybackrate=48000;sprop-maxcapturerate=48000";
    bool has_fmtp=false;
    for (auto line:lines) if (line.starts_with(fmtp)) has_fmtp=true;
    for (auto line:lines) {
        if (line.starts_with(rtpmap)) {
            out+=rtpmap+"opus/48000/2\r\n";
            if (!has_fmtp) out+=parameters+"\r\n";
        } else if (line.starts_with(fmtp)) out+=parameters+"\r\n";
        else {out+=line;out+="\r\n";}
    }
    return out;
}
}
