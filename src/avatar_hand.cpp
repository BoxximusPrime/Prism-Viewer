#include "avatar_hand.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <tuple>

namespace prism::avatar {
namespace {
MorphWeights advance(MorphWeights weights,unsigned pose,double seconds) {
    const float amount=float(std::clamp(seconds/hand_transition_seconds,0.,1.));
    for(unsigned i=1;i<hand_morph_names.size();++i)
        weights[i]=i==pose ? std::min(1.f,weights[i]+amount) : std::max(0.f,weights[i]-amount);
    return weights;
}
bool same(const MotionInstance& a,const MotionInstance& b) {
    return a.id==b.id && a.order==b.order && a.started==b.started && a.stopped==b.stopped && a.content==b.content && a.expression==b.expression;
}
}
MorphWeights HandPoseTimeline::sample(std::span<const MotionInstance> motions,double target) {
    if(!std::isfinite(target) || target<0 || motions.size()>motion_instance_limit+builtin_motion_limit)
        throw std::runtime_error("Invalid hand timeline input");
    if(!initialized_ || sources_.size()!=motions.size() || !std::equal(motions.begin(),motions.end(),sources_.begin(),same)) {
        struct Event {double time;unsigned index;bool start;};
        std::vector<Event> events;events.reserve(motions.size()*2);
        for(unsigned i=0;i<motions.size();++i) {
            const auto& m=motions[i];if(m.id==session::Uuid{} || m.expression || !m.content)continue;
            const auto& clip=*m.content->clip;
            const auto end=motion_end_time(clip,m.started,m.stopped);
            if(end<=m.started)continue;
            events.push_back({m.started,i,true});if(std::isfinite(end))events.push_back({end,i,false});
        }
        std::sort(events.begin(),events.end(),[](const auto& a,const auto& b){return a.time<b.time;});
        std::set<std::tuple<int,std::uint64_t,unsigned>> active;
        keys_.clear();Key current;current.weights[1]=1;keys_.push_back(current);
        for(std::size_t i=0;i<events.size();) {
            const double time=events[i].time;
            current.weights=advance(current.weights,current.pose,time-current.time);current.time=time;
            do {
                const auto& e=events[i];const auto& m=motions[e.index];
                const auto entry=std::tuple{m.content->priority,m.order,e.index};
                if(e.start)active.insert(entry);else active.erase(entry);
            } while(++i<events.size() && events[i].time==time);
            const auto pose=active.empty() ? 1u : motions[std::get<2>(*active.rbegin())].content->clip->hand_pose;
            if(pose>=hand_morph_names.size())throw std::runtime_error("Invalid hand pose request");
            if(pose!=current.pose) {current.pose=pose;keys_.push_back(current);}
        }
        sources_.assign(motions.begin(),motions.end());initialized_=true;
    }
    const auto at=std::upper_bound(keys_.begin(),keys_.end(),target,[](double time,const Key& key){return time<key.time;});
    const auto& key=*(at-1);return advance(key.weights,key.pose,target-key.time);
}
}
