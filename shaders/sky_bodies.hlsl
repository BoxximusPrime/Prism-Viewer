// The sun, the moon and the stars, as Second Life draws them over its sky (doc/environment-settings.md,
// section 16.4). One draw of camera-facing quads, in order: 1000 stars, the sun, the moon, so that the
// moon covers the stars behind it. Drawn over the sky before anything else; nothing hazes them, but
// volumetric fog's mist lies in front of them as it does in front of the sky.
// Under the physical sky they are dimmed by the air toward them, as against overhead (physical_sky.hlsli), and the
// air's own light lies over the sun and the moon as it does over the sky beside them.
#include "scene.hlsl"
cbuffer SkyBodies : register(b0,space10) {
    row_major float4x4 bodiesViewProjection; // eye-relative position to clip, jittered as the frame is
    float4 bodiesSun;   // xyz: toward the sun; w: half the quad's size at unit distance, 0 when not drawn
    float4 bodiesMoon;  // xyz: toward the moon; w: as for the sun
    float4 bodiesStars; // x: star opacity (star_brightness / 500), y: the field's turn (radians), z: seconds, w: moon_brightness
    uint4 bodiesTextures; // 1 where the sky's own texture is bound: sun, moon, star sprite
};
Texture2D<float4> sunTexture : register(t0,space10);
Texture2D<float4> moonTexture : register(t1,space10);
Texture2D<float4> starTexture : register(t2,space10);
SamplerState bodySampler : register(s0,space10);
static const uint starCount=1000;

struct BodyOut {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
    float3 color : COLOR0;
    float twinkle : TEXCOORD1;
    float3 toward : TEXCOORD2;
    float height : TEXCOORD3; // the sine of this point's own elevation, about
    nointerpolation uint kind : KIND; // 0 star, 1 sun, 2 moon
};
uint body_hash(uint x) {x^=x>>16;x*=0x7feb352du;x^=x>>15;x*=0x846ca68bu;x^=x>>16;return x;}
float body_random(uint star,uint n) {return float(body_hash(star*8+n)&0xffffffu)/16777216.0;}

BodyOut bodies_vs(uint id : SV_VertexID)
{
    static const float2 corners[6]={float2(-1,1),float2(-1,-1),float2(1,-1),float2(-1,1),float2(1,-1),float2(1,1)};
    uint body=id/6;float2 corner=corners[id%6];
    BodyOut o=(BodyOut)0;
    o.uv=corner*float2(.5,-.5)+.5;o.color=1;o.twinkle=1;
    float3 toward;float2 size;
    if(body<starCount) {
        if(bodiesStars.x<.001)return o;
        // Second Life's field: x and y even in -0.5 to 0.5, z in 0 to 0.5 (the upper half), normalised;
        // turning slowly about the vertical. Its axes are x east, y north, z up.
        float3 s=normalize(float3(body_random(body,0)-.5,body_random(body,1)-.5,body_random(body,2)*.5));
        float c=cos(bodiesStars.y),n=sin(bodiesStars.y);
        s=float3(s.x*c-s.y*n,s.x*n+s.y*c,s.z);
        toward=float3(s.x,s.z,-s.y);
        // Sprites 16 to 36 m across on a dome 15000 m away.
        size=((16+body_random(body,3)*20)/15000*.5).xx;
        o.color=float3(.75+body_random(body,4)*.25,1,.75+body_random(body,5)*.25);
        // Twinkling: Second Life flickers each star at random every frame. Here each star varies smoothly,
        // faster than the eye follows but not from frame to frame, more near the horizon where the light
        // crosses more air. The mean stays at Second Life's one half.
        float seconds=bodiesStars.z,amount=lerp(.9,.3,saturate(toward.y));
        float wave=.6*sin(seconds*(1.3+2*body_random(body,6))+6.2831853*body_random(body,7))+
                   .4*sin(seconds*(2.9+3*body_random(body,5))+6.2831853*body_random(body,3));
        o.twinkle=.5+.5*amount*wave;
        o.kind=0;
    } else {
        float4 b=body==starCount ? bodiesSun : bodiesMoon;
        if(b.w<=0)return o;
        toward=b.xyz;
        // Second Life widens both quads toward the horizon.
        float low=1-toward.y;size=b.w*float2(1+low*.3,1+low*.2);
        o.kind=body==starCount ? 1 : 2;
    }
    float3 right=cross(toward,float3(0,1,0));
    right=dot(right,right)>1e-6 ? normalize(right) : float3(1,0,0);
    float3 up=normalize(cross(right,toward));
    float3 p=toward+right*corner.x*size.x+up*corner.y*size.y;
    o.position=mul(float4(p*1000,1),bodiesViewProjection);
    o.position.z=o.position.w*.99999; // past everything, never clipped by the far plane
    o.toward=toward;o.height=p.y;
    return o;
}

float4 bodies_ps(BodyOut i) : SV_Target
{
    float2 at=i.uv*2-1;float r=length(at);
    float3 color;float alpha;
    if(i.kind==0) {
        // Without the sky's sprite, a soft dot of about its strength.
        float4 t=bodiesTextures.z ? starTexture.Sample(bodySampler,i.uv) : float4(1,1,1,.08*exp(-6*r*r));
        float a=t.a*smoothstep(0,.9,bodiesStars.x)*32*i.twinkle;
        // Added to what is there, and no brighter than white, as Second Life's 8-bit target keeps them: past it
        // the thinnest gap in a thick cloud still let a whole star through.
        color=min(t.rgb*i.color*a,1);alpha=0;
    } else if(i.kind==1) {
        if(!bodiesTextures.x)discard;
        float4 t=sunTexture.Sample(bodySampler,i.uv);
        color=t.rgb*t.a;alpha=t.a;
    } else {
        // Without the sky's texture, a plain disc with a darker rim.
        float4 t=bodiesTextures.y ? moonTexture.Sample(bodySampler,i.uv) :
            float4(float3(.78,.78,.75)*pow(saturate(1-r*r*.8),.4),smoothstep(.9,.86,r));
        if(t.a<=2./255)discard;
        // Second Life fades it in over the first 30 degrees above the horizon. Under the physical sky the air
        // does that, and it is only kept from the horizon itself, each part of it by its own height: the far sea there
        // is the sky's colour, and a bright moon ended in a straight cut at a horizon nothing else showed.
        bool physical=atmosphere_on() && atmosphereGlow.z!=0;
        float a=t.a*(physical ? smoothstep(0,.05,i.toward.y)*smoothstep(0,.03,i.height) : saturate(4*i.toward.y*i.toward.y));
        color=t.rgb*bodiesStars.w*a;alpha=a;
    }
    // These pixels are the sky's too, and get its brightness (softenLightF.glsl): sky_hdr_scale, or 1.1 times under a classic sky.
    if(atmosphere_on())color*=classic_sky() ? 1.1 : atmosphereFlags.z;
    [branch] if(atmosphere_on() && atmosphereGlow.z!=0) {
        // Under the physical sky, each is dimmed and reddened by the air toward it as against overhead.
        color*=physical_dimming(i.toward);
        // The disc covers a sky whose glow is far brighter than Second Life's, and drew a dark sun in it: white parts
        // of the sun are at least as bright as the glow there, dark parts (an eclipse) stay as dark as they are. The
        // moon has the light of the air in front of it, the thicker the air the nearer all of the sky's.
        [branch] if(i.kind==1)color=max(color,sunTexture.Sample(bodySampler,i.uv).rgb*alpha*atmosphere_sky(i.toward));
        else if(i.kind==2)color+=alpha*atmosphere_sky(i.toward)*(1-physical_whole_ray(i.toward));
    }
    float2 volume;float3 mist;
    if(fog_sample(i.toward*(2*fogFlags.z),2*fogFlags.z,volume,mist))color=color*volume.y+mist*alpha;
    return float4(color,alpha);
}
