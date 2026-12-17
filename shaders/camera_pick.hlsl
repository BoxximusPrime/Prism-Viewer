cbuffer Pick : register(b0) { uint2 pixel; };
Texture2D<float> scene_depth : register(t0);
RWByteAddressBuffer result : register(u0);
[numthreads(1,1,1)]
void main() { result.Store(0,asuint(scene_depth.Load(int3(pixel,0)))); }
