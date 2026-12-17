#pragma once
#include <algorithm>
#include <cstdint>
#include <span>

namespace prism::texture {
// Main and first tile-part header of a raw JPEG2000 codestream, read without the
// codec. Used only to decide how many bytes a reduced-resolution decode needs.
struct CodestreamLayout {
    bool valid=false;        // SIZ/COD and the first tile-part header were complete
    bool progressive=false;  // lower resolutions precede higher ones in the byte stream
    std::uint32_t width=0,height=0;
    unsigned components=0,levels=0;
    std::size_t header=0;    // bytes before the first packet (end of the first tile-part header)
};

namespace detail {
inline std::uint32_t be(std::span<const std::uint8_t> b,std::size_t at,unsigned n) {
    std::uint32_t value=0;for(unsigned i=0;i<n;++i)value=(value<<8)|b[at+i];return value;
}
}

// Partial reads are only trusted for a single tile whose packets are ordered
// resolution-first (RLCP/RPCL, or LRCP with one quality layer) and with no
// progression changes. Anything else, including JP2 boxes, needs the whole file.
inline CodestreamLayout codestream_layout(std::span<const std::uint8_t> bytes) {
    using detail::be;
    CodestreamLayout out;
    if(bytes.size()<4 || be(bytes,0,2)!=0xff4f || be(bytes,2,2)!=0xff51) return out;
    bool siz=false,cod=false,single_tile=false,ordered=false,changes=false;
    unsigned min_levels=33;
    const auto apply_cod=[&](std::size_t at,std::size_t length) {
        if(length<10) return false;
        const auto order=bytes[at+5];const auto layers=be(bytes,at+6,2);
        ordered=order==1 || order==2 || (order==0 && layers==1);
        min_levels=std::min<unsigned>(min_levels,bytes[at+9]);cod=true;return true;
    };
    const auto apply_coc=[&](std::size_t at,std::size_t length) {
        const std::size_t index=out.components<257 ? 1 : 2;
        if(length<4+index+2) return false;
        min_levels=std::min<unsigned>(min_levels,bytes[at+4+index+1]);return true;
    };
    std::size_t at=2;bool in_tile=false;
    for(unsigned guard=0;guard<256;++guard) {
        if(at+4>bytes.size()) return out;
        const auto marker=be(bytes,at,2);
        if(in_tile && marker==0xff93) {at+=2;break;} // SOD: packets follow
        const auto length=be(bytes,at+2,2);
        if(length<2 || at+2+length>bytes.size()) return out;
        if(marker==0xff51) {
            if(in_tile || length<41) return out;
            const auto x=be(bytes,at+6,4),y=be(bytes,at+10,4),x0=be(bytes,at+14,4),y0=be(bytes,at+18,4);
            const auto tx=be(bytes,at+22,4),ty=be(bytes,at+26,4),tx0=be(bytes,at+30,4),ty0=be(bytes,at+34,4);
            if(x<=x0 || y<=y0 || !tx || !ty) return out;
            out.width=x-x0;out.height=y-y0;out.components=be(bytes,at+38,2);
            single_tile=std::uint64_t(tx0)+tx>=x && std::uint64_t(ty0)+ty>=y && tx0<=x0 && ty0<=y0;siz=true;
        }
        else if(marker==0xff52) {if(!apply_cod(at,length)) return out;}
        else if(marker==0xff53) {if(!apply_coc(at,length)) return out;}
        else if(marker==0xff5f) changes=true; // POC
        else if(marker==0xff90) {
            if(in_tile || !siz || !cod) return out;
            in_tile=true;
        }
        at+=2+length;
    }
    if(!in_tile || !siz || !cod || !out.components || min_levels>32) return out;
    out.valid=true;out.levels=min_levels;out.header=at;
    out.progressive=single_tile && ordered && !changes && out.levels>0;
    return out;
}

// Bytes needed to decode at most `dimension` pixels on the longer side. Each
// discarded resolution level halves the estimate (samples fall by 4x, but the
// lowest resolutions carry the densest data), starting from 1.6x the payload,
// with a floor of 6 bits per output sample so flat, sharp-edged textures (which
// compress to small files) are fetched nearly whole. Checked against full
// reduced-resolution decodes of viewer-style encodes (RLCP, rate layers 8192..8):
// all 33 test encodes stayed at or above 44 dB PSNR, most bit-identical; see doc/asset-streaming.md.
inline std::uint64_t needed_bytes(const CodestreamLayout& layout,std::uint64_t total,unsigned dimension) {
    if(!layout.valid || !layout.progressive || total<=layout.header) return total;
    dimension=std::max(1u,dimension);
    unsigned discard=0;
    while(discard<layout.levels && ((std::max(layout.width,layout.height)+(1u<<discard)-1)>>(discard))>dimension) ++discard;
    if(!discard) return total;
    const auto payload=total-layout.header;
    const auto share=std::min(payload,(payload*8/5)>>discard);
    const std::uint64_t w=std::max(1u,layout.width>>discard),h=std::max(1u,layout.height>>discard);
    const auto floor=w*h*layout.components*3/4;
    return std::min(total,layout.header+std::max(share,floor));
}
}
