// SL default lookup sizes and equations; see doc/lighting-reference.md.
// BRDF integration follows Sascha Willems (MIT); third_party/licenses/Sascha-Willems-BRDF.txt.
RWTexture2D<float2> brdf : register(u0);
RWTexture2D<float> legacy : register(u1);
[numthreads(8,8,1)]
void main(uint3 pixel : SV_DispatchThreadID) {
    if(pixel.y<256) {
        float cosine=pixel.x/1023.0,gloss=pixel.y/255.0;
        float exponent=368*gloss*gloss;
        legacy[pixel.xy]=(exponent==0 ? 1 : pow(cosine,exponent))*(exponent+2)*(exponent+4)/
            (25.13274123*(exp2(-.5*exponent)+exponent));
    }
    if(pixel.x>=512)return;
    float nv=(pixel.x+.5)/512,roughness=(pixel.y+.5)/512;
    float alpha=roughness*roughness,alpha2=alpha*alpha,k=alpha*.5;
    float vx=sqrt(1-nv*nv),gv=nv/(nv*(1-k)+k);
    float rotation=frac(sin(fmod(78.233,3.14))*43758.5453)*.1;
    float2 sum=0;
    for(uint i=0;i<1024;++i) {
        float u=i/1024.0,v=reversebits(i)*2.3283064365386963e-10;
        float nh=sqrt((1-v)/(1+(alpha2-1)*v));
        float hx=sin(6.283185307*u+rotation)*sqrt(max(0,1-nh*nh));
        float vh=vx*hx+nv*nh,nl=2*vh*nh-nv;
        if(nl>0) {
            float visibility=gv*(nl/(nl*(1-k)+k))*max(vh,0)/(nh*nv);
            float f=pow(1-max(vh,0),5);
            sum+=float2(1-f,f)*visibility;
        }
    }
    brdf[pixel.xy]=sum/1024;
}
