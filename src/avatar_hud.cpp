#include "avatar_hud.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace prism::avatar::hud {
namespace {
using namespace DirectX;
void require(bool value,const char* message) {if(!value)throw std::invalid_argument(message);}
XMFLOAT3 sl(XMVECTOR v) {XMFLOAT3 p;XMStoreFloat3(&p,v);return {p.x,-p.z,p.y};}
float dot(XMVECTOR a,XMVECTOR b) {return XMVectorGetX(XMVector3Dot(a,b));}
}
float View::aspect() const {require(width && height,"Empty HUD viewport");return float(width)/height;}
XMFLOAT4X4 View::projection() const {
    require(std::isfinite(zoom) && zoom>0 && std::isfinite(near_depth) && std::isfinite(far_depth) && far_depth>near_depth,"Invalid HUD view");
    const auto range=far_depth-near_depth;XMFLOAT4X4 result;
    XMStoreFloat4x4(&result,XMMatrixSet(0,0,1/range,0, 0,2*zoom,0,0, 2*zoom/aspect(),0,0,0, 0,0,-near_depth/range,1));return result;
}
XMFLOAT4X4 anchor(const AttachmentDefinition& attachment,float aspect) {
    require(attachment.hud && std::isfinite(aspect) && aspect>0,"Invalid HUD attachment");
    auto p=attachment.transform.position;p.y*=aspect;XMFLOAT4X4 result;
    XMStoreFloat4x4(&result,XMMatrixRotationQuaternion(XMLoadFloat4(&attachment.transform.rotation))*XMMatrixTranslation(p.x,p.y,p.z));return result;
}
XMFLOAT4X4 transform(XMFLOAT3 position,XMFLOAT4 rotation,XMFLOAT3 scale) {
    XMFLOAT4X4 result;XMStoreFloat4x4(&result,XMMatrixScaling(scale.x,scale.y,scale.z)*XMMatrixRotationQuaternion(XMLoadFloat4(&rotation))*XMMatrixTranslation(position.x,position.y,position.z));return result;
}
std::optional<Hit> pick(const MeshData& mesh,const XMFLOAT4X4& transform,const View& view,float x,float y,const std::function<bool(const Hit&)>& visible,std::optional<XMFLOAT3> planar_scale) {
    (void)view.projection();
    if(!std::isfinite(x) || !std::isfinite(y) || x<0 || y<0 || x>=view.width || y>=view.height)return {};
    const auto matrix=XMLoadFloat4x4(&transform);XMVECTOR determinant;const auto inverse=XMMatrixInverse(&determinant,matrix);
    if(!std::isfinite(XMVectorGetX(determinant)) || std::abs(XMVectorGetX(determinant))<1e-12f)return {};
    const auto origin=XMVectorSet(view.near_depth,(.5f-y/view.height)/view.zoom,(x/view.width-.5f)*view.aspect()/view.zoom,1);
    const auto local_origin=XMVector3TransformCoord(origin,inverse),direction=XMVector3TransformNormal(XMVectorSet(1,0,0,0),inverse);
    std::optional<Hit> best;
    const auto section=[&](unsigned face,std::size_t first,std::size_t count) {
        if(first>mesh.indices.size() || count>mesh.indices.size()-first)return;
        for(std::size_t index=first;index+2<first+count;index+=3) {
            const auto a=mesh.indices[index],b=mesh.indices[index+1],c=mesh.indices[index+2];
            if(a>=mesh.vertices.size() || b>=mesh.vertices.size() || c>=mesh.vertices.size())continue;
            const auto& va=mesh.vertices[a];const auto& vb=mesh.vertices[b];const auto& vc=mesh.vertices[c];
            const auto p=XMLoadFloat3(&va.position),e1=XMLoadFloat3(&vb.position)-p,e2=XMLoadFloat3(&vc.position)-p;
            const auto h=XMVector3Cross(direction,e2);const auto divisor=dot(e1,h);
            if(std::abs(divisor)<1e-10f)continue;
            const auto s=local_origin-p;const auto u=dot(s,h)/divisor;if(u<0 || u>1)continue;
            const auto q=XMVector3Cross(s,e1);const auto v=dot(direction,q)/divisor;if(v<0 || u+v>1)continue;
            const auto distance=dot(e2,q)/divisor;
            if(!std::isfinite(distance) || distance<0 || distance>view.far_depth-view.near_depth || (best && distance>=best->depth))continue;
            Hit hit;hit.face=face;hit.depth=distance;
            hit.uv={va.texcoord.x*(1-u-v)+vb.texcoord.x*u+vc.texcoord.x*v,va.texcoord.y*(1-u-v)+vb.texcoord.y*u+vc.texcoord.y*v};
            hit.st=hit.uv;
            if(planar_scale) {
                const auto projected=[&](const Vertex& vertex) {
                    const auto n=sl(XMLoadFloat3(&vertex.normal));auto p=sl(XMLoadFloat3(&vertex.position));
                    p.x*=planar_scale->x;p.y*=planar_scale->y;p.z*=planar_scale->z;
                    const auto b=std::abs(n.x)>=.5f ? XMVectorSet(0,n.x<0 ? -1.f : 1.f,0,0) : XMVectorSet(n.y>0 ? -1.f : 1.f,0,0,0);
                    return XMFLOAT2{.5f+2*dot(b,XMLoadFloat3(&p)),.5f-2*dot(XMVector3Cross(b,XMLoadFloat3(&n)),XMLoadFloat3(&p))};
                };
                const auto a_uv=projected(va),b_uv=projected(vb),c_uv=projected(vc);
                hit.uv={a_uv.x*(1-u-v)+b_uv.x*u+c_uv.x*v,a_uv.y*(1-u-v)+b_uv.y*u+c_uv.y*v};
            }
            hit.position=sl(origin+XMVectorSet(distance,0,0,0));
            auto normal=XMLoadFloat3(&va.normal)*(1-u-v)+XMLoadFloat3(&vb.normal)*u+XMLoadFloat3(&vc.normal)*v;
            if(dot(normal,normal)<1e-12f)normal=XMVector3Cross(e1,e2);
            normal=XMVector3Normalize(XMVector3TransformNormal(normal,XMMatrixTranspose(inverse)));hit.normal=sl(normal);
            const auto du1=vb.texcoord.x-va.texcoord.x,dv1=vb.texcoord.y-va.texcoord.y;
            const auto du2=vc.texcoord.x-va.texcoord.x,dv2=vc.texcoord.y-va.texcoord.y;const auto uv_area=du1*dv2-du2*dv1;
            auto binormal=std::abs(uv_area)>1e-10f ? XMVector3TransformNormal((e2*du1-e1*du2)/uv_area,matrix) : XMVectorZero();
            binormal-=normal*dot(binormal,normal);
            if(dot(binormal,binormal)<1e-12f) {
                binormal=XMVector3Cross(normal,XMVectorSet(0,1,0,0));
                if(dot(binormal,binormal)<1e-12f)binormal=XMVector3Cross(normal,XMVectorSet(0,0,1,0));
            }
            hit.binormal=sl(XMVector3Normalize(binormal));
            if(!visible || visible(hit))best=hit;
        }
    };
    if(mesh.sections.empty())section(0,0,mesh.indices.size());
    else for(unsigned face=0;face<mesh.sections.size();++face)section(face,mesh.sections[face].first_index,mesh.sections[face].index_count);
    return best;
}
}
