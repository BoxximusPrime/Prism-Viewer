#pragma once
// The world map's pictures: map.secondlife.com's tiles (map-<level>-<x>-<y>-objects.jpg), fetched and decoded off the
// frame. A tile at level L covers 2^(L-1) regions on a side (levels 1 to 8), from the region at (x, y), which is a
// multiple of that. Tiles that do not exist (open water) are remembered as missing and drawn as water.
#include "texture_decode.h"
#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace prism::map {
struct TileKey {
    unsigned level=1;
    std::uint32_t x=0,y=0; // regions
    auto operator<=>(const TileKey&) const = default;
};
class Tiles {
public:
    enum class State : std::uint8_t { loading, ready, missing };
    struct Tile { State state=State::loading; std::shared_ptr<const texture::Image> image; std::uint64_t used=0; };
    Tiles();
    ~Tiles();
    Tiles(const Tiles&)=delete;
    Tiles& operator=(const Tiles&)=delete;
    // The tile as it is now; asks for it when it is not here. The most recently asked are fetched first.
    Tile get(const TileKey&);
    // Tiles not asked for in the last `keep` calls of frame() are forgotten; their keys come back for the caller
    // to release whatever it made of them.
    std::vector<TileKey> frame(std::size_t limit=192);
private:
    void run(std::stop_token);
    std::mutex mutex_;
    std::condition_variable_any wake_;
    std::map<TileKey,Tile> tiles_;
    std::deque<TileKey> queue_;
    std::uint64_t frame_=0;
    std::vector<std::jthread> workers_;
};
}
