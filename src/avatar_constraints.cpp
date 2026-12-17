#include "avatar_constraints.h"
#include <algorithm>
#include <cmath>

namespace prism::avatar {
namespace {
using namespace DirectX;
constexpr unsigned solve_limit=64,iterations=20;
constexpr float epsilon=1e-7f;
XMVECTOR vector(const animation::Vector& v) {return XMVectorSet(v[0],v[1],v[2],0);}
float length(XMVECTOR v) {return XMVectorGetX(XMVector3Length(v));}
XMVECTOR position(const SkeletonPose& pose,unsigned joint) {return XMLoadFloat4x4(&pose.world[joint]).r[3];}
XMVECTOR point(const SkeletonPose& pose,unsigned joint,const animation::Vector& offset) {
    return XMVector3TransformCoord(vector(offset),XMLoadFloat4x4(&pose.world[joint]));
}
XMVECTOR between(XMVECTOR a,XMVECTOR b) {
    if(length(a)<epsilon || length(b)<epsilon)return XMQuaternionIdentity();
    a=XMVector3Normalize(a);b=XMVector3Normalize(b);
    const auto dot=std::clamp(XMVectorGetX(XMVector3Dot(a,b)),-1.f,1.f);
    if(dot<-.99999f) {
        auto axis=XMVector3Cross(a,XMVectorSet(1,0,0,0));
        if(length(axis)<.01f)axis=XMVector3Cross(a,XMVectorSet(0,1,0,0));
        return XMQuaternionRotationAxis(axis,XM_PI);
    }
    return XMQuaternionNormalize(XMVectorSetW(XMVector3Cross(a,b),1+dot));
}
float fade(const animation::Constraint& c,float phase) {
    if(phase<c.ease[0] || (c.ease[3]>0 && phase>c.ease[3]))return 0;
    const auto in=c.ease[1]>c.ease[0] ? std::clamp((phase-c.ease[0])/(c.ease[1]-c.ease[0]),0.f,1.f) : 1.f;
    const auto out=c.ease[3]>c.ease[2] ? std::clamp((c.ease[3]-phase)/(c.ease[3]-c.ease[2]),0.f,1.f) : 1.f;
    return std::min(in,out);
}
std::uint64_t cycle(const MotionInstance& motion,double time) {
    const auto& clip=*motion.content->clip;const auto elapsed=std::min(time,motion.stopped.value_or(time))-motion.started;
    const double span=clip.loop_out-clip.loop_in;
    if(!clip.loop || span<=0 || elapsed<=clip.loop_out)return 0;
    const auto loops=std::floor((elapsed-clip.loop_out)/span);
    if(loops>=double(UINT64_MAX-1))return UINT64_MAX;
    return 1+std::uint64_t(loops);
}
// `settling`: the constraint is still easing in. The reference viewer takes the ground under the source afresh
// every frame until the ease-in ends (LLKeyframeMotion::applyConstraint activates the constraint again while
// time < ease_in_stop), so a foot is held where it lands, not where it was when it began to come down.
ConstraintAnchor* ground_target(const MotionInstance& motion,const ClipConstraint& binding,double time,bool settling,
    const ConstraintEnvironment& environment,ConstraintScratch& scratch,XMVECTOR source,XMVECTOR& target,XMVECTOR& normal) {
    const auto rotation=XMLoadFloat4(&environment.root.rotation),origin=XMLoadFloat3(&environment.root.position);
    const auto loop=cycle(motion,time);
    auto anchor=std::find_if(scratch.anchors.begin(),scratch.anchors.end(),[&](const auto& a){return a.motion==motion.order && a.constraint==binding.index && a.cycle==loop;});
    const auto place=[&](ConstraintAnchor& out) {
        if(!environment.ground)return false;
        const auto& plane=*environment.ground;auto n=XMLoadFloat3(&plane.normal);const auto size=length(n);
        if(!std::isfinite(size) || size<epsilon || !std::isfinite(plane.distance))return false;
        n/=size;
        const auto region=XMVector3Rotate(source,rotation)+origin;
        const auto distance=XMVectorGetX(XMVector3Dot(region,n))+plane.distance/size;
        // Contact metadata can remain stale while flying. Do not pin to a remote floor.
        if(std::abs(distance)>1.f)return false;
        const auto& c=motion.content->clip->constraints[binding.index];
        XMStoreFloat3(&out.point,region-n*distance+vector(c.target_offset));XMStoreFloat3(&out.normal,n);out.weight=1;
        return true;
    };
    if(anchor==scratch.anchors.end()) {
        if(scratch.anchors.size()>=solve_limit)return nullptr;
        ConstraintAnchor next;next.motion=motion.order;next.constraint=binding.index;next.cycle=loop;
        if(!place(next))return nullptr;
        scratch.anchors.push_back(next);anchor=std::prev(scratch.anchors.end());
    } else if(settling)place(*anchor); // with no ground now, it stays where it was last taken
    anchor->used=true;
    target=XMVector3InverseRotate(XMLoadFloat3(&anchor->point)-origin,rotation);
    normal=XMVector3InverseRotate(XMLoadFloat3(&anchor->normal),rotation);return &*anchor;
}
bool solve(const SkeletonDefinition& definition,const ClipConstraint& binding,unsigned links,XMVECTOR source,XMVECTOR target,
           float weight,std::vector<LocalTransform>& locals,SkeletonPose& pose,std::stop_token stop) {
    const auto end=binding.joints[0];
    if(links==0) {
        auto delta=(target-source)*weight;const auto parent=definition.joints[end].parent;
        if(parent!=no_joint)delta=XMVector3InverseRotate(delta,XMLoadFloat4(&pose.rotations[parent]))/XMLoadFloat3(&locals[parent].scale);
        XMStoreFloat3(&locals[end].position,XMLoadFloat3(&locals[end].position)+delta);
        evaluate_skeleton(definition,locals,pose);return true;
    }
    std::array<XMVECTOR,5> original{},nodes{},rotations{};std::array<float,4> lengths{};float total=0;
    for(unsigned i=0;i<=links;++i)original[i]=nodes[i]=position(pose,binding.joints[i]);
    for(unsigned i=0;i<links;++i) {
        lengths[i]=length(nodes[i]-nodes[i+1]);if(lengths[i]<epsilon)return false;total+=lengths[i];
    }
    // Keep the end orientation, so its collision-volume offset remains unchanged.
    const auto goal=nodes[0]+(target-source)*weight,root=nodes[links];
    if(length(goal-root)>=total) {
        const auto direction=XMVector3Normalize(goal-root);
        for(unsigned i=links;i>0;--i)nodes[i-1]=nodes[i]+direction*lengths[i-1];
    } else {
        // A perfectly straight chain has no bend direction. Seed a deterministic
        // perpendicular bend; subsequent iterations preserve every segment length.
        if(length(XMVector3Cross(nodes[0]-root,goal-root))<epsilon && links>1) {
            auto perpendicular=XMVector3Cross(goal-root,XMVectorSet(0,0,1,0));
            if(length(perpendicular)<epsilon)perpendicular=XMVectorSet(0,1,0,0);
            nodes[1]+=XMVector3Normalize(perpendicular)*.001f;
        }
        for(unsigned iteration=0;iteration<iterations;++iteration) {
            if(stop.stop_requested())return false;
            nodes[0]=goal;
            for(unsigned i=1;i<=links;++i) {
                auto delta=nodes[i]-nodes[i-1];if(length(delta)<epsilon)delta=original[i]-original[i-1];
                nodes[i]=nodes[i-1]+XMVector3Normalize(delta)*lengths[i-1];
            }
            nodes[links]=root;
            for(unsigned i=links;i>0;--i) {
                auto delta=nodes[i-1]-nodes[i];if(length(delta)<epsilon)delta=original[i-1]-original[i];
                nodes[i-1]=nodes[i]+XMVector3Normalize(delta)*lengths[i-1];
            }
            if(length(nodes[0]-goal)<1e-5f)break;
        }
    }
    rotations[0]=XMLoadFloat4(&pose.rotations[end]);
    for(unsigned i=1;i<=links;++i)rotations[i]=XMQuaternionNormalize(XMQuaternionMultiply(
        XMLoadFloat4(&pose.rotations[binding.joints[i]]),between(original[i-1]-original[i],nodes[i-1]-nodes[i])));
    for(unsigned i=0;i<=links;++i) {
        const auto parent=definition.joints[binding.joints[i]].parent;
        const auto parent_rotation=i<links ? rotations[i+1] : parent==no_joint ? XMQuaternionIdentity() : XMLoadFloat4(&pose.rotations[parent]);
        XMStoreFloat4(&locals[binding.joints[i]].rotation,XMQuaternionNormalize(XMQuaternionMultiply(rotations[i],XMQuaternionInverse(parent_rotation))));
    }
    evaluate_skeleton(definition,locals,pose);return true;
}
}
bool apply_constraints(const SkeletonDefinition& definition,std::span<const MotionInstance> motions,double time,
    const AnimationScratch& animation,const ConstraintEnvironment& environment,ConstraintScratch& scratch,
    std::vector<LocalTransform>& locals,SkeletonPose& pose,AnimationStats& stats,std::stop_token stop) {
    if(!stats.constraints_pending) {scratch.anchors.clear();scratch.previous_time=time;return !stop.stop_requested();}
    if(time<scratch.previous_time)scratch.anchors.clear();
    const float step=float(std::clamp(time-scratch.previous_time,0.,1.));scratch.previous_time=time;
    for(auto& anchor:scratch.anchors)anchor.used=false;
    scratch.claimed.assign(locals.size(),{});stats.constraints_pending=stats.constraints_applied=stats.constraints_masked=0;
    unsigned attempted=0;
    for(int priority=6;priority>=0;--priority)for(const auto index:animation.order) {
        if(stop.stop_requested())return false;
        const auto& motion=motions[index];const auto& content=*motion.content;
        if(content.priority!=priority)continue;
        stats.constraints_pending+=content.unknown_constraints;
        for(const auto& binding:content.constraints) {
            const auto& c=content.clip->constraints[binding.index];const auto timing=animation.times[index];
            auto weight=timing.weight*fade(c,timing.phase);if(weight<=0)continue;
            const unsigned channel=c.chain==0 ? 0 : 1;
            for(unsigned i=0;i<=c.chain;++i) {
                const auto joint=binding.joints[i];float unavailable=scratch.claimed[joint][channel];
                for(int p=binding.priorities[i]+1;p<7;++p)unavailable+=animation.priority_weights[joint][p][channel];
                weight=std::min(weight,std::max(0.f,1-unavailable));
            }
            if(weight<=0) {++stats.constraints_masked;continue;}
            if(attempted>=solve_limit) {++stats.constraints_pending;continue;}
            const auto source=point(pose,binding.source,c.source_offset);XMVECTOR target{},normal{};
            ConstraintAnchor* anchor=nullptr;
            if(c.target=="GROUND") {
                anchor=ground_target(motion,binding,time,timing.phase<c.ease[1],environment,scratch,source,target,normal);
                if(!anchor) {++stats.constraints_pending;continue;}
            } else {
                target=point(pose,binding.target,c.target_offset);
                if(c.type==1) {
                    auto offset=vector(c.target_offset);auto volume=binding.target;
                    if(length(offset)<epsilon) {offset=-vector(c.source_offset);volume=binding.source;}
                    normal=XMVector3TransformNormal(offset,XMMatrixTranspose(XMMatrixInverse(nullptr,XMLoadFloat4x4(&pose.world[volume]))));
                }
            }
            if(c.type==1) {
                if(length(normal)<epsilon) {++stats.constraints_pending;continue;}
                normal=XMVector3Normalize(normal);target=source+normal*XMVectorGetX(XMVector3Dot(target-source,normal));
            }
            // The reference viewer lets go of a target its chain cannot reach, its hold halving every 0.1 s, and
            // takes hold again within reach (0.3 s): ground that has moved from under a planted foot, as a lift's
            // floor does, is not stretched for until the animation's next cycle.
            if(anchor && c.chain) {
                float total=0;
                for(unsigned i=0;i<c.chain;++i)total+=length(position(pose,binding.joints[i])-position(pose,binding.joints[i+1]));
                const bool beyond=XMVectorGetX(XMVector3LengthSq(target-position(pose,binding.joints[c.chain])))*.95f>total*total;
                anchor->weight=beyond ? anchor->weight*std::exp2(-step/.1f) : 1-(1-anchor->weight)*std::exp2(-step/.3f);
                weight*=anchor->weight;
            }
            ++attempted;
            if(solve(definition,binding,c.chain,source,target,weight,locals,pose,stop)) {
                ++stats.constraints_applied;
                for(unsigned i=0;i<=c.chain;++i)scratch.claimed[binding.joints[i]][channel]+=weight;
            } else {if(stop.stop_requested())return false;++stats.constraints_pending;}
        }
    }
    std::erase_if(scratch.anchors,[](const auto& anchor){return !anchor.used;});return !stop.stop_requested();
}
}
