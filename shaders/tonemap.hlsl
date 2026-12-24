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
    // Chromatic aberration and vignette, 0 (none) to 1: photo mode's, or Settings > Graphics > Post processing.
    float aberration,vignette;
    float2 frame; // the share of the view photo mode's picture keeps, about the middle; 1 outside it
    float highlights,shadows; // -1 (darker) to 1 (brighter)
    float3 balance;           // white balance's gains (photo_grade.h, white_balance); 1 for none
    float grain;              // film grain, 0 to 1
    uint seed;                // another grain each frame
};

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}
float3 numbers(float3 color) {return float3(isnan(color.x) ? 0 : color.x,isnan(color.y) ? 0 : color.y,isnan(color.z) ? 0 : color.z);}
// Chromatic aberration: a lens that bends each colour a little differently draws the picture larger in red than in green
// and smaller in blue, more so toward the corners and not at all in the middle. Taken at places from blue's (-1) to
// red's (1), not at three alone, so an edge spreads into a run of colours and not three copies of itself.
static const int fringeTaps=8;
float fringe_place(int i) {return (i+.5)/fringeTaps*2-1;}
float3 fringe_weight(float place) {return saturate(1-1.6*abs(place-float3(.6,0,-.6)));}
float2 fringe_step(float2 uv,float2 size)
{
    float2 from=uv-.5,shape=float2(size.x/size.y,1);
    return from*(aberration*.02*dot(from*shape,from*shape)/(.25*dot(shape,shape)));
}
float3 loaded(int2 pixel)
{
    [branch] if(aberration>0) {
        uint width,height;scene.GetDimensions(width,height);
        float2 uv=(pixel+.5)/float2(width,height),apart=fringe_step(uv,float2(width,height));
        float3 sum=0,weights=0;
        for(int i=0;i<fringeTaps;++i) {
            float place=fringe_place(i);float3 weight=fringe_weight(place);
            sum+=weight*clamp(numbers(scene.SampleLevel(bloomSampler,uv-apart*place,0).rgb),0,60000);weights+=weight;
        }
        return sum/weights;
    }
    return numbers(scene.Load(int3(pixel,0)).rgb);
}
// White balance, by the eye's three cone responses.
float3 balanced(float3 color)
{
    [branch] if(all(balance==1))return color;
    const float3x3 toCones={.390405,.549941,.00892632, .0708416,.963172,.00135775, .0231082,.128021,.936245};
    const float3x3 fromCones={2.85847,-1.62879,-.0248910, -.210182,1.15820,.000324281, -.0418120,-.118169,1.06867};
    return max(mul(fromCones,mul(toCones,color)*balance),0);
}
// The bright and the dark parts brightened or darkened by up to a stop and a half, before the tone curve, where a bright
// sky still has what the curve and white would take. The steps between brightnesses stay in order at any setting.
float3 parted(float3 color)
{
    [branch] if(highlights==0 && shadows==0)return color;
    float light=dot(color,float3(.2126,.7152,.0722)),place=light/(light+1);
    return color*exp2(1.5*(highlights*smoothstep(.3,.9,place)+shadows*(1-smoothstep(0,.4,place))));
}
// Exposed and tone-mapped, before it is held to white.
float3 curve(float3 hdr_color,int2 pixel)
{
    uint width,height;scene.GetDimensions(width,height);
    hdr_color=clamp(hdr_color+bloom.SampleLevel(bloomSampler,(pixel+.5)/float2(width,height),0).rgb,0,60000);
    float3 exposed=parted(balanced(hdr_color)*exposure[0]*exp2(brightness));
    // As a lens loses light, before the tone curve: even about the middle, most in the picture's own corners.
    float2 out_from=((pixel+.5)/float2(width,height)-.5)*2/frame;
    float fall=1+.75*vignette*dot(out_from,out_from);
    exposed/=fall*fall;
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
// Film grain, on the picture as shown: strongest in the middle tones, the same size whatever the window's, and mostly
// brightness with a little colour.
float3 grain_noise(int2 cell)
{
    uint3 v=uint3(cell,seed)*1664525u+1013904223u;
    v.x+=v.y*v.z;v.y+=v.z*v.x;v.z+=v.x*v.y;v^=v>>16;v.x+=v.y*v.z;v.y+=v.z*v.x;v.z+=v.x*v.y;
    return float3(v&0xffffu)/65535-.5;
}
float3 grained(float3 color,int2 pixel)
{
    [branch] if(grain<=0)return color;
    uint width,height;scene.GetDimensions(width,height);
    float2 at=(pixel+.5)/max(height/900.,1)-.5;int2 cell=int2(floor(at));float2 part=smoothstep(0,1,at-cell);
    float3 noise=lerp(lerp(grain_noise(cell),grain_noise(cell+int2(1,0)),part.x),
        lerp(grain_noise(cell+int2(0,1)),grain_noise(cell+int2(1,1)),part.x),part.y);
    noise=lerp(noise,noise.ggg,.75);
    float3 shown=pow(saturate(color),1/2.2);float light=dot(shown,float3(.2126,.7152,.0722));
    return pow(saturate(shown+noise*grain*.16*lerp(.35,1,4*light*(1-light))),2.2);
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
    return float4(dithered(grained(graded_color(tone(pixel)),pixel),pixel),hdrPeak>0 ? 0 : 1);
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
float3 own_color(float3 stored,float cover)
{
    float3 own=compress(clamp(stored,0,60000))/max(cover,1e-4);
    own*=min(1,.999/max(max(own.r,max(own.g,own.b)),1e-6));
    return expand(own);
}
float3 subject(int2 pixel,float cover)
{
    float3 own=own_color(numbers(scene.Load(int3(pixel,0)).rgb),cover);
    [branch] if(aberration>0) {
        // Within the avatar only: past its edge there is no colour to bring in, and its cover stays as it is.
        uint width,height;scene.GetDimensions(width,height);
        float2 uv=(pixel+.5)/float2(width,height),apart=fringe_step(uv,float2(width,height));
        float3 sum=0,weights=0;
        for(int i=0;i<fringeTaps;++i) {
            float place=fringe_place(i);float3 weight=fringe_weight(place);float2 at=uv-apart*place;
            float there=saturate(matte.SampleLevel(bloomSampler,at,0));
            sum+=weight*(there<.5 ? own : own_color(numbers(scene.SampleLevel(bloomSampler,at,0).rgb),there));weights+=weight;
        }
        own=sum/weights;
    }
    return lit(own,pixel);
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
    float3 sharp=grained(graded_color(clamp(e+gain*(e-.25*(b+d+f+h)),lowest,highest)),pixel);
    if(checker==0)return float4(dithered(sharp,pixel),hdrPeak>0 ? 0 : 1);
    // The grid: #666666 and #999999, as the target takes them (linear).
    int2 square=pixel/int(abs(checker));
    float3 grid=((square.x+square.y)&1) ? .1329 : .3185;
    if(checker>0)return float4(lerp(grid,sharp,cover),1);
    return cover>0 ? float4(sharp,cover) : float4(grid,0);
}
