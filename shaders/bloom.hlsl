// Bloom. One half-resolution pyramid is fed by two things: the glow set on Second Life faces, which
// scene.hlsl leaves as an amount in the alpha of the HDR scene target, and, when enabled, any part
// of the scene brighter than a threshold. The pyramid is blurred on the way down and recombined on
// the way up; tonemap.hlsl adds the result to the scene before exposure and tone mapping.
Texture2D<float4> source : register(t0);
Texture2D<float4> glowMask : register(t1);
StructuredBuffer<float> exposure : register(t2);
SamplerState linearClamp : register(s0);
cbuffer Bloom : register(b0) {
    float2 texel;      // one texel of the source, in UV
    float2 target;     // one pixel of the target, in UV
    float2 maskOffset; // from the antialiased image to this frame's jittered one, in UV
    float glow;        // bloom per unit of face glow
    float strength;    // bloom from bright areas; zero turns that source off
    float threshold;   // exposed luminance where bright areas start to bloom
    float scatter;     // share each level takes from the wider level below it
};

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}
float luminance(float3 color) {return dot(color,float3(.2126,.7152,.0722));}
float3 level(float2 uv) {return source.SampleLevel(linearClamp,uv,0).rgb;}
// What one point of the scene sends into the bloom.
float3 emitted(float2 uv)
{
    float3 color=source.SampleLevel(linearClamp,uv,0).rgb;
    color=float3(isfinite(color.x) ? color.x : 0,isfinite(color.y) ? color.y : 0,isfinite(color.z) ? color.z : 0);
    color=clamp(color,0,60000);
    float amount=glow*saturate(glowMask.SampleLevel(linearClamp,uv+maskOffset,0).a);
    if(strength>0) {
        // A soft knee below the threshold, so surfaces do not pop as they cross it.
        float bright=luminance(color)*exposure[0],knee=threshold*.5;
        float soft=clamp(bright-threshold+knee,0,2*knee);
        soft=soft*soft/(4*knee+1e-5);
        amount+=strength*max(soft,bright-threshold)/max(bright,1e-5);
    }
    return color*amount;
}
// Thirteen bilinear taps covering a 6x6 texel area as five overlapping boxes
// (Jimenez, "Next Generation Post Processing in Call of Duty: Advanced Warfare").
#define BLOOM_TAPS(fetch) \
    float3 a=fetch(uv+texel*float2(-2,-2)),b=fetch(uv+texel*float2(0,-2)),c=fetch(uv+texel*float2(2,-2)); \
    float3 d=fetch(uv+texel*float2(-2,0)),e=fetch(uv),f=fetch(uv+texel*float2(2,0)); \
    float3 g=fetch(uv+texel*float2(-2,2)),h=fetch(uv+texel*float2(0,2)),i=fetch(uv+texel*float2(2,2)); \
    float3 j=fetch(uv+texel*float2(-1,-1)),k=fetch(uv+texel*float2(1,-1)); \
    float3 l=fetch(uv+texel*float2(-1,1)),m=fetch(uv+texel*float2(1,1));

float4 ps_prefilter(float4 position : SV_Position) : SV_Target
{
    float2 uv=position.xy*target;
    BLOOM_TAPS(emitted)
    // Each box counts for less the brighter it is, so one very bright pixel cannot flicker
    // through the whole pyramid as it moves between samples.
    float3 boxes[5]={(j+k+l+m)*.25,(a+b+d+e)*.25,(b+c+e+f)*.25,(d+e+g+h)*.25,(e+f+h+i)*.25};
    float3 sum=0;float total=0;
    for(uint n=0;n<5;++n) {
        float weight=(n==0 ? .5 : .125)/(1+luminance(boxes[n])*exposure[0]);
        sum+=boxes[n]*weight;total+=weight;
    }
    return float4(sum/total,1);
}
float4 ps_down(float4 position : SV_Position) : SV_Target
{
    float2 uv=position.xy*target;
    BLOOM_TAPS(level)
    return float4((j+k+l+m)*.125+e*.125+(a+c+g+i)*.03125+(b+d+f+h)*.0625,1);
}
// A 3x3 tent of the wider level, blended over the level being drawn to by the alpha returned here.
float4 ps_up(float4 position : SV_Position) : SV_Target
{
    float2 uv=position.xy*target;
    float3 sum=level(uv)*4;
    sum+=(level(uv+texel*float2(-1,0))+level(uv+texel*float2(1,0))+level(uv+texel*float2(0,-1))+level(uv+texel*float2(0,1)))*2;
    sum+=level(uv+texel*float2(-1,-1))+level(uv+texel*float2(1,-1))+level(uv+texel*float2(-1,1))+level(uv+texel*float2(1,1));
    return float4(sum/16,scatter);
}
