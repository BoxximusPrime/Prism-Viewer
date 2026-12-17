#pragma once
#include "scene.h"
#include <array>
#include <cmath>

namespace prism {
// How much surface one full texture width covers on this mesh, in mesh units, along the direction
// its mapping stretches most. Texture streaming needs this to turn an on-screen size into a texture
// resolution: an atlas cell stretched across a whole face needs far more than the face's size suggests,
// and a heavily tiled face needs less. The result covers 80% of the mapped area; 0 means no usable mapping.
inline float texture_span(const MeshData& mesh) {
    constexpr int bins=96;constexpr float lowest=-12; // quarter octaves from 2^-12
    std::array<double,bins> covered{};double total=0;
    for(std::size_t i=0;i+2<mesh.indices.size();i+=3) {
        const auto a=mesh.indices[i],b=mesh.indices[i+1],c=mesh.indices[i+2];
        if(a>=mesh.vertices.size() || b>=mesh.vertices.size() || c>=mesh.vertices.size())continue;
        const auto& p0=mesh.vertices[a];const auto& p1=mesh.vertices[b];const auto& p2=mesh.vertices[c];
        const double e1[3]{double(p1.position.x)-p0.position.x,double(p1.position.y)-p0.position.y,double(p1.position.z)-p0.position.z};
        const double e2[3]{double(p2.position.x)-p0.position.x,double(p2.position.y)-p0.position.y,double(p2.position.z)-p0.position.z};
        const double u1=double(p1.texcoord.x)-p0.texcoord.x,v1=double(p1.texcoord.y)-p0.texcoord.y;
        const double u2=double(p2.texcoord.x)-p0.texcoord.x,v2=double(p2.texcoord.y)-p0.texcoord.y;
        const double cross[3]{e1[1]*e2[2]-e1[2]*e2[1],e1[2]*e2[0]-e1[0]*e2[2],e1[0]*e2[1]-e1[1]*e2[0]};
        const double area=.5*std::sqrt(cross[0]*cross[0]+cross[1]*cross[1]+cross[2]*cross[2]),mapped=u1*v2-v1*u2;
        if(!(area>0) || !std::isfinite(area) || !(std::abs(mapped)>1e-12) || !std::isfinite(mapped))continue;
        // Surface travelled per unit of u and of v; the larger stretch of that mapping is what the texture must resolve.
        double uu=0,uv=0,vv=0;
        for(int axis=0;axis<3;++axis) {
            const double du=(e1[axis]*v2-e2[axis]*v1)/mapped,dv=(e2[axis]*u1-e1[axis]*u2)/mapped;
            uu+=du*du;uv+=du*dv;vv+=dv*dv;
        }
        const double span=std::sqrt(.5*(uu+vv)+std::sqrt(.25*(uu-vv)*(uu-vv)+uv*uv));
        if(!(span>0) || !std::isfinite(span))continue;
        const int bin=int(std::floor((std::log2(span)-lowest)*4));
        covered[std::size_t(bin<0 ? 0 : bin>=bins ? bins-1 : bin)]+=area;total+=area;
    }
    if(!(total>0))return 0;
    double seen=0;
    for(int bin=0;bin<bins;++bin) {
        seen+=covered[std::size_t(bin)];
        if(seen>=.8*total)return float(std::exp2(lowest+float(bin+1)*.25f));
    }
    return float(std::exp2(lowest+bins*.25f));
}
}
