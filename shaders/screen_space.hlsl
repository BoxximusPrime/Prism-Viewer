// Light found on screen: light bounced between nearby surfaces (screen-space global illumination)
// and what smooth surfaces reflect of the scene around them (screen-space reflections). Both come
// from the main view's opaque depth and colour, at half its size each way. The renderer runs these
// once the opaque pass has drawn; scene.hlsl reads the results in the next frame, at the place each
// surface had in this one (screen_place), as it does ambient_occlusion.hlsl's. Every pass is one
// dispatch over the screen: none of it depends on how many objects the scene holds.
cbuffer ScreenSpace : register(b0) {
    row_major float4x4 reproject;   // this frame's clip position (x, y, device depth, 1) to the previous frame's clip space
    uint2 sceneSize;                // the scene, in pixels
    uint2 size;                     // these passes' textures: half the scene each way
    float projectionZ, projectionW; // view depth is projectionW/(device depth+projectionZ)
    float2 viewScale, viewOffset;   // view position at unit depth is uv*viewScale+viewOffset
    uint noiseIndex;                // advances every frame
    uint mips;                      // levels in the view depth and colour textures
    float bounceRadius;             // metres within which surfaces light each other
    float bounceHistory;            // share of the previous frames' bounced light kept; zero when there is none
    uint bounceSlices, bounceSteps; // directions searched around each pixel, and samples taken each way along one
    float reflectReach;             // metres a reflected ray is followed
    float reflectThickness;         // metres behind a surface within which a ray counts as meeting it
    uint reflectSteps;              // depth samples along a ray; zero when there are no reflections
    uint reflectNoise;              // advances per frame only under temporal antialiasing
    float4 worldToView[3];          // the view's axes in the world, for the normals the faces were lit with
    float2 jitter,jitterBefore;     // temporal antialiasing's shift of this frame and the last, in scene pixels
    float reflectHistory;           // frames of reflections averaged; zero when there are none to join
    float3 unused;
};
static const float pi=3.14159265,halfPi=1.57079633;
// Nothing brighter than this is passed on, so that one glint cannot light a room.
static const float brightest=64;
// x right, y up, z into the screen.
float3 view_position(float2 uv,float depth) {return float3((uv*viewScale+viewOffset)*depth,depth);}
float2 view_uv(float3 position) {return (position.xy/position.z-viewOffset)/viewScale;}
float sky_depth() {return projectionW/(1+projectionZ);}
float2 pixel_noise(uint2 pixel,uint index) {
    float2 seed=float2(pixel)+5.588238*(index%64);
    return frac(52.9829189*frac(float2(dot(seed,float2(.06711056,.00583715)),dot(seed.yx+float2(47.3,113.7),float2(.06711056,.00583715)))));
}

#ifdef PREPARE
// The view depth, colour and normal the other passes read, with smaller levels for samples taken far
// from a pixel. Each texel of the full-size level is the top left of its four scene pixels: its depth,
// a real surface, its normal, and the four's colour.
Texture2D<float> deviceDepth : register(t0);
Texture2D<float4> sceneColor : register(t1);
SamplerState linearClamp : register(s0);
RWTexture2D<float> depth0 : register(u0);
RWTexture2D<float> depth1 : register(u1);
RWTexture2D<float> depth2 : register(u2);
RWTexture2D<float> depth3 : register(u3);
RWTexture2D<float4> color0 : register(u4);
RWTexture2D<float4> color1 : register(u5);
RWTexture2D<float4> color2 : register(u6);
RWTexture2D<float4> color3 : register(u7);
RWTexture2D<snorm float4> normal0 : register(u8);
RWTexture2D<snorm float4> normal1 : register(u9);
RWTexture2D<snorm float4> normal2 : register(u10);
RWTexture2D<snorm float4> normal3 : register(u11);
Texture2D<uint> litNormal : register(t2);        // the normal each opaque face was lit with (scene.hlsl, packed_normal)
RWTexture2D<snorm float4> shading0 : register(u12); // MIRROR's normal and how much its four pixels agree
groupshared float4 scratch[8][8];        // colour, view depth
groupshared float3 scratchNormal[8][8];
float scene_depth(int2 pixel) {return projectionW/(deviceDepth.Load(int3(pixel,0))+projectionZ);}
float3 scene_position(int2 pixel,float depth) {return view_position((pixel+.5)/float2(sceneSize),depth);}
// The scene pixel's normal, towards the eye, from whichever neighbour each way is nearer in depth: the
// other may belong to something else.
float3 scene_normal(int2 pixel,float depth) {
    int2 limit=int2(sceneSize)-1;
    float3 position=scene_position(pixel,depth);
    float left=scene_depth(int2(max(pixel.x-1,0),pixel.y)),right=scene_depth(int2(min(pixel.x+1,limit.x),pixel.y));
    float top=scene_depth(int2(pixel.x,max(pixel.y-1,0))),bottom=scene_depth(int2(pixel.x,min(pixel.y+1,limit.y)));
    bool useLeft=pixel.x==limit.x || (pixel.x>0 && abs(left-depth)<abs(right-depth));
    bool useTop=pixel.y==limit.y || (pixel.y>0 && abs(top-depth)<abs(bottom-depth));
    float3 across=useLeft ? position-scene_position(pixel-int2(1,0),left) : scene_position(pixel+int2(1,0),right)-position;
    float3 down=useTop ? position-scene_position(pixel-int2(0,1),top) : scene_position(pixel+int2(0,1),bottom)-position;
    float3 normal=cross(across,down);
    float magnitude=dot(normal,normal);
    normal=magnitude>1e-20 ? normal*rsqrt(magnitude) : float3(0,0,-1);
    return dot(normal,position)>0 ? -normal : normal;
}
// The normal a scene pixel's face was lit with, in view space (w 1), or none (w 0) where nothing wrote one.
float4 lit_normal(int2 pixel) {
    uint packed=litNormal.Load(int3(pixel,0));
    if((packed>>30)==0)return 0;
    float2 p=float2(packed&32767,(packed>>15)&32767)/32767*2-1;
    float3 n=float3(p,1-abs(p.x)-abs(p.y));
    float fold=saturate(-n.z);n.xy+=float2(n.x>=0 ? -fold : fold,n.y>=0 ? -fold : fold);
    n=normalize(n);
    return float4(dot(worldToView[0].xyz,n),dot(worldToView[1].xyz,n),dot(worldToView[2].xyz,n),1);
}
// The lit normals of a texel's four scene pixels that lie on the surface of the first (whose depth and face it
// keeps), averaged. Their average is shorter the more they disagree, through detail finer than a texel: w is its
// length, which MIRROR spreads its rays by. The face's own normal where none was written, or where the one written
// turns from the face (something drawn without one, or a stale target).
float4 shading_normal(int2 source,float depth,float3 face) {
    int2 limit=int2(sceneSize)-1;
    float3 sum=0;float total=0;
    for(uint i=0;i<4;++i) {
        int2 pixel=min(source+int2(i&1,i>>1),limit);
        float4 n=lit_normal(pixel);
        float near=i==0 ? 1 : saturate(2-abs(scene_depth(pixel)-depth)/(.01*depth+.005));
        float weight=dot(n.xyz,face)>.1 ? n.w*near : 0;
        sum+=n.xyz*weight;total+=weight;
    }
    if(total<=0)return float4(face,1);
    float3 mean=sum/total;float agreement=length(mean);
    return float4(mean/max(agreement,1e-6),agreement);
}
// A smaller level leans towards the far surfaces of its four texels and their colours: one standing
// well in front of the others would otherwise stand in for all of them (as in ambient_occlusion.hlsl).
float4 lean(float4 depths) {
    float radius=.75*bounceRadius,range=.6*radius;
    float farthest=max(max(depths.x,depths.y),max(depths.z,depths.w));
    float4 weights=saturate((depths-farthest)/range+(radius-range)/range+1);
    return weights/dot(weights,1);
}
// The four texels `step` apart from `at` reduced into it, written to `color` and `depth` (and `normal`) by the caller.
void reduce(uint2 at,uint step,out float4 value,out float3 normal) {
    float4 a=scratch[at.x][at.y],b=scratch[at.x+step][at.y],c=scratch[at.x][at.y+step],d=scratch[at.x+step][at.y+step];
    float4 weights=lean(float4(a.w,b.w,c.w,d.w));
    value=weights.x*a+weights.y*b+weights.z*c+weights.w*d;
    normal=weights.x*scratchNormal[at.x][at.y]+weights.y*scratchNormal[at.x+step][at.y]+weights.z*scratchNormal[at.x][at.y+step]+weights.w*scratchNormal[at.x+step][at.y+step];
    float magnitude=dot(normal,normal);
    normal=magnitude>1e-12 ? normal*rsqrt(magnitude) : float3(0,0,-1);
}
// Each thread writes one texel of the full-size level; the group reduces the rest.
[numthreads(8,8,1)]
void prepare(uint3 thread : SV_DispatchThreadID,uint3 local : SV_GroupThreadID) {
    uint2 pixel=thread.xy,at=local.xy,source=min(pixel*2,sceneSize-1);
    float depth=scene_depth(int2(source));
    float3 color=clamp(sceneColor.SampleLevel(linearClamp,(source+1)/float2(sceneSize),0).rgb,0,brightest);
    float3 normal=scene_normal(int2(source),depth);
    float4 value=float4(color,depth);
    depth0[pixel]=depth;color0[pixel]=float4(color,1);normal0[pixel]=float4(normal,0);
    if(reflectSteps>0)shading0[pixel]=shading_normal(int2(source),depth,normal);
    scratch[at.x][at.y]=value;scratchNormal[at.x][at.y]=normal;
    GroupMemoryBarrierWithGroupSync();
    if(all(at%2==0)) {
        reduce(at,1,value,normal);
        depth1[pixel/2]=value.w;color1[pixel/2]=float4(value.rgb,1);normal1[pixel/2]=float4(normal,0);
        scratch[at.x][at.y]=value;scratchNormal[at.x][at.y]=normal;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at%4==0)) {
        reduce(at,2,value,normal);
        depth2[pixel/4]=value.w;color2[pixel/4]=float4(value.rgb,1);normal2[pixel/4]=float4(normal,0);
        scratch[at.x][at.y]=value;scratchNormal[at.x][at.y]=normal;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at%8==0)) {
        reduce(at,4,value,normal);
        depth3[pixel/8]=value.w;color3[pixel/8]=float4(value.rgb,1);normal3[pixel/8]=float4(normal,0);
    }
}
#endif

#if defined(BOUNCE) || defined(MIRROR)
Texture2D<float> viewDepth : register(t0);
Texture2D<float4> viewNormal : register(t2); // towards the eye (PREPARE)
SamplerState pointClamp : register(s0);
float3 surface_normal(int2 pixel) {return normalize(viewNormal.Load(int3(pixel,0)).xyz+float3(0,0,-1e-4));}
#endif

#ifdef BOUNCE
// Bounced light. The search is ambient_occlusion.hlsl's: along a few directions on screen, the depth
// samples that rise above the horizon found so far hide a slice of the sky from the pixel. Here each
// such sample also sends the pixel its own colour, over the slice it newly hides, weighted as light
// arriving at that angle is. The result is what the surface receives from its surroundings on screen,
// in the units of the ambient light it is added to.
// The screen shows the faces turned to the camera. A face turned away from the pixel (the front of the
// next slab, seen from inside the gap between them) sends nothing: what the pixel sees there is a face
// the camera does not, and scene.hlsl's ambient occlusion keeps its own estimate for that.
Texture2D<float4> radiance : register(t1);
RWTexture2D<float4> result : register(u0); // bounced light, and one frame (GATHER counts them)
float fast_acos(float x) {
    float magnitude=abs(x),value=(-.156583*magnitude+halfPi)*sqrt(saturate(1-magnitude));
    return x>=0 ? value : pi-value;
}
// Whether the face at a sample turns to the pixel, `direction` running from the pixel to it: one seen
// from behind sends nothing, one seen at all sends all its light (a matte face looks as bright from any
// side it shows), with a little room for normals found from depth.
float facing(float2 uv,float level,float3 direction) {return saturate(8*dot(viewNormal.SampleLevel(pointClamp,uv,level).xyz,-direction)+.2);}
[numthreads(8,8,1)]
void bounce(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy);
    float2 texel=1/float2(size),uv=(pixel+.5)*texel;
    float depth=viewDepth.Load(int3(pixel,0));
    result[pixel]=float4(0,0,0,1);
    // The radius in pixels at this depth; close to the eye it is held to a third of the screen's height.
    float screenRadius=min(bounceRadius/(depth*viewScale.x*texel.x),.35*size.y);
    if(depth>=.999*sky_depth() || screenRadius<2)return;
    float3 normal=surface_normal(pixel);
    // A little towards the eye, so the surface does not rise above itself through depth rounding.
    float3 center=view_position(uv,depth*.9999),view=normalize(-center);
    float range=.6*bounceRadius,falloffMul=-1/range,falloffAdd=(bounceRadius-range)/range+1;
    float2 dither=pixel_noise(thread.xy,noiseIndex);
    // Samples start past the pixel itself.
    float nearest=1.3/screenRadius;
    float3 light=0;float whole=0;
    for(uint slice=0;slice<bounceSlices;++slice) {
        // A half-plane through the eye and the pixel, at this angle on screen.
        float phi=(slice+dither.x)/bounceSlices*pi,cosPhi=cos(phi),sinPhi=sin(phi);
        float2 omega=float2(cosPhi,-sinPhi)*screenRadius;
        float3 direction=float3(cosPhi,sinPhi,0);
        float3 across=direction-dot(direction,view)*view;
        float3 axis=normalize(cross(across,view));
        // The normal within that plane, and its angle from the view vector.
        float3 projected=normal-axis*dot(normal,axis);
        float projectedLength=length(projected);
        float cosNormal=saturate(dot(projected,view)/max(projectedLength,1e-6));
        float n=sign(dot(across,projected))*fast_acos(cosNormal),sinNormal=sin(n);
        // The cosine-weighted share of the slice between the view vector and a horizon at angle h.
        #define ARC(h) ((cosNormal+2*(h)*sinNormal-cos(2*(h)-n))/4)
        // The horizon each way starts at the surface's own tangent, with all of its side open.
        float low0=cos(n+halfPi),low1=cos(n-halfPi),horizon0=low0,horizon1=low1;
        float open0=ARC(n+halfPi),open1=ARC(n-halfPi);
        whole+=projectedLength*(open0+open1);
        float3 found=0;
        for(uint i=0;i<bounceSteps;++i) {
            float along=(i+frac(dither.y+(slice+i*bounceSteps)*.6180339887498948))/bounceSteps;
            along=along*along+nearest;
            float2 offset=along*omega;
            // Farther samples read smaller levels: steadier, and kinder to the texture cache.
            float level=clamp(log2(length(offset))-3.3,0,float(mips-1));
            offset=round(offset)*texel;
            float2 uv0=uv+offset,uv1=uv-offset;
            if(all(uv0>0) && all(uv0<1)) {
                float3 delta=view_position(uv0,viewDepth.SampleLevel(pointClamp,uv0,level))-center;
                float reach=length(delta);
                // Surfaces past the radius send nothing, and fade out approaching it.
                float height=lerp(low0,dot(delta/reach,view),saturate(reach*falloffMul+falloffAdd));
                if(height>horizon0) {
                    float arc=ARC(n+clamp(fast_acos(height)-n,-halfPi,halfPi));
                    found+=radiance.SampleLevel(pointClamp,uv0,level).rgb*(max(open0-arc,0)*facing(uv0,level,delta/reach));
                    open0=arc;horizon0=height;
                }
            }
            if(all(uv1>0) && all(uv1<1)) {
                float3 delta=view_position(uv1,viewDepth.SampleLevel(pointClamp,uv1,level))-center;
                float reach=length(delta);
                float height=lerp(low1,dot(delta/reach,view),saturate(reach*falloffMul+falloffAdd));
                if(height>horizon1) {
                    float arc=ARC(n+clamp(-fast_acos(height)-n,-halfPi,halfPi));
                    found+=radiance.SampleLevel(pointClamp,uv1,level).rgb*(max(open1-arc,0)*facing(uv1,level,delta/reach));
                    open1=arc;horizon1=height;
                }
            }
        }
        light+=projectedLength*found;
    }
    // Over every direction an open surface's slices come to one (as in ambient_occlusion.hlsl), but a few
    // directions scatter about it: the light is taken over what these directions would give an open
    // surface, which steadies it.
    result[pixel]=float4(light/max(whole,1e-4),1);
}
#endif

#ifdef GATHER
// This frame's bounced light joins what earlier frames found at the same place, which steadies the few
// samples each frame takes. A surface that was hidden or elsewhere then starts afresh. Alpha counts the
// frames the result holds: a fresh one takes each new frame as an equal share until it holds as many as
// the steadiness keeps (1/(1-steadiness)), so it settles in a few frames rather than keeping its first
// frame's noise for many.
Texture2D<float4> current : register(t0);
Texture2D<float4> history : register(t1);
Texture2D<float> viewDepth : register(t2);    // this frame's (PREPARE)
Texture2D<float> historyDepth : register(t3); // the view depth `history` was found at
SamplerState linearClamp : register(s0);
RWTexture2D<float4> result : register(u0);
RWTexture2D<float> resultDepth : register(u1);
[numthreads(8,8,1)]
void gather(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy);
    float4 now=current.Load(int3(pixel,0));
    float depth=viewDepth.Load(int3(pixel,0));
    if(bounceHistory>0 && depth<.999*sky_depth()) {
        float2 uv=(pixel+.5)/float2(size);
        // The clip position is this frame's over its view depth, so the previous frame's comes out over it too.
        float4 clip=mul(float4(uv.x*2-1,1-uv.y*2,projectionW/depth-projectionZ,1),reproject);
        float2 before=clip.xy/clip.w*float2(.5,-.5)+.5;
        if(clip.w>0 && all(before>0) && all(before<1)) {
            float4 old=history.SampleLevel(linearClamp,before,0);
            float oldDepth=historyDepth.SampleLevel(linearClamp,before,0),expected=clip.w*depth;
            float frames=min(old.a*saturate(2-abs(oldDepth-expected)/(.03*expected+.03)),bounceHistory/(1-bounceHistory))+1;
            now=float4(lerp(now.rgb,old.rgb,1-1/frames),frames);
        }
    }
    result[pixel]=now;resultDepth[pixel]=depth;
}
#endif

#ifdef SMOOTH
// A blur that stays on the pixel's own surface: a neighbour counts by how near it lies to the plane
// through the pixel and how nearly it faces the same way, so light does not cross a corner. Run twice,
// the second time (STRIDE 2) over neighbours twice as far.
Texture2D<float4> source : register(t0);
Texture2D<float> viewDepth : register(t1);
Texture2D<float4> viewNormal : register(t2);
RWTexture2D<float4> result : register(u0);
[numthreads(8,8,1)]
void smooth(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy),limit=int2(size)-1;
    #define PLACE(x,y) int3(clamp(pixel+int2(x,y),0,limit),0)
    float depth=viewDepth.Load(PLACE(0,0));
    float3 normal=viewNormal.Load(PLACE(0,0)).xyz;
    // The surface's slope in depth per pixel, from whichever neighbour each way is nearer in depth.
    float left=depth-viewDepth.Load(PLACE(-1,0)),right=viewDepth.Load(PLACE(1,0))-depth,top=depth-viewDepth.Load(PLACE(0,-1)),bottom=viewDepth.Load(PLACE(0,1))-depth;
    float2 slope=float2(abs(left)<abs(right) ? left : right,abs(top)<abs(bottom) ? top : bottom);
    float tolerance=(.01*depth+.005)*STRIDE;
    float4 sum=source.Load(PLACE(0,0));float total=1;
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x)if(x!=0 || y!=0) {
        float other=viewDepth.Load(PLACE(x*STRIDE,y*STRIDE));
        float alike=saturate(dot(viewNormal.Load(PLACE(x*STRIDE,y*STRIDE)).xyz,normal));alike*=alike;
        float weight=saturate(1-abs(other-depth-dot(slope,float2(x,y)*STRIDE))/tolerance)*alike*alike;
        sum+=source.Load(PLACE(x*STRIDE,y*STRIDE))*weight;total+=weight;
    }
    result[pixel]=sum/total;
}
#endif

#ifdef MIRROR
// Reflections: each pixel's mirror image of the scene. A ray leaves the surface along its reflection
// of the view and is followed across the screen until it passes just behind something the camera
// sees, whose colour it takes. What the screen does not hold (the far sides of things, whatever is
// off screen or hidden) is left to the reflection probes: the result says how surely it was found.
// The surface's own roughness is not known here; scene.hlsl reads a blurred level for rough surfaces.
// The ray leaves along the normal the face was lit with (PREPARE, shading0): smooth across a curved surface's
// facets and bent by its normal map, as the reflection probes see it. Where the four scene pixels under a texel
// had normals that disagree, each frame's ray takes a different one of the spread they had, for STEADY
// to average. Where it starts, and what it must leave, is the face that depth gives.
Texture2D<float4> sceneColor : register(t1);
Texture2D<float4> shadingNormal : register(t3);
SamplerState linearClamp : register(s1);
RWTexture2D<float4> result : register(u0); // the colour found times how surely, and how surely
RWTexture2D<float> met : register(u1);     // metres from the surface to what the ray met, negative where its rays are spread (STEADY)
[numthreads(8,8,1)]
void mirror(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy);
    float2 texel=1/float2(size),uv=(pixel+.5)*texel;
    float depth=viewDepth.Load(int3(pixel,0));
    float4 lit=shadingNormal.Load(int3(pixel,0));
    float side=lit.w<.995 ? -1 : 1;
    result[pixel]=0;met[pixel]=side*1e-3;
    if(depth>=.999*sky_depth())return;
    float3 position=view_position(uv,depth),face=surface_normal(pixel);
    float3 normal=normalize(lit.xyz+float3(0,0,-1e-4));
    // Toksvig: an average of unit normals as long as `agreement` has a variance of slopes about (1-a)/a. A disc
    // of slopes sqrt(2) times its root has the same.
    [branch] if(lit.w<.999) {
        // Each frame's step from the last fills the disc evenly, which steadies in far fewer frames than chance does.
        float2 turn=frac(pixel_noise(thread.xy,32)+reflectNoise*float2(.75487767,.56984029));
        float spread=min(1.4142*sqrt((1-lit.w)/max(lit.w,.1)),1)*sqrt(turn.y),angle=2*pi*turn.x;
        float3 across=normalize(cross(normal,abs(normal.y)<.9 ? float3(0,1,0) : float3(1,0,0)));
        normal=normalize(normal+(across*cos(angle)+cross(normal,across)*sin(angle))*spread);
    }
    float3 incident=normalize(position),ray=reflect(incident,normal);
    // A normal bent from the face can turn the ray into the face itself: it leaves it at a grazing angle instead.
    float leaving=dot(ray,face);
    if(leaving<.05)ray=normalize(ray+face*(.05-leaving));
    // A ray coming back towards the eye meets the far sides of things, which the screen does not hold.
    float sure=saturate(1+4*ray.z);
    if(sure<=0)return;
    // Depth is read at pixel centres: on a surface seen at a slant that is off by its slope, so the ray
    // starts that far clear of it.
    float pixelSize=depth*viewScale.x*texel.x,facing=saturate(dot(face,-incident));
    float3 origin=position+face*pixelSize*(1+sqrt(1-facing*facing));
    // As far as it is followed, stopping short of the plane of the eye.
    float reach=ray.z<0 ? min(reflectReach,.95*(origin.z-.1)/-ray.z) : reflectReach;
    float3 end=origin+ray*reach;
    float2 from=view_uv(origin),span=view_uv(end)-from;
    float inverseFrom=1/origin.z,inverseTo=1/end.z;
    // And no further than the edge of the screen.
    float2 exits=float2(span.x>0 ? (1-from.x)/span.x : span.x<0 ? -from.x/span.x : 1,span.y>0 ? (1-from.y)/span.y : span.y<0 ? -from.y/span.y : 1);
    float last=min(1,min(exits.x,exits.y));
    if(reach<=0 || last<=0)return;
    // Samples no closer together than a pixel and a half.
    uint count=min(reflectSteps,uint(length(span*last*float2(size))/1.5));
    float noise=frac(pixel_noise(thread.xy,0).x+reflectNoise*.61803399);
    float previous=0,found=-1;
    // Once the ray has gone behind something without meeting it, it meets nothing until it comes out again.
    bool hidden=false;
    for(uint i=0;i<count && found<0;++i) {
        // Closer together near the surface, where what stands on it is.
        float part=(i+noise)/count,t=last*part*(.3+.7*part);
        float rayDepth=1/lerp(inverseFrom,inverseTo,t);
        float behind=rayDepth-viewDepth.SampleLevel(pointClamp,from+span*t,0);
        if(behind<=0)hidden=false;
        else if(!hidden) {
            // Somewhere since the last sample the ray went behind what is seen: halve the stretch to find where. However
            // far behind it is by now: a wall seen at a slant comes toward the eye within a step as the ray goes away from
            // it, and a limit on the ray's own depth alone lost it on some frames' noise (a speck of sky in the mirror image).
            float front=previous,back=t;
            for(uint j=0;j<5;++j) {
                float middle=.5*(front+back);
                if(1/lerp(inverseFrom,inverseTo,middle)>viewDepth.SampleLevel(pointClamp,from+span*middle,0))back=middle;else front=middle;
            }
            // Met, if it is just behind the surface there; otherwise it passed behind an edge.
            float reached=1/lerp(inverseFrom,inverseTo,back);
            if(reached-viewDepth.SampleLevel(pointClamp,from+span*back,0)<reflectThickness+.01*reached)found=back;else hidden=true;
        }
        previous=t;
    }
    if(found<0)return;
    float2 at=from+span*found,edge=min(at,1-at);
    // Fades out towards the screen's edges and the end of the ray, so reflections have no hard border.
    sure*=saturate(min(edge.x,edge.y)/.08)*saturate(4*(1-found/last));
    // The texel is the top left of its four scene pixels (PREPARE).
    float3 color=clamp(sceneColor.SampleLevel(linearClamp,(at*size*2-.5)/float2(sceneSize),0).rgb,0,brightest);
    result[pixel]=float4(color*sure,sure);
    met[pixel]=side*max(length(view_position(at,1/lerp(inverseFrom,inverseTo,found))-position),1e-3);
}
#endif

#ifdef STEADY
// Reflections joined with what earlier frames found. One frame's flicker on their own: a ray's few samples meet a thin
// thing, or the last of a wall before its edge, on some frames' noise and not on others', and temporal antialiasing's shift
// moves the half-size picture they are found in by up to a texel of the window's. Antialiasing cannot average that: it sees
// a still surface whose colour keeps changing. So the result is kept where the picture would be unshifted (scene.hlsl takes
// the shift off again as it reads), and each frame's is brought there first.
Texture2D<float4> current : register(t0);    // MIRROR's
Texture2D<float> met : register(t1);
Texture2D<float> viewDepth : register(t2);
Texture2D<float4> history : register(t3);
Texture2D<float2> historySurface : register(t4); // the view depth it was found at, and how many frames it holds
SamplerState linearClamp : register(s0);
RWTexture2D<float4> result : register(u0);
RWTexture2D<float4> kept : register(u1);
RWTexture2D<float2> keptSurface : register(u2);
// Where a point seen at `uv`, at this view depth, was in the last frame's results, and its view depth then (z; negative: behind the eye).
float3 place_before(float2 uv,float depth) {
    float4 clip=mul(float4(uv.x*2-1,1-uv.y*2,projectionW/depth-projectionZ,1),reproject);
    if(clip.w<=0)return float3(0,0,-1);
    // A texel is the top left of its four scene pixels.
    float2 scene=(clip.xy/clip.w*float2(.5,-.5)+.5)*float2(sceneSize)-jitterBefore;
    return float3((scene*.5+.25)/float2(size),clip.w*depth);
}
float luminance(float3 color) {return dot(color,float3(.2126,.7152,.0722));}
bool inside(float3 at) {return at.z>0 && all(at.xy>0) && all(at.xy<1);}
[numthreads(8,8,1)]
void steady(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy),limit=int2(size)-1;
    float2 place=pixel+.5*jitter,part=frac(place);
    int2 corner=int2(floor(place)),centre=clamp(int2(floor(place+.5)),0,limit);
    float depth=viewDepth.Load(int3(centre,0));
    float4 now=0;float total=0;
    [unroll] for(int i=0;i<4;++i) {
        int2 at=clamp(corner+int2(i&1,i>>1),0,limit);
        float weight=((i&1) ? part.x : 1-part.x)*((i>>1) ? part.y : 1-part.y)*saturate(1-abs(viewDepth.Load(int3(at,0))-depth)/(.04*depth+.04));
        now+=current.Load(int3(at,0))*weight;total+=weight;
    }
    now/=max(total,1e-4);
    float frames=1,rough=0;
    if(reflectHistory>0 && depth<.999*sky_depth()) {
        // What lies around it this frame, and how far off that is.
        float4 mean=0,square=0,pooled=0;float count=0,distance=0,found=0,alike=0;
        for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x) {
            int2 at=clamp(centre+int2(x,y),0,limit);
            float weight=saturate(1-abs(viewDepth.Load(int3(at,0))-depth)/(.08*depth+.04));
            float4 value=current.Load(int3(at,0));
            mean+=value*weight;square+=value*value*weight;count+=weight;
            float way=met.Load(int3(at,0));
            distance+=abs(way)*value.a*weight;found+=value.a*weight;
            // One ray that meets a lamp is far brighter than all the others: here and below bright ones count for less, or each is a speck.
            float share=way<0 ? weight/(1+luminance(value.rgb)) : 0;
            pooled+=value*share;alike+=share;rough+=way<0 ? weight : 0;
        }
        // Where fine detail spreads the rays there is no sharp picture to lose: a texel takes its neighbours' as its own.
        rough/=count;now=lerp(now,pooled/max(alike,1e-6),alike>0 ? rough : 0);
        mean/=count;distance/=max(found,1e-4);
        float4 spread=sqrt(max(square/count-mean*mean,0));
        float2 uv=(pixel*2+.5+jitter)/float2(sceneSize);
        float3 surface=place_before(uv,depth);
        [branch] if(inside(surface)) {
            // As the eye moves a mirror image moves with what it shows, as if that stood behind the surface, not with the
            // surface; in a curved one, somewhere between. Whichever of the two is nearer to what is found now.
            float3 image=place_before(uv,depth*(1+distance/length(view_position(uv,depth))));
            float4 old=history.SampleLevel(linearClamp,surface.xy,0);
            float moved=length((surface.xy-(pixel+.5)/float2(size))*float2(size));
            if(inside(image)) {
                float4 other=history.SampleLevel(linearClamp,image.xy,0);
                if(dot(abs(other-mean),1)<=dot(abs(old-mean),1)) {old=other;moved=length((image.xy-(pixel+.5)/float2(size))*float2(size));}
            }
            float2 before=historySurface.SampleLevel(linearClamp,surface.xy,0);
            float same=saturate(2-abs(before.x-surface.z)/(.03*surface.z+.03));
            // It is held to what is found around it now, so nothing trails behind: tightly while the picture moves, and
            // loosely while it is still, where a thin thing may be missed by every ray near it for a frame.
            float moving=saturate(moved);
            float4 held=clamp(old,mean-1.5*spread,mean+1.5*spread);
            old=lerp(old,held,lerp(lerp(.1,.02,rough),1,moving));
            frames=min(before.y*same,reflectHistory*(1+rough)*(1-.5*moving)-1)+1;
            float2 weight=float2(1-1/frames,1/frames)/(1+float2(luminance(old.rgb),luminance(now.rgb)));
            now=(old*weight.x+now*weight.y)/(weight.x+weight.y);
        }
    }
    result[pixel]=now;kept[pixel]=now;keptSurface[pixel]=float2(depth,frames);
}
#endif

#ifdef SPREAD
// Smaller levels of the reflections, each the average of four texels of the last: scene.hlsl reads a
// smaller level the rougher the surface, which spreads what it reflects.
Texture2D<float4> source : register(t0); // the full-size level
RWTexture2D<float4> level1 : register(u0);
RWTexture2D<float4> level2 : register(u1);
RWTexture2D<float4> level3 : register(u2);
RWTexture2D<float4> level4 : register(u3);
groupshared float4 scratch[8][8];
// Each thread writes one texel of the first smaller level; the group reduces the rest.
[numthreads(8,8,1)]
void spread(uint3 thread : SV_DispatchThreadID,uint3 local : SV_GroupThreadID) {
    uint2 base=thread.xy,at=local.xy;
    int2 pixel=int2(base*2),limit=int2(size)-1;
    float4 value=.25*(source.Load(int3(min(pixel,limit),0))+source.Load(int3(min(pixel+int2(1,0),limit),0))+
        source.Load(int3(min(pixel+int2(0,1),limit),0))+source.Load(int3(min(pixel+int2(1,1),limit),0)));
    level1[base]=value;scratch[at.x][at.y]=value;
    GroupMemoryBarrierWithGroupSync();
    if(all(at%2==0)) {
        value=.25*(scratch[at.x][at.y]+scratch[at.x+1][at.y]+scratch[at.x][at.y+1]+scratch[at.x+1][at.y+1]);
        level2[base/2]=value;scratch[at.x][at.y]=value;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at%4==0)) {
        value=.25*(scratch[at.x][at.y]+scratch[at.x+2][at.y]+scratch[at.x][at.y+2]+scratch[at.x+2][at.y+2]);
        level3[base/4]=value;scratch[at.x][at.y]=value;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at%8==0))
        level4[base/8]=.25*(scratch[at.x][at.y]+scratch[at.x+4][at.y]+scratch[at.x][at.y+4]+scratch[at.x+4][at.y+4]);
}
#endif
