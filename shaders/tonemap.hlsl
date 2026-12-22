// Base SL defaults: Hill ACES, blended 70% with the exposed linear scene; none of it for a classic sky.
#include "../third_party/aces-hill/ACES.hlsl"
Texture2D<float4> scene : register(t0);
StructuredBuffer<float> exposure : register(t1); // [0] exposure, [1] share of the tone curve
// Face glow and bright areas, already blurred (bloom.hlsl), at half the scene's resolution.
Texture2D<float4> bloom : register(t2);
SamplerState bloomSampler : register(s0);
cbuffer Tone : register(b0) {
    // The unsharp mask's strength after temporal antialiasing (ps_sharp only), 0 to 1.
    float sharpness;
    // Photo mode's transparent background (ps_sharp only): 0 without. Otherwise the size in pixels of the squares of
    // the grid shown where the avatar is not; negative on the frame that is saved, which is the avatar's own colour
    // with how much of the pixel it covers as alpha.
    float checker;
    // Photo mode's look (photo_grade.h): stops of exposure, then contrast, gamma, saturation and sepia on the
    // picture's own (sRGB) values. `graded` is 0 when they change nothing.
    float brightness,contrast,gamma,saturation,sepia;
    uint graded;
    // The gamma of a sky with no probe ambiance (postDeferredTonemap.glsl, legacyGamma): the picture's sRGB
    // values become 1 - (1 - c)^gamma. 1 for any other sky.
    float skyGamma;
    // HDR output (hdr_output.hlsl): the display's peak over paper white; 0 for a standard display. The picture is the
    // standard one with alpha 0, so what is drawn over it later marks its cover, and ps_excess gives the light past white.
    float hdrPeak;
};

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}
float3 loaded(int2 pixel)
{
    float3 hdr_color=scene.Load(int3(pixel,0)).rgb;
    return float3(isnan(hdr_color.x) ? 0 : hdr_color.x,isnan(hdr_color.y) ? 0 : hdr_color.y,isnan(hdr_color.z) ? 0 : hdr_color.z);
}
// Exposed and tone-mapped, before it is held to white.
float3 curve(float3 hdr_color,int2 pixel)
{
    uint width,height;scene.GetDimensions(width,height);
    hdr_color=clamp(hdr_color+bloom.SampleLevel(bloomSampler,(pixel+.5)/float2(width,height),0).rgb,0,60000);
    float3 exposed=hdr_color*exposure[0]*exp2(brightness);
    return lerp(exposed,ACESFitted(exposed),exposure[1]);
}
float3 lit(float3 hdr_color,int2 pixel)
{
    float3 shown=saturate(curve(hdr_color,pixel));
    [branch] if(skyGamma!=1) {
        float3 c=lerp(shown*12.92,1.055*pow(shown,1/2.4)-.055,step(.0031308,shown));
        c=1-pow(1-saturate(c),skyGamma);
        shown=lerp(c/12.92,pow((c+.055)/1.055,2.4),step(.04045,c));
    }
    return shown;
}
float3 tone(int2 pixel) {return lit(loaded(pixel),pixel);}
// The look, on a tone-mapped colour (linear, 0 to 1).
float3 graded_color(float3 color)
{
    [branch] if(graded==0)return color;
    float3 shown=pow(saturate(color),1/2.2);
    shown=saturate((shown-.5)*contrast+.5);
    shown=pow(shown,1/gamma);
    shown=saturate(lerp(dot(shown,float3(.2126,.7152,.0722)),shown,saturation));
    float3 aged=saturate(float3(dot(shown,float3(.393,.769,.189)),dot(shown,float3(.349,.686,.168)),dot(shown,float3(.272,.534,.131))));
    return pow(lerp(shown,aged,sepia),2.2);
}
// The picture is kept in 8 bits: half a step of still noise either way, so a smooth sky does not show the steps. In linear
// light, a step of the target's (sRGB) values is as long as its curve is steep there.
float3 dithered(float3 color,int2 pixel)
{
    float noise=frac(52.9829189*frac(dot(float2(pixel),float2(.06711056,.00583715))))-.5;
    return color+noise/255*max(1/12.92,2.275*pow(saturate(color),.5833));
}
float4 ps_main(float4 position : SV_Position) : SV_Target
{
    int2 pixel=int2(position.xy);
    return float4(dithered(graded_color(tone(pixel)),pixel),hdrPeak>0 ? 0 : 1);
}
// HDR output: how far past white the picture goes, in paper whites, where the standard picture stops at 1. Each channel
// is kept as it is up to white and eases toward the display's peak above it.
float4 ps_excess(float4 position : SV_Position) : SV_Target
{
    float3 shown=curve(loaded(int2(position.xy)),int2(position.xy));
    float room=max(hdrPeak-1,1e-3);
    float3 eased=1+room*(1-exp(-max(shown-1,0)/room));
    return float4(lerp(shown,eased,step(1,shown))-saturate(shown),0);
}
// After temporal antialiasing, which softens the image: an unsharp mask on the tone-mapped result, held
// within the range of the pixel and its four neighbours. Ramps that TAA smeared are steepened back toward
// their ends at any brightness, but nothing is pushed past its neighbourhood, so there are no halos and a
// lone bright or dark pixel is not exaggerated. Strength 0 is off, 1 the strongest.
// How much of each pixel the avatar covers (temporal_aa.hlsl, matteOut).
Texture2D<float> matte : register(t4);
float3 compress(float3 color) {return color/(1+max(color.r,max(color.g,color.b)));}
float3 expand(float3 color) {return color/max(1-max(color.r,max(color.g,color.b)),1./60000);}
// The resolved colour of a cut-out avatar is its own, compressed, times its cover (temporal_aa.hlsl, scene_color).
float3 subject(int2 pixel,float cover)
{
    float3 own=compress(clamp(loaded(pixel),0,60000))/max(cover,1e-4);
    own*=min(1,.999/max(max(own.r,max(own.g,own.b)),1e-6));
    return lit(expand(own),pixel);
}
// This frame's screen motion (UV) per pixel, from the TAA geometry pass.
Texture2D<float4> motion : register(t3);
// A still pixel's history converges sharp; a moving one is resampled every frame and softens. The unsharp
// gain at full strength, from still to moving, reaching moving at half a pixel per frame.
static const float stillSharpen=2.5,movingSharpen=4;
float4 ps_sharp(float4 position : SV_Position) : SV_Target
{
    uint width,height;scene.GetDimensions(width,height);
    int2 pixel=int2(position.xy),limit=int2(width,height)-1;
    int2 above=clamp(pixel+int2(0,-1),0,limit),before=clamp(pixel+int2(-1,0),0,limit);
    int2 after=clamp(pixel+int2(1,0),0,limit),below=clamp(pixel+int2(0,1),0,limit);
    float3 e,b,d,f,h;float cover=1;
    [branch] if(checker!=0) {
        cover=saturate(matte.Load(int3(pixel,0)));
        e=subject(pixel,cover);
        // A neighbour the avatar hardly covers has no colour of its own to sharpen against.
        float cb=matte.Load(int3(above,0)),cd=matte.Load(int3(before,0)),cf=matte.Load(int3(after,0)),ch=matte.Load(int3(below,0));
        b=cb<.5 ? e : subject(above,cb);d=cd<.5 ? e : subject(before,cd);
        f=cf<.5 ? e : subject(after,cf);h=ch<.5 ? e : subject(below,ch);
    } else {e=tone(pixel);b=tone(above);d=tone(before);f=tone(after);h=tone(below);}
    float3 lowest=min(min(min(b,d),min(f,h)),e),highest=max(max(max(b,d),max(f,h)),e);
    // The motion is the scene's size, smaller than this under resolution scaling.
    uint motionWidth,motionHeight;motion.GetDimensions(motionWidth,motionHeight);
    int2 moving=int2((pixel+.5)*float2(motionWidth,motionHeight)/float2(width,height));
    float speed=length(motion.Load(int3(moving,0)).xy*float2(width,height));
    float gain=saturate(sharpness)*lerp(stillSharpen,movingSharpen,saturate(2*speed));
    float3 sharp=graded_color(clamp(e+gain*(e-.25*(b+d+f+h)),lowest,highest));
    if(checker==0)return float4(dithered(sharp,pixel),hdrPeak>0 ? 0 : 1);
    // The grid: #666666 and #999999, as the target takes them (linear).
    int2 square=pixel/int(abs(checker));
    float3 grid=((square.x+square.y)&1) ? .1329 : .3185;
    if(checker>0)return float4(lerp(grid,sharp,cover),1);
    return cover>0 ? float4(sharp,cover) : float4(grid,0);
}
