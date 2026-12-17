// The shading rate of the next frame's opaque faces (Renderer::draw, variable_rate_shading), a tile of the rate image
// each group, from the scene as this frame drew it: half rate across where the brightness shown changes little from
// pixel to pixel across the tile on average, half rate down likewise. A difference is of the brightness shown
// (luminance through the exposure and a rough tone curve), so a dark corner counts for as little as it shows.
// The change is measured two ways, and the larger counts: within each 2 x 2 block, exact where the tile was shaded
// per pixel; and between neighbouring blocks, halved to a pixel's step, which still sees detail where the tile was
// shaded 2 x 2 and every block came out flat. Measured within blocks alone, a tile once coarse stayed coarse.
// Tiles with skin in them (the skin target's amount, last frame) stay per pixel.
Texture2D<float4> scene : register(t0);
StructuredBuffer<float> exposure : register(t1);
Texture2D<float4> skinSurface : register(t2);
RWTexture2D<uint> rates : register(u0);
cbuffer Rate : register(b0) {uint tile;float threshold;uint skin;uint unused;}; // tile: pixels a side (8, 16 or 32)
groupshared float blocks[16][16]; // each 2 x 2 block's mean brightness
groupshared uint withinAcross,withinDown,betweenAcross,betweenDown,pairs,blockPairs,skinned;
float shown(uint2 pixel)
{
    const float l=dot(scene[pixel].rgb,float3(.2126,.7152,.0722))*exposure[0];
    return isfinite(l) ? sqrt(saturate(l/(1+l))) : 1;
}
[numthreads(8,8,1)]
void main(uint3 group : SV_GroupID,uint3 lane : SV_GroupThreadID,uint first : SV_GroupIndex)
{
    if(first==0) {withinAcross=0;withinDown=0;betweenAcross=0;betweenDown=0;pairs=0;blockPairs=0;skinned=0;}
    GroupMemoryBarrierWithGroupSync();
    uint width,height;scene.GetDimensions(width,height);
    const uint2 origin=group.xy*tile;const uint side=min(tile/2,16u);
    uint a=0,d=0,n=0,s=0;
    for(uint y=lane.y;y<side;y+=8)for(uint x=lane.x;x<side;x+=8) {
        const uint2 p=origin+2*uint2(x,y);
        if(p.x+1>=width || p.y+1>=height) {blocks[y][x]=-1;continue;}
        const float s00=shown(p),s10=shown(p+uint2(1,0)),s01=shown(p+uint2(0,1)),s11=shown(p+uint2(1,1));
        a+=uint((abs(s00-s10)+abs(s01-s11))*4096);d+=uint((abs(s00-s01)+abs(s10-s11))*4096);n+=2;
        blocks[y][x]=(s00+s10+s01+s11)*.25;
        if(skin!=0)s+=skinSurface[p].a>0 || skinSurface[p+uint2(1,1)].a>0;
    }
    InterlockedAdd(withinAcross,a);InterlockedAdd(withinDown,d);InterlockedAdd(pairs,n);InterlockedAdd(skinned,s);
    GroupMemoryBarrierWithGroupSync();
    a=0;d=0;n=0;
    for(uint y=lane.y;y<side;y+=8)for(uint x=lane.x;x<side;x+=8) {
        const float b=blocks[y][x];
        if(b<0)continue;
        if(x+1<side && blocks[y][x+1]>=0) {a+=uint(abs(blocks[y][x+1]-b)*.5*4096);++n;}
        if(y+1<side && blocks[y+1][x]>=0) {d+=uint(abs(blocks[y+1][x]-b)*.5*4096);}
    }
    InterlockedAdd(betweenAcross,a);InterlockedAdd(betweenDown,d);InterlockedAdd(blockPairs,n);
    GroupMemoryBarrierWithGroupSync();
    if(first==0) {
        if(pairs==0 || skinned!=0) {rates[group.xy]=0;return;}
        const float within=1./(4096*pairs),between=1./(4096*max(blockPairs,1u));
        const float across=max(withinAcross*within,betweenAcross*between),down=max(withinDown*within,betweenDown*between);
        // D3D12_SHADING_RATE: 0x4 two wide (2X1), 0x1 two tall (1X2), both 2X2, neither 1X1.
        rates[group.xy]=(across<threshold ? 4 : 0)|(down<threshold ? 1 : 0);
    }
}
