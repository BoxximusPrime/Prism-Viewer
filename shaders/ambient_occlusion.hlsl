// Ambient occlusion: how much of the sky's light each opaque surface can see, estimated from the
// depth buffer. The method is ground-truth ambient occlusion (Jimenez et al., "Practical Real-Time
// Strategies for Accurate Indirect Occlusion", 2016) arranged as in Intel's XeGTAO (MIT licence,
// github.com/GameTechDev/XeGTAO): view depth with a filtered mip chain (prefilter), a horizon
// search around each pixel (occlusion), and a blur that stops at depth edges (denoise).
// The renderer runs it once the opaque pass has drawn; scene.hlsl reads the result in the next
// frame, at the place each surface had in this one, and applies it to ambient light only.
cbuffer Occlusion : register(b0) {
    uint2 size;                     // of the scene, in pixels
    float projectionZ, projectionW; // view depth is projectionW/(device depth+projectionZ)
    float2 viewScale, viewOffset;   // view position at unit depth is uv*viewScale+viewOffset
    uint noiseIndex;                // advances per frame only while temporal antialiasing averages it
    uint mips;                      // levels in the view depth texture
    float blur;                     // weight of a pixel's own value in the blur
    float effectRadius;             // metres within which geometry occludes
    float falloffShare;             // share of that radius over which its effect fades out
    float power;                    // exponent on the result
};
// The working textures are 8-bit: occlusion is stored against this headroom.
static const float termScale=1.5;

#ifdef PREFILTER
Texture2D<float> deviceDepth : register(t0);
RWTexture2D<float> level0 : register(u0);
RWTexture2D<float> level1 : register(u1);
RWTexture2D<float> level2 : register(u2);
RWTexture2D<float> level3 : register(u3);
RWTexture2D<float> level4 : register(u4);
groupshared float scratch[8][8];
float view_depth(uint2 pixel) {return projectionW/(deviceDepth.Load(int3(min(pixel,size-1),0))+projectionZ);}
// A smaller level keeps the far surface of its four texels: one standing well in front of the
// others would otherwise occlude everything sampled through that level.
float filtered(float4 depths) {
    float radius=.75*effectRadius,range=falloffShare*radius;
    float farthest=max(max(depths.x,depths.y),max(depths.z,depths.w));
    float4 weights=saturate((depths-farthest)/range+(radius-range)/range+1);
    return dot(weights,depths)/dot(weights,1);
}
// Each thread writes four texels of the full-size level and one of the next; the group reduces the rest.
[numthreads(8,8,1)]
void prefilter(uint3 thread : SV_DispatchThreadID,uint3 local : SV_GroupThreadID) {
    uint2 base=thread.xy,pixel=base*2,at=local.xy;
    float4 depths=float4(view_depth(pixel),view_depth(pixel+uint2(1,0)),view_depth(pixel+uint2(0,1)),view_depth(pixel+uint2(1,1)));
    level0[pixel]=depths.x;level0[pixel+uint2(1,0)]=depths.y;level0[pixel+uint2(0,1)]=depths.z;level0[pixel+uint2(1,1)]=depths.w;
    float value=filtered(depths);
    level1[base]=value;scratch[at.x][at.y]=value;
    GroupMemoryBarrierWithGroupSync();
    if(all(at%2==0)) {
        value=filtered(float4(scratch[at.x][at.y],scratch[at.x+1][at.y],scratch[at.x][at.y+1],scratch[at.x+1][at.y+1]));
        level2[base/2]=value;scratch[at.x][at.y]=value;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at%4==0)) {
        value=filtered(float4(scratch[at.x][at.y],scratch[at.x+2][at.y],scratch[at.x][at.y+2],scratch[at.x+2][at.y+2]));
        level3[base/4]=value;scratch[at.x][at.y]=value;
    }
    GroupMemoryBarrierWithGroupSync();
    if(all(at%8==0))
        level4[base/8]=filtered(float4(scratch[at.x][at.y],scratch[at.x+4][at.y],scratch[at.x][at.y+4],scratch[at.x+4][at.y+4]));
}
#endif

// How far each neighbour (left, right, above, below) is from being across a depth edge: 1 on the
// same surface, 0 across an edge. A steady slope through the pixel is not an edge.
float4 surface_edges(float center,float left,float right,float top,float bottom) {
    float4 edges=float4(left,right,top,bottom)-center;
    float slopeX=(edges.y-edges.x)*.5,slopeY=(edges.w-edges.z)*.5;
    edges=min(abs(edges),abs(edges+float4(slopeX,-slopeX,slopeY,-slopeY)));
    return saturate(1.25-edges/(center*.011));
}
// Two bits per neighbour.
float pack_edges(float4 edges) {return dot(round(saturate(edges)*2.9),float4(64,16,4,1)/255);}
float4 unpack_edges(float value) {
    uint bits=uint(value*255.5);
    return saturate(float4((bits>>6)&3,(bits>>4)&3,(bits>>2)&3,bits&3)/3);
}

#ifdef OCCLUSION
Texture2D<float> viewDepth : register(t0);
SamplerState pointClamp : register(s0);
RWTexture2D<float> occlusionOut : register(u0);
RWTexture2D<float> edgesOut : register(u1);
static const float pi=3.14159265,halfPi=1.57079633;
// Directions searched around each pixel, and depth samples taken each way along one.
static const uint slices=3,steps=3;
// Below this many pixels of radius there is nothing to find; the effect fades in above it.
static const float smallestRadius=2,fullRadius=6;

// x right, y up, z into the screen.
float3 view_position(float2 uv,float depth) {return float3((uv*viewScale+viewOffset)*depth,depth);}
float fast_acos(float x) {
    float magnitude=abs(x),result=(-.156583*magnitude+halfPi)*sqrt(saturate(1-magnitude));
    return x>=0 ? result : pi-result;
}
// Position along a Hilbert curve over 64 by 64 pixels: consecutive positions are neighbours, so a
// low-discrepancy sequence indexed by it is well spread over any small area of the screen.
uint hilbert(uint2 at) {
    uint index=0;
    for(uint level=32;level>0;level/=2) {
        uint regionX=(at.x&level)>0,regionY=(at.y&level)>0;
        index+=level*level*((3*regionX)^regionY);
        if(regionY==0) {
            if(regionX==1)at=63-at;
            at=at.yx;
        }
    }
    return index;
}
float2 pixel_noise(uint2 pixel) {
    uint index=hilbert(pixel%64)+288*(noiseIndex%64);
    return frac(.5+index*float2(.75487766624669276,.5698402909980532));
}
float3 surface_normal(float4 edges,float3 center,float3 left,float3 right,float3 top,float3 bottom) {
    // Each pair of neighbours counts by how surely both lie on this pixel's surface.
    float4 accepted=saturate(float4(edges.x*edges.z,edges.z*edges.y,edges.y*edges.w,edges.w*edges.x)+.01);
    left=normalize(left-center);right=normalize(right-center);top=normalize(top-center);bottom=normalize(bottom-center);
    return normalize(accepted.x*cross(left,top)+accepted.y*cross(top,right)+accepted.z*cross(right,bottom)+accepted.w*cross(bottom,left));
}

[numthreads(8,8,1)]
void occlusion(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy),limit=int2(size)-1;
    float2 texel=1/float2(size),uv=(pixel+.5)*texel;
    float depth=viewDepth.Load(int3(pixel,0));
    float left=viewDepth.Load(int3(max(pixel.x-1,0),pixel.y,0)),right=viewDepth.Load(int3(min(pixel.x+1,limit.x),pixel.y,0));
    float top=viewDepth.Load(int3(pixel.x,max(pixel.y-1,0),0)),bottom=viewDepth.Load(int3(pixel.x,min(pixel.y+1,limit.y),0));
    float4 edges=surface_edges(depth,left,right,top,bottom);
    edgesOut[pixel]=pack_edges(edges);
    // The radius in pixels at this depth.
    float screenRadius=effectRadius/(depth*viewScale.x*texel.x);
    float sky=projectionW/(1+projectionZ);
    if(depth>=.999*sky || screenRadius<smallestRadius) {occlusionOut[pixel]=1/termScale;return;}

    float3 normal=surface_normal(edges,view_position(uv,depth),view_position(uv-float2(texel.x,0),left),view_position(uv+float2(texel.x,0),right),
        view_position(uv-float2(0,texel.y),top),view_position(uv+float2(0,texel.y),bottom));
    // A little towards the eye, so the surface does not occlude itself through depth rounding.
    float3 center=view_position(uv,depth*.99999),view=normalize(-center);
    float range=falloffShare*effectRadius;
    float falloffMul=-1/range,falloffAdd=(effectRadius-range)/range+1;
    float2 dither=pixel_noise(thread.xy);
    // Samples start past the pixel itself, which holds nothing new.
    float nearest=1.3/screenRadius;
    float visibility=saturate((10-screenRadius)/100)*.5;
    for(uint slice=0;slice<slices;++slice) {
        // A half-plane through the eye and the pixel, at this angle on screen.
        float phi=(slice+dither.x)/slices*pi,cosPhi=cos(phi),sinPhi=sin(phi);
        float2 omega=float2(cosPhi,-sinPhi)*screenRadius;
        float3 direction=float3(cosPhi,sinPhi,0);
        float3 across=direction-dot(direction,view)*view;
        float3 axis=normalize(cross(across,view));
        // The normal within that plane, and its angle from the view vector.
        float3 projected=normal-axis*dot(normal,axis);
        float projectedLength=length(projected);
        float cosNormal=saturate(dot(projected,view)/max(projectedLength,1e-6));
        float n=sign(dot(across,projected))*fast_acos(cosNormal);
        // The horizon each way starts at the surface's own tangent.
        float low0=cos(n+halfPi),low1=cos(n-halfPi),horizon0=low0,horizon1=low1;
        for(uint step=0;step<steps;++step) {
            float along=(step+frac(dither.y+(slice+step*steps)*.6180339887498948))/steps;
            along=along*along+nearest;
            float2 offset=along*omega;
            // Farther samples read smaller levels, which keeps them in the texture cache.
            float level=clamp(log2(length(offset))-3.3,0,float(mips-1));
            offset=round(offset)*texel;
            float2 uv0=uv+offset,uv1=uv-offset;
            float3 delta0=view_position(uv0,viewDepth.SampleLevel(pointClamp,uv0,level))-center;
            float3 delta1=view_position(uv1,viewDepth.SampleLevel(pointClamp,uv1,level))-center;
            float distance0=length(delta0),distance1=length(delta1);
            // Geometry past the radius does not occlude, and fades out approaching it.
            float weight0=saturate(distance0*falloffMul+falloffAdd),weight1=saturate(distance1*falloffMul+falloffAdd);
            horizon0=max(horizon0,lerp(low0,dot(delta0/distance0,view),weight0));
            horizon1=max(horizon1,lerp(low1,dot(delta1/distance1,view),weight1));
        }
        // The cosine-weighted share of this slice left open between the two horizons.
        projectedLength=lerp(projectedLength,1,.05);
        float h0=n+clamp(-fast_acos(horizon1)-n,-halfPi,halfPi),h1=n+clamp(fast_acos(horizon0)-n,-halfPi,halfPi);
        float arc0=(cosNormal+2*h0*sin(n)-cos(2*h0-n))/4,arc1=(cosNormal+2*h1*sin(n)-cos(2*h1-n))/4;
        visibility+=projectedLength*(arc0+arc1);
    }
    visibility=max(.03,pow(saturate(visibility/slices),power));
    visibility=lerp(1,visibility,saturate((screenRadius-smallestRadius)/(fullRadius-smallestRadius)));
    occlusionOut[pixel]=saturate(visibility/termScale);
}
#endif

#ifdef DENOISE
Texture2D<float> occlusionIn : register(t0);
Texture2D<float> edgesIn : register(t1);
Texture2D<float> viewDepth : register(t2);
#ifdef FINAL
RWTexture2D<float2> result : register(u0); // visibility, view depth
#else
RWTexture2D<float> result : register(u0);
#endif
// A pixel takes from its eight neighbours whatever share of them lies on its own surface.
[numthreads(8,8,1)]
void denoise(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=size))return;
    int2 pixel=int2(thread.xy),limit=int2(size)-1;
    #define EDGES(x,y) unpack_edges(edgesIn.Load(int3(clamp(pixel+int2(x,y),0,limit),0)))
    #define VALUE(x,y) occlusionIn.Load(int3(clamp(pixel+int2(x,y),0,limit),0))
    float4 center=EDGES(0,0),left=EDGES(-1,0),right=EDGES(1,0),top=EDGES(0,-1),bottom=EDGES(0,1);
    // An edge counts only if the neighbour sees it too.
    center*=float4(left.y,right.x,top.w,bottom.z);
    // A pixel walled in on three or four sides still takes a little, which steadies thin detail.
    center=saturate(center+saturate(1.5-dot(center,1))/1.5*.5);
    // Diagonal neighbours are reached through either adjacent one.
    const float diagonal=.85*.5;
    float topLeft=diagonal*(center.x*left.z+center.z*top.x),topRight=diagonal*(center.z*top.y+center.y*right.z);
    float bottomLeft=diagonal*(center.w*bottom.x+center.x*left.w),bottomRight=diagonal*(center.y*right.w+center.w*bottom.y);
    float weight=blur+center.x+center.y+center.z+center.w+topLeft+topRight+bottomLeft+bottomRight;
    float sum=blur*VALUE(0,0)+center.x*VALUE(-1,0)+center.y*VALUE(1,0)+center.z*VALUE(0,-1)+center.w*VALUE(0,1)+
        topLeft*VALUE(-1,-1)+topRight*VALUE(1,-1)+bottomLeft*VALUE(-1,1)+bottomRight*VALUE(1,1);
#ifdef FINAL
    result[pixel]=float2(saturate(sum/weight*termScale),viewDepth.Load(int3(pixel,0)));
#else
    result[pixel]=sum/weight;
#endif
}
#endif
