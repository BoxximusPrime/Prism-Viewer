#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "texture_decode.h"
#include "texture_bc7.h"
#include "texture_bc1.h"
#include <openjpeg.h>
#include <cstring>
#include <algorithm>
#include <thread>
#include <array>
#include <memory>
#include <cmath>
#include <condition_variable>
#include <atomic>
#include <chrono>
#include <deque>

extern "C" std::size_t prism_codec_memory_limit();
namespace prism::texture {
namespace {
std::atomic_uint64_t codec_wait_us=0,codec_work_us=0,codec_completed=0;
constexpr std::size_t max_encoded=16*1024*1024;
std::mutex codec_mutex;
std::condition_variable_any codec_available;
unsigned active_codecs=0;
// What the decodes now running were admitted for (CodecPermit::reserve), and the ones waiting to be, in order.
std::size_t active_bytes=0;
std::deque<std::uint64_t> codec_waiting;
std::uint64_t codec_ticket=0;
struct CodecPermit {
    bool acquired=false;
    std::size_t bytes=0;
    using Clock=std::chrono::steady_clock;
    Clock::time_point started=Clock::now(),entered;
    explicit CodecPermit(std::stop_token stop) {
        std::unique_lock lock(codec_mutex);
        acquired=codec_available.wait(lock,stop,[]{return active_codecs<codec_concurrency();});
        entered=Clock::now();
        codec_wait_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(entered-started).count(),std::memory_order_relaxed);
        if(acquired) ++active_codecs;
    }
    // Room for what a decode of this size allocates, asked for once the image's size is known. Short of memory, a
    // decode waits here instead of failing part way (texture_codec_memory.cpp): in order, so that a large image is
    // not passed for ever by small ones, and alone when it is more than the whole allowance. False: stopped.
    bool reserve(std::size_t need,std::stop_token stop) {
        std::unique_lock lock(codec_mutex);
        const auto ticket=++codec_ticket;codec_waiting.push_back(ticket);
        const auto begin=Clock::now();
        const bool admitted=codec_available.wait(lock,stop,[&] {
            if(codec_waiting.front()!=ticket) return false;
            const auto limit=prism_codec_memory_limit();
            return !active_bytes || (need<=limit && active_bytes<=limit-need);
        });
        std::erase(codec_waiting,ticket);
        if(admitted) {active_bytes+=need;bytes=need;}
        const auto waited=Clock::now()-begin;entered+=waited;
        codec_wait_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(waited).count(),std::memory_order_relaxed);
        codec_available.notify_all();
        return admitted;
    }
    ~CodecPermit() {
        if(acquired) {
            codec_work_us.fetch_add(std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-entered).count(),std::memory_order_relaxed);
            codec_completed.fetch_add(1,std::memory_order_relaxed);
            std::lock_guard lock(codec_mutex); --active_codecs; active_bytes-=bytes; codec_available.notify_all();}
    }
};
constexpr unsigned max_dimension = 2048;
struct Input {
    std::span<const std::uint8_t> bytes;std::size_t position=0;std::stop_token stop;
};
OPJ_SIZE_T read_stream(void* destination,OPJ_SIZE_T amount,void* value) {
    auto& in=*static_cast<Input*>(value);
    if(in.stop.stop_requested() || in.position==in.bytes.size()) return OPJ_SIZE_T(-1);
    const auto count=std::min<std::size_t>(amount,in.bytes.size()-in.position);
    std::memcpy(destination,in.bytes.data()+in.position,count);in.position+=count;return count;
}
OPJ_OFF_T skip_stream(OPJ_OFF_T amount,void* value) {
    auto& in=*static_cast<Input*>(value);
    if(amount<0 || std::uint64_t(amount)>in.bytes.size()-in.position || in.stop.stop_requested()) return -1;
    in.position+=std::size_t(amount);return amount;
}
OPJ_BOOL seek_stream(OPJ_OFF_T position,void* value) {
    auto& in=*static_cast<Input*>(value);
    if(position<0 || std::uint64_t(position)>in.bytes.size() || in.stop.stop_requested()) return OPJ_FALSE;
    in.position=std::size_t(position);return OPJ_TRUE;
}
void quiet(const char*,void*) {}
void diagnostic(const char* message,void* context) {
    auto& text=*static_cast<std::string*>(context);
    if(!text.empty())return;
    for(unsigned i=0;i<512 && message[i] && text.size()<160;++i) {
        const auto c=static_cast<unsigned char>(message[i]);
        if(c>=32 && c<127)text+=char(c);
    }
}
std::uint16_t be16(std::span<const std::uint8_t> b,std::size_t p) { return std::uint16_t((std::uint16_t(b[p])<<8)|b[p+1]); }
std::uint32_t be32(std::span<const std::uint8_t> b,std::size_t p) {
    return (std::uint32_t(b[p])<<24)|(std::uint32_t(b[p+1])<<16)|(std::uint32_t(b[p+2])<<8)|b[p+3];
}
struct Box { bool valid = true; bool present = false; std::span<const std::uint8_t> body; };
Box find_box(std::span<const std::uint8_t> bytes,std::uint32_t wanted) {
    Box found;
    for (std::size_t at=0;at<bytes.size();) {
        if (bytes.size()-at<8) return {false,false,{}};
        std::uint64_t length=be32(bytes,at); const auto type=be32(bytes,at+4); std::size_t header=8;
        if (length==1) {
            if (bytes.size()-at<16) return {false,false,{}};
            length=(std::uint64_t(be32(bytes,at+8))<<32)|be32(bytes,at+12); header=16;
        } else if (length==0) length=bytes.size()-at;
        if (length<header || length>bytes.size()-at) return {false,false,{}};
        if (type==wanted) {
            if (found.present) return {false,false,{}};
            found.present=true;
            found.body=bytes.subspan(at+header,std::size_t(length)-header);
        }
        at+=std::size_t(length);
    }
    return found;
}
bool jp2_layout(std::span<const std::uint8_t> bytes,unsigned& channels,unsigned& colors) {
    const auto header=find_box(bytes,0x6a703268); if (!header.valid || header.body.empty()) return false; // jp2h
    const auto ihdr=find_box(header.body,0x69686472), colr=find_box(header.body,0x636f6c72), cdef=find_box(header.body,0x63646566);
    if (!ihdr.valid || !colr.valid || !cdef.valid || ihdr.body.size()!=14 || colr.body.size()<7 || colr.body[0]!=1) return false;
    const auto space=be32(colr.body,3); colors=space==16 ? 3 : space==17 ? 1 : 0; channels=be16(ihdr.body,8);
    if (!colors || (channels!=colors && channels!=colors+1)) return false;
    if (!cdef.present) return channels==colors;
    if (cdef.body.size()<2 || be16(cdef.body,0)!=channels || cdef.body.size()!=2+channels*6) return false;
    std::array<bool,4> seen_channel{}, seen_color{}; bool seen_alpha=false;
    for (unsigned i=0;i<channels;++i) {
        const auto at=2+i*6; const auto index=be16(cdef.body,at), type=be16(cdef.body,at+2), assoc=be16(cdef.body,at+4);
        if (index>=channels || seen_channel[index]) return false; seen_channel[index]=true;
        if (type==0 && assoc>=1 && assoc<=colors && !seen_color[assoc-1]) seen_color[assoc-1]=true;
        else if (type==1 && assoc==0 && !seen_alpha) seen_alpha=true;
        else return false;
    }
    for (unsigned i=0;i<colors;++i) if (!seen_color[i]) return false;
    return seen_alpha==(channels==colors+1);
}
}
Decoder::Decoder():owner_(std::this_thread::get_id()) {}
Decoder::~Decoder()=default;
extern "C" std::uint64_t prism_codec_thread_memory_failures();
unsigned codec_concurrency() {
    static const unsigned value=std::clamp(std::thread::hardware_concurrency()/2,2u,8u);
    return value;
}
CodecStats codec_stats() {
    return {codec_wait_us.load(std::memory_order_relaxed),codec_work_us.load(std::memory_order_relaxed),codec_completed.load(std::memory_order_relaxed)};
}
DecodeResult Decoder::decode(std::span<const std::uint8_t> bytes,std::stop_token stop,unsigned maximum,bool partial,bool baked,bool recover_incomplete) {
    const auto before=prism_codec_thread_memory_failures();
    auto result=decode_impl(bytes,stop,maximum,partial,baked);
    const bool missing_end=bytes.size()>=4 && bytes[0]==0xff && bytes[1]==0x4f &&
        (bytes[bytes.size()-2]!=0xff || bytes.back()!=0xd9);
    if(recover_incomplete && !partial && missing_end && result.error==DecodeError::invalid &&
       !stop.stop_requested() && prism_codec_thread_memory_failures()==before) {
        auto recovered=decode_impl(bytes,stop,maximum,true,baked);
        if(recovered.error==DecodeError::none) {
            recovered.recovered=true;recovered.diagnostic="Recovered incomplete JPEG2000 codestream";
            result=std::move(recovered);
        } else result=std::move(recovered);
    }
    if(result.error!=DecodeError::none && result.error!=DecodeError::cancelled && prism_codec_thread_memory_failures()!=before)
        result.error=DecodeError::memory_pressure;
    if(result.error!=DecodeError::none && result.diagnostic.empty())result.diagnostic="JPEG2000 validation failed";
    return result;
}
DecodeResult Decoder::decode_impl(std::span<const std::uint8_t> bytes,std::stop_token stop,unsigned maximum,bool partial,bool baked) {
    DecodeResult result;
    if(owner_!=std::this_thread::get_id()) {result.error=DecodeError::unavailable;return result;}
    if(stop.stop_requested()) {result.error=DecodeError::cancelled;return result;}
    if(bytes.size()>max_encoded) {result.error=DecodeError::too_large;return result;}
    const bool jpc=bytes.size()>=4 && bytes[0]==0xff && bytes[1]==0x4f && bytes[2]==0xff && bytes[3]==0x51;
    const bool jp2=bytes.size()>=12 && bytes[0]==0 && bytes[1]==0 && bytes[2]==0 && bytes[3]==12 &&
        bytes[4]=='j' && bytes[5]=='P' && bytes[6]==' ' && bytes[7]==' ' && bytes[8]==13 && bytes[9]==10 && bytes[10]==135 && bytes[11]==10;
    if(!jpc && !jp2) return result;
    if(jpc && !partial && (bytes.size()<6 || bytes[bytes.size()-2]!=0xff || bytes.back()!=0xd9)) {
        result.diagnostic="Missing JPEG2000 end marker";return result;
    }
    unsigned jp2_channels=0,jp2_colors=0;
    if(jp2 && !jp2_layout(bytes,jp2_channels,jp2_colors)) {result.error=DecodeError::unsupported;return result;}
    CodecPermit permit(stop);if(!permit.acquired) {result.error=DecodeError::cancelled;return result;}
    Input input{bytes,0,stop};
    const auto stream_delete=[](opj_stream_t* p){opj_stream_destroy(p);};
    const auto codec_delete=[](opj_codec_t* p){opj_destroy_codec(p);};
    const auto image_delete=[](opj_image_t* p){opj_image_destroy(p);};
    std::unique_ptr<opj_stream_t,decltype(stream_delete)> stream(opj_stream_create(65536,OPJ_TRUE),stream_delete);
    std::unique_ptr<opj_codec_t,decltype(codec_delete)> codec(opj_create_decompress(jpc?OPJ_CODEC_J2K:OPJ_CODEC_JP2),codec_delete);
    if(!stream || !codec) {result.error=DecodeError::unavailable;return result;}
    opj_stream_set_user_data(stream.get(),&input,nullptr);opj_stream_set_user_data_length(stream.get(),bytes.size());
    opj_stream_set_read_function(stream.get(),read_stream);opj_stream_set_skip_function(stream.get(),skip_stream);opj_stream_set_seek_function(stream.get(),seek_stream);
    result.diagnostic.reserve(160); // Native callbacks cannot allocate or throw through the C codec.
    opj_set_error_handler(codec.get(),diagnostic,&result.diagnostic);opj_set_warning_handler(codec.get(),diagnostic,&result.diagnostic);opj_set_info_handler(codec.get(),quiet,nullptr);
    opj_dparameters_t parameters;opj_set_default_decoder_parameters(&parameters);
    // No threads of the codec's own. Asked for one, it starts a worker at normal priority that does the
    // decoding while this thread, which the pipeline runs below normal so that frames come first,
    // waits for it; and its refusals were then counted on a thread nobody asks.
    if(!opj_setup_decoder(codec.get(),&parameters) || !opj_codec_set_threads(codec.get(),0) ||
       !opj_decoder_set_strict_mode(codec.get(),partial?OPJ_FALSE:OPJ_TRUE)) return result;
    opj_image_t* raw=nullptr;
    const bool header=opj_read_header(stream.get(),codec.get(),&raw);
    std::unique_ptr<opj_image_t,decltype(image_delete)> image(raw,image_delete);
    if(!header || !image) return result;
    if(image->x1<=image->x0 || image->y1<=image->y0 || image->x1-image->x0>max_dimension || image->y1-image->y0>max_dimension ||
       image->numcomps<1 || image->numcomps>(baked && jpc ? 5u : 4u)) {result.error=DecodeError::unsupported;return result;}
    const auto width=image->x1-image->x0,height=image->y1-image->y0,channels=image->numcomps;
    if(jp2 && (channels!=jp2_channels || (image->color_space!=OPJ_CLRSPC_SRGB && image->color_space!=OPJ_CLRSPC_GRAY))) {
        result.error=DecodeError::unsupported;return result;
    }
    for(unsigned c=0;c<channels;++c) {
        const auto& part=image->comps[c];
        if(part.w!=width || part.h!=height || part.dx!=1 || part.dy!=1 || part.prec!=8 || part.sgnd || part.x0!=image->x0 || part.y0!=image->y0) {
            result.error=DecodeError::unsupported;return result;
        }
    }
    unsigned reduction=0;maximum=std::clamp(maximum,1u,2048u);
    while(((std::max(width,height)+(1u<<reduction)-1)>>reduction)>maximum && reduction<11) ++reduction;
    auto* info=opj_get_cstr_info(codec.get());
    if(!info || !info->m_default_tile_info.tccp_info) {if(info) opj_destroy_cstr_info(&info);return result;}
    for(unsigned c=0;c<channels;++c) {
        const auto levels=info->m_default_tile_info.tccp_info[c].numresolutions;
        if(!levels) {opj_destroy_cstr_info(&info);return result;}
        reduction=std::min(reduction,levels-1);
    }
    opj_destroy_cstr_info(&info);
    // What the decoder allocates for it: 32 bits a sample for each component at the size decoded, counted twice
    // (the tile's buffers and the image's), and its copy of the encoded data.
    const auto side=[&](std::uint32_t full) {return std::size_t((full+(1u<<reduction)-1)>>reduction);};
    if(!permit.reserve(side(width)*side(height)*channels*8+bytes.size(),stop)) {result.error=DecodeError::cancelled;return result;}
    if(!opj_set_decoded_resolution_factor(codec.get(),reduction) || !opj_decode(codec.get(),stream.get(),image.get()) ||
       (!partial && !opj_end_decompress(codec.get(),stream.get()))) {
        if(stop.stop_requested()) result.error=DecodeError::cancelled;return result;
    }
    if(stop.stop_requested()) {result.error=DecodeError::cancelled;return result;}
    // A JP2 palette box makes the decoder replace the component array with one of another length, so the count the
    // header gave no longer says how many there are.
    if(!image->comps || image->numcomps!=channels) {result.error=DecodeError::unsupported;return result;}
    const auto out_width=image->comps[0].w,out_height=image->comps[0].h;
    if(!out_width || !out_height || out_width>2048 || out_height>2048) return result;
    for(unsigned c=0;c<channels;++c) if(!image->comps[c].data || image->comps[c].w!=out_width || image->comps[c].h!=out_height || image->comps[c].prec!=8 || image->comps[c].sgnd) return result;
    result.image.width=out_width;result.image.height=out_height;result.image.source_width=width;result.image.source_height=height;result.image.rgba.resize(std::size_t(out_width)*out_height*4,255);
    if(channels==5) result.image.morph_mask.resize(std::size_t(out_width)*out_height);
    for(unsigned y=0;y<out_height;++y) {
        if(stop.stop_requested()) {result.image={};result.error=DecodeError::cancelled;return result;}
        for(unsigned x=0;x<out_width;++x) {
            const auto i=std::size_t(y)*out_width+x;auto* pixel=result.image.rgba.data()+i*4;
            for(unsigned c=0;c<channels;++c) {
                const auto value=std::uint8_t(std::clamp(image->comps[c].data[i],0,255));
                if(c==4) result.image.morph_mask[i]=value;
                else if(channels<=2 && c==0) pixel[0]=pixel[1]=pixel[2]=value;
                else if(channels==2 && c==1) {pixel[3]=value;result.image.opaque&=value==255;}
                else {pixel[c]=value;if(c==3) result.image.opaque&=value==255;}
            }
        }
    }
    if(!result.image.opaque) result.image.alpha_mask=alpha_is_mask(result.image.rgba,out_width,out_height);
    result.error=DecodeError::none;return result;
}
bool alpha_is_mask(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height) {
    if(!width || !height || rgba.size()!=std::uint64_t(width)*height*4) return false;
    // Sixteen coverage bands. Fine alpha detail aliases badly when cut out; averaging 2x2
    // blocks moves it into the middle bands, so it counts against a cutout.
    std::array<std::uint64_t,16> bands{};
    bool all_clear=true,all_solid=true;
    for(std::size_t i=3;i<rgba.size();i+=4) {++bands[rgba[i]>>4];all_clear&=rgba[i]==0;all_solid&=rgba[i]==255;}
    std::uint64_t samples=std::uint64_t(width)*height;
    for(std::uint32_t y=0;y+1<height;y+=2) {
        const auto* row=rgba.data()+std::size_t(y)*width*4+3;const auto* next=row+std::size_t(width)*4;
        for(std::uint32_t x=0;x+1<width;x+=2) bands[(unsigned(row[x*4])+row[x*4+4]+next[x*4]+next[x*4+4])>>6]+=4;
        samples+=4ull*(width/2);
    }
    std::uint64_t middle=0,lower=0;
    for(unsigned i=2;i<13;++i) middle+=bands[i];
    for(unsigned i=0;i<8;++i) lower+=bands[i];
    if(middle*48>samples) return false;
    if(lower==samples) return all_clear;
    if(lower==0) return all_solid;
    return true;
}
bool strands_across(std::span<const std::uint8_t> rgba,std::uint32_t width,std::uint32_t height) {
    if(width<8 || height<8 || rgba.size()!=std::uint64_t(width)*height*4) return false;
    // Strands change little along their length and much across it, coverage most of all: the differences
    // between neighbouring texels, across and down, at points spread over the image.
    const auto value=[&](std::uint32_t x,std::uint32_t y) {const auto* p=rgba.data()+(std::size_t(y)*width+x)*4;return 2*int(p[3])+p[0]+p[1]+p[2];};
    const std::uint32_t sx=std::max(1u,width/64),sy=std::max(1u,height/64);
    std::uint64_t across=0,down=0;
    for(std::uint32_t y=0;y+1<height;y+=sy) for(std::uint32_t x=0;x+1<width;x+=sx) {
        const int here=value(x,y);
        across+=unsigned(std::abs(value(x+1,y)-here));down+=unsigned(std::abs(value(x,y+1)-here));
    }
    return down*4>across*5;
}
bool prepare_image(Image& image,unsigned maximum,Sampling sampling,std::stop_token stop) {
    if(!image.width || !image.height || image.width>2048 || image.height>2048 ||
       image.rgba.size()!=std::uint64_t(image.width)*image.height*4 ||
       (!image.morph_mask.empty() && image.morph_mask.size()!=std::uint64_t(image.width)*image.height) || unsigned(sampling)>2) return false;
    maximum=std::clamp(maximum,1u,2048u); image.mips.clear(); image.blocks.clear(); image.block_format=Blocks::none;
    const bool color=sampling==Sampling::srgb_mips;
    static const auto linear=[] {std::array<float,256> table{}; for(unsigned i=0;i<256;++i) {
        const auto x=i/255.f; table[i]=x<=.04045f ? x/12.92f : std::pow((x+.055f)/1.055f,2.4f);
    } return table;}();
    const auto down=[&](unsigned width,unsigned height,const std::vector<std::uint8_t>& pixels) {
        Mip out{std::max(1u,width/2),std::max(1u,height/2)}; out.rgba.resize(std::size_t(out.width)*out.height*4);
        for(unsigned y=0;y<out.height;++y) {
            if(stop.stop_requested()) return Mip{};
            for(unsigned x=0;x<out.width;++x) {
                float sum[4]{}; unsigned count=0;
                for(unsigned sy=y*height/out.height;sy<(y+1)*height/out.height;++sy)
                    for(unsigned sx=x*width/out.width;sx<(x+1)*width/out.width;++sx) {
                        const auto* p=&pixels[(std::size_t(sy)*width+sx)*4]; const float alpha=p[3]/255.f;
                        for(unsigned c=0;c<3;++c) sum[c]+=color ? linear[p[c]]*alpha : p[c]/255.f;
                        sum[3]+=alpha; ++count;
                    }
                auto* p=&out.rgba[(std::size_t(y)*out.width+x)*4];
                for(unsigned c=0;c<4;++c) {
                    float value=sum[c]/count;
                    if(color && c<3) {
                        value=sum[3]>0 ? sum[c]/sum[3] : 0;
                        value=value<=.0031308f ? value*12.92f : 1.055f*std::pow(value,1.f/2.4f)-.055f;
                    }
                    p[c]=std::uint8_t(std::clamp(std::lround(value*255.f),0l,255l));
                }
            }
        }
        return out;
    };
    while(std::max(image.width,image.height)>maximum) {
        auto mip=down(image.width,image.height,image.rgba); if(!mip.width) return false;
        if(!image.morph_mask.empty()) {
            std::vector<std::uint8_t> mask(std::size_t(mip.width)*mip.height);
            for(unsigned y=0;y<mip.height;++y) {
                if(stop.stop_requested()) return false;
                for(unsigned x=0;x<mip.width;++x) {
                    unsigned sum=0,count=0;
                    for(unsigned sy=y*image.height/mip.height;sy<(y+1)*image.height/mip.height;++sy)
                        for(unsigned sx=x*image.width/mip.width;sx<(x+1)*image.width/mip.width;++sx) {sum+=image.morph_mask[std::size_t(sy)*image.width+sx];++count;}
                    mask[std::size_t(y)*mip.width+x]=std::uint8_t((sum+count/2)/count);
                }
            }
            image.morph_mask=std::move(mask);
        }
        image.width=mip.width; image.height=mip.height; image.rgba=std::move(mip.rgba);
    }
    if(sampling!=Sampling::exact) {
        unsigned width=image.width,height=image.height;
        while(width>1 || height>1) {
            auto mip=down(width,height,image.mips.empty() ? image.rgba : image.mips.back().rgba);
            if(!mip.width) return false; width=mip.width; height=mip.height; image.mips.push_back(std::move(mip));
        }
    }
    return !stop.stop_requested();
}
namespace {
std::atomic_bool compression_enabled{false};
}
void set_block_compression(bool enabled) {compression_enabled.store(enabled,std::memory_order_relaxed);}
bool block_compression() {return compression_enabled.load(std::memory_order_relaxed);}
bool compressible(const Image& image,Sampling sampling) {
    if(sampling==Sampling::exact || !block_compression() || !image.blocks.empty() || !image.morph_mask.empty()) return false;
    if(image.width%4 || image.height%4 || std::uint64_t(image.width)*image.height<=128ull*128) return false;
    unsigned levels=1; for(auto size=std::max(image.width,image.height);size>1;size/=2) ++levels;
    return image.mips.size()+1==levels && image.rgba.size()==std::uint64_t(image.width)*image.height*4;
}
bool compress_image(Image& image,Sampling sampling,std::stop_token stop) {
    const auto format=image.opaque && sampling==Sampling::srgb_mips ? Blocks::bc1 : Blocks::bc7;
    const auto encode=format==Blocks::bc1 ? &encode_bc1 : &encode_bc7;
    std::size_t total=level_bytes(format,image.width,image.height);
    for(const auto& mip:image.mips) {
        if(mip.rgba.size()!=std::uint64_t(mip.width)*mip.height*4) return false;
        total+=level_bytes(format,mip.width,mip.height);
    }
    std::vector<std::uint8_t> blocks,level; blocks.reserve(total);
    if(!encode(image.rgba,image.width,image.height,level,stop)) return false;
    blocks.insert(blocks.end(),level.begin(),level.end());
    for(const auto& mip:image.mips) {
        if(!encode(mip.rgba,mip.width,mip.height,level,stop)) return false;
        blocks.insert(blocks.end(),level.begin(),level.end());
    }
    image.blocks=std::move(blocks);image.block_format=format;
    for(auto& mip:image.mips) std::vector<std::uint8_t>().swap(mip.rgba);
    return true;
}
}
