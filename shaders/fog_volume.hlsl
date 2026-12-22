// Volumetric fog (doc/environment-settings.md, phase 6b). One thread walks one column of the volume:
// the view ray through the middle of a tile of pixels, from the eye out to fogEye.w metres, in slices
// that lie at the square of their index (atmosphere.hlsli, fog_slice_coordinate). Along it the sun's
// shadow maps are sampled, and at each slice it keeps:
// - The share of Second Life's haze up to there that is lit by sunlight in shadow. The haze toward a
//   surface is light scattered toward the eye from every point in between, each dimmed by the haze in
//   front of it; scene.hlsl takes the shadowed share of its sunlight away. With nothing in shadow the
//   share is zero and the haze is exactly Second Life's. The share is measured with the green
//   channel's thickness: over this short a reach the three channels give nearly the same share.
// - For an optional extra mist: how much of what lies behind it comes through, and the light it sends
//   toward the eye. The mist is lit as the ground is, by the sky's sunlight and ambient light, and
//   scatters mostly forward (Henyey-Greenstein), so it is brightest looking toward the sun. There is
//   none within fogMist.z metres of the eye; it thickens to full density by twice that, and fades out
//   over the far half of the reach. It scatters fogMist.w of the ambient light, and in shadow it loses
//   half of that as well as the sunlight.
// Under the water (fogWater.w, water_column below) the volume holds instead the sunlight the water scatters
// toward the eye, in shafts.
#include "shadows.hlsli"
cbuffer FogVolume : register(b0) {
    row_major float4x4 fogInverseClip; // clip position to eye-relative position
    float4 fogEye;   // xyz: the eye relative to shadowCamera; w: metres the volume reaches
    float4 fogMist;  // x: the mist's extinction per metre; y: noise phase; z: metres it starts at; w: share of ambient light
    uint4 fogSize;   // columns, rows, slices, shadow samples per slice
    float4 sunDirection,atmosphereFlags,atmosphereLight,atmosphereSunlit,atmosphereBlueDensity,atmosphereBlueHorizon,atmosphereHaze,atmosphereGlow,atmosphereAmbient;
    float4 fogSun;   // rgb: the sunlight surfaces get, linear (scene.hlsl sunColor)
    // The physical sky, when atmosphereGlow.z is set (physical_sky.hlsli): the camera's distance from the
    // planet's centre in physicalMoon.w, and the tables' extinction per metre at sea level, thickened as the
    // haze toward surfaces is (scene.hlsl, physical_haze).
    float4 physicalMoon,physicalRayleigh;
    // Under the water: its height relative to shadowCamera, absorption per unit of clarity's inverse, the god
    // rays' strength, 1; the caustics' tiles per metre, their strength, shadowCamera's x and z.
    float4 fogWater,fogCaustic;
    // The water's own colour (w 1 when it is set) and absorption per metre at clarity 1 (scene.hlsl waterTint, waterAbsorb).
    float4 fogWaterTint,fogWaterAbsorb;
};
// How much light the mist scatters rather than absorbs, and how strongly forward it scatters.
static const float mistAlbedo=.8,mistForward=.5;
RWTexture3D<float2> fogShadowOut : register(u0); // shadowed share of the haze's sunlight, mist transmittance
RWTexture3D<float3> fogLightOut : register(u1);  // light the mist sends toward the eye
// How much of the light the cloud layer leaves the eye (clouds.hlsl, cloud_eye_light_ps), from last frame.
Texture2D<float> fogCloudLight : register(t0);
// The water's caustics (WaterRenderer::caustics), and a sampler that tiles them.
Texture2D<float4> fogCaustics : register(t1);
SamplerState fogWrap : register(s0);
float3 from_srgb(float3 x) {return lerp(x/12.92,pow((x+.055)/1.055,2.4),step(.04045,x));}
#include "atmosphere.hlsli"
bool classic_mist() {return atmosphereFlags.y!=0;}
// Under the water: what the water's sunlight sends toward the eye along `dir`, up to the surface. Light
// reaches a point down the sun's ray as the surface bends it, through the caustics where it came in, dimmed
// by the water above it; the sun's shadows take it away. The caustics are read blurred, wider the deeper:
// shafts are broader than the lines they come from. The light scatters mostly forward. The water's ambient
// light and how much of what lies behind comes through are scene.hlsl's (water_fog), which reads this.
void water_column(uint2 column,float3 dir,float noise)
{
    bool region=fogWaterTint.w==1;
    float3 sigma=(region ? fogWaterAbsorb.rgb : float3(.33,.1125,.0525))*fogWater.y,colour=region ? fogWaterTint.rgb : float3(.025,.18,.22);
    float3 s=normalize(float3(sunDirection.x,max(sunDirection.y,.05),sunDirection.z)),up=-refract(-s,float3(0,1,0),1/1.333);
    float g=.7,phase=.15+.15*fogWater.z*(1-g*g)/pow(max(1+g*g-2*g*dot(dir,up),1e-4),1.5);
    float3 sun=fogSun.rgb*phase*fogCloudLight.Load(int3(0,0,0));
    float range=fogEye.w,surface=dir.y>1e-5 ? max(0,fogWater.x-fogEye.y)/dir.y : 1e9;
    uint slices=fogSize.z,samples=fogSize.w;
    float near=0;float3 through=1,light=0;
    fogShadowOut[uint3(column,0)]=float2(0,1);fogLightOut[uint3(column,0)]=0;
    for(uint k=1;k<slices;++k) {
        float t=float(k)/(slices-1),far=min(range*t*t,surface),span=far-near;
        if(span>0) {
            float3 lit=0;
            for(uint j=0;j<samples;++j) {
                float3 q=fogEye.xyz+dir*(near+span*(j+noise)/samples);
                float depth=max(0,fogWater.x-q.y);
                float2 entry=q.xz+fogCaustic.zw+up.xz*(depth/up.y);
                float shaft=fogCaustics.SampleLevel(fogWrap,entry*fogCaustic.x,3+log2(1+depth*.25)).r;
                lit+=sun_visibility(q,0)*max(0,1+(shaft-1)*3*fogCaustic.y)*exp(-.6*sigma*depth/up.y); // scene.hlsl waterDescent
            }
            // The eye sees through thinner water than the light comes down (scene.hlsl waterSight).
            float3 next=through*exp(-.3*sigma*span);
            light+=(through-next)*colour*sun*lit/samples;through=next;
        }
        near=max(near,far);
        fogShadowOut[uint3(column,k)]=float2(0,1);fogLightOut[uint3(column,k)]=light;
    }
}

[numthreads(8,8,1)]
void build(uint3 id : SV_DispatchThreadID)
{
    if(any(id.xy>=fogSize.xy))return;
    float2 ndc=(float2(id.xy)+.5)/float2(fogSize.xy)*float2(2,-2)+float2(-1,1);
    float4 h=mul(float4(ndc,.5,1),fogInverseClip);
    float3 dir=normalize(h.xyz/h.w);
    // One tile across and one down from there: the shadow samples below spread that far around it, as wide as the volume's
    // own blending between tiles. All on the ray through the middle, they drew the edge of a hill's shadow in the haze in steps a tile high.
    float4 hx=mul(float4(ndc+float2(2./fogSize.x,0),.5,1),fogInverseClip),hy=mul(float4(ndc-float2(0,2./fogSize.y),.5,1),fogInverseClip);
    float3 across=normalize(hx.xyz/hx.w)-dir,down=normalize(hy.xyz/hy.w)-dir;
    [branch] if(fogWater.w!=0) {
        water_column(id.xy,dir,frac(52.9829189*frac(dot(float2(id.xy)+5.588238*fogMist.y,float2(.06711056,.00583715)))));
        return;
    }
    // The physical sky's haze is the air at the camera's height, with no ceiling (scene.hlsl, physical_haze).
    bool physical=atmosphereGlow.z!=0;
    float sigma=physical ? physical_local_extinction().g*atmosphereHaze.z : atmosphere_extinction().g;
    // The light the mist gets, in the same units as the light on a white surface: the sun's as a
    // classic sky lights legacy materials facing it (scene.hlsl) or as sunColor, times the phase
    // function relative to a surface's 1/pi; and the ambient light as a classic sky's amblit.
    float3 sun=classic_mist() ? from_srgb(atmosphereSunlit.rgb*1.35*.7)*1.1 : fogSun.rgb;
    float g=mistForward,c=dot(dir,sunDirection.xyz);
    sun*=mistAlbedo*3.14159265*(1-g*g)/(4*3.14159265*pow(max(1+g*g-2*g*c,1e-4),1.5));
    sun*=fogCloudLight.Load(int3(0,0,0));
    float3 cloudy=atmosphereAmbient.rgb+(1-atmosphereAmbient.rgb)*atmosphereHaze.w*.5;
    float3 ambient=mistAlbedo*fogMist.w*from_srgb(pow(max(cloudy,0),.9)*.57*.9)*(classic_mist() ? 1.1 : 1);
    float range=fogEye.w;uint slices=fogSize.z,samples=fogSize.w;
    // Interleaved gradient noise (Jimenez 2014) staggers the samples between neighbouring columns.
    float noise=frac(52.9829189*frac(dot(float2(id.xy)+5.588238*fogMist.y,float2(.06711056,.00583715))));
    float near=0,nearHaze=0,shadowed=0,through=1;float3 light=0;
    fogShadowOut[uint3(id.xy,0)]=float2(0,1);fogLightOut[uint3(id.xy,0)]=0;
    for(uint k=1;k<slices;++k) {
        float t=float(k)/(slices-1),far=range*t*t,span=far-near;
        float farHaze=1-exp(-sigma*(physical ? far : atmosphere_path(dir,far)));
        float lit=0;float3 mist=0;
        for(uint j=0;j<samples;++j) {
            float2 spread=frac((k*samples+j)*float2(.7548776662,.5698402910))*2-1; // R2 sequence (Roberts 2018)
            float visible=sun_visibility(fogEye.xyz+(dir+across*spread.x+down*spread.y)*(near+span*(j+noise)/samples),0);
            lit+=visible;
            // Air in the sun's shadow is usually also out of some of the sky's light (under a roof, among
            // trees); the shadow maps cannot tell how much, so half the ambient goes with the sunlight.
            mist+=sun*visible+ambient*(.5+.5*visible);
        }
        lit/=samples;mist/=samples;
        shadowed+=(1-lit)*(farHaze-nearHaze);
        float middle=near+.5*span,start=fogMist.z;
        float density=fogMist.x*(1-smoothstep(.5*range,range,middle))*(start>0 ? smoothstep(start,2*start,middle) : 1);
        float next=through*exp(-density*span);
        light+=(through-next)*mist;through=next;
        fogShadowOut[uint3(id.xy,k)]=float2(farHaze>1e-7 ? saturate(shadowed/farHaze) : 0,through);
        fogLightOut[uint3(id.xy,k)]=light;
        near=far;nearHaze=farHaze;
    }
}
