#pragma once

#include <AL/al.h>
#include <array>
#include <memory>
#include <string>

namespace prism {
class ParcelMusic {
public:
    explicit ParcelMusic(bool audio_ready);
    ~ParcelMusic();
    void set_url(std::string url,bool autoplay);
    void set_volume(float volume);
    void toggle();
    void update();
    bool available() const { return audio_ready_ && !url_.empty(); }
    bool active() const { return active_; }
    bool failed() const { return failed_; }

private:
    struct Worker;
    void start();
    void stop();

    bool audio_ready_,active_=false,failed_=false;
    float volume_=.5f;
    std::string url_;
    std::unique_ptr<Worker> worker_;
    ALuint source_=0;
    std::array<ALuint,6> buffers_{},free_{};
    std::size_t free_count_=0;
    int rate_=0,channels_=0;
};
}
