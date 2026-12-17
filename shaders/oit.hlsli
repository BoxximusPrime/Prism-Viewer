#ifndef PRISM_OIT_HLSLI
#define PRISM_OIT_HLSLI
// One blended fragment in a pixel's layers. Colour is unpremultiplied linear HDR as four halves, depth is the distance
// from the eye (negative for a fragment on the far side of the water when both sides share one fill: oit_store in
// scene.hlsl), id names the face for coplanar ties in its low 24 bits and holds the face's glow (0 to 255) in the top
// 8. motion is how far the fragment moved on screen since the last frame, in UV, as two halves, for temporal
// antialiasing (temporal_aa.hlsl); oitUnknownMotion when its previous position is not known, and 0 without temporal
// antialiasing.
struct OitNode { uint rg, ba; float depth; uint id, motion; };
static const uint oitUnknownMotion=0xffffffff;
static const uint oitFaceMask=0xffffff;
// Every pixel has the same number of layers (Renderer::transparency_pool). The pool holds layer 0 of every pixel, then
// layer 1 of every pixel, and so on, so neighbouring pixels' fragments lie together and none is found through another.
// The heads texture counts the fragments that reached each pixel; the first `layers` of them are stored, in the order
// they came, which is nearest object first (GpuVisibility::build, nearest_first).
struct OitLayers {uint width,pixels,layers;};
OitLayers oit_layers(uint width,uint height,uint capacity) {
    OitLayers result;result.width=width;result.pixels=width*height;result.layers=capacity/max(result.pixels,1);
    return result;
}
OitLayers oit_layers(Texture2D<uint> heads,StructuredBuffer<OitNode> nodes) {
    uint width,height,capacity,stride;heads.GetDimensions(width,height);nodes.GetDimensions(capacity,stride);
    return oit_layers(width,height,capacity);
}
uint oit_node(OitLayers layers,uint2 pixel,uint layer) {return layer*layers.pixels+pixel.y*layers.width+pixel.x;}
// A fragment's cover as optical depth, in 1/4096ths of a halving. Each pixel sums it for all its fragments on the near
// side of the water, stored (by their stored alpha) or not (scene.hlsl, oitTail); the composite takes the stored ones'
// away to find what had no layer (oit.hlsl).
static const uint oitCoverUnit=4096;
uint oit_cover(float alpha) {return uint(-log2(1-min(alpha,.999))*oitCoverUnit+.5);}
// The pixel's stored fragments, in the order they came.
uint oit_stored(Texture2D<uint> heads,OitLayers layers,uint2 pixel) {return min(heads.Load(int3(pixel,0)),layers.layers);}
// What shows through a pixel's blended fragments nearer than `limit` (metres from the eye, either side of the water),
// for what is drawn over the composited scene at a depth of its own: particles, nameplates, hover text. An exact
// composite would put it between them; dimming it by those in front is that for what adds light, and close to it otherwise.
float oit_transmittance(Texture2D<uint> heads,StructuredBuffer<OitNode> nodes,uint2 pixel,float limit)
{
    OitLayers layers=oit_layers(heads,nodes);
    float through=1;
    for(uint layer=0,stored=oit_stored(heads,layers,pixel);layer<stored && through>1./256;++layer) {
        OitNode node=nodes[oit_node(layers,pixel,layer)];
        if(abs(node.depth)<limit)through*=1-f16tof32(node.ba>>16);
    }
    return through;
}
#endif
