// Composites each pixel's blended fragments (its layers: oit.hlsli) in depth order over the opaque scene.
#include "oit.hlsli"
Texture2D<uint> heads : register(t0);
StructuredBuffer<OitNode> nodes : register(t1);
RWByteAddressBuffer counts : register(u0);
// The cover of all the pixel's near-side fragments, stored or not (oit_cover; scene.hlsl, oitTail).
Texture2D<uint> tail : register(t3);
#ifdef OIT_FAR
// Set where a fragment beyond the water was stored (scene.hlsl, oit_store); elsewhere this composite adds nothing.
Texture2D<uint> farFlags : register(t2);
#else
// Set where this pixel's list is deep and no one layer shows through much (Renderer::draw, blend_coarse):
// oit_rate.hlsl makes a tile mostly of them 2 x 2 in the next frame's fill. Cleared each frame.
RWTexture2D<uint> deepFlags : register(u1);
#endif

// The most layers a pixel can have (Renderer::make_transparency, ceiling).
static const uint sortLimit=16;

float4 vs_main(uint id : SV_VertexID) : SV_Position
{
    float2 corner=float2((id<<1)&2,id&2);
    return float4(corner*float2(2,-2)+float2(-1,1),0,1);
}

// A strict order, so the result does not depend on the order fragments arrived in.
bool nearer(float depthA,uint idA,uint2 colorA,float depthB,uint idB,uint2 colorB)
{
    if(depthA!=depthB)return depthA<depthB;
    uint faceA=idA&oitFaceMask,faceB=idB&oitFaceMask;
    if(faceA!=faceB)return faceA>faceB;
    if(colorA.x!=colorB.x)return colorA.x<colorB.x;
    return colorA.y!=colorB.y ? colorA.y<colorB.y : idA<idB;
}
float4 unpack(uint2 packed)
{
    return float4(f16tof32(packed.x),f16tof32(packed.x>>16),f16tof32(packed.y),f16tof32(packed.y>>16));
}

float glow_of(uint id) {return float(id>>24)/255;}
// Dual-source blending: colour and glow are added to the scene target, whose own colour and glow
// are scaled by `through`.
struct Resolved {float4 color : SV_Target0; float4 through : SV_Target1;};

Resolved ps_main(float4 position : SV_Position)
{
    uint2 pixel=uint2(position.xy);
#ifdef OIT_FAR
    if(farFlags.Load(int3(pixel,0))==0)discard;
#endif
    OitLayers layers=oit_layers(heads,nodes);
    uint reached=heads.Load(int3(pixel,0));
    if(reached==0)discard;
    uint stored=min(min(reached,layers.layers),sortLimit);
#ifndef OIT_FAR
    // For the number of layers (Renderer::draw): pixels with every layer taken, fragments kept, and pixels within
    // four of the limit. One add a wave each.
    {
        uint full=WaveActiveCountBits(reached>=layers.layers),kept=WaveActiveSum(stored),near=WaveActiveCountBits(reached+4>=layers.layers),ignored;
        if(WaveIsFirstLane()) {counts.InterlockedAdd(4,full,ignored);counts.InterlockedAdd(8,kept,ignored);counts.InterlockedAdd(12,near,ignored);}
    }
#endif
    float depths[sortLimit];uint ids[sortLimit];uint2 colors[sortLimit];
    uint count=0;
    for(uint layer=0;layer<stored;++layer) {
        OitNode node=nodes[oit_node(layers,pixel,layer)];
        float depth=node.depth;uint id=node.id;uint2 color=uint2(node.rg,node.ba);
        // One fill may hold the fragments of both sides of the water; each composite takes its own.
#ifdef OIT_FAR
        if(!(depth<0))continue;
        depth=-depth;
#else
        if(depth<0)continue;
#endif
        uint slot=count++;
        while(slot>0 && nearer(depth,id,color,depths[slot-1],ids[slot-1],colors[slot-1])) {
            depths[slot]=depths[slot-1];ids[slot]=ids[slot-1];colors[slot]=colors[slot-1];--slot;
        }
        depths[slot]=depth;ids[slot]=id;colors[slot]=color;
    }
    // Faces closer together than position precision are coplanar. Within such a run the later
    // object stays on top, as it was with sorted blending, instead of the faces fighting per pixel.
    uint runStart=0;float previous=depths[0];
    for(uint item=1;item<count;++item) {
        float depth=depths[item];uint id=ids[item];uint2 color=colors[item];
        bool joined=depth-previous<=1e-4+2e-6*depth;previous=depth;
        if(!joined) {runStart=item;continue;}
        uint slot=item;
        while(slot>runStart && (ids[slot-1]&oitFaceMask)<(id&oitFaceMask)) {
            depths[slot]=depths[slot-1];ids[slot]=ids[slot-1];colors[slot]=colors[slot-1];--slot;
        }
        depths[slot]=depth;ids[slot]=id;colors[slot]=color;
    }
#ifndef OIT_FAR
    // Deep: eight fragments or more, none showing through by more than about a third, as in a mist of thin layers. Lit
    // once per 2 x 2 block it looks the same; hair and glass, where one layer stands out, keep every pixel.
    [branch] if(stored>=8) {
        float shown=1,strongest=0;
        for(uint layer=0;layer<count;++layer) {float alpha=unpack(colors[layer]).a;strongest=max(strongest,alpha*shown);shown*=1-alpha;}
        if(strongest<=.35)deepFlags[uint2(position.xy)]=1;
    }
#endif
    float3 result=0;float through=1;
    // Glow composites like colour: a blended face adds its own by its coverage and hides that share of what is behind.
    float glow=0;
#ifndef OIT_FAR
    // Behind the layers, what had none: as much cover as its fragments had (the pixel's less the stored ones'), coloured
    // as the layers are on average. A few units either way are rounding.
    int tailCover=int(tail.Load(int3(pixel,0)));
    for(uint i=0;i<count;++i)tailCover-=int(oit_cover(unpack(colors[i]).a));
    float tailThrough=tailCover>8 ? exp2(-float(tailCover)/oitCoverUnit) : 1;
    [branch] if(tailThrough<1) {
        float3 sum=0;float weight=0,glowSum=0;
        for(uint i=0;i<count;++i) {float4 value=unpack(colors[i]);sum+=value.rgb*value.a;glowSum+=glow_of(ids[i])*value.a;weight+=value.a;}
        if(weight>0) {result=sum/weight*(1-tailThrough);glow=glowSum/weight*(1-tailThrough);through=tailThrough;}
    }
#endif
    for(uint i=count;i-->0;) {
        float4 value=unpack(colors[i]);
        result=value.rgb*value.a+result*(1-value.a);glow=glow_of(ids[i])*value.a+glow*(1-value.a);through*=1-value.a;
    }
    // Blended as (result, glow) + destination * through.
    Resolved resolved;resolved.color=float4(result,glow);resolved.through=through;
    return resolved;
}
