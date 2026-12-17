// Photo mode's depth of field (renderer.cpp, Renderer::DepthOfField): the blur of a thin lens, on the lit scene
// before the antialiasing resolve, which also averages the grain the gather's turned samples leave.
//
// A point at view depth z, with the lens focused at `focus`, spreads over a circle of radius blur*(1-focus/z)
// pixels: negative in front of the focus, positive behind it, `blur` for a point infinitely far away. Three passes:
//   setup   each pixel's circle, and the scene in two parts, each with smaller levels: what is well in front of the
//           focus (`front`), and the rest. A wide circle is gathered from a smaller level, so that every sample
//           stands for the pixels around it and a small bright light fills its whole circle in one frame.
//   spread  how far the blur of the front part reaches, by tile: it spreads over what is behind it.
//   gather  writes the scene: the rest blurred by each pixel's own circle, and the front part blurred over it.
// With photo mode's transparent background the avatar's cover is spread with its colour (temporal_aa.hlsl, matte).
cbuffer DepthOfField : register(b0) {
    uint2 size;                     // the scene, in pixels
    float projectionZ, projectionW; // view depth is projectionW/(device depth+projectionZ)
    float2 viewScale, viewOffset;   // view position at unit depth is uv*viewScale+viewOffset
    float focus;                    // metres along the view to what is sharp
    float blur;                     // the radius, in pixels, of the circle of a point infinitely far away
    float reach;                    // the widest circle drawn, in pixels
    uint taps;                      // samples in a wide circle
    uint noiseIndex;                // advances every frame
    uint matte;                     // the transparent background: the cover is spread as well
    uint lists;                     // the transparency lists hold this frame's blended fragments
    float crisp;                    // levels finer than the samples' spacing that a wide circle is read from
};
static const float pi=3.14159265;
// A circle narrower than this is sharp: the focus has some depth to it, and those pixels are left exactly as drawn.
static const float sharpBand=.25;
// In front of the focus, circles from the first of these radii on belong to the front part, wholly from their sum on.
static const float frontFrom=1,frontRange=2;

#ifdef SETUP
#include "oit.hlsli"
Texture2D<float4> scene : register(t0);
Texture2D<float> depth : register(t1);        // opaque faces, and the water
Texture2D<float> blendedDepth : register(t2); // opaque faces, and blended ones that are opaque where drawn
Texture2D<uint> oitHeads : register(t3);
StructuredBuffer<OitNode> oitNodes : register(t4);
RWTexture2D<float> circle : register(u0);
RWTexture2D<float4> rest0 : register(u1);
RWTexture2D<float4> rest1 : register(u2);
RWTexture2D<float4> rest2 : register(u3);
RWTexture2D<float4> rest3 : register(u4);
RWTexture2D<float2> restMore0 : register(u5);
RWTexture2D<float2> restMore1 : register(u6);
RWTexture2D<float2> restMore2 : register(u7);
RWTexture2D<float2> restMore3 : register(u8);
RWTexture2D<float4> front0 : register(u9);
RWTexture2D<float4> front1 : register(u10);
RWTexture2D<float4> front2 : register(u11);
RWTexture2D<float4> front3 : register(u12);
RWTexture2D<float> frontCover0 : register(u13);
RWTexture2D<float> frontCover1 : register(u14);
RWTexture2D<float> frontCover2 : register(u15);
RWTexture2D<float> frontCover3 : register(u16);
RWTexture2D<float> tiles : register(u17);
// Each part holds colour times its share of the pixel, and the share: averaged, the one over the other is the
// part's colour. The front part carries its cover the same way. The rest carries its cover and one over its
// radius: averaged, that stays near the narrowest circle among the pixels a sample blends, so a sharp pixel
// blended with blurred ones is not carried into their blur.
struct Texel {float4 rest;float2 restMore;float4 front;float frontCover;float frontRadius;};
groupshared Texel scratch[8][8];
static const float narrowest=1./64;
// A smaller level of the rest keeps what blurs at least about as wide as its texels. A sharp pixel beside blurred
// ones would otherwise be carried into their blur by every sample that touched its texel.
float kept(Texel t,float texel) {return saturate((t.rest.a/max(t.restMore.x,1e-6)/texel-1)/1.5);}
Texel smaller(Texel a,Texel b,Texel c,Texel d,float texel) {
    float4 weight=.25*float4(kept(a,texel),kept(b,texel),kept(c,texel),kept(d,texel));
    Texel t;
    t.rest=weight.x*a.rest+weight.y*b.rest+weight.z*c.rest+weight.w*d.rest;
    t.restMore=weight.x*a.restMore+weight.y*b.restMore+weight.z*c.restMore+weight.w*d.restMore;
    t.front=.25*(a.front+b.front+c.front+d.front);
    t.frontCover=.25*(a.frontCover+b.frontCover+c.frontCover+d.frontCover);
    t.frontRadius=max(max(a.frontRadius,b.frontRadius),max(c.frontRadius,d.frontRadius));
    return t;
}
// Each thread takes one pixel; the group reduces its 64 to the three smaller levels and the tile.
[numthreads(8,8,1)]
void setup(uint3 thread : SV_DispatchThreadID,uint3 local : SV_GroupThreadID,uint3 group : SV_GroupID) {
    int2 pixel=min(int2(thread.xy),int2(size)-1);uint2 at=local.xy;
    float device=min(depth.Load(int3(pixel,0)),blendedDepth.Load(int3(pixel,0)));
    float z=projectionW/(device+projectionZ);
    // Blended faces have no depth. Where they hide most of what is behind them the pixel is theirs: hair, lashes
    // and cloth focus as surfaces, and a pane of glass leaves the focus on what shows through it.
    float through=1;
    [branch] if(lists) {
        // The lists hold distances from the eye; the circle is by depth along the view.
        float slant=length(float3((pixel+.5)/size*viewScale+viewOffset,1)),nearest=z;
        OitLayers layers=oit_layers(oitHeads,oitNodes);
        for(uint layer=0,stored=oit_stored(oitHeads,layers,uint2(pixel));layer<stored;++layer) {
            OitNode node=oitNodes[oit_node(layers,uint2(pixel),layer)];
            float alpha=saturate(f16tof32(node.ba>>16));through*=1-alpha;
            if(alpha>=.15)nearest=min(nearest,abs(node.depth)/slant);
        }
        if(through<.5)z=nearest;
    }
    float cover=matte ? (device<1 ? 1 : 1-through) : 1;
    float radius=clamp(blur*(1-focus/max(z,1e-3)),-reach,reach);
    radius=sign(radius)*max(abs(radius)-sharpBand,0);
    float3 color=scene.Load(int3(pixel,0)).rgb;
    color=float3(isnan(color.r) ? 0 : color.r,isnan(color.g) ? 0 : color.g,isnan(color.b) ? 0 : color.b);
    color=clamp(color,0,60000);
    float share=radius<0 ? saturate((-radius-frontFrom)/frontRange) : 0;
    Texel t;
    t.rest=float4(color,1)*(1-share);t.restMore=float2(1/max(abs(radius),narrowest),cover)*(1-share);
    t.front=float4(color,1)*share;t.frontCover=cover*share;t.frontRadius=share>0 ? -radius : 0;
    if(all(thread.xy<size)) {
        circle[thread.xy]=radius;rest0[thread.xy]=t.rest;restMore0[thread.xy]=t.restMore;
        front0[thread.xy]=t.front;frontCover0[thread.xy]=t.frontCover;
    }
    scratch[at.x][at.y]=t;
    GroupMemoryBarrierWithGroupSync();
    if(all(at%2==0)) {
        t=smaller(scratch[at.x][at.y],scratch[at.x+1][at.y],scratch[at.x][at.y+1],scratch[at.x+1][at.y+1],2);
        rest1[thread.xy/2]=t.rest;restMore1[thread.xy/2]=t.restMore;front1[thread.xy/2]=t.front;frontCover1[thread.xy/2]=t.frontCover;
        scratch[at.x][at.y]=t;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at%4==0)) {
        t=smaller(scratch[at.x][at.y],scratch[at.x+2][at.y],scratch[at.x][at.y+2],scratch[at.x+2][at.y+2],4);
        rest2[thread.xy/4]=t.rest;restMore2[thread.xy/4]=t.restMore;front2[thread.xy/4]=t.front;frontCover2[thread.xy/4]=t.frontCover;
        scratch[at.x][at.y]=t;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at==0)) {
        t=smaller(scratch[0][0],scratch[4][0],scratch[0][4],scratch[4][4],8);
        rest3[group.xy]=t.rest;restMore3[group.xy]=t.restMore;front3[group.xy]=t.front;frontCover3[group.xy]=t.frontCover;
        tiles[group.xy]=t.frontRadius;
    }
}
#endif

#ifdef SPREAD
// The widest circle of the front part that reaches each tile of eight pixels, its own or a tile's nearby: within
// that radius a pixel looks for the front part's blur.
Texture2D<float> tiles : register(t0);
RWTexture2D<float> spreadOut : register(u0);
[numthreads(8,8,1)]
void spread(uint3 thread : SV_DispatchThreadID) {
    int2 count=int2((size+7)/8),tile=int2(thread.xy);
    if(any(tile>=count))return;
    int around=int(ceil(reach/8))+1;
    float widest=0;
    for(int y=-around;y<=around;++y)for(int x=-around;x<=around;++x) {
        int2 at=tile+int2(x,y);
        if(any(at<0) || any(at>=count))continue;
        float radius=tiles.Load(int3(at,0));
        if(radius>(max(abs(x),abs(y))-1)*8.)widest=max(widest,radius);
    }
    spreadOut[tile]=widest;
}
#endif

#ifdef GATHER
Texture2D<float> circle : register(t0);
Texture2D<float4> rest : register(t1);
Texture2D<float2> restMore : register(t2);
Texture2D<float4> front : register(t3);
Texture2D<float> frontCover : register(t4);
Texture2D<float> frontReach : register(t5);
SamplerState linearClamp : register(s0);
struct Gathered {float4 color : SV_Target0;float cover : SV_Target1;};
static const float golden=2.39996323;
float pixel_noise(float2 pixel) {return frac(52.9829189*frac(dot(pixel+5.588238*(noiseIndex%64),float2(.06711056,.00583715))));}
// Samples for a circle of that radius: enough to stand a pixel and a half apart, up to the setting.
uint samples(float radius) {return clamp(uint(ceil(pi*radius*radius/2.25)),8u,max(taps,8u));}
// A wide circle's samples are read from the level whose texels match the samples' spacing, less `crisp`: finer
// keeps the circle's edge crisp and leaves more grain for the antialiasing to average.
float level_of(float radius,uint count) {return clamp(log2(max(radius*sqrt(pi/count),1e-3))-crisp,0,3);}

Gathered ps_gather(float4 position : SV_Position) {
    int2 pixel=int2(position.xy);
    float2 uv=position.xy/size;
    float radius=circle.Load(int3(pixel,0)),own=abs(radius);
    float4 ownRest=rest.Load(int3(pixel,0)),ownFront=front.Load(int3(pixel,0));
    // The two parts' shares of a pixel add up to the pixel.
    float3 color=ownRest.rgb+ownFront.rgb;
    float cover=restMore.Load(int3(pixel,0)).y+frontCover.Load(int3(pixel,0));
    float2 tileCount=float2((size+7)/8);
    float before=max(frontReach.SampleLevel(linearClamp,position.xy/(8*tileCount),0),ownFront.a>0 ? own : 0);
    Gathered result;result.color=float4(color,1);result.cover=cover;
    if(own<.02 && before<.02) {
        // Sharp, with nothing blurred in front of it: the scene keeps the pixel as drawn.
        if(!matte)discard;
        return result;
    }
    float spin=2*pi*pixel_noise(position.xy);
    // What lies at the focus or behind it, by this pixel's own circle. A sample counts when its own circle reaches
    // this far: a sharp neighbour does not spread into the blur beside it, and a blurred one does not cross a
    // sharper one in front of it. A narrower circle holds the same light in less room, so its sample counts for
    // more, by the circles' areas: the soft edge of something a little out of focus keeps its own width against a
    // background far out of focus. Narrower than the samples' spacing would be a few samples deciding the pixel.
    float3 back=color;float backCover=cover,usable=1;
    [branch] if(own>=.02) {
        uint count=samples(own);
        float level=level_of(own,count),texel=exp2(level),spaced=1.5*own*sqrt(pi/count);
        float4 sum=0;float coverSum=0,plain=0;
        for(uint i=0;i<count;++i) {
            float distance=own*sqrt((i+.5)/count),angle=i*golden+spin;
            float2 at=uv+distance*float2(cos(angle),sin(angle))/size;
            float4 value=rest.SampleLevel(linearClamp,at,level);
            float2 more=restMore.SampleLevel(linearClamp,at,level);
            float reaches=value.a/max(more.x,1e-6),gate=saturate((reaches-distance)/texel+.5);
            float narrower=own/max(reaches,spaced),weight=gate*max(1,narrower*narrower);
            sum+=value*weight;coverSum+=more.y*weight;plain+=value.a*gate;
        }
        usable=plain/count;
        if(sum.a>1e-3) {back=sum.rgb/sum.a;backCover=coverSum/sum.a;}
    }
    // A pixel of the front part has nothing of its own behind it. What it hides is taken to look like what shows
    // around it, so that the blurred edge of something close has a background to fade into.
    [branch] if(ownFront.a>0 && usable<.25 && before>=.02) {
        float4 sum=0;float coverSum=0;
        for(uint i=0;i<16;++i) {
            float distance=before*sqrt((i+.5)/16),angle=i*golden+spin+1.3;
            float2 at=uv+distance*float2(cos(angle),sin(angle))/size;
            sum+=rest.SampleLevel(linearClamp,at,0);coverSum+=restMore.SampleLevel(linearClamp,at,0).y;
        }
        if(sum.a>1e-3) {
            float keep=saturate(4*usable);
            back=lerp(sum.rgb/sum.a,back,keep);backCover=lerp(coverSum/sum.a,backCover,keep);
        }
    }
    // The front part, blurred by the widest circle that reaches here, over the rest by how much of that circle it fills.
    float alpha=0;float3 frontColor=0;float frontCovered=0;
    [branch] if(before>=.02) {
        uint count=samples(before);
        float level=level_of(before,count);
        float4 sum=0;float coverSum=0;
        for(uint i=0;i<count;++i) {
            float distance=before*sqrt((i+.5)/count),angle=i*golden+spin;
            float2 at=uv+distance*float2(cos(angle),sin(angle))/size;
            sum+=front.SampleLevel(linearClamp,at,level);coverSum+=frontCover.SampleLevel(linearClamp,at,level);
        }
        if(sum.a>1e-4) {alpha=saturate(sum.a/count);frontColor=sum.rgb/sum.a;frontCovered=coverSum/sum.a;}
    }
    result.color=float4(lerp(back,frontColor,alpha),1);
    result.cover=lerp(backCover,frontCovered,alpha);
    return result;
}
#endif
