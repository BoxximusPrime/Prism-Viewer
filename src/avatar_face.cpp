#include "avatar_face.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace prism::avatar {
namespace {
float random(std::uint32_t seed,std::uint32_t cell,unsigned stream) {
    auto v=seed^(cell*0x9e3779b9u)^(stream*0x85ebca6bu);v^=v>>16;v*=0x7feb352du;v^=v>>15;v*=0x846ca68bu;v^=v>>16;
    return float(v>>8)/16777216.f;
}
float smooth(float x) {x=std::clamp(x,0.f,1.f);return x*x*(3-2*x);}
float blink(double phase) {
    if(phase<0 || phase>=.065)return 0;
    if(phase<.015)return float(phase/.015);
    return phase<.05 ? 1.f : float((.065-phase)/.015);
}
}
std::shared_ptr<const ResolvedClip> expression_clip() {
    static const auto result=[] {
        auto clip=std::make_shared<animation::Clip>();clip->duration=2.8f;clip->loop_out=clip->duration;
        clip->ease_in=.3f;clip->ease_out=1.4f;clip->priority=2;
        auto result=std::make_shared<ResolvedClip>();result->clip=clip;result->priority=2;return result;
    }();
    return result;
}
EyePose idle_eyes(std::uint32_t seed,double target) {
    if(!std::isfinite(target) || target<0 || target>1e12)throw std::runtime_error("Invalid eye clock");
    const double jitter_cell=std::floor(target/1.5);const auto j=std::uint32_t(std::fmod(jitter_cell,4294967296.));
    const auto blend=smooth(float((target-jitter_cell*1.5)/.08));
    const auto jitter=[&](unsigned stream,float range) {
        const float a=random(seed,j-1,stream),b=random(seed,j,stream);return (2*(a+(b-a)*blend)-1)*range;
    };
    const double look_cell=std::floor(target/10);const auto l=std::uint32_t(std::fmod(look_cell,4294967296.));
    const auto away=float(target-look_cell*10)-1.f-4.f*random(seed,l,3);
    const auto envelope=smooth(away/.1f)*(1-smooth((away-1.5f)/.1f));
    const auto yaw=jitter(1,.08f)+(2*random(seed,l,4)-1)*.15f*envelope;
    const auto pitch=jitter(2,.015f);
    const float sy=std::sin(yaw*.5f),cy=std::cos(yaw*.5f),sp=std::sin(pitch*.5f),cp=std::cos(pitch*.5f);
    EyePose out;out.rotation={sy*sp,-cy*sp,sy*cp,cy*cp};
    const double blink_cell=std::floor(target/4);const auto b=std::uint32_t(std::fmod(blink_cell,4294967296.));
    const auto phase=target-blink_cell*4-.5-3*random(seed,b,5);
    out.left_blink=blink(phase);out.right_blink=blink(phase-.005);return out;
}
MorphWeights FaceTimeline::sample(std::span<const MotionInstance> motions,double target) {
    if(!std::isfinite(target) || target<0 || motions.size()>motion_instance_limit+builtin_motion_limit)throw std::runtime_error("Invalid face timeline input");
    const auto same=[](const auto& a,const auto& b){return a.id==b.id && a.order==b.order && a.started==b.started && a.stopped==b.stopped && a.content==b.content && a.expression==b.expression;};
    if(!initialized_ || sources_.size()!=motions.size() || !std::equal(motions.begin(),motions.end(),sources_.begin(),same)) {
        std::vector<Window> requests;
        for(const auto& motion:motions) {
            if(motion.expression)requests.push_back({motion.expression,motion.started,motion.stopped,motion.order,false});
            else if(motion.content)if(const auto emote=expression_name(motion.content->clip->emote))
                requests.push_back({emote,motion.started,{},motion.order,true});
        }
        // Keep a retired activation only while it can still suppress a surviving (or unresolved) request.
        for(const auto& old:windows_) {
            if(std::any_of(motions.begin(),motions.end(),[&](const auto& m){return m.order==old.order;}))continue;
            const auto end=motion_end_time(*expression_clip()->clip,old.started,old.stopped);
            if(std::any_of(motions.begin(),motions.end(),[&](const auto& m) {
                return !m.expression && m.started>=old.started && m.started<end &&
                    (!m.content || expression_name(m.content->clip->emote)==old.expression);
            }))requests.push_back(old);
        }
        std::sort(requests.begin(),requests.end(),[](const auto& a,const auto& b){return a.started!=b.started ? a.started<b.started : a.order<b.order;});
        windows_.clear();std::array<double,20> ends{};
        for(const auto& window:requests) {
            if(window.expression>=expressions.size())throw std::runtime_error("Invalid expression request");
            if(window.embedded && ends[window.expression]>window.started)continue;
            ends[window.expression]=std::max(ends[window.expression],motion_end_time(*expression_clip()->clip,window.started,window.stopped));
            windows_.push_back(window);
        }
        sources_.assign(motions.begin(),motions.end());initialized_=true;
    }
    MorphWeights weights{};weights[expression_first]=1;
    for(const auto& window:windows_) {
        const auto value=motion_time(*expression_clip()->clip,window.started,window.stopped,target).weight;
        weights[expression_first+window.expression]=std::max(weights[expression_first+window.expression],value);
        weights[expression_first]=std::min(weights[expression_first],1-value);
    }
    return weights;
}
}
