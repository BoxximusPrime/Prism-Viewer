TextureCubeArray<float4> probeRadiance : register(t33,space1);
TextureCubeArray<float4> probeIrradiance : register(t34,space1);
// Manual volumes take priority over the camera-local fallback.
// `specular` is what the probes reflect at this point and `surroundings` the share of the caller's own
// reflection (the sky) that still shows beside it: one where no probe reaches, zero where the automatic
// probe or a manual volume covers the point. The caller adds its own reflection times that share, and
// need not work it out where the share is zero, which is nearly everywhere while probes are on.
void probe_lighting(float3 position,float3 n,float3 reflection,float roughness,inout float3 diffuse,out float3 specular,out float surroundings) {
    float total=0,automaticWeight=0,automaticShare=0,coverage=0; float3 d=0,s=0,automaticD=0,automaticS=0;
    // As Second Life's probes (reflectionProbeF.glsl, tapIrradianceMap and doProbeSample): under a PBR-era sky
    // a probe's irradiance times its ambiance is mixed with the grey amblit below an ambiance of one, not with
    // the caller's `diffuse`, which already holds that mix for where no probe reaches (diffuse_sky) and mixed
    // twice let the open sky's light into closed rooms. Under a classic sky Second Life takes no probe irradiance.
    bool classic=atmosphere_on() && classic_sky();
    float3 base=atmosphere_on() && !classic ? dot(from_srgb(atmosphere_amblit(n)),float3(.2126,.7152,.0722)).xxx : diffuse;
    for(uint i=0;i<lightFlags.z;++i) {
        ReflectionProbe p=reflectionProbes[i]; float3 delta=position-p.positionRadius.xyz;
        float3 direction=reflection; float weight=0,fade=0;
        if(p.params.z==2) {
            float3 local=float3(dot(delta,p.axisX.xyz),dot(delta,p.axisY.xyz),dot(delta,p.axisZ.xyz));
            float3 halfSize=float3(p.axisX.w,p.axisY.w,p.axisZ.w);
            float edge=max(max(abs(local.x)/halfSize.x,abs(local.y)/halfSize.y),abs(local.z)/halfSize.z);
            if(edge>=1)continue;
            weight=fade=saturate((1-edge)*10);
            float3 ray=float3(dot(reflection,p.axisX.xyz),dot(reflection,p.axisY.xyz),dot(reflection,p.axisZ.xyz));
            float3 signs=step(0,ray)*2-1;
            float3 distances=(signs*halfSize-local)/(signs*max(abs(ray),1e-6));
            float travel=min(min(distances.x,distances.y),distances.z);
            direction=delta+reflection*max(travel,0);
        } else {
            float r=p.positionRadius.w,dist=length(delta);
            if(dist>=r)continue;
            fade=saturate(2-2*dist/r); weight=fade/max(dist,.1);
            if(p.params.z!=0) {
                float along=dot(delta,reflection);
                float travel=-along+sqrt(max(0,along*along+r*r-dot(delta,delta)));
                direction=delta+reflection*travel;
            }
        }
        float3 sampled=probeRadiance.SampleLevel(projectorSampler,float4(direction,p.params.x),roughness*7).rgb;
        float3 irradiance=probeIrradiance.SampleLevel(projectorSampler,float4(n,p.params.x),0).rgb;
        float3 ambient=classic ? diffuse : lerp(base,irradiance*p.params.y,saturate(p.params.y));
        if(p.params.z==0) {automaticD+=ambient*weight;automaticS+=sampled*weight;automaticWeight+=weight;automaticShare=max(automaticShare,saturate(2*fade));}
        else {d+=ambient*weight;s+=sampled*weight;total+=weight;coverage=max(coverage,fade);}
    }
    specular=0;surroundings=1;
    // The automatic probe gives way to the caller's own light over the last quarter of its reach, not at an edge.
    if(automaticWeight>0) {diffuse=lerp(diffuse,automaticD/automaticWeight,automaticShare);specular=automaticS/automaticWeight*automaticShare;surroundings=1-automaticShare;}
    if(total>0) {diffuse=lerp(diffuse,d/total,coverage);specular=lerp(specular,s/total,coverage);surroundings*=1-coverage;}
}
// The same with the caller's reflection already in `specular`.
void probe_lighting(float3 position,float3 n,float3 reflection,float roughness,inout float3 diffuse,inout float3 specular) {
    float3 own=specular;float surroundings;
    probe_lighting(position,n,reflection,roughness,diffuse,specular,surroundings);
    specular+=own*surroundings;
}
