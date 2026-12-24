#define NOMINMAX
#include "voice.h"
#include "prism_voice.h"
#include "session_http.h"
#include "runtime_paths.h"
#include <objbase.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <process.h>
#include <share.h>

namespace prism::voice {
float meter_level(float rms) {
    if (!(rms>0)) return 0;
    const float db=20.f*std::log10(std::min(rms,1.f));
    return std::clamp((db+60.f)/60.f,0.f,1.f);
}
namespace {
// A missing or broken prism_voice.dll is a delay-load exception, which leaves voice unavailable.
PrismVoice* create_engine() {
    __try { return prism_voice_create(); } __except(1) { return nullptr; }
}
}
float wave_count(float level) {
    // Quiet breathing and room noise sit below 0.3 (-42 dBFS); normal speech lights one or two waves, a raised voice three.
    return std::clamp((level-.3f)/.2f,0.f,3.f);
}

Voice::Voice() {
    status_.devices=std::make_shared<Devices>();
    {
        std::error_code ec; const auto directory=log_directory(); std::filesystem::create_directories(directory,ec);
        // Kept from other writers; where another viewer has it, this one writes voice-<pid>.log.
        log_.open(directory/L"voice.log",std::ios::binary|std::ios::trunc,_SH_DENYWR);
        if (!log_.is_open()) {log_.clear();log_.open(directory/(L"voice-"+std::to_wstring(_getpid())+L".log"),std::ios::binary|std::ios::trunc);}
    }
    // prism_voice.dll is delay-loaded: loading it and opening Windows' audio devices happen here, not at startup.
    starter_=std::thread([this] { started_.store(create_engine()); start_done_.store(true); });
    http_=std::jthread([this](std::stop_token stop) { http_loop(stop); });
}
Voice::~Voice() {
    if (starter_.joinable()) starter_.join();
    http_.request_stop(); http_changed_.notify_all();
    if (http_.joinable()) http_.join();
    // Closing the connections drops them on the server too; the courtesy logout is skipped on exit, as the reference viewer does.
    if (auto* engine=engine_ ? engine_ : started_.load()) prism_voice_destroy(engine);
}

void Voice::log(const std::string& text) {
    if (!log_) return;
    char stamp[24]; std::snprintf(stamp,sizeof(stamp),"%9.3f ",std::chrono::duration<double>(Clock::now()-log_start_).count());
    log_<<stamp<<text<<'\n'; log_.flush();
}
namespace {
std::string region_text(RegionHandle region) { return std::to_string(region>>32)+","+std::to_string(std::uint32_t(region)); }
}

void Voice::apply(const Settings& settings) {
    if (!engine_) { applied_=settings; return; } // applied once the engine has started
    if (!first_ && settings==applied_) return;
    if (first_ || settings.input!=applied_.input) prism_voice_set_input_device(engine_,settings.input.c_str());
    if (first_ || settings.output!=applied_.output) prism_voice_set_output_device(engine_,settings.output.c_str());
    if (first_ || settings.input_gain_db!=applied_.input_gain_db)
        prism_voice_set_input_gain(engine_,std::pow(10.f,std::clamp(settings.input_gain_db,-12.f,24.f)/20.f));
    // The microphone is open while voice is on, so the meters work and echo cancelling is settled before you talk.
    if (first_ || settings.enabled!=applied_.enabled) prism_voice_set_capture(engine_,settings.enabled ? 1 : 0);
    applied_=settings; first_=false;
}

void Voice::http_loop(std::stop_token stop) {
    const auto com=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    while (!stop.stop_requested()) {
        Job job;
        {
            std::unique_lock lock(http_mutex_);
            http_changed_.wait(lock,stop,[&]{return !jobs_.empty();});
            if (stop.stop_requested()) break;
            job=std::move(jobs_.front()); jobs_.pop_front();
        }
        const auto& url=job.kind==Job::candidates || job.kind==Job::done ? job.caps->signaling : job.caps->provision;
        Reply reply{job.connection,job.kind};
        if (url) {
            const auto* bytes=reinterpret_cast<const std::uint8_t*>(job.body.data());
            auto result=session::https_post(*url,{bytes,job.body.size()},session::HttpContent::llsd,stop,std::chrono::seconds(30));
            reply.status=result.status;
            reply.ok=result.error==session::HttpError::none && result.status>=200 && result.status<300;
            reply.body.assign(reinterpret_cast<const char*>(result.body.data()),result.body.size());
        }
        std::lock_guard lock(http_mutex_);
        replies_.push_back(std::move(reply));
    }
    if (SUCCEEDED(com)) CoUninitialize();
}
void Voice::post(Job job) {
    {std::lock_guard lock(http_mutex_);jobs_.push_back(std::move(job));}
    http_changed_.notify_all();
}

void Voice::close_link(Link& link) {
    if (link.closing) return;
    link.closing=true; log("#"+std::to_string(link.connection)+" closing (region "+region_text(link.region)+")");
    // Leaving politely: the server ends the session when the connection drops anyway.
    if (!link.session.empty()) post({link.connection,Job::logout,link.caps,logout_request(link.session)});
    prism_voice_close(engine_,link.connection);
    remove_participants(link.region);
}
void Voice::fail_link(Link& link, Clock::time_point now, const char* why) {
    if (link.closing) return;
    log("#"+std::to_string(link.connection)+" failed: "+why);
    // Made again after a random wait that grows to ten seconds, as the reference viewer does.
    auto& wait=backoff_[link.region];
    wait=std::min(10.f,wait+std::uniform_real_distribution<float>(.5f,1.5f)(random_));
    retry_[link.region]=now+std::chrono::duration_cast<Clock::duration>(std::chrono::duration<float>(wait));
    close_link(link);
}
void Voice::remove_participants(RegionHandle region) {
    std::erase_if(speakers_,[&](const auto& item){return item.second.region==region;});
}

void Voice::run_connections(Clock::time_point now, const World& world) {
    using namespace std::chrono_literals;
    // Which regions to be connected to: none unless voice is on and you are in the world.
    std::vector<RegionHandle> wanted;
    // A region or parcel with voice off: leave every channel, as the reference viewer does.
    if (world.online && applied_.enabled && world.avatar && world.not_allowed.empty()) {
        std::vector<RegionHandle> known;
        for (const auto& region:world.regions) if (region.caps && region.caps->provision && region.caps->signaling) known.push_back(region.handle);
        // A parcel with its own voice is one channel in your region, with no neighbours (doc/voice-protocol.md 2.4).
        if (world.parcel_channel) {if (std::find(known.begin(),known.end(),world.region)!=known.end()) wanted={world.region};}
        else wanted=voice_regions(world.avatar->position,known);
    }
    const auto parcel=wanted.empty() ? std::nullopt : world.parcel_channel;
    if (wanted!=logged_wanted_ || parcel!=logged_parcel_) {
        std::string text="regions wanted:"; for (const auto r:wanted) text+=" "+region_text(r)+(r==world.region ? "(yours)" : "");
        text+=" | online "+std::to_string(world.online)+" enabled "+std::to_string(applied_.enabled)+" avatar "+std::to_string(world.avatar.has_value())+
              " regions with caps "+std::to_string(std::count_if(world.regions.begin(),world.regions.end(),[](const auto& r){return r.caps && r.caps->provision && r.caps->signaling;}))+
              "/"+std::to_string(world.regions.size())+(world.not_allowed.empty() ? std::string() : " | "+world.not_allowed);
        text+=parcel ? " | parcel channel "+std::to_string(*parcel) : std::string(" | region channel");
        log(text); logged_wanted_=wanted; logged_parcel_=parcel;
    }
    for (auto& [id,link]:links_) if (!link.closing && (link.parcel!=parcel || std::find(wanted.begin(),wanted.end(),link.region)==wanted.end())) close_link(link);
    for (const auto region:wanted) {
        const bool linked=std::any_of(links_.begin(),links_.end(),[&](const auto& item){return item.second.region==region && !item.second.closing;});
        if (linked) continue;
        if (auto wait=retry_.find(region);wait!=retry_.end() && now<wait->second) continue;
        const auto caps=std::find_if(world.regions.begin(),world.regions.end(),[&](const auto& r){return r.handle==region;})->caps;
        const int connection=prism_voice_open(engine_,stun_servers("agni").c_str());
        if (connection>0) {Link link;link.connection=connection;link.region=region;link.parcel=parcel;link.caps=caps;links_.emplace(connection,std::move(link));
            log("#"+std::to_string(connection)+" opening to region "+region_text(region)+(parcel ? ", parcel "+std::to_string(*parcel) : std::string()));}
    }
    // What the connections report.
    PrismVoiceEvent event{};
    while (prism_voice_next_event(engine_,&event)) {
        const auto found=links_.find(event.connection);
        const std::string tag="#"+std::to_string(event.connection)+" ";
        switch (event.kind) {
        case prism_voice_log: log(tag+event.text); continue;
        case prism_voice_offer: log(tag+"offer ready, provisioning"); break;
        case prism_voice_answer_applied: log(tag+"answer applied"); break;
        case prism_voice_candidates_done: log(tag+"candidates gathered"); break;
        case prism_voice_connected: log(tag+"connected"); break;
        case prism_voice_data_open: log(tag+"data channel open"); break;
        case prism_voice_failed: log(tag+"library failure: "+event.text); break;
        case prism_voice_closed: log(tag+"closed"); break;
        case prism_voice_data: {
            const std::string_view text(event.text);
            // Joins, leaves and the version reply always; power and speaking only at first, as they come many times a second.
            const bool notable=text.find("\"j\"")!=text.npos || text.find("\"l\"")!=text.npos || text.find("\"V\"")!=text.npos;
            if (notable || logged_data_[event.connection]++<200) log(tag+"server: "+std::string(text.substr(0,1500)));
            break;
        }
        default: break;
        }
        if (event.kind==prism_voice_closed) {if (found!=links_.end()) links_.erase(found);continue;}
        if (found==links_.end() || found->second.closing) continue;
        auto& link=found->second;
        switch (event.kind) {
        case prism_voice_offer: post({link.connection,Job::provision,link.caps,provision_request(event.text,link.parcel)}); break;
        case prism_voice_answer_applied: link.answered=true; break;
        case prism_voice_candidate: link.candidates.push_back({event.mid,event.mline,event.text}); break;
        case prism_voice_candidates_done: link.gathered=true; break;
        case prism_voice_connected: link.connected=true; break;
        case prism_voice_data_open:
            link.data_open=true;link.joined=false;link.muted.clear();link.gains.clear();force_position_=true;backoff_.erase(link.region);retry_.erase(link.region);
            break;
        case prism_voice_data:
            for (const auto& update:read_server_message(event.text)) {
                if (update.agent==world.agent || std::find(world.blocked.begin(),world.blocked.end(),update.agent)!=world.blocked.end()) continue;
                if (update.joined || update.left) link.gains.erase(update.agent);
                auto speaker=speakers_.find(update.agent);
                // Everyone is reported by every region's server near them; they are added by the one they talk through.
                if (update.joined && update.primary && speaker==speakers_.end()) speaker=speakers_.emplace(update.agent,Speaker{link.region}).first;
                if (speaker==speakers_.end()) continue;
                if (update.joined && update.primary) speaker->second.region=link.region;
                if (update.left) {if (speaker->second.region==link.region) speakers_.erase(speaker);continue;}
                if (update.power) speaker->second.power=*update.power;
                if (update.speaking) speaker->second.speaking=*update.speaking;
            }
            break;
        case prism_voice_failed: fail_link(link,now,event.text); break;
        default: break;
        }
    }
    // HTTP replies.
    std::deque<Reply> replies;
    {std::lock_guard lock(http_mutex_);replies.swap(replies_);}
    for (auto& reply:replies) {
        const auto found=links_.find(reply.connection);
        if (found==links_.end() || found->second.closing || reply.kind==Job::logout) continue;
        auto& link=found->second;
        static constexpr const char* kinds[]={"provision","candidates","candidates done","logout"};
        log("#"+std::to_string(reply.connection)+" "+kinds[reply.kind]+" reply: status "+std::to_string(reply.status)+(reply.ok ? " ok" : " FAILED")+
            (reply.ok && reply.kind==Job::provision ? ", "+std::to_string(reply.body.size())+" bytes" : reply.body.empty() ? std::string() : ": "+reply.body.substr(0,600)));
        if (!reply.ok) {fail_link(link,now,"request failed");continue;}
        if (reply.kind==Job::provision) {
            const auto answer=read_provision_reply(reply.body);
            if (!answer) {log("#"+std::to_string(link.connection)+" provision reply without an answer: "+reply.body.substr(0,600));fail_link(link,now,"no answer");continue;}
            link.session=answer->viewer_session;
            prism_voice_answer(engine_,link.connection,answer->sdp.c_str());
        }
    }
    // Ten times a second: candidates, joins, which connection carries the microphone, and where you are.
    if (now-tick_<100ms) return;
    tick_=now;
    const bool talking=talking_ && !world.teleporting && world.not_allowed.empty();
    std::optional<std::string> position;
    if (world.avatar && !world.teleporting) {
        Pose speaker=*world.avatar;speaker.position[2]+=1.0; // the head, about
        position=position_message(speaker,world.camera);
    }
    if (world.teleporting) force_position_=true;
    const bool send_position=position && (force_position_ || *position!=sent_position_);
    bool connected=false, sent=false;
    for (auto& [id,link]:links_) {
        if (link.closing) continue;
        if (link.answered && !link.session.empty()) {
            if (!link.candidates.empty()) {post({link.connection,Job::candidates,link.caps,candidates_request(link.candidates,link.session)});link.candidates.clear();}
            else if (link.gathered && !link.done_sent) {post({link.connection,Job::done,link.caps,candidates_done_request(link.session)});link.done_sent=true;}
        }
        link.primary=link.region==world.region;
        if (!link.connected || !link.data_open) continue;
        connected|=link.primary;
        // Joined first as a neighbour, then as primary where this is your region, and again when that changes.
        if (!link.joined || link.joined_primary!=link.primary) {
            prism_voice_send(engine_,link.connection,join_message(link.joined && link.primary).c_str());
            log("#"+std::to_string(link.connection)+" sent "+join_message(link.joined && link.primary)+(link.primary ? " (your region)" : " (neighbour)"));
            link.joined_primary=link.joined && link.primary; link.joined=true;
        }
        {
            std::vector<std::pair<AgentId,bool>> changes;
            for (const auto& agent:world.blocked) if (!link.muted.contains(agent)) changes.emplace_back(agent,true);
            for (const auto& agent:link.muted) if (std::find(world.blocked.begin(),world.blocked.end(),agent)==world.blocked.end()) changes.emplace_back(agent,false);
            if (!changes.empty()) {
                prism_voice_send(engine_,link.connection,mute_message(changes).c_str());
                for (const auto& [agent,mute]:changes) if (mute) link.muted.insert(agent); else link.muted.erase(agent);
            }
            // Louder or quieter, for those here now: told again each time they join.
            std::vector<std::pair<AgentId,float>> gains;
            for (const auto& [agent,speaker]:speakers_) {
                const auto wanted=world.gains.find(agent);const auto told=link.gains.find(agent);
                const float gain=wanted==world.gains.end() ? 1.f : wanted->second;
                if (gain!=(told==link.gains.end() ? 1.f : told->second)) gains.emplace_back(agent,gain);
            }
            if (!gains.empty()) {
                prism_voice_send(engine_,link.connection,gain_message(gains).c_str());
                for (const auto& [agent,gain]:gains) link.gains[agent]=gain;
            }
        }
        // Only your region's server hears you: the others would send you to everyone twice.
        const bool sending=link.primary && talking;
        if (sending!=link.sending) {prism_voice_set_sending(engine_,link.connection,sending ? 1 : 0);link.sending=sending;log("#"+std::to_string(link.connection)+(sending ? " microphone on" : " microphone off"));}
        if (send_position) {
            prism_voice_send(engine_,link.connection,position->c_str());sent=true;
            if (const int count=logged_positions_[link.connection]++;count<3 || count%100==0) log("#"+std::to_string(link.connection)+" sent position "+*position);
        }
    }
    if (sent) {sent_position_=*position;force_position_=false;}
    for (const auto& agent:world.blocked) speakers_.erase(agent);
    if (connected!=status_.connected) log(connected ? "in your region's voice channel" : "not in your region's voice channel");
    if (speakers_.size()!=logged_speakers_) {logged_speakers_=speakers_.size();log("people in voice: "+std::to_string(speakers_.size()));}
    status_.connected=connected;
}

const Status& Voice::update(Clock::time_point now, const World& world) {
    using namespace std::chrono_literals;
    if (!engine_ && status_.starting && start_done_.load()) {
        starter_.join(); engine_=started_.load(); status_.starting=false; status_.available=engine_!=nullptr;
        if (engine_) { const auto wanted=applied_; first_=true; apply(wanted); }
        else status_.error="Voice is unavailable: the audio devices could not be opened.";
    }
    status_.not_allowed=world.online ? world.not_allowed : std::string{};
    status_.enabled=applied_.enabled && engine_; status_.talking=talking_ && status_.enabled && status_.not_allowed.empty();
    if (!engine_) return status_;
    if (const auto revision=prism_voice_device_revision(engine_);revision!=revision_) {
        auto devices=std::make_shared<Devices>(); devices->revision=revision;
        std::array<char,512> name{}, id{};
        for (int kind:{int(prism_voice_input),int(prism_voice_output)}) {
            auto& list=kind==prism_voice_input ? devices->inputs : devices->outputs;
            for (int i=0, n=prism_voice_device_count(engine_,kind);i<n;++i)
                if (prism_voice_device(engine_,kind,i,name.data(),int(name.size()),id.data(),int(id.size()))) list.push_back({name.data(),id.data()});
        }
        status_.devices=std::move(devices); revision_=revision;
    }
    PrismVoiceInput input{}; prism_voice_read_input(engine_,&input);
    if (input.blocks!=blocks_) { blocks_=input.blocks; audio_seen_=now; }
    status_.capturing=input.capturing && now-audio_seen_<500ms;
    if (input.clipped!=clipped_) { clipped_=input.clipped; clip_until_=now+600ms; }
    // The meter rises at once and falls over about a quarter second, so speech reads as a steady bar.
    const float dt=last_==Clock::time_point{} ? 0.f : std::chrono::duration<float>(now-last_).count();
    last_=now;
    const float target=status_.capturing ? meter_level(input.rms) : 0.f;
    level_=target>=level_ ? target : target+(level_-target)*std::exp(-std::clamp(dt,0.f,1.f)/.12f);
    status_.input={level_,status_.capturing && now<clip_until_};
    std::array<char,256> error{}; prism_voice_last_error(engine_,error.data(),int(error.size()));
    status_.error=error.data();
    if (const float volume=std::clamp(world.volume,0.f,1.f);volume!=volume_) {prism_voice_set_output_volume(engine_,volume);volume_=volume;}
    run_connections(now,world);
    // Other people: the server's power (0..1) while they speak, on the same scale as the waves of your own level.
    // The reference viewer draws its loudest step from 0.7; that is drawn red here.
    status_.participants.clear();
    if (status_.connected) for (const auto& [id,speaker]:speakers_) {
        Participant participant;participant.speaking=speaker.speaking;
        if (speaker.speaking) participant.speech={.3f+std::clamp(speaker.power/.7f,0.f,1.f)*.6f,speaker.power>=.7f};
        status_.participants.emplace(id,participant);
    }
    return status_;
}
}
