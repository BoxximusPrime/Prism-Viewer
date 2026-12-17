#pragma once
#include "camera.h"
#include <array>

namespace prism::shadows {
inline constexpr unsigned cascade_count=2, resolution=2048;
// The maps a frame draws, as bits of a caster's mask: the two cascades, the reflection probe's map, the
// detail map close around the camera, and the part of a cached ring drawn this frame (ring_map). The first
// four are layers of the depth array too; the rings' layers follow them: one for each ring's drawing in use
// and one to draw the next into.
inline constexpr unsigned probe_map=cascade_count, detail_map=probe_map+1, ring_map=detail_map+1, map_count=ring_map+1;
inline constexpr unsigned ring_count=3, first_ring_layer=ring_map, layer_count=first_ring_layer+ring_count+1, no_layer=31;
constexpr unsigned visibility_view(unsigned map) {return map==ring_map ? 6 : map==detail_map ? 5 : map==probe_map ? 4 : map+1;}
// `distance` is where the view's own maps end, in metres of view depth; the cached rings carry shadows past it.
inline constexpr float distance=64, caster_extension=128;
// Cached rings (2026-12-04): squares around the camera, not fitted to the view, so turning the camera changes
// nothing in them. Each is drawn into a spare layer, a part of its casters a frame, and then takes the place of
// its last drawing (Renderer::ShadowState::Ring). The first stands in for cascade 1 with
// ShadowSettings::cache_middle; the others carry shadows out to ShadowSettings::distance. A ring serves
// receivers out to its radius while the camera is within its slack of where the ring was drawn. Its depth
// range is fixed when its drawing begins, with room at both ends for the largest caster.
inline constexpr float ring_radius[ring_count]{64,128,256},largest_caster=64;
constexpr float ring_slack(unsigned ring) {return ring_radius[ring]/8;}
// The detail map is fitted to the view out to this many metres (ShadowSettings::detail_range). At
// five its texels are a third the size of cascade 0's: fine enough for the shadow one part of an
// avatar casts on another. Under a metre there is no detail map. Through a lens longer than the
// default it reaches as much further as the lens magnifies, and cascade 0 further too (fit).
inline constexpr float default_detail_range=5, max_detail_range=10;
// Soft shadows: the widest penumbra a receiver's filter may have, as a radius in metres. Maps
// are padded by it, and it bounds the blocker search. The sun's angular radius is in degrees.
inline constexpr float max_penumbra=.4f, default_softness=1, max_softness=3;
// A receiver uses the tightest map it projects inside (the detail map, then cascade 0, then
// cascade 1), and that map alone short of a border made of a filter guard in metres and a blend
// band toward the next map out as a fraction of the half extent. shadows.hlsli sun_cascades
// uses the same numbers.
inline constexpr float receiver_blend=.1f;
constexpr float receiver_guard(float extent) {return max_penumbra+4*extent/resolution;}
// What a caster inside a map's own region must keep clear of that region's edge to be left
// out of the next map out: the reach of a filter in that map, whose extent is given.
constexpr float caster_margin(float far_extent) {return max_penumbra+3*far_extent/resolution;}
// A ring's width: receivers within its radius of a camera that has moved its slack from where the ring was drawn
// take all of their shadow from it, clear of its filter guard and blend band, with a texel for the snap.
constexpr float ring_extent(unsigned ring) {return 2*(ring_radius[ring]+ring_slack(ring)+max_penumbra)/(1-receiver_blend-10.f/resolution);}
enum class Mode { off, on, depth_only };
struct Cascade {
    DirectX::XMFLOAT4X4 view{}, view_projection{};
    DirectX::XMFLOAT2 center{};
    float extent=0, min_z=0, max_z=0, fit_min_z=0, fit_max_z=0;
    bool valid=false;
    bool intersects(DirectX::XMFLOAT4 sphere) const;
    // The caster lies wholly inside the region where receivers use this map alone, with
    // `margin` world units to spare. A directional shadow has its caster's light-space
    // footprint, so no receiver that samples another cascade can see this caster's shadow.
    bool covers(DirectX::XMFLOAT4 sphere,float margin) const;
    void include(DirectX::XMFLOAT4 sphere);
    void finish();
};
// Where a map keeps its texels from one light to the next (2026-12-13). A map's texels are a grid in the light's
// plane, and that plane turns with the sun about the world's origin: a point's place in the grid moves by the turn
// times its depth along the light from that origin, which in a region is hundreds of metres. Under a day cycle,
// whose sun moves on every frame, the grid slid across everything several texels a second, and the steps along
// every shadow's edge crawled. A Grid carries the grid over about a point by the map's receivers: that point
// keeps its place among the texels, and the rest move by the turn times their depth from it, a few metres, which
// is no faster than their shadows move anyway.
struct Grid {
    DirectX::XMFLOAT4X4 view{}; // the light's at the last snap
    double x=0,y=0;             // one line of the grid each way, in `view`; the others lie whole texels from it
    bool placed=false;
    // The centre nearest `point` (in the world) for a map with texels of `texel` metres under the light `next`.
    DirectX::XMFLOAT2 snap(const DirectX::XMFLOAT4X4& next,DirectX::XMFLOAT3 point,float texel);
};
// Raw depth metadata remains in meters for later PCSS blocker searches.
struct alignas(16) Constants {
    DirectX::XMFLOAT4X4 matrices[layer_count]{}; // by layer; take positions relative to `camera` (camera.h eye_relative_clip)
    DirectX::XMFLOAT4 depth_extent[layer_count]{}; // light-forward depth minimum, span, XY extent, world units/texel
    DirectX::XMFLOAT4 camera{}, forward{}, sun{};
    DirectX::XMUINT4 flags{}; // valid layer bits, receiving enabled, resolution, probe capture
    DirectX::XMFLOAT4 soft{}; // tangent of the sun's angular radius (0: plain filtering), max_penumbra, noise phase, widest penumbra used
    DirectX::XMFLOAT4 samples{}; // blocker search samples, filter samples across a wide penumbra, soft filtering in the far cascade, the detail map's narrowest penumbra (metres)
    // The layer that serves as cascade 1, then the two far rings' (no_layer: none); w: the first of the three
    // that is a cached ring (3: none).
    DirectX::XMUINT4 layers{1,no_layer,no_layer,3};
    // View depth where the view's own maps end; how far from the eye shadows reach; 1 with any ring in use.
    DirectX::XMFLOAT4 range{distance,distance,0,0};
    // Gives `layer` a map: its matrix, depths and valid bit.
    void place(unsigned layer,const Cascade& map,const DirectX::XMFLOAT3& eye);
};
// Where the receivers a view shows can lie, seen from the sun: the outline, in the light's plane, of the part
// of the view's frustum that takes the sun's shadows from the view's own maps. A caster outside every outline
// (or farther from the sun than all of it) shadows nothing on screen, however far inside a map it is: the maps
// are squares around a sphere around a slice of the view (fit), several times what the view covers from the sun.
struct Receivers {
    struct Outline {std::array<DirectX::XMFLOAT3,16> edges{};unsigned count=0;float lowest=0;}; // outward normal and offset: outside where x*nx+y*ny>d
    DirectX::XMFLOAT4X4 view{}; // the light's (Cascade::view)
    std::array<Outline,2> outlines{};
    unsigned count=0;
    bool open=false; // an outline could not be made: every caster reaches
    // Adds a view: `clip` takes world positions to its clip space, `depth` is how far along it receivers lie,
    // `above` an optional plane they lie on the positive side of. They also lie between the near plane and
    // `distance` of the main view, whose clip matrix is `main` (shadows.hlsli sun_cascades).
    void add(DirectX::FXMMATRIX clip,DirectX::CXMMATRIX main,float depth,const DirectX::XMFLOAT4* above=nullptr);
    // Whether a caster's shadow can reach a receiver, with `margin` world units for the receiver's filter.
    bool reach(DirectX::XMFLOAT4 sphere,float margin) const;
};
// The soft filter: the sun's angular radius in degrees (zero leaves the plain four-sample filter),
// the widest penumbra as a radius in metres (at most max_penumbra), and what it may spend. `detail_blur` is the
// detail map's narrowest edge as a share of cascade 0's near filter (0: its own texels' near filter).
struct Soft {float softness=0,penumbra=max_penumbra,search_samples=4,filter_samples=16;bool distant=true;float detail_blur=0;};
// `grids` keeps the view's maps' texels where they were (Grid), one for each map; without it they lie whole
// texels from the world's origin.
std::array<Cascade,map_count> fit(const Camera&,float aspect,DirectX::XMFLOAT3 sun_direction,float detail_range=0,std::array<Grid,map_count>* grids=nullptr);
Cascade fit_probe(DirectX::XMFLOAT3 position,float far_clip,DirectX::XMFLOAT3 sun_direction);
// A cached ring's map around `eye`, finished: its projection is not fitted to casters afterwards.
Cascade fit_ring(DirectX::XMFLOAT3 eye,unsigned ring,DirectX::XMFLOAT3 sun_direction,Grid* grid=nullptr);
Constants constants(const std::array<Cascade,map_count>&,const Camera&,DirectX::XMFLOAT3 sun_direction,bool receive,const Soft& soft={});
}
