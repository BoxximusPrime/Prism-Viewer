#include "scene.hlsl"
#ifdef PRISM_INDIRECT
cbuffer HudSelection : register(b1,space2) {uint hudPick;};
#endif

struct HudOutput {float4 color : SV_Target0;uint pick : SV_Target1;};
HudOutput ps_hud(VertexOut input,bool front : SV_IsFrontFace) {
#ifdef PRISM_INDIRECT
    DrawRecord draw=drawRecords[input.draw_record];
    ObjectValues object=objectRecords[draw.info.x];
    MaterialValues material=load_material(input.draw_record);
    float4 tint=object.tint*draw.faceTint;
#endif
    float4 color;
    if(materialFlags.x==0) {
        color=SAMPLE_BASE(fixture_uv(input.uv,material))*tint;
        if(rotationFlags.w>=0)clip(color.a-rotationFlags.w);
        color.rgb=from_srgb(color.rgb);
    } else {
        bool pbr=materialFlags.x==2;
        float4 tex=(materialFlags.w&1u)!=0 ? SAMPLE_BASE(map_uv(input.uv,0,material)) : float4(1,1,1,1);
        float4 factor=baseColor;if(!pbr)factor.rgb=from_srgb(factor.rgb);
        color=tex*factor;
        if(reject_material_alpha(tex.a,color.a,pbr,material))discard;
        if(pbr && materialFlags.y==1)color.a=1;
        if(!pbr && (materialFlags.y==1 || materialFlags.y==2 || materialFlags.y==4))color.a=factor.a;
        if(!front && (materialFlags.w&128u)==0)discard;
    }
    // Invisible HUD pixels neither draw nor intercept pointer input.
    if(color.a<=1.0/255.0)discard;
    HudOutput output;output.color=float4(saturate(color.rgb),saturate(color.a));
#ifdef PRISM_INDIRECT
    output.pick=hudPick;
#else
    output.pick=asuint(cameraPosition.w);
#endif
    return output;
}
