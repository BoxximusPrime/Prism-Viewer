#include "world_sounds.h"
#include "io_counters.h"

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"

#include <algorithm>
#include <cstdlib>
#include <cstdio>

namespace prism {
namespace {
using Clock = std::chrono::steady_clock;
// Scene axes are y up: Second Life's (x,y,z) is (x,z,-y).
std::array<float,3> scene_point(const world::Vec3& p) { return {p[0], p[2], -p[1]}; }
// PRISM_SOUND_LOG=<file>: every sound message and decoded asset, for diagnosing scripted sound.
std::FILE* sound_log() {
    static std::FILE* file = [] { const char* path = std::getenv("PRISM_SOUND_LOG"); return path && *path ? std::fopen(path, "w") : nullptr; }();
    return file;
}
std::string short_id(const session::Uuid& id) { char text[9]; std::snprintf(text, sizeof text, "%02x%02x%02x%02x", id[0], id[1], id[2], id[3]); return text; }
double log_ms() { static const auto start = Clock::now(); return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }
}

std::optional<SoundPcm> decode_sound_asset(std::span<const std::uint8_t> bytes) {
    if (bytes.size() < 4 || bytes.size() > 8u * 1024 * 1024 || bytes[0] != 'O' || bytes[1] != 'g' || bytes[2] != 'g' || bytes[3] != 'S') return {};
    int error = 0;
    auto* vorbis = stb_vorbis_open_memory(bytes.data(), int(bytes.size()), &error, nullptr);
    if (!vorbis) return {};
    const auto info = stb_vorbis_get_info(vorbis);
    const auto frames = stb_vorbis_stream_length_in_samples(vorbis);
    const int channels = info.channels;
    // As LLVorbisDecodeState: the header's rate and channels are ignored and the interleaved samples play as 44.1 kHz
    // mono. Creators rely on it, packing long mono audio as "stereo" at four times the rate to pass the length check.
    SoundPcm pcm; pcm.rate = 44100; pcm.channels = 1;
    if ((channels != 1 && channels != 2) || !frames || std::size_t(frames) * std::size_t(channels) > std::size_t(pcm.rate) * 120u) {
        stb_vorbis_close(vorbis); return {};
    }
    pcm.samples.resize(std::size_t(frames) * std::size_t(channels));
    const int got = stb_vorbis_get_samples_short_interleaved(vorbis, channels, pcm.samples.data(), int(pcm.samples.size()));
    stb_vorbis_close(vorbis);
    if (got <= 0) return {};
    pcm.samples.resize(std::size_t(got) * std::size_t(channels));
    return pcm;
}

SoundAssets::SoundAssets(Fetch fetch, unsigned threads) : fetch_(std::move(fetch)) {
    for (unsigned i = 0; i < std::max(1u, threads); ++i) threads_.emplace_back([this](std::stop_token stop) { counters::name_thread("Sounds"); run(stop); });
}

SoundAssets::~SoundAssets() {
    for (auto& thread : threads_) thread.request_stop();
    changed_.notify_all();
    threads_.clear();
}

bool SoundAssets::request(const session::Uuid& id) {
    if (id == session::Uuid{}) return false;
    std::lock_guard lock(mutex_);
    const auto now = Clock::now();
    std::erase_if(failed_, [&](const auto& item) { return item.second <= now; });
    const auto has = [&](const auto& list) { return std::find(list.begin(), list.end(), id) != list.end(); };
    if (has(queue_) || has(active_) || queue_.size() >= 64 ||
        std::any_of(failed_.begin(), failed_.end(), [&](const auto& item) { return item.first == id; }) ||
        std::any_of(done_.begin(), done_.end(), [&](const Result& item) { return item.id == id; })) return false;
    queue_.push_back(id);
    changed_.notify_one();
    return true;
}

std::vector<SoundAssets::Result> SoundAssets::take() {
    std::lock_guard lock(mutex_);
    return std::exchange(done_, {});
}

void SoundAssets::run(std::stop_token stop) {
    while (!stop.stop_requested()) {
        session::Uuid id{};
        {
            std::unique_lock lock(mutex_);
            if (!changed_.wait(lock, stop, [&] { return !queue_.empty(); })) return;
            id = queue_.front(); queue_.pop_front(); active_.push_back(id);
        }
        auto response = fetch_(id, stop);
        std::shared_ptr<const SoundPcm> pcm;
        if (response.error == session::HttpError::none)
            if (auto decoded = decode_sound_asset(response.body)) pcm = std::make_shared<const SoundPcm>(std::move(*decoded));
        std::lock_guard lock(mutex_);
        std::erase(active_, id);
        if (response.error == session::HttpError::cancelled) continue;
        // Not yet able to ask (no capability) is retried soon; a missing or unreadable sound much later.
        const bool soon = response.error == session::HttpError::not_ready || response.error == session::HttpError::capability_unavailable;
        if (!pcm) failed_.emplace_back(id, Clock::now() + (soon ? std::chrono::seconds(5) : std::chrono::seconds(120)));
        if (done_.size() < 256) done_.push_back({id, std::move(pcm)});
    }
}

void WorldSounds::play_interface(const session::Uuid& sound) {
    if (!audio_.ready()) return;
    Audio::WorldPlay item{}; item.sound = sound; item.relative = true;
    if (audio_.has_sound(sound)) { audio_.play_world(item); return; }
    assets_.request(sound);
    if (pending_.size() >= 64) pending_.erase(pending_.begin());
    pending_.push_back({item, Clock::now()});
}

void WorldSounds::update(std::vector<world::SoundPlay> plays, const std::shared_ptr<const world::SoundPositions>& positions) {
    if (!audio_.ready()) return;
    const auto now = Clock::now();
    audio_.update_world();
    if (now >= kept_check_) { kept_check_ = now + std::chrono::seconds(5); for (const auto& id : kept_) if (!audio_.has_sound(id)) assets_.request(id); }
    for (auto& result : assets_.take()) {
        if (auto* log = sound_log()) {
            if (result.pcm) std::fprintf(log, "%10.1f asset %s rate=%d channels=%d seconds=%.3f\n", log_ms(), short_id(result.id).c_str(), result.pcm->rate,
                                         result.pcm->channels, double(result.pcm->samples.size()) / result.pcm->channels / result.pcm->rate);
            else std::fprintf(log, "%10.1f asset %s failed\n", log_ms(), short_id(result.id).c_str());
            std::fflush(log);
        }
        if (result.pcm) audio_.add_sound(result.id, *result.pcm);
        std::erase_if(pending_, [&](const Pending& item) {
            if (item.play.sound != result.id) return false;
            if (result.pcm) audio_.play_world(item.play);
            return true;
        });
    }
    // A one-shot sound heard late is worse than not heard; a loop is still wanted.
    std::erase_if(pending_, [&](const Pending& item) { return now - item.since > (item.play.loop ? std::chrono::seconds(30) : std::chrono::seconds(4)); });
    for (const auto& play : plays) {
        using Action = world::SoundPlay::Action;
        if (auto* log = sound_log()) {
            static constexpr const char* actions[] = {"play", "stop", "gain", "stop_all"};
            std::fprintf(log, "%10.1f %s %s sound=%s object=%s flags=0x%02x gain=%.2f %s ready=%d playing=%zu\n", log_ms(), actions[int(play.action)],
                         play.attached ? "attached" : "trigger", short_id(play.sound).c_str(), short_id(play.object).c_str(), play.flags, play.gain,
                         play.channel == world::SoundPlay::Channel::gesture ? "gesture" : "sfx", int(audio_.has_sound(play.sound)), audio_.world_count());
            std::fflush(log);
        }
        const auto for_object = [&](const Pending& item) { return item.play.attached && item.play.object == play.object; };
        if (play.action == Action::stop_all) { audio_.stop_world(); pending_.clear(); continue; }
        if (play.action == Action::stop) { audio_.stop_world(play.object); std::erase_if(pending_, for_object); continue; }
        if (play.action == Action::gain) {
            audio_.set_world_gain(play.object, play.gain);
            for (auto& item : pending_) if (for_object(item)) item.play.gain = play.gain;
            continue;
        }
        Audio::WorldPlay item{play.sound, play.object, play.channel == world::SoundPlay::Channel::gesture ? AudioChannel::gesture : AudioChannel::sfx,
                              scene_point(play.position), play.gain, play.loop, play.attached};
        item.queue = play.queue;
        if (play.attached && !play.queue) std::erase_if(pending_, for_object);
        if (audio_.has_sound(play.sound)) { audio_.play_world(item); continue; }
        if (play.attached) { if (!play.queue) audio_.stop_world(play.object); }
        // While a sound downloads, a script repeating it queues one copy, not a burst that plays at once on arrival.
        else std::erase_if(pending_, [&](const Pending& p) { return !p.play.attached && !p.play.relative && p.play.object == play.object && p.play.sound == play.sound; });
        assets_.request(play.sound);
        if (pending_.size() >= 64) pending_.erase(pending_.begin());
        pending_.push_back({item, now});
    }
    if (positions && positions->revision != positions_revision_) {
        positions_revision_ = positions->revision;
        for (const auto& [object, position] : positions->items) {
            const auto point = scene_point(position);
            audio_.move_world(object, point);
            for (auto& item : pending_) if (item.play.attached && item.play.object == object) item.play.position = point;
        }
    }
}

}
