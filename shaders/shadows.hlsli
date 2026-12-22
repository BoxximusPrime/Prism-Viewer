// Receivers are looked up by their position relative to shadowCamera, and shadowMatrices take
// that position: world coordinates far from the origin are too coarse for the depth comparison.
// The maps are layers of sunDepth: cascade 0, cascade 1, the reflection probe's map, the detail map close
// around the camera, and then the cached rings' layers, which change hands as rings are drawn (src/shadows.h).
cbuffer SunShadows : register(b0,space7) {
    row_major float4x4 shadowMatrices[8];
    float4 shadowDepthExtent[8]; // light depth minimum and span, map width, one texel: all in metres
    float4 shadowCamera,shadowForward,shadowSun;
    uint4 shadowFlags; // valid layer bits, receiving enabled, resolution, probe capture
    float4 shadowSoft; // tangent of the sun's angular radius (0: plain filtering), widest penumbra the maps are padded for, noise phase, widest penumbra used (radii in metres)
    float4 shadowSamples; // blocker search samples, filter samples across a wide penumbra, soft filtering in the far cascade, the detail map's narrowest penumbra (metres)
    uint4 shadowLayers; // the layer that serves as cascade 1, then the two far rings' (31: none); w: the first of the three that is a cached ring (3: none)
    float4 shadowRange; // view depth where the view's own maps end; how far from the eye shadows reach; 1 with any ring in use
};
Texture2DArray<float> sunDepth : register(t0,space7);
SamplerComparisonState sunComparison : register(s0,space7);
SamplerState sunPoint : register(s1,space7);
#ifdef PRISM_SHADOW
// Casters are drawn relative to shadowOrigin; shadowViewProjection takes that position.
cbuffer ShadowView : register(b1,space7) {row_major float4x4 shadowViewProjection; float4 shadowOrigin;};
#endif
float cascade_visibility(uint index,float3 position,float3 geometricNormal) {
    if((shadowFlags.x & (1u<<index))==0)return 1;
    float nl=saturate(dot(geometricNormal,shadowSun.xyz));
    float3 offset=geometricNormal*(shadowDepthExtent[index].w*.35*(1-nl));
    float4 clipPosition=mul(float4(position+offset,1),shadowMatrices[index]);
    float3 p=clipPosition.xyz/clipPosition.w;
    float2 uv=p.xy*float2(.5,-.5)+.5;
    if(any(uv<0)||any(uv>1)||p.z<0||p.z>=1)return 1;
    float depth=p.z-.05*shadowDepthExtent[index].w/shadowDepthExtent[index].y;
    float texel=1.0/shadowFlags.z;
    float value=0;
    [unroll]for(uint i=0;i<4;++i) {
        float2 delta=float2((i&1) ? .5 : -.5,(i&2) ? .5 : -.5)*texel;
        value+=sunDepth.SampleCmpLevelZero(sunComparison,float3(uv+delta,index),depth);
    }
    return value*.25;
}

// Soft shadows (percentage-closer soft shadows, Fernando 2005): the blockers around a receiver
// are found in the depth map, their mean height above the receiver gives the width of the
// penumbra, and the filter is that wide. What keeps it clean:
// - Every texel is compared at its own centre against the receiver's own plane, taken from the
//   face being shaded, where that plane is nearer the sun than the receiver, and against the
//   receiver's depth where it is not. Up the slope a face has a different depth under each
//   texel, and compared this way it needs no bias that grows with its slope, which would lift
//   the shadow of whatever is close to a steep face off it, by a different amount on each face.
//   Down the slope the plane runs away from the sun under whatever lies beyond the face, and
//   nothing further from the sun than the receiver can shadow it.
// - The search counts a texel only from inside a cone that opens toward the sun. The sun's disc
//   is narrow, so something a little above the plane and to the side cannot hide it: the surface
//   around a receiver is never one of its blockers, and what the search finds is only what
//   stands high enough for its penumbra to be wider than the map's texels.
// - There are two filters. The near filter (shadow_near) is no wider than the plain four-sample
//   filter, and smoother; the wide filter is as wide as the penumbra. Where the search finds
//   nothing, or a penumbra under a texel and a half, the near filter has everything, and over
//   the next texel and a half it gives way to the wide one, so nothing changes at a line. Under
//   a wide penumbra the near filter still gives its sharp shadow to what stands lower than a
//   third of the height that penumbra was measured from (less of it up to two thirds), and the
//   darker of the two filters is kept. The wide filter counts everything, low or high: a depth
//   map holds only what is nearest the sun, so beside the shadow of something high the low
//   thing behind it is missing from the map, and a wide filter that leaves the low things to
//   the near one lets light in there.
// - Where every search sample is nearer the sun there is nothing lit for a filter to find, and
//   the search is all that is done.
// - A face turned a little away from the sun goes to the near filter alone, compared against
//   its own depth and not its plane: what shadows it is the front of the thing it belongs to,
//   which stands barely nearer the sun than the face and well under its plane. The maps leave
//   such a face lit beside the silhouette and bring the shadow in behind it over a texel or two,
//   a long way along a surface the light only grazes, so the smooth normal's own falloff is the
//   terminator, as it is without soft shadows. Over the first seven degrees past edge-on that
//   gives way to no light at all: a face turned further is in its own shadow whatever the map
//   says, and a straight edge between two faces is cleaner than the map's steps drawn out along
//   one. (Until 2026-11-28 every face turned away had no light, and the light was faded out
//   ahead of the first one by the angle between each face and its smooth normal: a hard,
//   scalloped edge down everything round.)
// The samples turn and shift per pixel, and per frame only while temporal antialiasing is there
// to average them (shadowSoft.z).
// The search takes shadowSamples.x gathers of four texels, the wide filter shadowSamples.y.
static const float shadowConeWiden=3;  // the cone, as a multiple of the sun's angular radius
static const float2 shadowTurn=float2(-.73736888,.67549029); // cosine and sine of the golden angle
// The four texels a filtered sample at `at` reads, in metres: how far each is toward the sun from
// the receiver (`height`), and from what it is compared against (`above`: the receiver or, where
// that is nearer the sun, its plane); how far it is from the receiver across the map; and its
// share of that sample. `depth` and `slope` are the receiver's plane at `uv`.
void shadow_texels(uint index,float2 uv,float depth,float2 slope,float2 at,out float4 above,out float4 height,out float4 away,out float4 share) {
    float span=shadowDepthExtent[index].y,extent=shadowDepthExtent[index].z,texel=shadowDepthExtent[index].w,resolution=shadowFlags.z;
    float2 corner=floor(at*resolution-.5),part=at*resolution-.5-corner;
    float4 depths=sunDepth.Gather(sunPoint,float3((corner+1)/resolution,index))*span;
    // The four texel centres, in Gather's order, from the receiver.
    float2 first=((corner+.5)/resolution-uv)*extent;
    float4 du=first.x+float4(0,1,1,0)*texel,dv=first.y+float4(1,1,0,0)*texel;
    height=depth-depths;above=height+min(slope.x*du+slope.y*dv,0);away=sqrt(du*du+dv*dv);
    share=float4((1-part.x)*part.y,part.x*part.y,part.x*(1-part.y),(1-part.x)*(1-part.y));
}
// The near filter: how much of the sun the sixteen texels around the receiver hide, under a cubic
// B-spline, in four gathers. It spreads a little less than four bilinear samples half a texel out,
// and has no corners. x is what every blocker hides, y what the low ones do: those count less
// from a third of `top` up and not at all from two thirds. The texels are those around `centre`; what they are
// compared against is still the receiver at `uv`.
float2 shadow_near(uint index,float2 uv,float2 centre,float depth,float2 slope,float bias,float top) {
    float resolution=shadowFlags.z;
    float2 corner=floor(centre*resolution-.5),f=centre*resolution-.5-corner,f2=f*f,f3=f2*f;
    float4 wu=float4(1-3*f.x+3*f2.x-f3.x,4-6*f2.x+3*f3.x,1+3*f.x+3*f2.x-3*f3.x,f3.x)/6;
    float4 wv=float4(1-3*f.y+3*f2.y-f3.y,4-6*f2.y+3*f3.y,1+3*f.y+3*f2.y-3*f3.y,f3.y)/6;
    float2 hidden=0;
    [unroll]for(uint j=0;j<4;++j) {
        float4 above,height,away,share;
        shadow_texels(index,uv,depth,slope,(corner+float2((j&1) ? 2 : 0,(j&2) ? 2 : 0))/resolution,above,height,away,share);
        float2 u=(j&1) ? wu.zw : wu.xy,v=(j&2) ? wv.zw : wv.xy;
        float4 weight=float4(u.x*v.y,u.y*v.y,u.y*v.x,u.x*v.x)*saturate(above/bias-1);
        hidden+=float2(dot(weight,1),dot(weight,saturate(2-3*height/top)));
    }
    return hidden;
}
// `noise` is shadow_noise's: a direction, and a share of a step from one sample to the next.
float cascade_soft(uint index,float3 position,float3 normal,float3 faceNormal,float3 noise) {
    if((shadowFlags.x & (1u<<index))==0)return 1;
    float span=shadowDepthExtent[index].y,extent=shadowDepthExtent[index].z,texel=shadowDepthExtent[index].w;
    float nl=saturate(dot(normal,shadowSun.xyz));
    float4 clipPosition=mul(float4(position+normal*(texel*.35*(1-nl)),1),shadowMatrices[index]);
    float3 p=clipPosition.xyz/clipPosition.w;
    float2 uv=p.xy*float2(.5,-.5)+.5;
    if(any(uv<0)||any(uv>1)||p.z<0||p.z>=1)return 1;
    // From here distances are metres: across the map along u and v, and light depth away from the sun.
    float depth=p.z*span;
    // The receiver's plane as depth per metre along u and v. Its normal there has z = -(normal . sun):
    // `toward` is positive on a face the sun reaches.
    float3 planeNormal=mul(faceNormal,(float3x3)shadowMatrices[index])*float3(extent*.5,-extent*.5,span);
    float toward=-planeNormal.z;
    float2 slope=planeNormal.xy/(abs(toward)<.02 ? (toward<0 ? -.02 : .02) : toward);
    // Where the light grazes a face a texel is long on it (at 3.6 degrees 33 cm for cascade 0, 1.3 m for the 64 m ring),
    // and min(N.L, shadow), Second Life's sun on legacy materials, makes full light of the 4% a filter still lets
    // through there: a shadow began a texel behind what casts it, ended a texel short, and a thin post cast none. So
    // under 14 degrees, and in full under 7, a filter that hides half hides all (`full`), which puts every edge where
    // its caster's is. The filters also lie up to .4 texels further from the sun along the face than the receiver, which
    // is still what they compare against (nothing beyond it shadows it): however the texels fall, no lit strip is left
    // at a caster's foot. Both normals have to be turned that far: hair and leaves, whose normals are bent, are as they were.
    // And only on a flat face, whose two normals are one (in full within half a degree, not at all past 1.2): a ball's own
    // shadow half covers it where its light runs out, and doubled cut hard notches into the lit side.
    float steep=length(slope),full=1+saturate(2-8*max(nl,toward))*saturate(1.2-5000*(1-dot(faceNormal,normal)));
    float2 centre=uv+slope*(.4/(max(steep,8)*shadowFlags.z));
    slope*=min(1,32/max(steep,1e-6));
    float bias=.05*texel,level=1.5*texel;
    if(toward<=0) {
        // Normals very far from their faces are bent on purpose (foliage, hair) and say nothing of
        // shape: those faces keep what the map gives them.
        float agreement=dot(faceNormal,normal),apart=agreement>0 ? sqrt(saturate(1-agreement*agreement)) : 1;
        float turned=lerp(1,1-smoothstep(0,.12,-toward),1-smoothstep(.6,.9,apart));
        return turned<=0 ? 0 : turned*(1-shadow_near(index,uv,uv,depth,0,bias,1e9).x);
    }

    float radius=shadowSoft.w,found=0,blockers=0,sum=0;
    uint searchTaps=uint(shadowSamples.x);
    float coneSlope=1/(shadowConeWiden*shadowSoft.x);
    float2 direction=noise.xy;
    float4 above,height,away,share;
    for(uint i=0;i<searchTaps;++i) {
        // Closer together toward the receiver: the lower a blocker, the nearer it has to be to count.
        float along=(i+noise.z)/searchTaps;
        shadow_texels(index,uv,depth,slope,uv+direction*(radius*along*sqrt(along)/extent),above,height,away,share);
        direction=float2(direction.x*shadowTurn.x-direction.y*shadowTurn.y,direction.x*shadowTurn.y+direction.y*shadowTurn.x);
        // In full from inside half the cone and not at all from outside it, weighted as a filtered
        // sample would be: nothing steps from texel to texel.
        float4 over=share*saturate(above/bias-1),hit=over*saturate(height/(bias+away*coneSlope)-1);
        found+=dot(over,1);blockers+=dot(hit,1);sum+=dot(hit,height);
    }
    if(found>=searchTaps-.001)return 0;
    // The detail map's texels are a third of cascade 0's, and its near filter's edge showed their steps close up:
    // no edge there is narrower than shadowSamples.w (by default cascade 0's near filter's). The low blockers'
    // sharp shadow under a wide penumbra comes back only once that penumbra is twice this floor.
    float least=index==3 ? shadowSamples.w : 0;
    float penumbra=blockers>0 ? min(sum/blockers*shadowSoft.x,radius) : 0,wide=max(penumbra,least);
    if(wide<=level)return 1-saturate(full*shadow_near(index,uv,centre,depth,slope,bias,1e9).x);
    // The height a blocker casts this penumbra from.
    float2 near=shadow_near(index,uv,centre,depth,slope,bias,penumbra>0 ? penumbra/shadowSoft.x : 1e-4);
    near.y*=least>0 ? saturate(penumbra/least-1) : 1;
    if(near.y>=1)return 0;
    penumbra=wide;
    // A filtered sample already spreads over most of a texel.
    float reach=penumbra-.75*texel,high=0;
    uint count=uint(shadowSamples.y),taps=penumbra>4*texel ? count : max(count/2,4u);
    for(uint k=0;k<taps;++k) {
        shadow_texels(index,uv,depth,slope,centre+direction*(reach*sqrt((k+noise.z)/taps)/extent),above,height,away,share);
        direction=float2(direction.x*shadowTurn.x-direction.y*shadowTurn.y,direction.x*shadowTurn.y+direction.y*shadowTurn.x);
        high+=dot(share,saturate(above/bias-1));
    }
    return 1-saturate(full*max(near.y,lerp(near.x,high/taps,saturate(penumbra/level-1))));
}
// For each pixel a direction and a share of a step: interleaved gradient noise (Jimenez 2014) and
// a hash, each moved on by its own irrational step per frame, so the frames that temporal
// antialiasing averages cover the turn evenly at every pixel. (Sliding the noise across the
// screen instead, 5.588238 pixels a frame, moves it three fifths of a turn each time, and two
// pixels across and one up is a fifth: every pixel on such a line kept to the same five turns,
// and the lines showed as streaks along the edge of a shadow.)
float3 shadow_noise(float2 pixel) {
    float angle=6.2831853*frac(52.9829189*frac(dot(pixel,float2(.06711056,.00583715)))+.61803399*shadowSoft.z);
    float shift=frac(frac(sin(dot(pixel,float2(12.9898,78.233)))*43758.5453)+.75487767*shadowSoft.z);
    return float3(cos(angle),sin(angle),shift);
}
// How much of a receiver's shadow a map gives: all of it where the receiver projects inside the
// map, short of a border made of a filter guard and then a blend band toward the next map out.
// shadows.h holds the same numbers.
float cascade_share(uint index,float3 position) {
    if((shadowFlags.x & (1u<<index))==0)return 0;
    float4 clipPosition=mul(float4(position,1),shadowMatrices[index]);
    float2 p=clipPosition.xy/clipPosition.w;
    float guard=(shadowSoft.y+4*shadowDepthExtent[index].w)*2/shadowDepthExtent[index].z;
    return saturate((1-max(abs(p.x),abs(p.y))-guard)/.1);
}
// The maps a receiver takes its shadow from, tightest first: the detail map (3), cascade 0, cascade 1 or the ring
// that stands for it, and the two far rings (shadowLayers; src/shadows.h ring_radius). Each gives what projects
// inside it, short of its border, and the next gives the rest, so casters wholly inside a map's own region are left
// out of the next map out (Cascade::covers). The view's own maps (those before shadowLayers.w) serve to
// shadowRange.x of view depth, fading over the last 8 m; the cached rings, squares around the camera drawn some
// frames ago, take what those leave and what lies past them, out to shadowRange.y from the eye. Without rings
// (shadowRange.z 0) cascade 1 takes all that the first two leave and nothing takes over past it. The soft filter
// is for the detail map and cascade 0, and for the third map where shadowSamples.z asks.
// How this is written decides how fast the whole lit shader runs, with shadows or without (2026-12-04, RTX 5090;
// doc/dynamic-shadows.md, "What the lit shader's speed hangs on"). Keep it one loop, so each filter is compiled
// once for each caller; keep its counter the same for every pixel; and never index shadowLayers by a variable.
// A call of the filters for each map with the rings after them ran the opaque pass a third slower, a counter
// that started later for far pixels 5% slower, and shadowLayers[k-2] ran the transparent pass 10% slower. After
// any change here, capture a heavy spot with everything else off and compare gpu_opaque_ms and gpu_transparent_ms.
float sun_cascades(float3 position,float3 normal,float3 faceNormal,float3 noise,bool soft) {
    float depth=dot(position,shadowForward.xyz);
    if(depth<.1 || (shadowRange.z==0 && depth>=shadowRange.x))return 1;
    // `left` is what the maps so far have not taken.
    float hidden=0,left=1;
    [loop]for(uint k=0;k<5 && left>0;++k) {
        uint index=k==0 ? 3 : k==1 ? 0 : k==2 ? shadowLayers.x : k==3 ? shadowLayers.y : shadowLayers.z;
        float share=k==2 && shadowRange.z==0 ? 1 : cascade_share(index,position);
        if(k<shadowLayers.w+2)share*=saturate((shadowRange.x-depth)/8);
        if(share>0) {
            float seen;
            if(soft && (k<2 || (k==2 && shadowSamples.z!=0)))seen=cascade_soft(index,position,normal,faceNormal,noise);
            else seen=cascade_visibility(index,position,normal);
            hidden+=left*share*(1-seen);left*=1-share;
        }
    }
    if(shadowRange.z!=0)hidden*=1-saturate((length(position)/shadowRange.y-.875)/.125);
    return 1-hidden;
}
float sun_visibility(float3 position,float3 geometricNormal) {
#ifdef PRISM_PICTURE
    return 1; // Avatar pictures: the maps are the main view's, and the picture's avatar stands where they say nothing true.
#endif
    if(shadowFlags.y==0 || shadowFlags.x==0)return 1;
    if(shadowFlags.w!=0)return cascade_visibility(2,position,geometricNormal);
    return sun_cascades(position,geometricNormal,geometricNormal,0,false);
}
// The same with soft shadows where `soft` is set and they are on. `normal` is the surface's
// smooth normal, `faceNormal` that of the face itself, towards the viewer; `pixel` seeds the noise.
float sun_visibility(float3 position,float3 normal,float3 faceNormal,float2 pixel,bool soft) {
#ifdef PRISM_PICTURE
    return 1;
#endif
    if(!soft || shadowSoft.x<=0 || shadowFlags.w!=0)return sun_visibility(position,normal);
    if(shadowFlags.y==0 || shadowFlags.x==0)return 1;
    return sun_cascades(position,normal,faceNormal,shadow_noise(pixel),true);
}
