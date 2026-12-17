// Build-mode handles, drawn over the finished scene and over everything in it, so a handle inside or behind an
// object is never hidden. Parcel lines and ban lines (style 1) are hidden where `sceneDepth` is nearer; ban lines
// (style 2) draw the previous viewer's NoEntryLines bands: 0.16 m tall every 2 m, with diagonal stripes 0.5 m apart.
Texture2D<float> sceneDepth : register(t0);
cbuffer Overlay : register(b0) { row_major float4x4 clip; };

struct Vertex { float3 position : POSITION; float4 color : COLOR; float2 pattern : PATTERN; uint style : STYLE; };
struct Fragment { float4 position : SV_Position; float4 color : COLOR; float2 pattern : PATTERN; nointerpolation uint style : STYLE; };

Fragment vs_main(Vertex input) {
    Fragment output;
    output.position=mul(float4(input.position,1),clip);
    output.color=input.color;
    output.pattern=input.pattern;
    output.style=input.style;
    return output;
}

float4 ps_main(Fragment input) : SV_Target {
    if((input.style&1u)!=0 && input.position.z>sceneDepth.Load(int3(input.position.xy,0))+2e-6) discard;
    float4 color=input.color;
    if((input.style&2u)!=0) {
        const float band=frac(input.pattern.y*.5);
        if(band<.461 || band>.539) discard;
        const bool light=frac((input.pattern.x+input.pattern.y)*2.)<.3;
        color.rgb=light ? lerp(color.rgb,1..xxx,.4) : color.rgb;
    }
    return color;
}
