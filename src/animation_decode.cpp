#include "animation_decode.h"
#include "packet_reader.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <optional>
#include <numbers>
#include <set>

namespace prism::animation {
namespace {
bool bounded(float x,float maximum) { return std::isfinite(x) && x>=0 && x<=maximum; }
std::optional<std::string> name(session::PacketReader& reader,bool fixed=false) {
    std::string value;
    if (fixed) {
        const auto bytes=reader.take(16); if (bytes.size()!=16) return {};
        for (auto c:bytes) { if (!c) break; if (c<32 || c>=127) return {}; value+=char(c); }
        return value;
    }
    while (reader.ok()) {
        const auto c=reader.u8(); if (!reader.ok()) return {};
        if (!c) return value;
        if (c<32 || c>=127 || value.size()==128) return {};
        value+=char(c);
    }
    return {};
}
float unpack(std::uint16_t value,float lower,float upper) {
    // The reference's arithmetic in its order (U16_to_F32): the fraction first, so the
    // top value is exactly `upper`. Scaling by a rounded step can land one ulp past it.
    const float fraction=1.f/65535.f, delta=upper-lower;
    float result=float(value)*fraction; result*=delta; result+=lower;
    return std::abs(result)<delta*fraction?0:std::min(result,upper);
}
Quaternion legacy_rotation(const Vector& degrees) {
    // Version 0.1 stores degrees applied Z, then Y, then X (row-vector convention).
    const double x=std::remainder(double(degrees[0]),360.)*std::numbers::pi/360.;
    const double y=std::remainder(double(degrees[1]),360.)*std::numbers::pi/360.;
    const double z=std::remainder(double(degrees[2]),360.)*std::numbers::pi/360.;
    const double sx=std::sin(x),cx=std::cos(x),sy=std::sin(y),cy=std::cos(y),sz=std::sin(z),cz=std::cos(z);
    return {float(sx*cy*cz+cx*sy*sz),float(cx*sy*cz-sx*cy*sz),float(cx*cy*sz+sx*sy*cz),float(cx*cy*cz-sx*sy*sz)};
}
template<class Key> void order_keys(std::vector<Key>& keys) {
    // The wire format can quantize adjacent keys to one time. Like the source
    // format's time-keyed curve, the last record at that time wins.
    std::stable_sort(keys.begin(),keys.end(),[](const Key& a,const Key& b){return a.time<b.time;});
    std::size_t count=0;
    for (const auto& key:keys) {
        if (count && keys[count-1].time==key.time) keys[count-1]=key;
        else keys[count++]=key;
    }
    keys.resize(count);
}
template<class Key> void bound_keys(std::vector<Key>& keys,float duration) {
    // Version 0.1 stores key times as raw floats, and the reference keeps any finite
    // one in its time-ordered curve, where a key outside the clip still shapes it.
    // Cut the curve at each end to the value the reference samples there.
    if (keys.empty() || (keys.front().time>=0 && keys.back().time<=duration)) return;
    const auto at=[&](float time) {
        const auto right=std::lower_bound(keys.begin(),keys.end(),time,[](const Key& key,float t){return key.time<t;});
        if (right==keys.end()) return keys.back().value;
        if (right==keys.begin() || right->time==time) return right->value;
        const auto& left=*(right-1); const float u=(time-left.time)/(right->time-left.time);
        auto value=right->value; const bool rotation=value.size()==4; float dot=0,length=0;
        if (rotation) for (std::size_t i=0;i<value.size();++i) dot+=left.value[i]*value[i];
        for (std::size_t i=0;i<value.size();++i) value[i]=left.value[i]+((dot<0?-value[i]:value[i])-left.value[i])*u;
        if (rotation) { for (auto x:value) length+=x*x; if (length>0) for (auto& x:value) x/=std::sqrt(length); else value=left.value; }
        return value;
    };
    const Key first{0,at(0)},last{duration,at(duration)};
    std::erase_if(keys,[&](const Key& key){return key.time<=0 || key.time>=duration;});
    keys.insert(keys.begin(),first); if (duration>0) keys.push_back(last);
}
}
namespace {
bool text(std::string_view s,std::size_t limit) {
    return s.size()<=limit && std::all_of(s.begin(),s.end(),[](unsigned char c){return c>=32 && c<127;});
}
bool between(float v,float a,float b) {return std::isfinite(v) && v>=a && v<=b;}
bool vector(const Vector& v) {return std::all_of(v.begin(),v.end(),[](float x){return between(x,-65536,65536);});}
}
bool valid_clip(const Clip& c) {
    if (!between(c.duration,0,60) || !between(c.loop_in,0,c.duration) || !between(c.loop_out,c.loop_in,c.duration) ||
        !between(c.ease_in,0,60) || !between(c.ease_out,0,60) || c.priority< -1 || c.priority>6 || !text(c.emote,128) ||
        c.hand_pose>=14 || c.tracks.size()>max_tracks || c.constraints.size()>max_constraints) return false;
    std::size_t keys=0; std::set<std::string_view> joints;
    for (const auto& t:c.tracks) {
        if (t.joint.empty() || !text(t.joint,128) || !joints.insert(t.joint).second || t.priority< -1 ||
            t.rotations.size()>max_keys-keys) return false;
        keys+=t.rotations.size(); if (t.positions.size()>max_keys-keys) return false; keys+=t.positions.size();
        float last=-1;
        for (const auto& key:t.rotations) {
            if (!between(key.time,0,c.duration) || key.time<=last) return false; last=key.time;
            float length=0; for (auto v:key.value) {if (!between(v,-1,1)) return false; length+=v*v;}
            if (std::abs(length-1)>1e-4f) return false;
        }
        last=-1;
        for (const auto& key:t.positions) {
            if (!between(key.time,0,c.duration) || key.time<=last ||
                !std::all_of(key.value.begin(),key.value.end(),[](float x){return between(x,-5,5);})) return false;
            last=key.time;
        }
    }
    for (const auto& constraint:c.constraints) {
        if (constraint.chain>4 || constraint.chain>c.tracks.size() || constraint.type>1 ||
            constraint.source.empty() || constraint.target.empty() || !text(constraint.source,16) || !text(constraint.target,16) ||
            !vector(constraint.source_offset) || !vector(constraint.target_offset) || !vector(constraint.target_direction)) return false;
        if (!std::all_of(constraint.ease.begin(),constraint.ease.end(),[](float v){return between(v,0,60);}) ||
            constraint.ease[0]>constraint.ease[1] || constraint.ease[2]>constraint.ease[3]) return false;
    }
    return true;
}
std::size_t Clip::bytes() const {
    std::size_t size=sizeof(Clip)+emote.capacity()+tracks.capacity()*sizeof(Track)+constraints.capacity()*sizeof(Constraint);
    for (const auto& track:tracks) size+=track.joint.capacity()+track.rotations.capacity()*sizeof(RotationKey)+track.positions.capacity()*sizeof(PositionKey);
    for (const auto& constraint:constraints) size+=constraint.source.capacity()+constraint.target.capacity();
    return size;
}
Result decode(std::span<const std::uint8_t> bytes,std::stop_token stop) {
    Result result;
    session::PacketReader reader(bytes);
    std::string_view field="header";
    const auto finish=[&]() -> Result {
        if(result.error!=DecodeError::none && result.error!=DecodeError::cancelled)
            result.diagnostic=std::string(field)+" at byte "+std::to_string(reader.position());
        return std::move(result);
    };
    if (stop.stop_requested()) { result.error=DecodeError::cancelled; return finish(); }
    if (bytes.size()>max_encoded_bytes) { result.error=DecodeError::too_large; return finish(); }
    const auto version=reader.u16(), subversion=reader.u16();
    if (!reader.ok()) return finish();
    const bool legacy=version==0 && subversion==1;
    if (!legacy && (version!=1 || subversion!=0)) { result.error=DecodeError::unsupported_version; return finish(); }
    Clip clip;
    field="priority/duration/emote";
    clip.priority=std::bit_cast<std::int32_t>(reader.u32()); clip.duration=reader.f32();
    const auto emote=name(reader); if (!emote || clip.priority< -1 || !bounded(clip.duration,60)) return finish();
    clip.priority=std::min(6,clip.priority); clip.emote=*emote;
    // The reference viewer only rejects unreadable or non-finite values here, an
    // out-of-range loop point or ease, a nonzero loop word, and a hand pose up to
    // its pose count all load. Match that and normalize into the stored ranges.
    std::string detail;
    const auto value=[&](const char* label,auto x){detail=std::string(label)+" "+std::to_string(x);return false;};
    clip.loop_in=reader.f32(); clip.loop_out=reader.f32(); const auto loop=reader.u32();
    clip.ease_in=reader.f32(); clip.ease_out=reader.f32(); clip.hand_pose=reader.u32();
    field="loop/easing/hand pose";
    if (!reader.ok()) return finish();
    if ((!std::isfinite(clip.loop_in) && !value("non-finite loop_in",clip.loop_in)) ||
        (!std::isfinite(clip.loop_out) && !value("non-finite loop_out",clip.loop_out)) ||
        (!std::isfinite(clip.ease_in) && !value("non-finite ease_in",clip.ease_in)) ||
        (!std::isfinite(clip.ease_out) && !value("non-finite ease_out",clip.ease_out)) ||
        (clip.hand_pose>14 && !value("hand_pose",clip.hand_pose))) { field=detail; return finish(); }
    clip.loop=loop!=0;
    clip.ease_in=std::clamp(clip.ease_in,0.f,60.f); clip.ease_out=std::clamp(clip.ease_out,0.f,60.f);
    // Pose 14 is the reference's pose count; it accepts it and its hand motion ignores it.
    if (clip.hand_pose==14) clip.hand_pose=1;
    if (!clip.loop) { clip.loop_in=0; clip.loop_out=clip.duration; }
    else {
        clip.loop_in=std::clamp(clip.loop_in,0.f,clip.duration);
        clip.loop_out=std::clamp(clip.loop_out,clip.loop_in,clip.duration);
    }
    field="track count";
    const auto tracks=reader.u32();
    if (!reader.ok()) return finish();
    if (tracks>max_tracks) { result.error=DecodeError::too_large; return finish(); }
    if (tracks>reader.remaining()/13) return finish();
    clip.tracks.reserve(tracks); std::set<std::string> joints; std::size_t total_keys=0;
    for (unsigned i=0;i<tracks;++i) {
        if (stop.stop_requested()) { result.error=DecodeError::cancelled; return finish(); }
        field="joint name";
        Track track; const auto joint=name(reader);
        if (!joint || joint->empty() || !joints.insert(*joint).second) return finish();
        field="joint priority";
        track.joint=*joint; track.priority=std::bit_cast<std::int32_t>(reader.u32());
        if (track.priority< -1) return finish();
        for (unsigned channel=0;channel<2;++channel) {
            field=channel==0 ? "rotation count" : "position count";
            const auto count=reader.u32(); if (!reader.ok()) return finish();
            if (count>max_keys-total_keys) { result.error=DecodeError::too_large; return finish(); }
            if (count>reader.remaining()/(legacy ? 16 : 8)) return finish();
            total_keys+=count;
            if (channel==0) track.rotations.reserve(count); else track.positions.reserve(count);
            for (unsigned k=0;k<count;++k) {
                if ((k&1023)==0 && stop.stop_requested()) { result.error=DecodeError::cancelled; return finish(); }
                field=channel==0 ? "rotation key time" : "position key time";
                const auto time=legacy ? reader.f32() : unpack(reader.u16(),0,clip.duration);
                // Like the reference, only an unreadable time fails: a packed one is
                // inside the clip by construction, a version 0.1 one is bounded below.
                if(!std::isfinite(time)) return finish();
                field=channel==0 ? "rotation key value" : "position key value";
                Vector value;
                for (auto& x:value) x=legacy ? reader.f32() : unpack(reader.u16(),channel==0?-1.f:-5.f,channel==0?1.f:5.f);
                if(!std::all_of(value.begin(),value.end(),[](float x){return std::isfinite(x);}))return finish();
                if (channel==0) {
                    if(legacy) {track.rotations.push_back({time,legacy_rotation(value)});continue;}
                    const auto length=double(value[0])*value[0]+double(value[1])*value[1]+double(value[2])*value[2];
                    // Older exporters round packed rotations slightly outside
                    // the unit sphere. Normalize that bounded error, but reject
                    // grossly invalid rotations rather than distorting the pose.
                    if (length>1.001) return finish();
                    Quaternion rotation{value[0],value[1],value[2],float(std::sqrt(std::max(0.,1.-length)))};
                    if (length>1) for (auto& x:rotation) x/=float(std::sqrt(length));
                    track.rotations.push_back({time,rotation});
                } else {
                    if(legacy)for(auto& x:value)x=std::clamp(x,-5.f,5.f);
                    track.positions.push_back({time,value});
                }
            }
        }
        order_keys(track.rotations); order_keys(track.positions);
        if (legacy) { bound_keys(track.rotations,clip.duration); bound_keys(track.positions,clip.duration); }
        clip.tracks.push_back(std::move(track));
    }
    field="constraint count";
    const auto constraints=reader.u32(); if (!reader.ok()) return finish();
    if (constraints>max_constraints) { result.error=DecodeError::too_large; return finish(); }
    if (constraints>reader.remaining()/86) return finish();
    for (unsigned i=0;i<constraints;++i) {
        field="constraint";
        Constraint constraint; constraint.chain=reader.u8(); constraint.type=reader.u8();
        const auto source=name(reader,true); constraint.source_offset=reader.vec3();
        const auto target=name(reader,true); constraint.target_offset=reader.vec3(); constraint.target_direction=reader.vec3();
        for (auto& time:constraint.ease) time=reader.f32();
        if (!reader.ok() || !source || source->empty() || !target || target->empty() ||
            constraint.chain>4 || constraint.chain>tracks || constraint.type>1) return finish();
        for (const auto& vector:{constraint.source_offset,constraint.target_offset,constraint.target_direction})
            for (auto x:vector) if (!std::isfinite(x) || std::abs(x)>65536) return finish();
        for (auto time:constraint.ease) if (!bounded(time,60)) return finish();
        if (constraint.ease[0]>constraint.ease[1] || constraint.ease[2]>constraint.ease[3]) return finish();
        constraint.source=*source; constraint.target=*target; clip.constraints.push_back(std::move(constraint));
    }
    field="trailing data";
    if (!reader.done()) return finish();
    if (stop.stop_requested()) { result.error=DecodeError::cancelled; return finish(); }
    result.clip=std::move(clip); result.error=DecodeError::none; return finish();
}
}
