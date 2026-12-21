#include "texture_bc1.h"
#include <algorithm>
#include <array>
#include <cmath>

namespace prism::texture {
namespace {
using Pixels=std::array<std::array<int,3>,16>;
int expand5(int q) {return q<<3|q>>2;}
int expand6(int q) {return q<<2|q>>4;}
int expand(int q,unsigned c) {return c==1 ? expand6(q) : expand5(q);}
int quantize(float v,unsigned c) {
    const int top=c==1 ? 63 : 31;const int guess=std::clamp(int(v*float(top)/255.f+.5f),0,top);int best=guess;float error=INFINITY;
    for(int q=std::max(0,guess-1);q<=std::min(top,guess+1);++q) {const float d=float(expand(q,c))-v;if(d*d<error) {error=d*d;best=q;}}
    return best;
}
// Index n's weight of the first endpoint, in thirds: 0 = first, 1 = second, 2 and 3 between.
constexpr std::array<int,4> thirds{3,0,2,1};
struct Block {
    std::array<int,3> q0{},q1{}; // 5:6:5
    std::array<std::uint8_t,16> index{};
    int error=INT32_MAX;
};
std::uint16_t packed(const std::array<int,3>& q) {return std::uint16_t(q[0]<<11 | q[1]<<5 | q[2]);}
void assign(const Pixels& pixels,Block& out) {
    std::array<std::array<int,3>,4> palette{};
    for(unsigned k=0;k<4;++k) for(unsigned c=0;c<3;++c) palette[k][c]=(thirds[k]*expand(out.q0[c],c)+(3-thirds[k])*expand(out.q1[c],c)+1)/3;
    out.error=0;
    for(unsigned i=0;i<16;++i) {
        int best=0,best_error=INT32_MAX;
        for(int k=0;k<4;++k) {int error=0;for(unsigned c=0;c<3;++c) {const int d=palette[std::size_t(k)][c]-pixels[i][c];error+=d*d;} if(error<best_error) {best_error=error;best=k;}}
        out.index[i]=std::uint8_t(best);out.error+=best_error;
    }
}
Block fit(const Pixels& pixels,const std::array<float,3>& e0,const std::array<float,3>& e1) {
    Block out;for(unsigned c=0;c<3;++c) {out.q0[c]=quantize(e0[c],c);out.q1[c]=quantize(e1[c],c);}
    assign(pixels,out);return out;
}
// The pair of 5- or 6-bit values whose two-thirds point lies nearest each 8-bit value: a flat block keeps its
// colour better than 565 alone gives it.
struct Pair {std::uint8_t high=0,low=0;};
std::array<Pair,256> single(unsigned c) {
    std::array<Pair,256> table{};const int top=c==1 ? 63 : 31;
    for(int v=0;v<256;++v) {
        int best=INT32_MAX;
        for(int a=0;a<=top;++a) for(int b=0;b<=top;++b) {
            const int d=(2*expand(a,c)+expand(b,c)+1)/3-v;
            if(d*d<best) {best=d*d;table[std::size_t(v)]={std::uint8_t(a),std::uint8_t(b)};}
        }
    }
    return table;
}
Block encode_block(const Pixels& pixels) {
    if(std::all_of(pixels.begin(),pixels.end(),[&](const auto& p){return p==pixels[0];})) {
        static const std::array<std::array<Pair,256>,3> tables{single(0),single(1),single(2)};
        Block out;
        for(unsigned c=0;c<3;++c) {const auto pair=tables[c][std::size_t(pixels[0][c])];out.q0[c]=pair.high;out.q1[c]=pair.low;}
        assign(pixels,out);return out;
    }
    std::array<float,3> mean{};
    for(const auto& p:pixels) for(unsigned c=0;c<3;++c) mean[c]+=float(p[c]);
    for(auto& m:mean) m/=16.f;
    std::array<std::array<float,3>,3> covariance{};
    for(const auto& p:pixels) {
        std::array<float,3> d{};for(unsigned c=0;c<3;++c) d[c]=float(p[c])-mean[c];
        for(unsigned r=0;r<3;++r) for(unsigned c=0;c<3;++c) covariance[r][c]+=d[r]*d[c];
    }
    // Principal axis by power iteration, seeded with the largest-variance channel.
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
    float low=INFINITY,high=-INFINITY;
    for(const auto& p:pixels) {
        float t=0;for(unsigned c=0;c<3;++c) t+=(float(p[c])-mean[c])*axis[c];
        low=std::min(low,t);high=std::max(high,t);
    }
    std::array<float,3> e0{},e1{};
    for(unsigned c=0;c<3;++c) {e0[c]=mean[c]+axis[c]*high;e1[c]=mean[c]+axis[c]*low;}
    auto best=fit(pixels,e0,e1);
    // Endpoints minimizing the error for those indices (least squares), while that lowers it.
    for(unsigned iteration=0;iteration<2 && best.error;++iteration) {
        float a=0,b=0,cc=0;std::array<float,3> d0{},d1{};
        for(unsigned i=0;i<16;++i) {
            const float w=float(thirds[best.index[i]])/3.f,v=1.f-w;
            a+=w*w;b+=w*v;cc+=v*v;
            for(unsigned c=0;c<3;++c) {d0[c]+=w*float(pixels[i][c]);d1[c]+=v*float(pixels[i][c]);}
        }
        const float det=a*cc-b*b;
        if(std::abs(det)<1e-6f) break;
        for(unsigned c=0;c<3;++c) {e0[c]=(cc*d0[c]-b*d1[c])/det;e1[c]=(a*d1[c]-b*d0[c])/det;}
        auto next=fit(pixels,e0,e1);
        if(next.error>=best.error) break;
        best=next;
    }
    return best;
}
void pack(Block block,std::uint8_t* out) {
    // Four-colour mode needs the first endpoint greater; equal endpoints decode as three colours and a clear
    // one, so every texel takes the first then.
    auto c0=packed(block.q0),c1=packed(block.q1);
    if(c0<c1) {std::swap(c0,c1);for(auto& i:block.index) i=std::uint8_t(i^1);}
    if(c0==c1) block.index.fill(0);
    std::uint32_t bits=0;for(unsigned i=0;i<16;++i) bits|=std::uint32_t(block.index[i])<<(i*2);
    out[0]=std::uint8_t(c0);out[1]=std::uint8_t(c0>>8);out[2]=std::uint8_t(c1);out[3]=std::uint8_t(c1>>8);
    for(unsigned n=0;n<4;++n) out[4+n]=std::uint8_t(bits>>(n*8));
}
}

bool encode_bc1(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height,
                std::vector<std::uint8_t>& out,std::stop_token stop) {
    const auto blocks_wide=(width+3)/4,blocks_high=(height+3)/4;
    out.assign(std::size_t(blocks_wide)*blocks_high*bc1_block_bytes,0);
    if(!width || !height || rgba.size()!=std::size_t(width)*height*4) return false;
    for(std::uint32_t by=0;by<blocks_high;++by) {
        if(stop.stop_requested()) return false;
        for(std::uint32_t bx=0;bx<blocks_wide;++bx) {
            Pixels pixels{};
            for(unsigned y=0;y<4;++y) for(unsigned x=0;x<4;++x) {
                const auto sx=std::min(width-1,bx*4+x),sy=std::min(height-1,by*4+y);
                const auto* p=&rgba[(std::size_t(sy)*width+sx)*4];
                for(unsigned c=0;c<3;++c) pixels[y*4+x][c]=p[c];
            }
            pack(encode_block(pixels),&out[(std::size_t(by)*blocks_wide+bx)*bc1_block_bytes]);
        }
    }
    return true;
}

void decode_bc1_block(const std::uint8_t* block,std::uint8_t rgba[64]) {
    const int c0=block[0] | block[1]<<8,c1=block[2] | block[3]<<8;
    const std::array<int,3> e0{expand5(c0>>11),expand6(c0>>5&63),expand5(c0&31)},e1{expand5(c1>>11),expand6(c1>>5&63),expand5(c1&31)};
    std::array<std::array<int,4>,4> palette{};
    for(unsigned c=0;c<3;++c) {
        palette[0][c]=e0[c];palette[1][c]=e1[c];
        if(c0>c1) {palette[2][c]=(2*e0[c]+e1[c]+1)/3;palette[3][c]=(e0[c]+2*e1[c]+1)/3;}
        else {palette[2][c]=(e0[c]+e1[c])/2;palette[3][c]=0;}
    }
    palette[0][3]=palette[1][3]=palette[2][3]=255;palette[3][3]=c0>c1 ? 255 : 0;
    const std::uint32_t bits=block[4] | block[5]<<8 | block[6]<<16 | std::uint32_t(block[7])<<24;
    for(unsigned i=0;i<16;++i) for(unsigned c=0;c<4;++c) rgba[i*4+c]=std::uint8_t(palette[bits>>(i*2)&3][c]);
}
}
