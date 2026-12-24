#include "scene.hlsl"
cbuffer WaterFrame : register(b0,space8) {
    row_major float4x4 waterInverseVP,waterVP;
    float4 waterEye,waterViewport; // eye.w mean height; viewport.z time, w far distance
    float4 waterWaveSettings; // size, strength, shallow damping, ripples
    float4 waterOptics; // clarity, roughness, reflections, refraction
    float4 waterEffects; // foam, caustics, nearby reflections, glitter
    row_major float4x4 waterReflectionVP; // world to the planar reflection's clip space
    float4 waterReflectionState; // x: 1 when there is a planar reflection; y: 1 while its own sky is drawn, with the clouds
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
    // The main view's clouds are laid over it later (clouds.hlsl); the planar reflection has only this.
    [branch] if(waterReflectionState.y*cloudReflection.y>0) {cloudRise=cloudReflection.y;c=reflect_clouds(c,ray,0,1);}
    // The sky already holds Second Life's haze; volumetric fog's extra mist lies in front of it.
    float2 volume;float3 mist;
    if(fog_sample(ray*(2*fogFlags.z),2*fogFlags.z,volume,mist))c=c*volume.y+mist;
    return float4(c,0);
}
// The sky seen in `ray` just below the horizon, with the mist sky_ps adds: what far water fades into. From high up all the
// water is that far, down to straight below, and the clouds in it stood as sharp and bright as in the sky: they are
// blurred by the waves (`roughness`, water_blur), and reflected as water does, whole at the horizon and hardly from above.
// `ends` goes to 0 where the surface stops being drawn (waterEnd) and the bare sky takes over.
float3 water_horizon(float3 ray,float roughness,float ends) {
    // Second Life's sky turns to 32 km of full haze .65 degrees below level however thin its air (atmosphere.hlsli,
    // rel.y<0), a bright line on the sea under a sky with almost none: there far water takes the sky at level instead,
    // the one it meets. Unchanged from a max_y times density_multiplier of .04 up, where the horizon is all haze anyway;
    // cubed, so that under thin air the sea seen from high up, whose far part lies well below level, keeps clear of it too.
    float3 view=ray;if(atmosphere_on() && ray.y<0) {float air=saturate(25*atmosphereBlueDensity.w*atmosphereHaze.y);view.y*=air*air*air;view=normalize(view);}
    float3 sky=sky_radiance(view);float2 volume;float3 mist;
    // The clouds as far above level as it lies below, which are the sky itself at the horizon.
    [branch] if(cloudReflection.y>0)sky=reflect_clouds(sky,float3(ray.x,abs(ray.y),ray.z),roughness,ends*(.02037+.97963*pow(1-saturate(abs(ray.y)),5)));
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
// How rough the water is to what it mirrors, its own roughness and the waves a pixel no longer shows, from high up: flat
// for want of them, it mirrored the clouds as a pond does. `across` is the metres a pixel covers across the look and
// `down` how steep that look is. Seen low over the water, where waves stand one behind the other and their fronts show, it
// is left as it was, however far off. It comes in as the chop goes.
float water_blur(float across,float down) {
    float4 lost=smoothstep(-3,1,log2(max(across*sqrt(saturate(down)),1e-5)/(wavePeak*waterWaveSettings.x)));
    float ripples=waterWaveSettings.w,strength=waterWaveSettings.y;
    float hidden=(dot(lost,waveVariance*float4(1,1,ripples*ripples,ripples*ripples))+.025)*strength*strength*lost.y*lost.y;
    return min(1,pow(pow(waterOptics.y,4)+2*hidden,.25));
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
// Where the trace below reads the scene. From under the water it is the middle of a pixel: the scene's copy still holds the
// bare sky where nothing stands, and what is above the surface without the water before it; blended into a mirrored
// thing's edge or foot, they drew pale lines.
float2 traced(float2 uv,float side) {return side>0 ? uv : (floor(uv*waterViewport.xy)+.5)/waterViewport.xy;}
// `side`: 1 from above the water, -1 from below it, where the ray goes down and meets what stands under the surface.
float4 local_reflection(float3 origin,float3 ray,float side) {
    if(waterEffects.z==0 || waterOptics.z==0 || ray.y*side<.01)return 0;
    float previous=0,previousGap=-1;
    [loop]for(uint i=0;i<32;++i) {
        float travel=.08+i*.14+i*i*.035;
        float3 q=origin+ray*travel;
        float4 clipPos=mul(float4(q,1),waterVP);
        if(clipPos.w<=0)break;
        float2 uv=clipPos.xy/clipPos.w*float2(.5,-.5)+.5;
        if(any(uv<=.001)||any(uv>=.999))break;
        uv=traced(uv,side);
        float depth=waterDepth.SampleLevel(waterClamp,uv,0);
        float3 scenePoint=unproject(uv,depth);
        float gap=length(q-waterEye.xyz)-length(scenePoint-waterEye.xyz);
        if(depth<.999999 && (side>0 ? scenePoint.y>=waterEye.w-.03 : scenePoint.y<waterEye.w-.005) && gap>=0 && previousGap<0 && gap<max(.15,(travel-previous)*2)) {
            float lo=previous,hi=travel;
            [unroll]for(uint j=0;j<5;++j) {
                float mid=(lo+hi)*.5;float3 r=origin+ray*mid;
                float4 c=mul(float4(r,1),waterVP);float3 met=receiver(traced(c.xy/c.w*float2(.5,-.5)+.5,side));
                if(length(r-waterEye.xyz)>length(met-waterEye.xyz) && (side>0 || met.y<waterEye.w-.005))hi=mid;else lo=mid;
            }
            float4 c=mul(float4(origin+ray*(side>0 ? (lo+hi)*.5 : hi),1),waterVP);
            // `hi` lies behind what was met, so from under the water its pixel holds that thing alone, up to the waterline,
            // where its image joins it.
            uv=traced(c.xy/c.w*float2(.5,-.5)+.5,side);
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
// per pixel (temporal antialiasing smooths the rest). The shadow maps end at a distance (shadows.hlsli), so each
// ray is also tested against the region's terrain heights (softly, any distance within the region) and the
// frame's depth (what the eye sees between the water and the sun, with some thickness behind it).
float glint_visibility(float3 p,float spread,float2 pixel) {
    float3 s=sunDirection.xyz,r=normalize(cross(s,float3(0,1,0))),u=cross(r,s);
    float turn=6.2831853*frac(52.9829189*frac(dot(pixel,float2(.06711056,.00583715)))+.61803399*shadowSoft.z); // moved on each frame, as shadow_noise is
    float rays=0,shadow=0;
    // Under a low light ahead the maps close around the eye take far water too, which lies inside them as the light sees
    // it, but they hold casters only some 200 m toward the light (src/shadows.h caster_extension): a hill past that left
    // the glint in its own shadow. Far water also asks the widest ring in use, which holds them twice as far; a texel and
    // a half higher, since under a low sun the bed that far below the surface lies in the same texel and shaded the shallows.
    float3 from=p-shadowCamera.xyz;float beyond=shadowFlags.y!=0 ? saturate(length(from)/32-1) : 0;uint ring=shadowLayers.z<31 ? shadowLayers.z : shadowLayers.y;
    [loop]for(uint j=0;j<4;++j) {
        float a=turn+j*2.39996323,radius=.75*sqrt((j+.5)/4);float3 at=from+float3(cos(a),0,sin(a))*radius;
        float seen=sun_visibility(at,float3(0,1,0));
        [branch] if(beyond>0 && seen>0)seen=min(seen,lerp(1,cascade_visibility(ring,at+float3(0,1.5*shadowDepthExtent[ring].w,0),float3(0,1,0)),beyond));
        shadow+=seen;
    }
    if(shadow<=0)return 0;
    [loop]for(uint k=0;k<4;++k) {
        float a=turn+k*2.39996323,radius=sqrt((k+.5)/4);float2 cs=float2(cos(a),sin(a))*radius;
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
    float3 q=p+(reflect(ray,n)-reflect(ray,float3(0,1,0)))*min(8,.5+t*.15);
    // That place can lie past the waterline of something standing in the water, where the picture holds nothing of it
    // (what is under the surface is cut off, waterClip) and the sky showed between the thing and its image. Where the main
    // view has something above the water there, farther off than this point, the point's own place stands in.
    float4 m=mul(float4(q.x,2*waterEye.w-q.y,q.z,1),waterVP);float2 at=saturate(m.xy/max(m.w,.001)*float2(.5,-.5)+.5);
    float depth=waterDepth.Load(int3(int2(at*waterViewport.xy),0));float3 seen=unproject(at,depth);
    if(depth<.999999 && seen.y>waterEye.w && dot(seen.xz-p.xz,ray.xz)>0)q=p;
    float4 c=mul(float4(q,1),waterReflectionVP);
    if(c.w<=0)return 0;
    // The picture is cut at the waterline at the middles of its pixels, so a filtered read there mixes in the sky: it is
    // read one of its pixels farther into the image, the way what stands there goes up.
    float2 size;waterReflection.GetDimensions(size.x,size.y);
    float2 up=(waterReflectionVP[1].xy*c.w-c.xy*waterReflectionVP[1].w)*float2(size.x,-size.y);
    float2 uv=c.xy/c.w*float2(.5,-.5)+.5+up/max(length(up),1e-6)/size;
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
static const float waterEnd=50000; // metres
// How many metres of haze lie over water `t` metres off, down `ray`, from an eye `height` over it. Second Life's haze is as
// thick at every height, and the physical sky's is that of an eye at sea level unless altitude_effect says otherwise, so a
// look down ran on below the ground, where it only thickens: from a few kilometres up either hid the sea straight below.
// Here it is what really lies between that height and the sea. Up to 200 m it is left as it was, as the land beside has it.
float haze_path(float t,float3 ray,float height) {
    float eased=smoothstep(200,1000,height);
    [branch] if(eased<=0)return t;
    float x=height/physicalMieHeight,path=t*(1-exp(-x))/x;
    if(atmosphereGlow.z!=0)path=min(t,physicalMieHeight/max(-ray.y,1e-4)*log(1+exp(max(physicalMoon.w-physicalGround,0)/physicalMieHeight)*(1-exp(-x))));
    return lerp(t,path,eased);
}
struct WaterOutput {float4 color:SV_Target0;float depth:SV_Depth;};
WaterOutput water_ps(float4 pixel:SV_Position) {
    float2 uv=pixel.xy/waterViewport.xy;
    // The view ray from the matrix's own columns, which hold no position. Through the inverse it is up to some ten-thousandths
    // of a radian off, more the further the eye is from the region's corner: centimetres of depth at a few hundred metres.
    float3 forward=waterVP._m03_m13_m23,across=waterVP._m00_m10_m20,up=waterVP._m01_m11_m21;
    float2 shift=float2(dot(across,forward),dot(up,forward)),place=uv*float2(2,-2)+float2(-1,1)-shift;
    across-=shift.x*forward;up-=shift.y*forward;
    float3 ray=normalize(forward+across*(place.x/dot(across,across))+up*(place.y/dot(up,up)));
    float t=(waterEye.w-waterEye.y)/(abs(ray.y)>1e-6 ? ray.y:1e-6);
    float sceneDepth=waterDepth.Load(int3(int2(pixel.xy),0));
    bool underwater=waterEye.y<waterEye.w;
    if(t<=0 || t>waterEnd) {
        // Under the water a look that never meets the surface, past everything, ends in the water's own light.
        if(underwater && sceneDepth>=.999999) {
            WaterOutput deep;deep.color=float4(safe_hdr(water_fog(0,waterEye.xyz,ray*1000)),1);deep.depth=.9999999;return deep;
        }
        discard;
    }
    float3 p=waterEye.xyz+ray*t;
    float4 projected=mul(float4(p,1),waterVP);
    float surfaceDepth=min(projected.z/projected.w,.9999999);
    // The two depths come through different matrices and differ by a few of a float's last steps, centimetres at a few
    // hundred metres, so ground just under the water, which has no haze of its own (scene.hlsl surface_haze), could stand
    // in front of it: in fog it drew a dark dotted line around every coast. Within six steps the ground is brought up to
    // the light of the air before it, the least any hazed surface shows; ground already hazed is left as it is.
    if(surfaceDepth-(underwater ? 0 : 3.6e-7)>sceneDepth)discard;
    float2 spans=float2(length(ddx(p.xz)),length(ddy(p.xz)));float footprint=max(spans.x,spans.y); // before the early exit, while the whole quad runs
    float blur=underwater ? waterOptics.y : water_blur(min(spans.x,spans.y),-ray.y);
    cloudRise=cloudReflection.y>0 ? cloudReflection.y : 1;
    if(surfaceDepth>sceneDepth) {
        WaterOutput edge;edge.color=float4(safe_hdr(max(waterScene.SampleLevel(waterClamp,uv,0).rgb,atmosphere_haze(0,ray*t))),1);edge.depth=sceneDepth;return edge;
    }
    // Past twice the draw distance the water has become the sky (below); nothing else is needed. Only toward the horizon,
    // where the two meet: from a few hundred metres up all of it lies that far off, and the sea below was bare sky.
    float ends=1-smoothstep(.5*waterEnd,waterEnd,t);
    float far=max(smoothstep(waterViewport.w*.6,waterViewport.w*2,t)*(1-smoothstep(.02,.14,-ray.y)),1-ends);
    if(!underwater && far>=1) {WaterOutput sky;sky.color=float4(safe_hdr(water_horizon(ray,blur,ends)),1);sky.depth=surfaceDepth;return sky;}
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
    // Retreat the lookup at silhouettes; blending two scene images creates ghosting. The nearest of the four texels the
    // colour is blended from is the one tested: their blended depth lies between a post and the ground behind it, under
    // the water, and let the post's colour through in specks beside it. Nor is what stands before the surface behind it.
    bool valid=false;
    [unroll]for(uint j=0;j<5;++j) {
        float4 texels=waterDepth.Gather(waterClamp,refractedUV);
        float3 candidate=unproject(refractedUV,min(min(texels.x,texels.y),min(texels.z,texels.w)));
        valid=all(refractedUV>.002)&&all(refractedUV<.998)&&dot(candidate-p,ray)>0&&(underwater || candidate.y<waterEye.w-.005);
        if(valid)break;
        refractedUV=lerp(uv,refractedUV,.5);
    }
    if(!valid)refractedUV=uv;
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
    // Nor can it blur: as the waves are lost from high up the blurred sky takes its place.
    planar.a*=mirror_share()*(1-smoothstep(.06,.14,blur*blur-waterOptics.y*waterOptics.y));
    float3 radiance=0;float4 ssr=0;
    // Inside the window from below the surface mirrors a few hundredths at most: nothing is traced there.
    // Nor past where the scene is drawn, for want of anything near the surface to find.
    [branch] if(planar.a<1 && t<waterViewport.w*2 && (!underwater || dot(n,v)<.75))ssr=local_reflection(p+n*.015,reflectedRay,underwater ? -1 : 1);
    ssr.a*=mirror_share();
    if(!underwater && planar.a<1) {
        float3 ambient=diffuse_sky(n);
        radiance=surroundings(p,n,reflectedRay,blur,ambient,cloudReflection.y>0 ? 1 : 0);
        // What the trace above found near by covers them.
        radiance=lerp(radiance,ssr.rgb,ssr.a);
    }
    radiance=lerp(radiance,planar.rgb,planar.a);
    float nv=saturate(dot(n,v));float fresnel=(.02037+.97963*pow(1-nv,5))*waterOptics.z;
    // A region's water moves it by as much as its Second Life weight differs from the default water's.
    if(waterTurn.z==1)fresnel=saturate(fresnel+(sl_fresnel(nv,waterRegion.xy)-sl_fresnel(nv,float2(.3999,.5)))*waterOptics.z);
    if(underwater) {
        // From below the sky shows only through a window overhead: past the critical angle the surface mirrors
        // the water under it whole. The reflectance is taken on the air's side of the surface. Deep water in that mirror
        // is as dark as it is at the end of the stretch the eye gathers light from (water_fog), so the steeper a wave
        // sends the look down, the darker: that shows the waves, and sets the window off.
        float3 above=refract(ray,n,1.333);
        fresnel=dot(above,above)<1e-6 ? 1 : .02037+.97963*pow(1-saturate(dot(above,-n)),5);
        radiance=water_inscatter(reflectedRay,max(0,-reflectedRay.y)/(water_absorption_rate().g*waterLight.z*waterSight));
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
    // Unlimited, smooth water's lobe reached hundreds of times the sunlight (1200 under a low sun), and its bloom washed
    // over whatever stood in front. It eases toward Second Life's own limit, ten times the light (waterF.glsl). The moon
    // lights surfaces with far more than its disc shows, so its glint takes the share of that light its glow in the
    // sky's haze does, doubled (atmosphereLight.w: a quarter of moon_brightness; the sun's is whole).
    float lobe=3.14159265*distribution*geometry*fh/max(4*nv,.001)*(atmosphere_on() ? min(2*atmosphereLight.w,1) : 1);
    float3 glint=waterOptics.z*sunColor.rgb*(lobe/(1+.1*lobe));
    // The water becomes the sky at a fixed distance (below), over two or three rows of pixels at the horizon from near
    // the surface, where a real sea runs on for kilometres into the haze. The glint, far brighter than white, held out
    // to the end of that and stopped in a cut: it goes sooner, with the distance and over the last degree before the edge.
    // Looking down from high up there is no such edge.
    glint*=(1-far)*max(smoothstep(0,.015,-ray.y-(waterEye.y-waterEye.w)/(waterViewport.w*2)),smoothstep(.02,.14,-ray.y));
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
    // What the underside mirrors of the scene is hazed already, by about as much water as the mirrored way holds.
    if(underwater)color=lerp(water_fog(color,waterEye.xyz,ray*t),ssr.rgb,ssr.a*fresnel*(1-foam*.85));
    // A Second Life sky's haze toward the eye, as on other surfaces; not from below the surface. Far off,
    // the water becomes the sky, so that the two meet at the horizon without an edge.
    else color=lerp(atmosphere_haze(color,ray*haze_path(t,ray,waterEye.y-waterEye.w)),water_horizon(ray,blur,ends),far);
    WaterOutput result;result.color=float4(safe_hdr(color),1);result.depth=surfaceDepth;return result;
}

WaterOutput water_temporal(float4 pixel:SV_Position,out float4 motion:SV_Target1) {
    motion=0;
    return water_ps(pixel);
}
