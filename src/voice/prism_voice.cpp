// prism_voice.dll (prism_voice.h). WebRTC's three threads: the device module and audio work on the worker thread,
// peer connections on the signalling thread, sockets on the network thread. The exported functions post work to
// them and read state kept under a mutex or in atomics.
#define PRISM_VOICE_BUILD
#include "prism_voice.h"
#include "voice_sdp.h"
#include "api/audio/audio_device.h"
#include "api/audio/audio_device_defines.h"
#include "api/audio/audio_processing.h"
#include "api/audio/builtin_audio_processing_builder.h"
#include "api/audio/create_audio_device_module.h"
#include "api/audio_codecs/builtin_audio_decoder_factory.h"
#include "api/audio_codecs/builtin_audio_encoder_factory.h"
#include "api/audio_options.h"
#include "api/create_peerconnection_factory.h"
#include "api/data_channel_interface.h"
#include "api/environment/environment.h"
#include "api/environment/environment_factory.h"
#include "api/jsep.h"
#include "api/make_ref_counted.h"
#include "api/media_stream_interface.h"
#include "api/peer_connection_interface.h"
#include "api/rtp_receiver_interface.h"
#include "api/rtp_transceiver_interface.h"
#include "api/scoped_refptr.h"
#include "api/set_local_description_observer_interface.h"
#include "api/set_remote_description_observer_interface.h"
#include "api/stats/rtc_stats_collector_callback.h"
#include "api/stats/rtcstats_objects.h"
#include "api/units/time_delta.h"
#include "rtc_base/ssl_adapter.h"
#include "rtc_base/thread.h"
#include <objbase.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {
struct Device { std::string name, id; };
void copy_text(const std::string& text, char* out, int size) {
    if (!out || size<=0) return;
    const auto count=std::min<std::size_t>(text.size(),std::size_t(size-1));std::memcpy(out,text.data(),count);out[count]=0;
}
std::uint32_t float_bits(float v) { std::uint32_t b; std::memcpy(&b,&v,4); return b; }
float bits_float(std::uint32_t b) { float v; std::memcpy(&v,&b,4); return v; }

// Between the device and WebRTC: the microphone gets the Settings gain and is measured for the meters before
// WebRTC processes and sends it; playout is WebRTC's mix, or silence before WebRTC has registered.
class Transport final : public webrtc::AudioTransport {
public:
    std::atomic<float> gain{1};
    std::atomic<std::uint32_t> clipped{0}, blocks{0};
    std::atomic<webrtc::AudioTransport*> engine{nullptr};
    float take_peak() { return bits_float(peak_.exchange(0)); }
    float rms() const { return rms_.load(); }
    void reset() { history_.fill(0); rms_.store(0); peak_.store(0); }
    int32_t RecordedDataIsAvailable(const void* samples, size_t frames, size_t bytes_per_frame, size_t channels, uint32_t rate, uint32_t delay,
                                    int32_t drift, uint32_t level, bool key, uint32_t& new_level) override {
        return RecordedDataIsAvailable(samples,frames,bytes_per_frame,channels,rate,delay,drift,level,key,new_level,std::nullopt);
    }
    int32_t RecordedDataIsAvailable(const void* samples, size_t frames, size_t bytes_per_frame, size_t channels, uint32_t rate, uint32_t delay,
                                    int32_t drift, uint32_t level, bool key, uint32_t& new_level, std::optional<int64_t> capture_time) override {
        new_level=level;
        if (!samples || !frames || !channels || bytes_per_frame!=channels*sizeof(std::int16_t)) return 0;
        const auto* pcm=static_cast<const std::int16_t*>(samples);
        const float g=std::max(0.f,gain.load());
        if (g!=1.f) {
            scratch_.resize(frames*channels);
            for (std::size_t i=0;i<scratch_.size();++i) scratch_[i]=std::int16_t(std::clamp(std::lround(pcm[i]*g),-32768l,32767l));
            pcm=scratch_.data();
        }
        float peak=0; double squares=0;
        for (std::size_t i=0;i<frames;++i) {const float v=pcm[i*channels]/32768.f;peak=std::max(peak,std::abs(v));squares+=double(v)*v;}
        history_[next_++%history_.size()]=float(squares/double(frames));
        float mean=0; for (float s:history_) mean+=s;
        rms_.store(std::sqrt(mean/float(history_.size())));
        // A sample within 0.1 dB of full scale is clipped.
        if (peak>=.988f) clipped.fetch_add(1);
        auto bits=peak_.load();
        while (peak>bits_float(bits) && !peak_.compare_exchange_weak(bits,float_bits(peak))) {}
        blocks.fetch_add(1);
        if (auto* next=engine.load()) return next->RecordedDataIsAvailable(pcm,frames,bytes_per_frame,channels,rate,delay,drift,level,key,new_level,capture_time);
        return 0;
    }
    int32_t NeedMorePlayData(size_t frames, size_t bytes_per_frame, size_t channels, uint32_t rate, void* out, size_t& written, int64_t* elapsed, int64_t* ntp) override {
        if (auto* next=engine.load()) return next->NeedMorePlayData(frames,bytes_per_frame,channels,rate,out,written,elapsed,ntp);
        if (out) std::memset(out,0,frames*bytes_per_frame);
        written=frames; if (elapsed) *elapsed=-1; if (ntp) *ntp=-1; return 0;
    }
    void PullRenderData(int bits, int rate, size_t channels, size_t frames, void* out, int64_t* elapsed, int64_t* ntp) override {
        if (auto* next=engine.load()) {next->PullRenderData(bits,rate,channels,frames,out,elapsed,ntp);return;}
        if (out) std::memset(out,0,frames*channels*std::size_t(bits/8)); if (elapsed) *elapsed=-1; if (ntp) *ntp=-1;
    }
private:
    std::array<float,5> history_{};
    std::size_t next_=0;
    std::vector<std::int16_t> scratch_;
    std::atomic<float> rms_{0};
    std::atomic<std::uint32_t> peak_{0};
};

// The device module WebRTC is given: the real one, except that the microphone is ours to open and close (it runs
// whenever voice is on, so the meters work without a connection) and WebRTC cannot shut the module down when its
// last connection closes. WebRTC's transport is put behind ours.
class DeviceModule : public webrtc::AudioDeviceModule {
public:
    DeviceModule(webrtc::scoped_refptr<webrtc::AudioDeviceModule> inner, Transport* transport) : inner_(std::move(inner)), transport_(transport) {}
    int32_t ActiveAudioLayer(AudioLayer* layer) const override { return inner_->ActiveAudioLayer(layer); }
    int32_t RegisterAudioCallback(webrtc::AudioTransport* callback) override { transport_->engine.store(callback); return 0; }
    int32_t Init() override { return inner_->Initialized() ? 0 : inner_->Init(); }
    int32_t Terminate() override { return 0; }
    bool Initialized() const override { return inner_->Initialized(); }
    int16_t PlayoutDevices() override { return inner_->PlayoutDevices(); }
    int16_t RecordingDevices() override { return inner_->RecordingDevices(); }
    int32_t PlayoutDeviceName(uint16_t i, char name[webrtc::kAdmMaxDeviceNameSize], char guid[webrtc::kAdmMaxGuidSize]) override { return inner_->PlayoutDeviceName(i,name,guid); }
    int32_t RecordingDeviceName(uint16_t i, char name[webrtc::kAdmMaxDeviceNameSize], char guid[webrtc::kAdmMaxGuidSize]) override { return inner_->RecordingDeviceName(i,name,guid); }
    int32_t SetPlayoutDevice(uint16_t i) override { return inner_->SetPlayoutDevice(i); }
    int32_t SetPlayoutDevice(WindowsDeviceType d) override { return inner_->SetPlayoutDevice(d); }
    int32_t SetRecordingDevice(uint16_t) override { return 0; }
    int32_t SetRecordingDevice(WindowsDeviceType) override { return 0; }
    int32_t PlayoutIsAvailable(bool* a) override { return inner_->PlayoutIsAvailable(a); }
    int32_t InitPlayout(AudioCategory c) override { return inner_->InitPlayout(c); }
    bool PlayoutIsInitialized() const override { return inner_->PlayoutIsInitialized(); }
    int32_t RecordingIsAvailable(bool* a) override { return inner_->RecordingIsAvailable(a); }
    int32_t InitRecording(AudioCategory) override { return 0; }
    bool RecordingIsInitialized() const override { return inner_->RecordingIsInitialized(); }
    int32_t StartPlayout() override { return inner_->StartPlayout(); }
    int32_t StopPlayout() override { return inner_->StopPlayout(); }
    bool Playing() const override { return inner_->Playing(); }
    int32_t StartRecording() override { return 0; }
    int32_t StopRecording() override { return 0; }
    bool Recording() const override { return inner_->Recording(); }
    int32_t InitSpeaker() override { return inner_->InitSpeaker(); }
    bool SpeakerIsInitialized() const override { return inner_->SpeakerIsInitialized(); }
    int32_t InitMicrophone() override { return 0; }
    bool MicrophoneIsInitialized() const override { return inner_->MicrophoneIsInitialized(); }
    int32_t SpeakerVolumeIsAvailable(bool* a) override { return inner_->SpeakerVolumeIsAvailable(a); }
    int32_t SetSpeakerVolume(uint32_t v) override { return inner_->SetSpeakerVolume(v); }
    int32_t SpeakerVolume(uint32_t* v) const override { return inner_->SpeakerVolume(v); }
    int32_t MaxSpeakerVolume(uint32_t* v) const override { return inner_->MaxSpeakerVolume(v); }
    int32_t MinSpeakerVolume(uint32_t* v) const override { return inner_->MinSpeakerVolume(v); }
    int32_t MicrophoneVolumeIsAvailable(bool* a) override { *a=false; return 0; }
    int32_t SetMicrophoneVolume(uint32_t) override { return -1; }
    int32_t MicrophoneVolume(uint32_t*) const override { return -1; }
    int32_t MaxMicrophoneVolume(uint32_t*) const override { return -1; }
    int32_t MinMicrophoneVolume(uint32_t*) const override { return -1; }
    int32_t SpeakerMuteIsAvailable(bool* a) override { return inner_->SpeakerMuteIsAvailable(a); }
    int32_t SetSpeakerMute(bool e) override { return inner_->SetSpeakerMute(e); }
    int32_t SpeakerMute(bool* e) const override { return inner_->SpeakerMute(e); }
    int32_t MicrophoneMuteIsAvailable(bool* a) override { *a=false; return 0; }
    int32_t SetMicrophoneMute(bool) override { return -1; }
    int32_t MicrophoneMute(bool*) const override { return -1; }
    int32_t StereoPlayoutIsAvailable(bool* a) const override { return inner_->StereoPlayoutIsAvailable(a); }
    int32_t SetStereoPlayout(bool e) override { return inner_->SetStereoPlayout(e); }
    int32_t StereoPlayout(bool* e) const override { return inner_->StereoPlayout(e); }
    int32_t StereoRecordingIsAvailable(bool* a) const override { return inner_->StereoRecordingIsAvailable(a); }
    int32_t SetStereoRecording(bool) override { return 0; }
    int32_t StereoRecording(bool* e) const override { return inner_->StereoRecording(e); }
    int32_t PlayoutDelay(uint16_t* d) const override { return inner_->PlayoutDelay(d); }
    bool BuiltInAECIsAvailable() const override { return false; }
    bool BuiltInAGCIsAvailable() const override { return false; }
    bool BuiltInNSIsAvailable() const override { return false; }
    int32_t EnableBuiltInAEC(bool) override { return -1; }
    int32_t EnableBuiltInAGC(bool) override { return -1; }
    int32_t EnableBuiltInNS(bool) override { return -1; }
    int32_t GetPlayoutUnderrunCount() const override { return inner_->GetPlayoutUnderrunCount(); }
    std::optional<Stats> GetStats() const override { return inner_->GetStats(); }
private:
    webrtc::scoped_refptr<webrtc::AudioDeviceModule> inner_;
    Transport* transport_;
};

// Callbacks for the offer and the two descriptions, as functions.
class OfferObserver : public webrtc::CreateSessionDescriptionObserver {
public:
    std::function<void(std::unique_ptr<webrtc::SessionDescriptionInterface>)> done;
    std::function<void(std::string)> failed;
    void OnSuccess(webrtc::SessionDescriptionInterface* desc) override { done(std::unique_ptr<webrtc::SessionDescriptionInterface>(desc)); }
    void OnFailure(webrtc::RTCError error) override { failed(error.message()); }
};
class LocalObserver : public webrtc::SetLocalDescriptionObserverInterface {
public:
    std::function<void(webrtc::RTCError)> done;
    void OnSetLocalDescriptionComplete(webrtc::RTCError error) override { done(std::move(error)); }
};
class RemoteObserver : public webrtc::SetRemoteDescriptionObserverInterface {
public:
    std::function<void(webrtc::RTCError)> done;
    void OnSetRemoteDescriptionComplete(webrtc::RTCError error) override { done(std::move(error)); }
};
class StatsObserver : public webrtc::RTCStatsCollectorCallback {
public:
    std::function<void(const webrtc::scoped_refptr<const webrtc::RTCStatsReport>&)> done;
    void OnStatsDelivered(const webrtc::scoped_refptr<const webrtc::RTCStatsReport>& report) override { done(report); }
};

// A candidate as Second Life's voice server takes it (doc/voice-protocol.md 1.6): no "candidate:" prefix and none of
// the extension attributes.
std::string trickle_text(const webrtc::Candidate& c) {
    const auto host=[](const webrtc::SocketAddress& a) { return a.ipaddr().IsNil() ? a.hostname() : a.ipaddr().ToString(); };
    std::string text=c.foundation()+" "+std::to_string(c.component())+" "+c.protocol()+" "+std::to_string(c.priority())+" "+
        host(c.address())+" "+std::to_string(c.address().port())+" typ "+std::string(c.type_name());
    if (c.type_name()!="host") text+=" raddr "+host(c.related_address())+" rport "+std::to_string(c.related_address().port());
    if (c.protocol()=="tcp" && !c.tcptype().empty()) text+=" tcptype "+c.tcptype();
    return text;
}
}

struct PrismVoice;
namespace {
struct Event { int kind=0, connection=0, mline=0; std::string mid, text; };
// One peer connection to one voice server. Lives on the signalling thread.
struct Connection final : webrtc::PeerConnectionObserver, webrtc::DataChannelObserver {
    PrismVoice& voice;
    int id;
    webrtc::scoped_refptr<webrtc::PeerConnectionInterface> pc;
    webrtc::scoped_refptr<webrtc::DataChannelInterface> data;
    webrtc::scoped_refptr<webrtc::AudioTrackInterface> track;
    struct Held { std::string mid; int mline; std::string text; };
    std::vector<Held> held;
    bool remote=false, gathered=false, failed=false, data_open=false;
    int disconnects=0;
    Connection(PrismVoice& v, int i) : voice(v), id(i) {}
    void emit(int kind, std::string text={}, std::string mid={}, int mline=0);
    void fail(std::string why) { if (failed) return; failed=true; emit(prism_voice_failed,std::move(why)); }
    void apply_volume(double volume) {
        if (!pc) return;
        for (const auto& receiver:pc->GetReceivers()) {
            auto track=receiver->track();
            if (track && track->kind()==webrtc::MediaStreamTrackInterface::kAudioKind)
                if (auto* source=static_cast<webrtc::AudioTrackInterface*>(track.get())->GetSource()) source->SetVolume(volume);
        }
    }
    void OnSignalingChange(webrtc::PeerConnectionInterface::SignalingState) override {}
    void OnDataChannel(webrtc::scoped_refptr<webrtc::DataChannelInterface> channel) override {
        // The server may open the channel itself; that one replaces ours.
        if (data) data->UnregisterObserver();
        emit(prism_voice_log,"the server opened data channel '"+channel->label()+"'");
        data=std::move(channel); data->RegisterObserver(this); OnStateChange();
    }
    void OnIceGatheringChange(webrtc::PeerConnectionInterface::IceGatheringState state) override {
        if (state==webrtc::PeerConnectionInterface::kIceGatheringNew) gathered=false;
        if (state!=webrtc::PeerConnectionInterface::kIceGatheringComplete) return;
        gathered=true; if (remote) emit(prism_voice_candidates_done);
    }
    void OnIceCandidate(const webrtc::IceCandidate* candidate) override {
        if (!candidate) return;
        Held item{candidate->sdp_mid(),candidate->sdp_mline_index(),trickle_text(candidate->candidate())};
        // Candidates wait until the server's answer is in, as the reference viewer's do.
        if (remote) emit(prism_voice_candidate,std::move(item.text),std::move(item.mid),item.mline); else held.push_back(std::move(item));
    }
    void OnConnectionChange(webrtc::PeerConnectionInterface::PeerConnectionState state) override;
    void OnIceConnectionChange(webrtc::PeerConnectionInterface::IceConnectionState state) override {
        emit(prism_voice_log,std::string("ice ")+std::string(webrtc::PeerConnectionInterface::AsString(state)));
    }
    void OnTrack(webrtc::scoped_refptr<webrtc::RtpTransceiverInterface>) override;
    void log_stats();
    void OnStateChange() override {
        if (data) emit(prism_voice_log,"data channel '"+data->label()+"' "+webrtc::DataChannelInterface::DataStateString(data->state()));
        const bool open=data && data->state()==webrtc::DataChannelInterface::kOpen;
        if (open && !data_open) emit(prism_voice_data_open);
        data_open=open;
    }
    void OnMessage(const webrtc::DataBuffer& buffer) override {
        if (buffer.binary) {emit(prism_voice_log,"binary data message of "+std::to_string(buffer.data.size())+" bytes dropped");return;}
        emit(prism_voice_data,std::string(reinterpret_cast<const char*>(buffer.data.data()),buffer.data.size()));
    }
    void close() {
        if (data) {data->UnregisterObserver();data->Close();data=nullptr;}
        if (track) track->set_enabled(false);
        if (pc) {pc->Close();pc=nullptr;}
    }
};
}

struct PrismVoice final : webrtc::AudioDeviceObserver {
    std::unique_ptr<webrtc::Thread> network, worker, signaling;
    std::unique_ptr<webrtc::Environment> environment;
    webrtc::scoped_refptr<webrtc::AudioDeviceModule> adm;      // the real device module (worker thread)
    webrtc::scoped_refptr<webrtc::AudioDeviceModule> wrapped;  // what WebRTC is given
    webrtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface> factory;
    Transport transport;
    bool com=false;
    // Worker thread only.
    std::string input_id, output_id;
    bool want_capture=false;
    // Signalling thread only.
    std::map<int,std::unique_ptr<Connection>> connections;
    // Shared.
    std::mutex mutex;
    std::vector<Device> inputs, outputs;
    std::string error;
    std::deque<Event> events;
    Event current;
    std::atomic<std::uint32_t> revision{0};
    std::atomic<bool> recording{false};
    std::atomic<int> next_id{1};
    std::atomic<float> volume{1};

    void push(Event event) { std::lock_guard lock(mutex); if (events.size()<4096) events.push_back(std::move(event)); }
    void fail(std::string text) { std::lock_guard lock(mutex); error=std::move(text); }
    void clear_error() { std::lock_guard lock(mutex); error.clear(); }
    // Worker thread.
    void enumerate() {
        std::vector<Device> in, out;
        char name[webrtc::kAdmMaxDeviceNameSize], guid[webrtc::kAdmMaxGuidSize];
        for (int i=0, n=adm->RecordingDevices();i<n;++i) if (adm->RecordingDeviceName(std::uint16_t(i),name,guid)==0) in.push_back({name,guid});
        for (int i=0, n=adm->PlayoutDevices();i<n;++i) if (adm->PlayoutDeviceName(std::uint16_t(i),name,guid)==0) out.push_back({name,guid});
        std::lock_guard lock(mutex);
        const auto same=[](const std::vector<Device>& a,const std::vector<Device>& b) {
            return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[](const Device& x,const Device& y){return x.id==y.id && x.name==y.name;});
        };
        if (!same(in,inputs) || !same(out,outputs)) { inputs=std::move(in); outputs=std::move(out); revision.fetch_add(1); }
    }
    int index_of(const std::vector<Device>& list, const std::string& id) {
        std::lock_guard lock(mutex);
        for (std::size_t i=0;i<list.size();++i) if (list[i].id==id) return int(i);
        return -1;
    }
    void stop_capture() {
        if (adm->Recording()) adm->StopRecording();
        recording.store(false); transport.reset();
    }
    void start_capture() {
        stop_capture();
        if (!want_capture) return;
        const int index=input_id.empty() ? -1 : index_of(inputs,input_id);
        // A saved device that is gone falls back to the default rather than staying silent.
        const int chosen=index>=0 ? adm->SetRecordingDevice(std::uint16_t(index)) : adm->SetRecordingDevice(webrtc::AudioDeviceModule::kDefaultCommunicationDevice);
        if (chosen!=0) { fail("Could not use the chosen microphone."); return; }
        bool available=false;
        if (adm->RecordingIsAvailable(&available)!=0 || !available) { fail("No microphone is available."); return; }
        if (adm->InitMicrophone()!=0) { fail("Could not open the microphone."); return; }
        adm->SetStereoRecording(false);
        // Windows' own echo cancelling, gain and noise suppression would fight WebRTC's.
        if (adm->BuiltInAECIsAvailable()) adm->EnableBuiltInAEC(false);
        if (adm->BuiltInAGCIsAvailable()) adm->EnableBuiltInAGC(false);
        if (adm->BuiltInNSIsAvailable()) adm->EnableBuiltInNS(false);
        // Media, not communications: Windows lowers other sounds while a communications stream is open.
        if (adm->InitRecording(webrtc::AudioDeviceModule::AudioCategory::kMedia)!=0 || adm->StartRecording()!=0) { fail("Could not start recording from the microphone."); return; }
        recording.store(true); clear_error();
    }
    void choose_output() {
        const int index=output_id.empty() ? -1 : index_of(outputs,output_id);
        const bool playing=adm->Playing();
        if (playing) adm->StopPlayout();
        index>=0 ? adm->SetPlayoutDevice(std::uint16_t(index)) : adm->SetPlayoutDevice(webrtc::AudioDeviceModule::kDefaultCommunicationDevice);
        if (playing) {
            adm->InitSpeaker(); bool stereo=false;
            if (adm->StereoPlayoutIsAvailable(&stereo)==0) adm->SetStereoPlayout(stereo);
            if (adm->InitPlayout()==0) adm->StartPlayout();
        }
    }
    void OnDevicesUpdated() override {
        worker->PostTask([this] { enumerate(); if (want_capture) start_capture(); });
    }
    // Signalling thread.
    Connection* find(int id) { auto it=connections.find(id); return it==connections.end() ? nullptr : it->second.get(); }
    bool stopping=false;
    void stats_tick() {
        if (stopping) return;
        for (auto& [id,c]:connections) c->log_stats();
        signaling->PostDelayedTask([this] { stats_tick(); },webrtc::TimeDelta::Seconds(5));
    }
    void open(int id, std::vector<std::string> stun) {
        auto connection=std::make_unique<Connection>(*this,id);
        auto& c=*connection; connections[id]=std::move(connection);
        webrtc::PeerConnectionInterface::RTCConfiguration config;
        config.sdp_semantics=webrtc::SdpSemantics::kUnifiedPlan;
        if (!stun.empty()) { webrtc::PeerConnectionInterface::IceServer server; server.urls=std::move(stun); config.servers.push_back(std::move(server)); }
        config.set_min_port(60000); config.set_max_port(60100);
        auto created=factory->CreatePeerConnectionOrError(config,webrtc::PeerConnectionDependencies(&c));
        if (!created.ok()) { c.fail(std::string("Could not create the connection: ")+created.error().message()); return; }
        c.pc=created.MoveValue();
        // The data channel first, then the microphone track, so the offer has the audio line then the data line.
        webrtc::DataChannelInit init; init.ordered=true;
        auto channel=c.pc->CreateDataChannelOrError("SLData",&init);
        if (!channel.ok()) { c.fail("Could not create the data channel."); return; }
        c.data=channel.MoveValue(); c.data->RegisterObserver(&c);
        webrtc::AudioOptions options;
        options.echo_cancellation=true; options.auto_gain_control=false; options.noise_suppression=true; options.highpass_filter=true;
        options.init_recording_on_send=false;
        auto source=factory->CreateAudioSource(options);
        c.track=factory->CreateAudioTrack("SLAudio",source.get());
        c.track->set_enabled(false);
        if (!c.pc->AddTrack(c.track,{"SLStream"}).ok()) { c.fail("Could not add the microphone track."); return; }
        auto offer=webrtc::make_ref_counted<OfferObserver>();
        offer->done=[this,id](std::unique_ptr<webrtc::SessionDescriptionInterface> desc) {
            auto* c=find(id); if (!c || !c->pc || !desc) return;
            std::string sdp; desc->ToString(&sdp);
            auto munged=prism::voice::sl_offer_sdp(sdp);
            auto local=webrtc::CreateSessionDescription(webrtc::SdpType::kOffer,munged);
            if (!local) { c->fail("The offer could not be rewritten."); return; }
            c->emit(prism_voice_offer,munged);
            auto observer=webrtc::make_ref_counted<LocalObserver>();
            observer->done=[this,id](webrtc::RTCError error) { if (!error.ok()) if (auto* c=find(id)) c->fail(std::string("The offer was refused locally: ")+error.message()); };
            c->pc->SetLocalDescription(std::move(local),observer);
        };
        offer->failed=[this,id](std::string why) { if (auto* c=find(id)) c->fail("No offer: "+why); };
        c.pc->CreateOffer(offer.get(),webrtc::PeerConnectionInterface::RTCOfferAnswerOptions{});
    }
};

namespace {
void Connection::emit(int kind, std::string text, std::string mid, int mline) { voice.push({kind,id,mline,std::move(mid),std::move(text)}); }
void Connection::OnConnectionChange(webrtc::PeerConnectionInterface::PeerConnectionState state) {
    using State=webrtc::PeerConnectionInterface::PeerConnectionState;
    emit(prism_voice_log,std::string("connection ")+std::string(webrtc::PeerConnectionInterface::AsString(state))+(voice.adm && voice.adm->Playing() ? ", playout running" : ", playout stopped"));
    if (state==State::kConnected) { ++disconnects; apply_volume(voice.volume.load()); emit(prism_voice_connected); }
    else if (state==State::kFailed) fail("The connection to the voice server failed.");
    else if (state==State::kDisconnected) {
        // A short drop can recover by itself; ten seconds of it is a failure.
        const int epoch=++disconnects;
        voice.signaling->PostDelayedTask([&v=voice,id=id,epoch] {
            auto* c=v.find(id);
            if (c && c->disconnects==epoch && c->pc && c->pc->peer_connection_state()==State::kDisconnected) c->fail("The connection to the voice server was lost.");
        },webrtc::TimeDelta::Seconds(10));
    }
}
void Connection::OnTrack(webrtc::scoped_refptr<webrtc::RtpTransceiverInterface> transceiver) {
    const auto track=transceiver && transceiver->receiver() ? transceiver->receiver()->track() : nullptr;
    emit(prism_voice_log,"remote track "+(track ? track->kind()+" "+track->id()+(track->enabled() ? " enabled" : " disabled") : std::string("none"))+
        ", direction "+std::to_string(int(transceiver ? transceiver->direction() : webrtc::RtpTransceiverDirection::kStopped)));
    apply_volume(voice.volume.load());
}
// Every 5 s: what arrived (audio packets and samples, data messages), what was sent, and whether the speakers run.
void Connection::log_stats() {
    if (!pc || pc->peer_connection_state()!=webrtc::PeerConnectionInterface::PeerConnectionState::kConnected) return;
    auto observer=webrtc::make_ref_counted<StatsObserver>();
    observer->done=[&v=voice,id=id](const webrtc::scoped_refptr<const webrtc::RTCStatsReport>& report) {
        auto* c=v.find(id); if (!c || !report) return;
        std::string text="stats:";
        const auto n=[](const auto& value) { return value ? std::to_string(*value) : std::string("-"); };
        for (const auto* in:report->GetStatsOfType<webrtc::RTCInboundRtpStreamStats>())
            text+=" in["+(in->kind ? *in->kind : std::string("?"))+" packets "+n(in->packets_received)+" bytes "+n(in->bytes_received)+" lost "+n(in->packets_lost)+
                " samples "+n(in->total_samples_received)+" concealed "+n(in->concealed_samples)+" level "+n(in->audio_level)+"]";
        for (const auto* out:report->GetStatsOfType<webrtc::RTCOutboundRtpStreamStats>())
            text+=" out[packets "+n(out->packets_sent)+" bytes "+n(out->bytes_sent)+"]";
        for (const auto* d:report->GetStatsOfType<webrtc::RTCDataChannelStats>())
            text+=" data["+(d->label ? *d->label : std::string("?"))+" "+(d->state ? *d->state : std::string("?"))+" in "+n(d->messages_received)+" out "+n(d->messages_sent)+"]";
        text+=v.adm && v.adm->Playing() ? " playout running" : " playout STOPPED";
        c->emit(prism_voice_log,std::move(text));
    };
    pc->GetStats(observer.get());
}
}

PRISM_VOICE_API PrismVoice* prism_voice_create(void) {
    webrtc::InitializeSSL();
    auto voice=std::make_unique<PrismVoice>();
    voice->network=webrtc::Thread::CreateWithSocketServer(); voice->network->SetName("prism voice network",nullptr);
    voice->worker=webrtc::Thread::Create(); voice->worker->SetName("prism voice worker",nullptr);
    voice->signaling=webrtc::Thread::Create(); voice->signaling->SetName("prism voice signaling",nullptr);
    if (!voice->network->Start() || !voice->worker->Start() || !voice->signaling->Start()) return nullptr;
    const bool ready=voice->worker->BlockingCall([&] {
        voice->com=SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED));
        voice->environment=std::make_unique<webrtc::Environment>(webrtc::CreateEnvironment());
        voice->adm=webrtc::CreateAudioDeviceModule(*voice->environment,webrtc::AudioDeviceModule::kPlatformDefaultAudio);
        if (!voice->adm) return false;
        voice->adm->RegisterAudioCallback(&voice->transport);
        voice->adm->SetObserver(voice.get());
        if (voice->adm->Init()!=0) { voice->adm->SetObserver(nullptr); voice->adm->RegisterAudioCallback(nullptr); voice->adm=nullptr; return false; }
        voice->enumerate();
        voice->wrapped=webrtc::make_ref_counted<DeviceModule>(voice->adm,&voice->transport);
        return true;
    });
    if (ready) {
        // Echo cancelling and noise suppression on; no automatic gain, so the Settings gain and meter mean what they
        // say. The second gain controller with its adaptive part off is only a limiter.
        webrtc::AudioProcessing::Config config;
        config.echo_canceller.enabled=true; config.echo_canceller.mobile_mode=false;
        config.noise_suppression.enabled=true; config.noise_suppression.level=webrtc::AudioProcessing::Config::NoiseSuppression::kHigh;
        config.high_pass_filter.enabled=true;
        config.gain_controller1.enabled=false;
        config.gain_controller2.enabled=true; config.gain_controller2.adaptive_digital.enabled=false;
        auto apm=webrtc::BuiltinAudioProcessingBuilder(config).Build(*voice->environment);
        voice->factory=webrtc::CreatePeerConnectionFactory(voice->network.get(),voice->worker.get(),voice->signaling.get(),voice->wrapped,
            webrtc::CreateBuiltinAudioEncoderFactory(),webrtc::CreateBuiltinAudioDecoderFactory(),nullptr,nullptr,nullptr,apm);
    }
    if (!ready || !voice->factory) {
        voice->worker->BlockingCall([&] {
            if (voice->adm) { voice->adm->SetObserver(nullptr); voice->adm->Terminate(); voice->adm->RegisterAudioCallback(nullptr); }
            voice->wrapped=nullptr; voice->adm=nullptr; voice->environment.reset(); if (voice->com) CoUninitialize();
        });
        voice->signaling->Stop(); voice->worker->Stop(); voice->network->Stop();
        return nullptr;
    }
    voice->signaling->PostTask([v=voice.get()] { v->stats_tick(); });
    return voice.release();
}

PRISM_VOICE_API void prism_voice_destroy(PrismVoice* voice) {
    if (!voice) return;
    voice->signaling->BlockingCall([&] {
        voice->stopping=true;
        for (auto& [id,connection]:voice->connections) connection->close();
        voice->connections.clear();
        voice->factory=nullptr;
    });
    voice->worker->BlockingCall([&] {
        voice->stop_capture();
        if (voice->adm->Playing()) voice->adm->StopPlayout();
        voice->adm->SetObserver(nullptr);
        voice->adm->Terminate();
        voice->adm->RegisterAudioCallback(nullptr);
        voice->wrapped=nullptr; voice->adm=nullptr;
        voice->environment.reset();
        if (voice->com) CoUninitialize();
    });
    voice->signaling->Stop(); voice->worker->Stop(); voice->network->Stop();
    delete voice;
}

PRISM_VOICE_API uint32_t prism_voice_device_revision(PrismVoice* voice) { return voice ? voice->revision.load() : 0; }

PRISM_VOICE_API int prism_voice_device_count(PrismVoice* voice, int kind) {
    if (!voice) return 0;
    std::lock_guard lock(voice->mutex);
    return int(kind==prism_voice_input ? voice->inputs.size() : voice->outputs.size());
}

PRISM_VOICE_API int prism_voice_device(PrismVoice* voice, int kind, int index, char* name, int name_size, char* id, int id_size) {
    if (!voice) return 0;
    std::lock_guard lock(voice->mutex);
    const auto& list=kind==prism_voice_input ? voice->inputs : voice->outputs;
    if (index<0 || std::size_t(index)>=list.size()) return 0;
    copy_text(list[std::size_t(index)].name,name,name_size); copy_text(list[std::size_t(index)].id,id,id_size);
    return 1;
}

PRISM_VOICE_API void prism_voice_set_input_device(PrismVoice* voice, const char* id) {
    if (!voice) return;
    voice->worker->PostTask([voice, value=std::string(id ? id : "")] {
        if (value==voice->input_id) return;
        voice->input_id=value; if (voice->want_capture) voice->start_capture();
    });
}

PRISM_VOICE_API void prism_voice_set_output_device(PrismVoice* voice, const char* id) {
    if (!voice) return;
    voice->worker->PostTask([voice, value=std::string(id ? id : "")] {
        if (value==voice->output_id && !voice->output_id.empty()) return;
        voice->output_id=value; voice->choose_output();
    });
}

PRISM_VOICE_API void prism_voice_set_capture(PrismVoice* voice, int open) {
    if (!voice) return;
    voice->worker->PostTask([voice, open=open!=0] {
        if (open==voice->want_capture) return;
        voice->want_capture=open;
        if (open) voice->start_capture(); else { voice->stop_capture(); voice->clear_error(); }
    });
}

PRISM_VOICE_API void prism_voice_set_input_gain(PrismVoice* voice, float gain) {
    if (voice && std::isfinite(gain)) voice->transport.gain.store(std::clamp(gain,0.f,16.f));
}

PRISM_VOICE_API void prism_voice_read_input(PrismVoice* voice, PrismVoiceInput* out) {
    if (!out) return;
    *out={};
    if (!voice) return;
    out->rms=voice->transport.rms(); out->peak=voice->transport.take_peak();
    out->clipped=voice->transport.clipped.load(); out->blocks=voice->transport.blocks.load();
    out->capturing=voice->recording.load() ? 1 : 0;
}

PRISM_VOICE_API int prism_voice_last_error(PrismVoice* voice, char* text, int size) {
    if (!voice) { copy_text({},text,size); return 0; }
    std::lock_guard lock(voice->mutex);
    copy_text(voice->error,text,size); return int(voice->error.size());
}

PRISM_VOICE_API int prism_voice_open(PrismVoice* voice, const char* stun_servers) {
    if (!voice) return 0;
    std::vector<std::string> stun;
    std::string list=stun_servers ? stun_servers : "";
    for (std::size_t start=0;start<list.size();) {
        auto end=list.find('\n',start); if (end==list.npos) end=list.size();
        if (end>start) stun.push_back(list.substr(start,end-start));
        start=end+1;
    }
    const int id=voice->next_id.fetch_add(1);
    voice->signaling->PostTask([voice,id,stun=std::move(stun)]() mutable { voice->open(id,std::move(stun)); });
    return id;
}

PRISM_VOICE_API void prism_voice_answer(PrismVoice* voice, int connection, const char* sdp) {
    if (!voice || !sdp) return;
    voice->signaling->PostTask([voice,connection,text=std::string(sdp)] {
        auto* c=voice->find(connection); if (!c || !c->pc) return;
        auto desc=webrtc::CreateSessionDescription(webrtc::SdpType::kAnswer,text);
        if (!desc) { c->fail("The voice server's answer could not be read."); return; }
        auto observer=webrtc::make_ref_counted<RemoteObserver>();
        observer->done=[voice,connection](webrtc::RTCError error) {
            auto* c=voice->find(connection); if (!c) return;
            if (!error.ok()) { c->fail(std::string("The voice server's answer was refused: ")+error.message()); return; }
            c->remote=true; c->emit(prism_voice_answer_applied);
            for (auto& held:c->held) c->emit(prism_voice_candidate,std::move(held.text),std::move(held.mid),held.mline);
            c->held.clear();
            if (c->gathered) c->emit(prism_voice_candidates_done);
        };
        c->pc->SetRemoteDescription(std::move(desc),observer);
    });
}

PRISM_VOICE_API void prism_voice_send(PrismVoice* voice, int connection, const char* json) {
    if (!voice || !json) return;
    voice->signaling->PostTask([voice,connection,text=std::string(json)] {
        auto* c=voice->find(connection);
        if (c && c->data && c->data->state()==webrtc::DataChannelInterface::kOpen) c->data->SendAsync(webrtc::DataBuffer(text),[](webrtc::RTCError) {});
    });
}

PRISM_VOICE_API void prism_voice_set_sending(PrismVoice* voice, int connection, int enabled) {
    if (!voice) return;
    voice->signaling->PostTask([voice,connection,enabled=enabled!=0] { if (auto* c=voice->find(connection); c && c->track) c->track->set_enabled(enabled); });
}

PRISM_VOICE_API void prism_voice_close(PrismVoice* voice, int connection) {
    if (!voice) return;
    voice->signaling->PostTask([voice,connection] {
        auto it=voice->connections.find(connection);
        if (it==voice->connections.end()) return;
        it->second->close(); voice->connections.erase(it);
        voice->push({prism_voice_closed,connection});
    });
}

PRISM_VOICE_API void prism_voice_set_output_volume(PrismVoice* voice, float volume) {
    if (!voice || !std::isfinite(volume)) return;
    const float value=std::clamp(volume,0.f,1.f);
    if (voice->volume.exchange(value)==value) return;
    voice->signaling->PostTask([voice,value] { for (auto& [id,c]:voice->connections) c->apply_volume(value); });
}

PRISM_VOICE_API int prism_voice_next_event(PrismVoice* voice, PrismVoiceEvent* event) {
    if (!voice || !event) return 0;
    std::lock_guard lock(voice->mutex);
    if (voice->events.empty()) return 0;
    voice->current=std::move(voice->events.front()); voice->events.pop_front();
    *event={voice->current.kind,voice->current.connection,voice->current.mline,voice->current.mid.c_str(),voice->current.text.c_str()};
    return 1;
}
