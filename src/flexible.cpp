#include "flexible.h"
#include <algorithm>
#include <cfloat>
#include <cmath>

namespace prism::world {
using namespace DirectX;
namespace {
// The reference viewer steps flexible prims at most this often (SEC_PER_FLEXI_FRAME); their inertia is a
// displacement per step, so stepping more often would make them move faster.
constexpr float step_seconds=1.f/60.f,longest_step=.2f;
// FLEXIBLE_OBJECT_MAX_INTERNAL_TENSION_FORCE.
constexpr float max_tension_force=.99f;
XMVECTOR load(const XMFLOAT3& v) {return XMLoadFloat3(&v);}
XMFLOAT3 store3(FXMVECTOR v) {XMFLOAT3 r;XMStoreFloat3(&r,v);return r;}
XMFLOAT4 store4(FXMVECTOR v) {XMFLOAT4 r;XMStoreFloat4(&r,v);return r;}
float norm(FXMVECTOR v) {return XMVectorGetX(XMVector3Length(v));}
// LLQuaternion::shortestArc then getAngleAxis: the turn from a to b (both unit), as an angle of 0 to pi about an axis.
void shortest_arc(FXMVECTOR a,FXMVECTOR b,float& angle,XMVECTOR& axis) {
    const float cosine=std::clamp(XMVectorGetX(XMVector3Dot(a,b)),-1.f,1.f);
    auto across=XMVector3Cross(a,b);
    const float sine=norm(across);
    if(sine>1e-6f) {axis=across/sine;angle=std::atan2(sine,cosine);return;}
    if(cosine>0) {axis=XMVectorSet(1,0,0,0);angle=0;return;}
    // Opposite: any axis across a.
    across=XMVector3Cross(a,XMVectorSet(1,0,0,0));
    if(norm(across)<1e-3f)across=XMVector3Cross(a,XMVectorSet(0,0,1,0));
    axis=XMVector3Normalize(across);angle=XM_PI;
}
bool finite(const XMFLOAT3& v) {return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);}
}

FlexibleSettings flexible_settings(const std::optional<FlexibleParams>& block) {
    FlexibleSettings s;
    if(!block)return s;
    const auto& b=*block;
    // The softness rides in the top bits of the tension and drag bytes.
    s.softness=unsigned(((b.tension>>6)&2) | ((b.drag>>7)&1));
    s.tension=float(b.tension&0x7f)/10.f;s.drag=float(b.drag&0x7f)/10.f;
    s.gravity=float(b.gravity)/10.f-10.f;s.wind=float(b.wind)/10.f;
    s.force=b.force;
    return s;
}

std::shared_ptr<const std::vector<mesh::Influence>> flexible_influences(const MeshData& mesh,float length) {
    auto out=std::make_shared<std::vector<mesh::Influence>>(mesh.vertices.size());
    const float along=length>0 ? 1.f/length : 0.f;
    for(std::size_t i=0;i<mesh.vertices.size();++i) {
        const float t=mesh.vertices[i].position.y*along+.5f;
        const auto ring=std::clamp(long(std::lround(t*float(flexible_sections))),0L,long(flexible_sections));
        (*out)[i].joints={std::uint16_t(ring),0,0,0};(*out)[i].weights={1,0,0,0};
    }
    return out;
}

std::shared_ptr<const SkinPose> flexible_rest(const Vec3& size,std::size_t faces) {
    auto skin=std::make_shared<SkinPose>();
    XMFLOAT4X4 identity;XMStoreFloat4x4(&identity,XMMatrixIdentity());
    skin->palette=std::make_shared<std::vector<XMFLOAT4X4>>(flexible_rings,identity);
    skin->bounds_radius=.5f*std::sqrt(size[0]*size[0]+size[1]*size[1]+size[2]*size[2]);
    skin->section_centers.assign(faces,XMFLOAT3{});
    check_bounds(*skin);
    return skin;
}

void FlexibleBody::start(FXMVECTOR position,FXMVECTOR rotation,float length,unsigned count) {
    // LLVolumeImplFlexible::setAttributesOfAllSections and remapSections from nothing: a straight chain up the
    // prim's own axis (its z, scene y) from the anchor at its base, at rest.
    const auto direction=XMVector3Rotate(XMVectorSet(0,1,0,0),rotation);
    const auto anchor=position-direction*(.5f*length);
    for(unsigned i=0;i<=count;++i) {
        auto& s=sections_[i];
        s.position=store3(anchor+direction*(length*float(i)/float(count)));
        s.velocity={};s.direction=store3(direction);s.derivative=s.direction;s.rotation={0,0,0,1};
    }
    count_=count;initialized_=true;pending_=0;
}

std::shared_ptr<const SkinPose> FlexibleBody::step(float seconds,const XMFLOAT3& position,const XMFLOAT4& rotation,
                                                   const FlexiblePrim& prim,std::size_t faces) {
    const auto& size=prim.size;const auto& f=prim.settings;
    const float length=size[2];
    if(!(length>0) || !std::isfinite(length) || !finite(position))return skin_ ? skin_ : (skin_=flexible_rest(size,faces));
    const auto base=load(position);
    auto frame=XMLoadFloat4(&rotation);
    frame=XMVectorGetX(XMQuaternionLengthSq(frame))>1e-12f ? XMQuaternionNormalize(frame) : XMQuaternionIdentity();
    const unsigned count=1u<<std::min(f.softness,3u);
    const auto direction=XMVector3Rotate(XMVectorSet(0,1,0,0),frame);
    // ANCHOR position is offset from the base (centre) by half the length.
    const auto anchor=base-direction*(.5f*length);
    // A prim that jumped (a teleport, a region crossing, a new attachment point) starts again rather than whipping.
    const bool jumped=initialized_ && norm(anchor-load(sections_[0].position))>4.f+4.f*length;
    if(!initialized_ || count!=count_ || jumped || !skin_ || skin_->section_centers.size()!=faces) {
        start(base,frame,length,count);skin_.reset();
    } else {
        pending_+=std::isfinite(seconds) ? std::max(seconds,0.f) : 0.f;
        if(pending_<step_seconds)return skin_;
    }
    // LLVolumeImplFlexible::doFlexibleUpdate, in scene axes: the prim's z is scene y, gravity pulls down scene y,
    // and the script's force (Second Life x, y, z) is scene (x, z, -y).
    const float dt=std::min(pending_,longest_step);pending_=0;
    const float section_length=length/float(count),inverse_length=1.f/section_length;
    auto& root=sections_[0];
    root.position=store3(anchor);root.direction=store3(direction);root.rotation=store4(frame);
    float tension=f.tension*.1f*(1.f-std::pow(.85f,dt*30.f));
    tension=std::min(tension,max_tension_force);
    const float friction=std::max(std::pow(10.f,(f.drag*2.f+1.f)*dt),1.f);
    const float momentum=1.f/friction;
    const float max_angle=std::atan(section_length*2.f);
    const float force_factor=section_length*dt;
    // Second Life wind is not modelled yet, so wind sensitivity moves nothing.
    const auto pull=XMVectorSet(f.force[0],f.force[2]-f.gravity,-f.force[1],0)*force_factor;
    auto parent_rotation=frame;
    for(unsigned i=1;i<=count;++i) {
        auto& s=sections_[i];
        const auto last=load(s.position);
        auto at=last+pull;
        // Tension: back toward continuing the line the section before it makes.
        const auto parent_position=load(sections_[i-1].position),parent_direction=load(sections_[i-1].direction);
        const auto parent_line=load(sections_[i==1 ? 0 : i-2].direction);
        at+=(parent_line*section_length-(at-parent_position))*tension;
        // Inertia.
        at+=load(s.velocity)*momentum;
        // Length kept, and the bend at each joint held under max_angle.
        auto wanted=at-parent_position;
        wanted=norm(wanted)>1e-9f ? XMVector3Normalize(wanted) : parent_direction;
        float angle;XMVECTOR axis;shortest_arc(parent_direction,wanted,angle,axis);
        const auto turn=XMQuaternionRotationAxis(axis,std::min(angle,max_angle));
        const auto segment=XMQuaternionMultiply(parent_rotation,turn);
        parent_rotation=segment;
        const auto bent=XMVector3Normalize(XMVector3Rotate(parent_direction,turn));
        at=parent_position+bent*section_length;
        s.direction=store3(bent);s.position=store3(at);s.rotation=store4(segment);
        // Half the turn goes to the joint before it, so the bend is shared between them.
        if(i>1) {
            auto& previous=sections_[i-1];
            previous.rotation=store4(XMQuaternionMultiply(XMLoadFloat4(&previous.rotation),XMQuaternionRotationAxis(axis,angle*.5f)));
        }
        auto velocity=at-last;
        if(XMVectorGetX(XMVector3LengthSq(velocity))>1.f)velocity=XMVector3Normalize(velocity);
        s.velocity=store3(velocity);
    }
    // The slope of the chain at each section, for the cubic between simulated sections.
    sections_[0].derivative=store3((load(sections_[1].position)-load(sections_[0].position))*inverse_length);
    for(unsigned i=1;i<count;++i) {
        const auto here=load(sections_[i].position);
        const auto a=(load(sections_[i-1].position)-here+load(sections_[i+1].position)-here)*(.5f*inverse_length*inverse_length);
        sections_[i].derivative=store3((load(sections_[i+1].position)-here-a*(section_length*section_length))*inverse_length);
    }
    sections_[count].derivative=store3((load(sections_[count].position)-load(sections_[count-1].position))*inverse_length);
    // The drawn rings: remapSections from the simulated ones, a cubic in position and a slerp in rotation.
    std::array<XMFLOAT3,flexible_rings> ring_position;std::array<XMFLOAT4,flexible_rings> ring_rotation;
    const unsigned steps=flexible_sections/count;
    for(unsigned k=0;k<count;++k) {
        const auto& from=sections_[k];const auto& to=sections_[k+1];
        const auto d=load(from.position),c=load(from.derivative)*section_length;
        const auto y=load(to.derivative)*section_length-c,x=load(to.position)-d-c;
        const auto a=y-2.f*x,b=x-a;
        ring_position[k*steps]=from.position;ring_rotation[k*steps]=from.rotation;
        for(unsigned j=1;j<steps;++j) {
            const float t=float(j)/float(steps);
            ring_position[k*steps+j]=store3(t*t*(t*a+b)+t*c+d);
            ring_rotation[k*steps+j]=store4(XMQuaternionSlerp(XMLoadFloat4(&from.rotation),XMLoadFloat4(&to.rotation),t));
        }
    }
    ring_position[flexible_sections]=sections_[count].position;ring_rotation[flexible_sections]=sections_[count].rotation;
    // Each ring's transform from where the straight mesh has it to where it is now, in the prim's own frame.
    const auto inverse=XMQuaternionInverse(frame);
    auto skin=std::make_shared<SkinPose>();
    auto palette=std::make_shared<std::vector<XMFLOAT4X4>>(flexible_rings);
    XMVECTOR low=XMVectorReplicate(FLT_MAX),high=XMVectorReplicate(-FLT_MAX);
    std::array<XMVECTOR,flexible_rings> local;
    bool valid=true;
    for(unsigned i=0;i<flexible_rings;++i) {
        local[i]=XMVector3Rotate(load(ring_position[i])-base,inverse);
        const auto turned=XMQuaternionNormalize(XMQuaternionMultiply(XMLoadFloat4(&ring_rotation[i]),inverse));
        const auto rest=XMVectorSet(0,(float(i)/float(flexible_sections)-.5f)*length,0,0);
        XMStoreFloat4x4(&(*palette)[i],XMMatrixTranslationFromVector(-rest)*XMMatrixRotationQuaternion(turned)*XMMatrixTranslationFromVector(local[i]));
        low=XMVectorMin(low,local[i]);high=XMVectorMax(high,local[i]);
        valid=valid && finite(store3(local[i])) && finite(store3(turned));
    }
    if(!valid) {reset();return skin_=flexible_rest(size,faces);}
    const auto centre=(low+high)*.5f;
    float radius=0;
    for(const auto& p:local)radius=std::max(radius,norm(p-centre));
    skin->palette=std::move(palette);
    skin->bounds_center=store3(centre);
    skin->bounds_radius=radius+.75f*std::max(size[0],size[1]);
    skin->section_centers.assign(faces,skin->bounds_center);
    check_bounds(*skin);
    return skin_=std::move(skin);
}

}
