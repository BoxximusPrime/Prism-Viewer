cbuffer Grid : register(b0) {
    float4 gridOrigin;
    float4 lightSpheres[128];
    uint4 lightCount;
};
RWStructuredBuffer<uint4> cells : register(u0);
[numthreads(4,4,4)]
void main(uint3 cell : SV_DispatchThreadID) {
    float3 center=gridOrigin.xyz+(float3(cell)+.5)*8;
    uint4 mask=0;
    for(uint i=0;i<lightCount.x;++i) {
        // Expand slightly so rounding at a cell boundary cannot remove a light.
        float3 delta=max(abs(lightSpheres[i].xyz-center)-4.001,0);
        if(dot(delta,delta)<=lightSpheres[i].w*lightSpheres[i].w)
            mask[i/32]|=1u<<(i%32);
    }
    cells[cell.x+32*(cell.y+32*cell.z)]=mask;
}
