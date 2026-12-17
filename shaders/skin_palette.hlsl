struct Matrix { float4 r0, r1, r2, r3; };
struct BindJoint { Matrix left; uint4 joint; };
StructuredBuffer<Matrix> joints : register(t0);
StructuredBuffer<BindJoint> bindings : register(t1);
StructuredBuffer<uint4> jobs : register(t2);
RWStructuredBuffer<Matrix> palettes : register(u0);
cbuffer Parameters : register(b0) { uint firstJob; uint3 padding; };
float4 expand_row(float4 row, Matrix world)
{
    float4 sl = row.x * world.r0 + row.y * world.r1 + row.z * world.r2 + row.w * world.r3;
    return float4(sl.x, sl.z, -sl.y, sl.w);
}
[numthreads(128, 1, 1)]
void main(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint4 job = jobs[firstJob + group.x];
    if (lane >= job.w) return;
    BindJoint bind = bindings[job.x + lane];
    Matrix world = joints[job.y + bind.joint.x];
    Matrix result;
    result.r0 = expand_row(bind.left.r0, world);
    result.r1 = expand_row(bind.left.r1, world);
    result.r2 = expand_row(bind.left.r2, world);
    result.r3 = expand_row(bind.left.r3, world);
    palettes[job.z + lane] = result;
}
