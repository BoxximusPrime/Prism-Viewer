Texture2D<float4> scene : register(t0);
Texture2D<float> depth : register(t1);
Texture2D<float4> motion : register(t2);
Texture2D<float4> history : register(t3);
// Per pixel: mean and mean square of its own samples, frames accumulated, and how fast it moved (pixels).
Texture2D<float4> flicker : register(t4);
// Exact transparency's per-pixel lists of blended fragments (oit.hlsli), when Resolve::lists is set.
#include "oit.hlsli"
Texture2D<uint> oitHeads : register(t5);
StructuredBuffer<OitNode> oitNodes : register(t6);
SamplerState linearClamp : register(s0);
RWTexture2D<float4> resolved : register(u0);
RWTexture2D<float4> flickerOut : register(u1);
// Photo mode's transparent background (Resolve::matte): how much of each pixel the avatar covers, resolved with the
// colour through the same history so that the two agree along every edge. The avatar is then alone in the view
// over black: a scene pixel is covered where it has depth, and by its blended fragments where it has none.
Texture2D<float> matteHistory : register(t7);
RWTexture2D<float> matteOut : register(u2);
// With photo mode's depth of field the cover was spread along with the colour (depth_of_field.hlsl), and is read
// here in place of each pixel's own: matte is then 2.
Texture2D<float> spreadCover : register(t8);
cbuffer Resolve : register(b0) {
    uint2 size; // the scene's
    uint useHistory;
    float projectionZ;
    float projectionW;
    float2 jitter; // this frame's subpixel offset, in the scene's pixels
    uint lists;
    row_major float4x4 skyToPreviousClip;
    // The result's and the history's: the window's, larger than the scene's under resolution scaling.
    uint2 outputSize;
    uint matte;
};

// Detail thinner than a pixel is only hit on some jitter positions, so on the frames that miss it this
// frame's neighbourhood does not contain it. A still pixel's history may therefore reach its own recent
// average brightness, give or take this many standard deviations of its samples. That average follows a
// real change within about eight frames, so anything that has left is not held for longer than that.
static const float antiFlicker=.5;
// Colour is held less tightly than brightness: a coloured detail's colour swings by up to twice as much.
static const float antiFlickerColor=1.5;
// Least share of the current frame in the result. A pixel with little history takes an equal share
// of each frame it has seen, so it converges quickly, then settles to these.
static const float stillBlend=.03,movingBlend=.15;
// Rate at which the per-pixel sample variation is tracked.
static const float flickerRate=.125;
// A pixel whose content last frame moved at a different speed is showing something else now: an object
// that has left over a background at about the same depth. From the first difference to full distrust,
// in pixels per frame, scaled up for fast motion.
static const float speedTolerance=.15,speedReject=1;
// Particles have no motion vectors. What the pixel records as its speed is raised by this much times how much
// of it particles covered, so a pixel a particle has just left disagrees with its own history like a pixel an
// object has left, and a particle that stays does not.
static const float particleMark=8;
// Blended fragments write no motion of their own to the motion target. A pixel follows its most opaque
// blended layer instead of what is behind it when that layer is at least this opaque and moves differently,
// and of up to this many layers, the share of the pixel moving differently from what it follows is shown more
// from the current frame, up to this much of it.
static const float leadAlpha=.5,reactive=.9;
static const uint transparentLayers=16;
float2 layer_motion(uint packed) {return float2(f16tof32(packed),f16tof32(packed>>16));}
// 0 when two screen motions (UV) agree to a quarter pixel, 1 from a pixel apart.
float differs(float2 a,float2 b) {return saturate((length((a-b)*outputSize)-.25)/.75);}

// Colours are compared and blended in a compressed range so bright highlights do not dominate.
float3 compress(float3 color) {return color/(1+max(color.r,max(color.g,color.b)));}
float3 expand(float3 color) {return color/max(1-max(color.r,max(color.g,color.b)),1./60000);}
float3 to_ycocg(float3 c) {return float3(.25*c.r+.5*c.g+.25*c.b,.5*c.r-.5*c.b,-.25*c.r+.5*c.g-.25*c.b);}
float3 from_ycocg(float3 c) {return float3(c.x+c.y-c.z,c.x+c.z,c.x-c.y-c.z);}
float covered(int2 pixel,float deviceDepth) {
    if(deviceDepth<1)return 1;
    float through=1;
    if(lists) {
        OitLayers layers=oit_layers(oitHeads,oitNodes);
        for(uint layer=0,stored=oit_stored(oitHeads,layers,uint2(pixel));layer<stored;++layer)
            through*=1-saturate(f16tof32(oitNodes[oit_node(layers,uint2(pixel),layer)].ba>>16));
    }
    return 1-through;
}
// With a matte the colour is held as the avatar's own, compressed, times its cover. Averaged alongside the cover,
// the one divided by the other is the avatar's colour again, whether the cover is an edge's or a blended face's
// (tonemap.hlsl, subject).
float3 scene_color(int2 pixel,float cover) {
    float3 color=scene.Load(int3(pixel,0)).rgb;
    color=float3(isnan(color.r) ? 0 : color.r,isnan(color.g) ? 0 : color.g,isnan(color.b) ? 0 : color.b);
    color=clamp(color,0,60000);
    if(matte)return cover>0 ? to_ycocg(compress(color/cover))*cover : float3(0,0,0);
    return to_ycocg(compress(color));
}

float3 reconstruct_history(float2 samplePixel,int2 base) {
    float2 fraction=samplePixel-base;
    float2 remaining=1-fraction;
    float2 before=-.5*fraction*remaining*remaining;
    float2 after=-.5*fraction*fraction*remaining;
    float2 middle=1-before-after;
    float2 right=fraction*(.5+fraction*(2-1.5*fraction));
    float2 center=(base+.5+right/middle)/outputSize;
    float2 low=(base-.5)/outputSize;
    float2 high=(base+2.5)/outputSize;

    // Fold the central Catmull–Rom taps into bilinear samples and omit the four small corner weights.
    float3 color=history.SampleLevel(linearClamp,center,0).rgb*(middle.x*middle.y);
    color+=history.SampleLevel(linearClamp,float2(low.x,center.y),0).rgb*(before.x*middle.y);
    color+=history.SampleLevel(linearClamp,float2(high.x,center.y),0).rgb*(after.x*middle.y);
    color+=history.SampleLevel(linearClamp,float2(center.x,low.y),0).rgb*(middle.x*before.y);
    color+=history.SampleLevel(linearClamp,float2(center.x,high.y),0).rgb*(middle.x*after.y);
    return color/(1-(before.x+after.x)*(before.y+after.y));
}

[numthreads(8,8,1)]
void main(uint3 thread : SV_DispatchThreadID) {
    if(any(thread.xy>=outputSize))return;
    int2 pixel=int2(thread.xy),limit=int2(size)-1,outputLimit=int2(outputSize)-1;
    float2 currentUV=(pixel+.5)/outputSize;
    // Each scene pixel was sampled at its centre minus the jitter. Under resolution scaling the scene has fewer
    // pixels than the result: the scene pixel sampled nearest this pixel's centre stands for it, and `shift`
    // is how far that centre lies from the source pixel's, in the scene's pixels.
    bool scaled=any(outputSize!=size);
    float2 scenePosition=currentUV*size;
    int2 source=scaled ? clamp(int2(floor(scenePosition+jitter)),0,limit) : pixel;
    // The gathered samples' filter is narrower than the scene's pixels, but not as narrow as the result's: one
    // sample per frame landing on a pixel or not would leave edges speckled.
    float2 shift=scaled ? scenePosition-source-.5 : 0,toOutput=sqrt(float2(outputSize)/float2(size));
    // This frame's neighbourhood: its spread bounds the history, a filtered centre replaces the raw
    // sample, and the nearest surface in it supplies the motion so edges follow the object in front.
    float3 center=0,sum=0,squares=0,lo=1e9,hi=-1e9,filtered=0,gathered=0;
    float weights=0,gatheredWeights=0,nearest=2,farthest=-1;
    float matteNow=0,matteNear=0,matteLo=1,matteHi=0;
    int2 nearestPixel=source,farthestPixel=source;
    [unroll] for(int y=-1;y<=1;++y) [unroll] for(int x=-1;x<=1;++x) {
        int2 at=clamp(source+int2(x,y),0,limit);
        float sampleDepth=depth.Load(int3(at,0));
        float cover=1;
        [branch] if(matte==2)cover=spreadCover.Load(int3(at,0));
        else if(matte)cover=covered(at,sampleDepth);
        float3 value=scene_color(at,cover);
        if(x==0 && y==0)center=value;
        sum+=value;squares+=value*value;lo=min(lo,value);hi=max(hi,value);
        // Weight by distance to this pixel's centre: in the scene's pixels for the filtered centre, and in finer
        // steps for the samples a still pixel gathers under resolution scaling.
        float2 offset=float2(x,y)-jitter-shift,near=offset*toOutput;
        float weight=exp(-2.29*dot(offset,offset)),nearWeight=exp(-2.29*dot(near,near));
        filtered+=value*weight;weights+=weight;
        gathered+=value*nearWeight;gatheredWeights+=nearWeight;
        matteNow+=cover*weight;matteNear+=cover*nearWeight;matteLo=min(matteLo,cover);matteHi=max(matteHi,cover);
        if(sampleDepth<nearest) {nearest=sampleDepth;nearestPixel=at;}
        if(sampleDepth>farthest) {farthest=sampleDepth;farthestPixel=at;}
    }
    filtered/=weights;matteNow/=weights;
    // How much of this frame falls on this pixel: all of it at full size; under resolution scaling, less the
    // farther this frame's samples landed from its centre.
    float coverage=scaled ? clamp(gatheredWeights,.02,1) : 1;
    gathered=scaled ? gathered/max(gatheredWeights,1e-6) : filtered;
    matteNear=scaled ? matteNear/max(gatheredWeights,1e-6) : matteNow;
    float matteValue=matteNow;
    float deviceDepth=depth.Load(int3(source,0));
    float linearDepth=projectionW/(deviceDepth+projectionZ);
    float4 own=motion.Load(int3(source,0)),previous=motion.Load(int3(nearestPixel,0)),behind=motion.Load(int3(farthestPixel,0));
    // Positive depth is geometry, negative is sky, and zero rejects water. The motion target's alpha is how
    // much history the pixel may keep: 0 under water, less under particles (renderer_particles.cpp).
    bool sky=deviceDepth>=1,nearSky=nearest>=1,farSky=farthest>=1;
    float savedDepth=own.w>0 ? (sky ? -1 : linearDepth) : 0;
    // Blended layers moving differently from what they cover: follow the most opaque one, and count how much
    // of what is visible here moves differently from what the pixel follows.
    float mismatch=0;bool lead=false;
    [branch] if(lists) {
        float alphas[transparentLayers];uint motions[transparentLayers];
        uint count=0,chosen=0;float through=1,strongest=0,strongestDepth=0;
        OitLayers layers=oit_layers(oitHeads,oitNodes);
        for(uint stored=min(oit_stored(oitHeads,layers,uint2(source)),transparentLayers);count<stored;++count) {
            OitNode node=oitNodes[oit_node(layers,uint2(source),count)];
            alphas[count]=saturate(f16tof32(node.ba>>16));motions[count]=node.motion;through*=1-alphas[count];
            // Equal opacity goes to the nearer layer, whatever order the faces reached the lists in (the single-sided
            // ones are drawn apart, Renderer::draw blend_cull). The far side of the water stores its depth negated.
            float layerDepth=abs(node.depth);
            if(node.motion!=oitUnknownMotion && (alphas[count]>strongest || (strongest>0 && alphas[count]==strongest && layerDepth<strongestDepth)))
                {strongest=alphas[count];strongestDepth=layerDepth;chosen=count;}
        }
        float2 follow=previous.xy;
        if(strongest>=leadAlpha && differs(layer_motion(motions[chosen]),follow)>0) {follow=layer_motion(motions[chosen]);lead=true;}
        float agreeing=1;
        for(uint layer=0;layer<count;++layer)
            agreeing*=1-alphas[layer]*(motions[layer]==oitUnknownMotion ? 1 : differs(layer_motion(motions[layer]),follow));
        mismatch=1-agreeing*(1-through*differs(previous.xy,follow));
        previous.xy=follow;
    }
    float2 previousUV=currentUV+previous.xy;
    if(useHistory && nearSky && !lead) {
        float2 ndc=currentUV*float2(2,-2)+float2(-1,1);
        float4 oldClip=mul(float4(ndc,1,1),skyToPreviousClip);
        previousUV=oldClip.w>0 ? oldClip.xy/oldClip.w*float2(.5,-.5)+.5 : -1;
    }
    float speed=min(length((previousUV-currentUV)*outputSize),1000),marked=speed+particleMark*(1-own.w);
    float3 color=filtered;
    float4 moments=float4(center.x,center.x*center.x,1,marked);
    if(useHistory && savedDepth!=0 && (lead || nearSky || previous.z>0) && all(previousUV>0) && all(previousUV<1)) {
        float2 samplePixel=previousUV*outputSize-.5;
        int2 base=int2(floor(samplePixel));
        // The history belongs here if it shows the nearest surface in this neighbourhood or the one
        // farthest behind it. Only a surface that is no longer present at all is a disocclusion; a thin
        // object in front of a background alternates between the two from frame to frame.
        // A pixel following a blended layer has only the background's depth to compare, so it relies on the
        // colour bound and the speed check instead.
        bool matchingSurface=lead;
        [unroll] for(int y=0;y<2;++y) [unroll] for(int x=0;x<2;++x) {
            float sampleDepth=history.Load(int3(clamp(base+int2(x,y),0,outputLimit),0)).a;
            matchingSurface|=sampleDepth<0 ? farSky : sampleDepth>0 &&
                ((!nearSky && abs(sampleDepth-previous.z)<.02+.01*previous.z) || (!farSky && behind.z>0 && abs(sampleDepth-behind.z)<.02+.01*behind.z));
        }
        if(matchingSurface) {
            float4 old=flicker.SampleLevel(linearClamp,previousUV,0);
            float change=abs(marked-old.w)/(1+.05*max(marked,old.w));
            float trust=saturate(1-(change-speedTolerance)/(speedReject-speedTolerance));
            // Resampled history softens with every frame of movement, and moving texture detail looks like
            // flicker to the variation estimate, so both allowances end within a quarter pixel per frame.
            float still=(1-saturate(4*speed))*trust*(1-mismatch)*own.w;
            float3 oldColor;
            [branch] if(all(abs(samplePixel-pixel)<.001))oldColor=history.Load(int3(pixel,0)).rgb;
            else oldColor=reconstruct_history(samplePixel,base);
            oldColor=to_ycocg(compress(max(oldColor,0)));
            // The history may differ from this frame by about what the neighbourhood itself varies (a little
            // more when still), never beyond its extremes, and when still it may also reach the pixel's own
            // recent average.
            float3 mean=sum/9,spread=sqrt(max(squares/9-mean*mean,0))*lerp(1,1.5,still);
            float3 boxLo=max(mean-spread,lo),boxHi=min(mean+spread,hi);
            float deviation=sqrt(max(old.y-old.x*old.x,0))*still;
            boxLo.x=min(boxLo.x,old.x-antiFlicker*deviation);boxHi.x=max(boxHi.x,old.x+antiFlicker*deviation);
            boxLo.yz-=antiFlickerColor*deviation;boxHi.yz+=antiFlickerColor*deviation;
            float3 middle=.5*(boxLo+boxHi),extent=.5*(boxHi-boxLo)+1e-6;
            float3 away=oldColor-middle;
            float3 ratio=abs(away/extent);
            float outside=max(1,max(ratio.x,max(ratio.y,ratio.z)));
            oldColor=middle+away/outside;
            // History that had to be pulled in, or that came from content moving differently, counts for less:
            // the pixel then takes a larger share of each new frame until it has settled again.
            float frames=old.z*max(trust,.25)/outside;
            // Under resolution scaling a still pixel takes this frame's samples nearest its centre, counted by how
            // near they landed, so over the jitter sequence it gathers detail finer than the scene's pixels. A
            // moving one is resampled every frame anyway and takes the filtered centre, as at full size.
            float portion=lerp(1,coverage,still);
            float3 current=lerp(filtered,gathered,still);
            float share=max(max(portion/(frames+portion),lerp(movingBlend,stillBlend,still)*portion),reactive*mismatch);
            color=lerp(current,oldColor,(1-share)*own.w);
            [branch] if(matte) {
                // The cover takes the same share of this frame as the colour, within what this frame's neighbourhood holds.
                float oldMatte;
                [branch] if(all(abs(samplePixel-pixel)<.001))oldMatte=matteHistory.Load(int3(pixel,0));
                else oldMatte=matteHistory.SampleLevel(linearClamp,previousUV,0);
                matteValue=lerp(lerp(matteNow,matteNear,still),clamp(oldMatte,matteLo,matteHi),(1-share)*own.w);
            }
            // The sample statistics start over when the history was not of this content.
            float rate=max(lerp(1,flickerRate,trust),1-1/outside);
            moments=float4(lerp(old.xy,moments.xy,rate),min(frames+portion,portion/share),marked);
        }
    }
    resolved[pixel]=float4(expand(max(from_ycocg(color),0)),savedDepth);
    flickerOut[pixel]=moments;
    if(matte)matteOut[pixel]=saturate(matteValue);
}
