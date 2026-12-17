#include "avatar_placement.h"
#include <cmath>
#include <stdexcept>

namespace prism::avatar {
namespace {
void require(bool value,const char* text) {if(!value) throw std::runtime_error(text);}
bool finite(const DirectX::XMFLOAT3& v) {return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);}
}
BodyDimensions body_dimensions(const SkeletonDefinition& definition,std::span<const LocalTransform> locals) {
    require(locals.size()==definition.joints.size(),"Body dimensions lack skeleton pose");
    const auto joint=[&](std::string_view name)->const LocalTransform& {
        const auto id=definition.find(name);require(id<locals.size(),"Body dimension joint missing");return locals[id];
    };
    const auto& pelvis=joint("mPelvis");const auto& hip=joint("mHipLeft");const auto& knee=joint("mKneeLeft");
    const auto& ankle=joint("mAnkleLeft");const auto& foot=joint("mFootLeft");
    const auto& torso=joint("mTorso");const auto& chest=joint("mChest");const auto& neck=joint("mNeck");
    const auto& head=joint("mHead");const auto& skull=joint("mSkull");
    BodyDimensions out;
    out.pelvis_to_foot=hip.position.z*pelvis.scale.z-knee.position.z*hip.scale.z-
                       ankle.position.z*knee.scale.z-foot.position.z*ankle.scale.z;
    out.height=out.pelvis_to_foot+std::sqrt(2.f)*skull.position.z*head.scale.z+
               head.position.z*neck.scale.z+neck.position.z*chest.scale.z+
               chest.position.z*torso.scale.z+torso.position.z*pelvis.scale.z;
    require(std::isfinite(out.pelvis_to_foot) && std::isfinite(out.height),"Nonfinite body dimensions");return out;
}
float shape_hover(const AvatarDefinition& definition,const AvatarShape& shape) {
    const auto found=definition.parameter_ids.find(11001);
    require(found!=definition.parameter_ids.end() && found->second<shape.weights.size(),"Shape hover parameter missing");
    const auto value=shape.weights[found->second];require(std::isfinite(value),"Nonfinite shape hover");return value;
}
LocalTransform place_avatar(const LocalTransform& physics,const BodyDimensions& body,float hover,DirectX::XMFLOAT3 offset,float fixup,Posture posture) {
    using namespace DirectX;
    require(finite(physics.position) && finite(offset) && std::isfinite(hover) && std::isfinite(fixup) &&
            std::isfinite(body.height) && std::isfinite(body.pelvis_to_foot),"Nonfinite avatar placement");
    const auto rotation=XMLoadFloat4(&physics.rotation);const auto length=XMVectorGetX(XMVector4LengthSq(rotation));
    require(std::isfinite(length) && std::abs(length-1)<1e-4f,"Invalid avatar root rotation");
    LocalTransform result;result.rotation=physics.rotation;result.position=physics.position;
    if(posture==Posture::seated_parent) {
        XMStoreFloat3(&result.position,XMLoadFloat3(&result.position)+XMVector3Rotate(XMLoadFloat3(&offset),rotation));
    } else {
        // The physics capsule can tilt; only parented seats supply a full body rotation.
        const auto& q=physics.rotation;
        const float yaw=std::atan2(2.f*(q.x*q.y+q.w*q.z),1.f-2.f*(q.y*q.y+q.z*q.z));
        result.rotation={0,0,std::sin(yaw*.5f),std::cos(yaw*.5f)};
        result.position.z+=fixup+hover+body.pelvis_to_foot-.5f*body.height;
        if(posture==Posture::standing) XMStoreFloat3(&result.position,XMLoadFloat3(&result.position)+XMLoadFloat3(&offset));
    }
    require(finite(result.position),"Avatar placement overflow");return result;
}
}
