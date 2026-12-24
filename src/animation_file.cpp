#include "animation_file.h"
#include <DirectXMath.h>
#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <mutex>
#include <set>

namespace prism::animation {
namespace {
using namespace DirectX;
constexpr float metres_per_inch=.0254f,position_limit=5;
// How far a frame may stray from the line between the keys kept beside it, and how far from the reference pose counts as moving.
constexpr float position_key_error=.03f,rotation_key_error=.01f,position_moved=.001f,rotation_moved=.001f;
constexpr std::size_t max_joints=1024,max_frames=60000,max_values=40'000'000;

std::string_view trim(std::string_view s) {
    const auto from=s.find_first_not_of(" \t\r");if(from==s.npos)return {};
    return s.substr(from,s.find_last_not_of(" \t\r")-from+1);
}
std::string_view word(std::string_view& s) {
    s=trim(s);const auto end=std::min(s.size(),s.find_first_of(" \t"));
    const auto result=s.substr(0,end);s.remove_prefix(end);return result;
}
template<class T> bool number(std::string_view s,T& out) {
    if(!s.empty() && s.front()=='+')s.remove_prefix(1);
    const auto result=std::from_chars(s.data(),s.data()+s.size(),out);
    if constexpr(std::is_floating_point_v<T>)if(!std::isfinite(out))return false;
    return result.ec==std::errc{} && result.ptr==s.data()+s.size();
}
// The file's lines that say something.
struct Lines {
    std::string_view rest;unsigned at=0;
    std::string_view next() {
        while(!rest.empty()) {
            const auto end=std::min(rest.size(),rest.find('\n'));
            const auto line=trim(rest.substr(0,end));rest.remove_prefix(std::min(rest.size(),end+1));++at;
            if(!line.empty())return line;
        }
        return {};
    }
};
struct FileJoint {
    std::string_view name;
    int parent=-1;
    unsigned depth=0;                   // of the longest chain below it
    std::string channels;               // a letter each: xyz positions, XYZ rotations
    std::vector<XMFLOAT3> positions,degrees;
};
XMVECTOR turn(const XMFLOAT3& degrees,const std::string& order) {
    const XMVECTOR axes[]{XMQuaternionRotationNormal(g_XMIdentityR0,XMConvertToRadians(degrees.x)),
        XMQuaternionRotationNormal(g_XMIdentityR1,XMConvertToRadians(degrees.y)),XMQuaternionRotationNormal(g_XMIdentityR2,XMConvertToRadians(degrees.z))};
    // A joint's last rotation channel is applied first.
    auto result=XMQuaternionIdentity();
    for(auto axis=order.rbegin();axis!=order.rend();++axis)result=XMQuaternionMultiply(result,axes[*axis-'X']);
    return result;
}
float turned(FXMVECTOR a,FXMVECTOR b) {
    const auto apart=[&](FXMVECTOR axis){return XMVectorGetX(XMVector3Length(XMVectorSubtract(XMVector3Rotate(axis,a),XMVector3Rotate(axis,b))));};
    return apart(g_XMIdentityR0)+apart(g_XMIdentityR1);
}
XMVECTOR between(FXMVECTOR a,FXMVECTOR b,float u) {return XMQuaternionNormalize(XMVectorLerp(a,XMVectorGetX(XMVector4Dot(a,b))<0 ? XMVectorNegate(b) : b,u));}
// The frames from `first` on worth a key: the ends, and wherever the line between two keys strays too far. One when nothing moves.
template<class Error> std::vector<std::size_t> key_frames(std::size_t first,std::size_t count,float limit,Error error) {
    std::vector<std::size_t> keys{first};if(count-first<2)return keys;
    std::vector<std::pair<std::size_t,std::size_t>> spans{{first,count-1}};
    bool still=true;
    for(auto i=first+1;i<count && still;++i)still=error(first,first,i)<=limit*.1f;
    if(still)return keys;
    keys.push_back(count-1);
    while(!spans.empty()) {
        const auto [a,b]=spans.back();spans.pop_back();
        std::size_t worst=a;float most=limit;
        for(auto i=a+1;i<b;++i)if(const float e=error(a,b,i);e>most){most=e;worst=i;}
        if(worst==a)continue;
        keys.push_back(worst);spans.push_back({a,worst});spans.push_back({worst,b});
    }
    std::sort(keys.begin(),keys.end());return keys;
}
}

FileResult read_bvh(std::string_view text,const avatar::SkeletonDefinition& skeleton) {
    FileResult result;Lines lines{text};
    const auto fail=[&](std::string why) {result.clip={};result.error=std::move(why);return std::move(result);};
    const auto fail_line=[&](const char* why) {return fail(std::string(why)+" (line "+std::to_string(lines.at)+").");};
    if(text.starts_with("\xef\xbb\xbf"))lines.rest.remove_prefix(3);
    if(lines.next()!="HIERARCHY")return fail("This is not a BVH file.");
    std::vector<FileJoint> joints;
    std::vector<int> open;                // the joints whose braces are open; -1 for an End Site's
    std::string_view line;
    int pending=-2;                       // the joint the next brace opens
    std::size_t channel_count=0;
    while(true) {
        line=lines.next();
        if(line.empty())return fail("The file ends before its motion.");
        auto rest=line;const auto key=word(rest);
        if(key=="MOTION")break;
        if(key=="ROOT" || key=="JOINT") {
            FileJoint joint;joint.name=word(rest);
            if(joint.name.empty())return fail_line("A joint has no name");
            if(joints.size()==max_joints)return fail("The file has too many joints.");
            for(auto at=open.rbegin();at!=open.rend();++at)if(*at>=0){joint.parent=*at;break;}
            pending=int(joints.size());joints.push_back(std::move(joint));
            if(rest=trim(rest);rest=="{"){open.push_back(pending);pending=-2;}
        } else if(key=="End")pending=-1;
        else if(key=="{"){if(pending==-2)return fail_line("Unexpected {");open.push_back(pending);pending=-2;}
        else if(key=="}"){if(open.empty())return fail_line("Unexpected }");open.pop_back();}
        else if(key=="OFFSET")continue;
        else if(key=="CHANNELS") {
            if(open.empty() || open.back()<0)return fail_line("Channels outside a joint");
            auto& joint=joints[open.back()];unsigned count=0;
            if(!joint.channels.empty() || !number(word(rest),count) || count>6)return fail_line("The channels could not be read");
            for(unsigned i=0;i<count;++i) {
                const auto name=word(rest);const char axis=name.empty() ? ' ' : name[0];
                if(axis<'X' || axis>'Z' || (name.substr(1)!="rotation" && name.substr(1)!="position"))return fail_line("The channels could not be read");
                joint.channels+=name.substr(1)=="rotation" ? axis : char(axis-'X'+'x');
            }
            auto sorted=joint.channels;std::sort(sorted.begin(),sorted.end());
            if(std::adjacent_find(sorted.begin(),sorted.end())!=sorted.end())return fail_line("A joint has the same channel twice");
            channel_count+=count;
        } else return fail_line("Not understood");
    }
    if(joints.empty())return fail("The file has no joints.");
    for(const auto& joint:joints) {
        unsigned depth=1;
        for(int up=joint.parent;up>=0;up=joints[up].parent)joints[up].depth=std::max(joints[up].depth,depth++);
    }

    std::size_t frames=0;float frame_time=0;
    line=lines.next();
    if(!line.starts_with("Frames:") || !number(trim(line.substr(7)),frames) || !frames)return fail_line("The number of frames could not be read");
    line=lines.next();
    if(!line.starts_with("Frame Time:") || !number(trim(line.substr(11)),frame_time) || frame_time<=0)return fail_line("The frame time could not be read");
    const float duration=float(frames>2 ? frames-2 : 1)*frame_time;
    if(duration>max_duration) {
        char why[96];std::snprintf(why,sizeof why,"The animation is %.1f seconds long; the longest allowed is %.0f.",duration,max_duration);return fail(why);
    }
    if(frames>max_frames || frames*std::max<std::size_t>(channel_count,1)>max_values)return fail("The file has too many frames.");
    for(auto& joint:joints){joint.positions.resize(frames);joint.degrees.resize(frames);}
    for(std::size_t frame=0;frame<frames;++frame) {
        line=lines.next();if(line.empty())return fail("The file ends before its last frame.");
        for(auto& joint:joints)for(const char channel:joint.channels) {
            float value;if(!number(word(line),value))return fail_line("A frame could not be read");
            if(channel>='x')(&joint.positions[frame].x)[channel-'x']=value;
            else (&joint.degrees[frame].x)[channel-'X']=value;
        }
    }

    const auto hips=skeleton.find("mPelvis");
    if(skeleton.find(joints[0].name)!=hips)return fail("The root joint must be named hip or mPelvis; this file's is "+std::string(joints[0].name)+".");
    // Y up and Z ahead in the file; X ahead and Z up in Second Life.
    const auto axes=XMVectorReplicate(.5f),axes_back=XMQuaternionConjugate(axes);
    const std::size_t first=frames>1 ? 1 : 0;
    const auto time=[&](std::size_t frame){return std::min(duration,float(frame-first)*frame_time);};
    std::set<std::uint16_t> used;
    auto& clip=result.clip;
    clip.duration=clip.loop_out=duration;clip.priority=2;clip.hand_pose=1;clip.ease_in=clip.ease_out=.3f;
    if(clip.ease_in+clip.ease_out>duration)clip.ease_in=clip.ease_out=duration*.5f;
    for(const auto& joint:joints) {
        const auto target=skeleton.find(joint.name);
        if(target==avatar::no_joint || skeleton.joints[target].synthetic || !used.insert(target).second){++result.ignored;continue;}
        std::string order;bool placed=false;
        for(const char channel:joint.channels)if(channel>='x')placed=true;else order+=channel;
        std::vector<XMFLOAT4> turns(frames);
        for(std::size_t i=0;i<frames;++i)XMStoreFloat4(&turns[i],turn(joint.degrees[i],order));
        const auto rotation=[&](std::size_t i){return XMLoadFloat4(&turns[i]);};
        const auto position=[&](std::size_t i){return XMLoadFloat3(&joint.positions[i]);};
        const auto apart=[](FXMVECTOR a,FXMVECTOR b){return XMVectorGetX(XMVector3Length(XMVectorSubtract(a,b)));};
        bool moves=frames==1;
        for(auto i=first;i<frames && !moves;++i)moves=turned(rotation(0),rotation(i))>rotation_moved || (placed && apart(position(0),position(i))>position_moved);
        if(!moves || joint.channels.empty())continue;
        Track track;track.joint=skeleton.joints[target].name;track.priority=clip.priority;
        // The hips turn and move from the reference pose; other joints are as they stand in the file.
        const auto start=target==hips ? XMQuaternionConjugate(rotation(0)) : XMQuaternionIdentity();
        const auto origin=target==hips ? position(0) : XMVectorZero();
        if(!order.empty()) {
            const float limit=rotation_key_error/std::max(float(joint.depth)*.33f,1.f);
            for(const auto i:key_frames(first,frames,limit,[&](auto a,auto b,auto at) {
                    return turned(rotation(at),a==b ? rotation(a) : between(rotation(a),rotation(b),float(at-a)/float(b-a)));})) {
                auto q=XMQuaternionMultiply(XMQuaternionMultiply(XMQuaternionMultiply(axes_back,rotation(i)),start),axes);
                q=XMQuaternionNormalize(q);if(XMVectorGetW(q)<0)q=XMVectorNegate(q);
                RotationKey key;key.time=time(i);XMStoreFloat4(reinterpret_cast<XMFLOAT4*>(key.value.data()),q);track.rotations.push_back(key);
            }
        }
        if(placed)for(const auto i:key_frames(first,frames,position_key_error,[&](auto a,auto b,auto at) {
                return apart(position(at),a==b ? position(a) : XMVectorLerp(position(a),position(b),float(at-a)/float(b-a)));})) {
            const auto p=XMVectorScale(XMVector3Rotate(XMVector3Rotate(XMVectorSubtract(position(i),origin),start),axes),metres_per_inch);
            PositionKey key;key.time=time(i);XMStoreFloat3(reinterpret_cast<XMFLOAT3*>(key.value.data()),XMVectorClamp(p,XMVectorReplicate(-position_limit),XMVectorReplicate(position_limit)));
            track.positions.push_back(key);
        }
        clip.tracks.push_back(std::move(track));
    }
    if(clip.tracks.empty())return fail("Nothing in this animation moves from its first frame.");
    return result;
}

std::vector<std::uint8_t> encode(const Clip& clip) {
    std::vector<std::uint8_t> out;
    const auto u16=[&](std::uint16_t v){out.push_back(std::uint8_t(v));out.push_back(std::uint8_t(v>>8));};
    const auto u32=[&](std::uint32_t v){u16(std::uint16_t(v));u16(std::uint16_t(v>>16));};
    const auto f32=[&](float v){u32(std::bit_cast<std::uint32_t>(v));};
    const auto text=[&](const std::string& s){out.insert(out.end(),s.begin(),s.end());out.push_back(0);};
    const auto name=[&](const std::string& s){for(std::size_t i=0;i<16;++i)out.push_back(i<s.size() ? std::uint8_t(s[i]) : 0);};
    const auto packed=[&](float v,float low,float high){u16(high>low ? std::uint16_t(std::lround(std::clamp((v-low)/(high-low),0.f,1.f)*65535.f)) : 0);};
    const auto vector=[&](const Vector& v){for(const float x:v)f32(x);};
    u16(1);u16(0);u32(std::uint32_t(clip.priority));f32(clip.duration);text(clip.emote);
    f32(clip.loop_in);f32(clip.loop_out);u32(clip.loop);f32(clip.ease_in);f32(clip.ease_out);u32(clip.hand_pose);
    u32(std::uint32_t(clip.tracks.size()));
    for(const auto& track:clip.tracks) {
        text(track.joint);u32(std::uint32_t(track.priority));
        u32(std::uint32_t(track.rotations.size()));
        for(const auto& key:track.rotations) {
            packed(key.time,0,clip.duration);
            // Three parts are stored, for a fourth that is not negative.
            for(unsigned i=0;i<3;++i)packed(key.value[3]<0 ? -key.value[i] : key.value[i],-1,1);
        }
        u32(std::uint32_t(track.positions.size()));
        for(const auto& key:track.positions){packed(key.time,0,clip.duration);for(const float x:key.value)packed(x,-position_limit,position_limit);}
    }
    u32(std::uint32_t(clip.constraints.size()));
    for(const auto& constraint:clip.constraints) {
        out.push_back(constraint.chain);out.push_back(constraint.type);
        name(constraint.source);vector(constraint.source_offset);name(constraint.target);vector(constraint.target_offset);vector(constraint.target_direction);
        for(const float x:constraint.ease)f32(x);
    }
    return out;
}

void set_priority(Clip& clip,int priority) {
    const int change=priority-clip.priority;clip.priority=priority;
    for(auto& track:clip.tracks)if(track.priority>=0)track.priority=std::clamp(track.priority+change,0,6);
}

namespace {std::mutex local_mutex;session::Uuid local_id{};std::shared_ptr<const Clip> local;}
void show_local(const session::Uuid& id,std::shared_ptr<const Clip> clip) {std::lock_guard lock(local_mutex);local_id=id;local=std::move(clip);}
std::shared_ptr<const Clip> local_clip(const session::Uuid& id) {std::lock_guard lock(local_mutex);return local && id==local_id ? local : nullptr;}
}
