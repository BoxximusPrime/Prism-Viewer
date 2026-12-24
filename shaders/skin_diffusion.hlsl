// Skin diffusion: light spreading sideways under skin before it leaves (scene.hlsl, SkinSurface).
// The main view's opaque faces leave the diffuse light on each skin pixel in one target and that
// pixel's diffuse colour, with the share of the effect that applies there, in another. Two passes
// spread the light between neighbouring skin pixels, across and then down the screen, and the
// second adds the change it made, times the pixel's own colour, to the scene. Only light is
// spread: the skin's texture stays as sharp as it was drawn.
// The share a neighbour gives follows Burley's normalized diffusion profile, a sharp core with a
// long tail, by the distance between the two surfaces in metres and not in pixels. Skin at
// another depth is therefore left out, and the effect shrinks under a pixel with distance.
cbuffer Diffusion : register(b0) {
    float projectionZ, projectionW; // view depth is projectionW/(device depth+projectionZ)
    float pixelsPerMetre;           // pixels a metre covers at one metre of view depth
    uint taps;                      // samples on each side of a pixel, per pass
    float3 scatter;                 // how far red, green and blue light travels, in metres
    uint noiseIndex;                // advances per frame only while temporal antialiasing averages it
};
Texture2D<float4> light : register(t0);      // the light to spread: as drawn, or the first pass's result
Texture2D<float4> surface : register(t1);    // square root of the diffuse colour; the share of the effect, zero off skin
Texture2D<float> deviceDepth : register(t2);
Texture2D<float4> drawn : register(t3);      // the light as drawn, before either pass

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}
float view_depth(int2 pixel) {return projectionW/(deviceDepth.Load(int3(pixel,0))+projectionZ);}
// What reaches a point this far away, per colour channel, before normalization.
float3 profile(float distance)
{
    float3 depth=distance/scatter;
    return exp(-depth)+exp(-depth/3);
}
float3 spread(int2 pixel,int2 axis)
{
    float3 centre=light.Load(int3(pixel,0)).rgb;
    float depth=view_depth(pixel);
    float metres=depth/pixelsPerMetre; // one pixel across, at this depth
    float reach=7*max(scatter.x,max(scatter.y,scatter.z));
    float pixels=reach/metres;
    if(pixels<.75)return centre;
    float2 seed=float2(pixel)+5.588238*(noiseIndex%64);
    float noise=frac(52.9829189*frac(dot(seed,float2(.06711056,.00583715))));
    // The pixel itself stands for its own width; each sample for the stretch it was drawn from.
    float3 weight=profile(0)*metres,sum=centre*weight;
    for(uint i=0;i<taps;++i) {
        // Closer together near the pixel, where the profile is sharpest.
        float part=(i+noise)/taps;
        float offset=round(pixels*part*part),width=reach*(2*i+1)/(taps*taps);
        for(int side=-1;side<=1;side+=2) {
            int2 at=pixel+axis*int(offset*side);
            if(surface.Load(int3(at,0)).a<=0)continue;
            float3 share=profile(length(float2(offset*metres,view_depth(at)-depth)))*width;
            sum+=light.Load(int3(at,0)).rgb*share;weight+=share;
        }
    }
    return sum/weight;
}
float4 ps_across(float4 position : SV_Position) : SV_Target
{
    int2 pixel=int2(position.xy);
    if(surface.Load(int3(pixel,0)).a<=0)discard;
    return float4(spread(pixel,int2(1,0)),0);
}
// `scene` is added to the scene, its alpha left alone. `change` is the change in light itself, for the
// blended faces drawn over skin after this pass (scene.hlsl, skinChange); the target is cleared first.
// Red travels furthest, so beside a shadow, and across a narrow patch of light, lit skin lost most of its red and
// kept its blue: a grey-blue rim just inside the light. Where light is lost, red loses no larger a share than green.
// What red gains in the shadow, the warm edge, is left as it is.
float3 keep_warmth(float3 spreadLight,float3 own)
{
    float kept=min(spreadLight.g/max(own.g,1e-5),1);
    return float3(max(spreadLight.r,own.r*kept),spreadLight.gb);
}
struct DownOutput {float4 scene : SV_Target0; float4 change : SV_Target1;};
DownOutput ps_down(float4 position : SV_Position)
{
    int2 pixel=int2(position.xy);
    float4 own=surface.Load(int3(pixel,0));
    if(own.a<=0)discard;
    float3 before=drawn.Load(int3(pixel,0)).rgb,change=(keep_warmth(spread(pixel,int2(0,1)),before)-before)*own.a;
    DownOutput result;result.scene=float4(own.rgb*own.rgb*change,0);result.change=float4(change,0);
    return result;
}
