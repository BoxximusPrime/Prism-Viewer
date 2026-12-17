#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// How the sun's shadows are filtered on the main view's opaque faces (shaders/shadows.hlsli), and
// the contact shadows found in the depth buffer (shaders/contact_shadows.hlsl). Sample counts are
// whole numbers held as floats, as the sliders give them.
struct ShadowSettings {
    float softness=0.9f;          // the sun's angular radius in degrees; 0 leaves the plain four-sample filter
    float penumbra=0.1f;          // widest penumbra as a radius in metres, and how far blockers are searched for
    // The five fixed values below were settings until 2026-12-09. Compared on and off, the sample counts made no
    // visible difference, the far cascade's softness only shadow acne when off, and the small casters and the
    // avatar copies only saved time.
    // Blocker search samples per pixel; each reads four texels. Four, not eight: the search was most of what soft
    // shadows cost (doc/performance/2026-11-10-rendering-review.md, 2026-11-29).
    static constexpr float search_samples=4;
    static constexpr float filter_samples=16; // comparison samples across a wide penumbra; narrow ones take half
    static constexpr bool soft_far=true;      // soft filtering in the far cascade too
    float detail_range=2.f;          // metres of the view the detail map is fitted to (shadows.h); under 1 there is none
    float detail_blur=.2f;        // the detail map's narrowest edge as a share of cascade 0's; 0 leaves its own texels' edge
    bool contact=true;            // the sun's contact shadows
    float contact_length=.45f;   // metres marched towards the sun
    float contact_thickness=.02f; // metres behind a surface within which a march counts as shadowed
    float contact_steps=48;       // depth samples per march at most: a short march takes one a pixel
    float projectors=8;           // projector lights with shadows at once; 0 turns them off (doc/projector-shadows.md)
    float projector_quality=1;    // the projector shadow atlas: 0 low (2048), 1 medium (4096), 2 high (8192 x 4096)
    bool projector_soft=true;     // soft projector shadows (shaders/projector_shadows.hlsli, projector_soft)
    float projector_size=0.15f;   // the size each projector is taken to have for them, metres
    bool projector_contact=true;  // contact shadows of the projectors that cast shadows; the contact_* values are theirs too
    // A caster whose bounds are narrower than this many texels of a shadow map is left out of that map: the sun's
    // and each projector's tile. 0 leaves none out. In a club under eight projectors, casters under 4 texels across
    // were 28% of the triangles drawn into the tiles (rings, nails, lashes: small and dense).
    static constexpr float small_casters=4;
    // Worn rigged meshes cast shadows from their next lower level of detail where it has one (Instance::shadow_only):
    // in a club the twelve avatars in full were 650,000 triangles each, drawn into every projector tile they stood in.
    static constexpr bool avatar_lod=true;
    // How far the sun's shadows reach, in metres from the eye, and no farther than the draw distance. Past 64 they
    // come from cached rings around the camera (shadows.h ring_radius): one more out to 128, two out to 256.
    float distance=192;
    // Frames between drawings of the nearest cached ring; each ring farther out waits twice as long. A ring is
    // drawn again only when something in it changed, and over half its interval's frames, a part of its
    // casters in each.
    float ring_interval=4;
    // The far cascade (16 to 64 m) is a cached ring too. Cheaper; the shadows of what moves there are as old as
    // the ring's last drawing. On since 2026-12-06: 0.75 ms of GPU at a busy place (cascade 1's 6.9 M triangles a
    // frame) for a lag of four frames at the default interval, 16 m and more away.
    bool cache_middle=true;
    // Degrees the sun turns before the shadow maps follow it; 0: on every frame. Between steps nothing in the maps
    // moves; at a step every shadow moves at once, the more the taller its caster and the lower the sun.
    float sun_step=0;
    bool operator==(const ShadowSettings&) const = default;
};
struct ShadowControl {
    const char* id; const char* key; float ShadowSettings::*member; float fallback,minimum,maximum; bool whole;
};
inline constexpr ShadowControl shadow_controls[]{
    {"shadow-softness","graphics.shadow_softness",&ShadowSettings::softness,0.9f,0.0f,3.0f,false},
    {"shadow-penumbra","graphics.shadows.penumbra",&ShadowSettings::penumbra,0.1f,0.1f,0.4f,false},
    {"shadow-detail-range","graphics.shadows.detail_range",&ShadowSettings::detail_range,2.0f,0,10,false},
    {"shadow-detail-blur","graphics.shadows.detail_blur",&ShadowSettings::detail_blur,.2f,0,2,false},
    {"contact-shadow-length","graphics.shadows.contact_length",&ShadowSettings::contact_length,0.45f,0.05f,1.0f,false},
    {"contact-shadow-thickness","graphics.shadows.contact_thickness",&ShadowSettings::contact_thickness,0.02f,0.02f,0.5f,false},
    {"contact-shadow-steps","graphics.shadows.contact_steps",&ShadowSettings::contact_steps,48,8,48,true},
    {"projector-shadows","graphics.shadows.projectors",&ShadowSettings::projectors,8,0,8,true},
    {"projector-shadow-quality","graphics.shadows.projector_quality",&ShadowSettings::projector_quality,1,0,2,true},
    {"projector-shadow-size","graphics.shadows.projector_size",&ShadowSettings::projector_size,0.15f,0.02f,1.0f,false},
    {"shadow-distance","graphics.shadows.distance",&ShadowSettings::distance,192,64,256,true},
    {"shadow-ring-interval","graphics.shadows.ring_interval",&ShadowSettings::ring_interval,4,1,16,true},
    {"shadow-sun-step","graphics.shadows.sun_step",&ShadowSettings::sun_step,0,0,0.25f,false},
};
inline ShadowSettings bounded_shadow_settings(ShadowSettings value) {
    for(const auto& control:shadow_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
        if(control.whole)v=std::round(v);
    }
    return value;
}
}
