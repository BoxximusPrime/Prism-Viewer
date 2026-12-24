#pragma once
// Second Life WebRTC voice, the parts that are text (doc/voice-protocol.md): the LLSD sent to the region's voice
// capabilities, the JSON on the SLData channel, and which regions a voice session connects to. No I/O here.
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace prism::voice {
using RegionHandle=std::uint64_t;
using AgentId=std::array<std::uint8_t,16>;
// Global position in metres (region origin from the handle plus the position in the region) and a rotation in
// Second Life's frame (x east, y north, z up; identity faces east), as x, y, z, w.
struct Pose { std::array<double,3> position{}; std::array<float,4> rotation{0,0,0,1}; };
struct Candidate { std::string mid; int mline=0; std::string text; };

// ProvisionVoiceAccountRequest: the offer for region (estate) voice, or with a parcel's local id for that parcel's own
// voice; and leaving.
std::string provision_request(std::string_view offer_sdp, std::optional<std::int32_t> parcel_local_id={});
std::string logout_request(std::string_view viewer_session);
// VoiceSignalingRequest: candidates, or (with none) the end of them.
std::string candidates_request(std::span<const Candidate> candidates, std::string_view viewer_session);
std::string candidates_done_request(std::string_view viewer_session);
struct Answer { std::string sdp, viewer_session; };
// The provisioning reply; nothing when it lacks the answer or the session.
std::optional<Answer> read_provision_reply(std::string_view llsd);

// SLData messages from the viewer.
std::string join_message(bool primary);
// Speaker (your avatar's head) and listener (camera or avatar), the listener held within 50 m of the speaker.
std::string position_message(const Pose& speaker, const Pose& listener);
// Stops (true) or resumes (false) the server sending these people's voices.
std::string mute_message(std::span<const std::pair<AgentId,bool>> changes);
// How loud the server mixes these people in for you, as a share of normal: 0 to 2.
std::string gain_message(std::span<const std::pair<AgentId,float>> changes);
// SLData messages from the server: per agent, what changed.
struct ParticipantUpdate {
    AgentId agent{};
    bool joined=false, primary=false; // "j", and its "p": this server is the one they talk through
    bool left=false;                  // "l"
    std::optional<float> power;       // "p", 0..1
    std::optional<bool> speaking;     // "v"
};
std::vector<ParticipantUpdate> read_server_message(std::string_view json);

// The regions within 100 m of the speaker in the eight compass directions (and the speaker's own), of those
// known, the speaker's first. Regions are 256 m square, placed by their handle.
std::vector<RegionHandle> voice_regions(const std::array<double,3>& speaker, std::span<const RegionHandle> known);
bool region_contains(RegionHandle region, double x, double y);
// The STUN servers for a grid ("agni" is the main grid).
std::string stun_servers(std::string_view grid);
}
