// The shading rate of the next frame's fill of the transparency lists (Renderer::draw, blend_coarse), a tile of the
// rate image each group: 2 x 2 where at least half the tile's pixels had a deep list this frame (oit.hlsl), and
// per pixel elsewhere.
Texture2D<uint> deepFlags : register(t0);
RWTexture2D<uint> rates : register(u0);
cbuffer Rate : register(b0) {uint tile;uint3 unused;}; // pixels a side of a tile of the rate image (8 or 16)
groupshared uint deep;
[numthreads(8,8,1)]
void main(uint3 group : SV_GroupID,uint3 lane : SV_GroupThreadID,uint first : SV_GroupIndex)
{
    if(first==0)deep=0;
    GroupMemoryBarrierWithGroupSync();
    uint width,height;deepFlags.GetDimensions(width,height);
    uint2 origin=group.xy*tile;uint count=0;
    for(uint y=lane.y;y<tile;y+=8)for(uint x=lane.x;x<tile;x+=8) {
        uint2 pixel=origin+uint2(x,y);
        if(pixel.x<width && pixel.y<height)count+=deepFlags[pixel];
    }
    InterlockedAdd(deep,count);
    GroupMemoryBarrierWithGroupSync();
    if(first==0)rates[group.xy]=deep*2>=tile*tile ? 5 : 0; // D3D12_SHADING_RATE_2X2, D3D12_SHADING_RATE_1X1
}
