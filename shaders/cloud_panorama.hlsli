// Where the cloud panorama holds a direction: the sky's upper half folded flat (|x|+|y|+|z| = 1, seen from above) and
// turned an eighth, so that it fills a square whose border is the horizon. No seam and no trigonometry. The square root
// gives the rows near the horizon, where the clouds are flattest, what it takes from those overhead: a texel is about a
// third of a degree there and half that low down.
static const float panoramaSize=512; // texels a side (src/renderer_clouds.cpp, panorama_size)
float2 panorama_place(float3 direction)
{
    float3 a=abs(direction);float2 p=direction.xz/max(a.x+a.y+a.z,1e-6);float r=abs(p.x)+abs(p.y);
    p*=(1-sqrt(saturate(1-r)))/max(r,1e-6);
    return float2(p.x+p.y,p.x-p.y)*.5+.5;
}
float3 panorama_direction(float2 uv)
{
    uv=uv*2-1;float2 p=float2(uv.x+uv.y,uv.x-uv.y)*.5;
    float r=abs(p.x)+abs(p.y),up=1-saturate(r);up*=up;p*=(1-up)/max(r,1e-6);
    return normalize(float3(p.x,up,p.y));
}
