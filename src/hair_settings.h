#pragma once
#include <algorithm>
#include <cmath>

namespace prism {
// How avatar hair is shaded (shaders/scene.hlsl, hair_*; doc/hair-shading.md). A strand reflects light in
// two highlights shifted along its length, one off its surface (white, or toward the hair's hue) and one tinted after a pass through
// it, and passes light from behind on, tinted, through hair that is thin. Styled, the highlights are broken into
// streaks strand by strand and the light from behind is a rim (`styled` below). Faces are hair when they show
// the hair bake, or are alpha textured on what an avatar wears on its head (WorldScene::bind_surfaces).
struct HairSettings {
    bool enabled=true;
    float shine=.35f;     // strength of the highlights, 0 (none) to 2
    float color=1.0f;       // how much of the hair's own hue the highlight off its surface takes, 0 (white) to 1
    float roughness=.8f;   // how far the highlights spread along the strands
    float backlight=1.2f; // light from behind coming through hair, 0 (none) to 2
    float depth=1.5f;       // centimetres light travels into hair before most of it is gone
    float detail=.65f;     // how much each strand's highlight follows the texture, 0 to 1
    float range=24.0f;    // metres from the camera where hair shading has faded out
    float ambient=0.0f;   // the strands' highlight of their surroundings, which shows where no light reaches them, 0 to 2
    float volume=.45f;     // how far light on hair follows the round of the head over each card's own facing, 0 to 1
    float tint=.95f;      // how much colour light takes on through hair, 0 (none) to 2; only below scattering 1
    // How much of a light's diffuse light on hair is dual scattering, light going on through fibres and back out of
    // them, rather than the face's own diffuse light, 0 to 1.
    float scattering=.45f;
    // How far light through hair is measured by maps of the nearest avatar's hair (hair_depth.h), 0 (not drawn) to 1,
    // and how many local lights besides the sun draw them.
    float opacity=.95f;
    float lights=8.0f;
    float softness=1.0f;  // how far those maps' shadows are spread, 0 (a texel) to 1 (the previous viewer's blur in full)
    // Styled (scene.hlsl, hair_streaks and hair_light's rim), for hair that is wide flat cards: every strand on a card
    // has the card's direction, so one fibre's lobes light it as a sheet. Each strand shifts the highlights by its own
    // amount, which breaks them into streaks, and light from behind shows as a broad rim where hair is thin, in place
    // of one fibre's narrow beam. Off: the lobes as they are (physical).
    bool styled=true;
    float streaks=1.f;    // how far each strand shifts the highlights, 0 (one band) to 1
    float strands=384.0f; // strands across the base map
    float rim=.45f;        // the rim's strength, 0 (none) to 2: 1 is a white matt face lit square on
    float rim_width=.75f;  // how far to the side of the light it shows, 0 (looking into the light) to 1
    float rim_color=1.f;  // how much of the hair's colour it takes, 0 (white) to 1
    // The surroundings' light through hair from behind it, the sky's above all, 0 (none) to 3 (hair_through): the rim's
    // colours, from what the probes and the sky hold on the far side of the hair from the eye.
    float rim_sky=1.f;
    // Tints every face shaded as hair, whether or not hair shading is on. Not saved.
    bool show=false;
    bool operator==(const HairSettings&) const = default;
};
struct HairControl {
    const char* id; const char* key; float HairSettings::*member; float fallback,minimum,maximum; bool whole;
};
inline constexpr HairControl hair_controls[]{
    {"hair-shine","graphics.hair.shine",&HairSettings::shine,.35f,0.0f,2.0f,false},
    {"hair-color","graphics.hair.color",&HairSettings::color,1.0f,0.0f,1.0f,false},
    {"hair-roughness","graphics.hair.roughness",&HairSettings::roughness,.8f,.15f,1.0f,false},
    {"hair-backlight","graphics.hair.backlight",&HairSettings::backlight,1.2f,0.0f,2.0f,false},
    {"hair-depth","graphics.hair.depth",&HairSettings::depth,1.5f,.5f,10.0f,false},
    {"hair-detail","graphics.hair.detail",&HairSettings::detail,.65f,0.0f,1.0f,false},
    {"hair-range","graphics.hair.range",&HairSettings::range,24.0f,4.0f,64.0f,true},
    {"hair-ambient","graphics.hair.ambient",&HairSettings::ambient,0.0f,0.0f,2.0f,false},
    {"hair-volume","graphics.hair.volume",&HairSettings::volume,.45f,0.0f,1.0f,false},
    {"hair-tint","graphics.hair.tint",&HairSettings::tint,.95f,0.0f,2.0f,false},
    {"hair-opacity","graphics.hair.opacity",&HairSettings::opacity,.95f,0.0f,1.0f,false},
    {"hair-lights","graphics.hair.lights",&HairSettings::lights,8.0f,0.0f,8.0f,true},
    {"hair-softness","graphics.hair.softness",&HairSettings::softness,1.0f,0.0f,1.0f,false},
    {"hair-scattering","graphics.hair.scattering",&HairSettings::scattering,.45f,0.0f,1.0f,false},
    {"hair-streaks","graphics.hair.streaks",&HairSettings::streaks,1.0f,0.0f,1.0f,false},
    {"hair-strands","graphics.hair.strands",&HairSettings::strands,384.0f,32.0f,512.0f,true},
    {"hair-rim","graphics.hair.rim",&HairSettings::rim,.45f,0.0f,2.0f,false},
    {"hair-rim-width","graphics.hair.rim_width",&HairSettings::rim_width,.75f,0.0f,1.0f,false},
    {"hair-rim-color","graphics.hair.rim_color",&HairSettings::rim_color,1.0f,0.0f,1.0f,false},
    {"hair-rim-sky","graphics.hair.rim_sky",&HairSettings::rim_sky,1.0f,0.0f,3.0f,false},
};
inline HairSettings bounded_hair_settings(HairSettings value) {
    for(const auto& control:hair_controls) {
        auto& v=value.*control.member;
        v=std::isfinite(v) ? std::clamp(v,control.minimum,control.maximum) : control.fallback;
        if(control.whole)v=std::round(v);
    }
    return value;
}
}
