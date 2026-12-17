#pragma once
#include <algorithm>

namespace prism::streaming {
// Ordinary demand uses -100..100. The player's own avatar and HUD use a separate
// tier above that range: queue aging is capped below it, so a long backlog of
// scene work can never overtake the player's assets.
inline constexpr int min_priority=-100;
inline constexpr int max_scene_priority=100;
inline constexpr int self_priority=200;
// Aging adds one point per 100 ms up to this cap (5 s). Ordinary work still
// rises past offscreen demand, but cannot reach the self tier (100+50<200).
inline constexpr int max_age_bonus=50;
static_assert(max_scene_priority+max_age_bonus<self_priority);
inline int clamp_priority(int value) {return std::clamp(value,min_priority,self_priority);}

// Screen diameter preserves area ordering without squaring; leave room for HUD/sculpt demand at 100.
inline int projected_priority(float pixels,bool visible=true) {
    if(!visible)return -20;
    if(!(pixels>0))return 0;
    pixels=std::min(pixels,65536.f);
    return int(90.f*pixels/(pixels+128.f));
}
// A world mesh's demand, on its textures' scale and a step ahead of them: a texture is no use before the
// geometry that carries it. Size against distance was a scale of its own (a 4 m object 40 m away asked at
// 10 and its texture at about 40), and the fetch workers are shared, so a small mesh waited behind nearly
// every texture in view. No viewport reaches the world worker: this takes a 1080-line view at the field of
// view the texture scan assumes. `distance` is to the object's surface, as the scan measures it.
inline int mesh_priority(float extent,float distance) {
    const float pixels=extent*1080.f/(2*.577350269f*std::max(distance,.1f));
    return std::min(max_scene_priority,projected_priority(pixels)+10);
}
}
