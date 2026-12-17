// Wakes: the waves that avatars and moving objects raise where they cross the water's surface
// (WaterRenderer::prepare). A square of the surface around the eye is kept as a height field. Each step every
// texel is pulled toward its neighbours' height (the wave equation: a disturbance spreads as rings, at one
// speed), loses a little of its motion, and is pushed where something stands in the surface. What stands
// there is an ellipse (WaterWake). The water rises where an outline has just arrived and sinks where it has
// just left: a thing that moves pushes a bow wave ahead and leaves a trough behind, a thing that enters or
// leaves the water raises a ring, and a thing at rest does nothing. Where outlines overlap (a boat's prims,
// the avatar aboard) the heaviest counts, not their sum.
// The state is height (m), its rate of change (m/s) and foam. `surface` is what the water's surface reads
// (water.hlsl wake): the slopes along x and z, the foam and the height, with mips for water far from the eye.
struct Outline {float4 place,size;}; // place: x, z, the long axis' cosine and sine; size: half length, half width, weight
cbuffer WakeStep : register(b0) {
    int2 shift;       // texels the square has moved since the last step
    uint count,fresh; // outlines; fresh: nothing of the last step is kept
    float4 window;    // x and z of the square's corner, metres a texel, texels a side
    float4 motion;    // seconds, the waves' speed squared, the shares of the motion and of the height kept
    float4 churn;     // height a unit of weight raises, foam it leaves, share of the foam kept, the outline's soft edge (m)
    Outline now[64],before[64];
};
Texture2D<float4> previous : register(t0);
RWTexture2D<float4> next : register(u0);
RWTexture2D<float4> surface : register(u1);
float covered(Outline o,float2 p) {
    if(o.size.x<=0)return 0;
    float2 d=p-o.place.xy,along=float2(dot(d,o.place.zw),dot(d,float2(-o.place.w,o.place.z)));
    // Metres past the outline, as its narrow side measures them.
    float past=(length(along/o.size.xy)-1)*o.size.y;
    return o.size.z*saturate(.5-past/churn.w);
}
float4 held(int2 q) {
    if(fresh || any(q<0) || any(q>=int(window.w)))return 0;
    return previous.Load(int3(q,0));
}
[numthreads(8,8,1)]void wake(uint2 id:SV_DispatchThreadID) {
    int2 p=int2(id),q=p+shift;int size=int(window.w);
    if(any(p>=size))return;
    float4 c=held(q),l=held(q+int2(-1,0)),r=held(q+int2(1,0)),d=held(q+int2(0,-1)),u=held(q+int2(0,1));
    float corners=held(q+int2(-1,-1)).x+held(q+int2(1,-1)).x+held(q+int2(-1,1)).x+held(q+int2(1,1)).x;
    // The nine-point Laplacian: rings stay round where the five-point one squares them off.
    float pull=(4*(l.x+r.x+d.x+u.x)+corners-20*c.x)/(6*window.z*window.z);
    float rate=(c.y+motion.x*motion.y*pull)*motion.z,height=(c.x+motion.x*rate)*motion.w;
    float2 at=window.xy+(float2(p)+.5)*window.z;
    float here=0,was=0;
    for(uint i=0;i<count;++i) {here=max(here,covered(now[i],at));was=max(was,covered(before[i],at));}
    float pushed=here-was;
    height+=churn.x*pushed;
    // Foam is left wherever the surface was broken; it spreads a little and fades.
    float foam=lerp(c.z,(l.z+r.z+d.z+u.z)*.25,min(.4,motion.x*6))*churn.z+churn.y*abs(pushed);
    // The square's rim soaks the waves up; they would come back from it otherwise.
    int rim=min(min(p.x,p.y),min(size-1-p.x,size-1-p.y));float keep=saturate(rim/24.);
    next[p]=float4(height*keep,rate*keep,min(foam,4)*keep,0);
    // The slopes are the last step's: the neighbours' new heights are not known here.
    surface[p]=float4((r.x-l.x)/(2*window.z),(u.x-d.x)/(2*window.z),c.z,c.x);
}
