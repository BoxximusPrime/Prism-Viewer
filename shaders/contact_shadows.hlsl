// Contact shadows: shadows too fine for the shadow maps (shadows.hlsli, projector_shadows.hlsli),
// found by marching the opaque depth a short way from each pixel towards the light: the sun, and each
// projector that casts a shadow. A march that passes just behind something the camera sees is taken
// to be in its shadow. The renderer runs this once the opaque pass has drawn; scene.hlsl reads the
// results in the next frame, at the place each surface had in this one, and multiplies each light's
// direct light by its own (as it does the ambient light by ambient_occlusion.hlsl's result).
cbuffer Contact : register(b0) {
    uint2 size;                     // of the scene, in pixels
    float projectionZ, projectionW; // view depth is projectionW/(device depth+projectionZ)
    float2 viewScale, viewOffset;   // view position at unit depth is uv*viewScale+viewOffset
    float3 sun;                     // towards the sun in view space: x right, y up, z into the screen; zero for none
    float reach;                    // metres marched
    uint noiseIndex;                // advances per frame only while temporal antialiasing averages it
    float thickness;                // metres behind a surface within which the march counts as shadowed
    uint steps;                     // depth samples along the march at most (march)
    uint projectorCount;            // of `projectors` in use
};
struct Projector {
    row_major float4x4 clip; // view position to the projector's clip space, whose w is the distance along its axis
    float4 light;            // xyz: where it shines from, in view space; w: the distance its shadow map begins at
    float4 limit;            // x: the distance its light ends at
};
cbuffer Projectors : register(b1) {Projector projectors[8];};
Texture2D<float> deviceDepth : register(t0);
SamplerState depthPoint : register(s0);
RWTexture2D<float2> result : register(u0); // share of the sun's light that arrives, view depth
// Share of each projector's light that arrives, in fifteenths: four bits a projector, two projectors to a channel.
RWTexture2D<unorm float4> projectorResult : register(u1);

float view_depth(int2 pixel) {return projectionW/(deviceDepth.Load(int3(clamp(pixel,0,int2(size)-1),0))+projectionZ);}
float3 view_position(float2 uv,float depth) {return float3((uv*viewScale+viewOffset)*depth,depth);}
// The view depth of what is seen at `uv`, from the four pixels about it. Device depth runs straight across the
// screen over a flat surface, so between pixels of one surface this is that surface's depth at `uv` itself,
// however steeply it is seen. Read at the nearest pixel's centre instead, a march along a surface seen at a slant
// found it up to half a pixel of its slope away, and needed a bias as large to pass over it: on ground seen from
// eye height that bias was more than anything standing on the ground is thick.
//
// Across the outline of something in front of something else the four give depths between the two that belong to
// neither, and a march along such an outline found a surface there: a faint streak beside whatever stood off a
// wall. So where the four are further apart than `range`, which is as thick as anything is taken to be, the depth
// is the nearest pixel's, carried towards `uv` at its own surface's slope: across and down alike, the lesser of
// the slope from the pixel beyond it and the slope to the next of the four, and none where those disagree in
// sign. On a face the two are one slope, and this is the face at `uv` as before; at an outline the lesser is the
// nearest pixel's own surface, which stops at the outline. (Taking the nearest pixel's depth as it stands put the
// half pixel of slope back on faces seen at a slant, as stripes in the shadow beneath them.)
float lesser(float a,float b) {return a*b<=0 ? 0 : abs(a)<abs(b) ? a : b;}
float depth_at(float2 uv,float range) {
    float2 at=uv*size-.5,corner=floor(at),part=at-corner;
    float4 d=deviceDepth.Gather(depthPoint,(corner+1)/size); // below left, below right, above right, above left
    float2 least=min(d.xy,d.zw),most=max(d.xy,d.zw);
    // The nearest and the furthest of them are projectionW*(high-low)/(low*high) apart in view depth.
    float low=min(least.x,least.y)+projectionZ,high=max(most.x,most.y)+projectionZ;
    float device=lerp(lerp(d.w,d.z,part.x),lerp(d.x,d.y,part.x),part.y);
    [branch] if(abs(projectionW)*(high-low)>range*low*high) {
        int2 side=int2(part>=.5),pixel=int2(corner)+side,outward=side*2-1,last=int2(size)-1;
        float2 row=side.y ? d.xy : d.wz,other=side.y ? d.wz : d.xy,toward=abs(part-side);
        float nearest=side.x ? row.y : row.x,across=(side.x ? row.x : row.y)-nearest,down=(side.x ? other.y : other.x)-nearest;
        float left=nearest-deviceDepth.Load(int3(clamp(pixel+int2(outward.x,0),0,last),0)),up=nearest-deviceDepth.Load(int3(clamp(pixel+int2(0,outward.y),0,last),0));
        device=nearest+lesser(left,across)*toward.x+lesser(up,down)*toward.y;
    }
    return projectionW/(device+projectionZ);
}
// The share of the light from `toward` that arrives at `origin`, by a march of `metres` that way. `pixelSize` is a
// pixel in metres at the surface; a sample counts as inside what is seen in front of it down to `range` behind its face.
float march(float3 origin,float3 toward,float metres,float pixelSize,float range,float noise) {
    // A sample for each pixel the march crosses, or as many as step through depth by two thirds of `range` where
    // that is more, and no more than the setting: far from the eye a march is a few pixels long, and the setting's
    // count there read the same depths again.
    float3 end=origin+toward*metres;
    float2 across=(end.xy/max(end.z,.01)-origin.xy/origin.z)/viewScale*size;
    uint count=uint(clamp(ceil(max(length(across),1.5*abs(end.z-origin.z)/range)),4.,float(steps)));
    // Where the march steps over pixels (close to the eye: 48 samples cross 200 of them from 0.8 m at 640 by 360),
    // one sample alone behind something is the corner of the thickness it is taken to have, met on some frames' noise
    // and not on others: a comb of false shadow beside the true one. There a sample counts in full only if the one
    // before was behind it too, and alone up to half the thickness behind it, less from there on: something thin is met by
    // one sample as well, and with a smaller share the shadows of rods a few millimetres across broke up into grain.
    float skips=length(across)/float(steps),shadow=0,before=0;
    for(uint i=0;i<count;++i) {
        // Closer together near the surface, where what casts the finest shadows is.
        float part=(i+noise)/count;
        float3 at=origin+toward*(metres*part*(.3+.7*part));
        if(at.z<=.01)break;
        float2 atUv=(at.xy/at.z-viewOffset)/viewScale;
        if(any(atUv<0) || any(atUv>=1))break;
        float behind=at.z-depth_at(atUv,range);
        // Behind what is seen there, but not so far that it may as well pass behind it untouched.
        float hit=saturate(behind/pixelSize)*saturate((range-behind)/(.25*range));
        // Fades out towards the end of the march, so the shadow has no hard far edge.
        // By the step at this sample, not the march's average: the first are a third as far apart, and there what stands
        // close on the surface is met more than once. Nothing changes where the average is a pixel or less.
        float lone=max(before,saturate(2-2*behind/range)),skipped=saturate(skips*min(1,.3+1.4*part)-1);
        shadow=max(shadow,min(hit,lerp(1,lone,skipped))*saturate(4*(1-part)));before=hit;
        if(shadow>=1)break;
    }
    return 1-shadow;
}

[numthreads(8,8,1)]
void contact(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy);
    float2 texel=1/float2(size),uv=(pixel+.5)*texel;
    float depth=view_depth(pixel),sky=projectionW/(1+projectionZ);
    result[pixel]=float2(1,depth);
    if(projectorCount)projectorResult[pixel]=1;
    if(depth>=.999*sky)return;
    // The surface's normal, from whichever neighbour each way is nearer in depth: the other may
    // belong to something else.
    float3 position=view_position(uv,depth);
    float left=view_depth(pixel-int2(1,0)),right=view_depth(pixel+int2(1,0)),top=view_depth(pixel-int2(0,1)),bottom=view_depth(pixel+int2(0,1));
    float3 across=abs(left-depth)<abs(right-depth) ? position-view_position(uv-float2(texel.x,0),left) : view_position(uv+float2(texel.x,0),right)-position;
    float3 down=abs(top-depth)<abs(bottom-depth) ? position-view_position(uv-float2(0,texel.y),top) : view_position(uv+float2(0,texel.y),bottom)-position;
    float3 normal=cross(across,down);
    float magnitude=dot(normal,normal);
    if(magnitude<1e-20)return;
    normal*=rsqrt(magnitude);
    float3 view=-normalize(position);
    if(dot(normal,view)<0)normal=-normal;
    // One pixel in metres at this depth. Under a few pixels of march there is nothing to find.
    float pixelSize=depth*viewScale.x*texel.x;
    if(reach<4*pixelSize)return;
    float3 origin=position+normal*pixelSize;
    // Stepped by an irrational amount per frame at every pixel, as shadows.hlsli's shadow_noise is: sliding the
    // noise across the screen keeps each pixel to five values, and the march showed as hatching in its fade.
    float noise=frac(52.9829189*frac(dot(float2(pixel),float2(.06711056,.00583715)))+.61803399*(noiseIndex%64));
    // What is seen is taken to be as thick as the setting says, and no thinner than it is wide where it shows at
    // all: two pixels. (Until 2026-12-13 it was the setting and 2 cm for every metre from the eye, which at 20 m
    // made a post 40 cm thick: whatever stood that near in front of a wall or a slope cast a band on it beside
    // itself, toward the light on screen, and the setting changed nothing past a few metres.)
    float range=thickness+2*pixelSize;
    // A surface a light barely reaches has nothing to lose, and a march along it finds only itself.
    if(dot(normal,sun)>=.05)result[pixel]=float2(march(origin,sun,reach,pixelSize,range,noise),depth);
    if(projectorCount==0)return;
    uint levels=0xffffffffu;
    for(uint k=0;k<projectorCount;++k) {
        Projector p=projectors[k];
        float4 c=mul(float4(position,1),p.clip);
        if(c.w<=p.light.w || c.w>=p.limit.x || any(abs(c.xy)>c.w))continue;
        float3 toward=p.light.xyz-position;
        float away=length(toward);
        toward/=away;
        if(dot(normal,toward)<.05)continue;
        // No further than where its shadow map begins: what is nearer the light than that casts nothing.
        float metres=min(reach,away*(1-p.light.w/c.w));
        if(metres<4*pixelSize)continue;
        // Rounded up or down by the same noise, so that the average over frames keeps what four bits cannot.
        uint level=min(uint(15*march(origin,toward,metres,pixelSize,range,noise)+noise),15);
        levels=(levels&~(15u<<(4*k)))|(level<<(4*k));
    }
    projectorResult[pixel]=float4(levels&255,(levels>>8)&255,(levels>>16)&255,levels>>24)/255.;
}
