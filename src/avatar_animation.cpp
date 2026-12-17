#include "avatar_animation.h"
#include "avatar_hand.h"
#include "avatar_face.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <set>
#include <stdexcept>

namespace prism::avatar {
namespace {
using namespace DirectX;
void require(bool ok,const char* why) {if(!ok) throw std::runtime_error(why);}
float smooth(double value) {const auto x=float(std::clamp(value,0.,1.));return x*x*(3-2*x);}
double loop_phase(const animation::Clip& clip,double elapsed) {
    if(!clip.loop || elapsed<=clip.loop_out) return std::min(elapsed,double(clip.duration));
    if(clip.loop_out==clip.loop_in) return clip.loop_out;
    return clip.loop_in+std::fmod(elapsed-clip.loop_out,double(clip.loop_out)-clip.loop_in);
}
double fade_start(const animation::Clip& clip,double started,std::optional<double> stopped) {
    double result=std::numeric_limits<double>::infinity();
    if(!clip.loop)result=started+std::max(0.f,clip.duration-clip.ease_out);
    if(stopped) {
        auto stop=*stopped;
        if(clip.loop && clip.loop_out<clip.duration)stop+=std::max(0.,clip.duration-loop_phase(clip,*stopped-started)-clip.ease_out);
        result=std::min(result,stop);
    }
    return result;
}
XMVECTOR nlerp(XMVECTOR a,XMVECTOR b,float weight) {
    if(XMVectorGetX(XMVector4Dot(a,b))<0) b=-b;
    return XMQuaternionNormalize(XMVectorLerp(a,b,weight));
}
template<class Key,class Load,class Interpolate> XMVECTOR sample(const std::vector<Key>& keys,float time,Load load,Interpolate interpolate) {
    const auto right=std::lower_bound(keys.begin(),keys.end(),time,[](const auto& key,float t){return key.time<t;});
    if(right==keys.end()) return load(keys.back());
    if(right==keys.begin() || right->time==time) return load(*right);
    const auto& left=*(right-1);return interpolate(load(left),load(*right),(time-left.time)/(right->time-left.time));
}
}
ResolvedClip resolve_clip(const SkeletonDefinition& skeleton,std::shared_ptr<const animation::Clip> clip) {
    require(clip && animation::valid_clip(*clip) && skeleton.joints.size()<=definition_joint_limit,"Invalid animation binding input");
    ResolvedClip out;out.clip=std::move(clip);out.priority=std::clamp(out.clip->priority,0,6);std::set<std::uint16_t> used;
    for(unsigned i=0;i<out.clip->tracks.size();++i) {
        const auto& track=out.clip->tracks[i];const auto joint=skeleton.find(track.joint);
        const auto priority=std::clamp(track.priority<0 ? out.clip->priority : track.priority,0,6);
        out.priority=std::max(out.priority,priority);
        if(joint==no_joint) {++out.unknown_joints;continue;}
        require(joint<skeleton.joints.size() && !skeleton.joints[joint].synthetic,"Animation targets a protected joint");
        require(used.insert(joint).second,"Animation aliases target the same joint twice");
        out.tracks.push_back({i,joint,priority});
    }
    std::stable_sort(out.tracks.begin(),out.tracks.end(),[](const auto& a,const auto& b){return a.priority<b.priority;});
    unsigned at=0;
    for(unsigned priority=0;priority<7;++priority) {
        out.priority_offsets[priority]=at;
        while(at<out.tracks.size() && out.tracks[at].priority==int(priority)) ++at;
    }
    out.priority_offsets[7]=at;
    for(unsigned i=0;i<out.clip->constraints.size();++i) {
        const auto& constraint=out.clip->constraints[i];ClipConstraint binding;binding.index=i;
        binding.source=skeleton.find(constraint.source);binding.target=skeleton.find(constraint.target);
        bool valid=binding.source!=no_joint && skeleton.joints[binding.source].volume &&
            (constraint.target=="GROUND" || (binding.target!=no_joint && skeleton.joints[binding.target].volume));
        auto joint=valid ? skeleton.joints[binding.source].parent : no_joint;
        for(unsigned link=0;link<=constraint.chain && valid;++link) {
            const auto track=std::find_if(out.tracks.begin(),out.tracks.end(),[&](const auto& t){return t.joint==joint;});
            valid=joint!=no_joint && !skeleton.joints[joint].synthetic && track!=out.tracks.end();
            if(valid) {
                const auto& channels=out.clip->tracks[track->track];
                valid=constraint.chain==0 ? !channels.positions.empty() : !channels.rotations.empty();
                binding.joints[link]=joint;binding.priorities[link]=track->priority;joint=skeleton.joints[joint].parent;
            }
        }
        if(valid)out.constraints.push_back(binding);else ++out.unknown_constraints;
    }
    return out;
}
ResolvedClip pelvis_fix_clip(const SkeletonDefinition& skeleton) {
    require(skeleton.find("mPelvis")!=no_joint,"Pelvis fix lacks pelvis joint");
    auto clip=std::make_shared<animation::Clip>();clip->loop=true;clip->ease_in=clip->ease_out=.5f;clip->priority=0;
    animation::Track track;track.joint="mPelvis";track.positions.push_back({0,{0,0,0}});clip->tracks.push_back(std::move(track));
    return resolve_clip(skeleton,std::move(clip));
}
MotionTime motion_time(const animation::Clip& clip,double started,std::optional<double> stopped,double target) {
    require(std::isfinite(started) && std::isfinite(target) && started>=0 && target>=0 &&
            (!stopped || (std::isfinite(*stopped) && *stopped>=started)),"Invalid motion clock");
    require(std::isfinite(clip.duration) && clip.duration>=0 && clip.duration<=60 &&
            std::isfinite(clip.loop_in) && std::isfinite(clip.loop_out) && clip.loop_in>=0 && clip.loop_out>=clip.loop_in && clip.loop_out<=clip.duration &&
            std::isfinite(clip.ease_in) && std::isfinite(clip.ease_out) && clip.ease_in>=0 && clip.ease_in<=60 && clip.ease_out>=0 && clip.ease_out<=60,"Invalid motion timing metadata");
    MotionTime out;if(target<started) return out;
    const auto elapsed=target-started;
    const auto fade=fade_start(clip,started,stopped);
    const auto phase=stopped && target>=*stopped && clip.loop ?
        std::min(double(clip.duration),loop_phase(clip,*stopped-started)+target-*stopped) : loop_phase(clip,elapsed);
    out.phase=float(phase);
    if(target>=fade) {
        const auto residual=clip.ease_in==0 ? 1.f : smooth((fade-started)/clip.ease_in);
        out.weight=clip.ease_out==0 ? 0 : residual*smooth(1-(target-fade)/clip.ease_out);
        out.finished=target>=fade+clip.ease_out;
    } else out.weight=clip.ease_in==0 ? 1.f : smooth(elapsed/clip.ease_in);
    return out;
}
double motion_end_time(const animation::Clip& clip,double started,std::optional<double> stopped) {
    (void)motion_time(clip,started,stopped,started);
    return fade_start(clip,started,stopped)+clip.ease_out;
}
void MotionTimeline::reset() {signaled_.clear();instances_.clear();revision_=order_=0;command_time_=0;}
bool MotionTimeline::apply(const Animations& command,std::uint64_t revision,double time) {
    if(revision<=revision_) return false;
    require(std::isfinite(time) && time>=command_time_ && command.playing.size()<=255,"Invalid ordered motion command");
    std::set<session::Uuid> ids;std::vector<Animation> starts;
    for(const auto& next:command.playing) {
        require(next.id!=session::Uuid{} && next.expression<expressions.size() && ids.insert(next.id).second,"Invalid/duplicate signaled motion");
        if(std::none_of(signaled_.begin(),signaled_.end(),[&](const auto& a){return a.id==next.id && a.sequence==next.sequence;})) starts.push_back(next);
    }
    // Bound the whole transaction before changing an already installed command list.
    require(starts.size()<=motion_instance_limit-instances_.size(),"Motion restart history limit");
    for(auto& instance:instances_) if(!instance.stopped) {
        const auto next=std::find_if(command.playing.begin(),command.playing.end(),[&](const auto& a){return a.id==instance.id && a.sequence==instance.sequence;});
        if(next==command.playing.end())instance.stopped=time;
        else {
            instance.ground_sit=next->ground_sit || next->id==ground_sit_animation;
            const auto expression=std::uint8_t(next->expression ? next->expression : expression_id(next->id));
            if(instance.expression!=expression) {instance.expression=expression;instance.content=expression ? expression_clip() : nullptr;}
        }
    }
    for(const auto& next:starts) {
        std::shared_ptr<const ResolvedClip> content;
        for(const auto& old:instances_) if(old.id==next.id && old.content) {content=old.content;break;}
        const auto expression=std::uint8_t(next.expression ? next.expression : expression_id(next.id));
        if(expression)content=expression_clip();
        instances_.push_back({next.id,next.sequence,++order_,time,{},std::move(content),next.ground_sit || next.id==ground_sit_animation,expression});
    }
    signaled_=command.playing;revision_=revision;command_time_=time;return true;
}
void MotionTimeline::install(const session::Uuid& id,std::shared_ptr<const ResolvedClip> clip) {
    require(clip && clip->clip,"Missing resolved animation");
    for(auto& instance:instances_) if(instance.id==id) instance.content=clip;
}
std::vector<Animation> MotionTimeline::take_finished(double time) {
    std::vector<Animation> result;
    for(auto& motion:instances_) if(!motion.completion_reported && !motion.stopped && motion.content &&
        !motion.content->clip->loop && motion_time(*motion.content->clip,motion.started,{},time).finished) {
        motion.completion_reported=true;
        result.push_back({motion.id,motion.sequence});
    }
    return result;
}
void MotionTimeline::retime(const session::Uuid& id,double started) {
    require(std::isfinite(started),"Invalid motion start");
    for(auto& motion:instances_)if(motion.id==id && !motion.stopped)motion.started=std::max(0.,started);
}
void MotionTimeline::prune(double time) {
    require(std::isfinite(time) && time>=command_time_,"Motion prune clock regressed");
    std::erase_if(instances_,[&](const auto& motion) {
        if(motion.content) {
            if(expression_name(motion.content->clip->emote) && time<motion.started+expression_duration)return false;
            return motion_time(*motion.content->clip,motion.started,motion.stopped,std::max(0.,time-hand_transition_seconds)).finished;
        }
        // Encoded duration/easing are each bounded to 60 s. Retain an unresolved stop for their full possible tail.
        return motion.stopped && time>=*motion.stopped+120;
    });
}
AnimationStats blend_animations(std::span<const LocalTransform> shape,std::span<const MotionInstance> motions,double target,
                               AnimationScratch& scratch,std::vector<LocalTransform>& output) {
    require(!shape.empty() && shape.size()<=definition_joint_limit && motions.size()<=motion_instance_limit+builtin_motion_limit,"Animation pose limit");
    require(std::isfinite(target) && target>=0,"Invalid animation target time");
    output.assign(shape.begin(),shape.end());scratch.order.clear();scratch.times.resize(motions.size());scratch.channel_weights.assign(shape.size(),{});
    if(scratch.held_channels.size()!=shape.size()) {scratch.held.assign(shape.size(),{});scratch.held_shape.assign(shape.size(),{});scratch.held_channels.assign(shape.size(),0);}
    for(std::size_t j=0;j<shape.size();++j)if(auto& channels=scratch.held_channels[j]) {
        const auto& was=scratch.held_shape[j];const auto& now=shape[j];
        if((channels&1) && (was.position.x!=now.position.x || was.position.y!=now.position.y || was.position.z!=now.position.z))channels&=~1u;
        if((channels&2) && (was.rotation.x!=now.rotation.x || was.rotation.y!=now.rotation.y || was.rotation.z!=now.rotation.z || was.rotation.w!=now.rotation.w))channels&=~2u;
        if(channels&1)output[j].position=scratch.held[j].position;
        if(channels&2)output[j].rotation=scratch.held[j].rotation;
    }
    scratch.priority_weights.clear();
    AnimationStats stats;
    for(unsigned i=0;i<motions.size();++i) {
        const auto& motion=motions[i];
        if(!motion.content) {
            ++stats.pending;
            if(motion.ground_sit && target>=motion.started && (!motion.stopped || target<*motion.stopped))stats.sitting_ground=true;
            continue;
        }
        scratch.times[i]=motion.held ? MotionTime{*motion.held,1.f,false} : motion_time(*motion.content->clip,motion.started,motion.stopped,target);
        if(motion.ground_sit && target>=motion.started && !scratch.times[i].finished)stats.sitting_ground=true;
        if(scratch.times[i].weight>0) {
            scratch.order.push_back(i);++stats.active;stats.unknown_joints+=motion.content->unknown_joints;
            stats.constraints_pending+=unsigned(motion.content->clip->constraints.size());
        }
    }
    std::sort(scratch.order.begin(),scratch.order.end(),[&](auto a,auto b){return motions[a].order>motions[b].order;});
    if(stats.constraints_pending)scratch.priority_weights.resize(shape.size());
    int hand_priority=-1;
    for(const auto i:scratch.order) if(motions[i].id!=session::Uuid{} && !motions[i].expression && motions[i].content->priority>hand_priority) {
        hand_priority=motions[i].content->priority;stats.hand_pose=motions[i].content->clip->hand_pose;
    }
    for(int priority=6;priority>=0;--priority) for(const auto i:scratch.order) {
        const auto& motion=motions[i];const auto timing=scratch.times[i];const auto& content=*motion.content;
        for(auto at=content.priority_offsets[priority];at<content.priority_offsets[priority+1];++at) {
            const auto& binding=content.tracks[at];
            require(binding.joint<shape.size(),"Animation binding skeleton changed");
            const auto& track=content.clip->tracks[binding.track];auto& local=output[binding.joint];auto& weights=scratch.channel_weights[binding.joint];
            bool sampled=false;
            if(!track.positions.empty()) {
                if(weights[0]>=1) ++stats.channels_masked;
                else {
                    const auto value=sample(track.positions,timing.phase,[](const auto& key){return XMVectorSet(key.value[0],key.value[1],key.value[2],0);},
                        [](XMVECTOR a,XMVECTOR b,float t){return XMVectorLerp(a,b,t);});
                    const auto total=std::min(1.f,weights[0]+timing.weight);
                    if(!scratch.priority_weights.empty())scratch.priority_weights[binding.joint][priority][0]+=total-weights[0];
                    XMStoreFloat3(&local.position,weights[0]==0 ? value : XMVectorLerp(value,XMLoadFloat3(&local.position),weights[0]/total));
                    weights[0]=total;sampled=true;
                }
            }
            if(!track.rotations.empty()) {
                if(weights[1]>=1) ++stats.channels_masked;
                else {
                    const auto value=sample(track.rotations,timing.phase,[](const auto& key){return XMVectorSet(key.value[0],key.value[1],key.value[2],key.value[3]);},nlerp);
                    const auto total=std::min(1.f,weights[1]+timing.weight);
                    if(!scratch.priority_weights.empty())scratch.priority_weights[binding.joint][priority][1]+=total-weights[1];
                    XMStoreFloat4(&local.rotation,weights[1]==0 ? value : nlerp(value,XMLoadFloat4(&local.rotation),weights[1]/total));
                    weights[1]=total;sampled=true;
                }
            }
            stats.tracks_sampled+=sampled;
        }
    }
    for(std::size_t j=0;j<shape.size();++j) {
        const auto& weights=scratch.channel_weights[j];if(weights[0]<=0 && weights[1]<=0)continue;
        if(weights[0]>0) {scratch.held[j].position=output[j].position;scratch.held_shape[j].position=shape[j].position;scratch.held_channels[j]|=1;}
        if(weights[1]>0) {scratch.held[j].rotation=output[j].rotation;scratch.held_shape[j].rotation=shape[j].rotation;scratch.held_channels[j]|=2;}
    }
    return stats;
}
}
