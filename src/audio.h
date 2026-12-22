#pragma once

#include <AL/alc.h>
#include <AL/al.h>
#include <filesystem>
#include <array>
#include <chrono>
#include <map>
#include <set>
#include <optional>
#include <span>
#include <vector>
#include <cstdint>
#include "ui_sound.h"

// Decoded 16-bit PCM, mono or stereo.
struct SoundPcm {
    int rate=0, channels=0;
    std::vector<std::int16_t> samples;
};

class Audio {
public:
    using Id = std::array<std::uint8_t,16>;
    struct Emitter { Id id; std::array<float,3> position; };
    // A sound from the world: placed at `position` (scene axes), or following `object` when `attached`.
    struct WorldPlay {
        Id sound{}, object{};
        AudioChannel channel=AudioChannel::sfx;
        std::array<float,3> position{};
        float gain=1;
        bool loop=false, attached=false;
        bool relative=false; // heard at the listener, not placed in the world (interface sounds from assets)
        bool queue=false;    // attached: waits for the object's current sound to end (one waits at a time)
    };
    Audio();
    ~Audio();
    Audio(const Audio&) = delete;
    Audio& operator=(const Audio&) = delete;
    bool ready() const { return context_ != nullptr; }
    bool load_click(const std::filesystem::path& path);
    bool play_click();
    bool load(UiSound sound, const std::filesystem::path& path, float gain = 1.f); // gain: over the file's own level
    bool play(UiSound sound);
    void set_volumes(const AudioVolumes& volumes);
    const AudioVolumes& volumes() const { return volumes_; }
    void update_typing(const std::array<float,3>& listener, const std::array<float,3>& forward,
                       std::span<const Emitter> emitters);
    std::size_t typing_count() const { return typing_sources_.size(); }
    // The wind loop while flying (UiSound::flying), on the SFX channel: a little at a hover, full from fly_full_speed
    // metres a second, easing toward that level and stopping once silent. As the reference viewer's wind, without its pitch.
    void update_flying(bool flying, float speed);
    static constexpr float fly_hover_level = .15f, fly_full_speed = 15.f, fly_rise_seconds = .4f, fly_fall_seconds = .8f;

    // World sounds. A sound plays only once its PCM is added; buffers are kept most recently used first.
    bool has_sound(const Id& sound) const { return buffers_by_id_.contains(sound); }
    void pin(const Id& sound) { pinned_.insert(sound); } // never evicted
    bool add_sound(const Id& sound, const SoundPcm& pcm);
    bool play_world(const WorldPlay& play);
    void stop_world(const Id& object);
    void stop_world();
    void set_world_gain(const Id& object, float gain);
    void move_world(const Id& object, const std::array<float,3>& position);
    // Releases sources that finished.
    void update_world();
    std::size_t world_count() const { return world_sources_.size(); }
    float world_source_gain(std::size_t index) const;

    static constexpr std::size_t world_source_limit = 48;
    static constexpr std::size_t world_buffer_bytes = 64u * 1024 * 1024;
    // World sounds fall off with distance (inverse, from the reference distance) and fade to silence between
    // fade_start and fade_end metres from the listener.
    static constexpr float world_reference_distance = 2.f, world_fade_start = 30.f, world_fade_end = 50.f;
    // A spammed llTriggerSound: at most this many copies of one sound from one object overlap.
    static constexpr std::size_t world_copies_per_object = 3;

private:
    struct Buffer { ALuint buffer=0; std::size_t bytes=0; std::uint64_t used=0; };
    struct WorldSource { ALuint source=0; Id sound{}, object{}; AudioChannel channel=AudioChannel::sfx; float gain=1; bool loop=false, attached=false, relative=false; std::uint64_t started=0; std::array<float,3> position{}; std::optional<WorldPlay> queued; };
    float channel_volume(AudioChannel channel) const { return channel==AudioChannel::gesture ? volumes_.gesture : volumes_.sfx; }
    void apply_gain(const WorldSource& source) const;
    void release(WorldSource& source);
    void evict_buffers();

    ALCdevice* device_ = nullptr;
    ALCcontext* context_ = nullptr;
    AudioVolumes volumes_{};
    std::array<float,3> listener_{};
    std::array<ALuint, static_cast<std::size_t>(UiSound::count)> buffers_{};
    std::array<ALuint, static_cast<std::size_t>(UiSound::count)> sources_{};
    std::map<Id, ALuint> typing_sources_;
    std::map<Id, Buffer> buffers_by_id_;
    std::set<Id> pinned_;
    std::size_t buffer_bytes_ = 0;
    std::uint64_t use_counter_ = 0;
    std::vector<WorldSource> world_sources_;
    float fly_level_ = 0;
    std::chrono::steady_clock::time_point fly_updated_{};
};
