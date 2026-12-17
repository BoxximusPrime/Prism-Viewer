#include "terrain_geometry.h"
#include "world.h"
#include <algorithm>
#include <cmath>

namespace prism::world {
namespace {
float noise(float x,float y) {
    const auto ix=int(std::floor(x)),iy=int(std::floor(y));
    const auto value=[](int x,int y) {
        std::uint32_t h=std::uint32_t(x)*0x9e3779b9u+std::uint32_t(y)*0x85ebca6bu;
        h^=h>>16; h*=0x7feb352du; h^=h>>15; h*=0x846ca68bu; h^=h>>16;
        return float(h&65535u)/32767.5f-1.f;
    };
    const auto smooth=[](float t){return t*t*(3-2*t);};
    const float u=smooth(x-ix),v=smooth(y-iy);
    return std::lerp(std::lerp(value(ix,iy),value(ix+1,iy),u),std::lerp(value(ix,iy+1),value(ix+1,iy+1),u),v);
}
}
float terrain_composition(const session::TerrainSettings& settings,float x,float y,float height) {
    const float u=std::clamp(x/256.f,0.f,1.f),v=std::clamp(y/256.f,0.f,1.f);
    const auto interpolate=[&](const auto& values) {
        // Match the viewer's interpolation of the handshake's 00, 01, 10, 11 values.
        return std::lerp(std::lerp(values[0],values[2],u),std::lerp(values[1],values[3],u),v);
    };
    const float nx=x/4.9215f,ny=y/4.9215f;
    // shortcut: local deterministic noise approximates SL's global Perlin map; replace for pixel-matched composition.
    const float variation=13.f*noise(nx/4.5f,ny/4.5f)+4.5f*(std::abs(noise(nx,ny))+.5f*std::abs(noise(nx*2,ny*2)));
    return std::clamp((height+variation-interpolate(settings.start_height))*4.f/std::max(1.f,interpolate(settings.height_range)),0.f,3.f);
}
bool Terrain::configure(const session::TerrainSettings& settings) {
    if (!session::valid_terrain(settings) || (settings_.start_height==settings.start_height && settings_.height_range==settings.height_range)) return false;
    settings_=settings;
    for (auto& patch:patches_) if (patch) patch->dirty=true;
    return true;
}
bool Terrain::update(const TerrainPatch& patch, std::uint32_t sequence) {
    if (patch.id >= patches_.size() ||
        !std::all_of(patch.heights.begin(),patch.heights.end(),[](float h) { return std::isfinite(h) && std::abs(h) <= 65536.f; })) return false;
    auto& current = patches_[patch.id];
    if (current && !newer(sequence,current->sequence)) return false;
    if (!current) ++size_;
    current = Entry{patch,sequence,true};
    const int px = patch.id >> 5, py = patch.id & 31;
    for (int x = std::max(0,px-1); x <= std::min(31,px+1); ++x)
        for (int y = std::max(0,py-1); y <= std::min(31,py+1); ++y)
            if (auto& adjacent = patches_[(x << 5) | y]) adjacent->dirty = true;
    return true;
}
std::vector<std::uint16_t> Terrain::take_dirty(std::size_t limit) {
    std::vector<std::uint16_t> result; result.reserve(std::min(limit,size_));
    for (std::size_t id = 0; id < patches_.size() && result.size() < limit; ++id) {
        auto& entry = patches_[id];
        if (entry && entry->dirty) { result.push_back(std::uint16_t(id)); entry->dirty = false; }
    }
    return result;
}
std::optional<std::pair<TerrainPatch,std::uint32_t>> Terrain::get(std::uint16_t id) const {
    if (id >= patches_.size() || !patches_[id]) return std::nullopt;
    return std::pair{patches_[id]->patch,patches_[id]->sequence};
}
bool Terrain::touch(int x0,int y0,int x1,int y1) {
    bool any=false;
    for (int x=std::max(0,x0);x<=std::min(31,x1);++x) for (int y=std::max(0,y0);y<=std::min(31,y1);++y)
        if (auto& patch=patches_[(x<<5)|y]) {patch->dirty=true; any=true;}
    return any;
}
std::optional<float> Terrain::height_at(float x,float y) const {
    if (!std::isfinite(x) || !std::isfinite(y) || x<0 || y<0) return std::nullopt;
    const int x0=int(x),y0=int(y);const float fx=x-float(x0),fy=y-float(y0);
    const auto a=sample(x0,y0);if (!a) return std::nullopt;
    const float b=sample(x0+1,y0).value_or(*a),c=sample(x0,y0+1).value_or(*a),d=sample(x0+1,y0+1).value_or(*a);
    return (*a*(1-fx)+b*fx)*(1-fy)+(c*(1-fx)+d*fx)*fy;
}
std::optional<float> Terrain::sample(int x,int y) const {
    if (x<0 || y<0 || x>511 || y>511) return std::nullopt;
    const auto& patch=patches_[((x/16)<<5)|(y/16)];
    if (!patch) return std::nullopt;
    return patch->patch.heights[(y%16)*16+x%16];
}
float Terrain::height(int x, int y, const Entry& fallback,const Neighbours& around) const {
    if (const auto own=sample(x,y)) return *own;
    // Past this region's edge the height is the neighbouring region's, where it has arrived.
    const int beside_x=x<0 ? -1 : x>=256 ? 1 : 0,beside_y=y<0 ? -1 : y>=256 ? 1 : 0;
    if (beside_x || beside_y) if (const auto* other=around[beside_x+1][beside_y+1])
        if (const auto theirs=other->sample(x-beside_x*256,y-beside_y*256)) return *theirs;
    x = std::clamp(x,0,511); y = std::clamp(y,0,511);
    const auto& patch = patches_[((x/16) << 5) | (y/16)];
    if (patch) return patch->patch.heights[(y%16)*16+x%16];
    const int px = fallback.patch.id >> 5, py = fallback.patch.id & 31;
    const int local_x = std::clamp(x-px*16,0,15), local_y = std::clamp(y-py*16,0,15);
    return fallback.patch.heights[local_y*16+local_x];
}
std::optional<MeshData> Terrain::mesh(std::uint16_t id,const Neighbours& around) const {
    if (id >= patches_.size() || !patches_[id]) return std::nullopt;
    const auto& patch = *patches_[id];
    const int ox = int(id >> 5)*16, oy = int(id & 31)*16;
    MeshData mesh{"land"}; mesh.vertices.reserve(17*17); mesh.indices.reserve(16*16*6);
    for (int y = 0; y <= 16; ++y) for (int x = 0; x <= 16; ++x) {
        const int gx = ox+x, gy = oy+y;
        const float dx = (height(gx+1,gy,patch,around)-height(gx-1,gy,patch,around))*.5f;
        const float dy = (height(gx,gy+1,patch,around)-height(gx,gy-1,patch,around))*.5f;
        const float length = std::sqrt(dx*dx+dy*dy+1.f);
        const auto elevation=height(gx,gy,patch,around);
        mesh.vertices.push_back({{float(gx),elevation,-float(gy)}, {-dx/length,1.f/length,dy/length},
            {terrain_composition(settings_,float(gx),float(gy),elevation),0}});
    }
    for (std::uint32_t y = 0; y < 16; ++y) for (std::uint32_t x = 0; x < 16; ++x) {
        const auto i = y*17+x;
        mesh.indices.insert(mesh.indices.end(),{i,i+1,i+17,i+1,i+18,i+17});
    }
    return mesh;
}
}
