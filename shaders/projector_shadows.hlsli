// Projector light shadows (doc/projector-shadows.md, src/projector_shadows.h): one depth atlas
// with a square tile per shadowed projector, drawn from the projector's own frustum.
struct ProjectorShadow {
    row_major float4x4 clip; // takes positions relative to projectorShadowOrigin
    float4 tile;  // the tile in atlas texture coordinates: left, top, right, bottom
    float4 depth; // near and far distance, a texel's size per metre from the light, fade (0 none, 1 full)
};
cbuffer ProjectorShadows : register(b2,space7) {
    // x: shadows in use, y: atlas width, z: atlas height, w: four bits per shadow, which of the last frame's
    // contact shadows is its own, plus one, or 0 for none (scene.hlsl, projector_contact)
    uint4 projectorShadowFlags;
    float4 projectorShadowOrigin; // xyz: world position the matrices are relative to; w: the lights' size for soft shadows (m), 0 off
    ProjectorShadow projectorShadows[8];
    uint4 projectorShadowLights[32]; // per selected light (Lighting::localLights), its tile plus one, or 0
};
Texture2D<float> projectorShadowDepth : register(t1,space7);

// The map's depth for a distance from the light along its axis, and back.
float projector_depth(ProjectorShadow s,float d) {return s.depth.y/(s.depth.y-s.depth.x)*(1-s.depth.x/max(d,s.depth.x));}
float4 projector_distances(ProjectorShadow s,float4 z) {return s.depth.x/max(1-z*(s.depth.y-s.depth.x)/s.depth.y,1e-6);}
// Soft projector shadows (percentage-closer soft shadows, Fernando 2005), the light a sphere of
// projectorShadowOrigin.w metres. The search looks for blockers as far out as one halfway to the light
// can hide part of it; their mean distance gives the penumbra, size x (receiver - blocker) / blocker,
// and the comparison filter is that wide, in texels of the tile. Both are capped at a thirty-second of the
// tile (16 texels of a 512 tile), so the softness is the same in the world whatever size the tile is given. Samples step out along a golden-angle
// spiral turned per point (and per frame, for temporal antialiasing to average). Each is compared a
// little nearer the light the further out it is, more on surfaces turned from the light, so a receiver
// never shadows itself. With no blocker found, or a penumbra under a texel and a half, `hard` stands.
float projector_soft(ProjectorShadow s,float2 uv,float2 low,float2 high,float2 atlasTexel,float receiver,float d,float texel,float nl,float3 world,float hard) {
    float size=projectorShadowOrigin.w,slope=.25+2*(1-nl);
    float limit=max(4,(s.tile.z-s.tile.x)/atlasTexel.x/32);
    float search=clamp(size/texel,1.5,limit);
    float angle=6.2831853*frac(sin(dot(world,float3(12.9898,78.233,37.719)))*43758.5453+.618034*shadowSoft.z);
    float2 direction=float2(cos(angle),sin(angle));
    float blockers=0,sum=0;
    [unroll]for(uint i=0;i<8;++i) {
        float along=search*sqrt((i+.5)/8);
        float2 at=clamp(uv+direction*along*atlasTexel,low,high);
        direction=float2(direction.x*shadowTurn.x-direction.y*shadowTurn.y,direction.x*shadowTurn.y+direction.y*shadowTurn.x);
        float4 blocker=projector_distances(s,projectorShadowDepth.GatherRed(sunPoint,at));
        float4 hit=step(blocker,d-along*texel*slope);
        blockers+=dot(hit,1);sum+=dot(hit,blocker);
    }
    if(blockers<=0)return hard;
    if(blockers>=31.5)return 0;
    float mean=sum/blockers;
    float penumbra=min(size*(receiver-mean)/max(mean,s.depth.x)/texel,limit);
    if(penumbra<=1.5)return hard;
    // Spread wider over a large tile; turned per frame, the average stays smooth.
    uint taps=penumbra>4 ? 16 : 8;float value=0;
    for(uint k=0;k<taps;++k) {
        float along=(penumbra-.75)*sqrt((k+.5)/taps);
        float2 at=clamp(uv+direction*along*atlasTexel,low,high);
        direction=float2(direction.x*shadowTurn.x-direction.y*shadowTurn.y,direction.x*shadowTurn.y+direction.y*shadowTurn.x);
        value+=projectorShadowDepth.SampleCmpLevelZero(sunComparison,at,projector_depth(s,d-along*texel*slope));
    }
    return value/taps;
}
// How much of light `light`'s direct light reaches `world`. `normal` faces the viewer's side of the
// surface and `toLight` points at the light; both only shape the offset that keeps a surface from
// shadowing itself. Taps are clamped to the light's own tile, so no neighbour's depth is read.
float projector_shadow(uint light,float3 world,float3 normal,float3 toLight) {
    if(projectorShadowFlags.x==0 || light>=128)return 1;
    uint slot=projectorShadowLights[light>>2][light&3];
    if(slot==0)return 1;
    ProjectorShadow s=projectorShadows[slot-1];
    float3 position=world-projectorShadowOrigin.xyz;
    // Clip w is the distance from the light along its axis; a texel grows with it.
    float distance=mul(float4(position,1),s.clip).w;
    if(distance<=s.depth.x)return 1;
    float texel=s.depth.z*distance;
    float nl=saturate(dot(normal,toLight));
    float4 c=mul(float4(position+normal*(texel*(.5+1.5*(1-nl))),1),s.clip);
    if(c.w<=s.depth.x)return 1;
    float3 p=c.xyz/c.w;
    if(any(abs(p.xy)>1) || p.z>1)return 1;
    float2 uv=lerp(s.tile.xy,s.tile.zw,p.xy*float2(.5,-.5)+.5);
    // Compared a texel and a half nearer the light, put back into the map's depth.
    float d=max(c.w-1.5*texel,s.depth.x);
    float reference=s.depth.y/(s.depth.y-s.depth.x)*(1-s.depth.x/d);
    float2 atlasTexel=1/float2(projectorShadowFlags.yz);
    float2 low=s.tile.xy+atlasTexel,high=s.tile.zw-atlasTexel;
    float value=0;
    [unroll]for(uint i=0;i<4;++i) {
        float2 offset=float2((i&1) ? .5 : -.5,(i&2) ? .5 : -.5)*atlasTexel;
        value+=projectorShadowDepth.SampleCmpLevelZero(sunComparison,clamp(uv+offset,low,high),reference);
    }
    value*=.25;
    [branch] if(projectorShadowOrigin.w>0)value=projector_soft(s,uv,low,high,atlasTexel,c.w,d,texel,nl,world,value);
    return lerp(1,value,s.depth.w);
}
