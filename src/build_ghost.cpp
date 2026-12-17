#include "build_ghost.h"
#include "prim_geometry.h"
#include <algorithm>

namespace prism::build {

std::vector<DirectX::XMFLOAT3> ghost_triangles(const session::ObjectCreate& prim) {
    world::FullObject object;object.pcode=prim.pcode;object.scale={1,1,1};
    auto& s=object.shape;
    s.path=prim.path_curve;s.profile=prim.profile_curve;
    s.path_begin=prim.path_begin;s.path_end=prim.path_end;s.profile_begin=prim.profile_begin;s.profile_end=prim.profile_end;
    s.hollow=prim.profile_hollow;s.scale_x=prim.path_scale_x;s.scale_y=prim.path_scale_y;
    s.shear_x=std::int8_t(prim.path_shear_x);s.shear_y=std::int8_t(prim.path_shear_y);
    s.twist=prim.path_twist;s.twist_begin=prim.path_twist_begin;s.radius=prim.path_radius_offset;
    s.taper_x=prim.path_taper_x;s.taper_y=prim.path_taper_y;s.skew=prim.path_skew;s.revolutions=prim.path_revolutions;
    const auto geometry=world::make_geometry(object);
    std::vector<DirectX::XMFLOAT3> triangles;
    if(geometry.kind!=world::GeometryKind::prim)return triangles;
    const auto& mesh=geometry.mesh;
    triangles.reserve(mesh.indices.size());
    for(const auto index:mesh.indices)if(index<mesh.vertices.size())triangles.push_back(mesh.vertices[index].position);
    triangles.resize(triangles.size()/3*3);
    return triangles;
}

void draw_ghost(std::vector<OverlayVertex>& out,const std::vector<DirectX::XMFLOAT3>& triangles,const session::ObjectCreate& prim,
                const DirectX::XMFLOAT3& surface,bool allowed) {
    using namespace DirectX;
    if(triangles.empty())return;
    // The prim's frame in renderer space: its scale and rotation turned from Z up to Y up, as WorldScene places prims.
    const auto& q=prim.rotation;const auto& sc=prim.scale;
    const auto local=XMMatrixScaling(sc[0],sc[2],sc[1])*XMMatrixRotationQuaternion(XMVectorSet(q[0],q[2],-q[1],q[3]));
    // The simulator rests a new prim on what it was made on: its lowest point on the surface.
    float lowest=1e30f;
    for(const auto& p:triangles)lowest=std::min(lowest,XMVectorGetY(XMVector3Transform(XMLoadFloat3(&p),local)));
    const auto world=local*XMMatrixTranslation(surface.x,surface.y-lowest,surface.z);
    const std::uint32_t color=allowed ? 0x407ed65cu : 0x405a5ae0u; // RGBA8, red in the low byte; a quarter opaque
    out.reserve(out.size()+triangles.size());
    for(const auto& p:triangles) {
        XMFLOAT3 position;XMStoreFloat3(&position,XMVector3Transform(XMLoadFloat3(&p),world));
        out.push_back({position,color});
    }
}

}
