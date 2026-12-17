#pragma once
#include "camera.h"
#include "scene.h"
#include "scene_lighting.h"
#include <array>
#include <optional>
#include <span>
#include <vector>

// Shadows of projector lights (doc/projector-shadows.md): which projectors get one, how strongly
// (the fade), and where each one's tile lies in the shared atlas. Pure CPU logic; the renderer
// draws the tiles and shaders/projector_shadows.hlsli samples them.
namespace prism::projector_shadows {
inline constexpr unsigned max_slots=8,min_tile=256,max_tile=2048;
// Shadow texels a tile asks for per screen pixel across its light's lit volume.
inline constexpr float texels_per_pixel=1.25f;
// A changed tile size is taken only after it has been asked for this long; a light holding a
// slot competes with its score times `retention`.
inline constexpr float size_hold_seconds=.5f,retention=1.25f;
// A fade step is the frame time (at most this) times the camera's speed in metres per second
// (at least 1), as Second Life's: about a second for a whole fade while standing still.
inline constexpr float max_fade_step=.1f;
enum class Quality : unsigned {low,medium,high};
struct AtlasSize {unsigned width=0,height=0;};
constexpr AtlasSize atlas_size(Quality quality) {
    return quality==Quality::low ? AtlasSize{2048,2048} : quality==Quality::medium ? AtlasSize{4096,4096} : AtlasSize{8192,4096};
}
// The settings' whole-number quality (0 low, 1 medium, 2 high), bounded.
Quality quality(float setting);
struct Light {
    SceneId id=0;
    unsigned index=0; // in the frame's selected lights
    DirectX::XMFLOAT3 position{};
    float range=0;    // the light's reach: 1.5 times its radius
    lighting::ProjectorFrame frame{};
    float strength=1; // its colour's strongest channel, intensity applied
    float falloff=0;
    bool worn=false;  // on an avatar: the wearer stands in its light
};
// The camera as the ranking sees it, made once a frame.
struct View {
    DirectX::XMFLOAT3 eye{},forward{0,0,1},right{-1,0,0},up{0,1,0};
    float tan_h=1,tan_v=1;  // half the picture's width and height a metre ahead
    float cos_h=.70710678f,cos_v=.70710678f; // of those half-angles
    float solid_angle=1;    // the picture in steradians
};
View view(const Camera&,float aspect);
// A light's priority: an estimate of how much of the picture its light falls on, and how strongly. The beam is
// cut into cells (its axis and four directions toward its corners, each in four steps of distance). A cell counts
// the share of the picture it covers, times the chance that what is seen there lies inside it (surfaces are taken
// to be `typical_depth` from the eye, give or take), times the light's strength at that distance. A worn light
// also counts its wearer, who is known to be there. It stays finite and tells lights apart with the eye inside
// their reach, which the size of the lit volume on screen does not: indoors that is every light in the room.
float coverage(const Light&,const View&);
inline constexpr float typical_depth=8,wearer_radius=1;
struct Tile {unsigned x=0,y=0,size=0;};
struct Shadow {
    SceneId id=0;
    unsigned light=0; // Light::index
    float fade=0;     // 0: no shadow, 1: full shadow
    Tile tile;
    unsigned requested=0;
    DirectX::XMFLOAT4X4 view_projection{}; // world position to clip space, depth 0 at the near plane
    float near_distance=0,far_distance=0,tangent=0;
    ViewFrustum frustum{DirectX::XMMatrixIdentity()};
    bool intersects(DirectX::XMFLOAT4 sphere) const {return frustum.intersects(sphere);}
};
// What the projector lights, as a perspective view from its apex; nothing for an unusable frame.
// `near` is the shadow map's near distance, 0 for the frame's own.
std::optional<DirectX::XMFLOAT4X4> view_projection(const lighting::ProjectorFrame&,float near=0);
// Where a light's shadow map begins: 1 cm past its frame's near plane (the front face of its prim), as Second
// Life's does (pipeline.cpp, near_clip = dist + 0.01). What lies nearer the light, a shade around it, does not cast.
float shadow_near(const Light&);
// A sphere holding everything the light can reach: the smaller of its cone's bounds and its range.
DirectX::XMFLOAT4 lit_volume(const Light&);
// The lit volume's diameter on screen in pixels; infinite with the camera inside it.
float screen_size(DirectX::XMFLOAT4 volume,const Camera&,unsigned viewport_height);
// A power-of-two tile from min_tile to max_tile for a lit volume `pixels` across.
unsigned requested_tile(float pixels);
// Tile sizes in priority order, most important first, shrunk until they fit the atlas: the
// least important tile above min_tile is halved first. A zero size has no room even at min_tile.
std::vector<unsigned> fit(std::span<const unsigned> requests,AtlasSize);
// Places fitted tiles: largest first in quadtree order, so tiles whose areas fit never overlap.
std::vector<Tile> pack(std::span<const unsigned> sizes,AtlasSize);

class Selector {
public:
    struct Counts {unsigned candidates=0,shadowed=0,changes=0,shrunk=0,dropped=0;};
    // The frame's shadows, most important first. `count` is the slot limit (0 turns them off);
    // `seconds` is the time since the last frame. Without `fade` slots change at once and
    // shadows are at full strength, for fixtures that draw single frames.
    std::vector<Shadow> update(std::span<const Light>,const Camera&,float aspect,unsigned viewport_height,
                               unsigned count,Quality,float seconds,bool fade=true);
    void reset() {*this={};}
    const Counts& counts() const {return counts_;}
    // Off: lights rank by the size of their lit volume on screen, as before 2026-11-28 (agent switch
    // debug.projector_coverage).
    void rank_by_coverage(bool enabled) {coverage_=enabled;}
private:
    struct Slot {SceneId id=0;float fade=0;unsigned size=0,pending=0;float pending_time=0;};
    // A light's coverage, eased over about half a second (less while the camera moves, as the fade is), so a beam
    // that sweeps through the view ranks by its average and does not win and lose a slot on every pass.
    struct Rank {SceneId id=0;float score=0;};
    std::array<Slot,max_slots> slots_{};
    std::vector<Rank> ranks_,previous_ranks_; // by id: this frame's and the last's
    bool coverage_=true;
    std::optional<DirectX::XMFLOAT3> camera_;
    Counts counts_;
};
}
