#include "scene.hlsl"
cbuffer WaterFrame : register(b0,space8) {
    row_major float4x4 waterInverseVP,waterVP;
    float4 waterEye,waterViewport; // eye.w mean height; viewport.z time, w far distance
    float4 waterWaveSettings; // size, strength, shallow damping, ripples
    float4 waterOptics; // clarity, roughness, reflections, refraction
    float4 waterEffects; // foam, caustics, nearby reflections, glitter
    row_major float4x4 waterReflectionVP; // world to the planar reflection's clip space
    float4 waterReflectionState; // x: 1 when there is a planar reflection
    float4 waterWake;     // the wakes' square: x and z of its corner, 1 / its side in metres, metres a texel
    float4 waterWakeLook; // their strength, their foam, 1 while there are any
    // A region's own water (src/water_settings.h, WaterLook): Second Life's Fresnel scale and offset, how much more the
    // waves tilt the reflected ray across x and z; the waves' turn as a cosine and a sine, z 1 when these are set (older
    // code leaves zero: Prism's own surface).
    float4 waterRegion,waterTurn;
};
Texture2D<float4> waterScene : register(t0,space8);
Texture2D<float> waterDepth : register(t1,space8);
Texture2D<float> waterTerrain : register(t2,space8);
Texture2D<float4> waterWaves : register(t3,space8);
Texture2D<float4> waterReflection : register(t4,space8);
Texture2D<float4> waterRipples : register(t5,space8);
Texture2D<float4> waterWakes : register(t6,space8);
SamplerState waterClamp : register(s0,space8);
SamplerState waterWrap : register(s1,space8);
float4 water_vs(uint id:SV_VertexID):SV_Position {
    float2 corner=float2((id<<1)&2,id&2);return float4(corner*float2(2,-2)+float2(-1,1),1,1);
}
float3 unproject(float2 uv,float depth) {
    float4 h=mul(float4(uv*float2(2,-2)+float2(-1,1),depth,1),waterInverseVP);
    return h.xyz/h.w;
}
float3 background(float3 ray) {
    float3 c=sky_radiance(ray);
    // A region's sky has its own sun, drawn over it (sky_bodies.hlsl) only where the sky names a texture.
    if(atmosphere_on())return c;
    float sun=smoothstep(cos(.006),cos(.004),dot(ray,sunDirection.xyz));
    return c+sunColor.rgb*sun*30;
}
float4 sky_ps(float4 p:SV_Position):SV_Target {
    // Alpha in the scene target is glow (scene.hlsl surface_glow); the sky has none.
    float3 ray=normalize(unproject(p.xy/waterViewport.xy,.999)-waterEye.xyz),c=background(ray);
    // The sky already holds Second Life's haze; volumetric fog's extra mist lies in front of it.
    float2 volume;float3 mist;
    if(fog_sample(ray*(2*fogFlags.z),2*fogFlags.z,volume,mist))c=c*volume.y+mist;
    return float4(c,0);
}
// The sky seen in `ray` just below the horizon, with the mist sky_ps adds: what far water fades into.
float3 water_horizon(float3 ray) {
    float3 sky=sky_radiance(ray);float2 volume;float3 mist;
    if(fog_sample(ray*(2*fogFlags.z),2*fogFlags.z,volume,mist))sky=sky*volume.y+mist;
    return sky;
}
float bottom_depth(float3 p) {
    float2 xy=float2(p.x,-p.z);
    if(any(xy<0)||any(xy>511))return 100;
    return max(0,waterEye.w-waterTerrain.SampleLevel(waterClamp,(xy+.5)/512,0));
}
// The waves' four bands (water_fft.hlsl): the broad waves and the chop in waterWaves, the ripples and the
// capillary waves in waterRipples. Per band: the tile and the peak wavelength in metres at wave size 1, and
// the variance of its slopes per axis at strength 1.
static const float4 waveTile=float4(64,12,2.5,.6),wavePeak=float4(5,.8,.17,.04);
static const float4 waveVariance=float4(.071,.045,.04,.03)*float4(.071,.045,.04,.03);
struct Waves {float2 slope,swell;float hidden;};
// The slopes at `p` as a pixel `footprint` metres across sees them; `swell` is the broad waves' and the chop's
// alone. A band's mips average it away from about an eighth of its peak wavelength a pixel, and all of it by
// twice that. What they hide still tilts facets toward the sun: `hidden` is that slope variance, with what
// far water shows past the finest band (Cox and Munk's for a light breeze).
Waves waves(float2 p,float footprint) {
    // A region's water turns them: the pattern is read turned back, and its slopes are turned forward.
    float2 turn=waterTurn.z==1 ? waterTurn.xy : float2(1,0);
    p=float2(turn.x*p.x+turn.y*p.y,turn.x*p.y-turn.y*p.x);
    float4 tile=waveTile*waterWaveSettings.x,lod=log2(max(footprint*256/tile,1));
    float4 a=float4(waterWaves.SampleLevel(waterWrap,p/tile.x,lod.x).xy,waterWaves.SampleLevel(waterWrap,p/tile.y,lod.y).zw);
    float4 b=float4(waterRipples.SampleLevel(waterWrap,p/tile.z,lod.z).xy,waterRipples.SampleLevel(waterWrap,p/tile.w,lod.w).zw);
    float strength=waterWaveSettings.y,ripples=waterWaveSettings.w;
    Waves w;w.swell=(a.xy+a.zw)*strength;w.slope=w.swell+(b.xy+b.zw)*(strength*ripples);
    w.swell=float2(turn.x*w.swell.x-turn.y*w.swell.y,turn.y*w.swell.x+turn.x*w.swell.y);
    w.slope=float2(turn.x*w.slope.x-turn.y*w.slope.y,turn.y*w.slope.x+turn.x*w.slope.y);
    float4 lost=smoothstep(-3,1,log2(footprint/(wavePeak*waterWaveSettings.x)));
    w.hidden=(dot(lost,waveVariance*float4(1,1,ripples*ripples,ripples*ripples))+.025*saturate(lod.y/5))*strength*strength;
    return w;
}
// The wakes of what moves through the surface (water_wake.hlsl) at `p`, as a pixel `footprint` metres across
// sees them: the slopes they add, and the foam they left. None outside the square that is simulated, and
// none where a pixel is wider than their waves.
float3 wake(float2 p,float footprint) {
    if(waterWakeLook.z==0)return 0;
    float2 uv=(p-waterWake.xy)*waterWake.z;
    float rim=min(min(uv.x,uv.y),min(1-uv.x,1-uv.y));
    if(rim<=0)return 0;
    float lod=log2(max(footprint/waterWake.w,1));
    float4 s=waterWakes.SampleLevel(waterClamp,uv,lod);
    float2 slope=s.xy*waterWakeLook.x;
    slope*=min(1,1.5/max(length(slope),1e-4)); // a crest steeper than this would have broken
    return float3(slope,s.z*waterWakeLook.y)*(smoothstep(0,.03,rim)*(1-smoothstep(3.5,5,lod)));
}
float3 receiver(float2 uv) {return unproject(uv,waterDepth.SampleLevel(waterClamp,uv,0));}
// Second Life's reflection weight for a look at cosine `nv` to the surface's normal (waterF.glsl: three wave normals'
// weights, max(0, offset - scale nv) squared, summed), with `region` its scale and offset.
float sl_fresnel(float nv,float2 region) {float d=saturate(region.y-region.x*nv);return min(1,3*d*d);}
// A mirror image cannot blur: rough water's fades out (WaterRenderer draws none past the end of this).
float mirror_share() {return 1-smoothstep(.5,.8,waterOptics.y);}
// The water's absorption and its own light (scene.hlsl water_*), as the surface sees them from above.
float3 absorption(float distance) {return water_absorption(distance);}
float3 scatter_light(float3 ray) {return water_inscatter(ray,0);}
float4 local_reflection(float3 origin,float3 ray) {
    if(waterEffects.z==0 || waterOptics.z==0 || ray.y<.01)return 0;
    float previous=0,previousGap=-1;
    [loop]for(uint i=0;i<32;++i) {
        float travel=.08+i*.14+i*i*.035;
        float3 q=origin+ray*travel;
        float4 clipPos=mul(float4(q,1),waterVP);
        if(clipPos.w<=0)break;
        float2 uv=clipPos.xy/clipPos.w*float2(.5,-.5)+.5;
        if(any(uv<=.001)||any(uv>=.999))break;
        float depth=waterDepth.SampleLevel(waterClamp,uv,0);
        float3 scenePoint=unproject(uv,depth);
        float gap=length(q-waterEye.xyz)-length(scenePoint-waterEye.xyz);
        if(depth<.999999 && scenePoint.y>=waterEye.w-.03 && gap>=0 && previousGap<0 && gap<max(.15,(travel-previous)*2)) {
            float lo=previous,hi=travel;
            [unroll]for(uint j=0;j<5;++j) {
                float mid=(lo+hi)*.5;float3 r=origin+ray*mid;
                float4 c=mul(float4(r,1),waterVP);float2 v=c.xy/c.w*float2(.5,-.5)+.5;
                if(length(r-waterEye.xyz)>length(receiver(v)-waterEye.xyz))hi=mid;else lo=mid;
            }
            float4 c=mul(float4(origin+ray*((lo+hi)*.5),1),waterVP);uv=c.xy/c.w*float2(.5,-.5)+.5;
            float edge=min(min(uv.x,uv.y),min(1-uv.x,1-uv.y));
            return float4(waterScene.SampleLevel(waterClamp,uv,0).rgb,smoothstep(0,.08,edge)*(1-smoothstep(25,40,travel)));
        }
        previous=travel;previousGap=gap;
    }
    return 0;
}
// How much of the sun's glint at `p` arrives. A pixel of the glint is many small facets, each reflecting the
// sun from a slightly different direction within `spread` radians of it, so what hides it is averaged over that
// cone: four rays around the sun's direction and four taps of the sun's shadow maps around the point, turned
// per pixel (temporal antialiasing smooths the rest). The shadow maps end at 64 m (shadows.hlsli), so each ray
// is also tested against the region's terrain heights (softly, any distance within the region) and the
// frame's depth (what the eye sees between the water and the sun, with some thickness behind it).
float glint_visibility(float3 p,float spread,float2 pixel) {
    float3 s=sunDirection.xyz,r=normalize(cross(s,float3(0,1,0))),u=cross(r,s);
    float turn=6.2831853*frac(52.9829189*frac(dot(pixel,float2(.06711056,.00583715))));
    float rays=0,shadow=0;
    [loop]for(uint k=0;k<4;++k) {
        float a=turn+k*2.39996323,radius=sqrt((k+.5)/4);float2 cs=float2(cos(a),sin(a))*radius;
        shadow+=sun_visibility(p-shadowCamera.xyz+float3(cs.x,0,cs.y)*.75,float3(0,1,0));
        float3 d=normalize(s+(r*cs.x+u*cs.y)*spread);float lit=1;
        [loop]for(uint i=1;i<=16 && lit>0;++i) {
            float travel=i*i*2.;float3 q=p+d*travel;
            float2 xy=float2(q.x,-q.z);
            if(all(xy>=0)&&all(xy<=511))lit=min(lit,saturate((q.y-waterTerrain.SampleLevel(waterClamp,(xy+.5)/512,0))/(.5+travel*.02)));
            float4 c=mul(float4(q,1),waterVP);
            if(c.w<=0)continue;
            float2 uv=c.xy/c.w*float2(.5,-.5)+.5;
            if(any(uv<=0)||any(uv>=1)||waterDepth.SampleLevel(waterClamp,uv,0)>=.999999)continue;
            float gap=length(q-waterEye.xyz)-length(receiver(uv)-waterEye.xyz);
            if(gap>0 && gap<4+travel*.25)lit=0;
        }
        rays+=lit;
    }
    return min(rays,shadow)/4;
}
// The planar reflection (Renderer::draw): the scene mirrored in the water plane, as the eye's mirror image
// saw it when it was drawn. A point of the flat surface reflects what that eye sees at the same point. A
// wave's tilt moves the lookup the way it moves the reflected ray, over a few metres of it. rgb, and how
// much of it there is: none past the picture's edges, where the caller's own reflection stands in.
float4 planar_reflection(float3 p,float3 ray,float3 n,float t) {
    if(waterReflectionState.x==0)return 0;
    float3 tilt=reflect(ray,n)-reflect(ray,float3(0,1,0));
    float4 c=mul(float4(p+tilt*min(8,.5+t*.15),1),waterReflectionVP);
    if(c.w<=0)return 0;
    float2 uv=c.xy/c.w*float2(.5,-.5)+.5;
    float edge=min(min(uv.x,uv.y),min(1-uv.x,1-uv.y));
    if(edge<=0)return 0;
    float4 picture=waterReflection.SampleLevel(waterClamp,uv,0);
    if(picture.a<0)return 0; // not drawn there (water_mask): the caller's own reflection stands in
    return float4(picture.rgb,smoothstep(0,.03,edge));
}
// Where the planar reflection's picture need not be drawn (WaterRenderer::reflection_mask). The picture is
// the main view, waterViewport.z times wider, so a pixel of it has a place on the screen; the constants here
// are the main view's, and waterDepth is its depth so far. The result is the depth the picture starts with:
// in front of everything, unless the main view shows water at that place or close by. A wave's tilt moves
// what a pixel of water reads by a few hundredths of the screen.
float water_mask(float4 p:SV_Position):SV_Depth {
    float2 centre=(p.xy/waterViewport.xy-.5)*waterViewport.z+.5;
    float2 spacing=.03*float2(waterViewport.y/waterViewport.x,1);
    for(int row=-2;row<=2;++row)for(int column=-2;column<=2;++column) {
        float2 uv=saturate(centre+float2(column,row)*spacing);
        float3 ray=normalize(unproject(uv,.999)-waterEye.xyz);
        if(ray.y>-1e-5)continue;
        float t=(waterEye.w-waterEye.y)/ray.y;
        if(t>waterViewport.w)continue;
        float4 c=mul(float4(waterEye.xyz+ray*t,1),waterVP);
        if(min(c.z/c.w,.9999999)<=waterDepth.SampleLevel(waterClamp,uv,0))return 1;
    }
    return 0;
}
// Whether water near enough to reflect the scene is in view (WaterRenderer::showing): the surface's own
// test of where the water is and what stands in front of it, less the water past twice the draw distance,
// which reflects nothing and reaches to the horizon. Nothing is written; the pixels that pass are counted.
void water_showing(float4 pixel:SV_Position) {
    float3 ray=normalize(unproject(pixel.xy/waterViewport.xy,.999)-waterEye.xyz);
    float t=(waterEye.w-waterEye.y)/(abs(ray.y)>1e-6 ? ray.y:1e-6);
    if(t<=0 || t>waterViewport.w*2)discard;
    float4 projected=mul(float4(waterEye.xyz+ray*t,1),waterVP);
    if(min(projected.z/projected.w,.9999999)>waterDepth.Load(int3(int2(pixel.xy),0)))discard;
}
struct WaterOutput {float4 color:SV_Target0;float depth:SV_Depth;};
WaterOutput water_ps(float4 pixel:SV_Position) {
    float2 uv=pixel.xy/waterViewport.xy;
    float3 ray=normalize(unproject(uv,.999)-waterEye.xyz);
    float t=(waterEye.w-waterEye.y)/(abs(ray.y)>1e-6 ? ray.y:1e-6);
    float sceneDepth=waterDepth.Load(int3(int2(pixel.xy),0));
    bool underwater=waterEye.y<waterEye.w;
    if(t<=0 || t>50000) {
        // Under the water a look that never meets the surface, past everything, ends in the water's own light.
        if(underwater && sceneDepth>=.999999) {
            WaterOutput deep;deep.color=float4(safe_hdr(water_fog(0,waterEye.xyz,ray*1000)),1);deep.depth=.9999999;return deep;
        }
        discard;
    }
    float3 p=waterEye.xyz+ray*t;
    float4 projected=mul(float4(p,1),waterVP);
    float surfaceDepth=min(projected.z/projected.w,.9999999);
    if(surfaceDepth>sceneDepth)discard;
    float footprint=max(length(ddx(p.xz)),length(ddy(p.xz))); // before the early exit, while the whole quad runs
    // Past twice the draw distance the water has become the sky (below); nothing else is needed.
    float far=smoothstep(waterViewport.w*.6,waterViewport.w*2,t);
    if(!underwater && far>=1) {WaterOutput sky;sky.color=float4(safe_hdr(water_horizon(ray)),1);sky.depth=surfaceDepth;return sky;}
    float shore=bottom_depth(p);
    float damping=smoothstep(.03,2.5,shore),calm=lerp(1,lerp(.15,1,damping),waterWaveSettings.z);
    Waves wave=waves(p.xz,footprint);
    float3 wakes=wake(p.xz,footprint);
    float2 slope=wave.slope*calm+wakes.xy;
    float3 n=normalize(float3(-slope.x,1,-slope.y));
    if(underwater)n=-n;
    float3 v=-ray;
    float3 original=receiver(uv);
    float thickness=sceneDepth>=.999999 ? 80 : max(0,length(original-p));
    float3 bend=refract(ray,n,underwater ? 1.333:1/1.333)-refract(ray,underwater ? float3(0,-1,0):float3(0,1,0),underwater ? 1.333:1/1.333);
    float3 distorted=p+(ray+bend*(.7*waterOptics.w))*min(thickness,8);
    float4 refractedClip=mul(float4(distorted,1),waterVP);
    float2 refractedUV=refractedClip.xy/max(refractedClip.w,.001)*float2(.5,-.5)+.5;
    // Retreat the lookup at silhouettes; blending two scene images creates ghosting.
    [unroll]for(uint j=0;j<5;++j) {
        float3 candidate=receiver(saturate(refractedUV));
        bool valid=all(refractedUV>.002)&&all(refractedUV<.998)&&(!underwater ? candidate.y<waterEye.w-.005:true);
        if(valid)break;
        refractedUV=lerp(uv,refractedUV,.5);
    }
    if(any(refractedUV<0)||any(refractedUV>1)||(!underwater && receiver(saturate(refractedUV)).y>=waterEye.w))refractedUV=uv;
    float3 behind=receiver(refractedUV);
    thickness=sceneDepth>=.999999 ? 80:max(0,length(behind-p));
    // From below, the water between the eye and the surface is water_fog's, over the whole colour (below).
    float3 transmission=underwater ? 1 : absorption(thickness);
    // shortcut: blended receivers use the opaque depth; add per-layer transport if live glass/hair requires it.
    // What lies under the water carries its own caustics (scene.hlsl water_caustics).
    float3 refracted=waterScene.SampleLevel(waterClamp,refractedUV,0).rgb;
    float3 transmitted=refracted*transmission+scatter_light(ray)*(1-transmission);
    // A region's water tilts the reflected ray more or less than the waves do (normal_scale).
    float3 mirror=n;
    if(waterTurn.z==1 && any(waterRegion.zw!=1)) {mirror=normalize(float3(-slope.x*waterRegion.z,1,-slope.y*waterRegion.w));if(underwater)mirror=-mirror;}
    float3 reflectedRay=reflect(ray,mirror);
    // Where the planar reflection covers the pixel, the probes and the nearby reflections are not needed.
    float4 planar=underwater ? 0 : planar_reflection(p,ray,mirror,t);
    planar.a*=mirror_share();
    float3 radiance=0;
    if(!underwater && planar.a<1) {
        float3 ambient=diffuse_sky(n);
        radiance=filtered_sky(reflectedRay,waterOptics.y);
        probe_lighting(p,n,reflectedRay,waterOptics.y,ambient,radiance);
        float4 ssr=local_reflection(p+n*.015,reflectedRay);
        radiance=lerp(radiance,ssr.rgb,ssr.a*mirror_share());
    }
    radiance=lerp(radiance,planar.rgb,planar.a);
    float nv=saturate(dot(n,v));float fresnel=(.02037+.97963*pow(1-nv,5))*waterOptics.z;
    // A region's water moves it by as much as its Second Life weight differs from the default water's.
    if(waterTurn.z==1)fresnel=saturate(fresnel+(sl_fresnel(nv,waterRegion.xy)-sl_fresnel(nv,float2(.3999,.5)))*waterOptics.z);
    if(underwater) {
        // From below the sky shows only through a window overhead: past the critical angle the surface mirrors
        // the water under it whole. The reflectance is taken on the air's side of the surface.
        float3 above=refract(ray,n,1.333);
        fresnel=dot(above,above)<1e-6 ? 1 : .02037+.97963*pow(1-saturate(dot(above,-n)),5);
        radiance=water_inscatter(reflectedRay,(max(0,waterEye.w-waterEye.y)+2)*water_under());
    }
    float3 h=normalize(v+sunDirection.xyz);
    // Wave slopes the pixel cannot show (waves()) still tilt facets toward the sun. Their variance widens the
    // glint (Beckmann: m^2 = 2 sigma^2), which draws a low sun's long glitter path toward the eye.
    float unresolved=wave.hidden*calm*calm*waterEffects.w;
    float rough=waterOptics.y+min(.15,footprint*.04),a2=pow(rough,4)+2*unresolved;
    float nh=saturate(dot(n,h)),nl=saturate(dot(n,sunDirection.xyz));
    float denom=nh*nh*(a2-1)+1;
    float distribution=a2/(3.14159265*max(denom*denom,1e-8));
    float k=rough*rough*.5;
    float geometry=nv/(nv*(1-k)+k)*nl/(nl*(1-k)+k);
    float fh=.02037+.97963*pow(1-saturate(dot(v,h)),5);
    float3 glint=waterOptics.z*sunColor.rgb*3.14159265*distribution*geometry*fh/max(4*nv,.001);
    [branch] if(dot(glint,1)>1e-3)glint*=glint_visibility(p,clamp(sqrt(a2)*.5,.005,.1),pixel.xy);
    float noise=.5+.25*sin(p.x*3.7+p.z*2.1)+.25*sin(p.z*5.3-p.x*1.3);
    float surge=.5+.5*sin(shore*7-waterViewport.z*1.6+sin(p.x*.4+p.z*.6));
    float shoreFoam=(1-smoothstep(.05,1.1,shore))*smoothstep(.02,.12,shore)*smoothstep(.35,.85,surge+noise*.25);
    float contact=(1-smoothstep(.02,.32,thickness))*smoothstep(.35,.8,noise);
    float whitecap=smoothstep(.25,.5,length(wave.swell*calm))*smoothstep(.55,.85,noise);
    // A wake's foam: whole where it is thick, and as it thins left only in patches the chop's pattern picks
    // out (about half a metre across), each with the ripples' finer grain at its edge.
    float wakeFoam=0;
    [branch] if(wakes.z>0) {
        float lace=saturate(length(waterWaves.SampleLevel(waterWrap,p.xz/7,0).zw)*9)*.8+saturate(length(waterRipples.SampleLevel(waterWrap,p.xz/1.7,0).xy)*10)*.2;
        wakeFoam=smoothstep(.35,1,wakes.z*(.2+1.1*lace));
    }
    float foam=saturate((max(shoreFoam,contact)+whitecap*.5)*waterEffects.x+wakeFoam);
    float3 color=transmitted*(1-fresnel)+radiance*fresnel+glint;
    color=lerp(color,(diffuse_sky(float3(0,1,0))+sunColor.rgb*sun_visibility(p-shadowCamera.xyz,float3(0,1,0)))*.65,foam*.85);
    if(underwater)color=water_fog(color,waterEye.xyz,ray*t);
    // A Second Life sky's haze toward the eye, as on other surfaces; not from below the surface. Far off,
    // the water becomes the sky, so that the two meet at the horizon without an edge.
    else color=lerp(atmosphere_haze(color,ray*t),water_horizon(ray),far);
    WaterOutput result;result.color=float4(safe_hdr(color),1);result.depth=surfaceDepth;return result;
}

WaterOutput water_temporal(float4 pixel:SV_Position,out float4 motion:SV_Target1) {
    motion=0;
    return water_ps(pixel);
}
