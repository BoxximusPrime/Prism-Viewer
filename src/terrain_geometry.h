#pragma once

#include "replay.h"
#include "scene.h"
#include "session_messages.h"
#include <array>
#include <optional>

namespace prism::world {

float terrain_composition(const session::TerrainSettings&,float x,float y,float height);

class Terrain {
public:
    Terrain() : patches_(1024) {}
    bool configure(const session::TerrainSettings&);
    bool update(const TerrainPatch& patch, std::uint32_t sequence);
    std::vector<std::uint16_t> take_dirty(std::size_t limit);
    // The regions around this one, 256 m away each way: [x+1][y+1] with x and y each -1, 0 or 1, east and
    // north positive; null where there is none. A region's last row of vertices lies on the next region's
    // first row of heights, so its mesh takes them from there and the two meet without a gap.
    using Neighbours=std::array<std::array<const Terrain*,3>,3>;
    std::optional<MeshData> mesh(std::uint16_t id,const Neighbours& around={}) const;
    // Marks the patches from (x0,y0) to (x1,y1) for meshing again, as when the edge of a region beside
    // this one has changed; whether there were any.
    bool touch(int x0,int y0,int x1,int y1);
    std::optional<std::pair<TerrainPatch,std::uint32_t>> get(std::uint16_t id) const;
    std::size_t size() const { return size_; }
    // The ground's height at a point of the region (metres, region-local), between the four nearest heights;
    // none where its patches have not arrived.
    std::optional<float> height_at(float x,float y) const;
private:
    struct Entry { TerrainPatch patch; std::uint32_t sequence; bool dirty = true; };
    std::vector<std::optional<Entry>> patches_;
    std::size_t size_ = 0;
    session::TerrainSettings settings_;
    std::optional<float> sample(int x,int y) const;
    float height(int x, int y, const Entry& fallback,const Neighbours& around) const;
};

}
