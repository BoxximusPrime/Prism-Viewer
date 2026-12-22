#pragma once
// What RLV does to the picture (doc/rlv.md), as the plain values one frame is drawn with. rlv_vision.cpp works them out on
// the main thread; the renderer reads nothing else of RLV (renderer_rlv.cpp). As it stands here nothing is done: no pass
// runs and nothing is made for one.
#include <DirectXMath.h>
#include <array>
#include <cstdint>
#include <limits>

namespace prism {
// One effect by distance from a point (@setsphere, and @camdraw... as one more).
struct VisionSphere {
    enum class Mode : std::uint32_t {blend,blur,blur_variable,chroma,pixelate,count};
    Mode mode=Mode::blend;
    bool camera=false;            // measured from the camera, wherever it is when the frame is drawn
    bool shells=false;            // rises as RLV's forty stacked shells do instead of evenly (@camdraw...)
    std::uint32_t extend=1;       // 1: also beyond `farthest`, 2: also inside `nearest`
    DirectX::XMFLOAT3 centre{};   // in render axes
    float nearest=0,farthest=0;   // metres
    float value_near=1,value_far=1;
    std::array<float,4> param{};  // the colour, the kernel, the shifts or the block (rlva-reference.md, section 2)
};
// A picture stretched over the view, under the HUDs (@setoverlay).
struct VisionOverlay {
    std::uint64_t texture=~std::uint64_t{};
    float alpha=1;
    std::array<float,3> tint{1,1,1};
};
struct VisionFrame {
    static constexpr std::size_t max_spheres=8,max_overlays=8; // six, @camdraw..., and the debug setting for squares
    std::array<VisionSphere,max_spheres> spheres{};
    std::array<VisionOverlay,max_overlays> overlays{};          // drawn in this order
    std::uint32_t sphere_count=0,overlay_count=0;
    // Every texture of the world's objects gives way to this one, or to plain white where it has not arrived
    // (@setcam_textures). Avatars, HUDs, terrain and water keep theirs.
    bool blank=false;
    std::uint64_t blank_texture=~std::uint64_t{};
    // Other avatars further from `self` than this are black shapes (@setcam_avdist).
    float avatar_detail=std::numeric_limits<float>::infinity();
    DirectX::XMFLOAT3 self{};
    // The agent's own avatar is left out of the picture: 1 its head (@showselfhead), 2 all of it (@showself).
    std::uint32_t self_hidden=0;
    // Nothing further than this from `head` can be made out (@camdraw...): no outline or handle is drawn over it, no name
    // tag or hover text, and no pointer finds it.
    float sight=std::numeric_limits<float>::infinity();
    DirectX::XMFLOAT3 head{};
    bool beyond_sight(const DirectX::XMFLOAT3& p) const {
        if(sight==std::numeric_limits<float>::infinity())return false;
        const float x=p.x-head.x,y=p.y-head.y,z=p.z-head.z;return x*x+y*y+z*z>sight*sight;
    }
};
}
