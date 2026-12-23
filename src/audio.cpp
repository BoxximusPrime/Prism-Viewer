#include "audio.h"

#include <iostream>
#include <vector>
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

bool Audio::load_click(const std::filesystem::path& path) { return load(UiSound::click, path); }
bool Audio::play_click() { return play(UiSound::click); }

bool Audio::load(UiSound sound, const std::filesystem::path& path, float gain) {
    const auto index = static_cast<std::size_t>(sound);
    if (!context_ || index >= sources_.size() || sources_[index]) return false;
    auto& click_source_ = sources_[index];
    auto& click_buffer_ = buffers_[index];
    HMMIO file = mmioOpenW(const_cast<wchar_t*>(path.c_str()), nullptr, MMIO_READ | MMIO_ALLOCBUF);
    if (!file) return false;
    MMCKINFO riff{}; riff.fccType = mmioFOURCC('W','A','V','E');
    MMCKINFO fmt{}; fmt.ckid = mmioFOURCC('f','m','t',' ');
    PCMWAVEFORMAT format{};
    bool ok = mmioDescend(file, &riff, nullptr, MMIO_FINDRIFF) == 0 &&
        mmioDescend(file, &fmt, &riff, MMIO_FINDCHUNK) == 0 && fmt.cksize >= sizeof(format) &&
        mmioRead(file, reinterpret_cast<char*>(&format), sizeof(format)) == sizeof(format) &&
        format.wf.wFormatTag == WAVE_FORMAT_PCM && format.wBitsPerSample == 16 &&
        (format.wf.nChannels == 1 || format.wf.nChannels == 2) && format.wf.nSamplesPerSec > 0 &&
        mmioAscend(file, &fmt, 0) == 0;
    MMCKINFO data{}; data.ckid = mmioFOURCC('d','a','t','a');
    ok = ok && mmioDescend(file, &data, &riff, MMIO_FINDCHUNK) == 0 &&
        data.cksize > 0 && data.cksize <= 4 * 1024 * 1024 &&
        data.cksize % (format.wf.nChannels * 2) == 0;
    std::vector<char> samples(ok ? data.cksize : 0);
    if (ok) ok = mmioRead(file, samples.data(), static_cast<LONG>(samples.size())) == static_cast<LONG>(samples.size());
    mmioClose(file, 0);
    if (!ok) return false;
    if (gain != 1.f) for (std::size_t i = 0; i + 1 < samples.size(); i += 2) {
        std::int16_t value; std::memcpy(&value, &samples[i], 2);
        value = static_cast<std::int16_t>(std::clamp(std::lround(value * gain), -32768l, 32767l)); std::memcpy(&samples[i], &value, 2);
    }
    alGetError();
    alGenBuffers(1, &click_buffer_);
    alBufferData(click_buffer_, format.wf.nChannels == 1 ? AL_FORMAT_MONO16 : AL_FORMAT_STEREO16,
                 samples.data(), static_cast<ALsizei>(samples.size()), static_cast<ALsizei>(format.wf.nSamplesPerSec));
    alGenSources(1, &click_source_);
    alSourcei(click_source_, AL_BUFFER, static_cast<ALint>(click_buffer_));
    alSourcei(click_source_, AL_SOURCE_RELATIVE, AL_TRUE);
    alSourcef(click_source_, AL_GAIN, volumes_.ui);
    if (alGetError() == AL_NO_ERROR) return true;
    if (click_source_) alDeleteSources(1, &click_source_);
    if (click_buffer_) alDeleteBuffers(1, &click_buffer_);
    click_source_ = click_buffer_ = 0;
    return false;
}

bool Audio::play(UiSound sound) {
    const auto index = static_cast<std::size_t>(sound);
    if (index >= sources_.size() || !sources_[index]) return false;
    const auto click_source_ = sources_[index];
    alSourceStop(click_source_);
    alSourcePlay(click_source_);
    return alGetError() == AL_NO_ERROR;
}

void Audio::update_typing(const std::array<float,3>& listener, const std::array<float,3>& forward,
                          std::span<const Emitter> emitters) {
    if (!context_) return;
    // The listener is set here for world sounds too, whether or not the typing sound loaded.
    listener_ = listener;
    alListener3f(AL_POSITION, listener[0], listener[1], listener[2]);
    const ALfloat orientation[] = {forward[0], forward[1], forward[2], 0.f, 1.f, 0.f};
    alListenerfv(AL_ORIENTATION, orientation);
    const auto buffer = buffers_[static_cast<std::size_t>(UiSound::typing)];
    if (!buffer) return;
    for (auto it=typing_sources_.begin(); it!=typing_sources_.end();) {
        if (std::none_of(emitters.begin(), emitters.end(), [&](const Emitter& e) { return e.id == it->first; })) {
            alDeleteSources(1, &it->second); it=typing_sources_.erase(it);
        } else ++it;
    }
    for (const auto& emitter : emitters) {
        auto it=typing_sources_.find(emitter.id);
        if (it==typing_sources_.end()) {
            if (typing_sources_.size() >= 64) continue;
            ALuint source=0; alGenSources(1, &source);
            if (!source) continue;
            alSourcei(source, AL_BUFFER, static_cast<ALint>(buffer));
            alSourcef(source, AL_REFERENCE_DISTANCE, 1.f);
            alSourcef(source, AL_MAX_DISTANCE, 32.f);
            alSourcef(source, AL_GAIN, volumes_.sfx);
            it=typing_sources_.emplace(emitter.id, source).first;
            alSource3f(source, AL_POSITION, emitter.position[0], emitter.position[1], emitter.position[2]);
            alSourcePlay(source);
        } else alSource3f(it->second, AL_POSITION, emitter.position[0], emitter.position[1], emitter.position[2]);
    }
}

void Audio::update_flying(bool flying, float speed) {
    const auto source = sources_[static_cast<std::size_t>(UiSound::flying)];
    const auto now = std::chrono::steady_clock::now();
    const float seconds = fly_updated_ == decltype(fly_updated_){} ? 0.f : (std::min)(std::chrono::duration<float>(now - fly_updated_).count(), .25f);
    fly_updated_ = now;
    if (!source) return;
    float target = 0;
    if (flying) {
        const float t = std::isfinite(speed) ? std::clamp(speed / fly_full_speed, 0.f, 1.f) : 0.f;
        target = fly_hover_level + (1 - fly_hover_level) * t*t*(3-2*t);
    }
    fly_level_ += (target - fly_level_) * (1 - std::exp(-seconds / (target > fly_level_ ? fly_rise_seconds : fly_fall_seconds)));
    ALint state = AL_STOPPED; alGetSourcei(source, AL_SOURCE_STATE, &state);
    if (target == 0 && fly_level_ < .002f) {
        fly_level_ = 0;
        if (state == AL_PLAYING) alSourceStop(source);
        return;
    }
    alSourcef(source, AL_GAIN, fly_level_ * volumes_.sfx);
    if (state != AL_PLAYING) { alSourcei(source, AL_LOOPING, AL_TRUE); alSourcePlay(source); }
}

namespace {
float clamp_volume(float value, float fallback) { return std::isfinite(value) ? std::clamp(value, 0.f, 1.f) : fallback; }
}

void Audio::set_volumes(const AudioVolumes& requested) {
    AudioVolumes volumes{clamp_volume(requested.master,1), clamp_volume(requested.sfx,1), clamp_volume(requested.gesture,1),
                         clamp_volume(requested.music,.5f), clamp_volume(requested.voice,1), clamp_volume(requested.ui,1)};
    if (volumes == volumes_) return;
    volumes_ = volumes;
    if (!context_) return;
    alListenerf(AL_GAIN, volumes_.master);
    for (auto source : sources_) if (source) alSourcef(source, AL_GAIN, volumes_.ui);
    if (const auto fly = sources_[static_cast<std::size_t>(UiSound::flying)]) alSourcef(fly, AL_GAIN, fly_level_ * volumes_.sfx);
    for (const auto& [id, source] : typing_sources_) alSourcef(source, AL_GAIN, volumes_.sfx);
    for (const auto& item : world_sources_) apply_gain(item);
}

void Audio::apply_gain(const WorldSource& item) const {
    float fade = 1;
    if (!item.relative) {
        const float dx = item.position[0]-listener_[0], dy = item.position[1]-listener_[1], dz = item.position[2]-listener_[2];
        const float t = std::clamp((std::sqrt(dx*dx+dy*dy+dz*dz) - world_fade_start) / (world_fade_end - world_fade_start), 0.f, 1.f);
        fade = 1 - t*t*(3-2*t);
    }
    alSourcef(item.source, AL_GAIN, item.gain * channel_volume(item.channel) * fade);
}

bool Audio::add_sound(const Id& sound, const SoundPcm& pcm) {
    if (!context_ || buffers_by_id_.contains(sound)) return false;
    if ((pcm.channels != 1 && pcm.channels != 2) || pcm.rate <= 0 || pcm.samples.empty() ||
        pcm.samples.size() % std::size_t(pcm.channels) || pcm.samples.size() * 2 > 16u * 1024 * 1024) return false;
    // OpenAL neither places nor attenuates a stereo buffer: mix it down so world sounds are heard where they are.
    std::vector<std::int16_t> mono;
    if (pcm.channels == 2) {
        mono.resize(pcm.samples.size() / 2);
        for (std::size_t i = 0; i < mono.size(); ++i) mono[i] = static_cast<std::int16_t>((int(pcm.samples[i*2]) + int(pcm.samples[i*2+1])) / 2);
    }
    const auto& samples = pcm.channels == 2 ? mono : pcm.samples;
    alGetError();
    ALuint buffer = 0; alGenBuffers(1, &buffer);
    alBufferData(buffer, AL_FORMAT_MONO16, samples.data(), static_cast<ALsizei>(samples.size() * 2), static_cast<ALsizei>(pcm.rate));
    if (alGetError() != AL_NO_ERROR) { if (buffer) alDeleteBuffers(1, &buffer); return false; }
    const auto bytes = samples.size() * 2;
    buffers_by_id_[sound] = {buffer, bytes, ++use_counter_};
    buffer_bytes_ += bytes;
    evict_buffers();
    return true;
}

void Audio::evict_buffers() {
    while (buffer_bytes_ > world_buffer_bytes) {
        auto oldest = buffers_by_id_.end();
        for (auto it = buffers_by_id_.begin(); it != buffers_by_id_.end(); ++it) {
            const bool playing = std::any_of(world_sources_.begin(), world_sources_.end(), [&](const WorldSource& s) { return s.sound == it->first; });
            if (!playing && !pinned_.contains(it->first) && (oldest == buffers_by_id_.end() || it->second.used < oldest->second.used)) oldest = it;
        }
        if (oldest == buffers_by_id_.end()) return;
        alDeleteBuffers(1, &oldest->second.buffer);
        buffer_bytes_ -= oldest->second.bytes;
        buffers_by_id_.erase(oldest);
    }
}

void Audio::release(WorldSource& item) {
    alSourceStop(item.source);
    alDeleteSources(1, &item.source);
    item.source = 0;
}

bool Audio::play_world(const WorldPlay& play) {
    if (!context_) return false;
    const auto found = buffers_by_id_.find(play.sound);
    if (found == buffers_by_id_.end()) return false;
    found->second.used = ++use_counter_;
    const float gain = std::isfinite(play.gain) ? std::clamp(play.gain, 0.f, 1.f) : 1.f;
    // A script calling llLoopSound again with the loop already playing does not restart it (as LLViewerObject).
    if (play.attached && play.loop) for (auto& item : world_sources_)
        if (item.attached && item.loop && item.object == play.object && item.sound == play.sound) {
            item.gain = gain; item.channel = play.channel; item.position = play.position;
            alSource3f(item.source, AL_POSITION, play.position[0], play.position[1], play.position[2]);
            apply_gain(item); return true;
        }
    // Queued (llSetSoundQueueing): wait for the playing sound to end; a loop ends at its current pass.
    if (play.attached && play.queue) for (auto& item : world_sources_)
        if (item.attached && item.object == play.object) {
            item.queued = play; item.queued->queue = false;
            if (item.loop) { alSourcei(item.source, AL_LOOPING, AL_FALSE); item.loop = false; }
            return true;
        }
    // An object plays one attached sound at a time: llPlaySound and llLoopSound replace the last.
    if (play.attached) stop_world(play.object);
    // Triggered copies of one sound from one object pile up when a script repeats it: drop the oldest past a few.
    if (!play.attached && !play.relative) {
        std::size_t copies = 0; auto oldest = world_sources_.end();
        for (auto it = world_sources_.begin(); it != world_sources_.end(); ++it)
            if (!it->attached && !it->relative && it->object == play.object && it->sound == play.sound) {
                ++copies; if (oldest == world_sources_.end() || it->started < oldest->started) oldest = it;
            }
        if (copies >= world_copies_per_object) { release(*oldest); world_sources_.erase(oldest); }
    }
    if (world_sources_.size() >= world_source_limit) {
        // Take the oldest sound that does not loop, or else the oldest.
        auto victim = world_sources_.end();
        for (auto it = world_sources_.begin(); it != world_sources_.end(); ++it)
            if (!it->loop && (victim == world_sources_.end() || it->started < victim->started)) victim = it;
        if (victim == world_sources_.end()) victim = world_sources_.begin();
        release(*victim); world_sources_.erase(victim);
    }
    alGetError();
    ALuint source = 0; alGenSources(1, &source);
    if (!source || alGetError() != AL_NO_ERROR) return false;
    alSourcei(source, AL_BUFFER, static_cast<ALint>(found->second.buffer));
    alSourcef(source, AL_REFERENCE_DISTANCE, world_reference_distance);
    alSourcef(source, AL_MAX_DISTANCE, world_fade_end);
    alSourcei(source, AL_LOOPING, play.loop ? AL_TRUE : AL_FALSE);
    alSource3f(source, AL_POSITION, play.position[0], play.position[1], play.position[2]);
    if (play.relative) {alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE); alSource3f(source, AL_POSITION, 0.f, 0.f, 0.f);}
    WorldSource item{source, play.sound, play.object, play.channel, gain, play.loop, play.attached, play.relative, use_counter_, play.position, {}};
    apply_gain(item);
    alSourcePlay(source);
    if (alGetError() != AL_NO_ERROR) { alDeleteSources(1, &source); return false; }
    world_sources_.push_back(item);
    return true;
}

void Audio::stop_world(const Id& object) {
    std::erase_if(world_sources_, [&](WorldSource& item) {
        if (!item.attached || item.object != object) return false;
        release(item); return true;
    });
}

void Audio::stop_world() {
    for (auto& item : world_sources_) release(item);
    world_sources_.clear();
}

void Audio::set_world_gain(const Id& object, float gain) {
    if (!std::isfinite(gain)) return;
    gain = std::clamp(gain, 0.f, 1.f);
    for (auto& item : world_sources_) if (item.attached && item.object == object) {
        item.gain = gain; apply_gain(item);
        if (item.queued) item.queued->gain = gain;
    }
}

void Audio::move_world(const Id& object, const std::array<float,3>& position) {
    for (auto& item : world_sources_) if (item.attached && item.object == object) {
        item.position = position; alSource3f(item.source, AL_POSITION, position[0], position[1], position[2]);
    }
}

void Audio::update_world() {
    std::vector<WorldPlay> next;
    std::erase_if(world_sources_, [&](WorldSource& item) {
        ALint state = AL_STOPPED; alGetSourcei(item.source, AL_SOURCE_STATE, &state);
        if (state == AL_PLAYING || state == AL_PAUSED) { apply_gain(item); return false; }
        if (item.queued) { item.queued->position = item.position; next.push_back(*item.queued); }
        release(item); return true;
    });
    for (const auto& play : next) play_world(play);
}

float Audio::world_source_gain(std::size_t index) const {
    if (index >= world_sources_.size()) return -1;
    ALfloat gain = -1; alGetSourcef(world_sources_[index].source, AL_GAIN, &gain); return gain;
}

Audio::Audio() {
    device_ = alcOpenDevice(nullptr);
    if (device_) {
        context_ = alcCreateContext(device_, nullptr);
        if (context_ && !alcMakeContextCurrent(context_)) {
            alcDestroyContext(context_);
            context_ = nullptr;
        }
    }
    if (!context_) std::cerr << "Audio unavailable; continuing without sound.\n";
}

Audio::~Audio() {
    if (context_) {
        for (const auto& [id, source] : typing_sources_) alDeleteSources(1, &source);
        for (auto& item : world_sources_) release(item);
        for (const auto& [id, item] : buffers_by_id_) alDeleteBuffers(1, &item.buffer);
        for (auto source : sources_) if (source) alDeleteSources(1, &source);
        for (auto buffer : buffers_) if (buffer) alDeleteBuffers(1, &buffer);
        alcMakeContextCurrent(nullptr);
        alcDestroyContext(context_);
    }
    if (device_) alcCloseDevice(device_);
}
