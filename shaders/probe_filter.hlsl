cbuffer Parameters : register(b0) {
    uint4 info; // face, size, destination cube, mode (specular/diffuse/downsample)
    float4 values,horizon,zenith,ground;
    // A Second Life sky's own values, as scene.hlsl's Lighting holds them; atmosphereFlags.x is zero for
    // the plain gradient above.
    float4 sunDirection,atmosphereFlags,atmosphereLight,atmosphereSunlit,atmosphereBlueDensity,atmosphereBlueHorizon,atmosphereHaze,atmosphereGlow,atmosphereAmbient;
    // The physical sky, when atmosphereGlow.z is set (physical_sky.hlsli).
    float4 physicalSun,physicalMoon,physicalSunSource,physicalMoonSource,physicalRayleigh;
};
float3 from_srgb(float3 x) {return lerp(x/12.92,pow((x+.055)/1.055,2.4),step(.04045,x));}
TextureCube<float4> source : register(t0);
RWTexture2DArray<float4> destination : register(u0);
SamplerState filterSampler : register(s0);
// The physical sky's tables, for the sky pass (physical_sky.hlsl).
Texture2DArray<float4> physicalSkyView : register(t1);
StructuredBuffer<float4> physicalSummary : register(t2);
#define ATMOSPHERE_TABLES
#define PHYSICAL_SAMPLER filterSampler
#include "atmosphere.hlsli"
float3 cube_direction(uint face,float2 uv) {
    float u=uv.x,v=uv.y;
    if(face==0)return float3(1,-v,-u);
    if(face==1)return float3(-1,-v,u);
    if(face==2)return float3(u,1,v);
    if(face==3)return float3(u,-1,-v);
    if(face==4)return float3(u,-v,1);
    return float3(-u,-v,-1);
}
float4 vs_sky(uint id:SV_VertexID):SV_Position {
    float2 uv=float2((id<<1)&2,id&2); return float4(uv*float2(2,-2)+float2(-1,1),0,1);
}
// Alpha, here and in the probes, is how much of a direction something in the scene covers: none of it yet, and what is
// drawn over the sky adds its own. Clouds show in the rest of a reflection (scene.hlsl, reflect_clouds).
float4 ps_sky(float4 position:SV_Position):SV_Target {
    float3 dir=normalize(cube_direction(info.x,position.xy/info.y*2-1));
    // Under a region's sky, the sky itself, as the main view shows it; otherwise the gradient.
    if(atmosphereFlags.x!=0) {
        // Under the physical sky the irradiance pass (values.w) draws Second Life's own, whose constants come
        // with no ambient light and its blues grey (ReflectionProbes::sky), as Second Life captures it. The
        // physical tables are fitted to the sky as shown, ambient light and all, so greyed they lit surfaces
        // about as brightly as the sky as shown, many times Second Life's ambient under a sky with much ambient.
        if(values.w==0)return float4(atmosphere_sky(dir),0);
        // Through twilight it is part lit by the sun just below the horizon, whose colour comes in `horizon`, and part
        // by the moon (src/sky_lighting.cpp, twilight_sun and twilight_moon), as the physical sky is.
        float3 sky=atmosphere_sky_second_life(dir)*values.z;
        if(values.y>0)sky+=atmosphere_sky_second_life_lit(dir,float3(physicalSun.x,max(physicalSun.y,-.1),physicalSun.z),horizon.rgb,1)*values.y;
        return float4(sky,0);
    }
    return float4(dir.y>=0 ? lerp(horizon.rgb,zenith.rgb,dir.y) : lerp(horizon.rgb,ground.rgb,-dir.y),0);
}
[numthreads(8,8,1)]
void cs_filter(uint3 pixel:SV_DispatchThreadID) {
    if(any(pixel.xy>=info.y) || pixel.z>=6)return;
    float3 n=normalize(cube_direction(pixel.z,(float2(pixel.xy)+.5)/info.y*2-1));
    if(info.w==2) {
        destination[pixel]=source.SampleLevel(filterSampler,n,0);
        return;
    }
    float4 color=0; float total=0;
    if(info.w==0 && values.x==0) {color=source.SampleLevel(filterSampler,n,0);total=1;}
    else {
        float3 up=abs(n.z)<.999 ? float3(0,0,1) : float3(1,0,0);
        float3 t=normalize(cross(up,n)),b=cross(n,t);
        const uint samples=64;
        uint width,height,levels;source.GetDimensions(0,width,height,levels);
        for(uint i=0;i<samples;++i) {
            float2 xi=float2((i+.5)/samples,reversebits(i)*2.3283064365386963e-10);
            float phi=6.2831853*xi.x;
            float a=values.x*values.x;
            float cosine=info.w!=0 ? sqrt(1-xi.y) : sqrt((1-xi.y)/(1+(a*a-1)*xi.y));
            float sine=sqrt(max(0,1-cosine*cosine));
            float3 h=t*(cos(phi)*sine)+b*(sin(phi)*sine)+n*cosine;
            float3 l=info.w!=0 ? h : reflect(-n,h);
            float weight=info.w!=0 ? 1 : saturate(dot(n,l));
            float denominator=cosine*cosine*(a*a-1)+1;
            float pdf=info.w!=0 ? cosine/3.14159265 : a*a/(12.5663706*denominator*denominator);
            float major=max(abs(l.x),max(abs(l.y),abs(l.z)));
            float texel_solid_angle=4*major*major*major/(width*height);
            // Filter each sample's solid angle so small bright emitters cannot alias into bands.
            float lod=max(0,.5*log2(1/(samples*max(pdf,1e-6)*texel_solid_angle)));
            color+=source.SampleLevel(filterSampler,l,lod)*weight; total+=weight;
        }
    }
    destination[uint3(pixel.xy,info.z*6+pixel.z)]=float4(clamp(color.rgb/max(total,1e-6),0,60000),saturate(color.a/max(total,1e-6)));
}
