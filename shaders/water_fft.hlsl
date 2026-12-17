// Four independent 256-square directional spectra, two to a complex pair: RG holds the broad waves plus i
// times the ripples, BA the chop plus i times the capillary waves. Every field is real, so after the inverse
// transform each is the real or the imaginary half of its pair, and the four cost what two did.
Texture2D<float4> source : register(t0);
RWTexture2D<float4> destination : register(u0);
cbuffer Parameters : register(b0) {uint stage,axis;float time;uint dimension;};
static const float PI=3.14159265359;
uint hash(uint x) {x^=x>>16;x*=0x7feb352d;x^=x>>15;x*=0x846ca68b;return x^(x>>16);}
float2 gaussian(uint2 p,uint salt) {
    uint h=hash(p.x+256*p.y+salt);
    float u=(float(h&0xffffff)+.5)/16777216;
    float v=(float(hash(h)&0xffffff)+.5)/16777216;
    return sqrt(-2*log(u))*float2(cos(2*PI*v),sin(2*PI*v));
}
// Per band (broad waves, chop, ripples, capillary waves): the tile's side and the peak wavelength in metres at
// wave size 1, the spread of directions and of wavelengths, and the amplitude, which sets the slopes' root mean
// square per axis to about .071, .045, .04 and .03 (water.hlsl waveVariance). Together they reach from 1.5 cm to
// 16 m without a gap; the short ones spread out of the wind's direction, the shortest almost every way.
static const float bandTile[4]={64,12,2.5,.6},bandPeak[4]={5,.8,.17,.04},bandSpread[4]={.55,.55,.9,1.4};
static const float bandWidth[4]={.55,.55,.6,.6},bandAmplitude[4]={90,308.7,1070.9,2882.4};
float2 initial(uint2 p,uint band) {
    if(all(p==0)||any(p==128))return 0;
    int2 f=int2(p);f-=int2(p>=128)*256;
    // Wave numbers over twice the tile: half-size sampling domains preserve slopes while halving implied wave height.
    float2 k=PI*f/bandTile[band];float km=length(k);
    float angle=atan2(k.y,k.x),spread=bandSpread[band];
    float directional=exp(-.5*pow(angle/spread,2))+ .35*exp(-.5*pow((angle-1.2)/spread,2));
    float envelope=exp(-.5*pow(log(km*bandPeak[band]/PI)/bandWidth[band],2));
    return gaussian(p,band*31847+971)*sqrt(envelope*directional)/(km*km)*bandAmplitude[band];
}
float2 evolve(uint2 p,uint band) {
    int2 f=int2(p)-int2(p>=128)*256;
    // Gravity, and the surface tension that hurries waves of a few centimetres.
    float k=length(2*PI*f/bandTile[band]),omega=sqrt(9.81*k+7.28e-5*k*k*k);
    omega=floor(omega*1200/(2*PI))*2*PI/1200;
    float2 a=initial(p,band),b=initial((256-p)&255,band);b.y=-b.y;
    float s,c;sincos(omega*time,s,c);
    return float2(a.x*c-a.y*s,a.x*s+a.y*c)+float2(b.x*c+b.y*s,-b.x*s+b.y*c);
}
float2 plus_i(float2 a,float2 b) {return float2(a.x-b.y,a.y+b.x);} // a + i b
[numthreads(8,8,1)]void spectrum(uint2 p:SV_DispatchThreadID) {destination[p]=float4(plus_i(evolve(p,0),evolve(p,2)),plus_i(evolve(p,1),evolve(p,3)));}
[numthreads(8,8,1)]void transform(uint2 p:SV_DispatchThreadID) {
    uint index=axis==0 ? p.x:p.y,span=1u<<stage,halfspan=span/2;
    uint j=index%halfspan,a=(index/span)*span+j,b=a+halfspan;
    if(stage==1){a=reversebits(a)>>24;b=reversebits(b)>>24;}
    float4 x=source.Load(int3(axis==0 ? uint2(a,p.y):uint2(p.x,a),0));
    float4 y=source.Load(int3(axis==0 ? uint2(b,p.y):uint2(p.x,b),0));
    float s,c;sincos(2*PI*j/span,s,c);
    float4 rotated=float4(y.x*c-y.y*s,y.x*s+y.y*c,y.z*c-y.w*s,y.z*s+y.w*c);
    destination[p]=(x+(index%span<halfspan ? rotated:-rotated))*.5;
}
// Each band's slopes, as height differences across two texels taken to the broad waves' tile. Stage 1 writes
// the ripples and the capillary waves (WaterRenderer ripples_); any other, the broad waves and the chop.
[numthreads(8,8,1)]void resolve(uint2 p:SV_DispatchThreadID) {
    float4 dx=source.Load(int3((p+uint2(1,0))&255,0))-source.Load(int3((p-uint2(1,0))&255,0));
    float4 dy=source.Load(int3((p+uint2(0,1))&255,0))-source.Load(int3((p-uint2(0,1))&255,0));
    destination[p]=stage==1 ? float4(dx.y*(64/2.5),dy.y*(64/2.5),dx.w*(64/.6),dy.w*(64/.6)) : float4(dx.x,dy.x,dx.z*(64/12.),dy.z*(64/12.));
}
[numthreads(8,8,1)]void downsample(uint2 p:SV_DispatchThreadID) {
    if(any(p>=dimension))return;
    uint2 q=p*2;
    destination[p]=(source.Load(int3(q,0))+source.Load(int3(q+uint2(1,0),0))+
                    source.Load(int3(q+uint2(0,1),0))+source.Load(int3(q+1,0)))*.25;
}
// Caustics (WaterRenderer::prepare): the net of light the waves throw on what lies under them, over a
// tile of WaterRenderer::caustic_tile metres. Worked out from the chop, the light gathered into specks far
// smaller than the waves; this draws the net instead, as the edges of two layers of cells (13 and 17 to the
// tile) scattered at random, drifting, and bent by a slow sway so that their edges curve. The layers flow
// across the floor with the waves, at about the speed of the ripples overhead and in directions a little
// apart, so that their crossings run along the lines and cells open and close as the net goes by. Where the
// layers' edges cross the light is brightest; along an edge it varies. `time` is the caustics' own clock
// (WaterRenderer::prepare), which wraps at 1200 s: every motion turns a whole number of times in that. Mean light about 1.
static const float causticTurn=2*PI/1200;
float cell_edges(float2 at,uint cells,float turn,uint salt)
{
    float2 base=floor(at);float nearest=8,second=8;
    [unroll]for(int y=-1;y<=1;++y)[unroll]for(int x=-1;x<=1;++x) {
        float2 cell=base+float2(x,y);
        uint2 wrapped=uint2(int2(cell)+int(cells)*4)%cells;
        uint h=hash(wrapped.x+cells*wrapped.y+salt),g=hash(h);
        float2 spot=float2(h&0xffff,g&0xffff)/65536.*.9+.05;
        float phase=float(h>>16)/65536.*2*PI;
        float2 centre=cell+spot+.15*float2(cos(phase+turn),sin(phase+turn*1.3));
        float d=length(centre-at);
        if(d<nearest) {second=nearest;nearest=d;} else second=min(second,d);
    }
    return exp(-(second-nearest)/.07);
}
// A slow sway, in tiles: sines whose wave numbers are whole numbers to the tile, so that it tiles.
float2 caustic_sway(float2 at,float t)
{
    float2 a=2*PI*at;
    return .02*float2(sin(3*a.x+2*a.y+t*180*causticTurn)+.6*sin(-2*a.x+5*a.y+t*280*causticTurn),
                      sin(2*a.x-3*a.y+t*230*causticTurn)+.6*sin(5*a.x+a.y-t*330*causticTurn));
}
[numthreads(8,8,1)]void caustics(uint2 p:SV_DispatchThreadID) {
    uint size,unusedHeight;destination.GetDimensions(size,unusedHeight);
    if(any(p>=size))return;
    float2 at=(float2(p)+.5)/size;at+=caustic_sway(at,time);
    // Whole tiles in the clock's 1200 s: about 0.55 and 0.45 m/s over the 16 m tile, some 25 degrees apart.
    float2 flowA=frac(time*float2(40,6)/1200),flowB=frac(time*float2(28,20)/1200);
    float a=cell_edges(frac(at-flowA)*13,13,time*causticTurn*150,101),b=cell_edges(frac(at-flowB)*17,17,-time*causticTurn*118,977);
    float2 c=2*PI*at;
    float along=.7+.3*sin(4*c.x-3*c.y+time*120*causticTurn);
    float light=.35+(1.1*a+.8*b+2.6*a*b)*along;
    destination[p]=float4(light,light,light,1);
}
