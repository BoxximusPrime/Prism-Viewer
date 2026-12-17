#include "avatar_look.h"
#include <algorithm>
#include <cmath>

namespace prism::avatar {
using namespace DirectX;
LookRig prepare_look(const SkeletonDefinition& definition) {
    LookRig result;const std::array<std::string_view,6> names{"mNeck","mHead","mEyeLeft","mEyeRight","mFaceEyeAltLeft","mFaceEyeAltRight"};
    for(unsigned i=0;i<names.size();++i)result.joints[i]=definition.find(names[i]);return result;
}
void apply_look(const SkeletonDefinition& definition,const LookRig& rig,std::span<const LocalTransform> rest,
    const AnimationScratch& animation,std::optional<XMFLOAT3> target,double time,LookScratch& scratch,
    std::vector<LocalTransform>& locals,SkeletonPose& pose) {
    if(target && (!std::isfinite(target->x) || !std::isfinite(target->y) || !std::isfinite(target->z)))target.reset();
    if(time<scratch.time)scratch={};
    const auto delta=scratch.time<0 ? 1. : std::max(0.,time-scratch.time);scratch.time=time;
    if(!target && !scratch.active)return;
    const float alpha=float(-std::expm1(-delta*12));bool relaxing=false,eyes_changed=false;
    for(unsigned i=0;i<rig.joints.size();++i) {
        const auto joint=rig.joints[i];if(joint==no_joint)continue;
        auto desired=XMQuaternionIdentity();
        if(target) {
            const auto parent=definition.joints[joint].parent;
            auto direction=XMLoadFloat3(&*target)-XMLoadFloat4x4(&pose.world[joint]).r[3];
            if(parent!=no_joint)direction=XMVector3InverseRotate(direction,XMLoadFloat4(&pose.rotations[parent]));
            direction=XMVector3InverseRotate(direction,XMLoadFloat4(&rest[joint].rotation));
            XMFLOAT3 d;XMStoreFloat3(&d,direction);
            if(XMVectorGetX(XMVector3LengthSq(direction))>1e-8f) {
                const auto yaw_limit=XMConvertToRadians(i==0 ? 25.f : i==1 ? 50.f : 25.f);
                const auto pitch_limit=XMConvertToRadians(i==0 ? 12.f : i==1 ? 30.f : 18.f);
                const auto share=i==0 ? .3f : 1.f;
                const auto yaw=std::clamp(std::atan2(d.y,d.x)*share,-yaw_limit,yaw_limit);
                const auto pitch=std::clamp(std::atan2(d.z,std::hypot(d.x,d.y))*share,-pitch_limit,pitch_limit);
                desired=XMQuaternionMultiply(XMQuaternionRotationAxis(XMVectorSet(0,1,0,0),-pitch),XMQuaternionRotationAxis(XMVectorSet(0,0,1,0),yaw));
            }
        }
        auto rotation=XMQuaternionNormalize(XMQuaternionSlerp(XMLoadFloat4(&scratch.rotations[i]),desired,alpha));
        XMStoreFloat4(&scratch.rotations[i],rotation);relaxing|=std::abs(XMVectorGetW(rotation))<.999999f;
        const auto authored=animation.channel_weights[joint][1];
        if(authored<1) {
            const auto procedural=XMQuaternionMultiply(rotation,XMLoadFloat4(&rest[joint].rotation));
            XMStoreFloat4(&locals[joint].rotation,XMQuaternionNormalize(XMQuaternionSlerp(procedural,XMLoadFloat4(&locals[joint].rotation),authored)));
            // Head and eyes aim after the parent's adjustment; eyes are siblings.
            if(i<2)evaluate_skeleton(definition,locals,pose);
            else eyes_changed=true;
        }
    }
    if(eyes_changed)evaluate_skeleton(definition,locals,pose);
    scratch.active=bool(target) || relaxing;
}
void aim_eyes(const SkeletonDefinition& definition,const LookRig& rig,std::span<const LocalTransform> rest,XMFLOAT3 target,
    std::vector<LocalTransform>& locals,SkeletonPose& pose) {
    if(!std::isfinite(target.x) || !std::isfinite(target.y) || !std::isfinite(target.z))return;
    const float yaw_limit=XMConvertToRadians(35.f),pitch_limit=XMConvertToRadians(25.f);
    bool changed=false;
    for(unsigned i=2;i<rig.joints.size();++i) {
        const auto joint=rig.joints[i];if(joint==no_joint)continue;
        const auto parent=definition.joints[joint].parent;
        auto direction=XMLoadFloat3(&target)-XMLoadFloat4x4(&pose.world[joint]).r[3];
        if(parent!=no_joint)direction=XMVector3InverseRotate(direction,XMLoadFloat4(&pose.rotations[parent]));
        direction=XMVector3InverseRotate(direction,XMLoadFloat4(&rest[joint].rotation));
        XMFLOAT3 d;XMStoreFloat3(&d,direction);
        if(d.x*d.x+d.y*d.y+d.z*d.z<1e-8f)continue;
        const auto yaw=std::clamp(std::atan2(d.y,d.x),-yaw_limit,yaw_limit);
        const auto pitch=std::clamp(std::atan2(d.z,std::hypot(d.x,d.y)),-pitch_limit,pitch_limit);
        const auto turn=XMQuaternionMultiply(XMQuaternionRotationAxis(XMVectorSet(0,1,0,0),-pitch),XMQuaternionRotationAxis(XMVectorSet(0,0,1,0),yaw));
        XMStoreFloat4(&locals[joint].rotation,XMQuaternionNormalize(XMQuaternionMultiply(turn,XMLoadFloat4(&rest[joint].rotation))));
        changed=true;
    }
    if(changed)evaluate_skeleton(definition,locals,pose);
}
}
