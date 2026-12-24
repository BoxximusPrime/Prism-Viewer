#pragma once
// Voice chat in the viewer (doc/voice.md): settings, push-to-talk, the microphone's level, and the connections to
// Second Life's WebRTC voice servers for your region and its neighbours, over prism_voice.dll.
#include "voice_protocol.h"
#include "session_capabilities.h"
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

struct PrismVoice;
namespace prism::voice {
struct Device { std::string name, id; bool operator==(const Device&) const=default; };
struct Devices { std::uint32_t revision=0; std::vector<Device> inputs, outputs; };
// Settings > Voice. An empty device id is Windows' default communication device.
struct Settings {
    bool enabled=true;
    std::string input, output;
    float input_gain_db=0; // -12..24 dB on the microphone, before it is measured and sent
    bool operator==(const Settings&) const=default;
};
// One speaker as the indicators draw them: the level 0..1, and whether it is clipping.
struct Speech { float level=0; bool clipping=false; };
// Someone in voice near you: the dot shows over their nameplate; waves while they speak.
struct Participant { Speech speech; bool speaking=false; };
struct Status {
    bool starting=true;   // the voice library is still starting (on its own thread: the first load can take seconds)
    bool available=false; // the voice library started
    bool enabled=false;
    bool capturing=false; // the microphone is open and audio is arriving
    bool talking=false;   // push-to-talk is held
    Speech input;         // the microphone, talking or not (Settings shows it to test the microphone)
    bool connected=false; // in your region's voice channel
    std::string not_allowed; // why voice is off where you are (the region or parcel turned it off), or empty
    std::map<AgentId,Participant> participants; // everyone else in voice near you
    std::string error;
    std::shared_ptr<const Devices> devices;
};
// What the viewer knows of the world this frame.
struct World {
    bool online=false, teleporting=false;
    AgentId agent{};
    RegionHandle region=0;            // the region your avatar is in
    std::optional<Pose> avatar;       // your avatar's root, in global coordinates
    Pose camera;                      // the camera, looking along its +X
    struct Region { RegionHandle handle=0; std::shared_ptr<const session::VoiceCapabilities> caps; };
    std::vector<Region> regions;      // the regions with capabilities: yours and your neighbours
    float volume=1;                   // other people's voices, 0..1
    std::string not_allowed;          // set when your region or parcel has voice off: no connections, no talking
    std::optional<std::int32_t> parcel_channel; // your parcel keeps voice to itself: its local id
    std::vector<AgentId> blocked;     // people whose voices the servers stop sending you
    std::map<AgentId,float> gains;    // people turned up or down: 0..2, those at 1 (normal) left out
};
// The meter's position for an RMS level (linear, 0..1 of full scale): 0 at -60 dBFS and below, 1 at full scale.
float meter_level(float rms);
// How many of the three waves beside a voice dot a level lights, with the part lit of the next: 0..3.
float wave_count(float level);

class Voice {
public:
    Voice();
    ~Voice();
    Voice(const Voice&)=delete;
    Voice& operator=(const Voice&)=delete;
    void apply(const Settings& settings);
    void set_talking(bool talking) { talking_=talking; }
    // Reads the microphone and devices, and runs the connections; once a frame.
    const Status& update(std::chrono::steady_clock::time_point now, const World& world);
    const Status& status() const { return status_; }
private:
    using Clock=std::chrono::steady_clock;
    // One connection to one region's voice server.
    struct Link {
        int connection=0;
        RegionHandle region=0;
        std::optional<std::int32_t> parcel; // a parcel's own channel, or the region's
        std::shared_ptr<const session::VoiceCapabilities> caps;
        std::string session;       // viewer_session, from the provisioning reply
        std::vector<Candidate> candidates;
        bool answered=false, gathered=false, done_sent=false, connected=false, data_open=false;
        bool closing=false, primary=false, joined=false, joined_primary=false, sending=false;
        std::set<AgentId> muted;   // whom this server has been told to stop sending
        std::map<AgentId,float> gains; // whom this server has been told to mix louder or quieter; told again when they join
    };
    struct Job { int connection=0; enum Kind { provision, candidates, done, logout } kind=provision; std::shared_ptr<const session::VoiceCapabilities> caps; std::string body; };
    struct Reply { int connection=0; Job::Kind kind=Job::provision; bool ok=false; unsigned status=0; std::string body; };
    void http_loop(std::stop_token stop);
    void post(Job job);
    void close_link(Link& link);
    void fail_link(Link& link, Clock::time_point now, const char* why);
    void run_connections(Clock::time_point now, const World& world);
    void remove_participants(RegionHandle region);
    // %LOCALAPPDATA%\Prism\voice.log, emptied at each launch: every connection step, HTTP result, server message and
    // the library's diagnostics, so a silent channel can be read after the fact.
    void log(const std::string& text);
    std::ofstream log_;
    Clock::time_point log_start_=Clock::now();
    std::map<int,int> logged_data_, logged_positions_;
    std::vector<RegionHandle> logged_wanted_;
    std::optional<std::int32_t> logged_parcel_;
    std::size_t logged_speakers_=SIZE_MAX;

    std::atomic<PrismVoice*> started_{nullptr};
    std::atomic<bool> start_done_{false};
    std::thread starter_;
    PrismVoice* engine_=nullptr;
    Settings applied_{};
    bool first_=true, talking_=false;
    Status status_{};
    std::uint32_t revision_=UINT32_MAX, clipped_=0, blocks_=0;
    Clock::time_point last_{}, clip_until_{}, audio_seen_{};
    float level_=0;

    std::map<int,Link> links_;                       // by connection
    std::map<RegionHandle,Clock::time_point> retry_; // regions to connect again no sooner than this, after a failure
    std::map<RegionHandle,float> backoff_;           // seconds
    std::mt19937 random_{std::random_device{}()};
    struct Speaker { RegionHandle region=0; float power=0; bool speaking=false; };
    std::map<AgentId,Speaker> speakers_;
    Clock::time_point tick_{};
    std::string sent_position_;
    bool force_position_=true;
    float volume_=-1;

    std::mutex http_mutex_;
    std::condition_variable_any http_changed_;
    std::deque<Job> jobs_;
    std::deque<Reply> replies_;
    std::jthread http_;
};
}
