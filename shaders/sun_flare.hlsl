// The sun's lens flare (renderer.cpp, draw_sun_flare), added to the finished bloom, which tone mapping adds to the scene:
// so it is drawn at half size, is never in the antialiasing's history, and the look and HDR output apply to it. How much
// of the sun shows is worked out once, in the vertex shader; with none of it showing no pixel is drawn.
Texture2D<float> depth : register(t0);   // the scene's
Texture2D<float4> clouds : register(t1); // the volumetric clouds: alpha is how much of the sky they let through
Texture2D<float4> sunTexture : register(t2);
StructuredBuffer<float> exposure : register(t3);
SamplerState linearClamp : register(s0);
cbuffer Flare : register(b0) {
    float2 sun;     // where it is in the view (UV)
    float2 extent;  // half the size of its quad (UV)
    float3 color;
    float rays;
    float ghosts;
    float aspect;   // width over height
    float bare;     // the light where the sun's texture is clear: 1 under the physical sky, whose glow shows there
};
// Farther than anything drawn (clouds.hlsl, cloudSkyDepth).
static const float skyDepth=.9999998;

struct FlareOut {float4 position : SV_Position;float2 uv : TEXCOORD0;nointerpolation float visible : TEXCOORD1;};
FlareOut vs_main(uint id : SV_VertexID)
{
    // Points spread evenly over the disc, about half as wide as its quad. Past the edge of the view counts as hidden, so
    // the flare fades as the sun leaves it.
    static const uint points=48;
    uint width,height;depth.GetDimensions(width,height);
    float seen=0,light=0;
    for(uint i=0;i<points;++i) {
        float angle=i*2.39996323,radius=.5*sqrt((i+.5)/points);
        float2 at=float2(cos(angle),sin(angle))*radius,uv=sun+at*extent;
        // A sky can name a sun that is all but blank, or an eclipse: no light, no flare.
        float4 disc=sunTexture.SampleLevel(linearClamp,.5+.5*at,1);
        light+=lerp(bare,dot(disc.rgb,float3(.2126,.7152,.0722)),disc.a);
        if(any(uv<0) || any(uv>=1))continue;
        if(depth.Load(int3(uv*float2(width,height),0))>=skyDepth)seen+=saturate(clouds.SampleLevel(linearClamp,uv,0).a);
    }
    FlareOut o;
    o.visible=seen/points*saturate(1.5*light/points);
    o.uv=float2((id<<1)&2,id&2);
    o.position=o.visible>.004 ? float4(o.uv*float2(2,-2)+float2(-1,1),0,1) : float4(-2,-2,0,1);
    return o;
}

// Ghosts: where each lies on the line from the sun (1) through the middle of the view (0) and past it, its radius
// (the view's height is 1), its strength, and how hollow it is.
static const uint ghostCount=8;
static const float4 ghostShapes[ghostCount]={
    float4(.62,.022,.060,.2),float4(.38,.050,.028,.5),float4(.17,.014,.075,0),float4(-.22,.034,.045,.4),
    float4(-.42,.085,.022,.7),float4(-.68,.020,.070,.1),float4(-.95,.130,.020,.85),float4(-1.35,.240,.014,.95)};
static const float3 ghostTints[ghostCount]={
    float3(1,.72,.42),float3(.55,1,.70),float3(1,.55,.35),float3(.45,.75,1),
    float3(.70,.60,1),float3(.50,1,.85),float3(1,.80,.55),float3(.65,.80,1)};

float4 ps_main(FlareOut i) : SV_Target
{
    float2 shape=float2(aspect,1),p=(i.uv-.5)*shape,s=(sun-.5)*shape;
    float2 d=p-s;float r=length(d),angle=atan2(d.y,d.x);
    // The aperture's six rays, and finer ones between them of uneven length.
    float six=pow(abs(cos(3*angle+.35)),90)*exp(-r*7);
    float fine=pow(saturate(.5+.5*sin(angle*13+1.7)*sin(angle*31+.4)),6)*exp(-r*13);
    float3 light=rays*(.30*six+.22*fine+.10*exp(-r*11));
    // The ghosts, their colours' edges a little apart. Together in the middle of the view they would only whiten it.
    float3 reflected=0;
    [unroll] for(uint g=0;g<ghostCount;++g) {
        float4 ghost=ghostShapes[g];
        float q=length(p-s*ghost.x);
        float3 edge=q/(ghost.y*float3(1,.965,.93));
        float3 within=1-smoothstep(.86,1,edge);
        reflected+=ghostTints[g]*ghost.z*within*lerp(1,.12+.88*pow(saturate(edge),5),ghost.w);
    }
    light+=1.7*ghosts*reflected*lerp(.3,1,smoothstep(0,.3,length(s)));
    // As bright on the display whatever the exposure.
    return float4(light*color*i.visible/max(exposure[0],1e-3),1);
}
