#pragma once
// Image files on this computer used as textures. Each file gets a random id that stands for it in the world; only
// this viewer can show it, so everyone else sees a face with a texture they cannot load. Files are watched: a file
// saved again is reloaded in the background and its revision goes up, so whatever shows it can follow.
#include "session_messages.h"
#include "texture_decode.h"
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace prism::local {

struct Texture {
    std::string key;                 // stable for the session
    session::Uuid id{};              // the id the world knows it by
    std::filesystem::path path;
    std::shared_ptr<const texture::Image> image, thumbnail; // up to 2048 and up to 128 pixels on a side
    std::uint32_t width=0,height=0;  // of the file
    std::uint64_t revision=0;        // goes up each time the file is loaded again
    std::string error;               // the last load failed, and why
};

// Decodes an image file (PNG, JPEG, TGA, BMP and whatever else Windows can read) to RGBA, scaled down to fit
// `max_dimension`. COM must be initialised on the calling thread.
struct Loaded { std::shared_ptr<const texture::Image> image,thumbnail; std::uint32_t width=0,height=0; std::string error; };
Loaded load_image_file(const std::filesystem::path&,unsigned max_dimension=2048,unsigned thumbnail_dimension=128);

class LocalTextures {
public:
    LocalTextures()=default;
    LocalTextures(const LocalTextures&)=delete;
    LocalTextures& operator=(const LocalTextures&)=delete;
    // Starts loading a file, or returns the one already added for that path. Empty on failure, with the reason.
    std::string add(const std::filesystem::path&,std::string& error);
    void remove(std::string_view key);
    // Finishes loads and starts reloading files that changed on disk. True when anything changed.
    bool poll(std::chrono::steady_clock::time_point now=std::chrono::steady_clock::now());
    std::span<const Texture> textures() const {return textures_;}
    const Texture* find(std::string_view key) const;
    const Texture* by_id(const session::Uuid&) const;
    std::uint64_t revision() const {return revision_;}
private:
    struct Watch { std::filesystem::file_time_type time{}; std::uintmax_t size=0; std::future<Loaded> load; bool loading=false; };
    std::vector<Texture> textures_;
    std::vector<Watch> watches_;
    std::uint64_t revision_=0, next_key_=1;
    std::chrono::steady_clock::time_point next_check_{};
    void start(std::size_t index);
};
}
