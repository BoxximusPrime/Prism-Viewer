#include "parcel_music.h"
#include "public_address.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <curl/curl.h>
#include <mpg123.h>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <span>
#include <string_view>
#include <thread>
#include <vector>

namespace prism {
namespace {
using Clock=std::chrono::steady_clock;
using namespace std::chrono_literals;

// Parcel URLs and redirects must not connect to services on the viewer's LAN.
curl_socket_t open_public_socket(void*,curlsocktype,curl_sockaddr* address)
{
    if (!public_address(address->family,&address->addr,address->addrlen)) return CURL_SOCKET_BAD;
    return socket(address->family,address->socktype,address->protocol);
}

struct Libraries {
    bool curl=curl_global_init(CURL_GLOBAL_DEFAULT)==CURLE_OK;
    bool mp3=mpg123_init()==MPG123_OK;
    ~Libraries() { if (mp3) mpg123_exit(); if (curl) curl_global_cleanup(); }
};

// A stream's text as UTF-8: most send that, older ones Windows-1252. Control characters and outer spaces go.
std::string stream_text(std::string_view text)
{
    std::string out;
    if (!text.empty()) {
        const bool utf8=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0)>0;
        std::wstring wide(std::size_t(MultiByteToWideChar(utf8?CP_UTF8:1252,0,text.data(),int(text.size()),nullptr,0)),L'\0');
        MultiByteToWideChar(utf8?CP_UTF8:1252,0,text.data(),int(text.size()),wide.data(),int(wide.size()));
        std::erase_if(wide,[](wchar_t c){return c<32 || c==127;});
        out.resize(std::size_t(WideCharToMultiByte(CP_UTF8,0,wide.data(),int(wide.size()),nullptr,0,nullptr,nullptr)));
        WideCharToMultiByte(CP_UTF8,0,wide.data(),int(wide.size()),out.data(),int(out.size()),nullptr,nullptr);
    }
    const auto first=out.find_first_not_of(' ');
    return first==out.npos?std::string{}:out.substr(first,out.find_last_not_of(' ')-first+1);
}
}

struct ParcelMusic::Worker {
    struct Block {
        long rate=0;
        int channels=0;
        std::vector<unsigned char> pcm;
    };
    std::mutex mutex;
    std::condition_variable_any changed;
    std::atomic_uint64_t generation=0;
    std::string url,title,station; // title and station: as the stream gives them (ICY)
    std::deque<Block> blocks;
    bool finished=true,failed=false;

    struct Download {
        Worker& owner;
        std::stop_token stop;
        std::uint64_t generation;
        mpg123_handle* decoder;
        Block block;
        Clock::time_point last_audio=Clock::now();
        std::size_t interval=0,audio_left=0,metadata_left=0,undecoded_bytes=0;
        bool decoded=false;
        std::string metadata; // the block being read, StreamTitle='...';

        bool current() const { return !stop.stop_requested() && owner.generation==generation; }

        bool flush()
        {
            if (block.pcm.empty()) return true;
            std::unique_lock lock(owner.mutex);
            owner.changed.wait(lock,stop,[&]{return !current() || owner.blocks.size()<16;});
            if (!current()) return false;
            owner.blocks.push_back({block.rate,block.channels,std::move(block.pcm)});
            block.pcm.clear();
            return true;
        }

        bool decode(std::span<const unsigned char> data)
        {
            undecoded_bytes+=data.size();
            if (undecoded_bytes>2*1024*1024 || mpg123_feed(decoder,data.data(),data.size())!=MPG123_OK)
                return false;
            while (current()) {
                unsigned char* samples=nullptr;
                std::size_t size=0;
                const int result=mpg123_decode_frame64(decoder,nullptr,&samples,&size);
                if (result==MPG123_NEW_FORMAT) {
                    int encoding=0;
                    if (!flush() || mpg123_getformat(decoder,&block.rate,&block.channels,&encoding)!=MPG123_OK ||
                        block.rate<=0 || (block.channels!=1 && block.channels!=2) || encoding!=MPG123_ENC_SIGNED_16)
                        return false;
                    continue;
                }
                if (result==MPG123_NEED_MORE || result==MPG123_DONE) return true;
                if (result!=MPG123_OK) return false;
                if (size) {
                    decoded=true;
                    undecoded_bytes=0;
                    last_audio=Clock::now();
                    block.pcm.insert(block.pcm.end(),samples,samples+size);
                    if (block.pcm.size()>=16384 && !flush()) return false;
                }
            }
            return false;
        }

        void publish(std::string Worker::* field,std::string value)
        {
            std::lock_guard lock(owner.mutex);
            if (current()) owner.*field=std::move(value);
        }

        void read_metadata()
        {
            constexpr std::string_view key="StreamTitle='";
            if (const auto at=metadata.find(key);at!=metadata.npos) {
                const auto begin=at+key.size();
                auto end=metadata.find("';",begin); // a title may have apostrophes of its own
                if (end==metadata.npos) end=metadata.rfind('\'');
                if (end!=metadata.npos && end>=begin) publish(&Worker::title,stream_text(std::string_view(metadata).substr(begin,end-begin)));
            }
            metadata.clear();
        }

        bool write(std::span<const unsigned char> data)
        {
            while (!data.empty() && current()) {
                if (metadata_left) {
                    const auto count=std::min(metadata_left,data.size());
                    metadata.append(reinterpret_cast<const char*>(data.data()),count);
                    metadata_left-=count;
                    data=data.subspan(count);
                    if (!metadata_left) read_metadata();
                } else if (interval && !audio_left) {
                    metadata_left=std::size_t(data.front())*16;
                    audio_left=interval;
                    data=data.subspan(1);
                } else {
                    const auto count=interval?std::min(audio_left,data.size()):data.size();
                    if (!decode(data.first(count))) return false;
                    if (interval) audio_left-=count;
                    data=data.subspan(count);
                }
            }
            return data.empty() && current();
        }

        void header(std::string_view line)
        {
            if (line.starts_with("HTTP/") || line.starts_with("ICY ")) {
                interval=audio_left=metadata_left=0;metadata.clear();
            } else if (line.size()>=9 && _strnicmp(line.data(),"icy-name:",9)==0) {
                publish(&Worker::station,stream_text(line.substr(9)));
            } else if (line.size()>=12 && _strnicmp(line.data(),"icy-metaint:",12)==0) {
                const auto value=line.substr(12);
                const auto first=value.find_first_not_of(" \t");
                const auto last=value.find_last_not_of(" \t\r\n");
                if (first==value.npos || last==value.npos || first>last) return;
                std::size_t bytes=0;
                const auto* end=value.data()+last+1;
                const auto parsed=std::from_chars(value.data()+first,end,bytes);
                if (parsed.ec==std::errc{} && parsed.ptr==end) interval=audio_left=bytes;
            }
        }
    };

    Worker() : thread([this](std::stop_token stop){run(stop);}) {}

    void request(std::string next)
    {
        std::lock_guard lock(mutex);
        url=std::move(next);
        ++generation;
        blocks.clear();title.clear();station.clear();
        finished=url.empty();
        failed=false;
        changed.notify_all();
    }

    bool transfer(std::stop_token stop,std::uint64_t id,const std::string& stream)
    {
        static const Libraries libraries;
        if (!libraries.curl || !libraries.mp3) return false;
        std::unique_ptr<mpg123_handle,decltype(&mpg123_delete)> decoder(mpg123_new(nullptr,nullptr),mpg123_delete);
        if (!decoder || mpg123_param(decoder.get(),MPG123_ADD_FLAGS,
            MPG123_QUIET|MPG123_IGNORE_STREAMLENGTH|MPG123_SKIP_ID3V2,0)!=MPG123_OK ||
            mpg123_format_none(decoder.get())!=MPG123_OK ||
            mpg123_format2(decoder.get(),0,MPG123_MONO|MPG123_STEREO,MPG123_ENC_SIGNED_16)!=MPG123_OK ||
            mpg123_open_feed(decoder.get())!=MPG123_OK) return false;
        Download download{*this,stop,id,decoder.get()};

        std::unique_ptr<CURL,decltype(&curl_easy_cleanup)> easy(curl_easy_init(),curl_easy_cleanup);
        std::unique_ptr<CURLM,decltype(&curl_multi_cleanup)> multi(curl_multi_init(),curl_multi_cleanup);
        std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> icy(
            curl_slist_append(nullptr,"ICY 200 OK"),curl_slist_free_all);
        std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> request(
            curl_slist_append(nullptr,"Icy-MetaData: 1"),curl_slist_free_all); // the songs' titles, among the audio
        if (!easy || !multi || !icy || !request) return false;
        const auto set=[&](CURLoption option,auto value) {return curl_easy_setopt(easy.get(),option,value)==CURLE_OK;};
        if (!set(CURLOPT_URL,stream.c_str()) || !set(CURLOPT_PROXY,"") ||
            !set(CURLOPT_PROTOCOLS_STR,"http,https") || !set(CURLOPT_REDIR_PROTOCOLS_STR,"http,https") ||
            !set(CURLOPT_DISALLOW_USERNAME_IN_URL,1L) || !set(CURLOPT_OPENSOCKETFUNCTION,open_public_socket) ||
            !set(CURLOPT_FOLLOWLOCATION,1L) || !set(CURLOPT_MAXREDIRS,5L) ||
            !set(CURLOPT_CONNECTTIMEOUT_MS,8000L) || !set(CURLOPT_FAILONERROR,1L) ||
            !set(CURLOPT_USERAGENT,"Prism") || !set(CURLOPT_HTTP200ALIASES,icy.get()) || !set(CURLOPT_HTTPHEADER,request.get()) ||
            !set(CURLOPT_WRITEDATA,&download) || !set(CURLOPT_HEADERDATA,&download) ||
            !set(CURLOPT_WRITEFUNCTION,+[](char* data,std::size_t size,std::size_t count,void* context)->std::size_t {
                try {
                    auto& stream=*static_cast<Download*>(context);
                    const auto length=size*count;
                    return stream.write({reinterpret_cast<unsigned char*>(data),length})?length:0;
                } catch (...) { return 0; }
            }) ||
            !set(CURLOPT_HEADERFUNCTION,+[](char* data,std::size_t size,std::size_t count,void* context)->std::size_t {
                static_cast<Download*>(context)->header({data,size*count});
                return size*count;
            }) || curl_multi_add_handle(multi.get(),easy.get())!=CURLM_OK) return false;

        bool success=false;
        while (download.current()) {
            int running=0;
            if (curl_multi_perform(multi.get(),&running)!=CURLM_OK) break;
            if (!running) {
                int remaining=0;
                if (auto* result=curl_multi_info_read(multi.get(),&remaining);result && result->msg==CURLMSG_DONE)
                    success=result->data.result==CURLE_OK;
                break;
            }
            if (Clock::now()-download.last_audio>=12s || curl_multi_poll(multi.get(),nullptr,0,100,nullptr)!=CURLM_OK) break;
        }
        curl_multi_remove_handle(multi.get(),easy.get());
        return download.current() && download.flush() && download.decoded && success;
    }

    void run(std::stop_token stop)
    {
        std::uint64_t id=0;
        while (!stop.stop_requested()) {
            std::string stream;
            {
                std::unique_lock lock(mutex);
                if (!changed.wait(lock,stop,[&]{return generation!=id;})) return;
                id=generation;
                stream=url;
            }
            if (stream.empty()) continue;
            bool success=false;
            try { success=transfer(stop,id,stream); } catch (...) {}
            std::lock_guard lock(mutex);
            if (generation==id) {
                finished=true;
                failed=!success;
            }
        }
    }

    std::jthread thread;
};

ParcelMusic::ParcelMusic(bool audio_ready) : audio_ready_(audio_ready) {}

ParcelMusic::~ParcelMusic()
{
    stop();
    worker_.reset();
    if (source_) alDeleteSources(1,&source_);
    if (buffers_[0]) alDeleteBuffers(static_cast<ALsizei>(buffers_.size()),buffers_.data());
}

void ParcelMusic::set_url(std::string url,bool autoplay)
{
    if (url==url_) return;
    stop();
    url_=std::move(url);
    failed_=false;
    if (autoplay && available()) start();
}

void ParcelMusic::set_volume(float volume)
{
    if (!std::isfinite(volume)) return;
    volume_=std::clamp(volume,0.f,1.f);
    if (source_) alSourcef(source_,AL_GAIN,volume_);
}

void ParcelMusic::toggle()
{
    if (active_) stop();
    else if (available()) start();
}

void ParcelMusic::start()
{
    failed_=false;
    if (!source_) {
        alGetError();
        alGenSources(1,&source_);
        alGenBuffers(static_cast<ALsizei>(buffers_.size()),buffers_.data());
        if (alGetError()!=AL_NO_ERROR) {
            if (source_) alDeleteSources(1,&source_);
            if (buffers_[0]) alDeleteBuffers(static_cast<ALsizei>(buffers_.size()),buffers_.data());
            source_=0;
            buffers_.fill(0);
            failed_=true;
            return;
        }
        alSourcei(source_,AL_SOURCE_RELATIVE,AL_TRUE);
        alSourcef(source_,AL_ROLLOFF_FACTOR,0.f);
        alSourcef(source_,AL_GAIN,volume_);
    }
    free_=buffers_;
    free_count_=free_.size();
    alSourceRewind(source_);
    if (!worker_) worker_=std::make_unique<Worker>();
    worker_->request(url_);
    title_.clear();station_.clear();started_.reset();
    active_=true;
}

void ParcelMusic::stop()
{
    if (!active_) return;
    worker_->request({});
    alSourceStop(source_);
    alSourcei(source_,AL_BUFFER,0);
    active_=false;
}

void ParcelMusic::update()
{
    if (!active_) return;
    alGetError();
    ALint processed=0,queued=0,state=0;
    alGetSourcei(source_,AL_SOURCE_STATE,&state);
    alGetSourcei(source_,AL_BUFFERS_PROCESSED,&processed);
    while (processed-- > 0 && free_count_<free_.size())
        alSourceUnqueueBuffers(source_,1,&free_[free_count_++]);
    // A stopped source counts queued buffers as processed, even during rebuffering.
    if (state==AL_STOPPED) alSourceRewind(source_);
    alGetSourcei(source_,AL_BUFFERS_QUEUED,&queued);
    bool finished=false,failed=false,format_boundary=false;
    {
        std::lock_guard lock(worker_->mutex);
        while (free_count_ && !worker_->blocks.empty()) {
            auto& block=worker_->blocks.front();
            if (queued && (rate_!=block.rate || channels_!=block.channels)) {
                format_boundary=true;
                break;
            }
            rate_=static_cast<int>(block.rate);
            channels_=block.channels;
            const auto buffer=free_[--free_count_];
            alBufferData(buffer,channels_==1?AL_FORMAT_MONO16:AL_FORMAT_STEREO16,block.pcm.data(),
                         static_cast<ALsizei>(block.pcm.size()),rate_);
            alSourceQueueBuffers(source_,1,&buffer);
            ++queued;
            worker_->blocks.pop_front();
            worker_->changed.notify_one();
        }
        finished=worker_->finished && worker_->blocks.empty();
        failed=worker_->failed;
        if (title_!=worker_->title) title_=worker_->title;
        if (station_!=worker_->station) station_=worker_->station;
    }
    if (state!=AL_PLAYING && queued && (queued>=3 || finished || format_boundary)) {alSourcePlay(source_);if (!started_) started_=Clock::now();}
    const bool audio_error=alGetError()!=AL_NO_ERROR;
    if (audio_error || (finished && !queued)) {
        stop();
        failed_=audio_error || failed;
    }
}
}
