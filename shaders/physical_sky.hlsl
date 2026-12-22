// The experimental physical sky's tables (doc/environment-settings.md, section 21; physical_sky.hlsli), built
// each frame it is on, before anything that shows the sky is drawn:
// - transmittance: the light that comes through from a height toward a direction, Bruneton's mapping;
// - multiple_scattering: Hillaire's light scattered more than once, per unit of sunlight, by height and
//   the sun's elevation there;
// - sky_view: the light the sky sends toward the camera at its height, in six slices per unit of each
//   body's light (physical_sky.hlsli);
// - summary: two gains that bring the physical sky to Second Life's brightness, one for the sky away from
//   the sun and one for the haze's glow around it; how far to fall back to Second Life's sky where there is
//   too little physical light to scale; and the horizon, zenith and ground averages that stand in for the
//   gradient Second Life's sky gives (src/sky_lighting.cpp);
// - haze: what the haze toward surfaces takes from all of these, for every direction (physical_sky.hlsli).
cbuffer PhysicalSky : register(b0) {
    float4 physicalRayleigh; // rgb: Rayleigh extinction per metre at sea level, all of which scatters; w: the haze's
    float4 physicalMie;      // x: share of the haze's extinction that scatters; y: ozone's share of Earth's layer
    float4 physicalSun,physicalMoon,physicalSunSource,physicalMoonSource; // as physical_sky.hlsli describes
    // Second Life's own sky, as scene.hlsl's Lighting holds it, for the summary.
    float4 sunDirection,atmosphereFlags,atmosphereLight,atmosphereSunlit,atmosphereBlueDensity,atmosphereBlueHorizon,atmosphereHaze,atmosphereGlow,atmosphereAmbient;
    // The look (physical_sky.hlsli, physical_look_a and physical_look_b), passed on to the lookups by the summary.
    float4 physicalLookA,physicalLookB;
};
Texture2D<float4> transmittanceIn : register(t0);
Texture2D<float4> scatteringIn : register(t1);
Texture2DArray<float4> physicalSkyView : register(t2);
SamplerState tableSampler : register(s0);
RWTexture2D<float4> transmittanceOut : register(u0);
RWTexture2D<float4> scatteringOut : register(u1);
RWTexture2DArray<float4> skyViewOut : register(u2);
RWStructuredBuffer<float4> summaryOut : register(u3);
RWTexture2DArray<float4> hazeOut : register(u4);
#define PHYSICAL_SAMPLER tableSampler
#define ATMOSPHERE_TABLES
#define ATMOSPHERE_TRANSMITTANCE
#define physicalTransmittance transmittanceIn
#define PHYSICAL_LOOK_CONSTANTS
float4 physical_look_a() {return physicalLookA;}
float4 physical_look_b() {return physicalLookB;}
// The exposure in force (exposure.hlsl; the last frame's): [0] the exposure, [1] the share of the tone curve.
StructuredBuffer<float> exposureIn : register(t4);
// The level that shows as white: the light that reaches white after the exposure and the tone curve. With no
// tone curve (a classic sky, exposure fixed at 1) that is 1; Hill's ACES blended 70 % reaches white at about
// 1.3 (tonemap.hlsl).
float physical_white() {return lerp(1,1.3,saturate(exposureIn[1]))/max(exposureIn[0],1e-3);}
StructuredBuffer<float4> physicalSummary : register(t3); // the summary as the haze table reads it; the other tables leave it unbound
float3 from_srgb(float3 x) {return lerp(x/12.92,pow((x+.055)/1.055,2.4),step(.04045,x));}
#include "atmosphere.hlsli"
// The scattering table's rows lie at the cube of their index in height. Evenly spaced they were 3.2 km apart, and in thick
// haze the light 3 km up, many thousand times the ground's, bled down between two rows: olive ground, and the sky in steps.
static const uint scatteringSize=32;
// Below this share of the moon's brightness as a source, the raw physical sky's mean holds too little
// light to scale up without amplifying what is left of the tables' arithmetic, and the sky falls back to
// Second Life's. A moonlit sky's mean is still a few ten-thousandths of its source under the default
// day's thick, dark night haze (about 8e-11 against 2.2e-7); with neither body able to light it, it is zero or
// the last of the sun's light far below the horizon. Single-precision tables and sums hold it with room.
static const float summaryFloor=1e-5;

struct Medium {float3 rayleigh,mie,extinction;}; // scattering of each layer, and the total extinction
Medium medium(float r)
{
    float h=max(r-physicalGround,0),rayleigh=exp(-h/physicalRayleighHeight),mie=exp(-h/physicalMieHeight);
    float ozone=max(0,1-abs(h-physicalOzoneCentre)/physicalOzoneHalfWidth);
    Medium m;
    m.rayleigh=physicalRayleigh.rgb*rayleigh;m.mie=physicalRayleigh.w*mie*physicalMie.x;
    m.extinction=physicalRayleigh.rgb*rayleigh+physicalRayleigh.w*mie+physicalOzone*ozone*physicalMie.y;
    return m;
}
float to_ground(float r,float mu) {return max(0,-r*mu-sqrt(max(0,r*r*(mu*mu-1)+physicalGround*physicalGround)));}
float unit_from_sub_uv(float u,uint size) {return (u*size-.5)/(size-1);}
float3 transmittance_to_light(float r,float mu)
{
    return physical_hits_ground(r,mu) ? 0 : transmittanceIn.SampleLevel(tableSampler,physical_transmittance_uv(r,mu),0).rgb;
}
float3 scattering_lookup(float r,float mu)
{
    float2 uv=float2(physical_sub_uv(saturate(mu*.5+.5),scatteringSize),physical_sub_uv(pow(saturate((r-physicalGround)/(physicalTop-physicalGround)),1/3.),scatteringSize));
    return scatteringIn.SampleLevel(tableSampler,uv,0).rgb;
}

[numthreads(8,8,1)]
void transmittance(uint3 id : SV_DispatchThreadID)
{
    if(any(id.xy>=uint2(physicalTransmittanceWidth,physicalTransmittanceHeight)))return;
    float xMu=unit_from_sub_uv((id.x+.5)/physicalTransmittanceWidth,physicalTransmittanceWidth);
    float xR=unit_from_sub_uv((id.y+.5)/physicalTransmittanceHeight,physicalTransmittanceHeight);
    float H=sqrt(physicalTop*physicalTop-physicalGround*physicalGround),rho=H*saturate(xR),r=sqrt(rho*rho+physicalGround*physicalGround);
    float dMin=physicalTop-r,dMax=rho+H,d=dMin+saturate(xMu)*(dMax-dMin);
    float mu=d==0 ? 1 : clamp((H*H-rho*rho-d*d)/(2*r*d),-1,1);
    // Steps grow with the square of their index, as in sky_lighting.cpp's physical_optical_depth.
    const uint steps=40;float3 depth=0;
    for(uint i=0;i<steps;++i) {
        float a=float(i)/steps,b=float(i+1)/steps,t=d*(a*a+b*b)/2,dt=d*(b*b-a*a);
        depth+=medium(sqrt(r*r+t*t+2*r*mu*t)).extinction*dt;
    }
    transmittanceOut[id.xy]=float4(exp(-depth),1);
}

// Hillaire's multiple scattering: one group per texel, one thread per direction of a second scattering.
static const uint scatteringDirections=64;
static const float groundAlbedo=.1;
groupshared float3 scatteredOnce[scatteringDirections],scatteredTwice[scatteringDirections];
[numthreads(scatteringDirections,1,1)]
void multiple_scattering(uint3 group : SV_GroupID,uint lane : SV_GroupIndex)
{
    float mu=unit_from_sub_uv((group.x+.5)/scatteringSize,scatteringSize)*2-1;
    float up=saturate(unit_from_sub_uv((group.y+.5)/scatteringSize,scatteringSize)),r=physicalGround+up*up*up*(physicalTop-physicalGround);
    r=clamp(r,physicalGround+1,physicalTop-1);
    float3 sun=float3(sqrt(saturate(1-mu*mu)),mu,0);
    // Directions spread evenly over the sphere.
    float i=lane+.5,z=1-2*i/scatteringDirections,phi=i*2.39996323,s=sqrt(saturate(1-z*z));
    float3 dir=float3(s*cos(phi),z,s*sin(phi));
    bool ground=physical_hits_ground(r,dir.y);
    float reach=ground ? to_ground(r,dir.y) : physical_to_top(r,dir.y);
    const uint steps=20;float3 throughput=1,once=0,twice=0;float3 origin=float3(0,r,0);
    for(uint k=0;k<steps;++k) {
        float t0=reach*k/steps,t1=reach*(k+1)/steps,t=(t0+t1)/2,dt=t1-t0;
        float3 p=origin+dir*t;float rp=length(p);
        Medium m=medium(rp);float3 scattering=m.rayleigh+m.mie;
        float3 step=exp(-m.extinction*dt);
        float3 lit=transmittance_to_light(rp,dot(p/rp,sun))*scattering/(4*physicalPi);
        float3 share=max(m.extinction,1e-12);
        once+=throughput*(lit-lit*step)/share;
        twice+=throughput*(scattering-scattering*step)/share;
        throughput*=step;
    }
    if(ground) {
        float3 p=origin+dir*reach,n=normalize(p);
        once+=throughput*transmittance_to_light(physicalGround,dot(n,sun))*saturate(dot(n,sun))*groundAlbedo/physicalPi;
    }
    scatteredOnce[lane]=once/scatteringDirections;scatteredTwice[lane]=twice/scatteringDirections;
    GroupMemoryBarrierWithGroupSync();
    for(uint stride=scatteringDirections/2;stride>0;stride>>=1) {
        if(lane<stride) {scatteredOnce[lane]+=scatteredOnce[lane+stride];scatteredTwice[lane]+=scatteredTwice[lane+stride];}
        GroupMemoryBarrierWithGroupSync();
    }
    // Every further order scatters the same share again: a geometric series.
    if(lane==0)scatteringOut[group.xy]=float4(scatteredOnce[0]/max(1-scatteredTwice[0],1e-3),1);
}

[numthreads(8,8,1)]
void sky_view(uint3 id : SV_DispatchThreadID)
{
    if(any(id.xy>=uint2(physicalViewWidth,physicalViewHeight)))return;
    float r=physicalMoon.w;float3 dir=physical_view_direction(id.xy,r),origin=float3(0,r,0);
    float reach=physical_hits_ground(r,dir.y) ? to_ground(r,dir.y) : physical_to_top(r,dir.y);
    float sunCos=dot(dir,physicalSun.xyz),moonCos=dot(dir,physicalMoon.xyz);
    float rayleighSun=physical_rayleigh_phase(sunCos),rayleighMoon=physical_rayleigh_phase(moonCos);
    const uint steps=32;float3 throughput=1,sun=0,sunHaze=0,sunMore=0,moon=0,moonHaze=0,moonMore=0;
    for(uint k=0;k<steps;++k) {
        float a=float(k)/steps,b=float(k+1)/steps,t=reach*(a*a+b*b)/2,dt=reach*(b*b-a*a);
        float3 p=origin+dir*t;float rp=length(p);float3 up=p/rp;
        Medium m=medium(rp);float3 scattering=m.rayleigh+m.mie;
        float sunMu=dot(up,physicalSun.xyz),moonMu=dot(up,physicalMoon.xyz);
        float3 toSun=transmittance_to_light(rp,sunMu),toMoon=transmittance_to_light(rp,moonMu);
        // Each step's light, dimmed by the step itself as it is crossed (Hillaire's integration).
        float3 step=exp(-m.extinction*dt),through=throughput*(1-step)/max(m.extinction,1e-12);
        sun+=toSun*m.rayleigh*rayleighSun*through;sunHaze+=toSun*m.mie*through;
        sunMore+=scattering_lookup(rp,sunMu)*scattering*through;
        moon+=toMoon*m.rayleigh*rayleighMoon*through;moonHaze+=toMoon*m.mie*through;
        moonMore+=scattering_lookup(rp,moonMu)*scattering*through;
        throughput*=step;
    }
    skyViewOut[uint3(id.xy,0)]=float4(sun,1);skyViewOut[uint3(id.xy,1)]=float4(sunHaze,1);
    skyViewOut[uint3(id.xy,2)]=float4(moon,1);skyViewOut[uint3(id.xy,3)]=float4(sunMore,1);
    skyViewOut[uint3(id.xy,4)]=float4(moonHaze,1);skyViewOut[uint3(id.xy,5)]=float4(moonMore,1);
}

// The summary: one thread per direction spread evenly over the upper half of the sky, and one per
// direction on a ring glowInner to glowOuter degrees from the sun.
// - The sky's gain, per channel: the mean of Second Life's sky over its mean of the physical sky, over
//   directions more than 45 degrees from the sun and away from the moon; the luminance's ratio, moved
//   the colour match (physical_look_b().z) of the way toward each channel's own ratio (bounded to a quarter and four times it), so the
//   sky takes Second Life's colour as well as its brightness.
//   Second Life has one light, the sun until it sets and the moon from then on, and its sky drops at once to the
//   moonlit one. Here, once the sun is down, its light and the moon's have a gain each: the sun's toward Second Life's
//   sky as the sun just under the horizon would light it, which gives way over the first 12 degrees to the moon's
//   toward Second Life's moonlit sky. One gain for both, fitted to the moonlit sky, raised the last of the sunset ever
//   further as it sank (brightest at 8 degrees down), and its colour match turned that green, so the match lets go too.
// - The glow's gain, one number: on the ring, above the horizon, the gain between 0 and the sky's largest
//   channel gain at which the physical sky's mean brightness as the display shows it (after the highlight
//   curve, clamped to white) matches Second Life's clamped the same way, by bisection; Second Life's glow
//   far above white must not drive it.
static const uint summaryDirections=256,bisections=10;
static const float glowInner=2,glowOuter=15;
groupshared float4 skySum[summaryDirections];
groupshared float3 secondLifeSum[summaryDirections],physicalSum[summaryDirections],moonlitSum[summaryDirections],moonSum[summaryDirections];
groupshared float allSum[summaryDirections],ringSum[summaryDirections];
groupshared float3 gradientSum[48];
float reduce_ring(uint lane,float value)
{
    ringSum[lane]=value;
    GroupMemoryBarrierWithGroupSync();
    for(uint stride=summaryDirections/2;stride>0;stride>>=1) {
        if(lane<stride)ringSum[lane]+=ringSum[lane+stride];
        GroupMemoryBarrierWithGroupSync();
    }
    float total=ringSum[0];
    GroupMemoryBarrierWithGroupSync();
    return total;
}
// The gain that brings a mean `from` to a mean `to`, by luminance and `match` of the way to each channel's own.
float3 summary_gain(float3 from,float3 to,float match)
{
    const float3 luminance=float3(.2126,.7152,.0722);
    float have=dot(from,luminance),gain=have>0 ? dot(to,luminance)/have : 0;
    float3 channel=select(from>0,to/max(from,1e-30),gain.xxx);
    return lerp(gain.xxx,clamp(channel,gain/4,gain*4),saturate(match));
}
[numthreads(summaryDirections,1,1)]
void summary(uint lane : SV_GroupIndex)
{
    const float3 luminance=float3(.2126,.7152,.0722);
    float white=physical_white();
    float i=lane+.5,y=i/summaryDirections,phi=i*2.39996323,s=sqrt(saturate(1-y*y));
    float3 dir=float3(s*cos(phi),y,s*sin(phi)),sun,moon,glow;
    physical_sky_parts(dir,sun,moon,glow);
    // The sun's share of the sky to reach (above): `lit` is Second Life's sky with the sun as its light, `moonlit`
    // the one it draws once the sun is down. The sun's colour as stored comes back from its linear source.
    bool down=physicalSun.y<0;
    float dusk=down ? smoothstep(-.208,0,physicalSun.y) : 1;dusk*=dusk;
    float brightest=max(1,max(physicalSunSource.r,max(physicalSunSource.g,physicalSunSource.b)));
    float3 stored=physicalSunSource.rgb/brightest;stored=select(stored<.0031308,stored*12.92,1.055*pow(max(stored,1e-6),1/2.4)-.055)*brightest;
    float3 sunNorm=float3(physicalSun.x,max(physicalSun.y,-.1),physicalSun.z);
    float3 moonlit=down ? atmosphere_sky_second_life(dir) : 0;
    float3 secondLife=down ? atmosphere_sky_second_life_lit(dir,sunNorm,stored,1) : atmosphere_sky_second_life(dir);
    bool open=dot(dir,physicalSun.xyz)<.7071 && dot(dir,physicalMoon.xyz)<.985;
    float3 sunSide=down ? sun+glow : sun+moon+glow;
    skySum[lane]=open ? float4(dot(sunSide,luminance),dot(moon,luminance),0,1) : 0;
    secondLifeSum[lane]=open ? secondLife : 0;physicalSum[lane]=open ? sunSide : 0;
    moonlitSum[lane]=open ? moonlit : 0;moonSum[lane]=open ? moon : 0;
    allSum[lane]=dot(down ? moon : sun+moon+glow,luminance);
    GroupMemoryBarrierWithGroupSync();
    for(uint stride=summaryDirections/2;stride>0;stride>>=1) {
        if(lane<stride) {
            skySum[lane]+=skySum[lane+stride];allSum[lane]+=allSum[lane+stride];
            secondLifeSum[lane]+=secondLifeSum[lane+stride];physicalSum[lane]+=physicalSum[lane+stride];
            moonlitSum[lane]+=moonlitSum[lane+stride];moonSum[lane]+=moonSum[lane+stride];
        }
        GroupMemoryBarrierWithGroupSync();
    }
    // Each light's part of the sky to reach. In thick haze Second Life's sky drops ten times and more as the sun sets, and
    // a sky made with the sun just down was made to look at after that drop: the sun's part is held to a few times the
    // moonlit sky, twice it at 2 degrees down and any amount at the horizon. In ordinary skies it is under that anyway.
    float sunPart=1,moonPart=0;
    if(down) {
        float most=(1-.035/min(physicalSun.y,-1e-5))*dot(moonlitSum[0],luminance),lit=dot(secondLifeSum[0],luminance);
        sunPart=dusk*min(1,most/max(lit,1e-30));moonPart=1-dusk;
    }
    float4 away=skySum[0];away.z=dot(secondLifeSum[0]*sunPart+moonlitSum[0]*moonPart,luminance);float mean=allSum[0]/summaryDirections;
    float3 gainSun=summary_gain(physicalSum[0],secondLifeSum[0]*sunPart,physicalLookB.z*lerp(.4,1,smoothstep(-.1,.05,physicalSun.y)));
    float3 gainMoon=down ? summary_gain(moonSum[0],moonlitSum[0]*moonPart,physicalLookB.z) : 0;
    float gain=dot(gainSun,luminance);
    bool absolute=physicalSunSource.w>0;
    if(absolute) {gain=physicalSunSource.w;gainSun=gain;gainMoon=down ? gain : 0;}
    // The ring around the sun, above the horizon: the sky at the sky's gain and the glow, as luminance in
    // units of white, and Second Life's as shown.
    float3 axis=physicalSun.xyz,side=normalize(cross(abs(axis.y)<.99 ? float3(0,1,0) : float3(1,0,0),axis)),other=cross(axis,side);
    float angle=radians(glowInner+(glowOuter-glowInner)*((lane%8)+.5)/8),around=(lane/8)*2*physicalPi/32;
    float3 ringDir=cos(angle)*axis+sin(angle)*(cos(around)*side+sin(around)*other);
    bool onRing=ringDir.y>.01;float ringSky=0,ringGlow=0,ringTarget=0;
    if(onRing) {
        float3 a,m,b;physical_sky_parts(ringDir,a,m,b);
        ringSky=dot(a*gainSun+m*gainMoon,luminance)/white;ringGlow=dot(b,luminance)/white;
        float3 target=down ? atmosphere_sky_second_life(ringDir)*moonPart+atmosphere_sky_second_life_lit(ringDir,sunNorm,stored,1)*sunPart : atmosphere_sky_second_life(ringDir);
        ringTarget=min(1,dot(target,luminance)/white);
    }
    float count=reduce_ring(lane,onRing ? 1 : 0),target=reduce_ring(lane,ringTarget);
    float gainGlow=gain;
    if(!absolute && count>0) {
        float low=0,high=max(gainSun.r,max(gainSun.g,gainSun.b));
        if(reduce_ring(lane,onRing ? min(1,physical_highlight_level(ringSky)) : 0)>=target)high=0;
        for(uint pass=0;pass<bisections && high>0;++pass) {
            float middle=(low+high)/2,shown=reduce_ring(lane,onRing ? min(1,physical_highlight_level(ringSky+middle*ringGlow)) : 0);
            if(shown<target)low=middle; else high=middle;
        }
        gainGlow=(low+high)/2*physicalLookA.w;
    }
    float floorLight=max(summaryFloor*dot(physicalMoonSource.rgb,luminance),1e-30);
    float fallback=(1-smoothstep(.25*floorLight,floorLight,mean))*(down ? 1-dusk : 1);
    // The gradient: rings of 16 directions just above the horizon, overhead, and half way down.
    if(lane<48) {
        // Overhead is the cap within 37 degrees of straight up, which alone would be the glow's peak with the sun there.
        uint band=lane/16;float a=(lane%16)*(band==1 ? 2.39996323 : physicalPi/8),height=band==0 ? .02 : band==1 ? 1-.2*(lane%16+.5)/16 : -.5,level=sqrt(1-height*height);
        float3 d=float3(level*cos(a),height,level*sin(a));
        gradientSum[lane]=lerp(physical_sky_at(d,gainSun,gainMoon,gainGlow,white),atmosphere_sky_second_life(d),fallback)/16;
    }
    GroupMemoryBarrierWithGroupSync();
    if(lane<3) {
        float3 total=0;for(uint k=0;k<16;++k)total+=gradientSum[lane*16+k];
        summaryOut[1+lane]=float4(total,gainSun[lane]/max(gainSun[lane]+gainMoon[lane],1e-30));
    }
    if(lane==0) {
        summaryOut[0]=float4(gain,fallback,gainGlow,0);
        summaryOut[4]=float4(mean,away.w>0 ? away.z/away.w : 0,count,away.w);
        summaryOut[5]=float4(gainSun+gainMoon,0);
        summaryOut[6]=physicalLookA;summaryOut[7]=float4(physicalLookB.xyz,white);
    }
}

// The haze table (physical_sky.hlsli), after the summary, whose gains the haze takes: one texel per direction.
[numthreads(8,8,1)]
void haze(uint3 id : SV_DispatchThreadID)
{
    if(any(id.xy>=uint2(physicalHazeWidth,physicalHazeHeight)))return;
    float azimuth=id.x/float(physicalHazeWidth-1)*2*physicalPi;
    float3 dir=physical_haze_direction(id.xy),level=float3(cos(azimuth),0,sin(azimuth));
    float3 whole=physical_whole_ray(dir);
    float3 taken=max(1-pow(whole,physicalMoonSource.w),1e-4),levelTaken=max(1-pow(physical_whole_ray(level),physicalMoonSource.w),1e-4);
    hazeOut[uint3(id.xy,0)]=float4(physical_sky_surface(dir,dir),max(-log(max(whole.g,1e-6)),1e-4));
    hazeOut[uint3(id.xy,1)]=float4(taken,levelTaken.r);
    hazeOut[uint3(id.xy,2)]=float4(physical_sky_surface(level,dir),levelTaken.g);
    hazeOut[uint3(id.xy,3)]=float4(physical_sky_surface_lit(dir,dir),levelTaken.b);
    hazeOut[uint3(id.xy,4)]=float4(physical_sky_surface_lit(level,dir),1);
}
