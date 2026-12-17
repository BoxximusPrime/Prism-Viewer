#include "indirect_abi.hlsli"
StructuredBuffer<DrawRecord> draws : register(t0);
StructuredBuffer<ObjectValues> objects : register(t1);
StructuredBuffer<float3> centers : register(t2);
// Which views draw each object, a bit per view (limits.z), by object record. Written whole on every
// frame: the retained object records hold nothing that changes with the camera or a probe face.
StructuredBuffer<uint> objectViews : register(t3);
struct Key { uint4 order; uint4 source; }; // category, depths, object ordinal; section ordinal, full draw index
RWStructuredBuffer<Key> keys : register(u0);
RWStructuredBuffer<uint4> commands : register(u1);
RWStructuredBuffer<uint4> groups : register(u2);
RWByteAddressBuffer arguments : register(u3);
RWByteAddressBuffer counts : register(u4);
cbuffer Frame : register(b0) {
    row_major float4x4 view;
    float4 probeDirection;
    uint4 limits; // retained table extent, padded capacity, view (main, cascades 0/1, probe, probe shadow, detail shadow, ring shadow), merging
    uint4 sort; // bitonic size and stride; z: the main view's single-sided blended faces in a list of their own; w: its blended faces nearest first
    // A diagnostic that leaves blended faces out of the main view: x the classes left out (indexData.z bits 16 to 20,
    // and 32 for a face in none of them), y the objects it applies to: 0 all, above 0 those wholly past that many
    // metres, below 0 those that come nearer than that many.
    float4 blendSkip;
};
groupshared Key sharedKeys[256];
groupshared uint4 sharedScan[256];
bool lessKey(Key a,Key b) {
    if(a.order.x!=b.order.x)return a.order.x<b.order.x;
    if(a.order.y!=b.order.y)return a.order.y<b.order.y;
    if(a.order.z!=b.order.z)return a.order.z<b.order.z;
    if(a.order.w!=b.order.w)return a.order.w<b.order.w;
    if(a.source.x!=b.source.x)return a.source.x<b.source.x;
    return a.source.y<b.source.y;
}
// The main view's opaque faces are drawn nearest object first, so that what they hide is rejected by
// the depth test before it is shaded. The key is the distance from the eye to the centre of the
// object's bounds, in steps of an eighth of an octave: the exponent and top three mantissa bits of
// that distance plus one. The centre, not the near side: a room's shell or the ground reaches the eye
// from far away, and is best drawn after what stands in it. Objects in the same step keep their input
// order, so two faces in one plane do not change places with every small movement of the camera, a
// turn of the camera reorders nothing, and an object's faces stay together.
uint nearKey(float distance) {return asuint(max(distance,0)+1.0)>>20;}
uint depthKey(float depth) {
    // Normalize signed zero so equal depths retain input order. Invalid centers never affect ordering.
    if(!isfinite(depth) || depth==0)depth=0;
    uint bits=asuint(depth);
    return ~(bits ^ ((bits&0x80000000) ? 0xffffffff : 0x80000000));
}
void localStep(uint lane,uint index,uint size,uint stride) {
    Key a=sharedKeys[lane],b=sharedKeys[lane^stride];
    bool ascending=(index&size)==0,low=(lane&stride)==0;
    Key value=a;if(lessKey(b,a)==(ascending==low))value=b;
    GroupMemoryBarrierWithGroupSync();sharedKeys[lane]=value;GroupMemoryBarrierWithGroupSync();
}
[numthreads(256,1,1)]
void select(uint3 id:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
    Key key;key.order=key.source=0xffffffff;
    if(id.x<limits.x) {
        DrawRecord draw=draws[id.x];
        if(draw.indexData.z&1) {
            if(objectViews[draw.info.x]&(1u<<limits.z)) {
                ObjectValues object=objects[draw.info.x];
                bool shadow=limits.z==1 || limits.z==2 || limits.z==4 || limits.z==5 || limits.z==6;
                uint kind=(draw.indexData.z>>2)&7;
                if(!shadow || kind) {
                    bool blend=(draw.indexData.z&2)!=0;
                    uint category=shadow ? kind-1 : uint(blend);
                    uint blendClass=(draw.indexData.z>>16)&31;if(!blendClass)blendClass=32;
                    bool skip=false;
                    if(blend && limits.z==0 && (uint(blendSkip.x)&blendClass)) {
                        float nearSide=length(mul(float4(object.sphere.xyz,1),view).xyz)-object.sphere.w;
                        skip=blendSkip.y==0 || (blendSkip.y>0 ? nearSide>blendSkip.y : nearSide<=-blendSkip.y);
                    }
                    // Drawn with back faces culled (Renderer::draw, blend_cull), only in the main view: its winding never flips.
                    if(blend && limits.z==0 && sort.z && (draw.indexData.z&32))category=2;
                    float depth=0,secondary=0;
                    if(blend && !shadow) {
                        float3 center=draw.center.xyz;
                        [branch] if(draw.info.w)center=centers[object.visibility.z+draw.indexData.w];
                        precise float4 world=mul(float4(center,1),object.world);
                        precise float4 camera=mul(world,view);
                        depth=-camera.z;
                        if(limits.z==3) {secondary=depth;depth=dot(object.world[3].xyz,probeDirection.xyz);}
                    }
                    uint primary=depthKey(depth);
                    // Exact transparency keeps the first fragments to reach a pixel (Renderer::Transparency): nearest first.
                    if(blend && limits.z==0 && sort.w)primary=~primary;
                    if(!blend && limits.z==0)primary=nearKey(length(mul(float4(object.sphere.xyz,1),view).xyz));
                    if(!skip) {
                        key.order=uint4(category,primary,depthKey(secondary),object.visibility.y);
                        key.source=uint4(draw.indexData.w,id.x,0,0);
                    }
                }
            }
        }
    }
    sharedKeys[lane]=key;GroupMemoryBarrierWithGroupSync();
    for(uint size=2;size<=256;size*=2)for(uint stride=size/2;stride;stride/=2)localStep(lane,id.x,size,stride);
    keys[id.x]=sharedKeys[lane];
}
[numthreads(256,1,1)]
void sort_global(uint3 id:SV_DispatchThreadID) {
    uint other=id.x^sort.y;
    if(other>id.x) {
        Key a=keys[id.x],b=keys[other];
        if(lessKey(b,a)==((id.x&sort.x)==0)) {keys[id.x]=b;keys[other]=a;}
    }
}
[numthreads(256,1,1)]
void sort_local(uint3 id:SV_DispatchThreadID,uint lane:SV_GroupIndex) {
    sharedKeys[lane]=keys[id.x];GroupMemoryBarrierWithGroupSync();
    for(uint stride=128;stride;stride/=2)localStep(lane,id.x,sort.x,stride);
    keys[id.x]=sharedKeys[lane];
}
bool mergeable(Key a,Key b) {
    if(a.order.x!=b.order.x || a.order.x>=4)return false;
    DrawRecord x=draws[a.source.y],y=draws[b.source.y];
    if(x.info.x!=y.info.x || x.indexData.x+x.indexData.y!=y.indexData.x)return false;
    if((limits.z==1 || limits.z==2 || limits.z==5 || limits.z==6) && a.order.x<2)return true;
    return x.info.y==y.info.y && all(x.faceTint==y.faceTint) && all(x.maps0==y.maps0) && all(x.maps1==y.maps1);
}
[numthreads(256,1,1)]
void compact(uint3 id:SV_DispatchThreadID,uint lane:SV_GroupIndex,uint3 group:SV_GroupID) {
    Key key=keys[id.x];uint kind=key.order.x;bool valid=kind<4;
    bool head=valid && (!limits.w || id.x==0 || !mergeable(keys[max(1u,id.x)-1],key));
    uint4 rank=0;if(head)rank[kind]=1;
    sharedScan[lane]=rank;GroupMemoryBarrierWithGroupSync();
    for(uint offset=1;offset<256;offset*=2) {
        uint4 add=lane>=offset ? sharedScan[lane-offset] : 0;
        GroupMemoryBarrierWithGroupSync();sharedScan[lane]+=add;GroupMemoryBarrierWithGroupSync();
    }
    uint4 command=0;
    if(head) {
        uint indexCount=draws[key.source.y].indexData.y,faces=1;
        if(limits.w)while(id.x+faces<limits.y) {
            if(!mergeable(keys[id.x+faces-1],keys[id.x+faces]))break;
            indexCount+=draws[keys[id.x+faces].source.y].indexData.y;++faces;
        }
        command=uint4(key.source.y,indexCount,sharedScan[lane][kind]-1,kind|(faces<<2));
    }
    commands[id.x]=command;
    if(lane==255)groups[group.x]=sharedScan[lane];
}
[numthreads(256,1,1)]
void prefix(uint lane:SV_GroupIndex) {
    uint total=limits.y/256;
    uint4 carry=0;
    for(uint base=0;base<total;base+=256) {
        uint4 value=base+lane<total ? groups[base+lane] : 0;
        sharedScan[lane]=value;GroupMemoryBarrierWithGroupSync();
        for(uint offset=1;offset<256;offset*=2) {
            uint4 add=lane>=offset ? sharedScan[lane-offset] : 0;
            GroupMemoryBarrierWithGroupSync();sharedScan[lane]+=add;GroupMemoryBarrierWithGroupSync();
        }
        if(base+lane<total)groups[base+lane]=carry+sharedScan[lane]-value;
        carry+=sharedScan[255];GroupMemoryBarrierWithGroupSync();
    }
    if(lane==255) {counts.Store4(0,carry);counts.Store4(16,0);counts.Store4(32,0);counts.Store4(48,0);}
}
[numthreads(256,1,1)]
void emit(uint3 id:SV_DispatchThreadID,uint3 group:SV_GroupID) {
    uint4 command=commands[id.x];if(!command.y)return;
    uint kind=command.w&3,rank=command.z+groups[group.x][kind];
    DrawRecord draw=draws[command.x];
    uint offset=(kind*limits.y+rank)*36;
    arguments.Store4(offset,draw.indexView);
    arguments.Store4(offset+16,uint4(command.y,1,draw.indexData.x,0));arguments.Store(offset+32,command.x);
    uint ignored;
    counts.InterlockedAdd(16+kind*4,command.y/3,ignored);
    if(draw.info.w)counts.InterlockedAdd(32+kind*4,1,ignored);
    counts.InterlockedAdd(48+kind*4,command.w>>2,ignored);
}
