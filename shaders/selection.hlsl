#include "scene.hlsl"

// Picking: only what can be seen takes a click, so clicks pass through invisible and cut-out surfaces.
// (The world pointer draws a fully transparent face of an object that answers clicks with its alpha set to one.)
uint ps_selection(VertexOut input,bool front : SV_IsFrontFace) : SV_Target {
    float alpha=ps_main(input,front).a;
    clip(alpha-1.0/255.0);
    return asuint(cameraPosition.w);
}

// The selection outline: the selected object's whole geometry, transparent faces and texture edges included.
uint ps_selection_shape(VertexOut input) : SV_Target {
    return asuint(cameraPosition.w);
}

uint pack_uv(float2 uv) {
    const uint2 packed=f32tof16(clamp(uv,-65504.0,65504.0));
    return packed.x | (packed.y<<16);
}

// The second target: the surface's normal, turned toward the eye (`world` is relative to it), for build mode's surface snap.
struct WorldPointerOut {uint4 sample : SV_Target0; uint4 normal : SV_Target1;};
WorldPointerOut ps_world_pointer(VertexOut input,bool front : SV_IsFrontFace) {
    const uint token=ps_selection(input,front);
    const float2 uv=materialFlags.x==0 ? fixture_uv(input.uv,material) : map_uv(input.uv,0,material);
    float3 normal=normalize(input.normal);
    if(dot(normal,-input.world)<0)normal=-normal;
    WorldPointerOut output;
    output.sample=uint4(token,asuint(input.position.z),pack_uv(input.uv),pack_uv(float2(uv.x,1-uv.y)));
    output.normal=uint4(asuint(normal),1);
    return output;
}
