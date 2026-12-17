#pragma once
#include "renderer.h"
// Synthetic scenes for timing the renderer (doc/performance/captures.md): --shadow-benchmark,
// --probe-benchmark and --shading-benchmark.
namespace prism {
// `probes` above zero is the reflection probe scenario: that many static probes and the automatic
// one over a larger scene, with a sun that drifts and a light that moves on every frame.
// The shading scenario draws the probe scene as the viewer draws a busy region: 128 local lights
// of which 32 are projectors, eight projector shadows, soft and contact shadows, ambient occlusion,
// temporal antialiasing, some blended faces, and with `environment` a region's sky, haze and fog.
// Nothing moves, so every frame costs the same. `off` names what to leave out, separated by commas:
// soft, contact, ao, fog, lights, projectors, projector-shadows, probes, blend, taa. The same list takes
// two additions: `far-first` lists the objects farthest first, the worst order for a renderer that draws
// them as listed, and `walls` puts thirty walls one behind the other across the view.
struct ShadingBenchmark {std::optional<lighting::Environment> environment;std::string off;};
void renderer_shadow_benchmark(HWND,unsigned,unsigned,bool,shadows::Mode,const std::filesystem::path&,double,unsigned probes=0,float probe_hold=0,
                               const ShadingBenchmark* shading=nullptr);
}
