#pragma once

#include "audio.h"
#include "session_http.h"
#include "world_protocol.h"
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <thread>
#include <vector>

namespace prism {

// A Second Life sound asset (Ogg Vorbis) as 16-bit PCM, played as 44.1 kHz mono whatever its header says (as the
// Second Life viewer). Empty for anything else, or longer than two minutes.
std::optional<SoundPcm> decode_sound_asset(std::span<const std::uint8_t> bytes);

// Fetches and decodes sound assets on two threads of its own. A sound that failed is not asked for again for a
// while. Results are taken on the main thread, which gives them to Audio.
class SoundAssets {
public:
    using Fetch = std::function<session::HttpResult(const session::Uuid&, std::stop_token)>;
    struct Result { session::Uuid id{}; std::shared_ptr<const SoundPcm> pcm; }; // no pcm: failed
    explicit SoundAssets(Fetch fetch, unsigned threads = 2);
    ~SoundAssets();
    SoundAssets(const SoundAssets&) = delete;
    SoundAssets& operator=(const SoundAssets&) = delete;
    // False when the sound is already asked for, failed lately, or too many are waiting.
    bool request(const session::Uuid& id);
    std::vector<Result> take();
private:
    void run(std::stop_token stop);
    Fetch fetch_;
    std::mutex mutex_;
    std::condition_variable_any changed_;
    std::deque<session::Uuid> queue_;
    std::vector<session::Uuid> active_;
    std::vector<Result> done_;
    std::vector<std::pair<session::Uuid, std::chrono::steady_clock::time_point>> failed_;
    std::vector<std::jthread> threads_; // last: joined first
};

// Plays what the world worker classified (world::SoundPlay) through Audio, fetching each sound the first time it
// is heard. A sound waits for its asset up to a few seconds; attached sounds follow their objects.
class WorldSounds {
public:
    WorldSounds(Audio& audio, SoundAssets& assets) : audio_(audio), assets_(assets) {}
    void update(std::vector<world::SoundPlay> plays, const std::shared_ptr<const world::SoundPositions>& positions);
    std::size_t pending() const { return pending_.size(); }
    // An interface sound from a grid asset, heard at the listener; fetched the first time it is played.
    void play_interface(const session::Uuid& sound);
    // An interface sound fetched as soon as it can be and never evicted, as the reference viewer preloads its own.
    void keep(const session::Uuid& sound) { audio_.pin(sound); kept_.push_back(sound); }
private:
    std::vector<session::Uuid> kept_;
    std::chrono::steady_clock::time_point kept_check_{};
    struct Pending { Audio::WorldPlay play; std::chrono::steady_clock::time_point since; };
    Audio& audio_;
    SoundAssets& assets_;
    std::vector<Pending> pending_;
    std::uint64_t positions_revision_ = 0;
};

}
