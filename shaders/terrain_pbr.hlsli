// Each distinct region ground in the frame has a set of four layers with five maps each; a terrain
// face's materialFlags.z names its set. TERRAIN_SETS matches terrain_set_count in renderer.cpp.
#define TERRAIN_SETS 16
cbuffer Terrain : register(b0,space6) {MaterialValues terrainLayers[4*TERRAIN_SETS];};
Texture2D<float4> terrainMaps[20*TERRAIN_SETS] : register(t0,space6);
float3 safe_normalize(float3 value,float3 fallback);
struct TerrainSample {
    float4 color;
    float3 shadingNormal;
    float metal,rough,occlusionValue;
    float3 emission;
    float cutoff;
};
float4 terrain_map(uint terrainSet,uint layer,uint slot,float2 uv,float2 gx,float2 gy) {
    MaterialValues m=terrainLayers[terrainSet*4+layer];
    float3 u=m.uvRows[slot*2].xyz,v=m.uvRows[slot*2+1].xyz;
    float2 mapped=float2(dot(u,float3(uv,1)),dot(v,float3(uv,1)));
    float2 dx=float2(dot(u.xy,gx),dot(v.xy,gx)),dy=float2(dot(u.xy,gy),dot(v.xy,gy));
    return terrainMaps[NonUniformResourceIndex(terrainSet*20+layer*5+slot)].SampleGrad(materialSampler,mapped,dx,dy);
}
TerrainSample terrain_pbr(float3 position,float3 normal,float composition,uint terrainSet) {
    terrainSet=min(terrainSet,uint(TERRAIN_SETS-1));
    TerrainSample result=(TerrainSample)0;
    float3 n=safe_normalize(normal,float3(0,1,0)),signs=step(0,n)*2-1;
    float3 planes=max(pow(abs(n),8)-.01,0); planes/=max(dot(planes,1),1e-6);
    float4 layers=max(1-abs(clamp(composition,0,3)-float4(0,1,2,3))-.1,0); layers/=dot(layers,1);
    float3 p=position/8,dx=ddx(p),dy=ddy(p);
    [unroll] for(uint layer=0;layer<4;++layer) if(layers[layer]>0) {
        MaterialValues m=terrainLayers[terrainSet*4+layer];
        [unroll] for(uint plane=0;plane<3;++plane) if(planes[plane]>0) {
            float3 t,b,axis;
            float2 uv,gx,gy;
            if(plane==0) {
                t=float3(0,0,-signs.x); b=float3(0,1,0); axis=float3(signs.x,0,0);
                uv=float2(-signs.x*p.z,-p.y); gx=float2(-signs.x*dx.z,-dx.y); gy=float2(-signs.x*dy.z,-dy.y);
            } else if(plane==1) {
                t=float3(1,0,0); b=float3(0,0,-1); axis=float3(0,1,0);
                uv=p.xz; gx=dx.xz; gy=dy.xz;
            } else {
                t=float3(signs.z,0,0); b=float3(0,1,0); axis=float3(0,0,signs.z);
                uv=float2(signs.z*p.x,-p.y); gx=float2(signs.z*dx.x,-dx.y); gy=float2(signs.z*dy.x,-dy.y);
            }
            float weight=layers[layer]*planes[plane];
            float4 base=1; float3 orm=1,emission=1,mapped=float3(0,0,1); float ao=1;
            if(m.materialFlags.w & 1u) base=terrain_map(terrainSet,layer,0,uv,gx,gy);
            if(m.materialFlags.w & 2u) {
                mapped=terrain_map(terrainSet,layer,1,uv,gx,gy).xyz*2-1; mapped.xy*=m.pbrFactors.z;
                float2 rotated=float2(m.normalFrame.x*mapped.x-m.normalFrame.y*mapped.y,
                                      m.normalFrame.y*mapped.x+m.normalFrame.x*mapped.y);
                mapped.xy=rotated*m.normalFrame.zw; mapped=safe_normalize(mapped,float3(0,0,1));
            }
            if(m.materialFlags.w & 4u) orm=terrain_map(terrainSet,layer,2,uv,gx,gy).rgb;
            if(m.materialFlags.w & 8u) emission=terrain_map(terrainSet,layer,3,uv,gx,gy).rgb;
            if(m.materialFlags.w & 16u) ao=terrain_map(terrainSet,layer,4,uv,gx,gy).r;
            result.color+=base*m.baseColor*weight;
            // Whiteout projection preserves the geometric normal for a flat normal map on every slope.
            result.shadingNormal+=safe_normalize(n+t*mapped.x+b*mapped.y+axis*((mapped.z-1)*dot(n,axis)),n)*weight;
            result.metal+=saturate(orm.b*m.pbrFactors.x)*weight;
            result.rough+=saturate(orm.g*m.pbrFactors.y)*weight;
            result.occlusionValue+=lerp(1,ao,m.pbrFactors.w)*weight;
            result.emission+=emission*m.emissiveStrength.rgb*m.emissiveStrength.w*weight;
        }
        result.cutoff+=(m.materialFlags.y==2 ? m.legacyFactors.z : 0)*layers[layer];
    }
    result.shadingNormal=safe_normalize(result.shadingNormal,n);
    return result;
}
