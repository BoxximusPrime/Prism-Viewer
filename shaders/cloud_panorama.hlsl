// The mips of a cloud panorama (clouds.hlsl, cloud_panorama_ps) just finished, for rough surfaces' reflections: a group for
// each 64 x 64 texels, down to one.
Texture2D<float4> marched : register(t0);
RWTexture2D<float4> levels[6] : register(u0); // mips 1 to 6
groupshared float4 held[32][32];
[numthreads(32,32,1)]
void mips(uint3 id : SV_DispatchThreadID,uint3 at : SV_GroupThreadID)
{
    uint2 place=id.xy,texel=place*2;
    float4 c=(marched[texel]+marched[texel+uint2(1,0)]+marched[texel+uint2(0,1)]+marched[texel+uint2(1,1)])/4;
    held[at.y][at.x]=c;levels[0][place]=c;
    [unroll] for(uint level=1;level<6;++level) {
        GroupMemoryBarrierWithGroupSync();
        uint span=1u<<level,step=span/2;
        if(all(at.xy%span==0)) {
            c=(held[at.y][at.x]+held[at.y][at.x+step]+held[at.y+step][at.x]+held[at.y+step][at.x+step])/4;
            held[at.y][at.x]=c;levels[level][place>>level]=c;
        }
    }
}
