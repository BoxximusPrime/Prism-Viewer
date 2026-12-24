#include "shadows.hlsli"
#include "projector_shadows.hlsli"
#include "avatar_skinning.hlsli"
struct AvatarPalette { row_major float4x4 matrix; };
StructuredBuffer<AvatarPalette> avatarPalettes : register(t0,space5);
ByteAddressBuffer avatarWeights : register(t1,space5);
struct MorphParameters {uint4 offsets;float4 weights[9];};
StructuredBuffer<MorphParameters> avatarMorphs : register(t2,space5);
// Openness measured against each avatar's whole outfit, a byte per vertex (Renderer::skin_open_slots_).
ByteAddressBuffer avatarOpenness : register(t3,space5);
#ifdef PRISM_TAA
struct MotionObject { row_major float4x4 previousClip; uint4 skin; }; // previous palette, morph, valid
StructuredBuffer<MotionObject> motionObjects : register(t0,space9);
StructuredBuffer<AvatarPalette> previousPalettes : register(t1,space9);
StructuredBuffer<MorphParameters> previousMorphs : register(t2,space9);
cbuffer TemporalView : register(b0,space9) { float2 clipJitter, inverseViewport; };
#endif
void morph_vertex(inout float3 position,inout float3 normal,inout float2 uv,ByteAddressBuffer data,uint vertex,uint parameters,
                  StructuredBuffer<MorphParameters> morphs)
{
    if(parameters==0)return;
    MorphParameters morph=morphs[parameters];
    uint3 range=data.Load3(morph.offsets.x+vertex*12);
    if(range.y==0)return;
    float3 changedNormal=normal*asfloat(range.z);
    for(uint i=0;i<range.y;++i) {
        uint offset=morph.offsets.y+(range.x+i)*36;
        uint index=data.Load(offset+32);
        float weight=morph.weights[index/4][index%4];
        position+=asfloat(data.Load3(offset))*weight;
        changedNormal+=asfloat(data.Load3(offset+12))*weight;
        uv+=asfloat(data.Load2(offset+24))*weight;
    }
    float lengthSquared=dot(changedNormal,changedNormal);
    normal=lengthSquared>1e-12 ? changedNormal*rsqrt(lengthSquared) : normal;
}

// `stretch` is how long the skin leaves a unit of length along the normal (skin_thickness below).
AvatarDeformed skin_vertex(float3 position,float3 normal,ByteAddressBuffer weights,uint vertex,uint base,
                           StructuredBuffer<AvatarPalette> palettes,out float stretch)
{
    AvatarInfluence influence;
    influence.packedJoints=weights.Load2(vertex*24);
    influence.weights=asfloat(weights.Load4(vertex*24+8));
    uint4 joints=avatar_joints(influence);
    row_major float4x4 blended=(float4x4)0;
    uint dominant=0;
    [unroll] for(uint i=0;i<4;++i) {
        if(influence.weights[i]>influence.weights[dominant]) dominant=i;
        blended+=palettes[base+joints[i]].matrix*influence.weights[i];
    }
    stretch=length(mul(normal,(float3x3)blended));
    return deform_avatar(position,normal,blended,palettes[base+joints[dominant]].matrix);
}
// How much of its own mesh lies behind a skinned vertex, in mesh units, and how open the space is
// that the light through it comes from, 0 to 1 (src/skin_thickness.h, skin_depth). The values
// follow the weights and morphs in the same buffer as two halves per vertex, and its last word
// says where they start: zero when the mesh has none, and then nothing shines through it.
// `openWord`, when not zero, is where this instance's openness measured against its whole outfit
// starts in avatarOpenness, in words; it replaces the mesh's own (src/avatar_outfit_depth.h).
float2 skin_thickness(ByteAddressBuffer weights,uint vertex,uint openWord)
{
    uint size;weights.GetDimensions(size);
    uint offset=weights.Load(size-4);
    if(!offset)return float2(0,1);
    uint packed=weights.Load(offset+vertex*4);
    float2 depth=float2(f16tof32(packed),f16tof32(packed>>16));
    if(openWord!=0)depth.y=float((avatarOpenness.Load((openWord+vertex/4)*4)>>((vertex&3)*8))&255)/255;
    return depth;
}

struct MaterialValues
{
    float4 scaleOffset, rotationFlags;
    row_major float4x4 worldMatrix;
    float4 cameraPosition, baseColor, emissiveStrength, pbrFactors, legacyFactors, legacySpecular, objectScale, normalFrame;
    float4 uvRows[12];
    uint4 materialFlags; // model, effective alpha mode, terrain set, map/feature bits
    // Texture animation (animate_uv): start, length, rate, start time; mode, size x, size y, the clock.
    float4 textureAnimation;
    uint4 textureAnimationMode;
    // The base map's arrival for the rez effect (rez_arrival), filled in for the direct renderer only.
    float4 rezArrival;
};
#ifdef PRISM_INDIRECT
SamplerState materialSampler : register(s0,space2);
#else
SamplerState materialSampler : register(s0);
#endif
#include "terrain_pbr.hlsli"
#ifdef PRISM_INDIRECT
#include "indirect_abi.hlsli"
StructuredBuffer<DrawRecord> drawRecords : register(t0,space2);
StructuredBuffer<ObjectValues> objectRecords : register(t1,space2);
StructuredBuffer<MaterialValues> materialRecords : register(t2,space2);
// Each texture's arrival for the rez effect by texture slot (Renderer::texture_arrival, rez_arrival).
StructuredBuffer<float2> textureArrivals : register(t3,space2);
cbuffer IndirectFrame : register(b0,space2) {
    float4 frameCamera, frameRightTan, frameUpTan, frameForwardFar;
    uint4 frameLimits;
    row_major float4x4 frameViewProjection;
    float4 frameClock; // x: the texture animation clock
};
ByteAddressBuffer vertexRecords[] : register(t0,space3);
Texture2D<float4> materialTextures[] : register(t0,space4);
MaterialValues load_material(uint record)
{
    DrawRecord draw=drawRecords[record];
    MaterialValues result=materialRecords[draw.info.y];
    result.textureAnimationMode.w=asuint(frameClock.x);
    ObjectValues object=objectRecords[draw.info.x];
    result.worldMatrix=object.world;
#ifdef PRISM_SHADOW
    result.cameraPosition=shadowOrigin;
#else
    result.cameraPosition=frameCamera;
#endif
    result.objectScale=object.objectScale;
    return result;
}
#else
cbuffer Object : register(b0)
{
    row_major float4x4 worldViewProjection;
    float3 normalRow0; uint skinPalette;
    float3 normalRow1; uint skinEnabled;
    float3 normalRow2; uint morphParameters;
    float4 tint;
};
cbuffer Material : register(b1) { MaterialValues material; };
#endif
#define scaleOffset material.scaleOffset
#define rotationFlags material.rotationFlags
#define worldMatrix material.worldMatrix
#define cameraPosition material.cameraPosition
#define baseColor material.baseColor
#define emissiveStrength material.emissiveStrength
#define pbrFactors material.pbrFactors
#define legacyFactors material.legacyFactors
#define legacySpecular material.legacySpecular
#define objectScale material.objectScale
#define normalFrame material.normalFrame
#define uvRows material.uvRows
#define materialFlags material.materialFlags
#define textureAnimation material.textureAnimation
#define textureAnimationMode material.textureAnimationMode
struct LocalLight {
    float4 positionRadius, colorFalloff, originNear, rightAspect, upTangent, forwardFar, projector;
};
struct ReflectionProbe {float4 positionRadius,axisX,axisY,axisZ,params;};
cbuffer Lighting : register(b0,space1)
{
    uint4 lightFlags; // enabled, selected count
    float4 sunDirection, sunColor, skyHorizon, skyZenith, skyGround;
    LocalLight localLights[128];
    ReflectionProbe reflectionProbes[16];
    float4 lightGridOrigin; // xyz world origin, w inverse cell size (zero disables culling)
    float4 waterClip; // height, main transparency side to keep (0: both), side whose fragments oit_store marks as far (0: none)
    row_major float4x4 ambientOcclusionClip; // eye-relative position plus ambientOcclusionEye.xyz to the clip space of the ambient occlusion
    float4 ambientOcclusionEye; // xyz this frame's eye from the eye of that frame, w its strength, zero when there is none to read
    float4 contactShadow; // x: 1 when that frame's contact shadows of the sun can be read through the same transform
    float4 skinScatter; // xyz: how far red, green and blue light travels inside skin, in metres; w: 1 when skin is shaded as skin
    float4 skinAmount; // x: strength of the diffusion pass, y: of light shining through, z: metres from the eye where both have faded out, w: 1 while skinChange holds this frame's diffusion
    // A Second Life sky's own values (atmosphere_* below); all zero for the plain gradient sky.
    float4 atmosphereFlags;       // x: on, y: classic sky, z: sky_hdr_scale, w: probe ambiance
    float4 atmosphereLight;       // rgb: the light's colour as stored, w: glow factor
    float4 atmosphereSunlit;      // rgb: the light as surfaces get it, before conversion to linear; w: 1 when it is the sun
    float4 atmosphereBlueDensity; // rgb: blue_density, w: max_y
    float4 atmosphereBlueHorizon; // rgb: blue_horizon, w: haze_density
    float4 atmosphereHaze;        // haze_horizon, density_multiplier, distance_multiplier, cloud_shadow
    float4 atmosphereGlow;        // glow size, glow focus, physical sky, comparison bits (debug.haze_table 1, debug.reject_early 2, debug.sun_skip 4)
    float4 atmosphereAmbient;     // rgb: ambient as stored
    // Volumetric fog (fog_volume.hlsl): the eye-relative clip transform the volume was built with; x: 1
    // when it is on, y: how much of the haze's sunlight shadows take away, z: metres it reaches, w: slices.
    row_major float4x4 fogClip;
    float4 fogFlags;
    // The physical sky, when atmosphereGlow.z is set (physical_sky.hlsli).
    // physicalMoonSource.w: how many times the haze toward surfaces is thickened (physical_haze).
    float4 physicalSun,physicalMoon,physicalSunSource,physicalMoonSource;
    float4 physicalRayleigh; // rgb: the tables' Rayleigh extinction per metre at sea level; w: the haze's
    // The water (water_* below): x its height, y the caustics' strength, z clarity's inverse, w 1 when there is
    // water; waterCaustic x the caustics' tiles per metre, y the god rays' strength, z the draw distance, w
    // underwater clarity's inverse: with the eye under the water, its absorption is taken that many times.
    float4 waterLight,waterCaustic;
    // Light found on screen in the previous frame (screen_space.hlsl), read as the ambient occlusion is:
    // eye-relative position plus screenEye.xyz to that frame's clip space; screenEye.w the bounced light's
    // strength, zero when there is none to read; screenReflect x the reflections' strength, zero when there
    // are none, y the roughness they have faded out by, z levels of blur per unit of roughness.
    row_major float4x4 screenClip;
    float4 screenEye,screenReflect;
    float4 debugView; // x: 1 when blended faces are drawn red (Build > Show Transparent), y: seconds, wrapping hourly, z: 1 when skin is tinted (show_skin), w: hair (show_skin)
    // The rez effect (rez_surface): x the style (0 off, 1 prism, 2 crystallize, 3 refine, 4 gem), y seconds an arrival
    // takes, z how bright its light is, w its clock (world_clock::raw(), which a world freeze does not hold).
    float4 rezEffect;
    // The water's own colour (rgb; w 1 when it is set) and its absorption per metre at clarity 1 (src/water_settings.h,
    // WaterLook): a region's own water moves them from Prism's. With w zero (older code), Prism's own (water_* below).
    float4 waterTint,waterAbsorb;
    // A region's sky as the probes' irradiance pass sees it (no ambient light, its blues grey), around the horizon,
    // overhead and below it (src/scene_lighting.h, irradiance_sky): diffuse_sky under a PBR-era sky.
    float4 irradianceSky[3];
    // Hair (hair_light; src/hair_settings.h): hairShading x 1 when hair is shaded as hair, y metres from the eye where it
    // has faded out, z the highlights' strength, w their spread; hairLight x the light through it, y metres light goes
    // into it, z how much each strand's highlight follows the texture, w how much of the hair's hue the highlight off its
    // surface takes. Zero (off) from older code. hairMore x the strands' highlights of their surroundings, y how far hair
    // is rounded about the head, z how deep a colour light takes through it, w how much of a light's diffuse light on
    // hair is dual scattering.
    float4 hairShading,hairLight,hairMore;
    // Styled hair (src/hair_settings.h, `styled`; hair_streaks, hair_light): hairStyle x 1 when on, y how far each
    // strand shifts the highlights, z strands across the base map; hairRim x the rim's strength, y the power its falloff
    // away from the light takes, z the power of the hair's colour it takes, w the surroundings' light through hair
    // (hair_through) less 1, so that older code gives it at 1. Zero (off) from older code.
    float4 hairStyle,hairRim;
    // The clouds in reflections (reflect_clouds; Renderer::prepare_cloud_panorama): x how much of them shiny surfaces show,
    // y the water (0 none, otherwise cloudRise below), z how far the older picture of them has faded into the newer. cloudDrift: how far the clouds have moved
    // since each was drawn (xy the older's, zw the newer's), over their height. Zero (none) from older code, and while
    // there are none to show.
    float4 cloudReflection,cloudDrift;
};
StructuredBuffer<uint4> lightGrid : register(t36,space1);
uint4 local_light_mask(float3 world,bool derivatives=false) {
    float3 cell=floor((world-lightGridOrigin.xyz)*lightGridOrigin.w);
    uint4 mask=0;
    if(lightGridOrigin.w>0 && all(cell>=0) && all(cell<32))
        mask=lightGrid[uint(cell.x)+32*(uint(cell.y)+32*uint(cell.z))];
    else {
        [unroll] for(uint word=0;word<4;++word) {
            uint count=min(32,lightFlags.y-min(lightFlags.y,word*32));
            mask[word]=count==32 ? 0xffffffffu : (1u<<count)-1;
        }
    }
    // Keep implicit derivatives in the legacy lookup valid across cell edges.
    if(derivatives)mask|=QuadReadAcrossX(mask)|QuadReadAcrossY(mask)|QuadReadAcrossDiagonal(mask);
    return mask;
}
uint next_local_light(inout uint4 mask) {
    [unroll] for(uint word=0;word<4;++word) if(mask[word]) {
        uint bit=firstbitlow(mask[word]);mask[word]&=mask[word]-1;
        return word*32+bit;
    }
    return 128;
}
#ifndef PRISM_INDIRECT
Texture2D<float4> baseMap : register(t0);
Texture2D<float4> normalMap : register(t1);
Texture2D<float4> ormMap : register(t2);
Texture2D<float4> emissiveMap : register(t3);
Texture2D<float4> occlusionMap : register(t4);
Texture2D<float4> specularMap : register(t5);
#endif
Texture2D<float4> projectorMaps[32] : register(t0,space1);
Texture2D<float2> brdfLut : register(t32,space1);
Texture2D<float> legacyLut : register(t35,space1);
SamplerState projectorSampler : register(s0,space1);
SamplerState legacySampler : register(s1,space1);
// Ambient occlusion from the previous frame's opaque depth (ambient_occlusion.hlsl): how much of
// the ambient light reaches each surface, and the view depth it was found at. A surface looks
// itself up where it was in that frame and takes, of the four texels around that point, those at
// its own depth, so occlusion does not spread across the edges of objects.
Texture2D<float2> ambientOcclusion : register(t37,space1);
// Contact shadows from the same frame (contact_shadows.hlsl): how much of the sun's light arrives.
Texture2D<float2> contactShadows : register(t38,space1);
// The same pass's contact shadows of the projectors that cast shadows: per pixel, four bits for each of
// that frame's shadows, two shadows to a channel, the share of that projector's light that arrives in
// fifteenths. projectorShadowFlags.w says which of them each of this frame's shadows had.
Texture2D<float4> projectorContacts : register(t49,space1);
// The fog volume (fog_volume.hlsl): the share of the haze's sunlight that falls in shadow and how much
// of what lies behind the extra mist comes through; and the light that mist sends toward the eye.
Texture3D<float2> fogShadow : register(t39,space1);
Texture3D<float3> fogLight : register(t40,space1);
// The physical sky's tables (physical_sky.hlsl): the sky-view slices, and the gain, fallback and gradient.
Texture2DArray<float4> physicalSkyView : register(t41,space1);
StructuredBuffer<float4> physicalSummary : register(t42,space1);
Texture2D<float4> physicalTransmittance : register(t43,space1);
// The haze table (physical_sky.hlsli): what the haze toward surfaces takes from those tables, by direction.
Texture2DArray<float4> physicalHaze : register(t50,space1);
// The clouds over the eye in every direction (clouds.hlsl, cloud_panorama_ps), for reflections: their light, and in alpha
// how much of the sky behind them comes through. The last two pictures, the older first.
Texture2D<float4> cloudPanorama : register(t51,space1);
Texture2D<float4> cloudPanoramaNext : register(t52,space1);
// Where the waves gather the sun's light under the water (WaterRenderer::caustics), and a sampler that tiles it.
Texture2D<float4> waterCaustics : register(t44,space1);
SamplerState causticSampler : register(s2,space1);
#define ATMOSPHERE_TABLES
#define ATMOSPHERE_TRANSMITTANCE
#define PHYSICAL_SAMPLER projectorSampler
// Where the surface at `relative` to the eye was in the frame the ambient occlusion and contact shadows
// were found in: the corner the four texels around it share, in a target `size` across, their bilinear
// weights in a gather's order, and its view depth there. False when it was off that frame's screen.
bool previous_place(float3 relative,float2 size,out float2 corner,out float4 weights,out float depth)
{
    float4 clip=mul(float4(relative+ambientOcclusionEye.xyz,1),ambientOcclusionClip);
    float2 uv=clip.xy/max(clip.w,1e-4)*float2(.5,-.5)+.5;
    corner=0;weights=0;depth=clip.w;
    if(clip.w<=0 || any(uv<0) || any(uv>1))return false;
    float2 texel=uv*size-.5,fraction=frac(texel);
    corner=(floor(texel)+1)/size;
    weights=float4((1-fraction.x)*fraction.y,fraction.x*fraction.y,fraction.x*(1-fraction.y),(1-fraction.x)*(1-fraction.y));
    return true;
}
// `unmatched` is the answer for a surface that has no texel of its own; negative takes the texels there are.
float previous_visibility(Texture2D<float2> source,float3 relative,float unmatched)
{
    float2 size,corner;float4 weights;float place;
    source.GetDimensions(size.x,size.y);
    if(!previous_place(relative,size,corner,weights,place))return 1;
    float4 visibility=source.GatherRed(projectorSampler,corner),depth=source.GatherGreen(projectorSampler,corner);
    float4 matching=weights*saturate(1-abs(depth-place)/(.04*place+.04));
    float total=dot(matching,1);
    // A surface that was hidden or somewhere else in that frame has no texel of its own.
    return total>.01 ? dot(visibility,matching)/total : unmatched<0 ? dot(visibility,weights) : unmatched;
}
float ambient_visibility(float3 relative)
{
    if(ambientOcclusionEye.w==0)return 1;
    // Up to full strength a share of the darkening; past it the result is raised to the strength, which
    // deepens it further without going below zero.
    float visibility=previous_visibility(ambientOcclusion,relative,-1),strength=ambientOcclusionEye.w;
    return strength<=1 ? lerp(1,visibility,strength) : pow(saturate(visibility),strength);
}
float contact_visibility(float3 relative)
{
    return contactShadow.x==0 ? 1 : previous_visibility(contactShadows,relative,1);
}
// How much of light `index`'s direct light that frame's contact shadows let through at `relative` to the
// eye, for a projector that cast a shadow in that frame too. Its four bits are taken from the texels at
// the surface's own depth, which the sun's contact shadows hold.
float projector_contact(uint index,float3 relative)
{
    uint slot=projectorShadowLights[index>>2][index&3];
    if(slot==0)return 1;
    uint source=(projectorShadowFlags.w>>(4*(slot-1)))&15;
    if(source==0)return 1;
    float2 size,corner;float4 weights;float place;
    contactShadows.GetDimensions(size.x,size.y);
    if(!previous_place(relative,size,corner,weights,place))return 1;
    float4 depth=contactShadows.GatherGreen(projectorSampler,corner),visibility=1;
    int2 first=int2(corner*size+.5)-1,last=int2(size)-1;
    uint channel=(source-1)>>1,shift=4*((source-1)&1);
    // In a gather's order: below left, below right, above right, above left.
    [unroll] for(uint i=0;i<4;++i) {
        int2 at=clamp(first+int2(i==1 || i==2 ? 1 : 0,i<2 ? 1 : 0),0,last);
        visibility[i]=((uint(projectorContacts.Load(int3(at,0))[channel]*255+.5)>>shift)&15)/15.;
    }
    float4 matching=weights*saturate(1-abs(depth-place)/(.04*place+.04));
    float total=dot(matching,1);
    return total>.01 ? lerp(1,dot(visibility,matching)/total,projectorShadows[slot-1].depth.w) : 1;
}
// Light found on screen in the previous frame (screen_space.hlsl), at half the scene's size: the view
// depth it was found from, the light bounced off nearby surfaces, and what each pixel's mirror image
// shows (colour times how surely it was found, and how surely; smaller levels are wider blurs).
Texture2D<float> screenDepth : register(t45,space1);
Texture2D<float4> screenBounce : register(t46,space1);
Texture2D<float4> screenReflection : register(t47,space1);
// Where a surface was in those textures; false when it was hidden, off screen or somewhere else then.
// Of the four texels around that point it is the point between those at the surface's own depth,
// weighted as they match, so a filtered read there takes next to nothing from across an edge.
bool screen_place(float3 relative,out float2 uv)
{
    uv=0;
    float4 clip=mul(float4(relative+screenEye.xyz,1),screenClip);
    float2 at=clip.xy/max(clip.w,1e-4)*float2(.5,-.5)+.5;
    if(clip.w<=0 || any(at<0) || any(at>1))return false;
    float2 size;screenDepth.GetDimensions(size.x,size.y);
    // Each texel holds the top left of its four scene pixels.
    float2 texel=at*size-.25,fraction=frac(texel),corner=(floor(texel)+1)/size;
    float4 depth=screenDepth.GatherRed(projectorSampler,corner);
    float4 weights=float4((1-fraction.x)*fraction.y,fraction.x*fraction.y,fraction.x*(1-fraction.y),(1-fraction.x)*(1-fraction.y));
    float4 matching=weights*saturate(1-abs(depth-clip.w)/(.04*clip.w+.04));
    float total=dot(matching,1);
    if(total<.01)return false;
    matching/=total;
    uv=(floor(texel)+.5+float2(matching.y+matching.z,matching.x+matching.y))/size;
    return true;
}
// What a surface of this roughness reflects of the screen, and the share of its reflection that is:
// the rest is left to the probes and the sky.
float4 screen_reflection(float2 uv,float roughness)
{
    // They are kept without temporal antialiasing's shift of that frame (screen_space.hlsl, STEADY): w holds it, as two halves.
    uint shift=asuint(screenReflect.w);
    float4 found=screenReflection.SampleLevel(projectorSampler,uv-f16tof32(uint2(shift&0xffff,shift>>16)),roughness*screenReflect.z);
    float fade=saturate((screenReflect.y-roughness)/(.3*screenReflect.y));
    return float4(found.rgb/max(found.a,1e-3),saturate(found.a)*fade*screenReflect.x);
}
// The bounced light found on screen for this surface (shade), and whether it read any.
static float3 screenFound=0;
static bool screenBounced=false;
// The normal shade lit the surface with (smooth across the face, bent by its normal map), which the main view's
// opaque faces write beside their colour for the screen-space reflections (screen_space.hlsl, PREPARE). Packed as an
// octahedral pair of 15 bits each, with bit 30 saying a face wrote it: the target is cleared to 0 every frame.
static float3 shadedNormal=0;
uint packed_normal() {
    float3 n=shadedNormal;float sum=abs(n.x)+abs(n.y)+abs(n.z);
    if(sum<1e-6)return 0;
    n/=sum;
    float2 p=n.z>=0 ? n.xy : float2((1-abs(n.y))*(n.x>=0 ? 1 : -1),(1-abs(n.x))*(n.y>=0 ? 1 : -1));
    uint2 q=uint2(round(saturate(p*.5+.5)*32767));
    return q.x|(q.y<<15)|(1u<<30);
}
// Light bouncing between nearby surfaces fills in bright ones, so occlusion counts for less on them
// (Jimenez et al. 2016).
float3 ambient_occlusion(float visibility,float3 albedo)
{
    if(visibility>=1)return 1;
    float3 a=2.0404*albedo-.3324,b=-4.7951*albedo+.6417,c=2.7552*albedo+.6903;
    return max(visibility,((visibility*a+b)*visibility+c)*visibility);
}
// Reflections are occluded less than diffuse light, and less still on smooth surfaces seen face on (Lagarde).
float specular_occlusion(float nv,float visibility,float roughness)
{
    if(visibility>=1)return 1;
    return saturate(pow(nv+visibility,exp2(-16*roughness-1))-1+visibility);
}

#ifdef PRISM_INDIRECT
struct VertexIn { uint draw_record : DRAWRECORD; uint vertex_id : SV_VertexID; };
#else
struct VertexIn { float3 position : POSITION; float3 normal : NORMAL; float2 uv : TEXCOORD0; uint vertex_id : SV_VertexID; };
#endif
// `world` is the surface position relative to cameraPosition, the eye of the view being drawn.
// World coordinates far from the origin are too coarse in single precision to interpolate;
// pixel shaders add cameraPosition back only where a world-anchored value is needed.
struct VertexOut {
    float4 position : SV_Position; float3 normal : NORMAL; float2 uv : TEXCOORD0; float3 world : TEXCOORD1;
    nointerpolation uint draw_record : TEXCOORD2;
#ifdef PRISM_TAA
    float4 previous : TEXCOORD3;
#endif
    float thickness : TEXCOORD4; // metres of skin behind the surface (skin_thickness); zero when not known
    float open : TEXCOORD5;      // how open the space behind it is, 0 to 1 (skin_thickness)
};

#ifdef PRISM_TAA
float4 previous_clip(MotionObject motion,float3 position,float3 normal,float2 uv,ByteAddressBuffer weights,uint vertex,bool skinned)
{
    if(!motion.skin.z)return 0;
    if(skinned) {
        morph_vertex(position,normal,uv,weights,vertex,motion.skin.y,previousMorphs);
        float stretch;
        position=skin_vertex(position,normal,weights,vertex,motion.skin.x,previousPalettes,stretch).position;
    }
    return mul(float4(position,1),motion.previousClip);
}
#endif

VertexOut vs_main(VertexIn input)
{
    VertexOut output=(VertexOut)0;
#ifdef PRISM_INDIRECT
    DrawRecord draw=drawRecords[input.draw_record];
    ObjectValues object=objectRecords[draw.info.x];
    MaterialValues material=load_material(input.draw_record);
    row_major float3x3 normalMatrix=float3x3(object.normalRows[0].xyz,object.normalRows[1].xyz,object.normalRows[2].xyz);
    uint offset=input.vertex_id*32;
    float3 position=asfloat(vertexRecords[NonUniformResourceIndex(draw.info.z)].Load3(offset));
    float3 normal=asfloat(vertexRecords[NonUniformResourceIndex(draw.info.z)].Load3(offset+12));
    float2 uv=asfloat(vertexRecords[NonUniformResourceIndex(draw.info.z)].Load2(offset+24));
#ifdef PRISM_TAA
    output.previous=previous_clip(motionObjects[object.visibility.w],position,normal,uv,
                                  vertexRecords[NonUniformResourceIndex(draw.info.w)],input.vertex_id,draw.info.w!=0);
#endif
    float thickness=0,open=1;
    if(draw.info.w!=0) {
        morph_vertex(position,normal,uv,vertexRecords[NonUniformResourceIndex(draw.info.w)],input.vertex_id,object.skin.y,avatarMorphs);
        float stretch;
        AvatarDeformed deformed=skin_vertex(position,normal,vertexRecords[NonUniformResourceIndex(draw.info.w)],input.vertex_id,object.skin.x,avatarPalettes,stretch);
        position=deformed.position; normal=deformed.normal;
#ifndef PRISM_SHADOW
        const float2 depth=skin_thickness(vertexRecords[NonUniformResourceIndex(draw.info.w)],input.vertex_id,object.skin.z);
        thickness=depth.x*stretch;open=depth.y;
#endif
    }
    output.draw_record=input.draw_record;
#else
    float3 position=input.position,normal=input.normal; float2 uv=input.uv;
    row_major float3x3 normalMatrix=float3x3(normalRow0,normalRow1,normalRow2);
#ifdef PRISM_TAA
    output.previous=previous_clip(motionObjects[asuint(cameraPosition.w)],position,normal,uv,avatarWeights,input.vertex_id,skinEnabled!=0);
#endif
    float thickness=0,open=1;
    if(skinEnabled!=0) {
        morph_vertex(position,normal,uv,avatarWeights,input.vertex_id,morphParameters,avatarMorphs);
        float stretch;
        AvatarDeformed deformed=skin_vertex(position,normal,avatarWeights,input.vertex_id,skinPalette,avatarPalettes,stretch);
        position=deformed.position; normal=deformed.normal;
#ifndef PRISM_SHADOW
        const float2 depth=skin_thickness(avatarWeights,input.vertex_id,skinEnabled>>1);
        thickness=depth.x*stretch;open=depth.y;
#endif
    }
    output.draw_record=0;
#endif
    // Subtract the eye from the object's placement before anything else, so the large world
    // coordinates cancel exactly and every later sum is between small numbers.
    float3 relative=mul(position,(float3x3)worldMatrix)+(worldMatrix[3].xyz-cameraPosition.xyz);
#ifdef PRISM_INDIRECT
#ifdef PRISM_SHADOW
    output.position=mul(float4(relative,1),shadowViewProjection);
#else
    output.position=mul(float4(relative,1),frameViewProjection);
#endif
#else
    output.position = mul(float4(position, 1), worldViewProjection);
#endif
#ifdef PRISM_TAA
    output.position.xy+=clipJitter*output.position.w;
#endif
#ifdef PRISM_SHADOW_OPAQUE
    return output;
#endif
    output.world = relative;
    output.normal = normalize(mul(normal, normalMatrix));
    output.uv = uv;
    output.thickness = thickness;
    output.open = open;
    if ((materialFlags.w & 256u) != 0) {
        // Prim geometry is stored in Prism axes; projection uses the original
        // object-local SL normal and scaled position before rotation/translation.
        float3 n=float3(normal.x,-normal.z,normal.y);
        float3 p=float3(position.x,-position.z,position.y)*objectScale.xyz;
        float3 b=abs(n.x)>=.5 ? float3(0,n.x<0 ? -1 : 1,0) : float3(n.y>0 ? -1 : 1,0,0);
        output.uv=float2(.5+2*dot(b,p),.5-2*dot(cross(b,n),p));
    }
    return output;
}

// llSetTextureAnim, as LLViewerTextureAnim::animateTextures. The frame number comes from the time since
// the animation was set; then, by mode, it replaces the face's rotation (ROTATE), its repeats (SCALE),
// or picks a cell of the size_x by size_y grid (offset and repeats). The face's own transform
// (scaleOffset, rotationFlags) is replaced in those parts only. Returned is the SL UV that the face's
// unanimated mapping turns into the animated one, so every map of the face moves together.
float2 animate_uv(float2 uv,MaterialValues material)
{
    uint mode=textureAnimationMode.x;
    if((mode&1u)==0)return uv;
    const bool loop=(mode&2u)!=0,reverse=(mode&4u)!=0,pingPong=(mode&8u)!=0,smooth=(mode&16u)!=0;
    float sizeX=float(textureAnimationMode.y),sizeY=float(textureAnimationMode.z);
    float frames=textureAnimation.y!=0 ? textureAnimation.y : max(1.,sizeX*sizeY);
    float full=frames;
    if(pingPong)full=smooth ? 2*frames : max(1.,loop ? 2*frames-2 : 2*frames-1);
    float counter=max(0.,asfloat(textureAnimationMode.w)-textureAnimation.w)*textureAnimation.z;
    counter=loop ? fmod(counter,full) : min(full-1,counter);
    if(!smooth)counter=min(full-1,floor(counter+.01));
    if(pingPong && counter>=frames)counter=smooth ? frames-(counter-frames) : (frames-1.99)-(counter-frames);
    if(reverse)counter=smooth ? frames-counter : (frames-.99)-counter;
    counter+=textureAnimation.x;
    if(!smooth)counter=floor(counter+.5);
    float2 scale=scaleOffset.xy,offset=scaleOffset.zw;float c=rotationFlags.x,s=rotationFlags.y;
    float2 animatedScale=scale,animatedOffset=offset;float animatedC=c,animatedS=s;
    if((mode&32u)!=0)sincos(counter,animatedS,animatedC);
    else if((mode&64u)!=0)animatedScale=counter.xx;
    else if(sizeX>0 && sizeY>0) {
        animatedScale=1/float2(sizeX,sizeY);
        float column=fmod(counter,sizeX),row=trunc(counter/sizeX);
        animatedOffset=float2(-.5+.5*animatedScale.x+column*animatedScale.x,.5-.5*animatedScale.y-row*animatedScale.y);
    } else animatedOffset=float2(counter,0); // No grid: only the offset moves; the face keeps its repeats.
    if(any(abs(scale)<1e-6))return uv;
    // The animated transform, then the inverse of the face's own: T(p)=R(p-.5)*scale+offset+.5.
    float2 p=uv-.5;
    float2 animated=float2(p.x*animatedC+p.y*animatedS,-p.x*animatedS+p.y*animatedC)*animatedScale+animatedOffset;
    float2 q=(animated-offset)/scale;
    return float2(q.x*c-q.y*s,q.x*s+q.y*c)+.5;
}
float2 map_uv(float2 uv,uint index,MaterialValues material)
{
    uv=animate_uv(uv,material);
    return float2(dot(uvRows[index*2].xyz,float3(uv,1)),dot(uvRows[index*2+1].xyz,float3(uv,1)));
}
float3 from_srgb(float3 x)
{
    return lerp(x/12.92,pow((x+.055)/1.055,2.4),step(.04045,x));
}
float3 safe_normalize(float3 value,float3 fallback)
{
    float magnitude=dot(value,value);
    return magnitude>1e-12 ? value*rsqrt(magnitude) : fallback;
}
float3 safe_hdr(float3 color)
{
    // RGBA16F has a finite maximum of 65504. Keep convex alpha blending
    // representable even for valid very bright emissive materials.
    color=float3(isnan(color.x) ? 0 : color.x,isnan(color.y) ? 0 : color.y,isnan(color.z) ? 0 : color.z);
    return clamp(color,0,60000);
}
// A Second Life sky's own values (doc/environment-settings.md, section 16). Every
// atmosphere value is zero for the plain gradient sky, which keeps renderer fixtures as they were.
bool atmosphere_on() {return atmosphereFlags.x!=0;}
// A pre-PBR sky: Second Life mixes its sun and ambient light in sRGB ("classic mode").
bool classic_sky() {return atmosphereFlags.x!=0 && atmosphereFlags.y!=0;}
float3 to_srgb(float3 x)
{
    x=max(x,0);
    return lerp(x*12.92,1.055*pow(x,1/2.4)-.055,step(.0031308,x));
}
// Between the light a surface gets with its sky light occluded as ambient occlusion's fit has it
// (`fitted`) and with only the sky it sees (`open`): the fit's lift for bright surfaces stands for light
// bounced off the occluders, so where the light found on screen (`bounce`, added beside this) brings
// as much, the lift goes. The screen holds the occluders' faces turned to the camera and sends nothing
// from the rest, which the fit still estimates. Never darker than without the light found on screen.
float3 lift_left(float3 open,float3 fitted)
{
    if(!screenBounced)return fitted;
    float expected=dot(fitted-open,float3(.2126,.7152,.0722)),found=dot(screenFound,float3(.2126,.7152,.0722));
    return open+(fitted-open)*saturate(1-found/max(expected,1e-6));
}
// The share of the sky's light `sky` that reaches a surface seeing `visibility` of it.
float3 occluded_sky(float3 sky,float visibility,float3 albedo)
{
    return lift_left(sky*visibility,sky*ambient_occlusion(visibility,albedo));
}
// A classic sky's ambient light `sky` mixed with the sun's share `sun` in sRGB, as Second Life mixes them
// (softenLightF.glsl), in linear light. The lift is traded after the mix, where the bounced light is added.
float3 classic_mix(float3 sky,float visibility,float3 albedo,float3 sun)
{
    return lift_left(from_srgb(sky*visibility*.9+sun),from_srgb(sky*ambient_occlusion(visibility,albedo)*.9+sun));
}
#include "atmosphere.hlsli"
// The fog volume where `relative` lies, `distance` from the eye: x the share of the haze's sunlight up
// to there (or to the volume's reach) that falls in shadow, y how much of what lies behind the extra
// mist comes through; `mist` the light that mist sends toward the eye. False when the fog is off.
bool fog_sample(float3 relative,float distance,out float2 volume,out float3 mist)
{
    volume=float2(0,1);mist=0;
#ifdef PRISM_PICTURE
    return false;
#endif
    if(fogFlags.x!=1)return false; // off, or holding the water's light (water_fog)
    float4 clip=mul(float4(relative,1),fogClip);
    if(clip.w<=1e-4)return false;
    float3 at=float3(saturate(clip.xy/clip.w*float2(.5,-.5)+.5),fog_slice_coordinate(distance,fogFlags.z,fogFlags.w));
    volume=fogShadow.SampleLevel(projectorSampler,at,0);mist=fogLight.SampleLevel(projectorSampler,at,0);
    return true;
}
// The share of the shadowed haze's once-scattered light that the fog's shadows take away: the Shadowing
// setting's share of the sun's, and all of the moon's, whose halo, half kept, showed on a wall in front of it.
float fog_shadowing() {return atmosphereSunlit.w!=0 ? fogFlags.y : 1;}
// How much of a surface's own light the last haze worked out let through to the eye: the air's, or the water's and
// what the water above took from the light on its way down (surface_haze). Skin diffusion moves light by this much.
// Blended faces leave no light to spread, and working it out for them made the transparent pass 8% slower.
static float3 hazeThrough=1;
#ifdef PRISM_OIT
#define HAZE_THROUGH(value)
#else
#define HAZE_THROUGH(value) hazeThrough=value
#endif
// Section 16.2: the haze between the eye and a surface `relative` to the eye
// (atmosphericsFuncs.glsl and atmosphericsF.glsl). The light is the one surfaces get. With volumetric
// fog on, the share of the haze's sunlight that falls in shadow is taken away, and the extra mist, if
// any, lies over the result.
float3 second_life_haze(float3 color,float3 relative,float distance,float3 dir)
{
    float3 haze=1-exp(-atmosphere_extinction()*atmosphere_path(dir,distance));
    float3 sun,ambient;atmosphere_haze_sources(dir,sun,ambient);
    float2 volume;float3 mist;
    if(fog_sample(relative,distance,volume,mist)) {
        // Past the volume's reach nothing more is in shadow, so the shadowed share shrinks as the haze grows.
        float shadowed=volume.x;
        if(distance>fogFlags.z) {
            float sigma=atmosphere_extinction().g;
            shadowed*=(1-exp(-sigma*atmosphere_path(dir,fogFlags.z)))/max(1-exp(-sigma*atmosphere_path(dir,distance)),1e-7);
        }
        sun*=1-fog_shadowing()*saturate(shadowed);
    }
    float3 additive=min((sun+ambient)*haze,10);
    // Second Life dims by the red channel's transmittance only.
    HAZE_THROUGH((1-haze.r)*volume.y);
    return (color*(1-haze.r)+from_srgb(additive*2)*atmosphereFlags.z)*volume.y+mist;
}
// The haze's light from the sky read toward `table` (the glow toward `dir`), at the share of that sky's whole
// ray, thickened alike, that the haze up to the surface makes up; `shadowed`, the share of the light that the
// body casting the shadows (the sun, or the moon after it sets) scattered once that the fog volume finds in shadow.
float3 physical_haze_sky(float3 table,float3 dir,float3 whole,float3 through,float shadowed)
{
    float3 sky=physical_sky_surface(table,dir);
    if(shadowed>0)sky=max(sky-physical_sky_surface_lit(table,dir)*shadowed,0);
    return sky*saturate((1-through)/max(1-pow(whole,physicalMoonSource.w),1e-4));
}
// The light the physical sky's haze adds over a surface `distance` toward `dir` (physical_haze, below, says what
// it is), worked out at the pixel from the sky tables. The haze table holds the same for every direction; this
// is kept to compare the two (agent switch debug.haze_table, atmosphereGlow.w).
float3 physical_haze_light_untabled(float3 dir,float distance,float3 through,float shadowed)
{
    float3 whole=physical_whole_ray(dir);
    // The level sky's share: all of it to 15 degrees up (sine .2588), none from 45 (.7071), less with the reach.
    float levelShare=0;
    [branch] if(dir.y>0 && dir.y<.7071) {
        float reach=saturate(physical_haze_depth(dir,distance).g/max(-log(max(whole.g,1e-6)),1e-4));
        levelShare=(1-smoothstep(.2588,.7071,dir.y))*(1-reach);
    }
    float3 haze=0;
    [branch] if(levelShare<.999)haze=physical_haze_sky(dir,dir,whole,through,shadowed)*(1-levelShare);
    [branch] if(levelShare>1e-3) {
        float3 level=float3(normalize(dir.xz),0).xzy;
        haze+=physical_haze_sky(level,dir,physical_whole_ray(level),through,shadowed)*levelShare;
    }
    return haze;
}
// The same from the haze table (physical_sky.hlsli), which holds for the direction both skies, the part of each
// that shadows take away, and what the whole rays take out: two to five reads of it, where the sky tables were
// read up to 32 times a pixel, with the angles that find the place in them.
float3 physical_haze_light(float3 dir,float distance,float3 through,float shadowed)
{
    float2 uv=physical_haze_uv(dir);
    float4 sky=physicalHaze.SampleLevel(projectorSampler,float3(uv,0),0),depth=physicalHaze.SampleLevel(projectorSampler,float3(uv,1),0);
    // The level sky's share, as above.
    float levelShare=0;
    [branch] if(dir.y>0 && dir.y<.7071)levelShare=(1-smoothstep(.2588,.7071,dir.y))*(1-saturate(physical_haze_depth(dir,distance).g/sky.a));
    float4 lit=0;
    [branch] if(shadowed>0 || levelShare>1e-3)lit=physicalHaze.SampleLevel(projectorSampler,float3(uv,3),0);
    float3 taken=1-through,haze=0;
    if(levelShare<.999)haze=max(sky.rgb-lit.rgb*shadowed,0)*saturate(taken/depth.rgb)*(1-levelShare);
    [branch] if(levelShare>1e-3) {
        float4 level=physicalHaze.SampleLevel(projectorSampler,float3(uv,2),0);
        [branch] if(shadowed>0)level.rgb=max(level.rgb-physicalHaze.SampleLevel(projectorSampler,float3(uv,4),0).rgb*shadowed,0);
        haze+=level.rgb*saturate(taken/float3(depth.a,level.a,lit.a))*levelShare;
    }
    return haze;
}
// The physical sky's haze (physical_sky.hlsli): the air between the eye and the surface, distance_multiplier times
// over (not the air over that many times the distance, which looking down is far below the ground, where it grows
// without end: a multiplier of 20 hid a whole island from 100 m up), thickened to the region's own fog (physicalMoonSource.w), dims
// the surface, and adds the sky in proportion to how much of the sky's whole ray, thickened alike, it makes
// up. Low above the eye's level the sky it adds is the one level with the eye in that compass direction, with the
// glow's and the moon's lobes still toward `dir` (physical_sky_parts_from): the air near the eye is lit alike
// whichever way the eye looks, while the sky's rise and fall just above the horizon comes from air kilometres
// off, and laid over hills in thick fog it drew a band along the horizon. Fogged hills above the eye so end at
// the level sky's colour, against a sky that keeps its band. The level sky gives way to the sky toward `dir`
// from 15 to 45 degrees up (overhead, where every compass direction meets) and as the surface's own air, at its
// real distance, makes up more of the whole ray toward `dir`, which within the draw distance is a few hundredths.
// Below the eye's level it is the sky toward `dir`, as the table holds it (the horizon's, below the horizon).
// With volumetric fog on, the share in shadow loses the light it scattered once from the body casting the
// shadows: at night the moon, whose glow otherwise lay over a wall in front of it, the air between lying in the
// wall's shadow. Light scattered more than once stays.
float3 physical_haze(float3 color,float3 relative,float distance,float3 dir)
{
    float3 through=exp(-physical_haze_depth(dir,distance)*(atmosphereHaze.z*physicalMoonSource.w));
    float2 volume;float3 mist;float shadowed=0;
    if(fog_sample(relative,distance,volume,mist)) {
        // Past the volume's reach nothing more is in shadow, so the shadowed share shrinks as the haze grows.
        shadowed=volume.x;
        if(distance>fogFlags.z) {
            float sigma=physical_local_extinction().g*atmosphereHaze.z*physicalMoonSource.w;
            shadowed*=(1-exp(-sigma*fogFlags.z))/max(1-exp(-sigma*distance),1e-7);
        }
        shadowed=fog_shadowing()*saturate(shadowed);
    }
    float3 haze;
    [branch] if((uint(atmosphereGlow.w)&1u)!=0)haze=physical_haze_light_untabled(dir,distance,through,shadowed);
    else haze=physical_haze_light(dir,distance,through,shadowed);
    HAZE_THROUGH(through*volume.y);
    return (color*through+haze)*volume.y+mist;
}
float3 atmosphere_haze(float3 color,float3 relative)
{
    if(!atmosphere_on())return color;
    float distance=length(relative);
    if(!(distance>0))return color;
    float3 dir=relative/distance;
    [branch] if(atmosphereGlow.z!=0) {
        // Where the physical sky falls back to Second Life's (physical_sky.hlsl, summary), so does its haze.
        float fallback=physicalSummary[0].y;float3 hazed=physical_haze(color,relative,distance,dir);
        [branch] if(fallback>0) {
            float3 through=hazeThrough;hazed=lerp(hazed,second_life_haze(color,relative,distance,dir),fallback);
            HAZE_THROUGH(lerp(through,hazeThrough,fallback));
        }
        return hazed;
    }
    return second_life_haze(color,relative,distance,dir);
}
// Second Life's ambient light ("amblit"), before conversion to linear: the stored ambient,
// raised by cloud cover, a little weaker where the surface faces the light or away from it.
float3 atmosphere_amblit(float3 n)
{
    float3 ambient=atmosphereAmbient.rgb+(1-atmosphereAmbient.rgb)*atmosphereHaze.w*.5;
    float facing=min(abs(dot(n,sunDirection.xyz)),1)*.5;
    return pow(max(ambient,0),.9)*.57*(1-facing*facing);
}
float3 sky_gradient(float3 direction)
{
    return direction.y>=0 ? lerp(skyHorizon.rgb,skyZenith.rgb,saturate(direction.y)) :
                            lerp(skyHorizon.rgb,skyGround.rgb,saturate(-direction.y));
}
float3 sky_radiance(float3 direction)
{
    return atmosphere_on() ? atmosphere_sky(direction) : sky_gradient(direction);
}
// The three-band convolution of a piecewise-linear gradient through the horizon, overhead and below it: the
// light from around a direction `y` up.
float3 gradient_light(float3 horizon,float3 zenith,float3 ground,float y)
{
    y=clamp(y,-1,1);
    return max(0,horizon+(zenith-ground)*(y/3)+(zenith+ground-2*horizon)*((27+15*y*y)/128));
}
// The sky as shown, blurred around `direction`: what a rough surface reflects, and the plain gradient sky's light.
float3 blurred_sky(float3 direction)
{
    // The physical sky's gradient comes from its summary pass (physical_sky.hlsl).
    bool physical=atmosphere_on() && atmosphereGlow.z!=0;
    return gradient_light(physical ? physicalSummary[1].rgb : skyHorizon.rgb,physical ? physicalSummary[2].rgb : skyZenith.rgb,
                          physical ? physicalSummary[3].rgb : skyGround.rgb,direction.y);
}
float3 diffuse_sky(float3 direction)
{
    if(!atmosphere_on())return blurred_sky(direction);
    if(classic_sky())return from_srgb(atmosphere_amblit(direction)*.9);
    // Non-classic: Second Life's probes' irradiance times the probe ambiance, mixed with the grey ambient below an
    // ambiance of one. Where no probe capture reaches, the sky as their irradiance pass sees it stands in for the
    // capture: no ambient light, its blues grey, Second Life's own sky under the physical one too, as
    // probe_filter.hlsl draws it. The sky as shown, ambient light and all, stood in before, and the captures went
    // unused: 13 to 17 times Second Life's ambient light under Mindful Cove's sky (ambiance 4.71, 2026-12-02).
    float grey=dot(from_srgb(atmosphere_amblit(direction)),float3(.2126,.7152,.0722));
    float3 irradiance=gradient_light(irradianceSky[0].rgb,irradianceSky[1].rgb,irradianceSky[2].rgb,direction.y);
    return lerp(grey.xxx,irradiance*atmosphereFlags.w,min(atmosphereFlags.w,1));
}
float3 filtered_sky(float3 reflection,float roughness)
{
    // Rough, the sky as shown blurred, as Second Life's radiance captures hold it; under a classic sky its ambient light.
    return lerp(sky_radiance(reflection),classic_sky() ? diffuse_sky(reflection) : blurred_sky(reflection),roughness*roughness);
}
#include "cloud_panorama.hlsli"
// The clouds over `reflected`, what is reflected from `direction`: `share` is how much of it is the open sky, times the
// setting. The panorama ends at the horizon, where the clouds have become the sky; a rough surface's cone reaches past
// it, so there they fade over as much of it.
// `cloudRise` is for the water: its mirror image of the eye lies as far under the surface as the eye is over it, so what it
// mirrors is that much farther off, and smaller, than from the eye, where the panorama is drawn. It is the layer's height
// over the panorama's eye by that over the mirrored one: a look up meets the layer where one so much flatter does from there.
static float cloudRise=1;
float3 reflect_clouds(float3 reflected,float3 direction,float roughness,float share)
{
    float cone=roughness*roughness,edge=max(cone,.004);
    share*=smoothstep(-edge,edge,direction.y);
    [branch] if(share<=0)return reflected;
    // Mips as wide as the cone; the last is eight texels a side (cloud_panorama.hlsl). What is there now was, when a
    // picture was drawn, as far away on the clouds' layer as they have moved since.
    direction.y=max(direction.y,0)*cloudRise;float lod=log2(max(cone*panoramaSize*sqrt(cloudRise),1));
    float4 clouds=lerp(cloudPanorama.SampleLevel(projectorSampler,panorama_place(direction+float3(cloudDrift.x,0,cloudDrift.y)*direction.y),lod),
                       cloudPanoramaNext.SampleLevel(projectorSampler,panorama_place(direction+float3(cloudDrift.z,0,cloudDrift.w)*direction.y),lod),cloudReflection.z);
    return reflected*(1-share*(1-clouds.a))+clouds.rgb*share;
}
#include "reflection_probes.hlsli"
// What a surface reflects from `reflection`: the probes, the sky where they do not reach (worked out only there), and as
// much of the clouds as `clouds` over the sky in both. A probe holds the sky without them, and how much of it: captures
// are kept for minutes, and clouds in them stood still and then jumped.
float3 surroundings(float3 position,float3 n,float3 reflection,float roughness,inout float3 ambient,float clouds)
{
    float3 reflected;float skyShare,open;
    probe_lighting(position,n,reflection,roughness,ambient,reflected,skyShare,open);
    [branch] if(skyShare>0)reflected+=filtered_sky(reflection,roughness)*skyShare;
    // Under a classic sky a rough surface's own share is its ambient light, which holds the clouds' (filtered_sky).
    [branch] if(clouds>0)reflected=reflect_clouds(reflected,reflection,roughness,(open+skyShare*(classic_sky() ? 1-roughness*roughness : 1))*clouds);
    return reflected;
}
// `diffuseLight` is the light's diffuse share before the surface's own diffuse colour, .96*(1-metallic)*albedo.
// The direct-light BRDF terms before the cosine, `nl` (pbrPunctual's diffPunc+specPunc).
float3 pbr_terms(float3 n,float3 v,float3 l,float3 albedo,float metallic,float roughness,out float nl,out float3 diffuseLight)
{
    roughness=max(roughness,8.0/255.0);
    nl=clamp(dot(n,l),.001,1);float nv=clamp(abs(dot(n,v)),.001,1);
    float3 h=safe_normalize(l+v,n);
    float nh=saturate(dot(n,h)),vh=saturate(dot(v,h));
    float a=roughness*roughness,a2=a*a;
    float denominator=(nh*a2-nh)*nh+1;
    float distribution=a2/(3.14159265*denominator*denominator);
    float geometry=(2*nl/(nl+sqrt(a2+(1-a2)*nl*nl)))*(2*nv/(nv+sqrt(a2+(1-a2)*nv*nv)));
    float3 f0=lerp(.04.xxx,albedo,metallic);
    float f90=saturate(25*max(f0.x,max(f0.y,f0.z)));
    float3 fresnel=f0+(f90-f0)*pow(1-vh,5);
    float3 spec=distribution*geometry*fresnel/(4*nl*nv);
    float3 diffuse=(1-fresnel)*.96*(1-metallic)*albedo/3.14159265;
    diffuseLight=(1-fresnel)*(nl/3.14159265);
    return diffuse+spec;
}
float3 pbr_direct(float3 n,float3 v,float3 l,float3 albedo,float metallic,float roughness,out float3 diffuseLight)
{
    float nl;float3 terms=pbr_terms(n,v,l,albedo,metallic,roughness,nl,diffuseLight);
    return clamp(terms*nl,0,10);
}
float3 pbr_direct(float3 n,float3 v,float3 l,float3 albedo,float metallic,float roughness)
{
    float3 diffuseLight;
    return pbr_direct(n,v,l,albedo,metallic,roughness,diffuseLight);
}
// Skin. Light that enters skin travels a few millimetres inside it before leaving, red furthest.
// The light behind a thin part is the sun's, tested against the shadow maps at the far side, and
// ambient and local light scaled by how open the far side is: behind a lip is the inside of the
// mouth, where little arrives.
// Two things follow, and both are only shaded on faces the scene marked as skin:
// - Light spreads sideways under the surface. The main view's opaque faces write the light that
//   reached them, before their own colour, to a second target, and skin_diffusion.hlsl spreads it
//   between neighbouring skin pixels (SkinSurface below).
// - Light that reaches the far side of something thin comes out of the near side. `thickness` is
//   how much skin lies behind the surface, and skin_transmittance the share that survives it.
// Both use the profile of Burley's normalized diffusion with one distance per colour channel.
struct SkinSurface {
    float3 irradiance; // diffuse light that reached the surface, before its own colour
    float amount;      // how much of the diffusion applies here, 0 to 1; zero where the surface is not skin
    float3 albedo;     // the diffuse colour that light is multiplied by
};
float3 skin_transmittance(float thickness)
{
    float3 depth=thickness/max(skinScatter.xyz,1e-6);
    return .25*(exp(-depth)+3*exp(-depth/3));
}
// The share of a light that falls on the far side of a surface facing `n`: it need not be squarely behind.
float skin_back(float3 n,float3 l) {return saturate(.3-.7*dot(n,l));}
float3 legacy_highlight(float3 n,float3 v,float3 l,float3 specular,float gloss)
{
    if(gloss<=0 || dot(n,l)<=0)return 0;
    float3 h=safe_normalize(l+v,n);
    float nh=clamp(dot(n,h),1e-6,1),nl=clamp(dot(n,l),1e-6,1);
    float nv=clamp(dot(n,v),1e-6,1),vh=clamp(dot(v,h),1e-6,1);
    float fresnel=.5+.4*pow(1-vh,5);
    float geometry=max(0,min(2*nh*nv/vh,2*nh*nl/vh));
    float distribution=legacyLut.Sample(legacySampler,float2(nh,gloss));
    return specular*(min(6*nl,1)*fresnel*distribution*geometry/(nh*nl));
}
// Light `index` (Lighting::localLights) at `position`. `shadow` is how much of a projector's direct
// light its shadow lets through; ambiance is never shadowed. With `pbr` the shadow is already in
// `radiance` (whose ambiance share follows) and `shadow` is 1; otherwise the caller applies it to
// the direct terms only. `contact` adds the projector's contact shadows, which the main view's opaque
// faces can find.
// local_light_direct also gives `direct`, the direct light before any shadow, and keeps `shadow` with `pbr`.
bool local_light_direct(uint index,float3 position,float3 fallback,out float3 direction,out float3 radiance,out float ambiance,out float shadow,bool pbr,bool contact,out float3 direct)
{
    LocalLight item=localLights[index]; shadow=1; direct=0;
    float3 delta=item.positionRadius.xyz-position;
    float distance=length(delta),range=item.positionRadius.w;
    direction=safe_normalize(delta,fallback); radiance=0; ambiance=0;
    if (!(range>0) || distance>=range) return false;
    float relative=distance/range;
    // The wire falloff is scaled by one half for deferred lights. This
    // simplified form has the same bounded radial curve as the viewer.
    float attenuation=2*pow((1-relative)/(1+.5*item.colorFalloff.w),2);
    radiance=item.colorFalloff.rgb*attenuation; direct=radiance;
    if (item.projector.z>0) {
        float3 fromOrigin=position-item.originNear.xyz;
        float depth=dot(fromOrigin,item.forwardFar.xyz);
        if (depth<item.originNear.w || depth>item.forwardFar.w) return false;
        float2 projected=float2(dot(fromOrigin,item.rightAspect.xyz)/(depth*item.upTangent.w*item.rightAspect.w),
                                dot(fromOrigin,item.upTangent.xyz)/(depth*item.upTangent.w));
        if (any(abs(projected)>1)) return false;
        float2 uv=float2(.5+.5*projected.x,.5-.5*projected.y);
        float focusDistance=dot(position-item.positionRadius.xyz,item.forwardFar.xyz);
        float lod=saturate((focusDistance-item.projector.x)/(item.forwardFar.w-item.originNear.w))*item.projector.w;
        uint map=(uint)item.projector.z-1;
        float4 image=projectorMaps[NonUniformResourceIndex(map)].SampleLevel(projectorSampler,uv,lod);
        float edge=item.projector.w>0 ? .25*saturate(2*lod/item.projector.w) : 0;
        if(edge>0)image*=saturate(min(min(uv.x,1-uv.x),min(uv.y,1-uv.y))/edge);
        radiance*=image.rgb*image.a; direct=radiance;
        direction=safe_normalize(item.originNear.xyz-position,fallback);
        ambiance=max(0,item.projector.y);
        shadow=projector_shadow(index,position,fallback,direction);
        [branch] if(contact && shadow>0)shadow*=projector_contact(index,position-projectorShadowOrigin.xyz);
        if(pbr)radiance*=shadow;
        if(pbr && ambiance>0) {
            float nl=clamp(dot(fallback,direction),1e-6,1);
            float4 ambient_image=projectorMaps[NonUniformResourceIndex(map)].SampleLevel(projectorSampler,uv,item.projector.w);
            ambient_image*=saturate(1-4*dot(uv-.5,uv-.5));
            float amount=min((2+.5*nl+.5*nl*nl)*ambiance*attenuation,1);
            radiance+=item.colorFalloff.rgb*ambient_image.rgb*ambient_image.a*amount;
        }
    }
    return true;
}
bool local_light(uint index,float3 position,float3 fallback,out float3 direction,out float3 radiance,out float ambiance,out float shadow,bool pbr=false,bool contact=false)
{
    float3 direct;bool lit=local_light_direct(index,position,fallback,direction,radiance,ambiance,shadow,pbr,contact,direct);
    if(pbr)shadow=1;
    return lit;
}
float3 mapped_normal(float3 n,float3 position,float2 uv,float2 source_uv,float3 sample_normal,bool pbr,MaterialValues material)
{
    // Decoded image rows run downward. Tangent-space +Y follows SL's
    // upward texture axis. For PBR, reconstruct the original frame before
    // applying rotation and scale signs: repeat magnitudes only tile the map.
    float2 basis=pbr ? source_uv : float2(uv.x,-uv.y);
    float2 dx=ddx(basis),dy=ddy(basis);
    float3 px=ddx(position),py=ddy(position);
    float determinant=dx.x*dy.y-dx.y*dy.x;
    float derivative_scale=dot(dx,dx)*dot(dy,dy);
    if (!(derivative_scale>0) || determinant*determinant<=1e-10*derivative_scale) return n;
    float3 tangent=(px*dy.y-py*dx.y)/determinant;
    float3 bitangent=(py*dx.x-px*dy.x)/determinant;
    tangent-=n*dot(n,tangent);
    if (!(dot(tangent,tangent)>0) || !(dot(bitangent,bitangent)>0)) return n;
    tangent=normalize(tangent);
    float sign=dot(cross(n,tangent),bitangent)<0 ? -1 : 1;
    bitangent=normalize(cross(n,tangent))*sign;
    if (pbr) {
        if (normalFrame.z==0 || normalFrame.w==0) return n;
        tangent=normalize(normalFrame.x*normalFrame.z*tangent-normalFrame.y*normalFrame.w*bitangent);
        sign*=normalFrame.z*normalFrame.w;
        bitangent=normalize(cross(n,tangent))*sign;
    }
    return normalize(sample_normal.x*tangent+sample_normal.y*bitangent+sample_normal.z*n);
}

// Variable-rate shading of the opaque faces (opaque_rate.hlsl): a coarse pixel's derivatives span two pixels, which
// picks a mip level a step blurrier. Under temporal antialiasing the jitter brings that detail back over frames, so
// the temporal opaque shaders sample a step sharper there (materialBias, set from coarse_bias at their start).
static float materialBias=0;
float coarse_bias(float4 position) {return -.5*log2(clamp(abs(ddx(position.x))*abs(ddy(position.y)),1,4));}
#ifdef PRISM_INDIRECT
#define SAMPLE_BASE(uv) materialTextures[NonUniformResourceIndex(draw.maps0.x)].SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_BASE_BIAS(uv,bias) materialTextures[NonUniformResourceIndex(draw.maps0.x)].SampleBias(materialSampler,uv,bias+materialBias)
#define SAMPLE_NORMAL(uv) materialTextures[NonUniformResourceIndex(draw.maps0.y)].SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_ORM(uv) materialTextures[NonUniformResourceIndex(draw.maps0.z)].SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_EMISSIVE(uv) materialTextures[NonUniformResourceIndex(draw.maps0.w)].SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_OCCLUSION(uv) materialTextures[NonUniformResourceIndex(draw.maps1.x)].SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_SPECULAR(uv) materialTextures[NonUniformResourceIndex(draw.maps1.y)].SampleBias(materialSampler,uv,materialBias)
#else
#define SAMPLE_BASE(uv) baseMap.SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_BASE_BIAS(uv,bias) baseMap.SampleBias(materialSampler,uv,bias+materialBias)
#define SAMPLE_NORMAL(uv) normalMap.SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_ORM(uv) ormMap.SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_EMISSIVE(uv) emissiveMap.SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_OCCLUSION(uv) occlusionMap.SampleBias(materialSampler,uv,materialBias)
#define SAMPLE_SPECULAR(uv) specularMap.SampleBias(materialSampler,uv,materialBias)
#endif

float2 fixture_uv(float2 source,MaterialValues material) {
    float2 centered=animate_uv(source,material)-.5;
    float2 rotated=float2(centered.x*rotationFlags.x+centered.y*rotationFlags.y,
                         -centered.x*rotationFlags.y+centered.y*rotationFlags.x);
    float2 uv=rotated*scaleOffset.xy+scaleOffset.zw+.5;uv.y=1-uv.y;return uv;
}
bool reject_material_alpha(float textureAlpha,float factoredAlpha,bool pbr,MaterialValues material) {
    return materialFlags.y==2 && (pbr ? factoredAlpha : textureAlpha)<legacyFactors.z;
}
#ifdef PRISM_SHADOW
// Blended faces reach the shadow pass only from avatars (SkinSettings::hair_shadows), and cast
// where they are at least this opaque, as they would look in the main view.
static const float blendShadowCutoff=.5;
void ps_shadow(VertexOut input) {
#ifdef PRISM_INDIRECT
    DrawRecord draw=drawRecords[input.draw_record];
    ObjectValues object=objectRecords[draw.info.x];
    MaterialValues material=load_material(input.draw_record);
    float4 tint=object.tint*draw.faceTint;
#endif
    if(materialFlags.x==4) {
        TerrainSample ground=terrain_pbr(input.world+cameraPosition.xyz,input.normal,input.uv.x,materialFlags.z);
        clip(ground.color.a-ground.cutoff);
    } else if(materialFlags.x==0) {
        float alpha=SAMPLE_BASE(fixture_uv(input.uv,material)).a*tint.a;
        clip(alpha-(rotationFlags.w>=0 ? rotationFlags.w : blendShadowCutoff));
    } else {
        float alpha=(materialFlags.w&1u)!=0 ? SAMPLE_BASE(map_uv(input.uv,0,material)).a : 1;
        if(materialFlags.y==2 ? reject_material_alpha(alpha,alpha*baseColor.a,materialFlags.x==2,material) : alpha*baseColor.a<blendShadowCutoff)discard;
    }
}
#ifdef PRISM_HAIR_DENSITY
// Hair depth tiles (src/hair_depth.h), the second pass: how opaque everything is, added up in four layers, each all
// that lies within hairKnots metres past the nearest surface the light meets (the first pass's depth, in
// hairCasterBounds), as the previous viewer's deep opacity maps. A strand is as opaque as it is covered; anything
// else is solid, from a little way behind its face: light that grazes the head goes on through the hair over it, and
// counted at once the head's edge cut the hair at a hard line where a lamp's light ran over it (2026-12-04). Only hair
// near that edge lies so close behind the head. Solid enough that what hair scatters on does not get through either
// (hair_fibre's forward share is at most .84 a fibre: 32 fibres' worth leaves under a percent).
cbuffer HairCaster : register(b0,space11) {float4 hairCasterDepth;}; // near and far in metres, 1 when orthographic
Texture2D<float> hairCasterBounds : register(t0,space11);
static const float4 hairKnots=float4(.02,.08,.32,2.5);
float hair_caster_distance(float z) {
    float4 d=hairCasterDepth;
    return d.z!=0 ? d.x+z*(d.y-d.x) : d.y*d.x/max(d.y-z*(d.y-d.x),1e-6);
}
float4 ps_hair_density(VertexOut input) : SV_Target {
    float density=32,onset=.04;
#ifndef PRISM_SHADOW_OPAQUE
#ifdef PRISM_INDIRECT
    DrawRecord draw=drawRecords[input.draw_record];
    ObjectValues object=objectRecords[draw.info.x];
    MaterialValues material=load_material(input.draw_record);
    float4 tint=object.tint*draw.faceTint;
#endif
    if(materialFlags.x==0) {
        float alpha=SAMPLE_BASE(fixture_uv(input.uv,material)).a*tint.a;
        clip(alpha-(rotationFlags.w>=0 ? rotationFlags.w : blendShadowCutoff));
    } else if(materialFlags.x!=4) {
        float alpha=((materialFlags.w&1u)!=0 ? SAMPLE_BASE(map_uv(input.uv,0,material)).a : 1)*baseColor.a;
        if((materialFlags.w & 8192u)!=0 && (materialFlags.w & 64u)==0) {
            if(alpha<.02)discard;
            density=-log(1-.85*saturate(alpha));onset=0;
        } else if(materialFlags.y==2 ? reject_material_alpha(alpha,alpha,materialFlags.x==2,material) : alpha<blendShadowCutoff)discard;
    }
#endif
    float past=hair_caster_distance(input.position.z)-hair_caster_distance(hairCasterBounds.Load(int3(input.position.xy,0)));
    return density*step(past+onset,hairKnots);
}
#endif
#endif

// The sun's light on a surface: shadow maps and, on the main view's opaque faces, contact shadows.
// The water. Light through it is absorbed (per metre, at clarity 1; Prism's own water red soonest), and some is
// scattered: deep water takes water_colour() times the light that reaches it (water_inscatter).
float3 water_absorption_rate() {return waterTint.w==1 ? waterAbsorb.rgb : float3(.33,.1125,.0525);}
float3 water_colour() {return waterTint.w==1 ? waterTint.rgb : float3(.025,.18,.22);}
float3 water_absorption(float distance) {return exp(-water_absorption_rate()*waterLight.z*max(0,distance));}
float water_under() {return waterCaustic.w>0 ? waterCaustic.w : 1;}
// Seen from under the water, the water between the eye and what it sees is this much thinner than the light's
// way down: a look underwater wants to carry further than the colour of the water seen from above allows.
static const float waterSight=.3;
// And the light coming down is dimmed less than true water would: deep places stay readable.
static const float waterDescent=.6;
// The sun's direction under the water, toward the surface: bent by it, and never lower than it can bend.
float3 water_sun_up()
{
    float3 s=normalize(float3(sunDirection.x,max(sunDirection.y,.05),sunDirection.z));
    return -refract(-s,float3(0,1,0),1/1.333);
}
// What water `depth` metres down sends toward the eye along `ray` once it is deep enough to hide what is
// behind: its colour times the sky's light and the sun's, dimmed by the water above. With the god rays'
// volume (fog_volume.hlsl) the sun's share is in the volume instead, shadowed and in shafts.
float3 water_inscatter(float3 ray,float depth,bool sun=true)
{
    float3 light=diffuse_sky(float3(0,1,0));
    if(sun)light+=sunColor.rgb*(.15+.25*pow(saturate(dot(ray,water_sun_up())),6));
    return water_colour()*light*water_absorption(depth*waterDescent);
}
// The sun's light at `world` under the water, as a share of what it would be without the waves: where they
// gather it, and where they spread it. Taken where the sun's ray through `world` came in at the surface;
// sharpest a few metres down (WaterRenderer::caustics), blurred and fainter below, faint near the surface.
// `footprint` is the metres a pixel covers there: the pattern is no sharper than the screen can show.
float water_caustics(float3 world,float footprint)
{
    float depth=waterLight.x-world.y;
    [branch] if(waterLight.w==0 || waterLight.y<=0 || depth<=0)return 1;
    float3 up=water_sun_up();
    float2 entry=world.xz+up.xz*(depth/up.y);
    float lod=max(log2(1+depth*.3),log2(max(footprint*512*waterCaustic.x,1e-4)));
    float light=waterCaustics.SampleLevel(causticSampler,entry*waterCaustic.x,lod).r;
    return max(0,1+(light-1)*2.5*waterLight.y*smoothstep(0,1.5,depth)*saturate(up.y*1.5));
}
// The water between the eye at `eye` and a point `relative` to it, wholly under the water: what lies there
// dims with the distance, and the water's own light takes its place. With the god rays' volume in the fog's
// place (fogFlags.x 2), it holds the sunlight scattered along the way out to its reach.
float3 water_fog(float3 color,float3 eye,float3 relative)
{
    float distance=length(relative);
    if(!(distance>0))return color;
    float under=water_under();
    float3 ray=relative/distance,through=water_absorption(distance*waterSight*under);
    // The water's light comes mostly from the stretch nearest the eye, as far as the green light carries;
    // the light there is that at halfway down that stretch. Taken down the whole path, a look slightly
    // downward into open water met the dark of hundreds of metres down, and the scene's far edge stood out.
    float gathered=min(distance,1/(water_absorption_rate().g*waterLight.z*waterSight*under));
    float depth=max(0,waterLight.x-eye.y-.5*ray.y*gathered)*under;
    // Toward the draw distance what lies there fades into the water whole, so that where the scene ends shows no edge.
    if(waterCaustic.z>0)through*=1-smoothstep(.6*waterCaustic.z,waterCaustic.z,distance);
    HAZE_THROUGH(through);
#ifndef PRISM_PICTURE
    [branch] if(fogFlags.x==2) {
        float4 clip=mul(float4(relative,1),fogClip);
        float3 at=float3(saturate(clip.xy/max(clip.w,1e-4)*float2(.5,-.5)+.5),fog_slice_coordinate(distance,fogFlags.z,fogFlags.w));
        float3 shafts=fogLight.SampleLevel(projectorSampler,at,0);
        // Past the volume's reach the sun's light is as without it.
        if(distance>fogFlags.z)shafts+=(water_absorption(fogFlags.z*waterSight*under)-through)*(water_inscatter(ray,depth)-water_inscatter(ray,depth,false));
        return color*through+water_inscatter(ray,depth,false)*(1-through)+shafts;
    }
#endif
    return color*through+water_inscatter(ray,depth)*(1-through);
}
// The haze toward the eye at `eye` from a lit surface `relative` to it. Under the water the light that
// reached the surface came down through it, and the eye sees it through water (water_fog) when it is under
// too; from above, through the surface, which adds the air's haze itself (water.hlsl).
float3 surface_haze(float3 color,float3 relative,float3 eye)
{
    [branch] if(waterLight.w!=0 && relative.y+eye.y<waterLight.x) {
        float3 down=water_absorption((waterLight.x-relative.y-eye.y)*waterDescent*(eye.y<waterLight.x ? water_under() : 1));
        color*=down;HAZE_THROUGH(1);
        color=eye.y<waterLight.x ? water_fog(color,eye,relative) : color;
        HAZE_THROUGH(hazeThrough*down);return color;
    }
    return atmosphere_haze(color,relative);
}
float sun_light(float3 shadowPosition,float3 normal,float3 faceNormal,float2 pixel,float3 relative,bool soft)
{
    float visibility=sun_visibility(shadowPosition,normal,faceNormal,pixel,soft);
    if(soft && visibility>0)visibility*=contact_visibility(relative);
    return visibility;
}
// The rez effect (src/rez_settings.h; Settings > Graphics > Rez effect): how a face looks while its base map
// loads, and how that map arrives. Laid out by each object's own place and size, so every prim of a build
// arrives on its own, and in world space, so temporal antialiasing holds the patterns still.
float3 rez_spectrum(float hue) {return saturate(abs(frac(hue+float3(0,2./3,1./3))*6-3)-1);}
float rez_hash(int3 p) {
    uint h=(uint(p.x)*73856093u)^(uint(p.y)*19349663u)^(uint(p.z)*83492791u);
    h^=h>>13;h*=0x5bd1e995u;h^=h>>15;
    return float(h&0xffffu)/65535.;
}
// When the base map arrived (Renderer::texture_arrival; the clock is rezEffect.w), and 1 when it is a sharper
// image of one already shown. `descriptor`: the indirect renderer's for the map, 1+2*slot+colour.
float2 rez_arrival(MaterialValues material,uint descriptor) {
#ifdef PRISM_INDIRECT
    return descriptor ? textureArrivals[(descriptor-1)/2] : float2(-1e6,0);
#else
    return material.rezArrival.xy;
#endif
}
// Crystallize's frost: triangular facets on the plane the face most nearly lies in, edged in light, with a
// sparkle now and then. `h` tells the facets apart (0 to 1); `lines` is 1 on their edges.
struct RezFacets {float3 frost,glint;float h,lines;};
RezFacets rez_facets(float3 world,float3 n,float radius,float width,float clock,float strength) {
    RezFacets r;
    float3 a=abs(n);
    uint axis=a.y>=a.x && a.y>=a.z ? 1 : a.x>=a.z ? 0 : 2;
    float2 plane=axis==1 ? world.xz : axis==0 ? world.zy : world.xy;
    float density=clamp(5/radius,.5,20);
    float2 q=float2(plane.x-plane.y*.57735,plane.y*1.1547)*density;
    float2 cell=floor(q),f=frac(q);
    bool upper=f.x+f.y>1;
    r.h=rez_hash(int3(int2(cell),int(axis*2+(upper ? 1 : 0))));
    float edge=upper ? min(min(1-f.x,1-f.y),f.x+f.y-1) : min(min(f.x,f.y),1-f.x-f.y);
    float cells=width*density*1.2; // lattice units a pixel covers
    r.lines=(1-smoothstep(0,1.5*cells,edge))*(1-smoothstep(.15,.35,cells));
    r.frost=lerp(float3(.62,.7,.84)*(.82+.3*r.h),float3(.9,.95,1),r.lines*.5);
    r.glint=float3(.85,.92,1)*(r.lines*.06+pow(saturate(sin(clock*1.3+r.h*40)),40)*.5)*strength;
    return r;
}
// Prism's band of split light crossing the object, `across` running 0 to 1 over it: how far the map has come
// in on its red, green and blue (red ahead, blue behind), and in `band` the band's own light, red at its
// leading edge and violet behind. `hue` turns the band's colours.
float3 rez_sweep(float across,float ease,float hue,float strength,out float3 band) {
    float front=lerp(-.3,1.3,ease),d=(across-front)/.12;
    float3 split=front+float3(.08,0,-.08);
    band=rez_spectrum(clamp(.4-d*.3+hue,0,.8))*exp(-d*d)*1.5*strength;
    return 1-smoothstep(split-.03,split+.03,across.xxx);
}
// The base map's colour as the effect shows it: `pending` while it loads, else `p` of the way through its
// arrival. `light` is added to the face's own light; `width` is the metres a pixel covers there.
float4 rez_surface(float4 tex,uint style,bool pending,float p,float3 world,float3 n,float3 relative,float width,
                   MaterialValues material,out float3 light)
{
    float clock=rezEffect.w,strength=rezEffect.z;
    float3 center=worldMatrix[3].xyz;
    float radius=max(.5*length(objectScale.xyz),.05);
    float facing=saturate(dot(n,safe_normalize(-relative,n))),rim=pow(1-facing,3);
    float ease=p*p*(3-2*p),across=dot(world-center,normalize(float3(1,.8,.45)))/(2*radius)+.5;
    light=0;
    if(style==1) {
        // Prism: pearl with a thin film's colours, which change with the angle it is seen at and drift. The
        // map comes in behind the band of split light (rez_sweep).
        float3 film=rez_spectrum(facing*1.4+dot(world,float3(.11,.17,.07))+clock*.05);
        float3 pearl=lerp(.62,film,.18+.4*rim);
        light=film*rim*.12*strength;
        if(pending)return float4(pearl,1);
        float3 band,shown=rez_sweep(across,ease,0,strength,band);
        light=light*(1-shown.g)+band;
        return float4(lerp(pearl,tex.rgb,shown),lerp(1,tex.a,shown.g));
    }
    if(style==2) {
        // Crystallize: the frost (rez_facets) turns to the map in a wave from the object's top, each facet with
        // a short flash.
        RezFacets facets=rez_facets(world,n,radius,width,clock,strength);
        if(pending) {light=facets.glint;return float4(facets.frost,1);}
        float order=saturate(length(world-center-float3(0,radius,0))/(2*radius))*.7+facets.h*.3;
        float k=saturate((p-order*.75)/.25),shown=smoothstep(.35,.65,k);
        light=facets.glint*(1-shown)+float3(.85,.92,1)*sin(k*3.14159265)*1.2*strength;
        return float4(lerp(facets.frost,tex.rgb,shown),lerp(1,tex.a,shown));
    }
    if(style==4) {
        // Gem: Crystallize's frost, crossed by Prism's band of split light. Each facet turns the band's colours
        // its own way, and their edges catch it, so the light looks bent through the crystal.
        RezFacets facets=rez_facets(world,n,radius,width,clock,strength);
        if(pending) {light=facets.glint;return float4(facets.frost,1);}
        float3 band,shown=rez_sweep(across,ease,(facets.h-.5)*.25,strength,band);
        light=facets.glint*(1-shown.g)+band*(1+1.5*facets.lines);
        return float4(lerp(facets.frost,tex.rgb,shown),lerp(1,tex.a,shown.g));
    }
    // Refine: a quiet grey that breathes while the map loads; the map comes in from its average colour and
    // sharpens (the bias shade samples it with).
    float3 grey=.5+.04*sin(clock*1.8+dot(world,float3(.6,.4,.5)));
    if(pending)return float4(grey,1);
    float shown=smoothstep(0,.35,p);
    return float4(lerp(grey,tex.rgb,shown),lerp(1,tex.a,shown));
}
// `skyVisibility` is the share of ambient light that reaches the surface (ambient_visibility); 1 in
// every view but the main one, and on blended faces. `softShadows` selects the soft sun shadow
// filter (shadows.hlsli), which the main view's opaque faces use.
// `skin` is what the diffusion pass needs of this surface; its amount is zero unless the face is lit skin.
// Hair (src/hair_settings.h; doc/hair-shading.md). A strand is a thin translucent fibre. Light that meets it is
// reflected off its surface in a white highlight (R), passes through and on (TT: hair lit from behind glows), or goes
// in, reflects off the fibre's far wall and comes back out, tinted by the fibre's colour, in a second highlight (TRT).
// The scales on a strand tilt the highlights a few degrees, R toward the root and TRT toward the tip, so they part.
// The lobes are Marschner et al.'s (2003) as Karis (2016) fitted them for real time. A face is hair by bit 13 of its
// flags (WorldScene::bind_surfaces); its strands run down its base map, root at the top of the image, or across it
// with bit 14.
// A light's diffuse light on hair is dual scattering (hair_fibre, hair_light): light going on through fibres and back
// out of them, which is what gives hair its colour. The face's own diffuse light stays for the ambient light, and for
// lights with Multiple scattering (hairMore.w) below 1, as it was: a little light wrapped past the terminator, and the
// colour light took on the way in (hair_tone). The material's highlights give way to the strands'. What reaches a strand from
// a light is held back by what lies between: hair lets some through (hairLight.y metres to fall to a third), a head
// next to none, as the sun's and the projectors' shadow maps measure it (hair_sun_through, hair_projector_through).
// Hair that the maps put in shadow is lit by what comes through, which softens the hard shadows of cards on cards.
// For a light without a map, a strand facing away from it is taken to have the head behind it.
struct HairSurface {
    float3 t;         // along the strand, toward the tip
    float3 n;         // the shading normal
    float3 albedo;
    float3 logAlbedo; // log2 of the fibre's colour: light through it is absorbed as a power of it
    float3 tint;      // the colour light picks up scattering through many fibres
    float3 shine;     // the colour of the highlight off the surface: white, or toward the fibre's hue (hairLight.w)
    float fade;       // 1 near, 0 at the end of the range
    float spec;       // the highlights' strength at this pixel
    float sheen;      // and that of the highlight of the surroundings (hair_surroundings)
    float jitter;     // this strand's own shift of the highlights, along it
    float blur;       // strands' shifts too fine for the pixel to show, as the variance they add to the lobes (styled)
    float glint;      // this strand's share of the second highlight (styled; 1 otherwise)
    float gleam;      // and of the first
    float part;       // how far the second highlight shifts the other way from the first, in jitters (styled; 0 otherwise)
    float rim;        // the rim's strength at this texel (styled; 0 otherwise)
    float thin;       // how few strands the texel holds, 0 (covered) to 1 (a wisp)
    float wisp;       // how much light from behind the texel's own strands let through (styled; 0 otherwise)
    float clear;      // how clear the far side of the strand from the eye is of its head and body (hair_way),
    float outline;    // and how little hair lies there: 1 where the eye sees the outline of the hair
    int head;         // the head it is on (hair_volume's; -1: none)
    float3 rimTint;   // the rim's colour where hair is thin,
    float3 rimDeep;   // and where it is dense
    float beta;       // the highlights' longitudinal spread, radians
    float3 world;     // where it is
    float3 face;      // the face's own normal, toward the eye
    float3 sigma;     // what a fibre absorbs, per radius of light's path through it (hair_surface)
    float scattering; // how much of a light's diffuse light is dual scattering rather than the face's own (hairMore.w)
    bool near;        // within half the range, where the shadow maps are read
    bool subject;     // on the avatar the hair depth tiles hold (hair_opacity)
};
static const float hairShift=.035; // radians the scales tilt the highlights
float hair_gaussian(float width,float x) {return exp(-.5*x*x/(width*width))/(2.5066283*width);}
float3 hair_gaussian3(float3 width,float3 x) {return exp(-.5*x*x/(width*width))/(2.5066283*width);}
float hair_fresnel(float cosine) {const float f0=.0465;float m=1-saturate(cosine),m2=m*m;return f0+(1-f0)*m2*m2*m;}
// The strand's direction, toward the tip: down the base map (or along u), from how its coordinates move across the
// screen, which is flat on each triangle. A strip of hair is a row of quads that meet at an angle where it curves, so
// the direction along it jumps there and so did the highlight, quad by quad (2026-12-03). Only the direction across
// the strands is taken from the triangle: where a strip bends along its length that barely changes, and turned about
// the smooth `vertexNormal` it gives a direction along them that bends smoothly with the strip. Then into the plane
// of the shading normal. Hair hangs where the coordinates say nothing. Read before any lane of the quad leaves.
float3 hair_direction(float3 position,float2 uv,float3 n,float3 vertexNormal,bool across)
{
    float3 down=safe_normalize(float3(0,-1,0)+n*n.y,safe_normalize(cross(n,float3(1,0,0)),float3(0,-1,0)));
    float2 dx=ddx(uv),dy=ddy(uv);
    float3 px=ddx(position),py=ddy(position);
    float determinant=dx.x*dy.y-dx.y*dy.x,scale=dot(dx,dx)*dot(dy,dy);
    if(!(scale>0) || determinant*determinant<=1e-10*scale)return down;
    // Image rows run downward, as v does.
    float3 alongU=(px*dy.y-py*dx.y)/determinant,alongV=(py*dx.x-px*dy.x)/determinant;
    float3 along=across ? alongU : alongV,side=across ? alongV : alongU;
    float3 t=cross(side,vertexNormal);
    t=dot(t,t)>1e-12*dot(side,side) ? t*sign(dot(t,along)+1e-20) : along;
    return safe_normalize(t-n*dot(n,t),down);
}
// Styled hair (hairStyle; src/hair_settings.h). Second Life hair is wide flat cards with the strands painted on. A card
// gives every strand on it the card's direction, so a fibre's lobes light it as a sheet: an even gloss, not strands. Hair
// cards made for games carry a map of each strand's shift of the highlights, which breaks them into streaks
// (Scheuermann 2004); these have none, so it is noise that changes from strand to strand across the base map and
// slowly along it, at three sizes (a lock, a clump, a strand), since a map may hold one card or twenty.
float hair_hash(int2 cell)
{
    uint h=uint(cell.x)*0x9E3779B1u^uint(cell.y)*0x85EBCA77u;
    h^=h>>15;h*=0x2C1B3C6Du;h^=h>>12;h*=0x297A2D39u;h^=h>>15;
    return float(h>>8)*(1./16777216.);
}
float hair_noise(float2 p)
{
    float2 cell=floor(p),part=p-cell;part=part*part*(3-2*part);
    int2 c=int2(cell);
    float2 low=float2(hair_hash(c),hair_hash(c+int2(1,0))),high=float2(hair_hash(c+int2(0,1)),hair_hash(c+int2(1,1)));
    float2 mixed=lerp(low,high,part.y);
    return 2*lerp(mixed.x,mixed.y,part.x)-1;
}
// x: this strand's shift of the highlights, -1 to 1; y: its share of the second highlight and w: of the first, each 1
// on average; z: the variance of the shifts too fine for the pixel to show, which widen the lobes instead of
// flickering. Read before any lane of the quad leaves.
float4 hair_streaks(float2 uv,bool across)
{
    // x across the strands, in strands; y along them, forty times as slowly.
    float2 p=(across ? uv.yx : uv)*float2(hairStyle.z,.025*hairStyle.z);
    float span=length(float2(ddx(p.x),ddy(p.x))); // strands a pixel spans
    const float3 size=float3(1,.2,.04),weight=float3(.25,.4,.35);
    float3 keep=saturate(1.5-span*size);
    float3 n=float3(hair_noise(p),hair_noise(p*float2(.2,.5)+float2(37.5,11.25)),hair_noise(p*float2(.04,.25)+float2(71.25,53.5)))*keep;
    // One size of the noise has a variance of .18.
    // The first highlight's share goes by the lock, which a distant pixel still shows, and against the second's by the
    // strand: a strand bright in one is dim in the other.
    return float4(dot(n,weight),clamp(1+.8*n.x+.6*n.y,.1,2.4),.18*dot(weight*weight,1-keep*keep),clamp(1-.6*n.x+.9*n.z,.1,2.4));
}
// Styled, the highlight off the strands rises no further toward the light than three times what it is square on. A
// lone fibre's rises twenty times, and on a card, one smooth face, that was a sheen over all of the hair from any eye
// that looked toward a light: plastic, at any Shine (2026-12-19). The rim has that side.
static const float hairStyledGlance=.14;
// How much more a fibre takes from light scattered on than hair_fibre says, by Light depth (hairLight.y): 1 at its
// default 3 cm. The maps and the guess count fibres per Light depth instead. Without it, Light depth left the subject's
// own hair, which has tiles, as it was, and light carried through it had no control (2026-12-05).
float hair_carry() {return .03/max(hairLight.y,.005);}
// `strand` is the texel's brightness over that of the texture around it: strands brighter than their neighbours
// catch more of the highlight, and each shifts it a little. `streak` is hair_streaks' (0, 1, 0, 1 when not styled) and
// `cover` how much of the texel its strands cover, the base map's alpha.
HairSurface hair_surface(float3 t,float3 n,float3 albedo,float fade,float strand,bool near,float3 world,float3 face,bool subject,float4 streak,float cover)
{
    HairSurface h;
    h.t=t;h.n=n;h.albedo=saturate(albedo);h.logAlbedo=log2(max(h.albedo,1e-3));
    // What a fibre absorbs, from the colour the hair is painted. A texture shows the colour of light scattered back
    // out of many fibres, so a fibre absorbs far less than its colour says: fitted so that dual scattering gives the
    // texture's colour back where a light falls on hair from the eye's side (within 5% from .02 to .9). The textbook
    // fit (Chiang et al. 2016) left dark hair twice as bright as its texture, and greyer. Below Multiple scattering 1,
    // toward the colour taken as a fibre's own, as Karis's lobes take it.
    h.scattering=saturate(hairMore.w);
    float3 depth=-log(max(h.albedo,1e-3));
    h.sigma=lerp(.25*depth,.0987*pow(depth,1.35),h.scattering);
    float luma=dot(h.albedo,float3(.2126,.7152,.0722));
    h.tint=clamp(lerp(1,h.albedo/max(luma,1e-3),.6),0,3);
    // A fibre's surface reflects white, but hair textures paint their highlights in the hair's colour, and a white one
    // greyed coloured hair (2026-12-03). It moves toward the fibre's hue at the same brightness.
    h.shine=lerp(1,clamp(h.albedo/max(luma,1e-3),0,3),hairLight.w);
    h.fade=fade;
    strand=clamp(strand,.25,1.6);
    // Hair textures carry highlights of their own, painted in: a third of a fibre's keeps them from washing dark hair
    // out (2026-12-03, long dark hair lit from the side). A flat card puts every strand on it at the same angle, so its
    // highlight would light it all at once: each strand shifts it by its own amount, which breaks it into strands.
    h.sheen=.35*hairShading.z*lerp(1,strand*strand,hairLight.z);
    h.jitter=(strand-1)*.3*hairLight.z;
    h.beta=max(hairShading.w*hairShading.w,.02);
    h.spec=h.sheen;h.blur=0;h.glint=1;h.gleam=1;h.part=0;h.rim=0;h.thin=0;h.wisp=0;h.clear=1;h.outline=0;h.head=-1;h.rimTint=1;h.rimDeep=1;
    [branch] if(hairStyle.x!=0) {
        // Styled. The highlights are half as wide, and the strands' shifts spread wider than that (1.4 times at
        // Streaks .6: hair_streaks' x has a deviation of .25), so a card shows them strand by strand over about the
        // band it had; the second, tinted one shifts the other way and half as far again, and each takes its own share
        // strand by strand (`gleam`, `glint`), so the two part on some strands and meet on others. Shine is what it is
        // otherwise, the same light in narrower highlights: at seven times that, near a fibre's own, the shifts did
        // not break it up enough (a pixel that spans several strands shows none, hair_streaks) and the hair was
        // plastic at any Shine (2026-12-19).
        float shift=.8*hairStyle.y,shares=saturate(2*hairStyle.y);
        h.jitter=(strand-1)*.8*hairLight.z+streak.x*shift;
        h.blur=streak.z*shift*shift;h.gleam=lerp(1,streak.w,shares);h.glint=lerp(1,streak.y,shares);h.part=2.5;
        h.beta*=.5;
        // The rim (hair_light): brighter where the texel's own strands are few, which let light from behind through
        // and stand clear of the rest (wisps and tips). Thin hair takes the hair's colour raised toward white, as
        // light through a fibre or two is: black hair's is grey, not black, where a fibre's own beam (TT) gave it
        // none. Dense hair takes it two and a half times as deep, as light through many: a blonde lock glows through,
        // a black one stays dark but for its edge.
        cover=saturate(cover);
        h.wisp=(2-cover)*pow(max(1-.85*cover,1e-3),.5*hair_carry());h.rim=hairRim.x*h.wisp;
        h.thin=1-cover;
        h.rimTint=pow(max(h.albedo,1e-3),hairRim.z);h.rimDeep=h.rimTint*h.rimTint*sqrt(h.rimTint);
    }
    h.near=near;h.world=world;h.face=face;h.subject=subject;
    return h;
}
static const float hairForwardWidth=.13; // TT's spread, and so each fibre's spreading of light it passes on
// How far apart the strands that light passes between lie, in the lobes' units (about 12 degrees): each fibre light
// scatters off turns it by as much again. With aligned fibres, light scattered back came out about as narrowly along
// the strands as a highlight, and a lamp above the head, shining down the strands, left the side of the hair dark
// where the face's own diffuse light had lit it (2026-12-04).
static const float hairStrandSpread=.4;
// The half difference of the light's and the eye's angles to the strand, which each fibre's lobes depend on.
float hair_cos_d(HairSurface h,float3 v,float3 l)
{
    float sinL=clamp(dot(h.t,l),-1,1),sinV=clamp(dot(h.t,v),-1,1);
    return max(cos(.5*abs(asin(sinV)-asin(sinL))),.2);
}
// Dual scattering (Zinke et al. 2008): light reaching a strand through other hair has mostly been scattered on by the
// fibres before it, not stopped. What one fibre does with light, averaged across it: the share each lobe takes (Karis's
// attenuations), what it passes on forward (a_f) and what many fibres about it send back (A_b, a geometric series of
// back and forth between fibres), with that lobe's spread and shift. Forward, TT and a third of R; back, the rest.
struct HairFibre {
    float3 r,tt,trt;  // what each lobe takes: off the fibre, through it, off its far wall
    float3 forward;   // a_f
    float3 back;      // A_b
    float3 backWidth; // A_b's longitudinal spread, squared, in the lobes' units
    float3 backShift; // and where it peaks
};
HairFibre hair_fibre(HairSurface h,float cosD)
{
    HairFibre f;
    float r=.0243+hair_fresnel(.7*cosD),cosT=sqrt(1-(1-cosD*cosD)/(1.55*1.55));
    float3 pass=exp(-h.sigma*(1.86/cosT));
    f.r=r;f.tt=(1-r)*(1-r)*pass;f.trt=.85*(1-r)*(1-r)*r*pass*pass;
    f.forward=min(.3*r+.95*f.tt,.95);
    float3 back=.7*r+.05*f.tt+f.trt,q=1-f.forward*f.forward,carried=f.forward*f.forward/q;
    f.back=back*carried+back*back*back*carried/(q*q);
    // Light sent back has gone on through 2/(1-a_f^2) fibres on average, in and out again, spreading at each: more in
    // light hair, whose light goes back and forth longer.
    float rWidth=h.beta*1.4142,trtWidth=2*h.beta,turn=hairStrandSpread*hairStrandSpread;float3 total=.7*r+f.trt;
    f.backShift=(f.trt*(4*hairShift)-.7*r*(2*hairShift))/total;
    f.backWidth=(.7*r*rWidth*rWidth+f.trt*trtWidth*trtWidth)/total+turn+2*(hairForwardWidth*hairForwardWidth+turn)/q;
    return f;
}
// What reaches a strand from a light. `lit` is the share that reaches it, `through` the share that comes through to it
// from behind, each coloured by the fibres it passed (hair_tone) below Multiple scattering 1. For dual scattering,
// `direct` is the share that met no fibre, `global` what arrives at all, scattered on by those it met (a_f each), and
// `fibres` how many it met. `rim` is the share that reaches the styled rim (hair_shares).
struct HairReach {float3 lit,through;float direct;float3 global;float fibres,rim;};
// Light from direction `l` on hair seen from `v`, per unit of the light's colour, in the units in which a white matt
// face lit square on is 1 (legacy shading's).
float3 hair_light(HairSurface h,float3 v,float3 l,HairFibre fibre,HairReach light)
{
    float sinL=clamp(dot(h.t,l),-1,1),sinV=clamp(dot(h.t,v),-1,1);
    float cosD=max(cos(.5*abs(asin(sinV)-asin(sinL))),.2);
    float3 lp=l-sinL*h.t,vp=v-sinV*h.t;
    float cosPhi=dot(lp,vp)*rsqrt(dot(lp,lp)*dot(vp,vp)+1e-4);
    float cosHalfPhi=sqrt(saturate(.5+.5*cosPhi));
    float s=sinL+sinV+h.jitter;
    bool styled=hairStyle.x!=0;
    // R: off the surface, white. `blur` (styled) is the spread of the strands' shifts the pixel cannot show.
    float glance=hair_fresnel(sqrt(saturate(.5+.5*dot(v,l)))),rSpread=h.beta*1.4142*max(cosHalfPhi,.05);
    float r=hair_gaussian(sqrt(rSpread*rSpread+h.blur),s+2*hairShift)*.25*cosHalfPhi*(styled ? min(glance,hairStyledGlance) : glance)*h.gleam;
    // TRT: in, off the far wall and out, tinted twice over. One fibre sends it back within some 25 degrees about the
    // strand of where the light came from, so on a card, whose strands all face one way, it showed only with the light
    // almost behind the eye. Styled, it has the same energy spread over some 70 degrees, as strands that each face
    // their own way send it, and each strand shifts it its own way (`part`) and takes its own share (`glint`).
    float f=hair_fresnel(.5*cosD),about=styled ? .45*exp(2.5*cosPhi-2.5) : exp(17*cosPhi-16.78);
    float3 trt=hair_gaussian(sqrt(4*h.beta*h.beta+2.25*h.blur),s-h.part*h.jitter-4*hairShift)*(about*h.glint)*(1-f)*(1-f)*f*exp(-h.sigma*(3.2/cosD));
    // TT: through, on toward an eye that faces the light. Its spread is its own: it followed the highlights' width,
    // and a narrow highlight left a backlit edge glowing only at one angle (2026-12-03). Wider than a fibre's, cards
    // being coarse.
    float a=1/(1.19/cosD+.36*cosD),hh=cosHalfPhi*(1+a*(.6-.8*cosPhi));
    f=hair_fresnel(cosD*sqrt(saturate(1-hh*hh)));
    float3 ttFibre=(1-f)*(1-f)*exp(-h.sigma*(2*sqrt(saturate(1-hh*hh*a*a))/cosD));
    float3 tt=hair_gaussian(hairForwardWidth,s-hairShift)*exp(-3.65*cosPhi-3.98)*ttFibre;
    // A card is a layer of strands, not one: light through it has passed about one and a half fibres more (an opaque
    // card's coverage puts 1.9 in the way, hair_opacity), counted as a Poisson spread. Light through no other fibre
    // keeps the one fibre's narrow beam; light through more, about two on average, has been spread about the strand
    // by each (the beam's own von Mises composed three times, same energy) and along it by their width: strands in one
    // card run together, so no tilt. One fibre's beam alone lit a card at one angle only, 38 times brighter looking
    // toward the light than across it, and nothing from a little above or below (2026-12-05).
    float3 alone=exp(-1.5),more=exp(-1.5*(1-fibre.forward))-alone;
    float3 card=alone*tt+more*ttFibre*hair_gaussian(1.732*hairForwardWidth,s-hairShift)*.436*exp(-1.56*(1+cosPhi));
    tt=lerp(tt,card,h.scattering);
    // Without dual scattering: light scattered on through many fibres, broad and deeper in colour; and light wrapped
    // past the terminator.
    float nl=dot(h.n,l),old=1-h.scattering;
    float3 scatter=h.albedo*h.tint*(.6*saturate(-nl)*old);
    float wrap=(saturate((nl+.3)/1.3)-saturate(nl))*old;
    float3 front=3.14159265*(r*h.shine+trt)*h.spec+h.albedo*wrap;
    // Half as much again as the fit: hair lit from behind should show it (2026-12-03, by eye).
    float backlight=1.5*hairLight.x;
    float3 back=((styled ? 0 : 3.14159265)*tt+scatter)*backlight;
    float3 result=front*light.lit+back*light.through;
    // Styled: the rim in place of the fibre's beam through (TT), which lit a card from one angle only, many times
    // brighter than its lit side, and dark hair not at all. Light from behind shows wherever the eye looks toward the
    // light, falling off to the side by a power (hairRim.y); as much as reaches the strand through the hair between,
    // four times as deep as its direct light (light.rim). Hair is thin where the texel holds few strands or at the
    // outline of the hair (the normal edge-on to the eye, or hair_way's): there in the hair's colour raised toward white
    // (rimTint), and white looking straight into the light, where what glances off the fibres is all there is; where
    // it is dense, in the colour light takes through many fibres (rimDeep). At most hairRim.x of a white matt face lit
    // square on, twice that on a wisp: it cannot blow out as the beam did.
    [branch] if(h.rim>0) {
        float edge=1-abs(dot(h.n,v)),thin=max(h.thin,max(edge*edge,h.outline));
        result+=h.rim*pow(saturate(.5-.5*dot(v,l)),hairRim.y)*light.rim*lerp(lerp(h.rimDeep,h.rimTint,thin),1,glance*thin);
    }
    [branch] if(h.scattering>0) {
        // Dual scattering. Light that met no fibre on the way lights the strand's neighbours too, and what they send
        // back comes out as a broad lobe in the hair's colour (A_b), toward the light's side. Light that came through
        // other hair arrives scattered on, spread wider for each fibre it passed: the same lobe and the single
        // fibre's three, spread so and turned no particular way about the strand. 6.904 makes the lobe give the
        // texture's colour back where a light falls on hair from the eye's side (hair_surface).
        float spread=light.fibres*(hairForwardWidth*hairForwardWidth+hairStrandSpread*hairStrandSpread),toward=.5+.5*cosPhi,away=.5-.5*cosPhi;
        float3 local=6.904*fibre.back*toward;
        float3 closeBack=local*hair_gaussian3(sqrt(fibre.backWidth),s-fibre.backShift);
        float3 spreadBack=local*hair_gaussian3(sqrt(fibre.backWidth+spread),s-fibre.backShift);
        float rWidth=h.beta*1.4142,trtWidth=2*h.beta;
        float3 lobes=(fibre.r*hair_gaussian(sqrt(rWidth*rWidth+spread),s+2*hairShift)*h.shine+
                      fibre.trt*hair_gaussian(sqrt(trtWidth*trtWidth+spread),s-4*hairShift))*h.spec*toward+
                     fibre.tt*hair_gaussian(sqrt(hairForwardWidth*hairForwardWidth+spread),s-hairShift)*away*backlight;
        result+=(light.direct*closeBack+max(light.global-light.direct,0)*.7*(lobes+spreadBack))*h.scattering;
    }
    return result*h.fade;
}
// The share of the sun's light that reaches hair at `position` (relative to shadowCamera) through what lies nearer
// the sun: all of it where nothing does, `depth` metres of hair taking it to a third, a head next to all of it. From
// the tightest map that holds it, bilinear over four texels. Negative where no map holds it. y: the same for what lies
// further than `inside` metres (and a margin for the map's texels) toward the sun: not the hair the hair depth tiles
// measured, but something else between. `global`: what arrives scattered on through the hair (hair_fibre's forward
// share a fibre passes, `absorbed` the rest), where more than 6 to 12 cm is taken to be a head or a body; `fibres`
// how many it passed.
float2 hair_sun_through(float3 position,float depth,float inside,float3 absorbed,out float3 global,out float fibres)
{
    global=1;fibres=0;
#ifdef PRISM_PICTURE
    return -1;
#endif
    if(shadowFlags.y==0 || shadowFlags.x==0)return -1;
    float along=dot(position,shadowForward.xyz);
    if(shadowFlags.w==0 && (along<.1 || along>=56))return -1;
    uint index=shadowFlags.w!=0 ? 2 : cascade_share(3,position)>.5 ? 3 : cascade_share(0,position)>.5 ? 0 : shadowLayers.x;
    if((shadowFlags.x & (1u<<index))==0)return -1;
    float4 clipPosition=mul(float4(position,1),shadowMatrices[index]);
    float3 p=clipPosition.xyz/clipPosition.w;
    float2 uv=p.xy*float2(.5,-.5)+.5;
    if(any(uv<0) || any(uv>1) || p.z<0 || p.z>=1)return -1;
    float span=shadowDepthExtent[index].y,texel=shadowDepthExtent[index].w,resolution=shadowFlags.z;
    float2 corner=floor(uv*resolution-.5),part=uv*resolution-.5-corner;
    float4 blockers=sunDepth.Gather(sunPoint,float3((corner+1)/resolution,index))*span;
    float4 thickness=max(p.z*span-blockers-texel,0),share=float4((1-part.x)*part.y,part.x*part.y,part.x*(1-part.y),(1-part.x)*(1-part.y));
    float4 count=thickness/depth,open=share*(1-smoothstep(.06,.12,thickness));
    global=open.x*exp(-count.x*absorbed)+open.y*exp(-count.y*absorbed)+open.z*exp(-count.z*absorbed)+open.w*exp(-count.w*absorbed);
    fibres=dot(count,share);
    return float2(dot(exp(-thickness/depth),share),dot(exp(-max(thickness-inside-.05-2*texel,0)/depth),share));
}
// The same for local light `light` through its projector's shadow map; negative when it has none.
float2 hair_projector_through(uint light,float3 world,float depth,float inside,float3 absorbed,out float3 global,out float fibres)
{
    global=1;fibres=0;
    if(projectorShadowFlags.x==0 || light>=128)return -1;
    uint slot=projectorShadowLights[light>>2][light&3];
    if(slot==0)return -1;
    ProjectorShadow s=projectorShadows[slot-1];
    float4 c=mul(float4(world-projectorShadowOrigin.xyz,1),s.clip);
    if(c.w<=s.depth.x)return 1;
    float3 p=c.xyz/c.w;
    if(any(abs(p.xy)>1) || p.z>1)return 1;
    float2 atlasTexel=1/float2(projectorShadowFlags.yz);
    float2 uv=clamp(lerp(s.tile.xy,s.tile.zw,p.xy*float2(.5,-.5)+.5),s.tile.xy+atlasTexel,s.tile.zw-atlasTexel);
    float4 blockers=projector_distances(s,projectorShadowDepth.GatherRed(sunPoint,uv));
    float4 thickness=max(c.w-blockers-1.5*s.depth.z*c.w,0);
    float2 through=float2(dot(exp(-thickness/depth),.25),dot(exp(-max(thickness-inside-.05-3*s.depth.z*c.w,0)/depth),.25));
    float4 count=thickness/depth,open=.25*(1-smoothstep(.06,.12,thickness));
    global=lerp(1,open.x*exp(-count.x*absorbed)+open.y*exp(-count.y*absorbed)+open.z*exp(-count.z*absorbed)+open.w*exp(-count.w*absorbed),s.depth.w);
    fibres=.25*dot(count,1)*s.depth.w;
    return lerp(1,through,s.depth.w);
}
// Hair depth tiles (src/hair_depth.h): the sun's and a few local lights', drawn of one avatar, the nearest with hair.
cbuffer HairVolume : register(b3,space7) {
    float4 hairCounts;               // heads, the subject's head (-1: none drawn), the softness, the tiles' strength
    float4 hairHeads[32];            // each head's middle in world coordinates, then down from it
    row_major float4x4 hairClips[9]; // positions relative to hairOrigin to each tile's clip space
    float4 hairRects[9];             // each tile in the atlas, in texture coordinates
    float4 hairDepths[9];            // near and far in metres, 1 when orthographic, its fade (0: not drawn)
    uint4 hairTileLights[3];         // the local light each tile is for
    float4 hairOrigin;               // w: the density's scale (hair depth)
    float4 hairFocus;                // the sphere the tiles hold, world coordinates
};
Texture2D<float> hairDepthAtlas : register(t2,space7);
Texture2D<float4> hairDensityAtlas : register(t3,space7);
static const float hairAtlasSize=768; // src/hair_depth.h, atlas_size
static const float4 hairLayerKnots=float4(.02,.08,.32,2.5); // ps_hair_density's
// The head that hair at `world` belongs to, as the nearest of the frame's: its index, -1 where none is near; and
// outward from it there, from a line down from the middle of the skull, so round above and a cylinder below.
int hair_volume(float3 world,out float3 outward)
{
    outward=0;int found=-1;
#ifndef PRISM_PICTURE
    float nearest=.8;
    uint count=uint(hairCounts.x);
    for(uint i=0;i<count;++i) {
        float3 delta=world-hairHeads[2*i].xyz,down=hairHeads[2*i+1].xyz;
        float3 away=delta-down*clamp(dot(delta,down),0,.7);
        float distance=length(away);
        if(distance<nearest) {nearest=distance;found=int(i);outward=away/max(distance,1e-4);}
    }
#endif
    return found;
}
// Styled: the way of light that comes to a strand from `d` (from the strand toward where it comes from), on the head
// the strand is on. x: how clear that way is of the head and the body below it, taken as a ball about the middle of
// the skull and, about the line down from it, a neck 6 cm about and a trunk 15: 0 through them, 1 clear. y: how
// little hair lies on it, the hair taken as a round about that line with the strand on its outside: 1 where the way
// only grazes it, which is the outline of the hair to an eye on the other side, falling with the length of the way
// through it, by four times Light depth. Without a head: clear, and as little hair as the strand's normal is turned
// from the way.
float2 hair_way(HairSurface h,float3 d)
{
    float edge=1-abs(dot(h.n,d));
    if(h.head<0)return float2(1,edge*edge);
    float3 down=hairHeads[2*h.head+1].xyz,from=h.world-hairHeads[2*h.head].xyz;
    float f=dot(from,d),e=dot(from,down),b=dot(d,down);
    float clear=smoothstep(.07,.11,length(from+d*max(-f,0)));
    // Where the way and the line down come nearest each other, below the skull.
    float t=max((b*e-f)/max(1-b*b,1e-3),0),s=clamp(e+b*t,.12,.7);
    t=max(b*s-f,0);
    float about=lerp(.06,.15,smoothstep(.14,.28,s));
    clear*=smoothstep(about-.02,about+.03,length(from+d*t-down*s));
    float3 away=from-down*clamp(e,0,.7);
    return float2(clear,exp(-.5*max(-dot(away,d),0)/hairLight.y));
}
// Which head a strand is on (hair_volume's) and, styled, the way on from it for an eye at `v`: what shows through it
// from behind (hair_through), and where the eye sees the outline of the hair (hair_light's rim).
void hair_place(inout HairSurface h,int head,float3 v)
{
    h.head=head;
    [branch] if(hairStyle.x!=0) {float2 way=hair_way(h,-v);h.clear=way.x;h.outline=way.y;}
}
// How much of tile `t`'s light comes through to `world` past the subject's hair and body: per texel, the layers'
// opacity up to the receiver's depth past the nearest surface, lerped between the knots; then over the four by four
// texels about it, bilinear moving to a gaussian a texel wide by the softness (hairCounts.z), as the previous viewer's
// scattering blur. Bilinear alone showed each texel, cards' shadows on cards in steps (2026-12-04). With it: what
// arrives scattered on (`absorbed`, hair_fibre's), how many fibres it passed, how far past that surface the point
// lies (metres), and how much the tile says here, fading out at the edge of the focus.
struct HairPath {float direct;float3 global;float fibres,inside,coverage;};
HairPath hair_no_path() {HairPath p;p.direct=1;p.global=1;p.fibres=0;p.inside=0;p.coverage=0;return p;}
HairPath hair_opacity(uint t,float3 world,float3 absorbed)
{
    HairPath path=hair_no_path();
#ifdef PRISM_PICTURE
    return path;
#endif
    float4 range=hairDepths[t];
    float coverage=range.w*hairCounts.w*(1-smoothstep(.8*hairFocus.w,hairFocus.w,length(world-hairFocus.xyz)));
    if(!(coverage>0))return path;
    float4 c=mul(float4(world-hairOrigin.xyz,1),hairClips[t]);
    if(!(c.w>0))return path;
    float3 p=c.xyz/c.w;
    if(any(abs(p.xy)>1) || p.z<0 || p.z>1)return path;
    coverage*=saturate(8-8*max(abs(p.x),abs(p.y)));
    float d=range.z!=0 ? range.x+p.z*(range.y-range.x) : range.y*range.x/max(range.y-p.z*(range.y-range.x),1e-6);
    float4 rect=hairRects[t]*hairAtlasSize;
    float2 at=clamp(lerp(rect.xy,rect.zw,p.xy*float2(.5,-.5)+.5)-.5,rect.xy+1,rect.zw-3.001);
    float2 corner=floor(at),part=at-corner;
    const float4 offsets=float4(-1,0,1,2),start=float4(0,hairLayerKnots.xyz);
    float4 gx=exp(-.5*(offsets-part.x)*(offsets-part.x)),gy=exp(-.5*(offsets-part.y)*(offsets-part.y));
    float4 wx=lerp(saturate(1-abs(offsets-part.x)),gx/dot(gx,1),hairCounts.z),wy=lerp(saturate(1-abs(offsets-part.y)),gy/dot(gy,1),hairCounts.z);
    float through=0,inside=0,fibres=0;float3 global=0;
    int2 base=int2(corner)-1;
    [unroll]for(uint j=0;j<4;++j) {
        int2 block=base+int2((j&1)*2,(j>>1)*2);
        float4 z=hairDepthAtlas.GatherRed(sunPoint,(float2(block)+1)/hairAtlasSize);
        float4 bound=range.z!=0 ? range.x+z*(range.y-range.x) : range.y*range.x/max(range.y-z*(range.y-range.x),1e-6);
        float4 past=d-bound-.004;
        // Gather's order: (0,1), (1,1), (1,0), (0,0).
        const int2 cells[4]={int2(0,1),int2(1,1),int2(1,0),int2(0,0)};
        [unroll]for(uint i=0;i<4;++i) {
            int2 cell=(int2((j&1)*2,(j>>1)*2))+cells[i];
            float weight=wx[cell.x]*wy[cell.y];
            float4 total=min(hairDensityAtlas.Load(int3(base+cell,0)),512);
            float count=dot(saturate((past[i]-start)/(hairLayerKnots-start)),total-float4(0,total.xyz))*hairOrigin.w;
            through+=weight*exp(-count);global+=weight*exp(-count*absorbed);fibres+=weight*count;inside+=weight*max(past[i],0);
        }
    }
    path.direct=through;path.global=global;path.fibres=fibres;path.inside=inside;path.coverage=coverage;
    return path;
}
// Where a strand reads the tile of a light from `l`: off its card, on the side the light is, and toward the light. A
// card the light grazes has a different depth under each of a texel's neighbours, and read where it is it shadowed
// itself in specks (2026-12-04). The step off the card shrinks to nothing where the light grazes it: flipped from one
// side to the other at once, it drew a straight line across the hair where the cards turn from the light (2026-12-04).
float3 hair_lookup(HairSurface h,float3 l) {return h.world+h.face*(.006*clamp(4*dot(h.face,l),-1,1))+l*.004;}
// The tile of local light `light`, 9 for none.
uint hair_tile(uint light)
{
    [unroll]for(uint t=1;t<9;++t)if(hairTileLights[t>>2][t&3]==light && hairDepths[t].w>0)return t;
    return 9;
}
// The colour light takes from the fibres it passed on the way to a strand that `share` of it reaches (hairMore.z): the
// deeper in, the deeper the colour, a power of the fibre's own.
float3 hair_tone(HairSurface h,float share) {return exp2(h.logAlbedo*(.5*hairMore.z*min(-log(max(share,1e-3)),4)));}
// Styled: the surroundings' light through hair from behind it (Sky rim: hairRim.w less 1). What the probes and the sky
// hold on the far side of the strand from the eye, blurred about as wide as hair spreads the light it passes on. A low
// sun's own light is dim and the sky about it is not: hair against a bright sunset showed none of it, the rim having
// only the sun's (2026-12-20). One and a half times what the texel's own strands let through (`wisp`), none where
// its head or body is behind it (`clear`), in the rim's colours: thin hair's where the eye sees the outline of the
// hair or the texel holds few strands, dense hair's elsewhere, less the more hair lies behind.
static const float hairThroughGain=1.5;
float3 hair_through(HairSurface h,float3 v)
{
    float amount=hairThroughGain*(1+hairRim.w)*h.wisp*h.clear*h.fade;
    [branch] if(!(amount>0))return 0;
    float3 unused=0,behind=surroundings(h.world,-v,-v,.5,unused,cloudReflection.x);
    return amount*min(behind,10)*lerp(h.rimDeep*(.4+.6*h.outline),h.rimTint,max(h.thin,h.outline));
}
// The strands' highlights of their surroundings (hairMore.x): what the probes and sky hold along the strand's mirror
// direction, the peak of the cone its highlights reflect into, blurred about as wide as they are. With it, styled, the
// surroundings' light through the hair (hair_through).
float3 hair_surroundings(HairSurface h,float3 v,float skyVisibility)
{
    float3 l=v-2*dot(h.t,v)*h.t,unused=0;
    float roughness=lerp(.45,.8,saturate(hairShading.w));
    float3 reflected=surroundings(h.world,h.n,l,roughness,unused,cloudReflection.x);
    return min(reflected,10)*skyVisibility*h.sheen*h.fade*hairMore.x*(.15*h.shine+.08*exp(-h.sigma*3.2))+hair_through(h,v);
}
// Where no map says, light from behind a strand that faces away from it has the head to pass.
float hair_behind(HairSurface h,float3 l) {return saturate(1.2+1.4*dot(h.n,l));}
// What reaches a strand from a light (`reach`) and comes through to it from behind (`behind`): from the shadow map
// (`mapped`, hair_sun_through) or, without one, the surface's own `visibility` and which way it faces. Where the
// light has a hair depth tile (`path`, hair_opacity) that gives them both, with whatever else the map has between.
// For dual scattering the same, and what comes scattered on: without a map or a tile, a strand turned from the light
// is taken to have hair between, more the further it turns (`Light depth` scaling it as it does the maps).
HairReach hair_shares(HairSurface h,float3 l,float3 absorbed,float visibility,float2 mapped,float3 mappedGlobal,float mappedFibres,HairPath path)
{
    // `rim` (styled): light for the rim goes four times as deep into hair as direct light does, the fourth root of its
    // share. At twice, the root, a ponytail's few cards passed none of it, and a low sun behind hair lit a little of
    // the bottom of its outline and no more (2026-12-20). None through a head or a body: where the strand is on a
    // head, by where that head and its body are (hair_way), a shadow map's more than 20 to 40 cm between being
    // something else's shadow; elsewhere a map's more than 6 to 12 cm between is one. Without a map or a tile, on a
    // head, by the hair on the way as hair_way has it.
    float reach,behind,direct,fibres,rim;float3 global;
    bool headed=hairStyle.x!=0 && h.head>=0;float2 way=1;
    [branch] if(headed)way=hair_way(h,l);
    if(mapped.x<0) {
        reach=visibility;behind=visibility*hair_behind(h,l);
        fibres=3*saturate(.3-dot(h.n,l))*hair_carry();
        direct=behind*exp(-fibres);global=behind*exp(-fibres*absorbed);rim=headed ? visibility*way.x*way.y : behind*exp(-.5*fibres);
    } else {
        reach=max(visibility,mapped.x);behind=mapped.x;direct=reach;global=max(mappedGlobal,reach);fibres=mappedFibres;
        float between=mappedFibres*hairLight.y;
        rim=max(visibility,sqrt(sqrt(mapped.x))*(headed ? way.x*(1-smoothstep(.2,.4,between)) : 1-smoothstep(.06,.12,between)));
    }
    float foreign=mapped.x<0 ? 1 : mapped.y,measured=path.direct*foreign;
    HairReach r;r.rim=lerp(rim,sqrt(sqrt(max(path.direct,0))*foreign)*way.x,path.coverage);
    r.lit=lerp(reach,measured,path.coverage);r.through=lerp(behind,measured,path.coverage);
    r.direct=lerp(direct,measured,path.coverage);r.global=lerp(global,path.global*foreign,path.coverage);r.fibres=lerp(fibres,path.fibres,path.coverage);
    return r;
}
// Colours what reaches a strand by the fibres it passed (hair_tone), below Multiple scattering 1, and returns the share
// of the face's own diffuse light that takes: `tone`.
void hair_colour(HairSurface h,inout HairReach r,out float3 tone)
{
    float reach=r.lit.x;
    float3 reachTone=lerp(hair_tone(h,reach),1,h.scattering);tone=lerp(1,reachTone,h.fade);
    r.lit=reach*reachTone;r.through=r.through.x*lerp(hair_tone(h,r.through.x),1,h.scattering);
}
// The sun on hair seen from `v` whose shadow maps give it `visibility`, per unit of its colour. `visibility`, which
// its diffuse light takes, becomes what reaches the strand, and `tone` the colour that took.
float3 hair_sun(HairSurface h,float3 shadowPosition,float3 v,inout float visibility,out float3 tone)
{
    HairFibre f=hair_fibre(h,hair_cos_d(h,v,sunDirection.xyz));float3 absorbed=1-f.forward;
    HairPath path=hair_no_path();
    if(h.subject && hairDepths[0].w>0)path=hair_opacity(0,hair_lookup(h,sunDirection.xyz),absorbed*hair_carry());
    float3 mappedGlobal=1;float mappedFibres=0;float2 mapped=-1;
    if(h.near)mapped=hair_sun_through(shadowPosition,hairLight.y,path.inside,absorbed,mappedGlobal,mappedFibres);
    HairReach r=hair_shares(h,sunDirection.xyz,absorbed,visibility,mapped,mappedGlobal,mappedFibres,path);
    visibility=lerp(visibility,r.lit.x,h.fade);
    hair_colour(h,r,tone);
    return hair_light(h,v,sunDirection.xyz,f,r);
}
// Local light `index` from `l` on hair, per unit of its radiance. `shadow`, the share of its direct light that reaches
// the face, becomes what reaches it, and `tone` the colour that took.
float3 hair_local(HairSurface h,uint index,float3 world,float3 v,float3 l,inout float shadow,out float3 tone)
{
    HairFibre f=hair_fibre(h,hair_cos_d(h,v,l));float3 absorbed=1-f.forward;
    uint t=h.subject ? hair_tile(index) : 9;
    HairPath path=hair_no_path();
    if(t<9)path=hair_opacity(t,hair_lookup(h,l),absorbed*hair_carry());
    float3 mappedGlobal=1;float mappedFibres=0;float2 mapped=-1;
    if(h.near)mapped=hair_projector_through(index,world,hairLight.y,path.inside,absorbed,mappedGlobal,mappedFibres);
    HairReach r=hair_shares(h,l,absorbed,shadow,mapped,mappedGlobal,mappedFibres,path);
    shadow=lerp(shadow,r.lit.x,h.fade);
    hair_colour(h,r,tone);
    return hair_light(h,v,l,f,r);
}
float4 shade(VertexOut input,bool front,float skyVisibility,bool softShadows,out SkinSurface skin)
{
    skin=(SkinSurface)0;
#ifdef PRISM_INDIRECT
    DrawRecord draw=drawRecords[input.draw_record];
    ObjectValues object=objectRecords[draw.info.x];
    MaterialValues material=load_material(input.draw_record);
    float4 tint=object.tint*draw.faceTint;
#endif
    // Eye-relative position for anything that needs the surface exactly: the view vector,
    // screen-space derivatives and shadow lookups. `input.world` becomes the world position
    // for the lights, probes and textures that are placed in world coordinates.
    float3 relative=input.world,shadowPosition=relative+(cameraPosition.xyz-shadowCamera.xyz);
    // The normal of the face itself, towards the viewer, whatever its vertices' normals say.
    float3 faceNormal=cross(ddx(relative),ddy(relative));
    faceNormal=safe_normalize(dot(faceNormal,relative)>0 ? -faceNormal : faceNormal,input.normal*(front ? 1 : -1));
    // Light found on screen in the previous frame. Only the main view's opaque faces, which are the ones
    // shaded with soft shadows, can find themselves there. `bounce` joins ambient light after its occlusion.
    float3 bounce=0;float2 screenUv=0;bool reflectsScreen=false;
    [branch] if(softShadows && (screenEye.w>0 || screenReflect.x>0)) {
        [branch] if(screen_place(relative,screenUv)) {
            [branch] if(screenEye.w>0) {
                bounce=screenBounce.SampleLevel(projectorSampler,screenUv,0).rgb*screenEye.w;
                screenFound=bounce;screenBounced=true;
            }
            reflectsScreen=screenReflect.x>0;
        }
    }
    input.world+=cameraPosition.xyz;
    // The sun's light under the water, as a share of what reaches it (water_caustics); the depth dims all of it (surface_haze).
    float caustic=water_caustics(input.world,max(length(ddx(relative)),length(ddy(relative))));
    if(waterClip.y!=0) {
        float side=input.world.y-waterClip.x;
        if(waterClip.y<0 ? side>=0 : side<0)discard;
    }
    if (materialFlags.x==5) {
        float4 cached=SAMPLE_BASE(input.uv);
        // Filter premultiplied linear HDR, then undo premultiplication for the scene blend state.
        if(rotationFlags.w>=0) clip(cached.a-.995);
        else {clip(cached.a-1e-5);if(cached.a>=.995)discard;}
        return float4(cached.rgb/max(cached.a,1e-5)*tint.rgb,rotationFlags.w>=0 ? 1 : cached.a); // black for RLV's silhouettes
    }
    if (materialFlags.x==3) {
        float2 uv=input.world.xz/12;
        float3 a=SAMPLE_BASE(uv).rgb,b=SAMPLE_NORMAL(uv).rgb,c=SAMPLE_ORM(uv).rgb,d=SAMPLE_EMISSIVE(uv).rgb;
        float blend=clamp(input.uv.x,0,3);
        float3 albedo=lerp(lerp(a,b,saturate(blend)),lerp(c,d,saturate(blend-2)),saturate(blend-1));
        if ((materialFlags.w & 15u)==0) albedo=float3(.28,.25,.20);
        float3 n=safe_normalize(input.normal,float3(0,1,0));shadedNormal=n;
        if (lightFlags.x==0) return float4(albedo*(.38+.62*saturate(dot(n,normalize(float3(-.5,1,-.35))))),1);
        float visibility=sun_light(shadowPosition,n,faceNormal,input.position.xy,relative,softShadows);
        float3 lit=albedo*(occluded_sky(diffuse_sky(n),skyVisibility,albedo)+sunColor.rgb*saturate(dot(n,sunDirection.xyz))*visibility*caustic);
        // Under a classic sky, terrain is lit as legacy materials are (the legacy branch of the lit path below), but for its
        // shadow, which takes a share of the light. Second Life's is the lesser of the two, which on level ground under
        // a low sun leaves out every shadow lighter than the sun's height: thin and far ones broke up or went missing.
        if(classic_sky())lit=albedo*classic_mix(atmosphere_amblit(n),skyVisibility,albedo,
            to_srgb((pow(saturate(dot(n,sunDirection.xyz)),1.2)*visibility*caustic).xxx)*atmosphereSunlit.rgb*1.35*.7);
        lit+=albedo*bounce;
        uint4 lightMask=local_light_mask(input.world);
        for (uint i=next_local_light(lightMask);i<128;i=next_local_light(lightMask)) {
            float3 l,radiance; float ambiance,shadow;
            if (local_light(i,input.world,n,l,radiance,ambiance,shadow,false,softShadows)) lit+=albedo*radiance*(saturate(dot(n,l))*shadow+ambiance);
        }
        // The region's haze toward the eye, as on every other lit surface.
        return float4(safe_hdr(surface_haze(lit*(classic_sky() ? 1.1 : 1),relative,cameraPosition.xyz)),1);
    }
    if (materialFlags.x==0) {
        // The standalone fixture path retains its original behavior.
        float2 uv=fixture_uv(input.uv,material);
        float4 color=SAMPLE_BASE(uv)*tint;
        if (rotationFlags.w>=0) clip(color.a-rotationFlags.w);
        float3 albedo=from_srgb(color.rgb),n=safe_normalize(input.normal,float3(0,1,0));shadedNormal=n;
        if (lightFlags.x==0) {
            float light=.38+.62*saturate(dot(n,normalize(float3(-.5,1,-.35))));
            return float4(albedo*lerp(light,1,rotationFlags.z),color.a);
        }
        if (rotationFlags.z>0) return float4(safe_hdr(albedo),saturate(color.a));
        float3 lit=albedo*(occluded_sky(diffuse_sky(n),skyVisibility,albedo)+bounce+sunColor.rgb*saturate(dot(n,sunDirection.xyz))*sun_light(shadowPosition,n,faceNormal,input.position.xy,relative,softShadows));
        uint4 lightMask=local_light_mask(input.world);
        for (uint i=next_local_light(lightMask);i<128;i=next_local_light(lightMask)) {
            float3 l,radiance; float ambiance,shadow;
            if (local_light(i,input.world,n,l,radiance,ambiance,shadow,false,softShadows))
                lit+=albedo*radiance*(saturate(dot(n,l))*shadow+ambiance);
        }
        return float4(safe_hdr(lit),saturate(color.a));
    }
    bool terrain=materialFlags.x==4,pbr=materialFlags.x==2 || terrain;
    // Legacy materials are single-sided. PBR can explicitly opt into both
    // sides; the standalone terrain/fixture path above remains two-sided.
    bool reject_face=!terrain && (materialFlags.w & 128u)==0 && !front;
#ifdef PRISM_OIT
    // The lists' faces (ps_oit, ps_oit_depth) drop a rejected back face before reading any map, as Second Life
    // culls them: half of what a single-sided shell around the camera rasterizes. A triangle faces one way, so
    // its quads leave whole.
    [branch] if(reject_face) {discard;return 0;}
#else
    // So do the other views' (2026-12-04): the main view's opaque pipelines rasterize both sides, and a back face
    // drawn before the front of its object was lit, soft shadow and all, and then dropped. The agent switch
    // debug.reject_early false (atmosphereGlow.w, bit 2) lights it first again for a comparison.
    [branch] if(reject_face && (uint(atmosphereGlow.w)&2u)==0) {discard;return 0;}
#endif
    float3 n=safe_normalize(input.normal,float3(0,1,0));
    // The rez effect (rez_surface): the base map still loading, or arriving. A sharper image of a map already
    // shown eases in from the smaller one, sampled coarser at first; Refine brings a map in from its average colour.
    uint rezStyle=terrain ? 0 : uint(rezEffect.x);
    bool rezPending=rezStyle!=0 && (materialFlags.w & 1024u)!=0;
    float rezProgress=1,rezBias=0,rezWidth=length(fwidth(relative));
    [branch] if(rezStyle!=0 && (materialFlags.w & 1u)!=0) {
#ifdef PRISM_INDIRECT
        float2 arrival=rez_arrival(material,draw.maps0.x);
#else
        float2 arrival=rez_arrival(material,0);
#endif
        float t=saturate((rezEffect.w-arrival.x)/max(rezEffect.y,.05)),rest=(1-t)*(1-t);
        rezBias=arrival.y!=0 ? 2*rest : rezStyle==3 ? 7*rest : 0;
        if(arrival.y==0)rezProgress=t;
    }
    float4 tex=(materialFlags.w & 1u)!=0 ? SAMPLE_BASE_BIAS(map_uv(input.uv,0,material),rezBias) : float4(1,1,1,1);
    float3 rezLight=0;
    [branch] if(rezPending || rezProgress<1)tex=rez_surface(tex,rezStyle,rezPending,rezProgress,input.world,n,relative,rezWidth,material,rezLight);
    float4 factor=baseColor;
    if (!pbr) factor.rgb=from_srgb(factor.rgb);
    float4 albedo=tex*factor;
    float alpha=albedo.a;
    if (pbr && materialFlags.y==1) alpha=1;
    bool reject_alpha=reject_material_alpha(tex.a,albedo.a,pbr,material);
    if (!pbr && (materialFlags.y==1 || materialFlags.y==2 || materialFlags.y==4)) alpha=factor.a;
#ifdef PRISM_OIT
    // A clear fragment adds nothing to the lists (oit_store drops it after it is lit). Where a whole quad is clear
    // it leaves before the lighting, as Second Life drops clear fragments before it lights them. Not while Show
    // Transparent or the skin view draws clear faces. The fine derivatives are zero and their cross derivative too
    // only where all four lanes agree, so a quad leaves whole and the derivatives later on stay sound.
    float clear=!(saturate(alpha*tint.a)>1./1024) && debugView.x==0 && debugView.z==0 ? 1 : 0;
    [branch] if(clear>0 && ddx_fine(clear)==0 && ddy_fine(clear)==0 && ddx_fine(ddy_fine(clear))==0) {discard;return 0;}
#endif
    float gloss=legacyFactors.x;
    if ((materialFlags.w & 2u)!=0) {
        float2 normal_uv=map_uv(input.uv,1,material);
        float4 encoded=SAMPLE_NORMAL(normal_uv);
        float3 mapped=encoded.xyz*2-1;
        if (pbr) mapped.xy*=pbrFactors.z; else gloss*=encoded.a;
        n=mapped_normal(n,relative,normal_uv,input.uv,safe_normalize(mapped,float3(0,0,1)),pbr,material);
    }
    if (pbr && !terrain && !front) n=-n;
    // Hair (hair_surface): which way its strands run, and how much brighter this texel is than the texture around it.
    bool hair=(materialFlags.w & 8192u)!=0 && hairShading.x!=0 && !terrain && (materialFlags.w & 64u)==0;
    float3 hairDirection=0;float4 hairStreak=float4(0,1,0,1);float hairStrand=1;int hairHead=-1;
    if (hair) {
        float2 baseUv=map_uv(input.uv,0,material);
        hairDirection=hair_direction(relative,baseUv,n,safe_normalize(input.normal,n),(materialFlags.w & 16384u)!=0);
        if (hairStyle.x!=0 && hairStyle.y>0) hairStreak=hair_streaks(baseUv,(materialFlags.w & 16384u)!=0);
        if (hairLight.z>0 && (materialFlags.w & 1u)!=0) {
            float around=dot(SAMPLE_BASE_BIAS(baseUv,rezBias+3).rgb,float3(.2126,.7152,.0722));
            hairStrand=(dot(tex.rgb,float3(.2126,.7152,.0722))+.005)/(around+.005);
        }
        // Each card faces its own way, and lit by its own normal the hair is a patchwork of them: it is lit as a volume
        // instead, the normal turned (hairMore.y) toward outward from the head it is on.
        float3 outward;hairHead=hair_volume(input.world,outward);
        if(hairHead>=0 && hairMore.y>0)n=safe_normalize(lerp(n,outward,hairMore.y),n);
    }
    // Sample every map before any per-pixel rejection so implicit derivatives
    // are available for filtering at masked edges.
    float3 orm=1,emissionMap=1;
    float occlusion=1;
    float4 specular=float4(1,1,1,1);
    if (pbr) {
        if ((materialFlags.w & 4u)!=0) orm=SAMPLE_ORM(map_uv(input.uv,2,material)).rgb;
        if ((materialFlags.w & 16u)!=0) occlusion=SAMPLE_OCCLUSION(map_uv(input.uv,4,material)).r;
        if ((materialFlags.w & 8u)!=0) emissionMap=SAMPLE_EMISSIVE(map_uv(input.uv,3,material)).rgb;
    } else if ((materialFlags.w & 32u)!=0) specular=SAMPLE_SPECULAR(map_uv(input.uv,5,material));
    float metallic=saturate(pbrFactors.x*orm.b),roughness=saturate(pbrFactors.y*orm.g);
    float3 emission=emissiveStrength.rgb*emissiveStrength.w*emissionMap+rezLight;
    occlusion=lerp(1,occlusion,pbrFactors.w);
    if (terrain) {
        TerrainSample ground=terrain_pbr(input.world,input.normal,input.uv.x,materialFlags.z);
        albedo=ground.color; alpha=1; n=ground.shadingNormal*(front ? 1 : -1);
        metallic=ground.metal; roughness=saturate(ground.rough); occlusion=ground.occlusionValue; emission=ground.emission;
        reject_alpha=ground.color.a<ground.cutoff;
    }
    shadedNormal=n;
#ifndef PRISM_OIT
    // Where a whole quad is rejected (the cut-out part of a masked leaf, mostly) it leaves before the lighting, as
    // a clear quad of the lists does above; the lanes of a quad that is partly kept go on, so the derivatives
    // later on stay sound. Quad reads in uniform flow, not derivatives (quad_all). debug.reject_early as above.
    uint rejected=reject_face || reject_alpha ? 1 : 0;
    bool quadRejected=(rejected&QuadReadAcrossX(rejected)&QuadReadAcrossY(rejected)&QuadReadAcrossDiagonal(rejected))!=0;
    [branch] if(quadRejected && (uint(atmosphereGlow.w)&2u)==0) {discard;return 0;}
#endif
    if (reject_face || reject_alpha) discard;
    float3 light=normalize(float3(-.5,1,-.35));
    float3 view=safe_normalize(-relative,n);
    float3 halfVector=safe_normalize(light+view,n);
    float nl=saturate(dot(n,light)),nv=max(saturate(dot(n,view)),.001);
    float nh=saturate(dot(n,halfVector)),vh=saturate(dot(view,halfVector));
    float3 color;
    if (lightFlags.x!=0) {
        // Skin fades out with distance: far away its scattering is smaller than a pixel.
        float skinFade=(materialFlags.w & 512u)!=0 && skinScatter.w!=0 && !terrain ?
            saturate((skinAmount.z-length(relative))/max(.25*skinAmount.z,1e-3)) : 0;
        // Light arriving at the far side, and the share of it that comes through.
        float3 smoothNormal=safe_normalize(input.normal,float3(0,1,0))*(front ? 1 : -1);
        float3 through=skinFade>0 && input.thickness>0 ? skinAmount.y*skinFade*skin_transmittance(input.thickness) : 0;
        bool transmits=any(through>1e-4);
        // Hair fades out with distance too, into the face as it was drawn. Its light is worked out in the fibre's own
        // colour, the face's tint and all, and `hairAdd` is divided by that tint so the colour's multiply below keeps it.
        float hairFade=hair ? saturate((hairShading.y-length(relative))/max(.25*hairShading.y,1e-3)) : 0;
        HairSurface hairSurface=(HairSurface)0;float3 hairAdd=0;
        if(hairFade>0) {
            hairSurface=hair_surface(hairDirection,n,albedo.rgb*tint.rgb,hairFade,hairStrand,length(relative)<.5*hairShading.y,
                                     input.world,faceNormal,hairHead>=0 && hairHead==int(hairCounts.y),hairStreak,tex.a);
            hair_place(hairSurface,hairHead,view);
        }
        // The share of a light's diffuse light on the face that hair keeps: dual scattering is the rest (hair_light).
        float3 hairTone=1;float hairKeep=1-hairSurface.scattering*hairFade;
        if (pbr) {
            roughness=lerp(roughness,1,hairFade);
            float3 f0=lerp(.04.xxx,albedo.rgb,metallic);
            float2 brdf=brdfLut.SampleLevel(projectorSampler,float2(clamp(abs(dot(n,view)),.001,1),roughness),0);
            float3 specular_weight=f0*brdf.x+brdf.y;
            float3 ambient=diffuse_sky(n),reflected=surroundings(input.world,n,reflect(-view,n),roughness,ambient,cloudReflection.x);
            ambient=occluded_sky(ambient,skyVisibility,albedo.rgb);reflected*=specular_occlusion(nv,skyVisibility,roughness);
            ambient+=bounce;
            [branch] if(reflectsScreen && roughness<screenReflect.y) {float4 seen=screen_reflection(screenUv,roughness);reflected=lerp(reflected,seen.rgb,seen.a);}
            color=(albedo.rgb*.96*(1-metallic)*ambient+specular_weight*reflected)*occlusion;
            float sunVisibility=sun_light(shadowPosition,smoothNormal,faceNormal,input.position.xy,relative,softShadows);
            [branch] if(hairFade>0) {
                hairAdd+=(3/3.14159265)*hair_sun(hairSurface,shadowPosition,view,sunVisibility,hairTone)*sunColor.rgb*caustic;
                hairAdd+=hair_surroundings(hairSurface,view,skyVisibility);
            }
            sunVisibility*=caustic;
            float3 lightDiffuse;
            color+=3*pbr_direct(n,view,sunDirection.xyz,albedo.rgb,metallic,roughness,lightDiffuse)*sunColor.rgb*sunVisibility;
            float3 diffuseColor=albedo.rgb*.96*(1-metallic),classicLight=0;
            if(classic_sky()) {
                // Second Life's classic recombination (deferredUtil.glsl's pbrBaseLight): ambient and
                // sun are mixed in sRGB; only the specular reflection of the surroundings is kept as is.
                float nl;float3 unusedDiffuse,terms=pbr_terms(n,view,sunDirection.xyz,albedo.rgb,metallic,roughness,nl,unusedDiffuse);
                float3 ambientLight=(classic_mix(atmosphere_amblit(n),skyVisibility,albedo.rgb,0)+bounce)*albedo.rgb*.96*(1-metallic);
                float3 sunShare=from_srgb(to_srgb(min(pow(nl,1.2),sunVisibility).xxx)*atmosphereSunlit.rgb*1.35*.7)*3.14159265;
                float3 sunLight=clamp(sunShare*terms*sunVisibility,0,10)*hairKeep;
                color=from_srgb(to_srgb(ambientLight)+to_srgb(sunLight)*1.1)+specular_weight*reflected*occlusion;
                // The same mix without the sun's specular share, per unit of diffuse colour, for skin diffusion.
                float3 sunDiffuse=clamp(sunShare*(unusedDiffuse/nl)*diffuseColor*sunVisibility,0,10);
                classicLight=from_srgb(to_srgb(ambientLight)+to_srgb(sunDiffuse)*1.1)/max(diffuseColor,1e-3);
            }
            // The sun's diffuse light on hair: the share it keeps (the classic mix kept it already), in the colour it
            // took on the way (hair_tone).
            [branch] if(hairFade>0)color+=3*lightDiffuse*diffuseColor*sunColor.rgb*sunVisibility*(classic_sky() ? (hairTone-1)*hairKeep : hairTone*hairKeep-1);
            // `irradiance` is the diffuse light on this side, `back` what reaches the far side.
            float3 irradiance=classic_sky() ? classicLight : ambient*occlusion+3*lightDiffuse*sunColor.rgb*sunVisibility,back=ambient*occlusion*input.open;
            if(transmits)back+=(3/3.14159265)*skin_back(smoothNormal,sunDirection.xyz)*sunColor.rgb*
                sun_visibility(shadowPosition-smoothNormal*(input.thickness+.01),-smoothNormal);
            uint4 lightMask=local_light_mask(input.world);
            for (uint i=next_local_light(lightMask);i<128;i=next_local_light(lightMask)) {
                float3 l,radiance,direct; float ambiance,shadow;
                if (local_light_direct(i,input.world,n,l,radiance,ambiance,shadow,true,softShadows,direct)) {
                    float scale=materialFlags.y==3 ? 3 : 3.25;
                    color+=scale*pbr_direct(n,view,l,albedo.rgb,metallic,roughness,lightDiffuse)*radiance;
                    [branch] if(hairFade>0) {
                        float raised=shadow;float3 localTone;
                        hairAdd+=(scale/3.14159265)*hair_local(hairSurface,i,input.world,view,l,raised,localTone)*direct;
                        color+=scale*lightDiffuse*diffuseColor*(raised*localTone*hairKeep-shadow)*direct;
                    }
                    irradiance+=scale*lightDiffuse*radiance;
                    back+=(scale/3.14159265)*skin_back(smoothNormal,l)*radiance*input.open;
                }
            }
            color+=diffuseColor*through*back+hairAdd/max(tint.rgb,.02);
            // Under a classic sky the colour is brightened 1.1 times below, so the light skin diffusion spreads is too.
            skin.irradiance=(irradiance+through*back)*(classic_sky() ? 1.1 : 1);skin.albedo=diffuseColor*tint.rgb;skin.amount=skinAmount.x*skinFade;
            color+=emission;
        } else {
            float3 specular_color=specular.rgb*from_srgb(legacySpecular.rgb);
            gloss*=1-hairFade;
            float legacy_roughness=1-saturate(gloss);
            float3 reflection=reflect(-view,n);
            float facing=1-saturate(dot(n,view));
            // Gloss and the older environment channel are independent. The
            // normal-map alpha controls gloss, while specular-map alpha controls
            // the additional legacy environment intensity.
            float3 ambient=diffuse_sky(n),reflected=surroundings(input.world,n,reflection,legacy_roughness,ambient,cloudReflection.x);
            ambient=occluded_sky(ambient,skyVisibility,albedo.rgb);reflected*=specular_occlusion(nv,skyVisibility,legacy_roughness);
            ambient+=bounce;
            [branch] if(reflectsScreen && legacy_roughness<screenReflect.y) {float4 seen=screen_reflection(screenUv,legacy_roughness);reflected=lerp(reflected,seen.rgb,seen.a);}
            color=albedo.rgb*ambient;
            // A face turned from the sun takes none of its light whatever its shadow says (every use of `visibility`
            // below is zero there), so it does not look for one. Hair does: light comes through it. The agent switch
            // debug.sun_skip false (atmosphereGlow.w, bit 4) looks anyway for a comparison.
            float visibility=0;
            [branch] if(dot(n,sunDirection.xyz)>0 || hairFade>0 || (uint(atmosphereGlow.w)&4u)!=0)
                visibility=sun_light(shadowPosition,smoothNormal,faceNormal,input.position.xy,relative,softShadows);
            [branch] if(hairFade>0) {
                hairAdd+=hair_sun(hairSurface,shadowPosition,view,visibility,hairTone)*sunColor.rgb*caustic;
                hairAdd+=hair_surroundings(hairSurface,view,skyVisibility);
            }
            color+=(albedo.rgb*min(saturate(dot(n,sunDirection.xyz)),visibility)+
                legacy_highlight(n,view,sunDirection.xyz,specular_color,gloss)*visibility)*sunColor.rgb*caustic;
            float3 classicLight=0;
            if(classic_sky()) {
                // Second Life's classic recombination (softenLightF.glsl): ambient and sun are mixed in sRGB,
                // and the probes give no ambient light, only reflections.
                float sunShare=min(pow(saturate(dot(n,sunDirection.xyz)),1.2),visibility)*caustic*hairKeep;
                classicLight=classic_mix(atmosphere_amblit(n),skyVisibility,albedo.rgb,to_srgb(sunShare.xxx)*atmosphereSunlit.rgb*1.35*.7)+bounce;
                color=albedo.rgb*classicLight+legacy_highlight(n,view,sunDirection.xyz,specular_color,gloss)*visibility*caustic*sunColor.rgb;
            }
            [branch] if(hairFade>0)color+=albedo.rgb*min(saturate(dot(n,sunDirection.xyz)),visibility)*sunColor.rgb*caustic*
                (classic_sky() ? (hairTone-1)*hairKeep : hairTone*hairKeep-1);
            // `irradiance` is the diffuse light on this side, `back` what reaches the far side. Under a
            // classic sky it is the light the colour was mixed from, so skin diffusion only moves light.
            float3 irradiance=classic_sky() ? classicLight : ambient+min(saturate(dot(n,sunDirection.xyz)),visibility)*caustic*sunColor.rgb,back=ambient*input.open;
            if(transmits)back+=skin_back(smoothNormal,sunDirection.xyz)*sunColor.rgb*
                sun_visibility(shadowPosition-smoothNormal*(input.thickness+.01),-smoothNormal);
            // SL's legacy gloss reflection uses its own Fresnel curve and energy attenuation.
            float gloss_fresnel=max(facing,.3);
            color+=min(reflected,10)*specular_color*(.25*gloss*gloss_fresnel*gloss_fresnel)*max(1-color,0);
            uint4 lightMask=local_light_mask(input.world,true);
            for (uint i=next_local_light(lightMask);i<128;i=next_local_light(lightMask)) {
                float3 l,radiance; float ambiance,shadow;
                if (local_light(i,input.world,n,l,radiance,ambiance,shadow,false,softShadows)) {
                    float3 localTone=1;
                    [branch] if(hairFade>0)hairAdd+=hair_local(hairSurface,i,input.world,view,l,shadow,localTone)*radiance;
                    float3 highlight=legacy_highlight(n,view,l,specular_color,gloss)*radiance;
                    if(localLights[i].projector.z>0)highlight=saturate(highlight);
                    color+=albedo.rgb*(saturate(dot(n,l))*shadow*localTone*hairKeep+ambiance)*radiance+highlight*shadow;
                    irradiance+=(saturate(dot(n,l))*shadow+ambiance)*radiance;
                    back+=skin_back(smoothNormal,l)*radiance*shadow*input.open;
                }
            }
            color+=albedo.rgb*through*back+hairAdd/max(tint.rgb,.02);
            float environment=saturate(legacyFactors.y*specular.a);
            // The environment and emissive mask below each replace a share of the lit colour.
            skin.irradiance=(irradiance+through*back)*(classic_sky() ? 1.1 : 1);
            skin.albedo=albedo.rgb*tint.rgb*((1-environment)*(materialFlags.y==4 ? 1-tex.a : 1));
            skin.amount=(materialFlags.w & 64u)!=0 ? 0 : skinAmount.x*skinFade;
            if(environment>0) {
                float3 unused_ambient=ambient,sharp=surroundings(input.world,n,reflection,0,unused_ambient,cloudReflection.x);
                [branch] if(reflectsScreen) {float4 seen=screen_reflection(screenUv,0);sharp=lerp(sharp,seen.rgb,seen.a);}
                float environment_fresnel=min(facing*facing+environment,1);
                color=lerp(color,sharp*(.5*environment*environment_fresnel),environment);
            }
            if ((materialFlags.w & 64u)!=0) color=albedo.rgb;
            if (materialFlags.y==4) color=lerp(color,albedo.rgb,tex.a);
            color+=rezLight;
        }
        // Face glow is not added here: the main view passes it on as an amount (surface_glow below).
        // Classic skies brighten the result 1.1 times (softenLightF.glsl); then the haze toward the eye.
        color=surface_haze(color*tint.rgb*(classic_sky() ? 1.1 : 1),relative,cameraPosition.xyz);
        // The light skin diffusion spreads is dimmed as the colour was. Left whole, it took more red from lit skin under
        // the water than the water had left there: the skin turned blue where light fell on it.
        skin.irradiance*=hazeThrough;
        return float4(safe_hdr(color),saturate(alpha*tint.a));
    }
    if (pbr) {
        float a=roughness*roughness,a2=a*a;
        float denominator=nh*nh*(a2-1)+1;
        float distribution=a2/(3.14159265*max(denominator*denominator,1e-6));
        float k=(roughness+1)*(roughness+1)/8;
        float geometry=(nl/(nl*(1-k)+k))*(nv/(nv*(1-k)+k));
        float3 f0=lerp(.04.xxx,albedo.rgb,metallic);
        float3 fresnel=f0+(1-f0)*pow(1-vh,5);
        float3 spec=distribution*geometry*fresnel/max(4*nl*nv,.001);
        float3 diffuse=(1-fresnel)*(1-metallic)*albedo.rgb/3.14159265;
        color=.38*albedo.rgb*occlusion+3.14159265*.62*(diffuse+spec)*nl;
        color+=emission;
    } else {
        float exponent=lerp(1,255,saturate(gloss));
        float3 highlight=specular.rgb*from_srgb(legacySpecular.rgb)*pow(nh,exponent)*nl*gloss;
        color=albedo.rgb*(.38+.62*nl)+highlight+albedo.rgb*legacyFactors.y*specular.a;
        if ((materialFlags.w & 64u)!=0) color=albedo.rgb;
        if (materialFlags.y==4) color=lerp(color,albedo.rgb,tex.a);
        color+=rezLight;
    }
    color+=albedo.rgb*legacyFactors.w;
    return float4(color*tint.rgb,alpha*tint.a);
}
// The change skin diffusion made to the light on each skin pixel this frame, zero off skin
// (skin_diffusion.hlsl, ps_down). Blended faces are drawn after that pass: one shaded as skin, such
// as lipstick on a mesh head's lip layer, takes the change of the skin under it, as if it were part of it.
Texture2D<float4> skinChange : register(t48,space1);
// Settings > Skin > Show skin surfaces: every face shaded as skin is tinted, green where it shows a bake,
// magenta where it is a layer found over the head's skin, and orange where it is only skin because
// another face of its mesh shows a bake; as bright as it is lit so it reads in any light. A blended
// one shows over its whole face, so where a lip layer reaches is plain.
// Settings > Hair > Show hair surfaces: faces shaded as hair, blue, or amber where their strands run across the map.
float4 show_skin(VertexOut input,float4 color) {
    if(debugView.z==0 && debugView.w==0)return color;
#ifdef PRISM_INDIRECT
    MaterialValues material=load_material(input.draw_record);
#endif
    if(debugView.w!=0 && (materialFlags.w & 8192u)!=0) {
        const float level=max(max(max(color.r,color.g),color.b),.3);
        return float4(lerp(color.rgb,level*((materialFlags.w & 16384u)!=0 ? float3(1,.85,0) : float3(0,.6,1)),.6),color.a);
    }
    if(debugView.z==0 || (materialFlags.w & 512u)==0)return color;
    const float level=max(max(max(color.r,color.g),color.b),.3);
    const float3 tint=(materialFlags.w & 2048u)!=0 ? float3(1,0,1) : (materialFlags.w & 4096u)!=0 ? float3(1,.45,0) : float3(0,1,.35);
    return float4(lerp(color.rgb,level*tint,.6),max(color.a,.6));
}
float4 shade(VertexOut input,bool front,float skyVisibility,bool softShadows)
{
    SkinSurface skin;
    float4 color=shade(input,front,skyVisibility,softShadows,skin);
    [branch] if(skinAmount.w!=0 && skin.amount>0)color.rgb+=skin.albedo*skinChange.Load(int3(input.position.xy,0)).rgb;
    return show_skin(input,color);
}
float4 ps_main(VertexOut input,bool front : SV_IsFrontFace) : SV_Target {return shade(input,front,1,false);}

// Glow set on a face, 0 to 1. In the main view the alpha of the HDR scene target carries it: opaque
// faces write it here, blended faces through the transparency lists (oit_store), and bloom.hlsl
// spreads the pixel's colour by that amount. Nothing else reads that channel.
float surface_glow(VertexOut input) {
#ifdef PRISM_INDIRECT
    MaterialValues material=load_material(input.draw_record);
#endif
    return saturate(legacyFactors.w);
}
float4 ps_opaque(VertexOut input,bool front : SV_IsFrontFace) : SV_Target {
    return float4(shade(input,front,ambient_visibility(input.world),true).rgb,surface_glow(input));
}
// The main view's opaque faces also write the normal they were lit with (packed_normal), last of their targets.
struct NormalOutput {float4 color : SV_Target0; uint normal : SV_Target1;};
NormalOutput ps_opaque_normal(VertexOut input,bool front : SV_IsFrontFace) {
    NormalOutput result;
    result.color=float4(shade(input,front,ambient_visibility(input.world),true).rgb,surface_glow(input));
    result.normal=packed_normal();
    return result;
}
// With skin shading on, the main view's opaque faces also write what skin_diffusion.hlsl reads: the
// diffuse light on each pixel, and its diffuse colour with the share of the diffusion that applies
// there (zero where the face is not skin). The colour is stored as a square root, rounded down so
// that the pass never takes away more light than the face was given.
struct SkinTargets {float4 irradiance,surface;};
SkinTargets skin_targets(SkinSurface skin) {
    SkinTargets result;
    result.irradiance=float4(safe_hdr(skin.irradiance),0);
    result.surface=skin.amount>0 ? float4(floor(sqrt(saturate(skin.albedo))*255)/255,max(saturate(skin.amount),1./255)) : 0;
    return result;
}
struct SkinOutput {float4 color : SV_Target0; float4 irradiance : SV_Target1; float4 surface : SV_Target2; uint normal : SV_Target3;};
SkinOutput ps_opaque_skin(VertexOut input,bool front : SV_IsFrontFace) {
    SkinSurface skin;SkinOutput result;
    result.color=float4(show_skin(input,shade(input,front,ambient_visibility(input.world),true,skin)).rgb,surface_glow(input));
    SkinTargets targets=skin_targets(skin);
    result.irradiance=targets.irradiance;result.surface=targets.surface;result.normal=packed_normal();
    return result;
}

#ifdef PRISM_TAA
struct TemporalOutput {float4 color : SV_Target0; float4 motion : SV_Target1;};
// Screen movement since the last frame, the surface's previous depth, and full history weight.
float4 temporal_motion(VertexOut input) {
    float4 previous=input.previous;
    float2 uv=previous.xy/max(previous.w,.001)*float2(.5,-.5)+.5;
    // Accumulate subpixel samples on the same history grid when only the jitter changes.
    float2 currentUV=input.position.xy*inverseViewport-clipJitter*float2(.5,-.5);
    return float4(clamp(uv-currentUV,-1,1),max(0,previous.w),1);
}
struct TemporalNormalOutput {float4 color : SV_Target0; float4 motion : SV_Target1; uint normal : SV_Target2;};
TemporalNormalOutput ps_temporal(VertexOut input,bool front : SV_IsFrontFace) {
    TemporalNormalOutput result;materialBias=coarse_bias(input.position);
    result.color=float4(shade(input,front,ambient_visibility(input.world),true).rgb,surface_glow(input));
    result.motion=temporal_motion(input);result.normal=packed_normal();
    return result;
}
struct TemporalSkinOutput {float4 color : SV_Target0; float4 motion : SV_Target1; float4 irradiance : SV_Target2; float4 surface : SV_Target3; uint normal : SV_Target4;};
TemporalSkinOutput ps_temporal_skin(VertexOut input,bool front : SV_IsFrontFace) {
    SkinSurface skin;TemporalSkinOutput result;materialBias=coarse_bias(input.position);
    result.color=float4(show_skin(input,shade(input,front,ambient_visibility(input.world),true,skin)).rgb,surface_glow(input));
    result.motion=temporal_motion(input);
    SkinTargets targets=skin_targets(skin);
    result.irradiance=targets.irradiance;result.surface=targets.surface;result.normal=packed_normal();
    return result;
}
// Blended fragments leave the motion target as it is: they keep the history of what is behind
// them, and the resolve's neighbourhood bound removes whatever no longer fits.
TemporalOutput ps_temporal_blend(VertexOut input,bool front : SV_IsFrontFace) {
    TemporalOutput result;
    result.color=ps_main(input,front);
    result.motion=0;
    return result;
}
#endif

#ifdef PRISM_OIT
// Exact transparency for the main view: every blended fragment that passes the opaque depth test
// takes its pixel's next layer (oit.hlsli), and oit.hlsl composites each pixel's by depth.
#include "oit.hlsli"
RWTexture2D<uint> oitHeads : register(u0,space7);
RWStructuredBuffer<OitNode> oitNodes : register(u1,space7);
RWByteAddressBuffer oitCounts : register(u2,space7); // fragments offered; oit.hlsl adds what it found
RWTexture2D<uint> oitFar : register(u3,space7); // set where a fragment beyond the water is stored (oit.hlsl, OIT_FAR)
// The cover of all a pixel's fragments on the near side of the water (oit_cover): those stored, and those without a
// layer until 1/256 shows through (oit_tail). oit.hlsl takes the stored ones' away and puts the rest behind the layers.
// Cleared each fill.
RWTexture2D<uint> oitTail : register(u4,space7);
// Fainter than this, a fragment takes a layer only while half its pixel's are left: the faint backgrounds of
// layered textures (a willow's strands) would otherwise fill every layer and leave out what shows.
static const float oitFaint=1./64;
static const uint oitTailFull=8*oitCoverUnit; // 1/256 shows through
OitLayers oit_store_layers() {
    uint width,height,capacity,stride;oitHeads.GetDimensions(width,height);oitNodes.GetDimensions(capacity,stride);
    return oit_layers(width,height,capacity);
}
// Fragments offered, one add a wave.
void oit_offered(uint fragments) {uint total=WaveActiveSum(fragments),ignored;if(WaveIsFirstLane())oitCounts.InterlockedAdd(0,total,ignored);}
// The pixels a fragment covers: shaded once for a 2 x 2 block in a coarse tile (Renderer::draw, blend_coarse), its
// position is then the block's centre, a pixel corner, and the coverage has a bit for each of its pixels, x first,
// after the depth test ([earlydepthstencil]).
uint oit_pixels(VertexOut input,uint coverage,out uint2 origin) {
    bool coarse=frac(input.position.x)==0;
    origin=uint2(input.position.xy)-(coarse ? 1 : 0);
    return coarse ? coverage&15 : 1;
}
// A fragment without a layer: its cover added to its pixel's. Not for one beyond the water: the tail is the near side's.
void oit_tail(uint2 pixel,float alpha) {
    if(oitTail[pixel]>=oitTailFull)return;
    uint ignored;InterlockedAdd(oitTail[pixel],oit_cover(alpha),ignored);
}
// On the far side of the water when both sides share one fill (oit.hlsl).
bool oit_beyond(VertexOut input) {
    if(waterClip.z==0)return false;
#ifdef PRISM_INDIRECT
    float side=input.world.y+frameCamera.y-waterClip.x;
#else
    float side=input.world.y+cameraPosition.y-waterClip.x;
#endif
    return !(waterClip.z<0 ? side>=0 : side<0);
}
// The face's alpha as shade finds it, from the base map alone: no rez effect, no lighting.
float oit_alpha(VertexOut input,bool front) {
#ifdef PRISM_INDIRECT
    DrawRecord draw=drawRecords[input.draw_record];
    ObjectValues object=objectRecords[draw.info.x];
    MaterialValues material=load_material(input.draw_record);
    float4 tint=object.tint*draw.faceTint;
#endif
    if(materialFlags.x==0)return saturate(SAMPLE_BASE(fixture_uv(input.uv,material)).a*tint.a);
    if(materialFlags.x==3 || materialFlags.x>=4)return 1;
    bool pbr=materialFlags.x==2;
    if((materialFlags.w & 128u)==0 && !front)return 0;
    float textureAlpha=(materialFlags.w & 1u)!=0 ? SAMPLE_BASE(map_uv(input.uv,0,material)).a : 1,alpha=textureAlpha*baseColor.a;
    if(reject_material_alpha(textureAlpha,alpha,pbr,material))return 0;
    if(pbr && materialFlags.y==1)alpha=1;
    if(!pbr && (materialFlags.y==1 || materialFlags.y==2 || materialFlags.y==4))alpha=baseColor.a;
    return saturate(alpha*tint.a);
}
// Before lighting, a fragment that would only add cover to its pixels' tails, or nothing at all, leaves. The lists fill
// nearest object first (GpuVisibility::build, nearest_first), so what took their layers is nearer. Not in the debug views.
// Every layer of every pixel it covers is taken and 1/256 shows through at most: hidden, before its maps are read.
bool oit_hidden(VertexOut input,uint coverage) {
    if(debugView.x!=0 || debugView.z!=0)return false;
    uint2 origin;uint mask=oit_pixels(input,coverage,origin),layers=oit_store_layers().layers;
    for(;mask;mask&=mask-1) {
        uint2 pixel=origin+uint2(firstbitlow(mask)&1,firstbitlow(mask)>>1);
        if(oitHeads[pixel]<layers || oitTail[pixel]<oitTailFull)return false;
    }
    return true;
}
// No layer for it in any pixel it covers (all taken, or it is faint and half are), or clear, as oit_store would drop it.
bool oit_tail_only(VertexOut input,float alpha,uint coverage) {
    if(debugView.x!=0 || debugView.z!=0)return false;
    if(!(alpha>1./1024))return true;
    uint2 origin;uint mask=oit_pixels(input,coverage,origin),layers=oit_store_layers().layers;
    for(;mask;mask&=mask-1) {
        uint bit=firstbitlow(mask),count=oitHeads[origin+uint2(bit&1,bit>>1)];
        if(count<layers && (alpha>=oitFaint || count<layers/2))return false;
    }
    return true;
}
// The fragment leaves with its cover in its pixels' tails.
void oit_leave(VertexOut input,float alpha,uint coverage) {
    uint2 origin;uint mask=oit_pixels(input,coverage,origin);
    oit_offered(countbits(mask));
    if(alpha>1./1024 && !oit_beyond(input))for(;mask;mask&=mask-1) {uint bit=firstbitlow(mask);oit_tail(origin+uint2(bit&1,bit>>1),alpha);}
}
// Only where all four of a quad's lanes agree, as for a clear quad in shade: the derivatives of the lanes that go on
// to be lit stay sound. A lane that would have left is stored or put in the tail by oit_store after it is lit.
// Quad reads, not derivatives: those after a short-circuit && run in divergent flow, which is undefined.
bool quad_all(bool value) {uint flag=value ? 1 : 0;return (flag&QuadReadAcrossX(flag)&QuadReadAcrossY(flag)&QuadReadAcrossDiagonal(flag))!=0;}
bool oit_route(VertexOut input,bool front,uint coverage) {
    [branch] if(quad_all(oit_hidden(input,coverage))) {uint2 origin;oit_offered(countbits(oit_pixels(input,coverage,origin)));return true;}
    float alpha=oit_alpha(input,front);
    [branch] if(quad_all(oit_tail_only(input,alpha,coverage))) {oit_leave(input,alpha,coverage);return true;}
    return false;
}
void oit_store(VertexOut input,float4 color,uint coverage) {
    if(!(color.a>1./1024))return;
#ifdef PRISM_INDIRECT
    uint id=objectRecords[drawRecords[input.draw_record].info.x].visibility.w; // input ordinal
#else
    uint id=asuint(cameraPosition.w);
#endif
    // Each covered pixel gets a node of its own, in its next layer if it has one left.
    uint2 origin;uint mask=oit_pixels(input,coverage,origin);
    if(!mask)return;
    OitLayers layers=oit_store_layers();
    oit_offered(countbits(mask));
    color=float4(clamp(color.rgb,0,60000),saturate(color.a));
    uint cover=oit_cover(f16tof32(f32tof16(color.a))),ignored; // as oit.hlsl finds it from the node
    OitNode node;
    node.rg=f32tof16(color.r)|f32tof16(color.g)<<16;node.ba=f32tof16(color.b)|f32tof16(color.a)<<16;
    // input.world is already relative to the eye. The face's glow rides in the top byte of the id.
    node.depth=length(input.world);
    // Both sides of the water in one fill: the far side's fragments carry a negative depth, and oit.hlsl
    // composites them under the water's surface and the others over it.
    bool beyond=oit_beyond(input);
    if(beyond)node.depth=-node.depth;
    node.id=(id&0xffffff)|(uint(surface_glow(input)*255+.5)<<24);
#ifdef PRISM_TAA
    float4 moved=temporal_motion(input);
    node.motion=moved.z>0 ? f32tof16(moved.x)|f32tof16(moved.y)<<16 : oitUnknownMotion;
#else
    node.motion=0;
#endif
    for(;mask;mask&=mask-1) {
        uint bit=firstbitlow(mask),layer;uint2 pixel=origin+uint2(bit&1,bit>>1);
        if(color.a<oitFaint && oitHeads[pixel]>=layers.layers/2) {if(!beyond)oit_tail(pixel,color.a);continue;}
        InterlockedAdd(oitHeads[pixel],1,layer);
        if(layer>=layers.layers) {if(!beyond)oit_tail(pixel,color.a);continue;}
        oitNodes[oit_node(layers,pixel,layer)]=node;
        if(beyond)oitFar[pixel]=1;else InterlockedAdd(oitTail[pixel],cover,ignored);
    }
}
// Blended faces that are opaque where they are drawn hide everything behind them. This pass writes
// their depth into the transparency depth buffer so hidden fragments are neither shaded nor stored.
#ifdef PRISM_TAA
// They are surfaces as far as temporal antialiasing is concerned, so they also write their own motion.
float4 ps_oit_depth(VertexOut input,bool front : SV_IsFrontFace) : SV_Target1 {
    if(ps_main(input,front).a<.99)discard;
    return temporal_motion(input);
}
#else
void ps_oit_depth(VertexOut input,bool front : SV_IsFrontFace) {
    if(ps_main(input,front).a<.99)discard;
}
#endif
// Build > Show Transparent: every blended face shows red, as bright as it is lit so it reads in any light,
// fainter where it faces the eye and brighter toward its silhouette. Where nothing would be drawn at all
// (a fully transparent face, or texels with no alpha) slow diagonal stripes drift across it as well.
// A reflection probe's volume is blue and fainter, as it fills a room and is seen from inside too.
float4 show_transparent(VertexOut input,float4 color) {
    if(debugView.x==0)return color;
#ifdef PRISM_INDIRECT
    MaterialValues material=load_material(input.draw_record);
#endif
    const float3 n=safe_normalize(input.normal,float3(0,0,1)),v=safe_normalize(-input.world,n);
    const float rim=pow(1-saturate(abs(dot(n,v))),2.5);
    const float level=max(max(max(color.r,color.g),color.b),.6);
    if(color.a>=1./255) return float4(lerp(color.rgb,float3(level*(1+rim),0,0),.55+.4*rim),max(color.a,.35+.5*rim));
    // 14 pixel period, a third of it lit, moving about 5 pixels a second.
    const float phase=frac((input.position.x+input.position.y)/14-debugView.y*.35);
    const float stripe=1-smoothstep(0,.08,abs(phase-.5)-.15);
    if((materialFlags.w & 32768u)!=0) return float4(level*(1+.7*rim+.3*stripe)*float3(0,.55,1),.1+.5*rim+.1*stripe);
    return float4(float3(level*(1+.7*rim+.15*stripe),0,0),.25+.4*rim+.07*stripe);
}
// Depth is tested before shading, and fragments the material rejects write nothing after discard.
#ifdef PRISM_TAA
[earlydepthstencil]
TemporalOutput ps_oit(VertexOut input,bool front : SV_IsFrontFace,uint coverage : SV_Coverage) {
    if(oit_route(input,front,coverage)) {discard;return (TemporalOutput)0;}
    TemporalOutput result=ps_temporal_blend(input,front);
    result.color=show_transparent(input,result.color);
    oit_store(input,result.color,coverage);
    return result;
}
#else
[earlydepthstencil]
float4 ps_oit(VertexOut input,bool front : SV_IsFrontFace,uint coverage : SV_Coverage) : SV_Target {
    if(oit_route(input,front,coverage)) {discard;return 0;}
    float4 color=show_transparent(input,ps_main(input,front));
    oit_store(input,color,coverage);
    return color;
}
#endif
#endif

float4 ps_impostor_opaque(VertexOut input,bool front : SV_IsFrontFace) : SV_Target {
    float4 color=ps_main(input,front);
    // A surviving opaque/cutout fragment covers the pixel even if its source texture alpha is fractional.
    return float4(color.rgb,1);
}
