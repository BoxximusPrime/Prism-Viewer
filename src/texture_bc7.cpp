#include "texture_bc7.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace prism::texture {
namespace {
constexpr std::array<int,16> weights{0,4,9,13,17,21,26,30,34,38,43,47,51,55,60,64};
// Nearest index for an interpolation position 0..64.
constexpr auto nearest=[] {
    std::array<std::uint8_t,65> table{};
    for(int t=0;t<=64;++t) {
        int best=0;
        // std::abs is not constexpr in MSVC's library.
        const auto distance=[](int a,int b){return a>b ? a-b : b-a;};
        for(int i=1;i<16;++i) if(distance(weights[i],t)<distance(weights[best],t)) best=i;
        table[std::size_t(t)]=std::uint8_t(best);
    }
    return table;
}();

using Pixels=std::array<std::array<int,4>,16>;
struct Candidate {
    std::array<int,4> q0{},q1{}; // 7-bit endpoint values
    int p0=0,p1=0;
    std::array<std::uint8_t,16> index{};
    std::uint64_t error=UINT64_MAX;
};

// Seven bits plus a p-bit shared by the four channels. Opaque blocks need an
// alpha endpoint of exactly 255, which fixes the p-bit to one.
void quantize(const std::array<float,4>& value,bool opaque,std::array<int,4>& q,int& p) {
    float best=INFINITY;
    for(int bit=opaque ? 1 : 0;bit<2;++bit) {
        std::array<int,4> candidate{};float error=0;
        for(unsigned c=0;c<4;++c) {
            const float v=opaque && c==3 ? 255.f : std::clamp(value[c],0.f,255.f);
            candidate[c]=std::clamp(int((v-float(bit))*.5f+.5f),0,127);
            const float d=float(candidate[c]*2+bit)-v;error+=d*d;
        }
        if(error<best) {best=error;q=candidate;p=bit;}
    }
}

// Picks each pixel's index for the quantized endpoints and returns the squared error.
void assign(const Pixels& pixels,Candidate& out) {
    std::array<int,4> e0{},e1{},direction{};
    for(unsigned c=0;c<4;++c) {e0[c]=out.q0[c]*2+out.p0;e1[c]=out.q1[c]*2+out.p1;direction[c]=e1[c]-e0[c];}
    std::array<std::array<int,4>,16> palette{};
    for(unsigned i=0;i<16;++i) for(unsigned c=0;c<4;++c) palette[i][c]=((64-weights[i])*e0[c]+weights[i]*e1[c]+32)>>6;
    const int length=direction[0]*direction[0]+direction[1]*direction[1]+direction[2]*direction[2]+direction[3]*direction[3];
    const float scale=length ? 64.f/float(length) : 0.f;
    std::uint64_t total=0;
    for(unsigned i=0;i<16;++i) {
        const auto& p=pixels[i];
        int guess=0;
        if(length) {
            const int dot=(p[0]-e0[0])*direction[0]+(p[1]-e0[1])*direction[1]+(p[2]-e0[2])*direction[2]+(p[3]-e0[3])*direction[3];
            guess=nearest[std::size_t(std::clamp(int(float(dot)*scale+.5f),0,64))];
        }
        // Rounding to 8-bit palette entries can move the nearest entry by one.
        int best=guess;int best_error=INT32_MAX;
        for(int k=std::max(0,guess-1);k<=std::min(15,guess+1);++k) {
            int error=0;for(unsigned c=0;c<4;++c) {const int d=palette[std::size_t(k)][c]-p[c];error+=d*d;}
            if(error<best_error) {best_error=error;best=k;}
        }
        out.index[i]=std::uint8_t(best);total+=std::uint64_t(best_error);
    }
    out.error=total;
}

Candidate fit(const Pixels& pixels,bool opaque,const std::array<float,4>& e0,const std::array<float,4>& e1) {
    Candidate out;quantize(e0,opaque,out.q0,out.p0);quantize(e1,opaque,out.q1,out.p1);assign(pixels,out);return out;
}

// Endpoints minimizing the error for fixed indices (per-channel least squares).
bool refine(const Pixels& pixels,const Candidate& from,std::array<float,4>& e0,std::array<float,4>& e1) {
    float a=0,b=0,c=0;std::array<float,4> d0{},d1{};
    for(unsigned i=0;i<16;++i) {
        const float w=float(weights[from.index[i]])/64.f,v=1.f-w;
        a+=v*v;b+=v*w;c+=w*w;
        for(unsigned k=0;k<4;++k) {d0[k]+=v*float(pixels[i][k]);d1[k]+=w*float(pixels[i][k]);}
    }
    const float det=a*c-b*b;
    if(std::abs(det)<1e-6f) return false;
    for(unsigned k=0;k<4;++k) {e0[k]=(c*d0[k]-b*d1[k])/det;e1[k]=(a*d1[k]-b*d0[k])/det;}
    return true;
}

Candidate encode_block(const Pixels& pixels) {
    bool opaque=true;std::array<float,4> mean{};
    for(const auto& p:pixels) {opaque&=p[3]==255;for(unsigned c=0;c<4;++c) mean[c]+=float(p[c]);}
    for(auto& m:mean) m/=16.f;
    const unsigned channels=opaque ? 3 : 4;
    std::array<std::array<float,4>,4> covariance{};
    for(const auto& p:pixels) {
        std::array<float,4> d{};for(unsigned c=0;c<channels;++c) d[c]=float(p[c])-mean[c];
        for(unsigned r=0;r<channels;++r) for(unsigned c=r;c<channels;++c) covariance[r][c]+=d[r]*d[c];
    }
    for(unsigned r=0;r<channels;++r) for(unsigned c=0;c<r;++c) covariance[r][c]=covariance[c][r];
    // Principal axis by power iteration, seeded with the largest-variance channel.
    std::array<float,4> axis{};unsigned seed=0;
    for(unsigned c=1;c<channels;++c) if(covariance[c][c]>covariance[seed][seed]) seed=c;
    axis[seed]=1;
    for(unsigned iteration=0;iteration<6;++iteration) {
        std::array<float,4> next{};
        for(unsigned r=0;r<channels;++r) for(unsigned c=0;c<channels;++c) next[r]+=covariance[r][c]*axis[c];
        float length=0;for(const auto v:next) length+=v*v;
        if(length<1e-12f) break;
        length=std::sqrt(length);for(unsigned c=0;c<4;++c) axis[c]=next[c]/length;
    }
    float low=INFINITY,high=-INFINITY;
    for(const auto& p:pixels) {
        float t=0;for(unsigned c=0;c<channels;++c) t+=(float(p[c])-mean[c])*axis[c];
        low=std::min(low,t);high=std::max(high,t);
    }
    std::array<float,4> e0{},e1{};
    if(high-low<1.f) {
        // Flat block: straddle the mean so an interpolated entry can land on it
        // despite the shared p-bit.
        for(unsigned c=0;c<4;++c) {const float spread=opaque && c==3 ? 0.f : 1.f;e0[c]=mean[c]-spread;e1[c]=mean[c]+spread;}
    } else {
        for(unsigned c=0;c<4;++c) {e0[c]=mean[c]+axis[c]*low;e1[c]=mean[c]+axis[c]*high;}
    }
    auto best=fit(pixels,opaque,e0,e1);
    for(unsigned iteration=0;iteration<1 && best.error;++iteration) {
        if(!refine(pixels,best,e0,e1)) break;
        auto next=fit(pixels,opaque,e0,e1);
        if(next.error>=best.error) break;
        best=next;
    }
    return best;
}

// Mode 5: colour and alpha each on a line of their own, with 2-bit indices; colour endpoints of 7 bits, alpha of 8.
// Mode 6 puts all four channels on one line, so a block where clear texels meet solid ones of several colours
// cannot keep both its alpha and its colours: the fit gave the clear texels some alpha, a faint 4x4 box around
// cut-out text and leaves. Here the alpha endpoints are the block's least and greatest alpha, kept exactly.
constexpr std::array<int,4> weights2{0,21,43,64};
struct Separate {
    std::array<int,3> q0{},q1{}; // 7-bit
    int a0=0,a1=0;
    std::array<std::uint8_t,16> color{},alpha{};
};
int expand7(int q) {return q<<1|q>>6;}
int quantize7(float v) {
    const int guess=std::clamp(int(v*127.f/255.f+.5f),0,127);int best=guess;float error=INFINITY;
    for(int q=std::max(0,guess-1);q<=std::min(127,guess+1);++q) {const float d=float(expand7(q))-v;if(d*d<error) {error=d*d;best=q;}}
    return best;
}
// Colour counts as far as it shows: a clear texel's hidden colour pulls the line little.
float coverage(const std::array<int,4>& p) {return float(p[3])+4.f;}
float assign_color(const Pixels& pixels,Separate& out) {
    std::array<std::array<int,3>,4> palette{};
    for(unsigned k=0;k<4;++k) for(unsigned c=0;c<3;++c) palette[k][c]=((64-weights2[k])*expand7(out.q0[c])+weights2[k]*expand7(out.q1[c])+32)>>6;
    float total=0;
    for(unsigned i=0;i<16;++i) {
        int best=0,best_error=INT32_MAX;
        for(int k=0;k<4;++k) {int error=0;for(unsigned c=0;c<3;++c) {const int d=palette[std::size_t(k)][c]-pixels[i][c];error+=d*d;} if(error<best_error) {best_error=error;best=k;}}
        out.color[i]=std::uint8_t(best);total+=coverage(pixels[i])*float(best_error);
    }
    return total;
}
Separate encode_separate(const Pixels& pixels) {
    Separate out;
    int low=255,high=0;for(const auto& p:pixels) {low=std::min(low,p[3]);high=std::max(high,p[3]);}
    out.a0=low;out.a1=high;
    for(unsigned i=0;i<16;++i) {
        int best=0,best_error=INT32_MAX;
        for(int k=0;k<4;++k) {const int d=((64-weights2[k])*low+weights2[k]*high+32)/64-pixels[i][3];if(d*d<best_error) {best_error=d*d;best=k;}}
        out.alpha[i]=std::uint8_t(best);
    }
    float weight=0;std::array<float,3> mean{};
    for(const auto& p:pixels) {const float w=coverage(p);weight+=w;for(unsigned c=0;c<3;++c) mean[c]+=w*float(p[c]);}
    for(auto& m:mean) m/=weight;
    std::array<std::array<float,3>,3> covariance{};
    for(const auto& p:pixels) {
        const float w=coverage(p);std::array<float,3> d{};for(unsigned c=0;c<3;++c) d[c]=float(p[c])-mean[c];
        for(unsigned r=0;r<3;++r) for(unsigned c=0;c<3;++c) covariance[r][c]+=w*d[r]*d[c];
    }
    std::array<float,3> axis{};unsigned seed=0;
    for(unsigned c=1;c<3;++c) if(covariance[c][c]>covariance[seed][seed]) seed=c;
    axis[seed]=1;
    for(unsigned iteration=0;iteration<6;++iteration) {
        std::array<float,3> next{};
        for(unsigned r=0;r<3;++r) for(unsigned c=0;c<3;++c) next[r]+=covariance[r][c]*axis[c];
        float length=0;for(const auto v:next) length+=v*v;
        if(length<1e-12f) break;
        length=std::sqrt(length);for(unsigned c=0;c<3;++c) axis[c]=next[c]/length;
    }
    // The line's ends from the texels that show, when any do.
    float from=INFINITY,to=-INFINITY;
    for(int pass=high>0 ? 0 : 1;pass<2 && from>to;++pass) for(const auto& p:pixels) if(pass || p[3]>0) {
        float t=0;for(unsigned c=0;c<3;++c) t+=(float(p[c])-mean[c])*axis[c];
        from=std::min(from,t);to=std::max(to,t);
    }
    std::array<float,3> e0{},e1{};
    for(unsigned c=0;c<3;++c) {e0[c]=mean[c]+axis[c]*from;e1[c]=mean[c]+axis[c]*to;out.q0[c]=quantize7(e0[c]);out.q1[c]=quantize7(e1[c]);}
    float error=assign_color(pixels,out);
    // Endpoints minimizing the weighted error for those indices.
    float a=0,b=0,c=0;std::array<float,3> d0{},d1{};
    for(unsigned i=0;i<16;++i) {
        const float w=float(weights2[out.color[i]])/64.f,v=1.f-w,k=coverage(pixels[i]);
        a+=k*v*v;b+=k*v*w;c+=k*w*w;
        for(unsigned n=0;n<3;++n) {d0[n]+=k*v*float(pixels[i][n]);d1[n]+=k*w*float(pixels[i][n]);}
    }
    if(const float det=a*c-b*b;error>0 && std::abs(det)>1e-6f*std::max(1.f,a*c)) {
        auto next=out;
        for(unsigned n=0;n<3;++n) {next.q0[n]=quantize7((c*d0[n]-b*d1[n])/det);next.q1[n]=quantize7((a*d1[n]-b*d0[n])/det);}
        if(assign_color(pixels,next)<error) out=next;
    }
    return out;
}
Pixels decoded(const Candidate& block) {
    Pixels out{};
    for(unsigned i=0;i<16;++i) for(unsigned c=0;c<4;++c)
        out[i][c]=((64-weights[block.index[i]])*(block.q0[c]*2+block.p0)+weights[block.index[i]]*(block.q1[c]*2+block.p1)+32)>>6;
    return out;
}
Pixels decoded(const Separate& block) {
    Pixels out{};
    for(unsigned i=0;i<16;++i) {
        for(unsigned c=0;c<3;++c) out[i][c]=((64-weights2[block.color[i]])*expand7(block.q0[c])+weights2[block.color[i]]*expand7(block.q1[c])+32)>>6;
        out[i][3]=((64-weights2[block.alpha[i]])*block.a0+weights2[block.alpha[i]]*block.a1+32)>>6;
    }
    return out;
}
// The error as seen blended over a background: colour as far as it shows, and alpha by the background it
// lets through or covers; four times that where the texel is clear or solid, as a faint box or a hole shows most.
double seen_error(const Pixels& source,const Pixels& result) {
    double total=0;
    for(unsigned i=0;i<16;++i) {
        const double a=source[i][3]/255.,w=a*a+1./64;
        for(unsigned c=0;c<3;++c) {const double d=result[i][c]-source[i][c];total+=w*d*d;}
        const double d=result[i][3]-source[i][3];total+=(source[i][3]==0 || source[i][3]==255 ? 4 : 1)*d*d;
    }
    return total;
}

struct Bits {
    std::array<std::uint64_t,2> word{};unsigned at=0;
    void put(unsigned value,unsigned count) {
        const std::uint64_t bits=value&((1u<<count)-1u);
        word[at>>6]|=bits<<(at&63);
        if((at&63)+count>64) word[1]|=bits>>(64-(at&63));
        at+=count;
    }
};
struct Reader {
    const std::uint8_t* block;unsigned at=0;
    unsigned get(unsigned count) {
        unsigned value=0;
        for(unsigned i=0;i<count;++i,++at) value|=unsigned((block[at>>3]>>(at&7))&1u)<<i;
        return value;
    }
};

void pack(Candidate block,std::uint8_t* out) {
    // The first index's top bit is implicit zero: swap the endpoints when needed.
    if(block.index[0]>=8) {
        std::swap(block.q0,block.q1);std::swap(block.p0,block.p1);
        for(auto& i:block.index) i=std::uint8_t(15-i);
    }
    Bits bits;
    bits.put(1u<<6,7);
    for(unsigned c=0;c<4;++c) {bits.put(unsigned(block.q0[c]),7);bits.put(unsigned(block.q1[c]),7);}
    bits.put(unsigned(block.p0),1);bits.put(unsigned(block.p1),1);
    for(unsigned i=0;i<16;++i) bits.put(block.index[i],i ? 4 : 3);
    for(unsigned i=0;i<16;++i) out[i]=std::uint8_t(bits.word[i>>3]>>((i&7)*8));
}
void pack(Separate block,std::uint8_t* out) {
    // Each set's first index has an implicit zero top bit.
    if(block.color[0]>=2) {std::swap(block.q0,block.q1);for(auto& i:block.color) i=std::uint8_t(3-i);}
    if(block.alpha[0]>=2) {std::swap(block.a0,block.a1);for(auto& i:block.alpha) i=std::uint8_t(3-i);}
    Bits bits;
    bits.put(1u<<5,6);bits.put(0,2); // no rotation
    for(unsigned c=0;c<3;++c) {bits.put(unsigned(block.q0[c]),7);bits.put(unsigned(block.q1[c]),7);}
    bits.put(unsigned(block.a0),8);bits.put(unsigned(block.a1),8);
    for(unsigned i=0;i<16;++i) bits.put(block.color[i],i ? 2 : 1);
    for(unsigned i=0;i<16;++i) bits.put(block.alpha[i],i ? 2 : 1);
    for(unsigned i=0;i<16;++i) out[i]=std::uint8_t(bits.word[i>>3]>>((i&7)*8));
}
}

bool encode_bc7(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height,
                std::vector<std::uint8_t>& out,std::stop_token stop) {
    out.assign(bc7_level_bytes(width,height),0);
    if(!width || !height || rgba.size()!=std::size_t(width)*height*4) return false;
    const auto blocks_wide=(width+3)/4,blocks_high=(height+3)/4;
    for(std::uint32_t by=0;by<blocks_high;++by) {
        if(stop.stop_requested()) return false;
        for(std::uint32_t bx=0;bx<blocks_wide;++bx) {
            Pixels pixels{};
            for(unsigned y=0;y<4;++y) for(unsigned x=0;x<4;++x) {
                const auto sx=std::min(width-1,bx*4+x),sy=std::min(height-1,by*4+y);
                const auto* p=&rgba[(std::size_t(sy)*width+sx)*4];
                for(unsigned c=0;c<4;++c) pixels[y*4+x][c]=p[c];
            }
            auto* at=&out[(std::size_t(by)*blocks_wide+bx)*bc7_block_bytes];
            const auto block=encode_block(pixels);
            if(std::all_of(pixels.begin(),pixels.end(),[](const auto& p){return p[3]==255;})) {pack(block,at);continue;}
            // Not solid: whichever mode shows less error.
            const auto separate=encode_separate(pixels);
            if(seen_error(pixels,decoded(separate))<seen_error(pixels,decoded(block))) pack(separate,at); else pack(block,at);
        }
    }
    return true;
}

void decode_bc7_block(const std::uint8_t* block,std::uint8_t rgba[64]) {
    std::fill(rgba,rgba+64,std::uint8_t(0));
    Reader bits{block};
    unsigned mode=0;while(mode<8 && !bits.get(1)) ++mode;
    if(mode==5) {
        const auto rotation=bits.get(2);
        std::array<int,4> e0{},e1{};
        for(unsigned c=0;c<3;++c) {e0[c]=expand7(int(bits.get(7)));e1[c]=expand7(int(bits.get(7)));}
        e0[3]=int(bits.get(8));e1[3]=int(bits.get(8));
        std::array<unsigned,16> color{},alpha{};
        for(unsigned i=0;i<16;++i) color[i]=bits.get(i ? 2 : 1);
        for(unsigned i=0;i<16;++i) alpha[i]=bits.get(i ? 2 : 1);
        for(unsigned i=0;i<16;++i) {
            auto* p=rgba+i*4;
            for(unsigned c=0;c<4;++c) {const auto w=weights2[c<3 ? color[i] : alpha[i]];p[c]=std::uint8_t(((64-w)*e0[c]+w*e1[c]+32)>>6);}
            if(rotation) std::swap(p[3],p[rotation-1]);
        }
        return;
    }
    if(mode!=6) return;
    std::array<int,4> e0{},e1{};
    for(unsigned c=0;c<4;++c) {e0[c]=int(bits.get(7));e1[c]=int(bits.get(7));}
    const int p0=int(bits.get(1)),p1=int(bits.get(1));
    for(unsigned c=0;c<4;++c) {e0[c]=e0[c]*2+p0;e1[c]=e1[c]*2+p1;}
    for(unsigned i=0;i<16;++i) {
        const auto w=weights[bits.get(i ? 4 : 3)];
        for(unsigned c=0;c<4;++c) rgba[i*4+c]=std::uint8_t(((64-w)*e0[c]+w*e1[c]+32)>>6);
    }
}
}
