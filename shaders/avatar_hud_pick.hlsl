cbuffer Pixel : register(b0) {uint2 pixel;};
Texture2D<uint> picks : register(t0);
RWByteAddressBuffer result : register(u0);
[numthreads(1,1,1)]
void main() {result.Store(0,picks.Load(int3(pixel,0)));}
