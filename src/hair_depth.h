#pragma once
#include "scene.h"
#include "scene_lighting.h"
#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <span>
#include <vector>

// How much light gets through avatar hair, measured (doc/hair-shading.md, "Light through hair"). As the previous
// viewer's deep opacity maps: one avatar, the nearest with hair, is drawn as the sun (or the moon) and a few local
// lights see it, each into a tile of an atlas, twice: once for the nearest surface the light meets, then adding up how
// opaque everything behind that is, at four growing depths. Hair reads how much light came through to it (scene.hlsl,
// hair_opacity). The pass over the frame's instances that finds that avatar also finds every avatar's head, which hair
// is rounded about (hair_volume). Pure CPU logic; the renderer draws the tiles.
namespace prism::hair_depth {
// The sun's tile and up to eight local lights', in a three by three atlas.
inline constexpr unsigned max_lights=8,max_tiles=max_lights+1,tile_size=256,atlas_size=3*tile_size;
inline constexpr unsigned max_heads=16;
// The focus: a sphere about the subject's head, its centre this far below the middle of the skull and this wide. It
// holds hair down to the shoulder blades. The previous viewer's was 2.5 m about the whole avatar in 1024 texel tiles;
// these have its texels' size, 4.7 mm, in 256 (scene.hlsl's hairAtlasSize is atlas_size). Twice as fine showed each
// texel on the hair, and cost more (2026-12-04).
inline constexpr float focus_drop=.25f,focus_radius=.6f;
// A fade step is the frame time (at most a tenth of a second) times this: a fifth of a second for a whole fade.
inline constexpr float fade_rate=5;

struct alignas(16) Constants {
    DirectX::XMFLOAT4 counts{};                 // heads, the subject's head (-1: none), the softness, the strength (HairSettings::opacity)
    DirectX::XMFLOAT4 heads[2*max_heads]{};     // each head's middle in world coordinates, then down from it
    DirectX::XMFLOAT4X4 clips[max_tiles]{};     // positions relative to `origin` to each tile's clip space
    DirectX::XMFLOAT4 rects[max_tiles]{};       // each tile's corners in the atlas, in texture coordinates
    DirectX::XMFLOAT4 depths[max_tiles]{};      // near and far in metres, 1 when orthographic, its fade (0: not drawn)
    DirectX::XMUINT4 lights[3]{};               // the local light each tile is for; the sun's is ~0u, an unused one ~1u
    DirectX::XMFLOAT4 origin{};                 // the camera, which `clips` take positions relative to; w the density's scale
    DirectX::XMFLOAT4 focus{};                  // the focus in world coordinates, and its radius
};
// What the pass over the instances found of one avatar: its head, how far it is from the camera, whether it wears hair.
struct Head {SceneId avatar=0;DirectX::XMFLOAT3 position{},down{0,-1,0};float distance=0;bool hair=false;};
struct Tile {
    SceneId id=0;                // the light's; 0 for the sun's tile and an empty one
    unsigned light=UINT32_MAX;   // in the frame's selected lights; UINT32_MAX for the sun's
    float fade=0;
    DirectX::XMFLOAT4X4 view_projection{};
    float near_distance=0,far_distance=0;
    bool orthographic=false,used=false;
};
// The atlas texel where tile `index` starts.
constexpr DirectX::XMUINT2 tile_corner(unsigned index) {return {index%3*tile_size,index/3*tile_size};}
class Planner {
public:
    // Before the instances: which lights draw tiles this frame, as bits by tile. `sun` points toward the sun, or the
    // moon, and is zero when it casts no shadows; `count` is the local lights asked for.
    unsigned plan(std::span<const lighting::SelectedLight> lights,DirectX::XMFLOAT3 sun,unsigned count,float seconds,bool enabled);
    // The avatar drawn into the tiles, and its focus as last placed: what the instances are tested against.
    SceneId subject() const {return subject_;}
    DirectX::XMFLOAT4 focus() const {return focus_;}
    // After the instances: their heads, any order, an avatar perhaps more than once. Keeps the nearest max_heads within
    // `range` metres, takes the subject among those with hair within `near`, and places the tiles about its head.
    // Returns the tiles to draw, as bits.
    unsigned finish(std::vector<Head>& heads,float range,float near,unsigned planned);
    void constants(Constants&,DirectX::XMFLOAT3 camera,float density_scale,float softness,float strength,unsigned drawn) const;
    const std::array<Tile,max_tiles>& tiles() const {return tiles_;}
    void reset() {*this={};}
private:
    SceneId subject_=0;float subject_fade_=0,step_=0;
    DirectX::XMFLOAT4 focus_{0,0,0,focus_radius};
    DirectX::XMFLOAT3 sun_{};
    std::span<const lighting::SelectedLight> lights_; // the frame's, from plan to finish
    std::array<Tile,max_tiles> tiles_{};
    std::array<Head,max_heads> heads_{};unsigned head_count_=0;int subject_head_=-1;
};
}
