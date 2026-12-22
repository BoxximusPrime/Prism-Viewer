// Clouds (doc/environment-settings.md, "Status of the clouds"), from the sky's own cloud values.
// - Flat: Second Life's cloud layer (cloudsF.glsl, cloudsV.glsl) worked out per pixel over the sky, as
//   the old renderer's dome drew it: the same texture coordinates, threshold, self-shadow and colour.
// - Volumetric: a layer of clouds in the world, `cloudLayer` metres above the eye. The sky's cloud texture
//   is laid over the layer at the angular size Second Life's dome gives it overhead, and Second Life's own
//   formula turns it into cover; 3D noise (src/cloud_field.cpp, shape_noise) shapes billows inside that
//   cover. They are lit in Second Life's units as its flat clouds are (sunlight_color through half the air,
//   its glow as the phase, the cloudy ambient, cloud_color), shaded by themselves toward the light, and seen
//   through the same haze, so at the default settings a lit cloud is never brighter than Second Life's lit
//   flat cloud. cloud_march_ps marches one pixel of each `cloudTemporal.x` square of the clouds' target a
//   frame, in turn; cloud_resolve_ps fills the target from that and from the last frame's, carried to where
//   it now lies (the camera's move and the clouds' drift) and held within what this frame found nearby.
// - Under the physical sky (atmosphereGlow.z) the light comes from its tables instead: the sun through the
//   transmittance table from the clouds' height, so clouds keep the sun after the ground has lost it, the
//   ambient light from the summary's gradient, and the physical haze in front.
// Both are laid over the scene by cloud_composite_ps after the water surface, before the blended faces
// in front of the water: scene x transmittance + light, with volumetric fog's mist kept in front.
// Water and shiny surfaces reflect them from small pictures of the whole sky's (cloud_panorama_ps), drawn a tile a frame;
// scene.hlsl's reflect_clouds lays them over the sky they reflect.
#include "scene.hlsl"
cbuffer Clouds : register(b0,space11) {
    row_major float4x4 cloudInverseClip; // clip position (not jittered) to the eye-relative position
    row_major float4x4 cloudPreviousClip; // this frame's eye-relative position to the clip position the same cloud had last frame
    float4 cloudLayer;    // x: the layer's base above the eye (m), y: its top, z: texture repeats per metre, w: metres the layer fades out by
    float4 cloudEye;      // xy: the eye's place in the pattern (repeats), z: noise tiles per repeat, w: noise phase
    float4 cloudDensity1; // xyz: cloud_pos_density1 with the scroll offset; w: cloud_scale
    float4 cloudDensity2; // xyz: cloud_pos_density2; w: cloud_variance
    float4 cloudColor;    // rgb: cloud_color; w: the cover (cloud_shadow)
    float4 cloudMarch;    // x: blend toward the next texture, y: view steps, z: steps toward the light, w: 1 flat, 2 volumetric
    float4 cloudTarget;   // xy: the clouds' target's size; zw: the scene's
    float4 cloudTuning;   // x: density, y: detail, z: sunlight, w: ambient (settings; 1 is the sky's own)
    float4 cloudTuning2;  // x: silver lining, y: self-shadow, z: haze, w: radians a pixel of the clouds' target spans
    float4 cloudTuning3;  // x: highlights, y: moonlight, z: billows
    float4 cloudTemporal; // x: pixels a side of the square one of which is marched a frame, y: which one this frame, z: 1 when last frame's clouds can be carried over
    float4 cloudTurn[3];  // xyz: the noise's three coordinates (tiles) from a place in the pattern (repeats; y up), turned (renderer_clouds.cpp)
};
Texture2D<float4> cloudTexture : register(t0,space11);
Texture2D<float4> cloudNextTexture : register(t1,space11);
Texture3D<float4> cloudNoise : register(t2,space11);
Texture2D<float> cloudDepth : register(t3,space11);
Texture2D<float4> cloudResult : register(t4,space11);     // composite: the clouds; resolve: this frame's marched pixels
Texture2D<float> cloudResultDistance : register(t5,space11); // resolve: their distance
Texture2D<float4> cloudHistory : register(t6,space11);    // resolve: last frame's clouds
Texture2D<float> cloudHistoryDistance : register(t7,space11);
StructuredBuffer<float> cloudExposure : register(t8,space11); // the exposure in force and the tone curve's share
SamplerState cloudWrap : register(s0,space11);
SamplerState cloudClamp : register(s1,space11);
// Extinction per metre where the shape noise is fully dense, at density 1. Not times cloud_pos_density1's z:
// that is Second Life's density as its x10 ramp has it (cloud_alpha), so already in the cover. Taken again, a
// sky with 0.09 (Mindful Cove, 2026-12-02) had a layer eleven times thinner than its flat clouds, none to see.
static const float cloudSigma=.02;
// The scene is drawn to 1024 m (view_distance.h, world_far_clip); the water surface writes this depth where
// it lies beyond that (water.hlsl). Either way, nothing nearer than the clouds.
static const float cloudSkyDepth=.9999998;

float4 cloud_vs(uint id : SV_VertexID) : SV_Position
{
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}
float3 cloud_unproject(float2 uv,float depth)
{
    float4 h=mul(float4(uv*float2(2,-2)+float2(-1,1),depth,1),cloudInverseClip);
    return h.xyz/h.w;
}
float cloud_weather(float2 uv,float lod)
{
    float a=cloudTexture.SampleLevel(cloudWrap,uv,lod).r;
    [branch] if(cloudMarch.x<=0)return a;
    return lerp(a,cloudNextTexture.SampleLevel(cloudWrap,uv,lod).r,cloudMarch.x);
}
bool cloud_physical() {return atmosphereGlow.z!=0;}
// Second Life's glow's shape toward `toward` (cloudsF.glsl's haze_glow before its factor).
float cloud_glow_shape(float3 dir,float3 toward) {return pow(max(1-dot(dir,toward),.001)*atmosphereGlow.x,atmosphereGlow.y);}
// Second Life's glow toward the light, the phase its clouds are lit with: none while only the moon is up.
// `silver` scales the part that rises toward the light.
float cloud_glow(float3 dir,float silver)
{
    float glow=cloud_glow_shape(dir,atmosphere_light_norm())*atmosphereLight.w;
    return atmosphereLight.w<1 ? 0 : glow*silver+.25;
}
// Second Life's cloud opacity, alpha1 of cloudsF.glsl, at its texture coordinate `uv1` (vary_texcoord0)
// with the mip level `lod` for it; `bias` is its threshold after variance, which the self-shadow reuses.
float cloud_alpha(float2 uv1,float lod,out float bias)
{
    float2 uv3=uv1*16;
    float variance=cloudDensity2.w*(1-cloudDensity1.w*.25);
    float2 disturbance=0;float densityVariance=0;
    [branch] if(variance>0) {
        disturbance=float2(cloud_weather(uv1/8,lod-3),cloud_weather((uv3+uv1)/16,lod+.09))*variance;
        float2 more=float2(cloud_weather((uv1+uv3)/4,lod+2.09),cloud_weather((uv3+uv1)/8,lod+1.09))*variance;
        densityVariance=min(1,(disturbance.x*2+disturbance.y*2+more.x+more.y)*4);
    }
    bias=2*(cloudColor.w-.25)*(1-densityVariance*densityVariance);
    float alpha=cloud_weather(uv1+cloudDensity1.xy+disturbance*.2,lod)-.5;
    [branch] if(cloudDensity2.z!=0)alpha+=(cloud_weather(uv3+cloudDensity2.xy,lod+4)-.5)*cloudDensity2.z;
    alpha=min(max(alpha+bias,0)*10*cloudDensity1.z,1);
    alpha=1-alpha*alpha;
    return 1-alpha*alpha;
}
// Where `p` (eye-relative) falls in the cloud texture for the cover: Second Life's dome coordinates centred on
// the eye, as its dome is (cloudsV.glsl, (-1/scale + 0.5, 0.5) overhead), so the patch of a sky's texture over
// the eye is the one its creator saw there. The billows keep the world-fixed place (cloudEye), which the eye
// moving through them shows; the cover's patterns are tens of kilometres across, so walking or flying past them
// moves nothing that shows. Fixed to the grid as well, the cover over a region was a patch the region's place
// happened to pick: Mindful Cove's deck overhead came out clear sky (2026-12-02).
float2 cloud_cover_uv(float3 p) {return float2(.5-1/max(cloudDensity1.w,1e-3),.5)+p.xz*cloudLayer.z;}
// How much light from `toward` the volumetric layer lets through to `p` (eye-relative) below it: the
// layer's cover where the light's ray from there crosses it, as thick as the march counts the light toward
// the sun (a fifth of the view's extinction, times the self-shadow setting). The cover alone, without the
// billows, so the shadow is soft.
float cloud_light_through(float3 p,float3 toward)
{
    float base=cloudLayer.x,top=cloudLayer.y;
    if(cloudMarch.w<2 || p.y>=base || toward.y<=0)return 1;
    float slant=max(toward.y,.05);
    float3 q=p+toward*((lerp(base,top,.3)-p.y)/slant);
    float2 size;cloudTexture.GetDimensions(size.x,size.y);
    float bias,cover=cloud_alpha(cloud_cover_uv(q),log2(3000*cloudLayer.z*max(size.x,size.y)),bias);
    float block=1-exp(-cloudSigma*cloudTuning.x*(top-base)*.5*cover*lerp(.15,1,cover*cover)*.2*cloudTuning2.y);
    // A low light reaches the air under the layer from the side, beneath clouds far off, which one crossing
    // of the layer cannot tell: its shade fades out toward the horizon.
    return 1-block*smoothstep(.05,.3,toward.y);
}
// How much of the sun's (x) and the moon's (y) light reaches the air between the eye and `distance` metres
// toward `view`, the part of it below the layer: samples crowded toward the eye, where the haze is thickest.
// Second Life's sky has one light, the sun or the moon, in both.
float2 cloud_air_lit(float3 view,float distance)
{
    float base=cloudLayer.x;
    if(cloudMarch.w<2 || base<=0)return 1;
    float below=view.y>1e-5 ? min(distance,base/view.y) : distance;
    float3 sun=cloud_physical() ? physicalSun.xyz : normalize(sunDirection.xyz),moon=cloud_physical() ? physicalMoon.xyz : sun;
    float2 lit=0;
    [unroll] for(int i=0;i<4;++i) {
        float f=(i+.5)/4;float3 p=view*below*f*f;
        lit+=float2(cloud_light_through(p,sun),cloud_light_through(p,moon));
    }
    return lit/4;
}
// The physical sky toward `view` with the air in front of the layer shaded by it: the sun's haze glow (the
// halo around it) and the moon's light, as much as `lit` (cloud_air_lit) keeps. Shaded before the highlight
// curve, which whitens the sky near the sun, so the colour holds. `open`: how much of the glow's core, which a cloud
// hides, shows after all (where the layer ends in the distance).
float3 cloud_physical_sky(float3 view,float2 lit,float open)
{
    float3 sun,moon,glow;physical_sky_parts(view,sun,moon,glow);
    return physical_highlight(physical_sky_light(sun,moon*lit.y)+max(glow-physical_glow_core(view)*(1-open),0)*lit.x*physicalSummary[0].z,physical_white());
}
// The sky toward `view`, with the air in front of the layer shaded by it (atmosphere_sky otherwise).
float3 cloud_sky(float3 view,float2 lit,float open=0)
{
    [branch] if(cloud_physical()) {
        float fallback=physicalSummary[0].y;float3 sky=cloud_physical_sky(view,lit,open);
        [branch] if(fallback>0)sky=lerp(sky,atmosphere_sky_second_life(view),fallback);
        return sky;
    }
    return atmosphere_sky(view);
}
// The haze between the eye and a cloud `distance` metres toward `dir`, as Second Life's flat clouds
// see it: `air` how much of the cloud comes through (the square root of the haze's transmittance), and
// `below` the haze colour below the clouds that takes the rest. Both in Second Life's sRGB units. `lit` is
// how much of the light the volumetric layer leaves that air (cloud_air_lit).
void cloud_air(float3 dir,float distance,float lit,out float3 air,out float3 below)
{
    float3 norm=atmosphere_light_norm(),blueDensity=atmosphereBlueDensity.rgb;float hazeDensity=atmosphereBlueHorizon.w;
    float maxY=max(atmosphereBlueDensity.w,1e-3);
    float3 combined=max(abs(blueDensity)+abs(hazeDensity),1e-6);
    float3 blueWeight=blueDensity/combined,hazeWeight=hazeDensity/combined;
    float3 lightAtten=(blueDensity+hazeDensity*.25)*(atmosphereHaze.y*maxY);
    float3 sunlight=atmosphereLight.rgb*exp(-lightAtten/max(1e-6,max(0,dir.y)+norm.y));
    float cover=cloudColor.w,glow=cloud_glow(dir,1);
    float3 ambient=atmosphereAmbient.rgb+(1-atmosphereAmbient.rgb)*cover*.5;
    sunlight*=1-cover;
    below=atmosphereBlueHorizon.rgb*blueWeight*(sunlight+ambient)+atmosphereHaze.x*hazeWeight*(sunlight*glow*lit+ambient);
    air=sqrt(exp(-combined*distance*cloudTuning2.z*atmosphereHaze.y));
}
// The clouds' light, in Second Life's sRGB units. `toward` is where it comes from (for the march toward it),
// `sun` its colour before the phase, `glow` the phase toward `view`, `ambient` the sky's light around them.
// Second Life: the sky's sunlight_color through half the air toward the light, its glow, and the ambient light
// raised by cloud cover (cloudsF.glsl). Its clouds get no moonlight; these get the moon at moon_brightness x 0.7
// (Second Life's sky's moonlight) x the Moonlight setting, an addition of Prism's.
// Physical sky: the sun as a source for the sky through the transmittance table from the clouds' height
// against overhead from the ground, so after the ground's sunset they keep the sun until it sets for them too;
// the ambient light the summary's gradient; the moon as Second Life's sky has it.
void cloud_light(float3 view,float height,out float3 toward,out float3 sun,out float glow,out float3 ambient)
{
    float3 norm=atmosphere_light_norm(),blueDensity=atmosphereBlueDensity.rgb;float hazeDensity=atmosphereBlueHorizon.w;
    float3 lightAtten=(blueDensity+hazeDensity*.25)*(atmosphereHaze.y*max(atmosphereBlueDensity.w,1e-3));
    toward=normalize(sunDirection.xyz);
    sun=atmosphereLight.rgb*exp(-lightAtten/max(1e-6,norm.y*2));
    glow=cloud_glow(view,cloudTuning2.x);
    if(atmosphereLight.w>0 && atmosphereLight.w<1) {
        // The moon's light divided by its largest channel past 1, as surfaces get it (src/sky_lighting.cpp): a dusk
        // sky still has the sunset's sunlight_color, up to three times white, and lit clouds brighter than the sunset did.
        sun/=max(1,max(atmosphereLight.r,max(atmosphereLight.g,atmosphereLight.b)));
        glow=4*atmosphereLight.w*.7*cloudTuning3.y*(min(cloud_glow_shape(view,norm),4)*cloudTuning2.x+.25);
    }
    ambient=atmosphereAmbient.rgb+(1-atmosphereAmbient.rgb)*cloudColor.w*.5;
    [branch] if(cloud_physical()) {
        float r=physicalMoon.w+height,mu=physicalSun.y;
        float3 through=physical_hits_ground(r,mu) ? 0 : physicalTransmittance.SampleLevel(projectorSampler,physical_transmittance_uv(r,mu),0).rgb;
        float3 overhead=physicalTransmittance.SampleLevel(projectorSampler,physical_transmittance_uv(physicalGround+1,1),0).rgb;
        float3 lit=physicalSunSource.rgb*through/max(overhead,1e-6);
        if(dot(lit,1)>1e-5) {
            toward=physicalSun.xyz;sun=to_srgb(lit);
            glow=cloud_glow_shape(view,physicalSun.xyz)*cloudTuning2.x+.25;
        // The moon takes over from the last of the sun as twilight fades (2.4 to 12 degrees down), not in one frame.
        } else glow*=smoothstep(.042,.208,-physicalSun.y);
        // The gradient is fitted to the sky as shown, with the brightness cloud_linear applies: a classic sky's 1.1
        // or a PBR-era one's sky_hdr_scale.
        float3 sky=to_srgb(lerp(physicalSummary[1].rgb,physicalSummary[2].rgb,.5)/(atmosphereFlags.y!=0 ? 1.1 : max(atmosphereFlags.z,1e-3)));
        ambient=sky+(1-sky)*cloudColor.w*.5;
    }
    sun*=cloudTuning.z;ambient*=cloudTuning.w;
}
// Linear colour from Second Life's units: clamped and doubled as cloudsF.glsl does (the clamp moves up
// when the settings ask for more light than the sky gives), then made linear at the sky's brightness, which
// a classic sky raises 1.1 times (softenLightF.glsl, final_scale). With the Highlights setting on the clamp is
// out of the way: channel by channel it turned every cloud within some 15 degrees of the sun the same grey-white,
// with a hard edge where the first channel reached it, and cloud_highlights holds the brightness instead.
float3 cloud_linear(float3 color)
{
    float ceiling=max(cloudTuning3.x>0 ? 8 : 1,max(cloudTuning.z,cloudTuning.w));
    return from_srgb(clamp(color,0,ceiling)*2)*atmosphereFlags.z*(atmosphereFlags.y!=0 ? 1.1 : 1);
}
// The haze in front of a cloud, linear: Second Life's (cloud_air) or the physical sky's (scene.hlsl,
// physical_haze: the air from the eye dims it and the sky toward it takes its share of the whole ray).
// Neither stretches the distance by the sky's distance_multiplier, which is the haze toward surfaces:
// Second Life's clouds never use it, and a stylised sky's large one (20 at the Shadows parcel) buried every
// cloud under the whole sky. The physical haze keeps the default sky's 0.8, so clouds under default skies
// look as they did. `lit`: how much of the sun's and the moon's light the layer leaves that air (cloud_air_lit).
float3 cloud_hazed(float3 sl,float3 view,float distance,float2 lit)
{
    [branch] if(cloud_physical()) {
        float3 through=exp(-physical_haze_depth(view,.8*distance*cloudTuning2.z)),whole=physical_whole_ray(view);
        return cloud_linear(sl)*through+cloud_sky(view,lit)*saturate((1-through)/max(1-whole,1e-4));
    }
    float3 air,below;cloud_air(view,distance,lit.x,air,below);
    return cloud_linear(sl*air+below*(1-air));
}
// The light that shows as white after the exposure in force and the tone curve (physical_sky.hlsl's
// physical_white): 1 under a classic sky, about 1.3 / exposure under a PBR-era one.
float cloud_white() {return lerp(1,1.3,saturate(cloudExposure[1]))/max(cloudExposure[0],1e-3);}
// Bright parts of the clouds shown against the display's white (cloud_white): luminance passes unchanged up to a
// start and above it grows only logarithmically, start + k ln(1 + (L - start) / k), with no break in slope, so
// lit tops keep their shape instead of clipping to a flat white; and as it is compressed the colour goes toward
// white, as the sky's does (physical_highlight), so a cloud in front of the sun is white and not grey; strongly
// coloured light (a sunset's, a red sun's) keeps most of its colour. The Highlights setting moves the start down from
// white (0 leaves them clipped). It was taken against a classic sky's white of 1, which under a PBR-era sky (white
// about 2.2 at its lowest exposure) greyed every lit cloud: Mindful Cove's salmon deck came out the sky's grey.
// Nor does it start below 1.2 times the sky's own mean as shown: automatic exposure under a bright PBR-era sky
// brings the sky itself to .6 of white, where clouds held to .65 all but vanished in it.
float3 cloud_highlights(float3 color)
{
    float amount=cloudTuning3.x;
    [branch] if(amount<=0)return color;
    float start=1-.3*amount;
    if(cloud_physical())start=max(start,min(1.2*physical_highlight_level(physicalSummary[4].y/physical_white()),.8));
    start*=cloud_white();float k=.1*start,l=dot(color,float3(.2126,.7152,.0722));
    if(!(l>start))return color;
    float shown=start+k*log(1+(l-start)/k),compression=shown/l;
    float neutral=min(color.r,min(color.g,color.b))/max(color.r,max(color.g,color.b));
    return lerp(color*compression,shown.xxx,saturate(1.4*(1-sqrt(compression)))*lerp(.2,1,smoothstep(.3,.8,neutral)));
}

// Second Life's flat layer toward `view`: linear colour (not premultiplied) and opacity.
float4 flat_cloud(float3 view)
{
    // The ray meets the dome (radius 15000 m, centred 14400 m below the eye); texture coordinates from
    // where (llvowlsky.cpp, cloudsV.glsl), here with x east and z south.
    float b=14400*view.y,reach=-b+sqrt(b*b+15000*15000-14400*14400);
    float3 hit=view*reach;
    float scale=cloudDensity1.w;
    float2 uv1=float2((hit.x/30000-1)/scale+.5,(hit.z/30000)/scale+.5);
    float3 norm=atmosphere_light_norm();
    float2 uv2=uv1+float2(-norm.z,norm.x)*.0125;
    float2 size;cloudTexture.GetDimensions(size.x,size.y);
    float lod=log2(max(max(length(ddx(uv1)),length(ddy(uv1))),1e-8)*max(size.x,size.y));
    float3 rel=hit+float3(0,50,0);
    float maxY=max(atmosphereBlueDensity.w,1e-3);
    float altitudeBlend=saturate((rel.y+512)/maxY);
    if(rel.y>0)rel*=maxY/rel.y;
    if(rel.y<0) {altitudeBlend=0;rel*=-32000/rel.y;}
    [branch] if(altitudeBlend<=0)return 0;
    float bias;float alpha1=cloud_alpha(uv1,lod,bias)*altitudeBlend;
    [branch] if(alpha1<=0)return 0;
    float3 dir=normalize(rel);
    float3 toward,sun,ambient;float glow;cloud_light(dir,2000,toward,sun,glow,ambient);
    // Second Life's flat clouds get no moonlight.
    if(!cloud_physical() && atmosphereLight.w<1)glow=0;
    float alpha2=cloud_weather(uv2+cloudDensity1.xy,lod)-.5;
    alpha2=min(max(alpha2+bias,0)*2.5*cloudDensity1.z,1);
    alpha2=1-alpha2;alpha2=1-alpha2*alpha2;
    float3 color=(sun*glow*(1-saturate(alpha2*cloudTuning2.y))+ambient)*cloudColor.rgb;
    // The density setting thickens the layer as more of the same cloud would.
    alpha1=1-pow(saturate(1-alpha1),cloudTuning.x);
    return float4(cloud_hazed(color,dir,length(rel),float2(1,1)),saturate(alpha1));
}

// Soft cover, from a gentle x10 ramp (cloud_pos_density1 z well under one), is in Second Life a veil over the
// sky as opaque as the cover, which the billows left nearly empty (Mindful Cove's 0.09 puts most of its sky at
// 0.2 to 0.5: a few puffs instead of its salmon deck). This thin veil of the cover's own, at `h` of the way up
// the layer, takes over where it is denser than they are: through the default layer it lets through about what
// the flat cloud does (half at cover one half, both at the same density setting). The view's march thins it by
// the ray's slant, so it is as opaque at every height in the sky as straight up, as Second Life's veil is: a slab
// of it was near solid low in the sky wherever the cover was partial. The march lights it as the flat cloud.
float cloud_veil(float cover,float h)
{
    float top=lerp(.4,1,cover);
    return .09*cover*smoothstep(0,.12,h)*(1-smoothstep(top*.55,top,h));
}
// Where `p` (eye-relative) falls in the billows' noise, in its tiles.
float3 cloud_noise_uv(float3 p)
{
    float2 world=cloudEye.xy+p.xz*cloudLayer.z+cloudDensity1.xy;
    float3 place=float3(world.x,(p.y-cloudLayer.x)*cloudLayer.z,world.y);
    return float3(dot(cloudTurn[0].xyz,place),dot(cloudTurn[1].xyz,place),dot(cloudTurn[2].xyz,place));
}
// The noise's mip for the footprint: a tile is 64 texels of 1/(tiles x repeats per metre) metres.
float cloud_noise_lod(float footprint) {return max(0,log2(footprint*cloudLayer.z*cloudEye.z*64));}
// The volumetric layer's density `h` of the way up the layer under the `cover` cloud_density reads there, from the
// `noise` read at `q` (cloud_noise_uv) with the mip `noiseLod`. `eroded` wears the edges with the finer noise.
// `veilSlant` scales the veil (cloud_veil): the view ray's slant in the view's march, 1 elsewhere.
float cloud_shape(float4 noise,float3 q,float noiseLod,float h,float cover,bool eroded,float veilSlant)
{
    // Thin cover makes low, flat clouds; full cover tall ones. Rounded at the base and toward the top.
    float top=lerp(.4,1,cover);
    float profile=smoothstep(0,.12,h)*(1-smoothstep(top*.55,top,h));
    float amount=saturate(cover*profile*1.15);
    // Thin cover is thin cloud as well as less of it, as Second Life's opacity follows its cover.
    // Billows: the Worley cells (1 at a cell's point) added to the shape push its surface out into rounded
    // bulges half a billow across and smaller, as much as they pull it in, larger up the cloud.
    float soft=cloudTuning3.z;
    float shape=noise.r+soft*.4*lerp(.5,1,h)*(dot(noise.gba,float3(.6,.3,.1))-.45);
    // The bulges take the shape past 1, which is full density however small the cloud's share is: shards with cut sides
    // at the cover's edge, flat cuts at the layer's base and top. The last eighth of the share fades them out.
    float density=saturate((shape-(1-amount))/max(amount,1e-3))*saturate(amount*8);
    [branch] if(eroded && density>0) {
        float4 fine=cloudNoise.SampleLevel(cloudWrap,q*3.7+.31,noiseLod+1.9);
        float wear=dot(fine.gba,float3(.625,.25,.125));
        float strength=saturate((.35*cloudDensity2.z+.2*cloudDensity2.w)*cloudTuning.y);
        density=saturate(density-(1-wear)*(1-density)*strength*1.5);
    }
    // Cumulus are denser up in their bodies than at their bases.
    density*=lerp(1,lerp(.75,1,saturate(h*3)),saturate(soft));
    return max(density*lerp(.15,1,cover*cover),cloud_veil(cover,h)*veilSlant);
}
// The same at `p` (eye-relative) for a footprint of `footprint` metres, with the noise read there.
float cloud_shape(float3 p,float h,float footprint,float cover,bool eroded,float veilSlant)
{
    [branch] if(h<=0 || h>=1 || cover<=0)return 0;
    float3 q=cloud_noise_uv(p);float noiseLod=cloud_noise_lod(footprint);
    return cloud_shape(cloudNoise.SampleLevel(cloudWrap,q,noiseLod),q,noiseLod,h,cover,eroded,veilSlant);
}
// cloud_shape with the cover read at `p`, moved by `shift` (repeats). The cover is a flat picture: read straight up
// through the layer it stood each of its patches up as a column, and with a cloud_pos_density2 z of 1 (Second Life's
// default; its stock skies have 0.125 or less) the patches are narrower than the layer is tall: cubes and curtains. So the
// billows' noise, which every step of the view needs anyway, moves the place the cover is read at, up to about 0.7 of
// a billow each way. The view's steps (`eroded`) find the shift; the steps from one toward the light keep it.
float cloud_density(float3 p,float h,float footprint,float texels,bool eroded,float veilSlant,inout float2 shift,out float cover)
{
    cover=0;
    if(h<=0 || h>=1)return 0;
    float3 q=0;float noiseLod=0;float4 noise=0;
    [branch] if(eroded) {
        q=cloud_noise_uv(p);noiseLod=cloud_noise_lod(footprint);noise=cloudNoise.SampleLevel(cloudWrap,q,noiseLod);
        shift=(noise.rg-float2(.49,.48))*float2(.18,.1)/cloudEye.z; // from the noise's means, so far off it is none
    }
    // Mip level for the footprint, no finer than about 300 m a texel: the billows are what is finer.
    float lod=log2(max(footprint,300)*cloudLayer.z*texels);
    float bias;cover=cloud_alpha(cloud_cover_uv(p)+shift,lod,bias);
    [branch] if(!eroded)return cloud_shape(p,h,footprint,cover,false,veilSlant);
    [branch] if(cover<=0)return 0;
    return cloud_shape(noise,q,noiseLod,h,cover,true,veilSlant);
}
float cloud_noise(float2 pixel,float phase)
{
    pixel+=5.588238*phase;
    return frac(52.9829189*frac(dot(pixel,float2(.06711056,.00583715))));
}
// Where in its square of the clouds' target this frame's marched pixel lies.
int2 cloud_turn()
{
    static const int2 order[4]={int2(0,0),int2(1,1),int2(1,0),int2(0,1)};
    return cloudTemporal.x>1 ? order[uint(cloudTemporal.y)&3] : int2(0,0);
}

struct CloudMarched {float4 light : SV_Target0;float distance : SV_Target1;};
// The volumetric layer along `ray` as far as `limit` metres: its light, how much of what is behind comes through, and
// about how far off it is. `pixel` is for the noise that starts the steps.
CloudMarched cloud_march(float3 ray,float limit,float2 pixel)
{
    CloudMarched o;o.light=float4(0,0,0,1);
    float far=cloudLayer.w;
    float base=cloudLayer.x,top=cloudLayer.y,t0,t1;
    if(abs(ray.y)<1e-5) {
        o.distance=far;
        if(!(base<0 && top>0))return o;
        t0=0;t1=limit;
    } else {
        float a=base/ray.y,b=top/ray.y;
        t0=max(0,min(a,b));t1=min(max(a,b),limit);
    }
    // Long grazing paths through the layer are cut at 60 km; the haze and the far fade hide the rest.
    t1=min(t1,t0+60000);
    // Where a cloud would be, for carrying this pixel over to the next frame even when it is clear.
    o.distance=t1>t0 ? (t0+t1)/2 : far;
    [branch] if(t1<=t0)return o;
    // Long paths take up to twice the steps, no longer than 200 m where they can.
    uint steps=clamp(uint(ceil((t1-t0)/200)),uint(cloudMarch.y),2*uint(cloudMarch.y)),lightSteps=uint(cloudMarch.z);
    float dt=(t1-t0)/steps,jitter=cloud_noise(pixel,cloudEye.w);
    float2 size;cloudTexture.GetDimensions(size.x,size.y);float texels=max(size.x,size.y);
    float3 toward,sun,ambient;float glow;cloud_light(ray,(base+top)/2,toward,sun,glow,ambient);
    float sigma=cloudSigma*cloudTuning.x,thickness=top-base;
    // The veil's opacity follows the cover at every height in the sky (cloud_veil); no less than a twentieth,
    // so a level ray inside the layer keeps some.
    float slant=max(abs(ray.y),.05);
    float transmittance=1,weighted=0,weight=0;float3 light=0;
    for(uint i=0;i<steps;++i) {
        float t=t0+(i+jitter)*dt;
        float3 p=ray*t;
        float h=(p.y-base)/thickness;
        float2 shift=0;float cover;float density=cloud_density(p,h,t*cloudTuning2.w,texels,true,slant,shift,cover);
        [branch] if(density<=0)continue;
        // The veil's share (cloud_veil): no powder for it and no darker base, which are the billows'.
        float veil=saturate(cloud_veil(cover,h)*slant/density);
        // No wall right in front of the eye when it is inside the layer.
        density*=saturate((t-5)/40);
        float extinction=density*sigma;
        // Toward the light, in steps that grow from a twenty-fifth of the layer.
        float depthToLight=0,s=thickness*.04,along=0,lightCover;
        for(uint j=0;j<lightSteps;++j) {
            float3 q=p+toward*(along+s*.5);
            float hq=(q.y-base)/thickness;
            if(hq>=1)break;
            depthToLight+=cloud_density(q,hq,max(t*cloudTuning2.w,s),texels,false,1,shift,lightCover)*s;
            along+=s;s*=1.6;
        }
        // Light toward the sun is counted at a fifth of the view's extinction: Second Life's clouds shade
        // themselves only lightly (cloudsF.glsl's alpha2), and its skies are tuned to that look. Billows
        // take more, so each bulge shades the next.
        float soft=cloudTuning3.z;
        float tau=depthToLight*sigma*lerp(.2,.5,saturate(soft))*cloudTuning2.y;
        // Light scattered more than once gets further in (two weaker octaves). At the edge of a cloud,
        // where nothing shades it, the whole is the glow alone: Second Life's lit cloud.
        float through=(exp(-tau)+.9*exp(-.12*tau)+.7*exp(-.035*tau))/2.6;
        // Powder: light scattered toward the eye builds up only some way into a cloud, so the thin skin of a
        // bulge seen from the side or away from the sun is darker than its body. Toward the sun it leaves the
        // silver lining alone.
        float powder=1-exp(-density*sigma*thickness*.1);
        float away=saturate(.5-.5*dot(ray,toward));
        through*=lerp(1,powder,saturate(soft)*lerp(.5,.9,away)*(1-veil));
        // The sky's light from above, less where cloud lies just over this point, and less low in the layer.
        // Billows look a short way up through the worn shape as well, so a bulge under another is darker
        // than the one over it: what shapes a cloud seen from its shaded side, toward the sun. Straight up, the
        // cover is this step's.
        float over=cloud_shape(p+float3(0,thickness*.15,0),h+.15,t*cloudTuning2.w,cover,false,1);
        float occluded=over*thickness*.15*lerp(.25,.5,saturate(soft));
        [branch] if(soft>0) {
            float near=cloud_shape(p+float3(0,thickness*.05,0),h+.05,t*cloudTuning2.w,cover,false,1);
            occluded+=near*thickness*.05*.6*soft;
        }
        float open=exp(-occluded*sigma*cloudTuning2.y)*lerp(lerp(lerp(.85,.45,saturate(soft)),1,h),1,veil);
        float3 source=cloudColor.rgb*(sun*glow*through+ambient*open);
        float stepThrough=exp(-extinction*dt),taken=transmittance*(1-stepThrough);
        light+=taken*source;weighted+=taken*t;weight+=taken;
        transmittance*=stepThrough;
        [branch] if(transmittance<.01) {transmittance=0;break;}
    }
    float alpha=1-transmittance;
    [branch] if(alpha<=1e-4)return o;
    float distance=weighted/max(weight,1e-6);
    // The air in front of the cloud is in the layer's shadow wherever the light's rays to it cross a cloud,
    // so it carries no sun or moon glow over a cloud that hides them.
    float2 lit=cloud_air_lit(ray,distance);
    float3 color=cloud_highlights(cloud_hazed(light/alpha,ray,cloud_physical() ? distance : atmosphere_path(ray,distance),lit));
    // Far off, the layer takes the colour of the sky behind it before it ends, so it meets the horizon
    // without an edge. Its shade on that sky's glow goes as well: kept to the end, a low sun's glow came back
    // whole in the strip under the last clouds, a hard white bar.
    float open=smoothstep(far*.2,far*.8,distance);
    color=lerp(color,cloud_sky(ray,lerp(lit,1,open),open),smoothstep(far*.1,far*.6,distance));
    // Thin cover already makes thin cloud (cloud_density); the march's own opacity stands.
    alpha*=1-smoothstep(far*.8,far,distance);
    o.light=float4(color*alpha,1-alpha);o.distance=distance;
    return o;
}
CloudMarched cloud_march_ps(float4 position : SV_Position)
{
    // This frame's pixel of the clouds' target.
    float2 pixel=floor(position.xy)*cloudTemporal.x+cloud_turn()+.5;
    float2 uv=pixel/cloudTarget.xy;
    float3 ray=normalize(cloud_unproject(uv,.5));
    // The farthest opaque surface under this pixel's block of scene pixels: the composite leaves out
    // pixels whose surface is nearer than the layer.
    float2 block=cloudTarget.zw/cloudTarget.xy;
    int2 first=int2(floor(pixel-.5)*block),last=min(int2(cloudTarget.zw)-1,first+int2(block)-1);
    float depth=max(max(cloudDepth.Load(int3(first,0)),cloudDepth.Load(int3(last.x,first.y,0))),
                    max(cloudDepth.Load(int3(first.x,last.y,0)),cloudDepth.Load(int3(last,0))));
    // One marched pixel further round as well: the sky just beside an edge is drawn partly from the pixels behind
    // the edge, which left empty gave every roof and tree against a cloud a rim of clear sky.
    int2 beyond=int2(block*cloudTemporal.x),bound=int2(cloudTarget.zw)-1;
    int2 before=clamp(first-beyond,0,bound),after=clamp(last+beyond,0,bound);
    depth=max(depth,max(max(cloudDepth.Load(int3(before,0)),cloudDepth.Load(int3(after.x,before.y,0))),
                        max(cloudDepth.Load(int3(before.x,after.y,0)),cloudDepth.Load(int3(after,0)))));
    float limit=cloudLayer.w;
    if(depth<cloudSkyDepth)limit=min(limit,length(cloud_unproject(uv,depth)));
    return cloud_march(ray,limit,pixel);
}
// The clouds in reflections: the sky's upper half (cloud_panorama.hlsli), drawn a tile a frame as the clouds stood when
// its first was. Nothing is in front of them here but the haze.
float4 cloud_panorama_ps(float4 position : SV_Position) : SV_Target
{
    float3 ray=panorama_direction(position.xy/cloudTarget.xy);float4 cloud;
    [branch] if(cloudMarch.w<2) {float4 dome=flat_cloud(ray);cloud=float4(dome.rgb*dome.a,1-dome.a);}
    else cloud=cloud_march(ray,cloudLayer.w,position.xy).light;
    return float4(safe_hdr(cloud.rgb),saturate(cloud.a));
}

// Fills the clouds' target: the pixel marched this frame mostly as found, the others from last frame's
// clouds carried to where they now are, each held within the range this frame's marched pixels around it
// span (so nothing stale or smeared survives a change) and drawn a little toward them.
CloudMarched cloud_resolve_ps(float4 position : SV_Position)
{
    int2 pixel=int2(position.xy),square=int(cloudTemporal.x),own=pixel/square;
    bool marched=all(pixel-own*square==cloud_turn());
    float2 uv=position.xy/cloudTarget.xy,size=ceil(cloudTarget.xy/square);
    // This pixel among the marched ones: marched pixel i lies at i x square + turn.
    float2 among=(position.xy-cloud_turn()-.5)/square;
    float4 current=marched ? cloudResult.Load(int3(own,0)) : cloudResult.SampleLevel(cloudClamp,(among+.5)/size,0);
    float distance=cloudResultDistance.Load(int3(clamp(int2(round(among)),0,int2(size)-1),0));
    float4 low=current,high=current;
    [unroll] for(int y=-1;y<=1;++y)[unroll] for(int x=-1;x<=1;++x) {
        float4 c=cloudResult.Load(int3(clamp(own+int2(x,y),0,int2(size)-1),0));
        low=min(low,c);high=max(high,c);
    }
    CloudMarched o;o.light=current;o.distance=distance;
    [branch] if(cloudTemporal.z==0)return o;
    float3 ray=normalize(cloud_unproject(uv,.5));
    float4 clip=mul(float4(ray*distance,1),cloudPreviousClip);
    float2 previous=clip.xy/max(clip.w,1e-4)*float2(.5,-.5)+.5;
    [branch] if(clip.w<=0 || any(previous<0) || any(previous>1))return o;
    float4 history=clamp(cloudHistory.SampleLevel(cloudClamp,previous,0),low,high);
    float carried=cloudHistoryDistance.SampleLevel(cloudClamp,previous,0);
    // A marched pixel takes a quarter of itself (the rest is the noise of earlier frames averaged away); the
    // others mostly keep what they carried until their turn comes.
    float share=marched ? .25 : .06;
    o.light=lerp(history,current,share);o.distance=lerp(carried,distance,share);
    return o;
}

// Lays the frame's clouds over the scene: with blending, scene x alpha + rgb. Volumetric fog's mist lies
// in front of the clouds, as it does in front of the sky (water.hlsl, sky_ps), whose colour already holds it.
float4 cloud_composite_ps(float4 position : SV_Position) : SV_Target
{
    int2 pixel=int2(position.xy);
    float depth=cloudDepth.Load(int3(pixel,0));
    float2 uv=position.xy/cloudTarget.zw;
    float3 ray=normalize(cloud_unproject(uv,.5));
    float distance=2*fogFlags.z;float3 relative=ray*distance;
    if(depth<cloudSkyDepth) {relative=cloud_unproject(uv,depth);distance=length(relative);}
    float4 cloud;
    [branch] if(cloudMarch.w<2) {
        // Second Life's dome lies behind everything. Far water, at cloudSkyDepth or past it, has its own reflection of it.
        if(depth<cloudSkyDepth || (depth<1 && cloudReflection.y>0))discard;
        float4 dome=flat_cloud(ray);
        if(dome.a<=0)discard;
        cloud=float4(dome.rgb*dome.a,1-dome.a);
    } else {
        // A surface nearer than the layer hides it.
        float base=cloudLayer.x,top=cloudLayer.y,entry=0;
        if(base>0)entry=ray.y>0 ? base/ray.y : 1e30;
        else if(top<0)entry=ray.y<0 ? top/ray.y : 1e30;
        if(entry>=cloudLayer.w || (depth<cloudSkyDepth && distance<entry))discard;
        cloud=cloudResult.SampleLevel(cloudClamp,uv,0);
        if(cloud.a>=1)discard;
    }
    float2 volume;float3 mist;
    if(fog_sample(relative,distance,volume,mist))cloud.rgb=cloud.rgb*volume.y+mist*(1-cloud.a);
    return cloud;
}
// How much of the light the layer leaves the eye, for next frame's volumetric fog (fog_volume.hlsl), whose
// mist lies within metres of it.
float cloud_eye_light_ps(float4 position : SV_Position) : SV_Target {return cloud_light_through(0,normalize(sunDirection.xyz));}
