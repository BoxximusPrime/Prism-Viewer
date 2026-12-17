// Motion blur (src/renderer.cpp, Renderer::draw_motion_blur), on the resolved HDR image before bloom and tone mapping,
// so bright highlights streak as they would on film. A reconstruction filter after McGuire et al. 2012 and Jimenez 2014:
//  prepare  each scene pixel's blur, half the distance it moves while the shutter is open, in the window's pixels. A
//           surface still in the world is blurred by the camera's movement (its depth carried through the last frame's
//           camera), with the camera's setting; a surface moving through the world by its whole movement on screen, with
//           the objects' setting. So an avatar the camera follows, still on screen, stays sharp under either.
//  rows,    the longest blur in each tile of tile x tile window pixels, in two passes.
//  columns
//  spread   the longest blur any tile within two may reach this one with.
//  gather   each window pixel samples along that blur, and along its own, both ways. A sample covers the pixel as
//           background where the pixel's own blur reaches it, and as foreground where its blur reaches the pixel; what
//           no sample covers stays the pixel's own colour.
cbuffer MotionBlur : register(b0) {
    row_major float4x4 clipToPrevious; // this frame's clip space, through the world, to the last frame's
    row_major float4x4 skyToPrevious;  // the same for the sky: the camera's turn alone
    uint2 sceneSize;
    uint2 outputSize;  // the window's
    float2 jitter;     // this frame's subpixel offset, in the scene's UV
    float projectionZ,projectionW;
    float scale;       // from movement in UV per frame to the blur's half length, before the window's size
    float cameraShare,objectShare; // the strength for still and for moving surfaces, 0 not to blur them
    float maxRadius;   // in the window's pixels: two tiles
    uint tile;         // a tile's side, in the window's pixels
    uint frame;
    float2 glowOffset; // from the resolved image to the jittered scene, in UV
    uint2 tiles;
    uint2 unused;
};

#ifdef PREPARE
Texture2D<float> depth : register(t0);
Texture2D<float4> motion : register(t1); // the antialiasing's: movement to the last frame in UV, its depth then, history weight
RWTexture2D<float4> vectors : register(u0); // the blur, and the linear depth
[numthreads(8,8,1)] void prepare(uint3 id : SV_DispatchThreadID) {
    if(any(id.xy>=sceneSize))return;
    float deviceDepth=depth.Load(int3(id.xy,0));
    bool sky=deviceDepth>=1;
    float2 uv=(float2(id.xy)+.5)/float2(sceneSize)-jitter;
    float4 previous=mul(float4(uv*float2(2,-2)+float2(-1,1),sky ? 1 : deviceDepth,1),sky ? skyToPrevious : clipToPrevious);
    float2 cameraMotion=previous.w>0 ? previous.xy/previous.w*float2(.5,-.5)+.5-uv : 0;
    // Surfaces without motion of their own (the sky, water, anything drawn unrecorded) move with the camera.
    float4 moved=motion.Load(int3(id.xy,0));
    float2 total=!sky && moved.z>0 && moved.w>0 ? moved.xy : cameraMotion;
    // How much the surface moves through the world, from half a window pixel a frame to two.
    float moving=saturate((length((total-cameraMotion)*float2(outputSize))-.5)/1.5);
    float2 blur=lerp(cameraShare*cameraMotion,objectShare*total,moving)*float2(outputSize)*scale;
    float size=length(blur);
    blur=size>=0 ? blur*min(1,maxRadius/max(size,1e-6)) : 0;
    vectors[id.xy]=float4(blur,sky ? 60000 : projectionW/(deviceDepth+projectionZ),0);
}
#endif

#ifdef ROWS
Texture2D<float4> vectors : register(t0);
RWTexture2D<float2> rows : register(u0); // tiles across, scene rows down
[numthreads(8,8,1)] void rows_max(uint3 id : SV_DispatchThreadID) {
    if(id.x>=tiles.x || id.y>=sceneSize.y)return;
    float ratio=float(sceneSize.x)/float(outputSize.x);
    uint start=min(uint(float(id.x*tile)*ratio),sceneSize.x-1),end=clamp(uint(ceil(float((id.x+1)*tile)*ratio)),start+1,sceneSize.x);
    float2 best=0;float longest=0;
    for(uint x=start;x<end;++x) {
        float2 v=vectors.Load(int3(x,id.y,0)).xy;float size=dot(v,v);
        if(size>longest) {longest=size;best=v;}
    }
    rows[id.xy]=best;
}
#endif

#ifdef COLUMNS
Texture2D<float2> rows : register(t0);
RWTexture2D<float2> longestTile : register(u0);
[numthreads(8,8,1)] void columns_max(uint3 id : SV_DispatchThreadID) {
    if(any(id.xy>=tiles))return;
    float ratio=float(sceneSize.y)/float(outputSize.y);
    uint start=min(uint(float(id.y*tile)*ratio),sceneSize.y-1),end=clamp(uint(ceil(float((id.y+1)*tile)*ratio)),start+1,sceneSize.y);
    float2 best=0;float longest=0;
    for(uint y=start;y<end;++y) {
        float2 v=rows.Load(int3(id.x,y,0));float size=dot(v,v);
        if(size>longest) {longest=size;best=v;}
    }
    longestTile[id.xy]=best;
}
#endif

#ifdef SPREAD
Texture2D<float2> longestTile : register(t0);
RWTexture2D<float2> reach : register(u0);
[numthreads(8,8,1)] void spread(uint3 id : SV_DispatchThreadID) {
    if(any(id.xy>=tiles))return;
    float2 best=0;float longest=0;
    for(int dy=-2;dy<=2;++dy)for(int dx=-2;dx<=2;++dx) {
        int2 at=int2(id.xy)+int2(dx,dy);
        if(any(at<0) || any(at>=int2(tiles)))continue;
        float2 v=longestTile.Load(int3(at,0));float size=length(v);
        // A tile two away is a whole tile from this one's nearest pixel.
        if(max(abs(dx),abs(dy))==2 && size<=float(tile))continue;
        if(size>longest) {longest=size;best=v;}
    }
    reach[id.xy]=best;
}
#endif

#ifdef GATHER
Texture2D<float4> resolvedImage : register(t0); // the window's size; its alpha is the history's depth
Texture2D<float4> scene : register(t1);         // this frame's jittered scene: its alpha is each face's glow
Texture2D<float4> vectors : register(t2);
Texture2D<float2> reach : register(t3);
SamplerState linearClamp : register(s0);

// Relative depth over which a sample goes from behind the pixel to in front of it: 2% either way.
static const float depthSoftness=25;
static const uint mostSteps=16; // samples each way; 32 in all

float noise(float2 pixel) {return frac(52.9829189*frac(dot(pixel,float2(.06711056,.00583715))));}
float4 blur_at(float2 position) {
    int2 at=int2(position*float2(sceneSize)/float2(outputSize));
    return vectors.Load(int3(clamp(at,0,int2(sceneSize)-1),0));
}
// How much a sample this far away covers the pixel: as background, by the pixel's own blur reaching it; as
// foreground, by its own blur reaching the pixel (Jimenez 2014, SampleWeight).
float cover(float ownDepth,float sampleDepth,float distance,float ownBlur,float sampleBlur) {
    float d=(sampleDepth-ownDepth)/max(min(sampleDepth,ownDepth),.05)*depthSoftness;
    float2 depthSide=saturate(.5+float2(d,-d));
    float2 reaches=saturate(float2(ownBlur,sampleBlur)-distance+1);
    return dot(depthSide,reaches);
}
float4 sample_colour(float2 position) {
    float2 uv=position/float2(outputSize);
    return float4(resolvedImage.SampleLevel(linearClamp,uv,0).rgb,scene.SampleLevel(linearClamp,uv+glowOffset,0).a);
}

float4 vs_main(uint id : SV_VertexID) : SV_Position {
    return float4(id==2 ? 3 : -1,id==1 ? 3 : -1,0,1);
}
float4 ps_gather(float4 position : SV_Position) : SV_Target {
    float2 pixel=position.xy;
    float4 own=float4(resolvedImage.Load(int3(int2(pixel),0)).rgb,scene.SampleLevel(linearClamp,pixel/float2(outputSize)+glowOffset,0).a);
    float2 farthest=reach.Load(int3(min(uint2(pixel)/tile,tiles-1),0));
    float reachLength=length(farthest);
    [branch] if(!(reachLength>=.5))return own;
    float4 centre=blur_at(pixel);
    float ownBlur=length(centre.xy);
    // Half the samples follow the longest blur nearby, half the pixel's own direction where it has one, so a
    // pixel moving differently from its neighbourhood (a turning wheel, a limb) still smears along itself.
    float2 across=farthest/reachLength,along=ownBlur>=1.5 ? centre.xy/ownBlur : across;
    uint steps=clamp(uint(ceil(reachLength*.5)),3,mostSteps);
    float offset=noise(pixel+5.588238*float(frame%64))-.5;
    float4 sum=0;float covered=0;
    float2 limit=float2(outputSize)-.5;
    for(uint i=0;i<steps;++i) {
        float distance=(float(i)+.5+offset)/float(steps)*reachLength;
        float2 step=((i&1) ? along : across)*distance;
        float2 a=clamp(pixel+step,.5,limit),b=clamp(pixel-step,.5,limit);
        float4 blurA=blur_at(a),blurB=blur_at(b);
        float weightA=cover(centre.z,blurA.z,distance,ownBlur,length(blurA.xy));
        float weightB=cover(centre.z,blurB.z,distance,ownBlur,length(blurB.xy));
        sum+=weightA*sample_colour(a)+weightB*sample_colour(b);
        covered+=weightA+weightB;
    }
    float count=2*float(steps);
    return (sum+max(count-covered,0)*own)/count;
}
#endif
