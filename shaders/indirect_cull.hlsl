#include "indirect_abi.hlsli"

StructuredBuffer<DrawRecord> draws : register(t0);
StructuredBuffer<ObjectValues> objects : register(t1);
StructuredBuffer<DrawCommand> drawCommands : register(t2);
RWByteAddressBuffer arguments : register(u0);
RWByteAddressBuffer visibleCount : register(u1);
cbuffer Frame : register(b0) {
    float4 camera, rightTan, upTan, forwardRange;
    uint4 limits; // candidate count, cross-page commands
};

[numthreads(64,1,1)]
void main(uint3 dispatch : SV_DispatchThreadID)
{
    uint i=dispatch.x;
    if (i>=limits.x) return;
    DrawCommand command=drawCommands[i];
    DrawRecord draw=draws[command.draw];
    float4 sphere=objects[draw.info.x].sphere;
    float3 delta=sphere.xyz-camera.xyz;
    float radius=sphere.w;
    float depth=dot(delta,forwardRange.xyz),right=dot(delta,rightTan.xyz),up=dot(delta,upTan.xyz);
    float reach=forwardRange.w+radius;
    bool finiteSphere=all(isfinite(sphere)) && radius>=0;
    bool visible=!finiteSphere || (depth>=-radius && dot(delta,delta)<=reach*reach &&
        abs(right)<=depth*rightTan.w+radius*sqrt(1+rightTan.w*rightTan.w) &&
        abs(up)<=depth*upTan.w+radius*sqrt(1+upTan.w*upTan.w));
    uint offset=i*(limits.y ? 36 : 20);
    if(limits.y) {arguments.Store4(offset,draw.indexView);offset+=16;}
    arguments.Store4(offset,uint4(visible ? command.indexCount : 0,1,draw.indexData.x,0));
    arguments.Store(offset+16,command.draw);
    if (visible) { uint ignored; visibleCount.InterlockedAdd(0,1,ignored); }
}
